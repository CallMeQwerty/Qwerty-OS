# Puts the SDK together in the folder SDK: the headers, the C library, the linker script, the rules
# and the template. It needs nothing else from this repository then, so it can be copied to where
# the programs are. `make sdk` in the folder above runs this.

SDK ?= ../build/sdk
OBJ ?= ../build/sdk-obj
AS  := nasm

include flags.mk

# The library is the one place where the compiler must not count on the functions of the library,
# nor turn a loop into a call to the function that the loop is in. From the kernel it takes
# src/lib/kstring.c and printf.c, some of it under another name: the C standard leaves names such as
# parse_uint to the programs.
LIB_CFLAGS := $(PROGRAM_CFLAGS) -ffreestanding -fno-tree-loop-distribute-patterns -I../src \
              -Dparse_uint=__parse_uint -Dvformat=__vformat \
              -Dksnprintf=snprintf -Dkvsnprintf=vsnprintf

LIB_SRC := $(wildcard lib/*.c) ../src/lib/kstring.c ../src/lib/printf.c
LIB_OBJ := $(addprefix $(OBJ)/,$(notdir $(LIB_SRC:.c=.o)))
HEADERS := $(patsubst include/%,$(SDK)/include/%,$(wildcard include/*.h include/*/*.h)) \
           $(SDK)/include/qwerty/abi.h
OTHERS  := $(addprefix $(SDK)/,program.ld program.mk flags.mk template/Makefile template/main.c)

all: $(SDK)/lib/crt0.o $(SDK)/lib/libc.a $(HEADERS) $(OTHERS)
.PHONY: all

# A new archive each time: ar would keep the members whose source is gone.
$(SDK)/lib/libc.a: $(LIB_OBJ)
	@mkdir -p $(@D)
	rm -f $@
	$(AR) rcs $@ $^

$(SDK)/lib/crt0.o: lib/crt0.asm
	@mkdir -p $(@D)
	$(AS) -f elf32 -g $< -o $@

vpath %.c lib ../src/lib
$(OBJ)/%.o: %.c Makefile flags.mk | $(HEADERS)
	@mkdir -p $(@D)
	$(CC) $(LIB_CFLAGS) -MD -MP -c $< -o $@

$(SDK)/include/qwerty/abi.h: ../include/qwerty/abi.h
	@mkdir -p $(@D)
	cp $< $@

$(filter-out %/abi.h,$(HEADERS)) $(OTHERS): $(SDK)/%: %
	@mkdir -p $(@D)
	cp $< $@

-include $(LIB_OBJ:.o=.d)
