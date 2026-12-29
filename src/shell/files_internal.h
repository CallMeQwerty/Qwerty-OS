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
#define HAS_MOUNT "another file system is mounted there"

/* Does this result say that a path leads nowhere? After any other error it may lead somewhere:
 * the file system could not tell. */
int files_nowhere(int r);
/* Is the current directory the directory at path, or below it? One that is gone is nowhere. */
int files_has_cwd(const char *path);
/* Until vfs_let_go nobody else can change what is at path, or anything in it: a command that takes
 * many steps finds there what it saw at its start, and nothing else. For something new there is
 * vfs_keep_new. */
int files_keep(const char *path);
/* tree_remove of p, which typed leads to. If something does not go, it says what and returns -1.
 * p is as it was afterwards. typed is NULL if nobody typed the path. */
int files_remove_tree(struct path *p, const char *typed, enum vfs_type type);

/* shell/transfer.c */
void files_cp(struct args *a);
void files_mv(struct args *a);

#endif
