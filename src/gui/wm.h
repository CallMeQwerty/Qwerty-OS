#ifndef QWERTY_GUI_WM_H
#define QWERTY_GUI_WM_H

#include "drivers/timer.h"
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
 * windows from bottom to top, the taskbar, then the popup, if one is open (see the end of
 * this file). */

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

/* Two presses in the same place at most this many timer ticks apart are a double click. Half a
 * second is the usual default. */
#define WM_DOUBLE_CLICK_TICKS (TIMER_HZ / 2)

struct wm_mouse_event {
    enum wm_mouse_action action;
    int x, y;                                   /* the pointer, in content coordinates */
    int buttons;                                /* after the event; bit 0 is the left one */
    /* WM_MOUSE_DOWN: 2 for the second press of a double click, else 1. A third press counts
     * as 1 again. Every other action, the taskbar and popups: 0. */
    int clicks;
    /* WM_MOUSE_DOWN: 1 if the click before was at the same place, and the screen did not show yet
     * what it did when this press came: so it was meant for what was there before. */
    int unseen;
};

/* The callbacks run inside the event loop, one at a time. */
struct window_class {
    /* Paints the part damage of the content area. damage, the clip and the gfx origin
     * are in content coordinates: (0, 0) is the content area's top left corner. The
     * area is filled with the theme's surface color already. A focus change repaints the
     * whole window, so draw may look at wm_focused() == w. It must only paint: no
     * windows created, destroyed, raised, hidden, moved or resized, and no
     * wm_invalidate, which would repaint the window again on every pass. NULL for a window that
     * only shows a picture (wm_set_picture). */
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
    /* What would be lost if the machine went off now, by the name that the user knows, such as
     * a file's: the shell's halt and reboot name it instead of going on. NULL if nothing would.
     * It only looks: no questions, and nothing changes. The caller uses the name at once,
     * because it may be gone after the next event. NULL if the window never holds anything that
     * could be lost. */
    const char *(*unsaved)(struct window *w);
    /* The content area changed size: content_w and content_h are new, and the whole
     * window is invalidated. It must not create, destroy or resize windows. NULL if the
     * content needs no layout. */
    void (*resize)(struct window *w);
};
/* mouse and key may hide or destroy their own window, as long as they do not touch it
 * afterwards. */

struct window {
    const struct window_class *cls;
    const char *title;                          /* not copied: it must outlive the window */
    const char *note;                           /* see wm_set_note */
    void *data;                                 /* the app's, for its callbacks */
    uint32_t *picture;                          /* see wm_set_picture; NULL: draw paints */
    int picture_w, picture_h;

