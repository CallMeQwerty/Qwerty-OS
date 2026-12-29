#ifndef QWERTY_KERNEL_REQUEST_H
#define QWERTY_KERNEL_REQUEST_H

/* Work for the thread `main`. The windows, the theme, the settings and more belong to it and have
 * no locks (docs/architecture/threads.md), so a thread that wants something from them has `main`
 * do it. */

/* Has `main` call fn(arg), between two events of the desktop, and waits until fn has returned. In
 * `main` itself it is a plain call.
 *
 * The caller must not hold a mutex, because `main` could need it before it gets there. `main` in
 * turn must never wait for a thread that could ask it for something. */
void request_run(void (*fn)(void *arg), void *arg);

/* For `main`: does the first thing that another thread waits for, if there is one. Only one, so
 * that the keyboard and the mouse get their turn even if threads never stop asking. */
void request_serve(void);
/* Is there something to do? Then `main` must not wait for input. A new request ends input_wait. */
int request_pending(void);

#endif
