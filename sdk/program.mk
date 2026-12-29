# The rules for a program. Its Makefile sets SDK and NAME and includes this file. It compiles every
# .c file in the folder, or those in SRC, to BUILD/NAME. BUILD/NAME.debug is the same program with
# what a debugger wants to know, which is most of the file.

SRC   ?= $(wildcard *.c)
BUILD ?= build

include $(SDK)/flags.mk

PROGRAM := $(BUILD)/$(NAME)
OBJ     := $(SRC:%.c=$(BUILD)/%.o)
RUNTIME := $(SDK)/lib/crt0.o $(OBJ) $(SDK)/lib/libc.a

.DEFAULT_GOAL := $(PROGRAM)
.PHONY: clean

$(PROGRAM): $(PROGRAM).debug
	$(STRIP) -o $@ $<

$(PROGRAM).debug: $(RUNTIME) $(SDK)/program.ld
	$(LD) $(PROGRAM_LDFLAGS) -o $@ $(RUNTIME)

# MAKEFILE_LIST is the program's Makefile, this file and flags.mk. -MD, not -MMD, which would leave
# out the headers of the SDK.
$(BUILD)/%.o: %.c $(MAKEFILE_LIST)
	@mkdir -p $(@D)
	$(CC) $(PROGRAM_CFLAGS) $(CFLAGS) -MD -MP -c $< -o $@

clean:
	rm -f $(PROGRAM) $(PROGRAM).debug $(OBJ) $(OBJ:.o=.d)

-include $(OBJ:.o=.d)
