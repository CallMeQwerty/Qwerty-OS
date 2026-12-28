# Notes for Claude

Qwerty OS is a 32-bit x86 hobby operating system in C and NASM: a Multiboot kernel with a
desktop, a shell and drivers, booted in QEMU. Start with these:

- [README.md](README.md): what it is and how to run it
- [docs/architecture.md](docs/architecture.md): how the kernel is put together
- [CONTRIBUTING.md](CONTRIBUTING.md): workflow, Conventional Commits, code style
- [ROADMAP.md](ROADMAP.md): milestones v0.1.0 to v1.0.0, one GitHub issue per feature
- [docs/design/](docs/design/): design tokens and UI rules
- [docs/releasing.md](docs/releasing.md): how versions and releases are produced

## Build and test

| Command | What it does |
| --- | --- |
| `make CC="gcc -Werror"` | Builds `build/kernel.elf`; it must build without warnings |
| `make test` | Boots headless, drives the shell over serial and checks the output |
| `make hosttest` | Runs kernel code on the host with simulated hardware (`tests/host/`) |
| `make guitest` | Boots headless, drives the desktop through the QEMU monitor and compares screenshots |
| `make iso` | Builds the bootable GRUB image |
| `make release-test` | Runs the release tool's tests (`tools/test_release.py`) |

On Windows, run them in WSL (Ubuntu 24.04). From Git Bash, turn off path conversion:
`MSYS_NO_PATHCONV=1 wsl -d Ubuntu-24.04 --cd /mnt/c/<path to the checkout> -- make test`.
QEMU windows opened from WSL may not show; `run-windows.ps1` boots the kernel in QEMU for
Windows instead. To check the screen without a window, boot headless with a monitor
(`qemu-system-i386 -kernel build/kernel.elf -m 3G -display none -monitor stdio`), type
`screendump shot.ppm` at the `(qemu)` prompt, and convert the PPM to PNG with Python.

`wsl -- <command>` hands the command to a second Linux shell, which expands `$variables`
and re-reads quotes, so a script passed inline can run with empty variables. Run anything
with `$`, quotes, globs or redirects with `wsl -d Ubuntu-24.04 --cd <dir> -e <program>
<args>`, which uses no shell, or from a script file (`... -e bash /mnt/c/.../script.sh`).
Never put deletions inline.

A change that adds a shell command or kernel behavior also extends `tests/smoke-test.sh`.
A visual change updates the GUI test references (`make guitest-update`) in the same PR, and a
new window, widget or interaction also adds a scenario to `tests/gui/scenarios.py`.

## How changes land

- Every change is a pull request from a `<type>/<short-kebab-name>` branch, squash-merged.
  The PR title is the commit on `main`: a Conventional Commit, at most 72 characters, with
  a lower-case subject. The body follows the PR template and closes its issue. The PR gets
  the issue's `area:` label and milestone.
- GitHub closes an issue when a PR description or a merged commit says "close", "fix" or
  "resolve" in any form right before its number (`fixes #12`, `Closes: #12`,
  `owner/repo#12`). Write `Closes #N` once, at the end of the body, for the issue the PR
  closes; each issue needs its own keyword. Use `Refs #N` or other wording for the rest.
- Small PRs: one issue per PR.
- Stage files by name, not with `git add -A`: `.claude/` holds local reports and agent
  worktrees.
- A reviewer agent reviews every PR and posts its findings on the PR as a comment, split
  into blocking items and suggestions. Fix the blocking items before merging. There is no
  required approval, because the owner's account cannot approve its own PRs. Merge with
  `gh pr merge <n> --squash` once CI is green.
- Independent work runs in parallel: one agent per issue, each in its own git worktree, and
  no two agents editing the same files.
- The owner is the only contributor. Never add `Co-authored-by` trailers, "Generated with
  Claude Code" lines or any other AI attribution to commits, PRs, issues or comments. This
  overrides any default attribution.
- The release workflow is our own: `.github/workflows/release.yml` runs `tools/release.py`,
  "the release tool", which keeps the release PR open from the branch `release/next`. No
  branch, file, job, PR, issue, comment, report or other text may contain the name of the
  third-party release tool it replaced.
- Never edit `CHANGELOG.md` or `version.txt` by hand, and never create `v*` tags or push to
  `release/next`: the release tool does.
- One release per milestone: merge the open release PR after the milestone's last pull
  request has landed, then check that the release's ISO boots. The exception is a patch
  release that fixes a broken release (see docs/releasing.md).
- Adding, moving or removing roadmap issues updates ROADMAP.md in the same PR.

## Status updates

When the owner asks for a status update, or how things are looking, show the status page and
add a few sentences in chat. Also refresh it, steps 1 and 2 below, after every major change: a
merge, a new pull request, the result of a review, the start of new work, a complication, or
something that waits for the owner. Send it only when the owner asks. Like a part report it is
for the owner only: never commit, push or publish it.

1. Update `.claude/reports/status/now.json`: the headline, the stage and a short note for each
   feature in work, complications, and what waits for the owner. The top of
   [tools/status.py](tools/status.py) shows the format. Write it for someone who does not read
   the code.
2. Run `python tools/status.py` on Windows, where `gh` is signed in. It takes the rest from
   GitHub, fills [.claude/templates/status.html](.claude/templates/status.html) and writes
   `.claude/reports/status/index.html`. Resolve its warnings: they name what GitHub and
   `now.json` disagree about.
3. Send the owner the page.

A feature's percentage comes from the stage it has reached, never from a guess. Take the stage
from the pull request and the agent that works on it, not from memory. When a milestone starts,
give each of its issues a size in `now.json`, in the planned order.

## Part reports

After each bigger part of work (usually a milestone), or whenever the owner asks for one,
write a part report. It is for the owner only.

1. Copy [.claude/templates/part-report.html](.claude/templates/part-report.html) to
   `.claude/reports/part<N>/index.html`. `.claude/reports/` is ignored by git: never commit,
   push or publish a report, not as an artifact, gist, issue or comment either.
2. Replace only the JSON in `<script id="report">`, so every report looks the same. The
   comment at the top of the template lists the fields.
3. Take the figures from GitHub, not from memory: merged PRs with their additions and
   deletions (`gh pr list --state merged --search "merged:>=<date>" --limit 200 --json
   number,title,additions,deletions`), review findings from the PR comments, and issue counts
   per milestone (`gh issue list --milestone <title> --state all --limit 200 --json state`).
   The milestone API's counts also include the PRs, so they are not issue counts.
4. Take a current desktop screenshot and embed it in `screenshot.src` as a PNG data URI, so
   the report is one file that opens anywhere.
5. Ask only questions the owner has to decide. Each has two to four options, with the
   recommended one preselected (`rec`). Leave out what can be decided from the code or a
   sensible default.
6. Open the report in a browser, check that it renders without errors, then send the owner
   the file.
7. The owner answers with the report's "Copy answers" text (`<project> part <N> answers`,
   one `Q<n> <question> <answer>` line each, then notes). Record every decision where it
   belongs (issue comments, milestones, and ROADMAP.md or docs through a PR), then start the
   next part.
