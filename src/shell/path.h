#ifndef QWERTY_SHELL_PATH_H
#define QWERTY_SHELL_PATH_H

#include "fs/path.h"

/* The current directory, and the paths that were typed. The functions that return an int
 * return 0 or a VFS_ERR_ code. */

/* The absolute path for one that was typed. */
int path_resolve(struct path *p, const char *typed);

/* The current directory: an absolute path without ".", ".." and slashes to spare. It is a path
 * and not a hold on the directory, so it can lead nowhere, if something other than these
 * commands removes or renames the directory. */
const char *path_cwd(void);
/* Changes it to the directory at an absolute path. Returns 0 or a VFS_ERR_ code. */
int path_chdir(const char *path);
/* Makes p the current directory and takes its memory over. */
void path_set_cwd(struct path *p);

#endif
