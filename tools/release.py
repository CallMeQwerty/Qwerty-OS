#!/usr/bin/env python3
"""The release tool of Qwerty OS. The Release workflow (.github/workflows/release.yml) runs it
on every push to main; docs/releasing.md describes the process.

It reads the Conventional Commits on main since the last release tag (vX.Y.Z), works out the
next version and writes that version's changelog section. `run` then brings GitHub in line:

  1. When version.txt names a version whose tag or GitHub Release is missing, the release PR
     for it has just been merged: tag the commit that merged it, vX.Y.Z, and create the
     GitHub Release, named vX.Y.Z, with the version's CHANGELOG.md section as its notes.
  2. When main has releasable commits since the last tag, point the branch release/next at
     one commit on top of main that bumps version.txt and adds the new section to
     CHANGELOG.md, and open the release PR from it, or update the open one.
  3. Otherwise remove what is left of an earlier release PR: its branch, and the PR if open.

Step 1 hands its outputs to the workflow before step 2 starts, so that the publish job runs
even if step 2 fails. A real run skips steps 2 and 3 when main has moved on past HEAD, as in
a re-run of an old run, so that release/next never goes back to an older main.

Every change on GitHub goes through the token in RELEASE_TOKEN, a token of the repository
owner, so the branch, its commit, the pull request, the tag and the release are the owner's.

    release.py run [--dry-run] [--offline]
    release.py changelog [--from TAG] [--to REF] [--version X.Y.Z] [--date YYYY-MM-DD]
    release.py notes X.Y.Z

--dry-run only reads, from git and GitHub, and prints what `run` would change. --offline
also skips GitHub and takes the local tags as the truth. `changelog` prints the section for
a range of commits, `notes` the section of a released version from CHANGELOG.md.

Standard library only: it runs on a bare Actions runner and in WSL without pip.
"""

import argparse
import base64
import dataclasses
import datetime
import json
import os
import re
import subprocess
import sys
import unicodedata
import urllib.error
import urllib.parse
import urllib.request
from typing import Callable, Dict, List, NamedTuple, Optional, Tuple

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
CONFIG_FILE = "release-config.json"
VERSION_FILE = "version.txt"
CHANGELOG_FILE = "CHANGELOG.md"
BASE_BRANCH = "main"
RELEASE_BRANCH = "release/next"
DEFAULT_REPO = "CallMeQwerty/Qwerty-OS"
GITHUB_API = "https://api.github.com"


class ReleaseError(Exception):
    """A problem that stops the release tool, with a message that says what to do."""


# --------------------------------------------------------------------------------------------
# Versions

class Version(NamedTuple):
    major: int
    minor: int
    patch: int

    @classmethod
    def parse(cls, text: str) -> "Version":
        m = re.fullmatch(r"v?(\d+)\.(\d+)\.(\d+)", text.strip())
        if not m:
            raise ReleaseError(f"'{text.strip()}' is not a version like 1.2.3")
        return cls(int(m[1]), int(m[2]), int(m[3]))

    def __str__(self) -> str:
        return f"{self.major}.{self.minor}.{self.patch}"

    @property
    def tag(self) -> str:
        return f"v{self}"


INITIAL_VERSION = Version(0, 1, 0)
TAG_PATTERN = re.compile(r"v\d+\.\d+\.\d+")
# The first line of the commit that merges a release PR; the squash merge adds " (#N)".
RELEASE_SUBJECT = re.compile(r"chore\(main\): release (\d+\.\d+\.\d+)(?: \(#\d+\))?")


def release_title(version: Version) -> str:
    """The release PR's title, which is also its commit and, squashed, the commit on main."""
    return f"chore(main): release {version}"


# --------------------------------------------------------------------------------------------
# Configuration

@dataclasses.dataclass
class Section:
    type: str
    title: str
    hidden: bool


@dataclasses.dataclass
class Config:
    sections: List[Section]
    pr_header: str
    pr_footer: str

    def section_for(self, commit_type: str) -> Optional[Section]:
        for section in self.sections:
            if section.type == commit_type:
                return section
        return None


def load_config(path: str) -> Config:
    try:
        with open(path, encoding="utf-8") as f:
            raw = json.load(f)
    except (OSError, ValueError) as e:
        raise ReleaseError(f"cannot read {path}: {e}") from e
    try:
        sections = [Section(s["type"], s["section"], bool(s.get("hidden", False)))
                    for s in raw["changelog-sections"]]
        return Config(sections, raw["pull-request-header"], raw["pull-request-footer"])
    except (KeyError, TypeError) as e:
        raise ReleaseError(f"{path}: missing or malformed setting {e}") from e


