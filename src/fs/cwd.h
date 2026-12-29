#ifndef QWERTY_FS_CWD_H
#define QWERTY_FS_CWD_H

#include "fs/path.h"

/* A current directory. Each owner has one of its own, in a struct path: the shell, and with user
 * mode every process. It is an absolute path without ".", ".." and slashes to spare, and not a
 * hold on the directory. If somebody else removes or renames that, it leads nowhere, or to another
 * directory that has got the same path since. A new owner starts with a copy of another one's
 * (path_copy).
 *
 * The functions that return an int return 0 or a VFS_ERR_ code. */

/* The absolute path for one that may begin at cwd. Initializes p, which needs a path_free
 * afterwards, also after an error. */
int cwd_resolve(struct path *cwd, struct path *p, const char *path);
/* Changes cwd to the directory at an absolute path, or leaves it as it is and returns an error. */
int cwd_change(struct path *cwd, const char *path);
/* Makes p the current directory and takes its memory over. */
void cwd_set(struct path *cwd, struct path *p);

#endif
