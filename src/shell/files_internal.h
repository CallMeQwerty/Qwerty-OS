#ifndef QWERTY_SHELL_FILES_INTERNAL_H
#define QWERTY_SHELL_FILES_INTERNAL_H

#include "fs/vfs.h"
#include "shell/path.h"
#include "shell/shell.h"

/* What files.c shares with transfer.c, which has cp and mv. */

struct args {
    int count;
    int recursive;                              /* -r was among them */
    const char *word[SHELL_LINE_MAX / 2];
    char text[SHELL_LINE_MAX];
};

/* Prints "<command>: <path>: <reason>". The path is the one that was typed and, for something
 * inside that directory, the rest of the way to it. */
void files_complain_inside(const char *typed, const char *rest, const char *reason);
void files_complain(const char *typed, const char *reason);
void files_fail(const char *typed, int error);

#define HAS_CWD   "is the current directory or contains it"
#define HAS_MOUNT "another file system is mounted in it"

/* Does this result say that a path leads nowhere? After any other error it may lead somewhere:
 * the file system could not tell. */
int files_nowhere(int r);
/* Is the current directory the directory at path, or below it? One that is gone is nowhere. */
int files_has_cwd(const char *path);
/* Removes the file or directory p, which typed leads to, with everything in it. It goes down
 * by adding names to p and up by cutting them off, and starts each directory's listing again
 * when it comes back to it, so the stack and the descriptors it uses do not depend on the depth
 * of the tree. It stops at the first thing that does not go, says what it is and returns -1.
 * typed is NULL if nobody typed the path. */
int files_remove_tree(struct path *p, const char *typed, enum vfs_type type);

/* shell/transfer.c */
void files_cp(struct args *a);
void files_mv(struct args *a);

#endif
