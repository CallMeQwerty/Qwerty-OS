# Build on Linux or WSL. Needs gcc (or an i686-elf cross compiler: make CROSS=i686-elf-),
# GNU ld, nasm and qemu-system-i386. See README.md.

CROSS  ?=
CC     := $(CROSS)gcc
LD     := $(CROSS)ld
AS     := nasm
QEMU   ?= qemu-system-i386
# For tests that run on this machine and not in Qwerty OS
HOSTCC     ?= gcc
HOSTCFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
              -fno-sanitize-recover=all -Itests/host/include -Isrc -Iinclude
# For the tests of code with locks: the kernel's mutexes, and a scheduler with one thread.
HOSTLOCKS  := tests/host/one_thread.c src/kernel/mutex.c
# For the tests of code that uses files.
HOSTVFS    := src/fs/vfs.c src/fs/descriptors.c src/kernel/handles.c $(HOSTLOCKS)
VERSION := $(shell cat version.txt)
# 3 GiB of RAM; clock in local time for the taskbar
QEMUFLAGS ?= -m 3G -rtc base=localtime
# Where objects and the kernel go. The GUI tests build their own kernel with
# BUILD=build/guitest on the command line; := keeps an environment variable out.
BUILD  := build

# The hard disk of run, run-term and run-iso. It keeps the files stored in Qwerty OS, so it is
# not in build/, and no rule here changes or deletes it. DISK= runs without a disk.
DISK      := disk.img
DISK_SIZE := 512M
# Makes one word of its argument for the shell, so that DISK can have spaces in it.
quote      = '$(subst ','\'',$(1))'
comma     := ,
ifneq ($(DISK),)
# QEMU wants every comma in the name doubled.
DRIVE     := file=$(subst $(comma),$(comma)$(comma),$(DISK)),format=raw,if=ide,index=0,media=disk
DISKFLAGS := -drive $(call quote,$(DRIVE))
endif

# -Isrc: headers are included by their path from src/, e.g. "drivers/keyboard.h"
# -Iinclude: "qwerty/abi.h", which the programs include, too
# -march sets the oldest supported CPU, a Pentium Pro. -mtune=generic keeps the code tuned
# for current CPUs: -march=i686 alone would also tune for the Pentium Pro.
# -Wframe-larger-than, -Wvla and -Walloca: a function that takes more than a page of the stack
# at once could step over the guard page below it. 2 KiB is a large part of a 16 KiB stack, too.
CFLAGS := -m32 -march=i686 -mtune=generic -std=gnu11 -O2 -g -Wall -Wextra \
          -Wframe-larger-than=2048 -Wvla -Walloca \
          -ffreestanding -fno-builtin -fno-pie -fno-pic \
          -fno-stack-protector -fcf-protection=none \
          -fno-asynchronous-unwind-tables -fno-omit-frame-pointer \
          -mno-sse -mno-sse2 -mno-mmx -mno-80387 \
          -Isrc -Iinclude -DQWERTY_VERSION='"$(VERSION)"'
LDFLAGS := -m elf_i386 -T linker.ld -nostdlib -z noexecstack
ASFLAGS := -f elf32 -g

# Every source under src/, in any subdirectory. Sorted so the link order (and so
# the kernel image) does not depend on the order find returns them in.
SRC_C  := $(sort $(shell find src -name '*.c'))
SRC_AS := $(sort $(shell find src -name '*.asm'))

# The object tree mirrors src/: src/drivers/pci.c -> build/drivers/pci.o
OBJ_C  := $(patsubst src/%.c,$(BUILD)/%.o,$(SRC_C))
OBJ_AS := $(patsubst src/%.asm,$(BUILD)/%.asm.o,$(SRC_AS))
OBJ    := $(OBJ_AS) $(OBJ_C)
DEP    := $(OBJ_C:.o=.d)
KERNEL := $(BUILD)/kernel.elf

