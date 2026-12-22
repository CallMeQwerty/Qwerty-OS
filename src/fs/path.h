#ifndef QWERTY_FS_PATH_H
#define QWERTY_FS_PATH_H

#include <stdint.h>

/* The text of a path, to put together and take apart: for code that walks through directories,
 * as the shell's commands and the Files app do. Nothing here but path_normalize cares where the
 * path leads. The functions that return an int return 0 or VFS_ERR_NO_MEMORY. */

#define SHORT_PATH 256

/* A path that grows as needed. A short one needs no memory from the heap, so that files can be
 * removed when they have filled it. */
struct path {
    char *heap;                                 /* the text once it is long, or NULL */
    uint32_t len;
    uint32_t size;                              /* room for the text, with its NUL */
    char first[SHORT_PATH];                     /* the text while it is short */
};

char *path_text(struct path *p);
void path_init(struct path *p);
void path_free(struct path *p);
/* Appends len bytes of s. If there is no memory for them, the path stays as it is. */
int path_append(struct path *p, const char *s, uint32_t len);
int path_copy(struct path *p, struct path *from);
/* Appends a name, after a slash unless there is one already. */
int path_add(struct path *p, const char *name);
/* Takes off what path_add added. The name stays in the buffer, behind the end, until the next
 * change; it is returned. */
const char *path_cut(struct path *p);
void path_strip_slashes(struct path *p);
/* Takes ".", ".." and slashes to spare out of the text. That is right only for a path that is
 * known to lead somewhere: the VFS follows "..", and finds that "/none/.." does not exist.
 * There are no links, so the directory above is the one before it in the text. */
void path_normalize(struct path *p);

#endif
