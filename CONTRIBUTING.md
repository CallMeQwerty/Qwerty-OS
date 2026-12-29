# Contributing to Qwerty OS

Qwerty OS is a small 32-bit x86 operating system written in C and NASM. Bug reports,
fixes, roadmap features and documentation are all welcome. For anything larger than a
small fix, open an issue or comment on an existing one first, so the design can be
agreed before you write the code.

## Set up

### Linux or WSL

```sh
sudo apt install build-essential nasm qemu-system-x86
```

Optional extras:

| Package | Needed for |
|---|---|
| `grub-pc-bin grub-common xorriso` | `make iso`, `make iso-test` |
| `clang-format` | formatting the lines you change |
| an `i686-elf` cross compiler | building with `make CROSS=i686-elf-` instead of the host gcc |

### Windows

Build in WSL (`wsl --install -d Ubuntu-24.04`, then the packages above). You can run
QEMU inside WSL with `make run`, or install
[QEMU for Windows](https://www.qemu.org/download/#windows)
(`winget install SoftwareFreedomConservancy.QEMU`) and run `.\run-windows.ps1` after
building in WSL.

### Enable the commit hook

Once per clone:

```sh
git config core.hooksPath .githooks
```

The hook in `.githooks/commit-msg` rejects commit messages that are not Conventional
Commits, first lines longer than 72 characters, and `Co-authored-by` trailers.

## Build, run and test

| Command | What it does |
|---|---|
| `make` | Builds `build/kernel.elf` and `build/initrd.tar`, the files in `/` |
| `make run` | Boots the desktop in a QEMU window |
| `make run-term` | Boots with the shell on the serial port in your terminal; quit with Ctrl+A, then X |
| `make test` | Boots headless, types shell commands over serial and checks the output |
| `make hosttest` | Compares the kernel's `printf` with that of your machine, and runs the IDE driver with simulated drives that are slow or stop, the FAT32 driver with a disk in memory that is switched off after each write, the keyboard driver with the scan codes of real keyboards, the windows with clicks that a busy desktop gets to late and with pictures in them, the console with random output and scrolling, the change of the screen resolution with a simulated display adapter, the saved settings with a disk that fails, the Text Editor's text with random edits, and the reader of program files with damaged ones, without QEMU |
| `make guitest` | Boots headless, clicks and types through the QEMU monitor and compares screenshots with `tests/gui/reference/` |
| `make guitest-update` | Writes the screenshots that changed as the new references |
| `make release-test` | Tests the release tool, `tools/release.py` |
| `make iso` | Builds a bootable GRUB image, `build/qwerty-os.iso` |
| `make iso-test` | Builds the image, boots it headless and checks that its files are there |
| `make run-iso` | Boots that image in a QEMU window |
| `make clean` | Removes `build/`; the disk image, `disk.img`, stays |

QEMU options can be overridden, for example `make run QEMUFLAGS="-m 512M"`.

A change that alters what the desktop looks like runs `make guitest-update` and commits the
changed PNGs in `tests/gui/reference/` in the same pull request, after checking them. A new
GUI scenario is a few lines in `tests/gui/scenarios.py`; see
[GUI tests](docs/architecture/tests.md#gui-tests).

`make test`, `make hosttest` and `make guitest` need Python 3.

## Workflow

1. Find or open an issue for the change.
2. Create a branch from `main` named `<type>/<short-kebab-name>`, for example
   `feat/fat32-driver`, `fix/mouse-drift` or `docs/build-guide`. The type is one of the
   commit types below.
3. Commit using Conventional Commits.
4. Open a pull request against `main` and fill in the template.
5. The pull request is squash-merged once CI is green and the review is done.

## Commit messages

Commits follow [Conventional Commits](https://www.conventionalcommits.org):

```text
<type>(<scope>)!: <subject>

<body>

<footer>
```

- Subject: imperative mood, lower case, no full stop. The whole first line is at most
  72 characters.
- Scope: optional, the area the change touches.
- `!`: marks a breaking change. Explain it in a `BREAKING CHANGE:` footer.
- Body: optional; what changed and why, wrapped at 72 columns.
- Footer: optional; `Closes #12`, `Refs #12`, `BREAKING CHANGE: ...`.
- Each commit has a single author. Do not add `Co-authored-by` trailers.

| Type | Use for |
|---|---|
| `feat` | A new feature |
| `fix` | A bug fix |
| `perf` | A speed or memory improvement with no change in behavior |
| `refactor` | A code change that neither fixes a bug nor adds a feature |
| `docs` | Documentation only |
| `test` | Adding or changing tests |
| `build` | Makefile, linker script, toolchain |
| `ci` | GitHub Actions workflows |
| `style` | Formatting only |
| `chore` | Repository maintenance, such as configuration files |
| `revert` | Reverting an earlier commit |

Scopes: `kernel`, `drivers`, `gui`, `fs`, `audio`, `video`, `net`, `apps`, `shell`,
`build`, `docs`, `ci`.

Examples:

```text
feat(fs): add read-only FAT32 driver
fix(drivers): drop mouse packets with the overflow bit set
docs: describe the boot sequence
feat(gui)!: pass window events through a queue
```

## Pull requests

- Keep each pull request small and focused on one change. Move refactoring and
  formatting into their own pull requests.
- The title is the commit message on `main` (squash merge), so write it as a
  Conventional Commit.
- Fill in the template: Summary, Changes, Testing and linked issues (`Closes #12`).
- Add the matching `area:` label and the milestone of the linked issue.
- CI must be green before merging.
- Resolve every review thread before merging.

## Code style

- Formatting follows `.editorconfig` and, for C, `.clang-format`. Format only the lines
  you change (`git clang-format origin/main`); do not reformat unrelated code.
- C is `gnu11`, built freestanding: there is no C library. Use the kernel's helpers in
  `src/lib/`.
- 4 spaces, no tabs (tabs only in the Makefile). Lines up to 100 columns.
- Function bodies open their brace on a new line; all other braces stay on the same
  line. Write `type *name`.

### Naming

| Kind | Style | Example |
|---|---|---|
| Functions, variables, struct and enum tags | `snake_case` | `struct mouse_event` |
| Macros and enum constants | `UPPER_SNAKE_CASE` | `TIMER_HZ`, `VGA_WHITE` |
| Public functions | prefixed with their module | `gfx_fill()`, `console_write()` |

- Functions and globals used in one file only are `static`.
- Use `struct name` directly; `typedef` only function pointer types.
- Use the fixed-width types from `<stdint.h>` for hardware registers and on-disk or
  in-memory layouts.

### Headers and includes

- Header guards are `QWERTY_<DIR>_<FILE>_H`, built from the path below `src/`:
  `src/drivers/keyboard.h` uses `QWERTY_DRIVERS_KEYBOARD_H`.
- Include paths start at `src/`: `#include "drivers/keyboard.h"`, never `../`.
- A `.c` file includes its own header first, then other project headers, then
  compiler headers such as `<stdint.h>`.

### Comments and warnings

- Use `/* ... */` comments. Explain why, not what: name the register, the
  specification section or the hardware quirk behind a magic number.
- Code builds without warnings under `-Wall -Wextra`. Mark unused parameters with
  `(void)name;` and make narrowing casts explicit.

## Versions and releases

Qwerty OS follows [Semantic Versioning](https://semver.org). The current version is in
`version.txt`; it is compiled into the kernel and shown at boot and by the `about`
command.

Releases are automated. On every push to `main`, the release tool, `tools/release.py`, reads
the Conventional Commits on `main` and keeps a release pull request open, from the branch
`release/next`, that bumps `version.txt` and updates `CHANGELOG.md`. Merging that pull
request tags the release (`vX.Y.Z`) and publishes it on GitHub. See
[docs/releasing.md](docs/releasing.md) for the whole process.

While the version is below 1.0:

| Commit | Version bump |
|---|---|
| `feat` | minor: 0.1.0 to 0.2.0 |
| `fix`, `perf`, `revert`, `docs`, `refactor`, `build` | patch: 0.1.0 to 0.1.1 |
| breaking change (`!`) | minor, like a feature |
| `chore`, `ci`, `test`, `style` | none: not listed in the changelog |

See [docs/releasing.md](docs/releasing.md) for the full release process.

## Roadmap and issues

The plan lives in [ROADMAP.md](ROADMAP.md). Each roadmap item is an issue with the
`roadmap` label, grouped into the milestones v0.1.0 to v1.0.0.

Report bugs and request features through the issue forms. Each issue gets a type label
(`bug`, `enhancement`, `documentation`) and an `area:` label. Report security problems
privately, as described in [SECURITY.md](SECURITY.md).

## License

By contributing, you agree that your contributions are licensed under the
[MIT License](LICENSE).