# --------------------------------------------------------------------------------------------
# Conventional Commits
#
# The grammar is the one of the Conventional Commits parser that the previous release tool
# used, so that the same messages give the same changelog:
#   - The footers are the longest run of lines at the end of the message that are all
#     footers: `Token: value` or `Token #value`, separated by blank lines, where lines that
#     start with whitespace continue the footer above. A footer-like line in the middle of
#     the body is body text.
#   - A footer refers to an issue when its value is exactly one issue number: `Closes #12`,
#     `Refs #12` or `Refs: #12`. `Refs #12, #13` and `Refs #12 (see ...)` do not.

HEADER = re.compile(r"(?P<type>[^\s():!]+)(?:\((?P<scope>[^()\n]+)\))?(?P<bang>!)?:[ \t]*"
                    r"(?P<subject>.*)")
FOOTER = re.compile(r"(?P<token>BREAKING CHANGE|[^\s():]+?(?:\([^()\n]+\))?!?)"
                    r"(?P<sep>:| #)[ \t]*(?P<value>.*)")
BREAKING = re.compile(r"BREAKING[ -]CHANGE:[ \t]*(?P<text>.*)")


@dataclasses.dataclass
class Footer:
    token: str
    separator: str
    lines: List[str]          # the value: the first line, then each continuation line


@dataclasses.dataclass
class Commit:
    sha: str
    type: str
    scope: Optional[str]
    subject: str
    breaking_note: Optional[str]   # what the BREAKING CHANGES list says; None if not breaking
    references: List[str]          # issue numbers named by the footers
    release_as: Optional[str]      # the value of a Release-As footer

    @property
    def breaking(self) -> bool:
        return self.breaking_note is not None


def _is_continuation(line: str) -> bool:
    return line[:1] in (" ", "\t")


def find_footers(lines: List[str]) -> Tuple[int, List[Footer]]:
    """Splits a message's lines after the header into body and footers. Returns the index of
    the first footer line (len(lines) when there are none) and the footers."""
    n = len(lines)
    # ok[i]: the lines from i on are footers only. Filled from the end.
    ok = [False] * (n + 1)
    ok[n] = True
    next_start = n
    first = n
    for i in range(n - 1, 0, -1):
        line = lines[i]
        if line == "" or _is_continuation(line):
            continue
        ok[i] = bool(FOOTER.fullmatch(line)) and ok[next_start]
        next_start = i
        if ok[i]:
            first = i
    footers: List[Footer] = []
    for line in lines[first:]:
        if line == "":
            continue
        if _is_continuation(line):
            footers[-1].lines.append(line.lstrip(" \t"))
            continue
        m = FOOTER.fullmatch(line)
        footers.append(Footer(m["token"], m["sep"], [m["value"]]))
    return first, footers


def _issue_reference(footer: Footer) -> Optional[str]:
    has_number_sign = "#" in footer.separator
    issue = ""
    for text in footer.lines:
        if text.startswith("#"):
            has_number_sign = True
            issue = text[1:]
        else:
            issue = text
    if has_number_sign and re.fullmatch(r"[0-9]+", issue):
        return issue
    return None


def parse_commit(sha: str, message: str) -> Optional[Commit]:
    """Parses a commit message; None when its first line is not a Conventional Commit."""
    lines = message.replace("\r\n", "\n").strip().split("\n")
    m = HEADER.fullmatch(lines[0])
    if not m or not m["subject"].strip():
        return None
    subject = m["subject"].rstrip()
    first_footer, footers = find_footers(lines)

    references = []
    release_as = None
    breaking_note = subject if m["bang"] else None
    for footer in footers:
        issue = _issue_reference(footer)
        if issue is not None:
            references.append(issue)
        if footer.token.lower() == "release-as":
            release_as = footer.lines[-1].strip()
    # A BREAKING CHANGE note can be a footer or a paragraph of the body; the last one wins.
    i = 1
    while i < len(lines):
        b = BREAKING.match(lines[i])
        if not b:
            i += 1
            continue
        parts = [b["text"].strip()]
        i += 1
        while i < len(lines) and lines[i].strip():
            if i >= first_footer and not _is_continuation(lines[i]):
                break                   # the next footer
            parts.append(lines[i].strip())
            i += 1
        breaking_note = " ".join(p for p in parts if p) or breaking_note
    return Commit(sha, m["type"], m["scope"], subject, breaking_note, references, release_as)


# --------------------------------------------------------------------------------------------
# The next version

