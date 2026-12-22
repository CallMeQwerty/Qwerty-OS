#ifndef QWERTY_SHELL_FILES_H
#define QWERTY_SHELL_FILES_H

/* The shell's commands for files and directories: ls, cd, pwd, cat, touch, mkdir, rm, cp and
 * mv. They work through fs/vfs.h and take paths relative to the current directory, which is
 * kept here. */

/* Runs the command name with args, the rest of the line. Returns 1 if it did all it was asked
 * to, -1 if it printed an error, and 0 if there is no such command here. */
int files_run(const char *name, const char *args);
/* Prints each command with its arguments, for "help files". */
void files_help(void);

/* The current directory: an absolute path without ".", ".." and slashes to spare. It is a path
 * and not a hold on the directory, so it can lead nowhere, if something other than these
 * commands removes or renames the directory. */
const char *files_cwd(void);
/* Changes it to the directory at an absolute path. Returns 0 or a VFS_ERR_ code. */
int files_chdir(const char *path);

/* Turns the messages of the commands off and on again, for files_test. */
void files_quiet(int on);

/* The test behind "fstest shell" (shell/files_test.c): what cp, mv and rm leave behind when
 * they are asked for nonsense, when reading, writing, removing or memory fails on the way, and
 * in deep trees. It runs in file systems of its own, mounted at /fstest. Prints what it did and
 * "fstest: passed", or what failed. Returns 0 if it passed. */
int files_test(void);

#endif
