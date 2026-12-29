#ifndef _STDLIB_H
#define _STDLIB_H

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1

/* Ends the program, after the functions given to atexit, the last one first. A return from main
 * does the same. */
_Noreturn void exit(int status);
/* Ends it at once. */
_Noreturn void _Exit(int status);
/* Ends it at once with status 134, for a program that cannot go on. */
_Noreturn void abort(void);
/* There is room for 32 functions. Returns 0, or -1 if it is full. */
int   atexit(void (*function)(void));
char *getenv(const char *name);

#endif
