#ifndef QWERTY_GUI_WM_H
#define QWERTY_GUI_WM_H

#include "gui/gfx.h"

/* The window manager: windows created at run time, their stacking order and focus, the
 * damaged part of the screen and how it is repainted, and where mouse and keyboard input
 * goes.
 *
 * A window is an app's content area inside a frame that the window manager draws: a
 * border and a title bar with the title and a close button, sized by the theme. The app
 * describes its windows with a struct window_class, a set of callbacks; the window
 * manager calls them to paint the content area and to pass input on.
 *
 * Nothing is painted right away. Every change invalidates the part of the screen it
 * affects, and wm_compose repaints that part, back to front: the desktop background, the
 * windows from bottom to top, then the taskbar. */

struct window;

enum wm_mouse_action {
    WM_MOUSE_DOWN,                              /* the left button went down */
    WM_MOUSE_MOVE,                              /* the pointer moved, the button still down */
    WM_MOUSE_UP,                                /* the left button went up */
};

struct wm_mouse_event {
    enum wm_mouse_action action;
    int x, y;                                   /* the pointer, in content coordinates */
};

struct window_class {
    /* Paints the part damage of the content area. damage, the clip and the gfx origin
     * are in content coordinates: (0, 0) is the content area's top left corner. The
     * area is filled with the theme's surface color already. Required. */
    void (*draw)(struct window *w, struct rect damage);
    /* A left-button press in the content area, then every move until the button goes
     * up and the release, wherever the pointer is: the window keeps the mouse until
     * then. Coordinates may lie outside the content area. NULL ignores the mouse. */
    void (*mouse)(struct window *w, const struct wm_mouse_event *e);
    /* A key typed on the keyboard while the window has the focus. NULL ignores it. */
    void (*key)(struct window *w, int c);
    /* Called once a second for every window, hidden ones too, to repaint what changes
     * with time (wm_invalidate_content). It must not create or destroy windows. NULL if
     * nothing changes. */
    void (*every_second)(struct window *w);
    /* Called by wm_destroy just before the window is freed, to free w->data and forget
     * w. NULL if there is nothing to do. */
    void (*destroy)(struct window *w);
};

struct window {
    const struct window_class *cls;
    const char *title;                          /* not copied: must outlive the window */
    void *data;                                 /* the app's, for its callbacks */

    /* Read these, but change them only through wm_move, wm_raise and wm_hide, which
     * repaint what changed. */
    int x, y;                                   /* outer frame, screen coordinates */
    int content_w, content_h;                   /* the theme sets the frame around it */
    int visible;

    /* The window manager's lists. Walk the windows with wm_first and wm_next. */
    struct window *prev, *next;                 /* every window, oldest first */
    struct window *below, *above;               /* the stacking order */
};

/* Opens a window with its frame's top left corner at (x, y), on top of the others and
 * with the focus. Returns NULL if the heap is out of memory. data is stored in w->data. */
struct window *wm_create(const struct window_class *cls, const char *title, int x, int y,
                         int content_w, int content_h, void *data);
/* Closes w for good: calls its destroy callback, repaints what it covered and frees it.
 * The focus goes to the top window left. */
void wm_destroy(struct window *w);

/* Shows w if it is hidden and puts it on top, which gives it the focus. */
void wm_raise(struct window *w);
/* Hides w. It keeps its place in the list of windows, so the taskbar still shows it;
 * the focus goes to the top window still shown. */
void wm_hide(struct window *w);
/* Moves w's frame to (x, y), kept where its title bar can still be grabbed. */
void wm_move(struct window *w, int x, int y);

/* The window with the focus: the top window that is shown. NULL if none is. */
struct window *wm_focused(void);
/* Every window, shown or hidden, oldest first: the taskbar's order. NULL at the end. */
struct window *wm_first(void);
struct window *wm_next(const struct window *w);

/* Where w's outer frame and its content area are, in screen coordinates. */
struct rect wm_frame_rect(const struct window *w);
struct rect wm_content_rect(const struct window *w);

/* Marks r, in screen coordinates, to be repainted by the next wm_compose. */
void wm_invalidate(struct rect r);
/* The same for r in w's content coordinates. Does nothing while w is hidden: wm_raise
 * repaints the whole window when it shows it again. */
void wm_invalidate_content(struct window *w, struct rect r);
/* Repaints what was invalidated since the last call and presents it on the screen. */
void wm_compose(void);

/* Takes the pointer position, in screen coordinates, and the buttons (bit 0 left) after
 * each mouse packet. A left-button press raises the window under the pointer and, by
 * where it lands, closes it, starts a drag on the title bar or goes to the window's
 * mouse callback; a press on the taskbar goes to the taskbar. */
void wm_mouse(int x, int y, int buttons);
/* A key from the keyboard: goes to the focused window's key callback. */
void wm_key(int c);
/* Once a second: calls every window's every_second callback. */
void wm_every_second(void);
/* Ends a drag, and a window's hold on the mouse as if the button went up. */
void wm_release_mouse(void);

#endif
