#include "lib/listeners.h"

#include <stddef.h>

static int find(const struct listeners *l, listener_fn fn)
{
    for (int i = 0; i < l->count; i++)
        if (l->fn[i] == fn)
            return i;
    return -1;
}

int listeners_add(struct listeners *l, listener_fn fn)
{
    if (find(l, fn) >= 0)
        return 0;
    if (l->calling || l->count == LISTENERS_MAX)
        return -1;
    l->fn[l->count++] = fn;
    return 0;
}

/* Closes the gaps that removals during a call left. */
static void compact(struct listeners *l)
{
    int kept = 0;
    for (int i = 0; i < l->count; i++)
        if (l->fn[i])
            l->fn[kept++] = l->fn[i];
    l->count = kept;
}

void listeners_remove(struct listeners *l, listener_fn fn)
{
    int i = find(l, fn);
    if (i < 0)
        return;
    l->fn[i] = NULL;
    if (!l->calling)
        compact(l);
}

void listeners_call(struct listeners *l)
{
    l->calling++;
    for (int i = 0; i < l->count; i++)
        if (l->fn[i])
            l->fn[i]();
    if (--l->calling == 0)
        compact(l);
}
