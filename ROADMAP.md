# Roadmap

Qwerty OS grows one milestone at a time. Each milestone is a minor release, from v0.1.0 to
v1.0.0, and each feature in it is a GitHub issue with the `roadmap` label. The
[milestones page][milestones] shows the live progress; this file explains the plan and the
order.

| Milestone | Theme | Status |
| --- | --- | --- |
| [v0.1.0](#v010-foundation) | Foundation | Released |
| [v0.2.0](#v020-memory-management-and-themes) | Memory management and themes | Released |
| [v0.3.0](#v030-desktop-toolkit) | Desktop toolkit | Released |
| [v0.4.0](#v040-storage-and-file-system) | Storage and file system | Released |
| [v0.5.0](#v050-processes-and-user-space) | Processes and user space | In progress |
| [v0.6.0](#v060-audio) | Audio | Planned |
| [v0.7.0](#v070-images-and-video) | Images and video | Planned |
| [v0.8.0](#v080-networking) | Networking | Planned |
| [v0.9.0](#v090-web-browser) | Web browser | Planned |
| [v1.0.0](#v100-stable-release) | Stable release | Planned |

## Why this order

Memory comes first, because everything after it allocates memory: windows created at run
time, file buffers, threads, network packets. Paging also turns stray pointers into readable
page faults instead of silent corruption. The theme engine runs alongside it, because it
does not need memory management.

The desktop toolkit comes next, so that every app after it is built from the same widgets
and theme instead of drawing by hand. Storage follows, because the File Manager, the editor
and the media apps all open files, and settings can only be saved once there is a file
system.

Processes and user space come before most of the apps. The scheduler keeps the desktop
responsive while something runs, and ring 3 lets the larger apps run as separate programs
that cannot take the kernel down; the earlier apps can then move to user space one by one.
Paging in v0.2.0 identity-maps the kernel; with user space in v0.5.0 it moves to the higher
half ([#64]), leaving the lower part of the address space to programs.

Audio comes before video, because the Video Player plays the sound track and keeps the
picture in sync with it. Networking comes before the browser, because the browser needs TCP
under its TLS and HTTP. v1.0.0 then moves from the emulator to real hardware.

## v0.1.0: Foundation

**Goal:** put the kernel baseline under the tooling every later change relies on: CI,
documentation and automated releases.

This milestone has no feature issues; its work is the pull requests that set the project up.

- Kernel baseline: Multiboot boot, interrupts, drivers, the desktop and the shell ([#1])
- Commit message hook for Conventional Commits ([#2])
- Editor config, issue forms and the pull request template ([#43])
- Build and smoke-test workflow ([#44])
- Automated releases ([#45])
- Pull request title lint ([#46]), and running it on `pull_request` ([#56])
- Contributing guide and security policy ([#47])
- Source tree organized by subsystem ([#48])
- UI design guidelines ([#55])
- Colors and sizes of the desktop moved into a theme ([#57])
- README ([#51]), architecture and build guides ([#52]), and this roadmap

**Status:** released as [v0.1.0][v0.1.0].

## v0.2.0: Memory management and themes

**Goal:** track physical memory, turn on paging, give the kernel a heap, and drive the
desktop from light and dark themes.

The milestone runs two tracks in parallel. Memory management is a chain, each issue
building on the one before:

- [#3] Physical page frame allocator
- [#4] Paging with identity-mapped kernel and framebuffer
- [#5] Kernel heap: `kmalloc` and `kfree`
- [#6] Memory statistics in the shell and System window

The theme work does not need memory management, so it moved here from v0.3.0:

- [#7] Theme engine with design tokens: the light and dark themes and the accent colors
  from the [design guidelines](docs/design/), with blue as the default accent
- [#58] Fix text contrast below WCAG AA

Two clean-ups from the review of [#48] are in this milestone too:

- [#49] Interrupt helpers in `arch/x86/cpu.h`
- [#50] Power module for reboot and power-off

**Status:** released as [v0.2.0][v0.2.0].

## v0.3.0: Desktop toolkit

**Goal:** turn the fixed desktop into a toolkit that apps can build on.

- [#42] Automated GUI tests
- [#8] Widget toolkit
- [#9] Window management: minimize, maximize, resize
- [#10] Start menu and app launcher
- [#11] UI Settings app
- [#12] Desktop wallpapers

The GUI tests come first in this milestone, so the rest of the desktop work is checked
against reference screenshots. The desktop keeps starting in the light theme with the blue
accent; UI Settings lets the user change both, and the choice is saved once the file system
exists ([#102] in v0.4.0). Changing the screen resolution at run time ([#103]) comes in
v0.4.0 too.

Two small fixes found in the reviews of v0.2.0 are in this milestone too:

- [#79] Paging self-test fails with 4 MiB of RAM
- [#81] `heaptest` fails when the heap starts with a short free end

**Status:** released as [v0.3.0][v0.3.0].

## v0.4.0: Storage and file system

**Goal:** read and write files in memory and on disk, and work with them from the shell and
the desktop.

- [#13] Virtual file system layer
- [#14] RAM file system and initrd
- [#15] ATA PIO disk driver
- [#16] FAT32 file system driver
- [#17] Shell file commands
- [#18] File Manager app
- [#19] Text Editor app
- [#102] Save settings to the file system
- [#103] Change the screen resolution at run time
- [#134] Warn about unsaved text before halt and reboot

The milestone also has a fix found in the review of FAT32:

- [#130] Keep every file sound after a power cut

The milestone starts with a short polish round, before the storage work and without a
release of its own. Its first three items make every later change faster to test and merge:

- [#106] Run the GUI tests in parallel
- [#107] Compare only the part of the screen a GUI check tests
- [#108] Split the architecture guide by subsystem
- [#84] Build for i686 explicitly
- [#109] Open only the Terminal and Welcome windows at boot
- [#110] Open the start menu from the keyboard

**Status:** released as [v0.4.0][v0.4.0].

## v0.5.0: Processes and user space

**Goal:** run programs in ring 3, isolated from the kernel and scheduled preemptively.

- [#20] Kernel threads and preemptive scheduler
- [#21] User mode, TSS and system calls
- [#22] ELF program loader
- [#23] User-space C library and SDK
- [#24] Window server API for programs
- [#64] Move the kernel to the higher half
- [#76] Read-only kernel code and constants
- [#155] Stop a running command with Ctrl+C
- [#160] Save the FPU state of each thread

The milestone starts with a short polish round, without a release of its own:

- [#139] Scroll back in the Terminal
- [#140] Undo and redo in the Text Editor
- [#141] Ask whether to keep a new screen resolution

Four smaller fixes found in reviews are in this milestone too:

- [#78] Map devices at their own virtual addresses
- [#136] FAT32: give back clusters after a failed flush
- [#148] Text Editor: warn when it holds the only copy of a text
- [#163] Files: get along with commands that run meanwhile

**Status:** in progress.

## v0.6.0: Audio

**Goal:** play sound files and control the volume.

- [#25] AC'97 sound driver
- [#26] WAV decoder and audio mixer
- [#27] Audio Player app
- [#28] System volume control
- [#176] FAT32: make files in large folders faster

**Status:** planned.

## v0.7.0: Images and video

**Goal:** show pictures and play short videos with sound.

- [#29] Image decoding: BMP and baseline JPEG
- [#30] Image Viewer app
- [#31] Video Player app (MJPEG)

The Video Player uses Motion JPEG, so it shares the JPEG decoder with the Image Viewer.
Modern codecs such as H.264 are out of scope for now.

**Status:** planned.

## v0.8.0: Networking

**Goal:** connect to a network and talk TCP/IP, starting with QEMU's user networking.

- [#32] Intel e1000 network driver
- [#33] Ethernet, ARP, IPv4 and ICMP
- [#34] UDP, DHCP client and DNS resolver
- [#35] TCP
- [#36] Network shell commands

**Status:** planned.

## v0.9.0: Web browser

**Goal:** browse websites over HTTPS from the desktop.

- [#65] Cryptography and random numbers for TLS
- [#66] Certificate validation
- [#67] TLS client
- [#37] HTTP/1.1 client
- [#38] HTML parser and DOM
- [#39] Layout and rendering engine
- [#40] Web Browser app

HTTPS is required, because most of the web is only served over HTTPS. It needs
cryptography, certificate checks and a TLS client, which makes this the largest milestone
by effort. The cryptography and the TLS engine come from a port of BearSSL, a small C
library under the MIT license with constant-time code and no `malloc`; Qwerty OS writes the
glue around it.
Plain HTTP stays supported for servers without TLS.

**Status:** planned.

## v1.0.0: Stable release

**Goal:** run outside the emulator, on real hardware, as a stable release.

- [#41] Boot on real hardware

Version 1.0.0 is set on purpose rather than reached by a version bump; see
[Releasing](docs/releasing.md).

**Status:** planned.

## Changing the roadmap

Propose a feature with the feature request form. Once it is accepted, it gets the
`roadmap` label and a milestone. A pull request that adds, moves or removes roadmap issues
updates this file too. See [CONTRIBUTING.md](CONTRIBUTING.md) for the workflow.

[milestones]: https://github.com/CallMeQwerty/Qwerty-OS/milestones
[v0.1.0]: https://github.com/CallMeQwerty/Qwerty-OS/releases/tag/v0.1.0
[v0.2.0]: https://github.com/CallMeQwerty/Qwerty-OS/releases/tag/v0.2.0
[v0.3.0]: https://github.com/CallMeQwerty/Qwerty-OS/releases/tag/v0.3.0
[v0.4.0]: https://github.com/CallMeQwerty/Qwerty-OS/releases/tag/v0.4.0
[#1]: https://github.com/CallMeQwerty/Qwerty-OS/pull/1
[#2]: https://github.com/CallMeQwerty/Qwerty-OS/pull/2
[#43]: https://github.com/CallMeQwerty/Qwerty-OS/pull/43
[#44]: https://github.com/CallMeQwerty/Qwerty-OS/pull/44
[#45]: https://github.com/CallMeQwerty/Qwerty-OS/pull/45
[#46]: https://github.com/CallMeQwerty/Qwerty-OS/pull/46
[#47]: https://github.com/CallMeQwerty/Qwerty-OS/pull/47
[#48]: https://github.com/CallMeQwerty/Qwerty-OS/pull/48
[#51]: https://github.com/CallMeQwerty/Qwerty-OS/pull/51
[#52]: https://github.com/CallMeQwerty/Qwerty-OS/pull/52
[#55]: https://github.com/CallMeQwerty/Qwerty-OS/pull/55
[#56]: https://github.com/CallMeQwerty/Qwerty-OS/pull/56
[#57]: https://github.com/CallMeQwerty/Qwerty-OS/pull/57
[#3]: https://github.com/CallMeQwerty/Qwerty-OS/issues/3
[#4]: https://github.com/CallMeQwerty/Qwerty-OS/issues/4
[#5]: https://github.com/CallMeQwerty/Qwerty-OS/issues/5
[#6]: https://github.com/CallMeQwerty/Qwerty-OS/issues/6
[#7]: https://github.com/CallMeQwerty/Qwerty-OS/issues/7
[#8]: https://github.com/CallMeQwerty/Qwerty-OS/issues/8
[#9]: https://github.com/CallMeQwerty/Qwerty-OS/issues/9
[#10]: https://github.com/CallMeQwerty/Qwerty-OS/issues/10
[#11]: https://github.com/CallMeQwerty/Qwerty-OS/issues/11
[#12]: https://github.com/CallMeQwerty/Qwerty-OS/issues/12
[#13]: https://github.com/CallMeQwerty/Qwerty-OS/issues/13
[#14]: https://github.com/CallMeQwerty/Qwerty-OS/issues/14
[#15]: https://github.com/CallMeQwerty/Qwerty-OS/issues/15
[#16]: https://github.com/CallMeQwerty/Qwerty-OS/issues/16
[#17]: https://github.com/CallMeQwerty/Qwerty-OS/issues/17
[#18]: https://github.com/CallMeQwerty/Qwerty-OS/issues/18
[#19]: https://github.com/CallMeQwerty/Qwerty-OS/issues/19
[#20]: https://github.com/CallMeQwerty/Qwerty-OS/issues/20
[#21]: https://github.com/CallMeQwerty/Qwerty-OS/issues/21
[#22]: https://github.com/CallMeQwerty/Qwerty-OS/issues/22
[#23]: https://github.com/CallMeQwerty/Qwerty-OS/issues/23
[#24]: https://github.com/CallMeQwerty/Qwerty-OS/issues/24
[#25]: https://github.com/CallMeQwerty/Qwerty-OS/issues/25
[#26]: https://github.com/CallMeQwerty/Qwerty-OS/issues/26
[#27]: https://github.com/CallMeQwerty/Qwerty-OS/issues/27
[#28]: https://github.com/CallMeQwerty/Qwerty-OS/issues/28
[#29]: https://github.com/CallMeQwerty/Qwerty-OS/issues/29
[#30]: https://github.com/CallMeQwerty/Qwerty-OS/issues/30
[#31]: https://github.com/CallMeQwerty/Qwerty-OS/issues/31
[#32]: https://github.com/CallMeQwerty/Qwerty-OS/issues/32
[#33]: https://github.com/CallMeQwerty/Qwerty-OS/issues/33
[#34]: https://github.com/CallMeQwerty/Qwerty-OS/issues/34
[#35]: https://github.com/CallMeQwerty/Qwerty-OS/issues/35
[#36]: https://github.com/CallMeQwerty/Qwerty-OS/issues/36
[#37]: https://github.com/CallMeQwerty/Qwerty-OS/issues/37
[#38]: https://github.com/CallMeQwerty/Qwerty-OS/issues/38
[#39]: https://github.com/CallMeQwerty/Qwerty-OS/issues/39
[#40]: https://github.com/CallMeQwerty/Qwerty-OS/issues/40
[#41]: https://github.com/CallMeQwerty/Qwerty-OS/issues/41
[#42]: https://github.com/CallMeQwerty/Qwerty-OS/issues/42
[#49]: https://github.com/CallMeQwerty/Qwerty-OS/issues/49
[#50]: https://github.com/CallMeQwerty/Qwerty-OS/issues/50
[#58]: https://github.com/CallMeQwerty/Qwerty-OS/issues/58
[#64]: https://github.com/CallMeQwerty/Qwerty-OS/issues/64
[#65]: https://github.com/CallMeQwerty/Qwerty-OS/issues/65
[#66]: https://github.com/CallMeQwerty/Qwerty-OS/issues/66
[#67]: https://github.com/CallMeQwerty/Qwerty-OS/issues/67
[#76]: https://github.com/CallMeQwerty/Qwerty-OS/issues/76
[#78]: https://github.com/CallMeQwerty/Qwerty-OS/issues/78
[#79]: https://github.com/CallMeQwerty/Qwerty-OS/issues/79
[#81]: https://github.com/CallMeQwerty/Qwerty-OS/issues/81
[#84]: https://github.com/CallMeQwerty/Qwerty-OS/issues/84
[#102]: https://github.com/CallMeQwerty/Qwerty-OS/issues/102
[#103]: https://github.com/CallMeQwerty/Qwerty-OS/issues/103
[#106]: https://github.com/CallMeQwerty/Qwerty-OS/issues/106
[#107]: https://github.com/CallMeQwerty/Qwerty-OS/issues/107
[#108]: https://github.com/CallMeQwerty/Qwerty-OS/issues/108
[#109]: https://github.com/CallMeQwerty/Qwerty-OS/issues/109
[#110]: https://github.com/CallMeQwerty/Qwerty-OS/issues/110
[#130]: https://github.com/CallMeQwerty/Qwerty-OS/issues/130
[#134]: https://github.com/CallMeQwerty/Qwerty-OS/issues/134
[#136]: https://github.com/CallMeQwerty/Qwerty-OS/issues/136
[#139]: https://github.com/CallMeQwerty/Qwerty-OS/issues/139
[#140]: https://github.com/CallMeQwerty/Qwerty-OS/issues/140
[#141]: https://github.com/CallMeQwerty/Qwerty-OS/issues/141
[#148]: https://github.com/CallMeQwerty/Qwerty-OS/issues/148
[#155]: https://github.com/CallMeQwerty/Qwerty-OS/issues/155
[#160]: https://github.com/CallMeQwerty/Qwerty-OS/issues/160
[#163]: https://github.com/CallMeQwerty/Qwerty-OS/issues/163
[#176]: https://github.com/CallMeQwerty/Qwerty-OS/issues/176
