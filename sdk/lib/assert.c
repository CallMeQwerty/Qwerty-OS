#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include <qwerty/sys.h>

/* Without stdio, so that it does not come into each program that has an assert. */
void __assert_fail(const char *file, const char *line, const char *function, const char *condition)
{
    const char *const text[] = { file, ":", line, ": ", function, ": not true: ", condition, "\n" };
    for (size_t i = 0; i < sizeof(text) / sizeof(text[0]); i++)
        sys_write(SYS_HANDLE_ERROR, text[i], strlen(text[i]));
    abort();
}
