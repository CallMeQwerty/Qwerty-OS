#!/usr/bin/env python3
"""Tests for tools/release.py: `make release-test`, or `python3 -m unittest discover -s tools`.

ChangelogReproductionTest rebuilds the CHANGELOG.md sections of v0.1.0, v0.2.0 and v0.3.0
from the git history, so it needs the whole history and the tags: a full clone, or
`fetch-depth: 0` in CI. The other tests build small repositories in a temporary directory.
"""

import contextlib
import io
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True                          # no __pycache__ in tools/

import release  # noqa: E402

ROOT = release.ROOT
REPO = "CallMeQwerty/Qwerty-OS"
URL = f"https://github.com/{REPO}"
CONFIG = release.load_config(os.path.join(ROOT, release.CONFIG_FILE))


def parse(message, sha="a" * 64):
    return release.parse_commit(sha, message)


class ChangelogReproductionTest(unittest.TestCase):
    """The sections the previous release tool wrote, rebuilt from the same commits. The date
    comes from the section itself: it is the day the release PR was last updated, which git
    does not record."""

    @classmethod
    def setUpClass(cls):
        missing = [t for t in ("v0.1.0", "v0.2.0", "v0.3.0")
                   if subprocess.run(["git", "rev-parse", "-q", "--verify", f"refs/tags/{t}"],
                                     cwd=ROOT, capture_output=True).returncode != 0]
        if missing:
            raise AssertionError(f"tags {', '.join(missing)} are missing: these tests need the "
                                 f"whole history (git fetch --tags --unshallow)")
        with open(os.path.join(ROOT, release.CHANGELOG_FILE), encoding="utf-8") as f:
            cls.changelog = f.read()

    def check(self, previous, tag):
        version = release.Version.parse(tag)
        expected = release.changelog_section(self.changelog, version)
        date = re.search(r"\((\d{4}-\d\d-\d\d)\)$", expected.split("\n")[0])[1]
        last = (release.Version.parse(previous),
                release.git("rev-parse", f"{previous}^{{commit}}").strip()) if previous else None
        with contextlib.redirect_stderr(io.StringIO()):     # "Initial commit" is left out
            commits = release.commits_since(ROOT, last[1] if last else None, tag)
        self.assertEqual(release.next_version(last[0] if last else None, commits, CONFIG),
                         version)
        actual = release.render_section(version, previous, date, commits, CONFIG, REPO)
        self.assertEqual(actual, expected)

    def test_v0_1_0_the_first_release(self):
        self.check(None, "v0.1.0")

    def test_v0_2_0(self):
        self.check("v0.1.0", "v0.2.0")

    def test_v0_3_0(self):
        self.check("v0.2.0", "v0.3.0")


