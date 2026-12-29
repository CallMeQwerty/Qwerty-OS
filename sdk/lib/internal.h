#ifndef QWERTY_SDK_INTERNAL_H
#define QWERTY_SDK_INTERNAL_H

/* What the parts of the library have in common. A program may use every name that the C standard
 * does not reserve, so the names in here start with two underscores. */

/* "NAME=value" each, and a NULL at the end. */
extern char **__environ;

/* Writes what the buffers of stdio still have. NULL in a program that has not written anything with
 * stdio, so that exit does not bring all of it into each program. */
extern int (*__flush_files)(void);

#endif
