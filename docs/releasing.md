# Releasing

Releases are automated with [release-please](https://github.com/googleapis/release-please).
Nobody edits `version.txt` or `CHANGELOG.md` or creates tags by hand: the commits on `main`
decide the next version, and merging a release pull request publishes it.

## How a release happens

1. Every change reaches `main` as a squash-merged pull request whose title is a
   [Conventional Commit](https://www.conventionalcommits.org), such as `feat(gui): add window resizing`.
   The title becomes the commit on `main`, so it decides both the version bump and the changelog line.
2. On every push to `main`, the [Release workflow](../.github/workflows/release.yml) runs release-please.
   It reads the commits since the last release and opens, or updates, a single release pull request
   titled `chore(main): release X.Y.Z`. That PR bumps `version.txt` and `.release-please-manifest.json`
   and adds the new section to `CHANGELOG.md`.
3. The release PR stays open and collects changes until you merge it. Merge it when you want to ship.
4. The merge runs the workflow again. This time release-please tags the merge commit `vX.Y.Z` and
   creates the GitHub Release, with the changelog section as its notes.
5. In the same run, the `publish` job checks out the tag, runs `make`, `make test` and `make iso`,
   and attaches these files to the release a few minutes later:

   | File | What it is |
   | --- | --- |
   | `qwerty-os-X.Y.Z.iso` | Bootable CD image for VirtualBox or real hardware |
   | `qwerty-os-X.Y.Z-kernel.elf` | Multiboot kernel for `qemu-system-i386 -kernel` |
   | `SHA256SUMS` | Checksums of both, for `sha256sum -c SHA256SUMS` |

The upload is part of the release workflow, not a workflow of its own, because tags and releases
created with the built-in `GITHUB_TOKEN` do not trigger other workflows.

release-please needs the repository setting *Allow GitHub Actions to create and approve pull
requests* (Settings → Actions → General) to open the release PR. It is turned on.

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
  tag release-please would start at 1.0.0.
- The changelog groups commits under Features, Bug Fixes, Performance, Reverts, Documentation,
  Code Refactoring and Build System. `chore`, `ci`, `test` and `style` commits are left out.

The settings live in [`release-please-config.json`](../release-please-config.json).
[`.release-please-manifest.json`](../.release-please-manifest.json) records the last released
version; release-please updates it, do not edit it by hand.

## Forcing a version

To release a specific version, such as 1.0.0, add a `Release-As` footer as the last paragraph of
a pull request description, with a blank line before it:

```text
Release-As: 1.0.0
```

The squash merge copies the description into the commit body, where release-please reads it, and
the release PR is updated to that version. You can also type the footer into the commit message
box when you squash-merge.

Pick a version higher than the last release. If that pull request is the only change since the
last release, its type must not be `chore`, `ci`, `test` or `style`, or no release PR opens.

## Merging the release PR

The release PR is opened by `github-actions[bot]`, which makes two extra steps necessary before
it can be merged. Both were needed for v0.1.0.

1. **Approve its workflow runs.** GitHub starts the `pull_request` workflows (CI and the PR title
   check) for the release PR but parks them as `action_required` until someone approves them. A
   parked run blocks the merge even when a manual run of the same workflow passed. List them and
   approve only the newest run of each workflow; approving older ones as well makes them cancel
   the newest one, because a later push to the same PR supersedes the run in progress:

   ```sh
   B=release-please--branches--main--components--qwerty-os
   gh run list --branch "$B" --status action_required --json databaseId,workflowName,createdAt
   gh api -X POST repos/CallMeQwerty/Qwerty-OS/actions/runs/<run-id>/approve
   ```

   The Actions tab offers the same as "Approve and run". If a run was cancelled anyway, rerun it
   with `gh run rerun <run-id>`.

2. **Approve the PR.** Its commits are not attributed to a person, and the `main` ruleset asks
   for an approving review on such changes. The owner can approve it because the bot, not the
   owner, opened it: check the changelog and version first, then
   `gh pr review <number> --approve`.

When `build-and-test` and `pr-title` pass and `gh pr view <number> --json mergeStateStatus` says
`CLEAN`, merge it with `gh pr merge <number> --squash`. release-please rewrites the branch when
new changes reach `main`, so after a late merge the runs need approving again.

## When something goes wrong

- **The `publish` job failed**, for example on a flaky QEMU boot: open the run in the Actions tab
  and choose *Re-run failed jobs*. Files that were already uploaded are replaced.
- **The release itself is broken:** do not delete or move the tag. Fix it in a new `fix:` pull
  request and ship a patch release.
- **The release-please job failed:** run the workflow by hand with
  `gh workflow run release.yml --ref main` once the cause is fixed.