class ParseCommitTest(unittest.TestCase):
    def test_header(self):
        c = parse("feat(gui): add a start menu and app launcher (#96)\n\nBody.")
        self.assertEqual((c.type, c.scope, c.subject, c.breaking),
                         ("feat", "gui", "add a start menu and app launcher (#96)", False))
        c = parse("docs: describe the boot sequence")
        self.assertEqual((c.type, c.scope, c.subject), ("docs", None, "describe the boot sequence"))

    def test_not_conventional(self):
        self.assertIsNone(parse("Initial commit"))
        self.assertIsNone(parse("Merge pull request #1 from x/y"))
        self.assertIsNone(parse("feat: "))

    def test_footers_in_several_paragraphs(self):
        # 8861d11, #100
        c = parse("fix(gui): x (#100)\n\nBody text.\n\nRefs #96\n\nCloses #99\n")
        self.assertEqual(c.references, ["96", "99"])

    def test_footer_with_colon(self):
        self.assertEqual(parse("fix: x\n\nRefs: #12").references, ["12"])
        self.assertEqual(parse("fix: x\n\nRefs: 12").references, [])

    def test_only_single_issue_numbers_count(self):
        # 56ac353, #83: a list of issues is not a reference.
        self.assertEqual(parse("docs: x (#83)\n\nText.\n\nRefs #11, #41, #65").references, [])
        # f4f7e57, #90
        self.assertEqual(parse("refactor: x\n\nRefs #9. The features land later.").references,
                         [])

    def test_footer_followed_by_text_is_body(self):
        # 46ece52, #96: the first "footer" goes on with an unindented line, so it is body.
        c = parse("feat(gui): x (#96)\n\nText.\n\nRefs #9 (the review notes on PR 90,\n"
                  "the button limit and a popup layer).\n\nCloses #10")
        self.assertEqual(c.references, ["10"])

    def test_footer_like_lines_in_the_body(self):
        # ca77ba6, #97: "scenarios: ..." starts a body line.
        c = parse("feat(gui): x (#97)\n\nThe new ones come from three new\nscenarios: `a`, `b` "
                  "and\n`c`. More text.\n\nThe architecture doc says so. Refs #103\n\nCloses #8")
        self.assertEqual(c.references, ["8"])

    def test_continuation_lines(self):
        first, footers = release.find_footers(
            ["fix: x", "", "Refs #1", "Note: one", "  two", "", "    three"])
        self.assertEqual(first, 2)
        self.assertEqual([(f.token, f.lines) for f in footers],
                         [("Refs", ["1"]), ("Note", ["one", "two", "three"])])

    def test_no_footers(self):
        self.assertEqual(release.find_footers(["fix: x", "", "Body.", "More body."]), (4, []))

    def test_breaking_change_with_bang(self):
        c = parse("feat(gui)!: pass window events through a queue (#120)")
        self.assertEqual(c.breaking_note, "pass window events through a queue (#120)")

    def test_breaking_change_footer(self):
        c = parse("feat(gui)!: x\n\nBody.\n\nBREAKING CHANGE: apps must handle\n  WM_CLOSE.\n"
                  "Closes #5")
        self.assertEqual(c.breaking_note, "apps must handle WM_CLOSE.")
        self.assertEqual(c.references, ["5"])
        c = parse("fix: x\n\nBREAKING-CHANGE: the old name is gone")
        self.assertEqual(c.breaking_note, "the old name is gone")

    def test_breaking_change_in_the_body(self):
        c = parse("refactor: x\n\nBREAKING CHANGE: the heap moved\nto 0xc0000000.\n\nMore.")
        self.assertEqual(c.breaking_note, "the heap moved to 0xc0000000.")
        self.assertIsNone(parse("fix: x\n\nBREAKING CHANGE:\n\nRefs #1").breaking_note)

    def test_release_as(self):
        self.assertEqual(parse("chore: go 1.0\n\nText.\n\nRelease-As: 1.0.0").release_as, "1.0.0")
        self.assertEqual(parse("fix: x\n\nrelease-as: 0.9.0\nRefs #4").release_as, "0.9.0")
        self.assertIsNone(parse("fix: x\n\nRelease-As: 1.0.0\nand more text").release_as)


def commit(type_, subject, sha="0" * 64, **kw):
    fields = dict(scope=None, breaking_note=None, references=[], release_as=None)
    fields.update(kw)
    return release.Commit(sha, type_, fields["scope"], subject, fields["breaking_note"],
                          fields["references"], fields["release_as"])


class NextVersionTest(unittest.TestCase):
    def next(self, last, *commits):
        return release.next_version(release.Version.parse(last) if last else None,
                                    list(commits), CONFIG)

    def test_bumps(self):
        V = release.Version.parse
        self.assertEqual(self.next("0.3.0", commit("fix", "x")), V("0.3.1"))
        for t in ("perf", "revert", "docs", "refactor", "build"):
            self.assertEqual(self.next("0.3.1", commit(t, "x")), V("0.3.2"), t)
        self.assertEqual(self.next("0.3.1", commit("fix", "x"), commit("feat", "y")), V("0.4.0"))
        self.assertEqual(self.next("1.3.1", commit("feat", "y")), V("1.4.0"))
        breaking = commit("fix", "x", breaking_note="x")
        self.assertEqual(self.next("0.3.1", breaking), V("0.4.0"))
        self.assertEqual(self.next("1.3.1", breaking), V("2.0.0"))
        self.assertEqual(self.next("0.3.1", commit("chore", "x", breaking_note="x")), V("0.4.0"))

    def test_no_release(self):
        for t in ("chore", "ci", "test", "style"):
            self.assertIsNone(self.next("0.3.0", commit(t, "x")), t)
        self.assertIsNone(self.next("0.3.0"))
        self.assertIsNone(self.next("0.3.0", commit("unknown", "x")))
        self.assertIsNone(self.next("0.3.0", commit("ci", "x", release_as="1.0.0")))

    def test_first_release(self):
        self.assertEqual(self.next(None, commit("feat", "x", breaking_note="x")),
                         release.Version(0, 1, 0))

    def test_release_as(self):
        V = release.Version.parse
        self.assertEqual(self.next("0.9.2", commit("fix", "x", release_as="1.0.0")), V("1.0.0"))
        # The newest one wins; commits come newest first.
        self.assertEqual(self.next("0.9.2", commit("fix", "x", release_as="1.1.0"),
                                   commit("docs", "y", release_as="1.0.0")), V("1.1.0"))
        with self.assertRaises(release.ReleaseError):
            self.next("0.9.2", commit("fix", "x", release_as="0.9.2"))
        with self.assertRaises(release.ReleaseError):
            self.next("0.9.2", commit("fix", "x", release_as="one"))


