#ifndef QWERTY_APPS_TEXT_FILE_H
#define QWERTY_APPS_TEXT_FILE_H

#include "apps/text.h"

#include <stdint.h>

/* Text files: loading and saving a struct text. Like apps/text.h it has no window, and the
 * functions return 0, a TEXT_ERR_ or a VFS_ERR_ code. */

/* What a file had in it, to find out later whether somebody else has changed or removed it. The
 * file systems keep no time for that. */
struct text_print {
    uint32_t len;
    uint64_t hash;
    uint32_t seen;                              /* vfs_changes() then, or a little before */
    int gone;                                   /* was the file gone, the last time that ... */
    uint32_t looked;                            /* ... text_file_gone looked? vfs_changes() then */
};

/* Loads the file at path into *t, with the caret at the start, and its print into *print. After
 * an error both are as they were. */
int text_load(struct text *t, const char *path, struct text_print *print);
/* Saves t as the file at path, an absolute one, whether there is one or not, and puts its print
 * into *print. The text goes into a new file in the same folder first, which then takes the
 * place of the old one, so after an error the old one is as it was. If there is no memory, it
 * empties the history and tries once more. */
int text_save(struct text *t, const char *path, struct text_print *print);
/* Puts the print of the file at path into *print. It can be any file, also a large one. */
int text_print_file(const char *path, struct text_print *print);
/* Is there something else at path than when *print was taken? Returns 1 or 0, or an error, such as
 * VFS_ERR_NOT_FOUND if there is nothing. */
int text_file_differs(const char *path, struct text_print *print);
/* Is there no file at path any more, whose print is *print? It was removed or has another name now,
 * or a folder above it has. One that is there again is not gone, whatever is in it. Returns 1 or 0,
 * and keeps that in print->gone. After an error, such as that of a disk, nobody knows, and
 * print->gone stays as it was. As long as nothing in the tree changes, it does not look again. */
int text_file_gone(const char *path, struct text_print *print);

#endif
