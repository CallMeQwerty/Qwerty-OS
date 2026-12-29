# The program that tests/host/program_test.py runs. Never start it on Linux by itself: there its
# system calls mean something else.
NAME := calls

# The compiler takes for granted that malloc works and that its memory is no variable of the program.
# Here both are the question.
CFLAGS += $(addprefix -fno-builtin-,malloc calloc realloc free)

# Nor does it know the result of snprintf, or complain about %f and %n, which ours leave out.
CFLAGS += -fno-builtin-snprintf

include $(SDK)/program.mk