def next_version(last: Optional[Version], commits: List[Commit],
                 config: Config) -> Optional[Version]:
    """The version that the commits since the release `last` make, or None for no release.

    Only commits that show in the changelog make a release. A breaking change bumps the minor
    version below 1.0.0 and the major from 1.0.0 on, a feat the minor, anything else the
    patch. The newest Release-As footer sets the version instead. Without any release yet,
    the version is 0.1.0."""
    if not any(_visible(c, config) for c in commits):
        return None
    for commit in commits:                          # newest first
        if commit.release_as is not None:
            forced = Version.parse(commit.release_as)
            if last is not None and forced <= last:
                raise ReleaseError(f"Release-As: {forced} in {commit.sha[:7]} is not above the "
                                   f"last release, {last}; land a commit with a higher one")
            return forced
    if last is None:
        return INITIAL_VERSION
    known = [c for c in commits if config.section_for(c.type) is not None]
    if any(c.breaking for c in known):
        if last.major == 0:
            return Version(0, last.minor + 1, 0)
        return Version(last.major + 1, 0, 0)
    if any(c.type == "feat" for c in known):
        return Version(last.major, last.minor + 1, 0)
    return Version(last.major, last.minor, last.patch + 1)


def _visible(commit: Commit, config: Config) -> bool:
    section = config.section_for(commit.type)
    return section is not None and (not section.hidden or commit.breaking)


# --------------------------------------------------------------------------------------------
# The changelog section

def _html_escape(text: str) -> str:
    """Escapes < and > outside code spans, so that the changelog shows them as written."""
    return re.sub(r"``[^`].*[^`]``|`[^`]*`|<|>",
                  lambda m: m[0] if len(m[0]) > 1 else ("&lt;" if m[0] == "<" else "&gt;"),
                  text)


def _link_subject(subject: str, url: str, issues: List[str]) -> str:
    """Links #N to the issue or pull request and @name to the GitHub user. Adds the linked
    issue numbers to `issues`."""
    def issue_link(m):
        issues.append(m[1])
        return f"[#{m[1]}]({url}/issues/{m[1]})"
    subject = re.sub(r"(?<!\w)#(\d+)(?!\w)", issue_link, subject)

    def user_link(m):
        if "/" in m[1]:
            return m[0]
        return f"[@{m[1]}](https://github.com/{m[1]})"
    return re.sub(r"(?<!\w)@([a-z0-9](?:-?[a-z0-9/]){0,38})", user_link, subject)


# Close to the order of JavaScript's localeCompare, which sorted the old changelog: case and
# accents only break ties, and spaces and punctuation come before digits and letters.
_PUNCTUATION = "_-,;:!?.'\"()[]{}@*/\\&#%`^+<=>|~$"


def _collation_key(text: str):
    primary = []
    tertiary = []
    for ch in text:
        base = unicodedata.normalize("NFD", ch)[0]
        if ch.isspace():
            primary.append((0, 0, ""))
        elif base.isalpha():
            primary.append((3, 0, base.lower()))
        elif base.isdigit():
            primary.append((2, 0, base))
        else:
            index = _PUNCTUATION.find(ch)
            primary.append((1, index if index >= 0 else len(_PUNCTUATION) + ord(ch), ""))
        tertiary.append(1 if ch.isupper() else 0)
    return (primary, tertiary, text)


def _entry_key(scope: Optional[str], text: str):
    return (scope is None, _collation_key(scope or ""), _collation_key(text))


def render_section(version: Version, previous_tag: Optional[str], date: str,
                   commits: List[Commit], config: Config, repo: str) -> str:
    """The changelog section of a release, in the format of the existing CHANGELOG.md."""
    url = f"https://github.com/{repo}"
    groups = {}                     # section title -> [(sort key, line)], in config order
    for section in config.sections:
        groups.setdefault(section.title, [])
    notes = []
    for commit in commits:
        if not _visible(commit, config):
            continue
        scope = commit.scope if commit.scope not in (None, "", "*") else None
        prefix = f"**{scope}:** " if scope else ""
        issues: List[str] = []
        subject = _link_subject(_html_escape(commit.subject), url, issues)
        line = f"* {prefix}{subject} ([{commit.sha[:7]}]({url}/commit/{commit.sha}))"
        refs = [r for r in commit.references if r not in issues]
        if refs:
            line += ", refs " + " ".join(f"[#{r}]({url}/issues/{r})" for r in refs)
        groups[config.section_for(commit.type).title].append((_entry_key(scope, subject), line))
        if commit.breaking:
            note = re.sub(r"\(#(\d+)\)", lambda m: f"([#{m[1]}]({url}/issues/{m[1]}))",
                          commit.breaking_note, count=1)
            notes.append((_entry_key(scope, note), f"* {prefix}{note}"))

    if previous_tag:
        text = f"## [{version}]({url}/compare/{previous_tag}...{version.tag}) ({date})"
    else:
        text = f"## {version} ({date})"
    gap = "\n\n\n"
    if notes:
        text += gap + "### \u26a0 BREAKING CHANGES\n\n" + "\n".join(n for _, n in sorted(notes))
        gap = "\n\n"
    for title, entries in groups.items():
        if entries:
            text += gap + f"### {title}\n\n" + "\n".join(e for _, e in sorted(entries))
            gap = "\n\n\n"
    return text


