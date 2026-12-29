# How programs for Qwerty OS and their C library are compiled and linked. SDK is the folder of the
# SDK, as `make sdk` builds it.

CROSS ?=
CC    := $(CROSS)gcc
LD    := $(CROSS)ld
AR    := $(CROSS)ar
STRIP := $(CROSS)strip

# Only the headers of the SDK and the compiler's own: those of the computer that builds the program
# are for another system.
PROGRAM_CFLAGS := -m32 -march=i686 -mtune=generic -std=gnu11 -O2 -g -Wall -Wextra \
                  -nostdinc -isystem $(SDK)/include \
                  -isystem $(shell $(CC) -print-file-name=include)
# The kernel does not save the registers of the FPU and of SSE for each program yet, so it ends one
# that uses them.
PROGRAM_CFLAGS += -mgeneral-regs-only
# There is one page below the stack that nothing is in. With the first flag a function with a large
# frame touches each page of it, so it cannot step over that one.
PROGRAM_CFLAGS += -fstack-clash-protection -Wframe-larger-than=65536
# A pointer to a nested function that uses variables of the outer one needs code on the stack, which
# a program may not run once the kernel can keep it from that.
PROGRAM_CFLAGS += -Werror=trampolines
# Not for this system, or nobody reads it. The linker drops functions that nothing calls.
PROGRAM_CFLAGS += -fno-pie -fno-pic -fno-stack-protector -fcf-protection=none \
                  -fno-asynchronous-unwind-tables -fno-omit-frame-pointer \
                  -ffunction-sections -fdata-sections

PROGRAM_LDFLAGS := -m elf_i386 -T $(SDK)/program.ld -nostdlib -z noexecstack --gc-sections