# The archive that the kernel unpacks into / at boot: the folder initrd/, and the programs in /bin.
# The sed escapes spaces in file names; the folders are in the list to notice a deleted file.
INITRD     := $(BUILD)/initrd.tar
INITRD_SRC := $(shell find initrd | sed 's/ /\\ /g')
# hello is the template of the SDK. The others are programs/*.c.
OWN        := $(patsubst programs/%.c,%,$(wildcard programs/*.c))
PROGRAMS   := $(addprefix $(BUILD)/programs/,hello $(OWN))

# The GUI tests' kernel has a fixed version, because the version is on the desktop and a
# release, which changes version.txt, must not change the screenshots.
GUITEST_DIR     := build/guitest
GUITEST_KERNEL  := $(GUITEST_DIR)/kernel.elf
GUITEST_VERSION := 0.0.0
# Scenarios to run, e.g. make guitest SCENARIOS="windows dark"; all when empty.
SCENARIOS :=
# How many scenarios run at the same time, e.g. JOBS=2 make guitest; from the CPUs when empty.
JOBS ?=

.PHONY: all disk run run-term iso run-iso iso-test test hosttest hosttest-program guitest \
        guitest-update guitest-kernel release-test sdk programs $(OWN:%=program-%) clean

all: $(KERNEL) $(INITRD)

$(KERNEL): $(OBJ) linker.ld
	$(LD) $(LDFLAGS) -o $@ $(OBJ)

# Each object creates its own directory, so parallel builds (make -j) need no
# separate directory targets. -MMD -MP writes the header dependencies next to it.
$(BUILD)/%.o: src/%.c version.txt
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.asm.o: src/%.asm
	@mkdir -p $(@D)
	$(AS) $(ASFLAGS) $< -o $@

# The same files give the same bytes on every computer: sorted, and with a fixed owner, time and
# mode. In a Windows checkout every file looks executable, so the mode cannot come from there.
# build/initrd has all that goes into the archive, for the smoke test to compare.
$(INITRD): $(INITRD_SRC) $(PROGRAMS) Makefile
	rm -rf $(BUILD)/initrd
	mkdir -p $(BUILD)/initrd
	cp -r initrd/. $(BUILD)/initrd
	mkdir -p $(BUILD)/initrd/bin
	cp $(PROGRAMS) $(BUILD)/initrd/bin
	tar --format=ustar --sort=name --owner=0 --group=0 --numeric-owner --mtime=@0 \
	    --mode=a=r,u+w,a+X -cf $@.new -C $(BUILD)/initrd .
	mv $@.new $@

# The rules of the SDK know when a program is out of date. If they leave it as it is, so is the
# archive.
$(PROGRAMS): programs ;

# The disk image, made only if there is none. It is not a target of its own: make deletes a
# target when it is interrupted, and make -t would make an empty one.
disk:
ifneq ($(DISK),)
	@sh tools/make-disk.sh $(call quote,$(DISK)) $(DISK_SIZE)
endif

# QEMU window: the graphical desktop
run: $(KERNEL) $(INITRD) disk
	$(QEMU) -kernel $(KERNEL) -initrd $(INITRD) $(QEMUFLAGS) $(DISKFLAGS)

# Shell only, in this terminal over the serial port. Quit QEMU with Ctrl+A then X.
run-term: $(KERNEL) $(INITRD) disk
	$(QEMU) -kernel $(KERNEL) -initrd $(INITRD) $(QEMUFLAGS) $(DISKFLAGS) -nographic

# Bootable CD image for real hardware or VirtualBox (needs grub-pc-bin, grub-common, xorriso)
iso: $(KERNEL) $(INITRD)
	mkdir -p build/iso/boot/grub
	cp $(KERNEL) build/iso/boot/kernel.elf
	cp $(INITRD) build/iso/boot/initrd.tar
	printf 'set timeout=0\nmenuentry "Qwerty OS" {\n  multiboot /boot/kernel.elf\n  module /boot/initrd.tar\n  boot\n}\n' > build/iso/boot/grub/grub.cfg
	grub-mkrescue -o build/qwerty-os.iso build/iso

# The ISO in a QEMU window. -boot d starts from the CD, not from the disk.
run-iso: iso disk
	$(QEMU) -cdrom build/qwerty-os.iso -boot d $(QEMUFLAGS) $(DISKFLAGS)

# Boots headless, types commands over serial and checks the answers.
test: $(KERNEL) $(INITRD)
	QEMU=$(QEMU) QEMUFLAGS="$(QEMUFLAGS)" sh tests/smoke-test.sh $(KERNEL) $(INITRD)

# Boots the ISO the same way and checks that it brings its files.
iso-test: iso
	QEMU=$(QEMU) QEMUFLAGS="$(QEMUFLAGS)" sh tests/smoke-test.sh --iso build/qwerty-os.iso

# If the environment has a CFLAGS, make would hand on the kernel's, and program.mk would take it.
unexport CFLAGS

# The C library for programs, with all that it takes to build one, in a folder that can be copied to
# anywhere: build/sdk. sdk/Makefile has the rules.
sdk:
	@$(MAKE) --no-print-directory -C sdk SDK=../build/sdk OBJ=../build/sdk-obj

# The programs, in build/programs. They are in /bin in Qwerty OS, but nothing can start them there
# yet.
programs: sdk $(OWN:%=program-%)
	@$(MAKE) --no-print-directory -C build/sdk/template SDK=.. BUILD=../../programs

$(OWN:%=program-%): program-%: sdk
	@$(MAKE) --no-print-directory -C programs NAME=$*

# Runs on this machine, not in QEMU: printf next to that of this machine, the scheduler with
# interrupts at random moments, the IDE driver with simulated drives that are slow or stop, the
# keyboard driver with the scan codes of real keyboards, the console with random output and
# scrolling, the screen resolution with display adapters that refuse a mode and a heap that runs
# out, the settings file with a disk that fails, the Text Editor's text with random edits and files
# that cannot be saved, the reader of programs with damaged files, the FAT32 driver with disks that
# fail or are switched off, the script that makes the image, the C library for programs next to the
# one of this machine, and programs whose system calls the test answers.
ELF_FILES := $(addprefix build/hosttest/elf/,static pie object 64-bit debug)
hosttest: build/hosttest/printf_test \
    build/hosttest/thread_test build/hosttest/ata_test build/hosttest/keyboard_test \
    build/hosttest/console_test build/hosttest/display_test build/hosttest/settings_test \
    build/hosttest/text_test build/hosttest/elf_test $(ELF_FILES) build/hosttest/fat32.so \
    build/hosttest/libc_test build/hosttest/malloc_test build/hosttest/stdio_test \
    programs hosttest-program
	build/hosttest/printf_test
	build/hosttest/thread_test
	build/hosttest/ata_test
	build/hosttest/keyboard_test
	build/hosttest/console_test
	build/hosttest/display_test
	build/hosttest/settings_test
	build/hosttest/text_test
	build/hosttest/elf_test build/hosttest/elf build/programs
	LD_PRELOAD="$$($(HOSTCC) -print-file-name=libasan.so)" \
	    ASAN_OPTIONS=detect_leaks=0:detect_odr_violation=0:quarantine_size_mb=16 \
	    python3 -B tests/host/fat32_test.py build/hosttest/fat32.so
	sh tests/host/make_disk_test.sh
	build/hosttest/libc_test
	build/hosttest/malloc_test
	build/hosttest/stdio_test
	$(HOSTCC) $(HOSTCFLAGS) -fsyntax-only include/qwerty/abi.h
	python3 -B tests/host/program_test.py build/sdk build/programs/hello \
	    build/hosttest/program/calls
	python3 -B tests/host/bin_test.py build/programs

# Its headers in tests/host/threads, with interrupts that really come, go before those of the other
# tests. AddressSanitizer does not know threads that switch stacks, so this test does without.
THREADHDR := $(wildcard src/*/*.h src/arch/x86/*.h tests/host/include/*/*/*.h \
                        tests/host/threads/*/*/*.h)
build/hosttest/thread_test: tests/host/thread_test.c build/hosttest/thread_kernel.o $(THREADHDR)
	$(HOSTCC) -Itests/host/threads $(HOSTCFLAGS) -fno-sanitize=address -fno-pie -no-pie -o $@ \
	    $(filter %.c %.o,$^)

# The kernel's code in it calls a function of the test at every branch and before every access to
# memory, where an interrupt can come. The second kind of call is meant for ThreadSanitizer, whose
# place the test takes. -O0 keeps small functions and all accesses. The test puts the kernel's image
# at 0xC0080000, further from the code than other memory models and position-independent code reach.
build/hosttest/thread_kernel.o: src/kernel/thread.c src/kernel/mutex.c src/kernel/request.c \
    src/kernel/handles.c src/kernel/pmm.c src/kernel/vmm.c src/kernel/bootinfo.c \
    src/kernel/console.c src/drivers/block.c src/drivers/input.c src/drivers/rtc.c \
    src/fs/vfs.c src/fs/descriptors.c src/fs/ramfs.c src/fs/initrd.c src/shell/input.c \
    src/lib/printf.c $(THREADHDR)
	@mkdir -p $(@D)
	$(HOSTCC) -Itests/host/threads $(HOSTCFLAGS) -fno-sanitize=address -O0 -fno-pie -mcmodel=large \
	    -fsanitize-coverage=trace-pc -fsanitize=thread -r -o $@ $(filter %.c,$^)

# The test includes printf.c, to reach what is static in there.
build/hosttest/printf_test: tests/host/printf_test.c src/lib/printf.c src/lib/printf.h
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ $<

build/hosttest/ata_test: tests/host/ata_test.c src/drivers/ata.c src/drivers/block.c \
    $(HOSTLOCKS) $(wildcard src/drivers/*.h src/kernel/*.h tests/host/include/*/*/*.h)
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ $(filter %.c,$^)

build/hosttest/keyboard_test: tests/host/keyboard_test.c src/drivers/keyboard.c \
    $(wildcard src/drivers/*.h) src/arch/x86/idt.h $(wildcard tests/host/include/*/*/*.h)
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ $(filter %.c,$^)

build/hosttest/console_test: tests/host/console_test.c src/kernel/console.c src/lib/printf.c \
    $(HOSTLOCKS) $(wildcard src/kernel/*.h src/drivers/*.h src/lib/*.h tests/host/include/*/*.h) \
    $(wildcard tests/host/include/*/*/*.h)
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ $(filter %.c,$^)

build/hosttest/text_test: tests/host/text_test.c src/apps/text.c src/apps/text_file.c \
    $(HOSTVFS) src/fs/ramfs.c src/fs/path.c src/fs/tree.c src/apps/text.h \
    src/apps/text_file.h \
    $(wildcard src/fs/*.h src/kernel/*.h src/lib/*.h tests/host/include/*/*/*.h)
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ $(filter %.c,$^)

build/hosttest/display_test: tests/host/display_test.c src/gui/display.c src/gui/gfx.c \
    src/drivers/bga.c src/lib/listeners.c src/lib/printf.c \
    $(wildcard src/*/*.h tests/host/include/*/*/*.h)
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ $(filter %.c,$^)

build/hosttest/settings_test: tests/host/settings_test.c src/gui/settings_file.c \
    src/apps/settings.c src/gui/display.c src/gui/theme.c src/gui/wallpaper.c src/gui/clock.c \
    $(HOSTVFS) src/fs/ramfs.c src/lib/listeners.c src/lib/printf.c \
    $(wildcard src/*/*.h tests/host/include/*/*/*.h)
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ $(filter %.c,$^)

build/hosttest/elf_test: tests/host/elf_test.c src/kernel/elf.c src/kernel/elf.h src/lib/kstring.h \
    include/qwerty/abi.h
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ $(filter %.c,$^)

# One program, built in four ways, for that test to read, and what a debugger gets of the first one.
# Nothing runs it.
build/hosttest/elf/static: ELF_FLAGS := -m32 -static
build/hosttest/elf/pie: ELF_FLAGS := -m32 -fPIE -static-pie
build/hosttest/elf/object: ELF_FLAGS := -m32 -c
build/hosttest/elf/64-bit: ELF_FLAGS := -m64 -static
$(filter-out %/debug,$(ELF_FILES)): tests/host/elf_program.c
	@mkdir -p $(@D)
	$(HOSTCC) -nostdlib $(ELF_FLAGS) -o $@ $<
build/hosttest/elf/debug: build/hosttest/elf/static
	objcopy --only-keep-debug $< $@

# The FAT32 driver as a library, which the test in Python loads.
build/hosttest/fat32.so: tests/host/fat32_lib.c $(wildcard src/fs/fat32/*.c) $(HOSTVFS) \
    src/drivers/block.c src/lib/kstring.c \
    $(wildcard src/*/*.h src/fs/fat32/*.h tests/host/include/*/*/*.h)
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -shared -fPIC -Wl,-Bsymbolic -o $@ $(filter %.c,$^)

build/hosttest/libc_test: tests/host/libc_test.c build/hosttest/libc.o
	$(HOSTCC) $(HOSTCFLAGS) -o $@ $^

build/hosttest/malloc_test: tests/host/malloc_test.c build/hosttest/malloc.o build/hosttest/libc.o
	$(HOSTCC) $(HOSTCFLAGS) -o $@ $^

# Without the checks that Ubuntu adds to its stdio: with them, fgets into one byte returns NULL.
build/hosttest/stdio_test: HOSTCFLAGS += -U_FORTIFY_SOURCE
build/hosttest/stdio_test: tests/host/stdio_test.c build/hosttest/stdio.o build/hosttest/malloc.o \
    build/hosttest/libc.o
	$(HOSTCC) $(HOSTCFLAGS) -o $@ $^

# The library with its own headers, and with other names than the library of this machine has.
LIBCHDR := tests/host/libc_names.h $(wildcard sdk/include/*.h sdk/include/*/*.h include/qwerty/*.h)
build/hosttest/libc.o: $(addprefix sdk/lib/,string.c ctype.c numbers.c sort.c divide.c bits.c \
    error.c) src/lib/kstring.c src/lib/kstring.h
build/hosttest/malloc.o: sdk/lib/malloc.c sdk/lib/strdup.c
build/hosttest/stdio.o: sdk/lib/stdio.c sdk/lib/internal.h src/lib/printf.c src/lib/printf.h
build/hosttest/stdio.o: HOSTCFLAGS += -Dvformat=__vformat -Dksnprintf=snprintf -Dkvsnprintf=vsnprintf
build/hosttest/libc.o build/hosttest/malloc.o build/hosttest/stdio.o: $(LIBCHDR)
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -include tests/host/libc_names.h -nostdinc -isystem sdk/include \
	    -isystem include -isystem $$($(HOSTCC) -print-file-name=include) -r -o $@ $(filter %.c,$^)

hosttest-program: sdk
	@$(MAKE) --no-print-directory -C tests/host/program SDK=../../../build/sdk \
	    BUILD=../../../build/hosttest/program

# Boots headless, drives the desktop with the mouse and keyboard and compares screenshots
# with tests/gui/reference/. guitest-update writes the screenshots as the new references.
guitest: guitest-kernel
	python3 tests/gui/guitest.py --qemu $(QEMU) --kernel $(GUITEST_KERNEL) \
	    --out $(GUITEST_DIR)/images $(if $(JOBS),--jobs $(JOBS)) $(SCENARIOS)

guitest-update: guitest-kernel
	python3 tests/gui/guitest.py --qemu $(QEMU) --kernel $(GUITEST_KERNEL) \
	    --out $(GUITEST_DIR)/images $(if $(JOBS),--jobs $(JOBS)) --update $(SCENARIOS)

guitest-kernel:
	@$(MAKE) --no-print-directory BUILD=$(GUITEST_DIR) VERSION=$(GUITEST_VERSION) $(GUITEST_KERNEL)

# Unit tests of the release tool, tools/release.py. They need the whole git history.
release-test:
	python3 -B -m unittest discover -s tools

# Leaves the disk image alone.
clean:
	rm -rf build

-include $(DEP)