_VERSION_HEADING = re.compile(r"\n###? v?[0-9\[]")


def prepend_section(changelog: str, section: str) -> str:
    """CHANGELOG.md with the new section above the newest one."""
    m = _VERSION_HEADING.search(changelog)
    if not m:
        return f"# Changelog\n\n{section}\n" if not changelog.strip() else \
            changelog.rstrip("\n") + f"\n\n{section}\n"
    before, after = changelog[:m.start()], changelog[m.start():]
    return f"{before}\n{section}\n{after}".strip() + "\n"


def changelog_section(changelog: str, version: Version) -> str:
    """The section of `version` in CHANGELOG.md: the GitHub Release's notes."""
    v = re.escape(str(version))
    m = re.search(rf"^###? \[?v?{v}\]?[ (]", changelog, re.M)
    if not m:
        raise ReleaseError(f"{CHANGELOG_FILE} has no section for {version}")
    rest = changelog[m.start():]
    end = _VERSION_HEADING.search(rest)
    return (rest[:end.start()] if end else rest).strip()


def pr_body(config: Config, section: str) -> str:
    return f"{config.pr_header}\n---\n\n\n{section}\n\n---\n{config.pr_footer}"


# --------------------------------------------------------------------------------------------
# Git

def git(*args: str, cwd: str = ROOT, check: bool = True) -> str:
    result = subprocess.run(["git", "-c", "log.showSignature=false", *args], cwd=cwd,
                            capture_output=True, text=True, encoding="utf-8")
    if check and result.returncode != 0:
        raise ReleaseError(f"git {' '.join(args)}: {result.stderr.strip()}")
    return result.stdout


def last_release(cwd: str, rev: str) -> Optional[Tuple[Version, str]]:
    """The highest vX.Y.Z tag reachable from rev, with the commit it points to."""
    tags = [t for t in git("tag", "--merged", rev, "--list", "v*", cwd=cwd).split()
            if TAG_PATTERN.fullmatch(t)]
    if not tags:
        return None
    tag = max(tags, key=Version.parse)
    return Version.parse(tag), git("rev-parse", f"{tag}^{{commit}}", cwd=cwd).strip()


def commits_since(cwd: str, since: Optional[str], rev: str) -> List[Commit]:
    """The Conventional Commits on the first-parent line from rev back to since, newest
    first. Every change reaches main squashed, so these are its pull requests."""
    revs = f"{since}..{rev}" if since else rev
    # -z ends each commit with a NUL, which a commit message cannot contain.
    out = git("log", "--first-parent", "-z", "--format=%H%n%B", revs, cwd=cwd)
    commits = []
    for record in out.split("\0"):
        record = record.lstrip("\n")
        if not record:
            continue
        sha, _, message = record.partition("\n")
        commit = parse_commit(sha, message)
        if commit is None:
            print(f"note: {sha[:7]} is not a Conventional Commit and is left out",
                  file=sys.stderr)
        else:
            commits.append(commit)
    return commits


def _is_ancestor(cwd: str, ancestor: str, descendant: str) -> bool:
    """False also when git does not know one of the commits."""
    return subprocess.run(["git", "merge-base", "--is-ancestor", ancestor, descendant], cwd=cwd,
                          capture_output=True).returncode == 0


def read_file(cwd: str, rev: str, path: str) -> Optional[str]:
    result = subprocess.run(["git", "show", f"{rev}:{path}"], cwd=cwd, capture_output=True,
                            text=True, encoding="utf-8")
    return result.stdout if result.returncode == 0 else None


# --------------------------------------------------------------------------------------------
# What main needs, from git alone

@dataclasses.dataclass
class VersionCommit:
    """The version in version.txt, and the commit that last changed the file."""
    version: Version
    sha: str
    subject: str