class RenderTest(unittest.TestCase):
    def render(self, commits, previous="v0.3.0", version="0.4.0"):
        return release.render_section(release.Version.parse(version), previous, "2027-01-02",
                                      commits, CONFIG, REPO)

    def test_entries_and_order(self):
        sha = "94f6a435b41321b97fc5691a1b70c49c6753d8eebf1b8840f3d680726b463913"
        text = self.render([
            commit("ci", "hidden"),
            commit("docs", "rewrite README (#51)", sha="2" * 64),
            commit("docs", "add UI design guidelines (#55)", sha="1" * 64, scope=None),
            commit("fix", "b (#3)", sha="3" * 64, scope="kernel"),
            commit("feat", "add the settings app (#101)", sha=sha, scope="apps",
                   references=["11", "101"]),
            commit("feat", "a", sha="4" * 64, scope="gui"),
            commit("feat", "z", sha="5" * 64),
        ])
        self.assertEqual(text, "\n".join([
            f"## [0.4.0]({URL}/compare/v0.3.0...v0.4.0) (2027-01-02)", "", "",
            "### Features", "",
            f"* **apps:** add the settings app ([#101]({URL}/issues/101)) "
            f"([94f6a43]({URL}/commit/{sha})), refs [#11]({URL}/issues/11)",
            f"* **gui:** a ([4444444]({URL}/commit/{'4' * 64}))",
            f"* z ([5555555]({URL}/commit/{'5' * 64}))", "", "",
            "### Bug Fixes", "",
            f"* **kernel:** b ([#3]({URL}/issues/3)) ([3333333]({URL}/commit/{'3' * 64}))", "", "",
            "### Documentation", "",
            f"* add UI design guidelines ([#55]({URL}/issues/55)) "
            f"([1111111]({URL}/commit/{'1' * 64}))",
            f"* rewrite README ([#51]({URL}/issues/51)) ([2222222]({URL}/commit/{'2' * 64}))",
        ]))

    def test_first_release_header(self):
        text = self.render([commit("feat", "x")], previous=None, version="0.1.0")
        self.assertTrue(text.startswith("## 0.1.0 (2027-01-02)\n\n\n### Features\n\n* x "))

    def test_breaking_changes(self):
        text = self.render([
            commit("feat", "pass events through a queue (#120)", scope="gui",
                   breaking_note="pass events through a queue (#120)"),
            commit("chore", "drop the old config", breaking_note="the old config is gone"),
        ])
        self.assertIn("(2027-01-02)\n\n\n### \u26a0 BREAKING CHANGES\n\n"
                      f"* **gui:** pass events through a queue ([#120]({URL}/issues/120))\n"
                      "* the old config is gone\n\n### Features\n\n* **gui:** pass", text)
        self.assertIn("\n\n\n### Miscellaneous Chores\n\n* drop the old config ([", text)

    def test_escapes_and_mentions(self):
        text = self.render([commit("fix", "keep <b> but not `<b>`, thanks @someone")])
        self.assertIn("* keep &lt;b&gt; but not `<b>`, thanks [@someone](https://github.com/"
                      "someone) ([", text)


