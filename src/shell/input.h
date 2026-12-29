#ifndef QWERTY_SHELL_INPUT_H
#define QWERTY_SHELL_INPUT_H

#include <stdint.h>

/* Between `main`, which reads the keyboard and the serial port, and the thread of the shell, which
 * edits lines and runs commands. What is typed during a command waits here until the command is
 * over. */

#define SHELL_INPUT_MAX 256                     /* keys that wait, at most */

/* ---- for `main` ---- */

/* A key for the shell. If too many wait already, it is lost. While a command runs, Ctrl+C throws
 * away those that wait, and asks the shell's thread to stop (kernel/thread.h). That ends a command
 * that looks for it: so far only those that run programs do. */
void shell_input(char c);
/* The same for all that the serial port has, but nothing is lost: with too many, the rest stays in
 * the port, and the other end has to wait. */
void shell_input_serial(void);

#define SHELL_NAME_MAX 16

/* Copies the name of the command that runs, cut after 15 characters, and the tick at which it
 * started. Returns 0 if none runs. */
int  shell_running(char name[SHELL_NAME_MAX], uint32_t *since);

/* ---- for the shell ---- */

/* The next key. Waits until there is one. */
char shell_input_next(void);
/* Around each command. What asked it to stop is forgotten after it. */
void shell_command_starts(const char *name);
void shell_command_ended(void);

#endif
