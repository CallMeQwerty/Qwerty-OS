#ifndef QWERTY_SHELL_SHELL_H
#define QWERTY_SHELL_SHELL_H

#include "kernel/multiboot.h"

/* Prints the greeting and the first prompt. */
void shell_init(const struct multiboot_info *mbi);
/* Feeds one key (from the keyboard, serial port or GUI terminal) to the line editor. */
void shell_input(char c);

#endif
