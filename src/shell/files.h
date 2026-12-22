#ifndef QWERTY_SHELL_FILES_H
#define QWERTY_SHELL_FILES_H

/* The shell's commands for files and directories: ls, cd, pwd, cat, touch, mkdir, rm, cp and
 * mv. They work through fs/vfs.h and take paths relative to the current directory, which
 * shell/path.h keeps. */

/* Runs the command name with args, the rest of the line. Returns 1 if it did all it was asked
 * to, -1 if it printed an error, and 0 if there is no such command here. */
int files_run(const char *name, const char *args);
/* Prints each command with its arguments, for "help files". */
void files_help(void);

/* Turns the messages of the commands off and on again, for files_test. */
void files_quiet(int on);

/* The test behind "fstest shell" (shell/files_test.c): what cp, mv and rm leave behind when
 * they are asked for nonsense, when reading, writing, removing or memory fails on the way, and
 * in deep trees. It runs in file systems of its own, mounted at /fstest. Prints what it did and
 * "fstest: passed", or what failed. Returns 0 if it passed. */
int files_test(void);

#endif