class ChangelogFileTest(unittest.TestCase):
    def test_prepend(self):
        old = "# Changelog\n\n## [0.3.0](u) (2026-12-21)\n\n\n### Features\n\n* x\n"
        self.assertEqual(release.prepend_section(old, "## [0.4.0](u) (d)\n\n\n### F\n\n* y"),
                         "# Changelog\n\n## [0.4.0](u) (d)\n\n\n### F\n\n* y\n\n"
                         "## [0.3.0](u) (2026-12-21)\n\n\n### Features\n\n* x\n")
        self.assertEqual(release.prepend_section("", "## 0.1.0 (d)"),
                         "# Changelog\n\n## 0.1.0 (d)\n")

    def test_section(self):
        text = "# Changelog\n\n## [0.2.0](u) (d)\n\n\n### F\n\n* y\n\n## 0.1.0 (d)\n\n\n* x\n"
        V = release.Version.parse
        self.assertEqual(release.changelog_section(text, V("0.2.0")),
                         "## [0.2.0](u) (d)\n\n\n### F\n\n* y")
        self.assertEqual(release.changelog_section(text, V("0.1.0")), "## 0.1.0 (d)\n\n\n* x")
        with self.assertRaises(release.ReleaseError):
            release.changelog_section(text, V("0.3.0"))

    def test_pr_body(self):
        body = release.pr_body(CONFIG, "## [0.4.0](u) (d)\n\n\n### F\n\n* y")
        self.assertEqual(body, f"{CONFIG.pr_header}\n---\n\n\n## [0.4.0](u) (d)\n\n\n### F\n\n"
                               f"* y\n\n---\n{CONFIG.pr_footer}")


class FakeGitHub:
    """Records the changes run() makes, and answers its questions from a few fields."""

    def __init__(self, tags=(), releases=(), branch=None, pr=None, branch_has=False):
        self.tags = dict(tags)
        self.releases = set(releases)
        self.branch = branch
        self.pr = pr
        self.branch_up_to_date = branch_has
        self.calls = []

    def ref(self, ref):
        if ref.startswith("tags/"):
            return self.tags.get(ref[5:])
        return self.branch

    def has_release(self, tag):
        return tag in self.releases

    def open_release_pr(self):
        return self.pr

    def branch_has(self, sha, plan):
        return self.branch_up_to_date

    def call(self, method, path, data=None, missing_ok=False):
        self.calls.append((method, path, data))
        return {"sha": f"new-{len(self.calls)}", "html_url": "https://example.invalid/1"}