    /* Read these, but change them only through wm_move, wm_resize, wm_maximize,
     * wm_restore, wm_raise and wm_hide, which repaint what changed. A new screen size
     * (wm_screen_changed) changes them too. */
    int x, y;                                   /* outer frame, screen coordinates */
    int content_w, content_h;                   /* the theme sets the frame around it */
    int visible;                                /* 0 while minimized or hidden */
    int maximized;
    /* Hidden by wm_hide_closed: closed, though not destroyed. wm_raise clears it. */
    int closed;
    /* Where the user or the app put the window, maximized or not: the frame's x and y, and the
     * content size. On a desktop smaller than home_w x home_h, the one it was put on, the window
     * is moved in; on one smaller than sized_w x sized_h, the one where it got its size, it is
     * made smaller as far as it takes. On a larger one it is back at home. */
    struct rect home;
    int home_w, home_h;
    int sized_w, sized_h;
    uint32_t number;                            /* no other window ever has the same */
    /* The window manager's own, for wm_press_answers: whether the content waits for the repaint
     * that shows it, and the tick after that repaint. */
    int fresh;
    uint32_t seen;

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
 * with the focus, and a content area of at least WM_MIN_W x WM_MIN_H. The place is one on the
 * desktop of the default mode; on a smaller desktop the window is moved in. Returns NULL if
 * the heap is out of memory. data is stored in w->data. */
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
/* Hides w as closed rather than minimized: the taskbar leaves it out until wm_raise shows
 * it again. For a close callback that keeps its window, such as the Terminal's, so that it
 * closes like the others. */
void wm_hide_closed(struct window *w);
/* What w is busy with: it shows after the title in the title bar, as in "Terminal: cp", and not on
 * the taskbar button, which has no room for it. NULL or an empty string is nothing. It is not
 * copied, so call this again after a change of the text. */
void wm_set_note(struct window *w, const char *note);
/* Shows a picture of pw x ph pixels as w's content, instead of calling draw. This is for content
 * that is drawn elsewhere, such as in a program: w can then be repainted at any time without asking
 * for it. The pixels are from the heap, one row after the other. w takes them over, and frees them
 * when it gets another picture and when it is destroyed. The picture is at the content's top left
 * corner: what is too large is cut off, and beside a smaller one is the surface color. To change
 * some of it, write to w->picture and call wm_invalidate_content. With NULL, draw paints again. */
void wm_set_picture(struct window *w, uint32_t *pixels, int pw, int ph);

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

/* The screen has another size now, and the pointer is at (x, y): closes the popup, ends what the
 * mouse holds with WM_MOUSE_CANCEL, puts every window, hidden ones too, where it can be reached
 * (see home in struct window) and invalidates the whole screen. */
void wm_screen_changed(int x, int y);
/* Moves w so far in that its whole frame is on the desktop, for something that the user must see.
 * Its home stays, so the next change of the resolution puts it back there. */
void wm_move_in(struct window *w);
/* If wm_move_in has moved w, its place becomes its home. */
void wm_stay(struct window *w);

/* The window with the focus: the top window that is shown. NULL if none is. */
struct window *wm_focused(void);
/* Every window, shown or hidden, oldest first: the taskbar's order. NULL at the end. */
struct window *wm_first(void);
struct window *wm_next(const struct window *w);
/* The oldest window that holds something unsaved, shown or hidden, with its name in *what (see
 * unsaved in struct window_class). NULL if there is none, as without the desktop. */
struct window *wm_unsaved(const char **what);

/* Where w's outer frame and its content area are, in screen coordinates. */
struct rect wm_frame_rect(const struct window *w);
struct rect wm_content_rect(const struct window *w);

/* Marks r, in screen coordinates, to be repainted by the next wm_compose. Only for `main`, like all
 * of the desktop: it panics in another thread (kernel/request.h). */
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
 * each mouse packet, and the tick when it came: times between clicks are those between their
 * packets, however late the desktop gets to them. A left-button press raises the window
 * under the pointer. By where it lands, it then presses a title-bar button, which acts when
 * the button goes up over it; starts a resize on an edge or a corner; starts a drag on the
 * title bar, or maximizes or restores the window if it is the second click of a double click
 * there; or goes to the window's mouse callback. The taskbar gets the mouse the way a window's
 * content area does (taskbar_mouse). While a popup is open, it takes the mouse (see
 * struct wm_popup). A press as soon after a click as the second one of a double click does
 * nothing at all if the click put something else there: another window, the desktop, the taskbar
 * or a popup, or another part of a window that has moved. So does a later one that came before the
 * screen showed that. */
void wm_mouse(int x, int y, int buttons, uint32_t tick);
/* The content of w asks something from now on, and nobody can have read it before the next
 * wm_compose is over. */
void wm_ask(struct window *w);
/* For a WM_MOUSE_DOWN that w gets: can it be the answer to what w asks (wm_ask)? It can if it came
 * later than the time of a double click after the question was on the screen, and after the end of
 * the last press, wherever that was and whether it did anything or not. A new resolution, or
 * showing w again after it was hidden, puts the question on the screen anew. */
int wm_press_answers(const struct window *w);
/* The key that keyboard_poll returned last: goes to the open popup, or else to the focused
 * window's key callback. While it is held down, its repeats go only to what got the press. */
void wm_key(int c);
/* Once a second: calls every window's every_second callback. */
void wm_every_second(void);
/* Forgets a drag, a resize, a pressed title-bar button, a window's or the taskbar's hold on
 * the mouse and what is under the pointer, without calling any window or the taskbar: for
 * the panic hook, which must not run app code. */
void wm_cancel_mouse(void);

/* ---------- popups ----------
 *
 * A popup is a box without a frame that stays above the windows and the taskbar while it
 * is open, such as the start menu. At most one is open at a time. It is not a window: it
 * has no title bar, focus or taskbar button, and the focused window keeps the focus. While
 * it is open it gets every key from the keyboard and the mouse over it. A left-button
 * press anywhere else closes it and goes no further, so the press that closes it does not
 * also click what is under the pointer. The caller owns the struct wm_popup and keeps it
 * while the popup is open. */

struct wm_popup {
    struct rect rect;                           /* where it is, in screen coordinates */
    /* Paints damage, in the popup's coordinates: (0, 0) is rect's top left corner, and
     * damage, the clip and the gfx origin are relative to it. It paints the whole box,
     * background and border included, and only paints, like a window's draw. Required. */
    void (*draw)(struct wm_popup *p, struct rect damage);
    /* The mouse, in the popup's coordinates, the way a window's mouse callback gets it
     * over its content area: moves while the pointer is over the popup, WM_MOUSE_LEAVE
     * when it leaves, WM_MOUSE_DOWN for a press inside it, then every move and the
     * WM_MOUSE_UP wherever the pointer is. It may close the popup. NULL ignores the mouse. */
    void (*mouse)(struct wm_popup *p, const struct wm_mouse_event *e);
    /* A key typed on the keyboard while the popup is open. It may close the popup. NULL
     * ignores keys. */
    void (*key)(struct wm_popup *p, int c);
    /* After the popup closed, by wm_close_popup, a press outside it or another popup
     * opening; not after wm_cancel_popup. NULL if there is nothing to do. */
    void (*closed)(struct wm_popup *p);
};

/* Opens p above everything, at p->rect, and closes the popup that was open. It takes the
 * mouse from the windows and the taskbar: the hover there ends with WM_MOUSE_LEAVE, and a
 * window that holds the mouse gets WM_MOUSE_CANCEL. */
void wm_open_popup(struct wm_popup *p);
/* Closes the open popup, if there is one, and calls its closed callback. The window or the
 * taskbar under the pointer gets the hover back at once. */
void wm_close_popup(void);
/* The open popup, or NULL. */
struct wm_popup *wm_current_popup(void);
/* Marks r, in the open popup's coordinates, to be repainted. */
void wm_invalidate_popup(struct rect r);
/* Closes the popup without calling it: for the panic hook, which must not run its code. */
void wm_cancel_popup(void);

#endif
