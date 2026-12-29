#ifndef QWERTY_SHELL_SHELL_H
#define QWERTY_SHELL_SHELL_H

#include "kernel/multiboot.h"

#define SHELL_LINE_MAX 128                      /* bytes in a line, with a NUL at its end */

/* Starts the thread of the shell, which waits for its first key. It gets them through
 * shell/input.h. Comes before anything that can fill the memory: a shell can make room again. */
void shell_start(void);
/* Prints the greeting and the first prompt, or that there was no memory for the shell. */
void shell_greet(const struct multiboot_info *mbi);

#endif
