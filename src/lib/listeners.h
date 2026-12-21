#ifndef QWERTY_LIB_LISTENERS_H
#define QWERTY_LIB_LISTENERS_H

/* A short list of functions to call after something changed, such as the theme: the desktop
 * repaints from one, and UI Settings updates its widgets from another. A module keeps one as
 * a static variable; zeroed, it is empty. */

/* Room for this many functions; listeners_add leaves out the rest. */
#define LISTENERS_MAX 4

typedef void (*listener_fn)(void);

struct listeners {
    listener_fn fn[LISTENERS_MAX];
    int count;
};

/* Adds fn at the end, unless it is in the list already. */
void listeners_add(struct listeners *l, listener_fn fn);
/* Takes fn out of the list, if it is in it. */
void listeners_remove(struct listeners *l, listener_fn fn);
/* Calls every function, in the order they were added. They must not add or remove any. */
void listeners_call(const struct listeners *l);

#endif
