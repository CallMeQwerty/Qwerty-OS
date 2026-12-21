#include "lib/listeners.h"

static int find(const struct listeners *l, listener_fn fn)
{
    for (int i = 0; i < l->count; i++)
        if (l->fn[i] == fn)
            return i;
    return -1;
}

void listeners_add(struct listeners *l, listener_fn fn)
{
    if (find(l, fn) < 0 && l->count < LISTENERS_MAX)
        l->fn[l->count++] = fn;
}

void listeners_remove(struct listeners *l, listener_fn fn)
{
    int i = find(l, fn);
    if (i < 0)
        return;
    for (l->count--; i < l->count; i++)
        l->fn[i] = l->fn[i + 1];
}

void listeners_call(const struct listeners *l)
{
    for (int i = 0; i < l->count; i++)
        l->fn[i]();
}
