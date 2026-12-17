# Releasing

Releases are automated by the [Release workflow](../.github/workflows/release.yml), which runs
Google's open-source [release tool](https://github.com/googleapis/release-please).
Nobody edits `version.txt` or `CHANGELOG.md` or creates tags by hand: the commits on `main`
decide the next version, and merging a release pull request publishes it.

## How a release happens

1. Every change reaches `main` as a squash-merged pull request whose title is a
   [Conventional Commit](https://www.conventionalcommits.org), such as `feat(gui): add window resizing`.
   The title becomes the commit on `main`, so it decides both the version bump and the changelog line.
2. On every push to `main`, the Release workflow runs the release tool.
   It reads the commits since the last release and opens, or updates, a single release pull request
   titled `chore(main): release X.Y.Z`. That PR bumps `version.txt` and `.release-manifest.json`
   and adds the new section to `CHANGELOG.md`.
3. The release PR stays open and collects changes until you merge it. The project releases once
   per [milestone](../ROADMAP.md): merge it after the milestone's last pull request has landed, so
   each minor version is one milestone. A patch release that fixes a broken release is the
   exception; see [When something goes wrong](#when-something-goes-wrong).
4. The merge runs the workflow again. This time the release tool tags the merge commit `vX.Y.Z` and
   creates the GitHub Release, with the changelog section as its notes.
5. In the same run, the `publish` job checks out the tag, runs `make`, `make test` and `make iso`,
   and attaches these files to the release a few minutes later:

   | File | What it is |
   | --- | --- |
   | `qwerty-os-X.Y.Z.iso` | Bootable CD image for VirtualBox or real hardware |
   | `qwerty-os-X.Y.Z-kernel.elf` | Multiboot kernel for `qemu-system-i386 -kernel` |
   | `SHA256SUMS` | Checksums of both, for `sha256sum -c SHA256SUMS` |

The release tool acts with the owner's release token (see [The release token](#the-release-token)),
so the release PR, its commits and the tag belong to the repository owner, and CI runs on the
release PR like on any other pull request.

## How the version is chosen

| Commits since the last release | Below 1.0.0 | From 1.0.0 |
| --- | --- | --- |
| A breaking change (`feat!:`, or a `BREAKING CHANGE:` footer) | minor: 0.3.1 → 0.4.0 | major: 1.3.1 → 2.0.0 |
| A `feat` | minor: 0.3.1 → 0.4.0 | minor: 1.3.1 → 1.4.0 |
| Only `fix`, `perf`, `revert`, `docs`, `refactor` or `build` | patch: 0.3.1 → 0.3.2 | patch: 1.3.1 → 1.3.2 |
| Only `chore`, `ci`, `test` or `style` | no release PR | no release PR |

- Below 1.0, a breaking change bumps the minor version (`bump-minor-pre-major`), so the project
  never reaches 1.0.0 by accident. Going to 1.0.0 is a deliberate step, see below.
- The first release is 0.1.0. It is set with `initial-version`, because without a previous release
  tag the tool would start at 1.0.0.
- The changelog groups commits under Features, Bug Fixes, Performance, Reverts, Documentation,
  Code Refactoring and Build System. `chore`, `ci`, `test` and `style` commits are left out.

The settings live in [`release-config.json`](../release-config.json). It also sets the release PR's
header and footer: the squash merge copies the PR description into the release commit, so
those lines end up on `main`.
[`.release-manifest.json`](../.release-manifest.json) records the last released
version; the release tool updates it, do not edit it by hand.

## Forcing a version

To release a specific version, such as 1.0.0, add a `Release-As` footer as the last paragraph of
a pull request description, with a blank line before it:

```text
Release-As: 1.0.0
```

The squash merge copies the description into the commit body, where the release tool reads it, and
the release PR is updated to that version. You can also type the footer into the commit message
box when you squash-merge.

Pick a version higher than the last release. If that pull request is the only change since the
last release, its type must not be `chore`, `ci`, `test` or `style`, or no release PR opens.

## Merging the release PR

The release PR is a normal pull request: `build-and-test` and `pr-title` run on it like on any
other. When they pass, check the changelog section and the version, then merge it with
`gh pr merge <number> --squash`. Each time a pull request that changes the changelog lands on
`main`, the release tool updates the release PR and CI runs again.

## The release token

The workflow reads a fine-grained personal access token of the repository owner from the
repository secret `RELEASE_TOKEN`. With the built-in `GITHUB_TOKEN` instead, the release PR and its
commits would be authored by `github-actions[bot]`, CI would wait for a manual approval on every
release PR, and the squashed release commit would list the bot as an author (that happened to
v0.1.0).

| Setting | Value |
| --- | --- |
| Repository access | Only `CallMeQwerty/Qwerty-OS` |
| Contents | Read and write: release branch, commits, tag and GitHub Release |
| Pull requests | Read and write: the release PR and its `autorelease: ...` labels |
| Everything else | No access (Metadata read-only is added automatically) |
| Expiration | One year; GitHub emails the owner before it expires |

If the secret is missing, the workflow stops at its first step with an error that points here.
When the token expires, the release tool fails with `Bad credentials`: create a new token with the
same settings, replace the secret (Settings → Secrets and variables → Actions → `RELEASE_TOKEN`),
and run `gh workflow run release.yml --ref main`.

## When something goes wrong

- **The `publish` job failed**, for example on a flaky QEMU boot: open the run in the Actions tab
  and choose *Re-run failed jobs*. Files that were already uploaded are replaced.
- **The release itself is broken:** do not delete or move the tag. Fix it in a new `fix:` pull
  request and ship a patch release.
- **The `release` job failed:** run the workflow by hand with
  `gh workflow run release.yml --ref main` once the cause is fixed.
