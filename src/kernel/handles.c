#include "kernel/handles.h"
#include "arch/x86/cpu.h"
#include "kernel/panic.h"

#include <stddef.h>
#include <stdint.h>

/* The tables and the counts change with interrupts off, which takes a few instructions. A mutex
 * would have to be held while an object is used, and a read from a disk or a wait for a key would
 * then keep every other handle waiting. */

/* What a reserved handle leads to. Nobody asks for its type. */
static struct object reserved;

void object_init(struct object *o, const struct object_type *type)
{
    o->type = type;
    o->holds = 1;
}

void object_hold(struct object *o)
{
    uint32_t flags = irq_save();
    o->holds++;
    irq_restore(flags);
}

void object_put(struct object *o)
{
    uint32_t flags = irq_save();
    if (o->holds == 0)
        panic("An object was put back more often than it was held");
    uint32_t left = --o->holds;
    irq_restore(flags);
    if (left == 0)
        o->type->destroy(o);
}

int handle_reserve(struct handle_table *t)
{
    int handle = -1;
    uint32_t flags = irq_save();
    for (int i = 0; i < HANDLE_MAX && handle < 0; i++)
        if (!t->object[i])
            handle = i;
    if (handle >= 0)
        t->object[handle] = &reserved;
    irq_restore(flags);
    return handle;
}

/* Only who reserved the handle gets here, and one word is written at once. */
static void end_reservation(struct handle_table *t, int handle, struct object *o)
{
    if (handle < 0 || handle >= HANDLE_MAX || t->object[handle] != &reserved)
        panic("A handle is set that is not reserved");
    t->object[handle] = o;
}

void handle_set(struct handle_table *t, int handle, struct object *o)
{
    end_reservation(t, handle, o);
}

void handle_cancel(struct handle_table *t, int handle)
{
    end_reservation(t, handle, NULL);
}

/* The object behind an open handle, or NULL. The caller has interrupts off. */
static struct object *look_up(const struct handle_table *t, int handle)
{
    if (handle < 0 || handle >= HANDLE_MAX || t->object[handle] == &reserved)
        return NULL;
    return t->object[handle];
}

struct object *handle_get(struct handle_table *t, int handle, const struct object_type *type)
{
    uint32_t flags = irq_save();
    struct object *o = look_up(t, handle);
    if (o && type && o->type != type)
        o = NULL;
    if (o)
        o->holds++;
    irq_restore(flags);
    return o;
}

int handle_close(struct handle_table *t, int handle)
{
    uint32_t flags = irq_save();
    struct object *o = look_up(t, handle);
    if (o)
        t->object[handle] = NULL;
    irq_restore(flags);
    if (!o)
        return -1;
    object_put(o);
    return 0;
}

void handle_close_all(struct handle_table *t)
{
    if (!irq_enabled())
        panic("The handles of a table are closed with interrupts off");
    for (int i = 0; i < HANDLE_MAX; i++)
        handle_close(t, i);
}
