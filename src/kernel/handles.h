#ifndef QWERTY_KERNEL_HANDLES_H
#define QWERTY_KERNEL_HANDLES_H

#include <stdint.h>

/* Handles: the small numbers by which somebody names what is open. Each owner has a table of its
 * own, so that its numbers mean nothing in another one: the kernel has one for its files, and with
 * user mode every process gets one.
 *
 * A table does not care what its handles lead to. That is a structure that begins with a struct
 * object, whose type says what it is. Several handles can lead to one object, also from different
 * tables: it counts how often it is held, and goes when nobody holds it any more.
 *
 * Any thread may use a table, also one that another thread is using. Nothing here waits, but the
 * end of an object can. Interrupt handlers must not use it. */

struct object;

struct object_type {
    /* Nobody holds o any more: gives back what it has, and its memory. */
    void (*destroy)(struct object *o);
};

struct object {
    const struct object_type *type;
    uint32_t holds;
};

/* Begins an object that the caller holds. */
void object_init(struct object *o, const struct object_type *type);
void object_hold(struct object *o);
void object_put(struct object *o);

#define HANDLE_MAX 64                           /* in a table */

/* One that is all zeros is empty. */
struct handle_table {
    struct object *object[HANDLE_MAX];          /* NULL: free */
};

/* Takes the lowest free handle, or returns -1 if there is none. Until handle_set it leads nowhere,
 * so whoever opens something can take the handle first, and then has it for sure. */
int handle_reserve(struct handle_table *t);
/* Has the reserved handle lead to o. The caller's hold on o goes to the table. */
void handle_set(struct handle_table *t, int handle, struct object *o);
/* Frees a handle that was reserved and is not needed after all. */
void handle_cancel(struct handle_table *t, int handle);

/* What handle leads to, held for the caller, or NULL if it is not open or leads to another type.
 * With type NULL, any will do. */
struct object *handle_get(struct handle_table *t, int handle, const struct object_type *type);

/* Frees the handle and puts back what it led to. Returns -1 if it is not open. Whoever still uses
 * the object holds it, so that can go on. */
int handle_close(struct handle_table *t, int handle);
/* The same for all of them. Nobody else may use the table any more. Interrupts must be on: the end
 * of a removed file writes to its disk, which refuses that otherwise, and nobody would notice that
 * the space stays taken. So a process closes its handles before thread_exit, which turns them off,
 * and turns them on first if a fault ended it. */
void handle_close_all(struct handle_table *t);

#endif
