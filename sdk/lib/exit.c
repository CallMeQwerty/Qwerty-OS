#include <stddef.h>
#include <stdlib.h>

#include <qwerty/sys.h>

#include "internal.h"

#define AT_EXIT_MAX 32                          /* as many as the C standard asks for */

char **__environ;
int (*__flush_files)(void);

static void (*at_exit[AT_EXIT_MAX])(void);
static int at_exit_count;

int atexit(void (*function)(void))
{
    if (at_exit_count == AT_EXIT_MAX)
        return -1;
    at_exit[at_exit_count++] = function;
    return 0;
}

void exit(int status)
{
    while (at_exit_count > 0)                   /* one of them can add another */
        at_exit[--at_exit_count]();
    if (__flush_files)
        __flush_files();
    _Exit(status);
}

void _Exit(int status)
{
    sys_exit(status);
}

void abort(void)
{
    _Exit(134);
}

char *getenv(const char *name)
{
    for (char **e = __environ; *e; e++) {
        size_t i = 0;
        while (name[i] && (*e)[i] == name[i])
            i++;
        if (!name[i] && (*e)[i] == '=')
            return *e + i + 1;
    }
    return NULL;
}