@dataclasses.dataclass
class ReleasePR:
    version: Version
    title: str
    body: str
    section: str
    files: Dict[str, str]           # path -> new content
    base_sha: str                   # the main commit the release commit goes on top of
    previous: Optional[str]         # the tag of the last release


def version_commit(cwd: str, rev: str) -> Optional[VersionCommit]:
    text = read_file(cwd, rev, VERSION_FILE)
    if text is None:
        return None
    sha = git("log", "--first-parent", "-1", "--format=%H", rev, "--", VERSION_FILE,
              cwd=cwd).strip()
    subject = git("log", "-1", "--format=%s", sha, cwd=cwd).strip()
    return VersionCommit(Version.parse(text), sha, subject)


def release_notes(cwd: str, merged: VersionCommit) -> str:
    """The notes of a release whose release PR has been merged: its CHANGELOG.md section.
    Fails when the commit that set version.txt is not the merge of that release PR."""
    m = RELEASE_SUBJECT.fullmatch(merged.subject)
    if not m or Version.parse(m[1]) != merged.version:
        raise ReleaseError(
            f"{VERSION_FILE} says {merged.version}, which has no tag yet, but the commit that "
            f"last changed it, {merged.sha[:7]} '{merged.subject}', is not the merge of the "
            f"release PR for {merged.version}. Only the release PR changes {VERSION_FILE}; "
            f"see docs/releasing.md.")
    return changelog_section(read_file(cwd, merged.sha, CHANGELOG_FILE) or "", merged.version)


def release_pr(cwd: str, rev: str, last: Optional[Tuple[Version, str]], config: Config,
               repo: str, date: str) -> Optional[ReleasePR]:
    """The release PR that main at rev needs, or None when nothing since the last release
    `last` (version and commit) goes into the changelog."""
    last_version, last_sha = last if last else (None, None)
    commits = commits_since(cwd, last_sha, rev)
    version = next_version(last_version, commits, config)
    if version is None:
        return None
    previous = last_version.tag if last_version else None
    section = render_section(version, previous, date, commits, config, repo)
    changelog = read_file(cwd, rev, CHANGELOG_FILE) or ""
    files = {VERSION_FILE: f"{version}\n", CHANGELOG_FILE: prepend_section(changelog, section)}
    base_sha = git("rev-parse", f"{rev}^{{commit}}", cwd=cwd).strip()
    return ReleasePR(version, release_title(version), pr_body(config, section), section, files,
                     base_sha, previous)


# --------------------------------------------------------------------------------------------
# GitHub

class _NoRedirects(urllib.request.HTTPRedirectHandler):
    """Turns every redirect into an error, so that the token never goes to another URL."""

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


_OPENER = urllib.request.build_opener(_NoRedirects)


class GitHub:
    def __init__(self, repo: str, token: Optional[str]):
        self.repo = repo
        self.token = token

    def call(self, method: str, path: str, data=None, missing_ok: bool = False):
        url = f"{GITHUB_API}/repos/{self.repo}{path}"
        body = json.dumps(data).encode() if data is not None else None
        request = urllib.request.Request(url, data=body, method=method)
        request.add_header("Accept", "application/vnd.github+json")
        request.add_header("X-GitHub-Api-Version", "2022-11-28")
        request.add_header("User-Agent", "qwerty-os-release-tool")
        if body is not None:
            request.add_header("Content-Type", "application/json")
        if self.token:
            request.add_header("Authorization", f"Bearer {self.token}")
        try:
            with _OPENER.open(request, timeout=60) as response:
                raw = response.read()
        except urllib.error.HTTPError as e:
            with e:
                detail = e.read().decode("utf-8", "replace")
            if e.code == 404 and missing_ok:
                return None
            try:
                detail = json.loads(detail).get("message", detail)
            except ValueError:
                pass
            hint = ""
            if e.code == 401:
                hint = " (has RELEASE_TOKEN expired? see docs/releasing.md)"
            elif 300 <= e.code < 400:
                hint = f" (a redirect to {e.headers.get('Location')}, which is not followed)"
            raise ReleaseError(f"GitHub: {method} {path}: {e.code} {detail}{hint}") from e
        return json.loads(raw) if raw else None

    def ref(self, ref: str) -> Optional[str]:
        """The commit that a ref, such as heads/x or tags/x, points to; None if it does not
        exist."""
        found = self.call("GET", f"/git/ref/{ref}", missing_ok=True)
        if not found:
            return None
        if found["object"]["type"] == "tag":            # an annotated tag
            return self.call("GET", f"/git/tags/{found['object']['sha']}")["object"]["sha"]
        return found["object"]["sha"]

    def has_release(self, tag: str) -> bool:
        return self.call("GET", f"/releases/tags/{urllib.parse.quote(tag)}",
                         missing_ok=True) is not None

    def release_assets(self, tag: str) -> Optional[List[str]]:
        """The names of the files attached to a release; None without a release."""
        found = self.call("GET", f"/releases/tags/{urllib.parse.quote(tag)}", missing_ok=True)
        return [asset["name"] for asset in found.get("assets", [])] if found else None

    def open_release_pr(self) -> Optional[dict]:
        owner = self.repo.split("/")[0]
        query = urllib.parse.urlencode({"state": "open", "base": BASE_BRANCH,
                                        "head": f"{owner}:{RELEASE_BRANCH}"})
        found = self.call("GET", f"/pulls?{query}")
        return found[0] if found else None

    def branch_has(self, sha: str, plan: ReleasePR) -> bool:
        """Whether the commit sha is already the release commit that plan describes."""
        commit = self.call("GET", f"/git/commits/{sha}")
        if [p["sha"] for p in commit["parents"]] != [plan.base_sha] or \
                commit["message"].strip() != plan.title:
            return False
        for path, content in plan.files.items():
            query = urllib.parse.urlencode({"ref": sha})
            found = self.call("GET", f"/contents/{urllib.parse.quote(path)}?{query}",
                              missing_ok=True)
            if not found or base64.b64decode(found["content"]).decode("utf-8") != content:
                return False
        return True


