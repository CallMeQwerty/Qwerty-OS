# Build on Linux or WSL. Needs gcc (or an i686-elf cross compiler: make CROSS=i686-elf-),
# GNU ld, nasm and qemu-system-i386. See README.md.

CROSS  ?=
CC     := $(CROSS)gcc
LD     := $(CROSS)ld
AS     := nasm
QEMU   ?= qemu-system-i386
VERSION := $(shell cat version.txt)
# 3 GiB of RAM; clock in local time for the taskbar
QEMUFLAGS ?= -m 3G -rtc base=localtime

CFLAGS := -m32 -std=gnu11 -O2 -g -Wall -Wextra \
          -ffreestanding -fno-builtin -fno-pie -fno-pic \
          -fno-stack-protector -fcf-protection=none \
          -fno-asynchronous-unwind-tables -fno-omit-frame-pointer \
          -mno-sse -mno-sse2 -mno-mmx -mno-80387 \
          -DQWERTY_VERSION='"$(VERSION)"'
LDFLAGS := -m elf_i386 -T linker.ld -nostdlib -z noexecstack --no-warn-rwx-segments
ASFLAGS := -f elf32 -g

SRC_C  := $(wildcard src/*.c)
SRC_AS := $(wildcard src/*.asm)
OBJ    := $(patsubst src/%.asm,build/%.asm.o,$(SRC_AS)) $(patsubst src/%.c,build/%.o,$(SRC_C))
KERNEL := build/kernel.elf

.PHONY: all run run-term iso test clean

all: $(KERNEL)

$(KERNEL): $(OBJ) linker.ld
	$(LD) $(LDFLAGS) -o $@ $(OBJ)

build/%.o: src/%.c version.txt | build
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

build/%.asm.o: src/%.asm | build
	$(AS) $(ASFLAGS) $< -o $@

build:
	mkdir -p build

# QEMU window: the graphical desktop
run: $(KERNEL)
	$(QEMU) -kernel $(KERNEL) $(QEMUFLAGS)

# Shell only, in this terminal over the serial port. Quit QEMU with Ctrl+A then X.
run-term: $(KERNEL)
	$(QEMU) -kernel $(KERNEL) $(QEMUFLAGS) -nographic

# Bootable CD image for real hardware or VirtualBox (needs grub-pc-bin, grub-common, xorriso)
iso: $(KERNEL)
	mkdir -p build/iso/boot/grub
	cp $(KERNEL) build/iso/boot/kernel.elf
	printf 'set timeout=0\nmenuentry "Qwerty OS" {\n  multiboot /boot/kernel.elf\n  boot\n}\n' > build/iso/boot/grub/grub.cfg
	grub-mkrescue -o build/qwerty-os.iso build/iso

# Boots headless, types commands over serial and checks the answers.
test: $(KERNEL)
	QEMU=$(QEMU) QEMUFLAGS="$(QEMUFLAGS)" sh tests/smoke-test.sh $(KERNEL)

clean:
	rm -rf build

-include $(OBJ:.o=.d)
