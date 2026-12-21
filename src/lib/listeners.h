#ifndef QWERTY_LIB_LISTENERS_H
#define QWERTY_LIB_LISTENERS_H

/* A short list of functions to call after something changed, such as the theme: the desktop
 * repaints from one, and UI Settings updates its widgets from another. A module keeps one as
 * a static variable; zeroed, it is empty. */

/* Room for this many functions. */
#define LISTENERS_MAX 4

typedef void (*listener_fn)(void);

struct listeners {
    listener_fn fn[LISTENERS_MAX];              /* NULL: removed during a call */
    int count;
    int calling;                                /* how many listeners_call are running */
};

/* Adds fn at the end, unless it is in the list already. Returns 0 if fn is in the list now,
 * or -1 if the list is full or being called, which the caller must not ignore: lib/ cannot
 * panic, so the caller does. */
int listeners_add(struct listeners *l, listener_fn fn) __attribute__((warn_unused_result));
/* Takes fn out of the list, if it is in it. During a call fn is skipped from then on, and
 * the list closes the gap when the call ends. */
void listeners_remove(struct listeners *l, listener_fn fn);
/* Calls every function, in the order they were added. A function may remove listeners, but
 * not add any. */
void listeners_call(struct listeners *l);

#endif