class Offline:
    """Stands in for GitHub in --offline dry runs: the local tags are the released versions,
    and there is no release branch or pull request."""

    def __init__(self, cwd: str):
        self.cwd = cwd

    def ref(self, ref: str) -> Optional[str]:
        if not ref.startswith("tags/"):
            return None
        out = git("rev-parse", "-q", "--verify", f"refs/{ref}^{{commit}}", cwd=self.cwd,
                  check=False).strip()
        return out or None

    def has_release(self, tag: str) -> bool:
        return self.ref(f"tags/{tag}") is not None

    def release_assets(self, tag: str) -> Optional[List[str]]:
        return None

    def open_release_pr(self) -> Optional[dict]:
        return None

    def branch_has(self, sha: str, plan: ReleasePR) -> bool:
        return False


# --------------------------------------------------------------------------------------------
# run

class Actions:
    """Carries out changes on GitHub, or with dry_run only prints them."""

    def __init__(self, dry_run: bool):
        self.dry_run = dry_run

    def __call__(self, what: str, details: str = "") -> bool:
        """Announces a change; True when it is to be carried out."""
        prefix = "[dry run] Would " if self.dry_run else ""
        text = what if not self.dry_run else what[0].lower() + what[1:]
        print(f"{prefix}{text}" + (f"\n\n{details}\n" if details else ""))
        return not self.dry_run