class RepositoryTest(unittest.TestCase):
    """Runs the tool on throwaway repositories, with the same SHA-256 object format as ours."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="release-test-")
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        empty = os.path.join(self.dir, "gitconfig")
        open(empty, "w").close()
        patch = mock.patch.dict(os.environ, {
            "GIT_CONFIG_GLOBAL": empty, "GIT_CONFIG_NOSYSTEM": "1",
            "GIT_AUTHOR_NAME": "Owner", "GIT_AUTHOR_EMAIL": "owner@example.invalid",
            "GIT_COMMITTER_NAME": "Owner", "GIT_COMMITTER_EMAIL": "owner@example.invalid"})
        patch.start()
        self.addCleanup(patch.stop)
        self.repo = os.path.join(self.dir, "repo")
        self.git("init", "-q", "--object-format=sha256", "-b", "main", self.repo, cwd=self.dir)
        self.write(release.CHANGELOG_FILE, "# Changelog\n\n## [0.3.0](u) (2026-12-21)\n\n\n"
                                           "### Features\n\n* x\n")
        self.write(release.VERSION_FILE, "0.3.0\n")
        self.commit("chore(main): release 0.3.0 (#85)", "Release of Qwerty OS.")
        self.git("tag", "v0.3.0")

    def git(self, *args, cwd=None):
        return subprocess.run(["git", *args], cwd=cwd or self.repo, check=True,
                              capture_output=True, text=True).stdout.strip()

    def write(self, path, text):
        with open(os.path.join(self.repo, path), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    def commit(self, subject, body=""):
        self.git("add", "-A")
        self.git("commit", "-q", "--allow-empty", "-m", subject, *(["-m", body] if body else []))
        return self.git("rev-parse", "HEAD")

    def run_tool(self, gh, dry_run=False):
        self.output = io.StringIO()
        with contextlib.redirect_stdout(self.output):
            return release.run(self.repo, CONFIG, REPO, "2027-01-02", dry_run, gh)

    def land_feature_and_fix(self):
        feat = self.commit("feat(gui): add a clock to the taskbar (#110)", "Text.\n\nCloses #20")
        fix = self.commit("fix(kernel): stop leaking page frames (#111)")
        self.commit("ci: cache the apt packages (#112)")
        return feat, fix

    def test_release_pr_for_a_feature_and_a_fix(self):
        feat, fix = self.land_feature_and_fix()
        head = self.git("rev-parse", "HEAD")
        self.assertEqual(len(head), 64)
        plan = release.release_pr(self.repo, "HEAD", release.last_release(self.repo, "HEAD"),
                                  CONFIG, REPO, "2027-01-02")
        section = "\n".join([
            f"## [0.4.0]({URL}/compare/v0.3.0...v0.4.0) (2027-01-02)", "", "",
            "### Features", "",
            f"* **gui:** add a clock to the taskbar ([#110]({URL}/issues/110)) "
            f"([{feat[:7]}]({URL}/commit/{feat})), refs [#20]({URL}/issues/20)", "", "",
            "### Bug Fixes", "",
            f"* **kernel:** stop leaking page frames ([#111]({URL}/issues/111)) "
            f"([{fix[:7]}]({URL}/commit/{fix}))"])
        self.assertEqual((plan.version, plan.title, plan.base_sha, plan.section),
                         (release.Version(0, 4, 0), "chore(main): release 0.4.0", head, section))
        self.assertEqual(plan.files, {
            "version.txt": "0.4.0\n",
            "CHANGELOG.md": f"# Changelog\n\n{section}\n\n## [0.3.0](u) (2026-12-21)\n\n\n"
                            "### Features\n\n* x\n"})
        self.assertEqual(plan.body, release.pr_body(CONFIG, section))

    def test_run_opens_the_release_pr(self):
        self.land_feature_and_fix()
        head = self.git("rev-parse", "HEAD")
        gh = FakeGitHub(tags={"v0.3.0": self.git("rev-parse", "v0.3.0")}, releases={"v0.3.0"})
        outputs = self.run_tool(gh)
        self.assertEqual(outputs["release_created"], "false")
        self.assertEqual([(m, p) for m, p, _ in gh.calls], [
            ("POST", "/git/trees"), ("POST", "/git/commits"), ("POST", "/git/refs"),
            ("POST", "/pulls")])
        self.assertEqual(gh.calls[0][2]["base_tree"], self.git("rev-parse", "HEAD^{tree}"))
        self.assertEqual(gh.calls[1][2], {"message": "chore(main): release 0.4.0",
                                          "tree": "new-1", "parents": [head]})
        self.assertNotIn("author", gh.calls[1][2])
        self.assertEqual(gh.calls[2][2], {"ref": "refs/heads/release/next", "sha": "new-2"})
        self.assertEqual(gh.calls[3][2]["head"], "release/next")
        self.assertEqual(gh.calls[3][2]["title"], "chore(main): release 0.4.0")

    def test_run_updates_the_open_release_pr(self):
        self.land_feature_and_fix()
        gh = FakeGitHub(tags={"v0.3.0": self.git("rev-parse", "v0.3.0")}, releases={"v0.3.0"},
                        branch="b" * 64, pr={"number": 7, "title": "chore(main): release 0.3.1",
                                             "body": "old"})
        self.run_tool(gh)
        self.assertEqual([(m, p) for m, p, _ in gh.calls], [
            ("POST", "/git/trees"), ("POST", "/git/commits"),
            ("PATCH", "/git/refs/heads/release/next"), ("PATCH", "/pulls/7")])
        self.assertEqual(gh.calls[2][2], {"sha": "new-2", "force": True})
        self.assertEqual(gh.calls[3][2]["title"], "chore(main): release 0.4.0")

    def test_run_leaves_an_up_to_date_release_pr_alone(self):
        self.land_feature_and_fix()
        plan = release.release_pr(self.repo, "HEAD", release.last_release(self.repo, "HEAD"),
                                  CONFIG, REPO, "2027-01-02")
        gh = FakeGitHub(tags={"v0.3.0": self.git("rev-parse", "v0.3.0")}, releases={"v0.3.0"},
                        branch="b" * 64, branch_has=True,
                        pr={"number": 7, "title": plan.title, "body": plan.body})
        self.run_tool(gh)
        self.assertEqual(gh.calls, [])

    def test_dry_run_changes_nothing(self):
        self.land_feature_and_fix()
        gh = FakeGitHub(tags={"v0.3.0": self.git("rev-parse", "v0.3.0")}, releases={"v0.3.0"})
        self.run_tool(gh, dry_run=True)
        self.assertEqual(gh.calls, [])
        self.assertIn("[dry run] Would open the release PR 'chore(main): release 0.4.0'",
                      self.output.getvalue())

    def test_nothing_to_release_removes_a_left_over_branch(self):
        self.commit("ci: cache the apt packages (#112)")
        gh = FakeGitHub(tags={"v0.3.0": self.git("rev-parse", "v0.3.0")}, releases={"v0.3.0"},
                        branch="b" * 64)
        self.assertEqual(self.run_tool(gh)["release_created"], "false")
        self.assertEqual(gh.calls, [("DELETE", "/git/refs/heads/release/next", None)])
        gh = FakeGitHub(tags={"v0.3.0": self.git("rev-parse", "v0.3.0")}, releases={"v0.3.0"})
        self.run_tool(gh)
        self.assertEqual(gh.calls, [])

    def merge_release_pr(self):
        plan = release.release_pr(self.repo, "HEAD", release.last_release(self.repo, "HEAD"),
                                  CONFIG, REPO, "2027-01-02")
        for path, content in plan.files.items():
            self.write(path, content)
        return plan, self.commit(f"{plan.title} (#113)", plan.body)

    def test_run_tags_a_merged_release_pr(self):
        self.land_feature_and_fix()
        plan, merge = self.merge_release_pr()
        gh = FakeGitHub(tags={"v0.3.0": self.git("rev-parse", "v0.3.0")}, releases={"v0.3.0"},
                        branch="b" * 64)
        outputs = self.run_tool(gh)
        self.assertEqual(outputs, {"release_created": "true", "tag_name": "v0.4.0",
                                   "version": "0.4.0"})
        self.assertEqual(gh.calls, [
            ("POST", "/git/refs", {"ref": "refs/tags/v0.4.0", "sha": merge}),
            ("POST", "/releases", {"tag_name": "v0.4.0", "name": "v0.4.0", "body": plan.section,
                                   "draft": False, "prerelease": False}),
            ("DELETE", "/git/refs/heads/release/next", None)])

    def test_run_tags_a_release_merged_before_more_commits(self):
        # The run for the merge did not happen, e.g. cancelled: the next push tags it, and
        # opens the next release PR from the release commit on.
        self.land_feature_and_fix()
        _, merge = self.merge_release_pr()
        self.commit("fix(gui): keep the clock on screen (#114)")
        gh = FakeGitHub(tags={"v0.3.0": self.git("rev-parse", "v0.3.0")}, releases={"v0.3.0"})
        outputs = self.run_tool(gh)
        self.assertEqual(outputs["tag_name"], "v0.4.0")
        self.assertEqual(gh.calls[0][2], {"ref": "refs/tags/v0.4.0", "sha": merge})
        self.assertEqual(gh.calls[-1][1], "/pulls")
        self.assertEqual(gh.calls[-1][2]["title"], "chore(main): release 0.4.1")
        self.assertIn(f"{URL}/compare/v0.4.0...v0.4.1", gh.calls[-1][2]["body"])

    def test_run_finishes_a_release_without_github_release(self):
        self.land_feature_and_fix()
        _, merge = self.merge_release_pr()
        gh = FakeGitHub(tags={"v0.3.0": "x", "v0.4.0": merge}, releases={"v0.3.0"})
        self.assertEqual(self.run_tool(gh)["release_created"], "true")
        self.assertEqual([(m, p) for m, p, _ in gh.calls], [("POST", "/releases")])

    def test_version_file_changed_outside_a_release_pr(self):
        self.write(release.VERSION_FILE, "0.5.0\n")
        self.commit("fix: set the version (#115)")
        gh = FakeGitHub(tags={"v0.3.0": self.git("rev-parse", "v0.3.0")}, releases={"v0.3.0"})
        with self.assertRaisesRegex(release.ReleaseError, "not the merge of the release PR"):
            self.run_tool(gh)
        self.assertEqual(gh.calls, [])

    def test_changelog_command(self):
        self.land_feature_and_fix()
        out = subprocess.run([sys.executable, "-B", os.path.join(ROOT, "tools", "release.py"),
                              "changelog", "-C", self.repo, "--repo", REPO,
                              "--date", "2027-01-02"],
                             capture_output=True, text=True, encoding="utf-8")
        self.assertEqual(out.returncode, 1, out.stderr)       # no release-config.json there
        shutil.copy(os.path.join(ROOT, release.CONFIG_FILE), self.repo)
        out = subprocess.run([sys.executable, "-B", os.path.join(ROOT, "tools", "release.py"),
                              "changelog", "-C", self.repo, "--repo", REPO,
                              "--date", "2027-01-02"],
                             capture_output=True, text=True, encoding="utf-8")
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertTrue(out.stdout.startswith(f"## [0.4.0]({URL}/compare/v0.3.0...v0.4.0) "
                                              f"(2027-01-02)\n"))


if __name__ == "__main__":
    unittest.main()
