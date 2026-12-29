#ifndef QWERTY_SHELL_PATH_H
#define QWERTY_SHELL_PATH_H

#include "fs/path.h"

/* The shell's current directory (see fs/cwd.h), and the paths that were typed. The functions that
 * return an int return 0 or a VFS_ERR_ code. */

/* The absolute path for one that was typed. */
int path_resolve(struct path *p, const char *typed);

const char *path_cwd(void);
/* Changes it to the directory at an absolute path. */
int path_chdir(const char *path);
/* Makes p the current directory and takes its memory over. */
void path_set_cwd(struct path *p);

#endif
