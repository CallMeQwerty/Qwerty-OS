# Releasing

Releases are automated by the [Release workflow](../.github/workflows/release.yml), which runs
our release tool, [`tools/release.py`](../tools/release.py). Nobody edits `version.txt` or
`CHANGELOG.md` or creates tags by hand: the commits on `main` decide the next version, and
merging a release pull request publishes it.

## How a release happens

1. Every change reaches `main` as a squash-merged pull request whose title is a
   [Conventional Commit](https://www.conventionalcommits.org), such as `feat(gui): add window resizing`.
   The title becomes the commit on `main`, so it decides both the version bump and the changelog line.
2. On every push to `main`, the Release workflow runs the release tool.
   It reads the commits since the last release tag and keeps a single release pull request open,
   titled `chore(main): release X.Y.Z`, from the branch `release/next`. That branch is one commit
   on top of `main` that bumps `version.txt` and adds the new section to `CHANGELOG.md`; the tool
   builds it again from the newest `main` on every push, and updates the PR's title and
   description to match. A run for an older commit, such as a re-run of an old run, leaves the
   release PR alone once `main` has moved on.
3. The release PR stays open and collects changes until you merge it. The project releases once
   per [milestone](../ROADMAP.md): merge it after the milestone's last pull request has landed, so
   each minor version is one milestone. A patch release that fixes a broken release is the
   exception; see [When something goes wrong](#when-something-goes-wrong).
4. The merge runs the workflow again. This time the release tool finds that `version.txt` names a
   version without a tag: it tags the merge commit `vX.Y.Z` and creates the GitHub Release
   `vX.Y.Z`, with the version's changelog section as its notes. The repository deletes
   `release/next` after the merge; if the branch is still there, the release tool reuses it for
   the next release PR or deletes it.
5. In the same run, the `publish` job checks out the tag, runs `make`, `make test` and
   `make iso-test`, which builds the CD image and boots it, and attaches these files to the
   release a few minutes later:

   | File | What it is |
   | --- | --- |
   | `qwerty-os-X.Y.Z.iso` | Bootable CD image for VirtualBox or real hardware |
   | `qwerty-os-X.Y.Z-kernel.elf` | Multiboot kernel for `qemu-system-i386 -kernel` |
   | `qwerty-os-X.Y.Z-initrd.tar` | The [initial files](building.md#initial-files) for that kernel, for `-initrd`. The CD image has them already |
   | `SHA256SUMS` | Checksums of all three, for `sha256sum -c SHA256SUMS` |

   `SHA256SUMS` is uploaded last, when the other files are there: the release tool takes it as
   the sign that the release is complete.

   The kernel also starts without the archive, with no files in `/`. Releases up to v0.3.0 have
   no archive.

The release tool acts with the owner's release token (see [The release token](#the-release-token)),
so the release PR, its commit, the tag and the release belong to the repository owner, and CI
runs on the release PR like on any other pull request.

## How the version is chosen

| Commits since the last release | Below 1.0.0 | From 1.0.0 |
| --- | --- | --- |
| A breaking change (`feat!:`, or a `BREAKING CHANGE:` footer) | minor: 0.3.1 → 0.4.0 | major: 1.3.1 → 2.0.0 |
| A `feat` | minor: 0.3.1 → 0.4.0 | minor: 1.3.1 → 1.4.0 |
| Only `fix`, `perf`, `revert`, `docs`, `refactor` or `build` | patch: 0.3.1 → 0.3.2 | patch: 1.3.1 → 1.3.2 |
| Only `chore`, `ci`, `test` or `style` | no release PR | no release PR |

- Below 1.0, a breaking change bumps the minor version, so the project never reaches 1.0.0 by
  accident. Going to 1.0.0 is a deliberate step, see below.
- The last release is the highest `vX.Y.Z` tag on `main`. Without any tag, the version is 0.1.0.
- The release tool reads only the commits on `main` itself (the first-parent history), one per
  merged pull request. A commit whose first line is not a Conventional Commit is left out.
- The changelog groups commits under Features, Bug Fixes, Performance, Reverts, Documentation,
  Code Refactoring and Build System, sorted by scope and subject, with breaking changes listed
  first under ⚠ BREAKING CHANGES. `chore`, `ci`, `test` and `style` commits are left out
  unless they are breaking changes.
- Each line links the pull request and the commit, and adds `refs` links for the issues named in
  the commit's footers, such as `Closes #12` or `Refs #12`. A footer must name a single issue:
  `Refs #12, #13` adds no link.

The sections and their order live in [`release-config.json`](../release-config.json). It also
sets the release PR's header and footer: the squash merge copies the PR description into the
release commit, so those lines end up on `main`. There is no other record of the released
versions: the tags and `version.txt` are the source of truth.

## Forcing a version

To release a specific version, such as 1.0.0, add a `Release-As` footer as the last paragraph of
a pull request description, with a blank line before it:

```text
Release-As: 1.0.0
```

The squash merge copies the description into the commit body, where the release tool reads it, and
the release PR is updated to that version. You can also type the footer into the commit message
box when you squash-merge. If several commits since the last release have one, the newest wins.

Pick a version higher than the last release; a lower one stops the release tool with an error
until a newer commit sets a higher one. If that pull request is the only change since the last
release, its type must not be `chore`, `ci`, `test` or `style`, or no release PR opens.

## Merging the release PR

The release PR is a normal pull request: `build-and-test` and `pr-title` run on it like on any
other. When they pass, check the changelog section and the version, then merge it with
`gh pr merge <number> --squash`. Each time a pull request lands on `main`, the release tool
builds `release/next` again on top of it and updates the release PR, and CI runs again.

Do not push to `release/next` or edit the release PR by hand: the next run replaces both.

## The release token

The workflow reads a fine-grained personal access token of the repository owner from the
repository secret `RELEASE_TOKEN`. With the built-in `GITHUB_TOKEN` instead, the release PR and its
commit would be authored by `github-actions[bot]`, CI would wait for a manual approval on every
release PR, and the squashed release commit would list the bot as an author (that happened to
v0.1.0).

The release tool creates the commit on `release/next` through the GitHub API without naming an
author, so GitHub records the token's owner as its author and committer. The release PR, and so
its squash commit on `main`, then has the owner as its only author.

| Setting | Value |
| --- | --- |
| Repository access | Only `CallMeQwerty/Qwerty-OS` |
| Contents | Read and write: the `release/next` branch, its commit, the tag and the GitHub Release |
| Pull requests | Read and write: the release PR |
| Everything else | No access (Metadata read-only is added automatically) |
| Expiration | One year; GitHub emails the owner before it expires |

If the secret is missing, the workflow stops at its first step with an error that points here.
When the token expires, the release tool fails with `401 Bad credentials`: create a new token with
the same settings, replace the secret (Settings → Secrets and variables → Actions →
`RELEASE_TOKEN`), and run `gh workflow run release.yml --ref main`.

## Trying it out

To see what the release tool would do, without changing anything:

| Command | What it does |
| --- | --- |
| `gh workflow run release.yml --ref main -f dry_run=true` | Runs the release job on GitHub, printing the changes instead of making them; also works on other branches |
| `python3 tools/release.py run --dry-run` | The same, locally; it reads GitHub's tags, branch and pull requests without a token |
| `python3 tools/release.py run --dry-run --offline` | The same from git alone, taking the local tags as the releases |
| `python3 tools/release.py changelog --from v0.2.0 --to v0.3.0` | Prints the changelog section for a range of commits |
| `make release-test` | Runs the release tool's tests; CI runs them too |

A dry run on GitHub has a concurrency group of its own, so it never waits for, or replaces, a
real run.

The tests rebuild the changelog sections of v0.1.0, v0.2.0 and v0.3.0 from the history and
compare them with `CHANGELOG.md`, so they need a full clone with the tags.

## When something goes wrong

- **The `publish` job failed**, for example on a flaky QEMU boot: open the run in the Actions tab
  and choose *Re-run failed jobs*. Files that were already uploaded are replaced.
- **The release itself is broken:** do not delete or move the tag. Fix it in a new `fix:` pull
  request and ship a patch release.
- **The `release` job failed:** the job hands the release to `publish` as soon as the tag and
  the GitHub Release exist, so `publish` still runs when a later part fails, such as updating
  the release PR. Once the cause is fixed, run the workflow by hand with
  `gh workflow run release.yml --ref main`. Each step checks what is already there: a run after
  a half-finished release creates only the missing tag or GitHub Release, and then runs
  `publish`. A run by hand also runs `publish` when the release of the version in `version.txt`
  has no `SHA256SUMS` yet, for example after a cancelled run.
- **`version.txt` changed outside a release PR:** the release tool stops when `version.txt`
  names a version that has no tag and was not set by a release PR. Revert the change in a new
  pull request. A change that leaves a released version in `version.txt`, such as that revert,
  is fine: the release tool takes the tag's commit as the release.