def run(cwd: str, config: Config, repo: str, date: str, dry_run: bool, gh,
        on_outputs: Callable[[Dict[str, str]], None] = lambda outputs: None,
        manual: bool = False) -> Dict[str, str]:
    """Brings GitHub in line with main at HEAD; returns the outputs for the publish job.

    on_outputs gets the outputs as soon as the release step is done, before the release PR
    step, so that publish runs even if that step fails. A manual run also hands the current
    release to publish when it has no SHA256SUMS yet, e.g. after a cancelled run."""
    act = Actions(dry_run)
    outputs = {"release_created": "false", "tag_name": "", "version": ""}
    head = git("rev-parse", "HEAD^{commit}", cwd=cwd).strip()
    last = last_release(cwd, "HEAD")

    # 1. A merged release PR: tag its commit and create the GitHub Release.
    merged = version_commit(cwd, "HEAD")
    if merged is not None:
        tag = merged.version.tag
        tagged = gh.ref(f"tags/{tag}")
        if tagged is not None and tagged != merged.sha:
            # version.txt changed after the release without naming a new version, e.g. a
            # revert of a bad change or the same version rewritten: the tag marks the release.
            print(f"note: {VERSION_FILE} was last changed by {merged.sha[:7]}, after {tag} "
                  f"({tagged[:7]})")
            merged = VersionCommit(merged.version, tagged,
                                   git("log", "-1", "--format=%s", tagged, cwd=cwd).strip())
        released = gh.has_release(tag)
        if tagged is None or not released:
            notes = release_notes(cwd, merged)
            print(f"The release PR for {merged.version} was merged in {merged.sha[:7]}.")
            if tagged is None and act(f"Create tag {tag} on {merged.sha}"):
                gh.call("POST", "/git/refs", {"ref": f"refs/tags/{tag}", "sha": merged.sha})
            if not released and act(f"Create the GitHub Release {tag} with these notes:", notes):
                created = gh.call("POST", "/releases", {
                    "tag_name": tag, "name": tag, "body": notes,
                    "draft": False, "prerelease": False})
                print(f"Created {created['html_url']}")
            if not dry_run:
                outputs = {"release_created": "true", "tag_name": tag,
                           "version": str(merged.version)}
            if last is None or merged.version > last[0]:
                last = (merged.version, merged.sha)
        else:
            print(f"{tag} is tagged and released.")
            if manual:
                assets = gh.release_assets(tag)
                if assets is not None and "SHA256SUMS" not in assets and \
                        act(f"Hand {tag} to publish: its release has no SHA256SUMS yet"):
                    outputs = {"release_created": "true", "tag_name": tag,
                               "version": str(merged.version)}
    on_outputs(outputs)

    # A run for an older commit of main, such as a re-run, must not move release/next back.
    if not dry_run:
        tip = gh.ref(f"heads/{BASE_BRANCH}")
        if tip is not None and tip != head and _is_ancestor(cwd, head, tip):
            print(f"note: {BASE_BRANCH} has moved on from {head[:7]} to {tip[:7]}; the run for "
                  f"{tip[:7]} updates the release PR")
            return outputs

    # 2. The release PR for what main has since the last release.
    plan = release_pr(cwd, "HEAD", last, config, repo, date)
    pr = gh.open_release_pr()
    branch = gh.ref(f"heads/{RELEASE_BRANCH}")
    if plan is None:
        print(f"Nothing to release since {last[0].tag if last else 'the first commit'}.")
        if pr is not None and act(f"Close release PR #{pr['number']}: nothing to release"):
            gh.call("PATCH", f"/pulls/{pr['number']}", {"state": "closed"})
        if branch is not None and act(f"Delete the branch {RELEASE_BRANCH}"):
            gh.call("DELETE", f"/git/refs/heads/{RELEASE_BRANCH}")
        return outputs

    print(f"Next release: {plan.version}, after {plan.previous or 'no release'}.")
    if branch is not None and gh.branch_has(branch, plan):
        print(f"{RELEASE_BRANCH} already has the release commit.")
    elif act(f"Commit '{plan.title}' on top of {BASE_BRANCH} ({plan.base_sha[:7]}), "
             f"changing {' and '.join(plan.files)}, and point {RELEASE_BRANCH} at it. "
             f"The new section:", plan.section):
        base_tree = git("rev-parse", f"{plan.base_sha}^{{tree}}", cwd=cwd).strip()
        tree = gh.call("POST", "/git/trees", {"base_tree": base_tree, "tree": [
            {"path": path, "mode": "100644", "type": "blob", "content": content}
            for path, content in plan.files.items()]})["sha"]
        # No author or committer: GitHub fills in the owner of the token for both.
        commit = gh.call("POST", "/git/commits", {
            "message": plan.title, "tree": tree, "parents": [plan.base_sha]})["sha"]
        if branch is None:
            gh.call("POST", "/git/refs", {"ref": f"refs/heads/{RELEASE_BRANCH}", "sha": commit})
        else:
            gh.call("PATCH", f"/git/refs/heads/{RELEASE_BRANCH}", {"sha": commit, "force": True})
        print(f"{RELEASE_BRANCH} is now {commit[:7]}.")

    if pr is None:
        if act(f"Open the release PR '{plan.title}' from {RELEASE_BRANCH}, described as:",
               plan.body):
            created = gh.call("POST", "/pulls", {"title": plan.title, "head": RELEASE_BRANCH,
                                                 "base": BASE_BRANCH, "body": plan.body})
            print(f"Opened {created['html_url']}")
    elif pr["title"] == plan.title and \
            (pr.get("body") or "").replace("\r\n", "\n") == plan.body:
        print(f"Release PR #{pr['number']} is up to date.")
    elif act(f"Update release PR #{pr['number']} to '{plan.title}', described as:", plan.body):
        gh.call("PATCH", f"/pulls/{pr['number']}", {"title": plan.title, "body": plan.body})
    return outputs


# --------------------------------------------------------------------------------------------
# Command line

