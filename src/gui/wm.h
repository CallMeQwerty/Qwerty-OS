#ifndef QWERTY_GUI_WM_H
#define QWERTY_GUI_WM_H

#include "gui/gfx.h"

/* The window manager: windows created at run time, their stacking order and focus, the
 * damaged part of the screen and how it is repainted, and where mouse and keyboard input
 * goes.
 *
 * A window is an app's content area inside a frame that the window manager draws: a
 * border and a title bar with the title and the minimize, maximize and close buttons,
 * sized by the theme. The user moves a window by its title bar and resizes it by its
 * edges and corners. The app describes its windows with a struct window_class, a set of
 * callbacks; the window manager calls them to paint the content area and to pass input
 * on.
 *
 * Nothing is painted right away. Every change invalidates the part of the screen it
 * affects, and wm_compose repaints that part, back to front: the desktop background, the
 * windows from bottom to top, then the taskbar. */

struct window;

enum wm_mouse_action {
    WM_MOUSE_DOWN,                              /* the left button went down */
    WM_MOUSE_MOVE,                              /* the pointer moved */
    WM_MOUSE_UP,                                /* the left button went up */
    /* The window lost the mouse without an UP, because it is hidden or destroyed: not a
     * click. */
    WM_MOUSE_CANCEL,
    /* The pointer left the content area, or the window was hidden while the pointer was
     * over it: whatever shows the pointer over the content (hover) should go. */
    WM_MOUSE_LEAVE,
};

struct wm_mouse_event {
    enum wm_mouse_action action;
    int x, y;                                   /* the pointer, in content coordinates */
    int buttons;                                /* after the event; bit 0 is the left one */
};

/* The callbacks run inside the event loop, one at a time. */
struct window_class {
    /* Paints the part damage of the content area. damage, the clip and the gfx origin
     * are in content coordinates: (0, 0) is the content area's top left corner. The
     * area is filled with the theme's surface color already. A focus change repaints the
     * whole window, so draw may look at wm_focused() == w. It must only paint: no
     * windows created, destroyed, raised, hidden, moved or resized, and no
     * wm_invalidate, which would repaint the window again on every pass. Required. */
    void (*draw)(struct window *w, struct rect damage);
    /* The mouse over the content area. Moves come while the pointer is over the content
     * area and the window is the top one there (hover), with WM_MOUSE_LEAVE when that
     * ends. A left-button press there comes as WM_MOUSE_DOWN; then the window holds the
     * mouse: it gets every move and the release, wherever the pointer is, and its
     * LEAVE waits until the release. Coordinates may lie outside the content area. If
     * the window is hidden or destroyed while it holds the mouse, by its own callbacks
     * too, it gets WM_MOUSE_CANCEL instead of the release, and must not destroy itself
     * in reply. The resize band along a resizable window's edges is not part of the
     * content area here. NULL ignores the mouse. */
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
    /* The close button was clicked (wm_close). It may ask first, hide the window or
     * destroy it. NULL destroys it. */
    void (*close)(struct window *w);
    /* The content area changed size: content_w and content_h are new, and the whole
     * window is invalidated. It must not create, destroy or resize windows. NULL if the
     * content needs no layout. */
    void (*resize)(struct window *w);
};
/* mouse and key may hide or destroy their own window, as long as they do not touch it
 * afterwards. */

struct window {
    const struct window_class *cls;
    /* Not copied: it must outlive the window, and stay for good if the window is pinned
     * to the taskbar (taskbar_pin), for example a string literal. */
    const char *title;
    void *data;                                 /* the app's, for its callbacks */

    /* Read these, but change them only through wm_move, wm_resize, wm_maximize,
     * wm_restore, wm_raise and wm_hide, which repaint what changed. */
    int x, y;                                   /* outer frame, screen coordinates */
    int content_w, content_h;                   /* the theme sets the frame around it */
    int visible;                                /* 0 while minimized or hidden */
    int maximized;
    /* While maximized: the frame's x and y, and the content size, to restore. */
    struct rect normal;

    /* Set these right after wm_create, which makes a window resizable down to
     * WM_MIN_W x WM_MIN_H. A window that is not resizable has no maximize button. */
    int resizable;
    int min_w, min_h;                           /* the smallest content size */

    /* The window manager's lists. Walk the windows with wm_first and wm_next. */
    struct window *prev, *next;                 /* every window, oldest first */
    struct window *below, *above;               /* the stacking order */
};

/* The smallest content size a resizable window gets unless it sets its own: room for
 * the title-bar buttons and a short title. */
#define WM_MIN_W 160
#define WM_MIN_H 64

/* Opens a window with its frame's top left corner at (x, y), on top of the others and
 * with the focus, and a content area of at least WM_MIN_W x WM_MIN_H. Returns NULL if the
 * heap is out of memory. data is stored in w->data. */
struct window *wm_create(const struct window_class *cls, const char *title, int x, int y,
                         int content_w, int content_h, void *data);
/* Closes w for good: calls its destroy callback, repaints what it covered and frees it.
 * The focus goes to the top window left. */
void wm_destroy(struct window *w);
/* What the close button does: w's close callback, or wm_destroy without one. */
void wm_close(struct window *w);

/* Shows w if it is hidden and puts it on top, which gives it the focus. */
void wm_raise(struct window *w);
/* Hides w: what the minimize button does. It keeps its place in the list of windows,
 * so the taskbar still shows it; the focus goes to the top window still shown. */
void wm_hide(struct window *w);
/* Moves w's frame to (x, y), kept where its title bar can still be grabbed. While w is
 * maximized, the new place is where wm_restore puts it. */
void wm_move(struct window *w, int x, int y);
/* Gives w's content area a new size, at least w->min_w x w->min_h. The frame's top left
 * corner stays, unless the title bar would leave the screen. While w is maximized, the
 * new size is what wm_restore gives it. */
void wm_resize(struct window *w, int content_w, int content_h);
/* Makes a resizable w fill the desktop above the taskbar, and wm_restore puts it back
 * where it was. A maximized window cannot be moved or resized with the mouse. */
void wm_maximize(struct window *w);
void wm_restore(struct window *w);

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
/* Repaints what was invalidated since the last call and presents it on the screen. It
 * starts from the screen's corner whatever the gfx origin is, so the panic hook can
 * repaint after a panic in a draw callback. */
void wm_compose(void);

/* Where the pointer starts, in screen coordinates, before the first wm_mouse. */
void wm_set_pointer(int x, int y);
/* Takes the pointer position, in screen coordinates, and the buttons (bit 0 left) after
 * each mouse packet. A left-button press raises the window under the pointer. By where
 * it lands, it then presses a title-bar button, which acts when the button goes up over
 * it; starts a resize on an edge or a corner; starts a drag on the title bar, or
 * maximizes or restores the window if it is the second click of a double click there;
 * or goes to the window's mouse callback. A press on the taskbar goes to the taskbar. */
void wm_mouse(int x, int y, int buttons);
/* A key from the keyboard: goes to the focused window's key callback. */
void wm_key(int c);
/* Once a second: calls every window's every_second callback. */
void wm_every_second(void);
/* Forgets a drag, a resize, a pressed title-bar button, a window's hold on the mouse and
 * the window under the pointer, without calling any window: for the panic hook, which
 * must not run app code. */
void wm_cancel_mouse(void);

#endif