def default_repo(cwd: str) -> str:
    if os.environ.get("GITHUB_REPOSITORY"):
        return os.environ["GITHUB_REPOSITORY"]
    url = git("remote", "get-url", "origin", cwd=cwd, check=False).strip()
    m = re.search(r"github\.com[:/]([^/]+/[^/]+?)(?:\.git)?$", url)
    return m[1] if m else DEFAULT_REPO


def main(argv: Optional[List[str]] = None) -> int:
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("-C", dest="cwd", default=ROOT,
                        help="the repository (default: the one this script is in)")
    common.add_argument("--repo", help="owner/name on GitHub (default: GITHUB_REPOSITORY, "
                                       "else the origin remote)")
    common.add_argument("--date", help="the release date, YYYY-MM-DD (default: today, UTC)")
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    p_run = commands.add_parser("run", parents=[common],
                                help="tag a merged release PR and open or update the next one")
    p_run.add_argument("--dry-run", action="store_true", help="only print what would change")
    p_run.add_argument("--offline", action="store_true",
                       help="with --dry-run: read nothing from GitHub")
    p_log = commands.add_parser("changelog", parents=[common],
                                help="print the changelog section for a range of commits")
    p_log.add_argument("--from", dest="since",
                       help="the tag of the last release (default: the highest one before --to)")
    p_log.add_argument("--to", default="HEAD", help="the newest commit (default: HEAD)")
    p_log.add_argument("--version", help="the version (default: the next one)")
    p_notes = commands.add_parser("notes", parents=[common],
                                  help="print the CHANGELOG.md section of a version")
    p_notes.add_argument("version")
    args = parser.parse_args(argv)

    cwd = args.cwd
    date = args.date or datetime.datetime.now(datetime.timezone.utc).date().isoformat()
    try:
        repo = args.repo or default_repo(cwd)
        config = load_config(os.path.join(cwd, CONFIG_FILE))
        if args.command == "run":
            return _run_command(args, cwd, config, repo, date)
        if args.command == "changelog":
            return _changelog_command(args, cwd, config, repo, date)
        changelog = read_file(cwd, "HEAD", CHANGELOG_FILE) or ""
        print(changelog_section(changelog, Version.parse(args.version)))
        return 0
    except ReleaseError as e:
        print(f"error: {e}", file=sys.stderr)
        if os.environ.get("GITHUB_ACTIONS"):
            print(f"::error::{e}")
        return 1


def _run_command(args, cwd: str, config: Config, repo: str, date: str) -> int:
    token = os.environ.get("RELEASE_TOKEN") or None
    if args.offline and not args.dry_run:
        raise ReleaseError("--offline works only with --dry-run")
    if not args.dry_run:
        if not token:
            raise ReleaseError("RELEASE_TOKEN is not set; see docs/releasing.md")
        ref = os.environ.get("GITHUB_REF")
        if ref and ref != f"refs/heads/{BASE_BRANCH}":
            raise ReleaseError(f"releases are made from {BASE_BRANCH}, not {ref}; "
                               f"elsewhere, use a dry run")
    gh = Offline(cwd) if args.offline else GitHub(repo, token)

    def write_outputs(outputs: Dict[str, str]) -> None:
        print("Outputs: " + ", ".join(f"{k}={v}" for k, v in outputs.items()))
        if os.environ.get("GITHUB_OUTPUT"):
            with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as f:
                for key, value in outputs.items():
                    f.write(f"{key}={value}\n")

    run(cwd, config, repo, date, args.dry_run, gh, on_outputs=write_outputs,
        manual=os.environ.get("GITHUB_EVENT_NAME") == "workflow_dispatch")
    return 0


def _changelog_command(args, cwd: str, config: Config, repo: str, date: str) -> int:
    to = git("rev-parse", f"{args.to}^{{commit}}", cwd=cwd).strip()
    if args.since:
        last = (Version.parse(args.since),
                git("rev-parse", f"{args.since}^{{commit}}", cwd=cwd).strip())
    else:
        last = last_release(cwd, to)
        if last is not None and last[1] == to:         # --to is a release: the one before it
            parents = git("rev-list", "--parents", "-n", "1", to, cwd=cwd).split()[1:]
            last = last_release(cwd, parents[0]) if parents else None
    commits = commits_since(cwd, last[1] if last else None, to)
    version = Version.parse(args.version) if args.version else \
        next_version(last[0] if last else None, commits, config)
    if version is None:
        print("Nothing to release.", file=sys.stderr)
        return 1
    print(render_section(version, last[0].tag if last else None, date, commits, config, repo))
    return 0


if __name__ == "__main__":
    sys.exit(main())
