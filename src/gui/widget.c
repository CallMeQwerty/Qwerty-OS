#include "gui/widget.h"
#include "drivers/keyboard.h"
#include "gui/gfx.h"
#include "gui/theme.h"
#include "gui/wm.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

/* Sizes from the component rules in docs/design/README.md, in pixels. */
#define BUTTON_H     24                         /* buttons and segmented controls */
#define BUTTON_MIN_W 80                         /* buttons and segments */
#define BUTTON_PAD   12                         /* text inset in buttons and segments */
#define BOX          16                         /* checkbox and radio button */
#define BOX_GAP      8                          /* from the box to its text */
#define OPTION_STEP  24                         /* from one radio option to the next */
#define DOT          8                          /* the mark of the chosen radio option */
#define SLIDER_H     16
#define TRACK_Y      6                          /* the slider's track, inside its height */
#define TRACK_H      4
#define THUMB_W      8
#define RING         2                          /* focus ring width */
#define RING_OUT     4                          /* how far the ring reaches out: 2 px gap */

/* The check mark of a checked box: 10 x 7, 2 px strokes, drawn at (3, 4) in the box. */
#define CHECK_W 10
#define CHECK_H 7
#define CHECK_X 3
#define CHECK_Y 4
static const uint8_t check_mark[] = {
    0x00, 0xC0,                                 /* ........## */
    0x01, 0x80,                                 /* .......##. */
    0x03, 0x00,                                 /* ......##.. */
    0xC6, 0x00,                                 /* ##...##... */
    0x6C, 0x00,                                 /* .##.##.... */
    0x38, 0x00,                                 /* ..###..... */
    0x10, 0x00,                                 /* ...#...... */
};

/* Has the window manager sent a move without a button? Until it does, nothing would end a
 * hover once the button is up, so the hover is dropped then. */
static int hover_moves;

/* ---------- geometry ---------- */

static int text_w(const char *s)
{
    return (int)strlen(s) * GFX_GLYPH_W;
}

static int round_up4(int v)
{
    return (v + 3) & ~3;
}

static int has_parts(const struct widget *wd)
{
    return wd->kind == WIDGET_RADIO || wd->kind == WIDGET_SEGMENTED;
}

/* Can wd take the focus and input? Labels cannot, nor a radio group or segmented control
 * without options. */
static int interactive(const struct widget *wd)
{
    if (has_parts(wd) && wd->count <= 0)
        return 0;
    return wd->kind != WIDGET_LABEL && wd->enabled && wd->visible;
}

/* What a repaint of wd covers: its bounds and, if it can have it, the focus ring. */
static struct rect outer(const struct widget *wd)
{
    if (wd->kind == WIDGET_LABEL)
        return wd->r;
    return rect_make(wd->r.x - RING_OUT, wd->r.y - RING_OUT, wd->r.w + 2 * RING_OUT,
                     wd->r.h + 2 * RING_OUT);
}

/* Option i of a radio group or a segmented control: the box and its text, or the segment. */
static struct rect part_rect(const struct widget *wd, int i)
{
    if (wd->kind == WIDGET_RADIO)
        return rect_make(wd->r.x, wd->r.y + i * OPTION_STEP, BOX + BOX_GAP + text_w(wd->options[i]),
                         BOX);
    if (wd->kind == WIDGET_SEGMENTED) {
        int w = wd->count > 0 ? wd->r.w / wd->count : 0;
        return rect_make(wd->r.x + i * w, wd->r.y, w, wd->r.h);
    }
    return wd->r;
}

/* (a * b + add) / c, rounded down, with a 64-bit product, so that a slider's range cannot
 * overflow. The x86 div instruction divides a 64-bit number by a 32-bit one, which spares
 * libgcc's 64-bit division. The quotient must fit in 32 bits: the callers keep it at most
 * b. */
static uint32_t mul_div(uint32_t a, uint32_t b, uint32_t add, uint32_t c)
{
    uint64_t n = (uint64_t)a * b + add;
    uint32_t q, r;
    __asm__("divl %4" : "=a"(q), "=d"(r) : "a"((uint32_t)n), "d"((uint32_t)(n >> 32)), "rm"(c));
    (void)r;
    return q;
}

/* The slider's thumb is THUMB_W wide; its left edge goes from r.x at min to the right end
 * at max. */
static int thumb_x(const struct widget *wd)
{
    int span = wd->r.w - THUMB_W;
    if (span <= 0 || wd->max <= wd->min)
        return wd->r.x;
    uint32_t range = (uint32_t)wd->max - (uint32_t)wd->min;
    return wd->r.x +
           (int)mul_div((uint32_t)wd->value - (uint32_t)wd->min, (uint32_t)span, 0, range);
}

/* The value whose thumb is centered nearest to x. */
static int slider_value_at(const struct widget *wd, int x)
{
    int span = wd->r.w - THUMB_W;
    if (span <= 0 || wd->max <= wd->min)
        return wd->min;
    int pos = x - wd->r.x - THUMB_W / 2;
    if (pos < 0)
        pos = 0;
    if (pos > span)
        pos = span;
    uint32_t range = (uint32_t)wd->max - (uint32_t)wd->min;
    return (int)((uint32_t)wd->min +
                 mul_div((uint32_t)pos, range, (uint32_t)span / 2, (uint32_t)span));
}

/* value, kept in wd's range. */
static int clamped(const struct widget *wd, int value)
{
    int lo, hi;
    switch (wd->kind) {
    case WIDGET_CHECKBOX:
        return value != 0;
    case WIDGET_RADIO:
    case WIDGET_SEGMENTED:
        lo = 0;
        hi = wd->count > 0 ? wd->count - 1 : 0;
        break;
    case WIDGET_SLIDER:
        lo = wd->min;
        hi = wd->max;
        break;
    default:
        return value;
    }
    return value < lo ? lo : value > hi ? hi : value;
}

/* The interactive widget at (x, y) and, in a radio group or a segmented control, the option
 * there in *part; -1 elsewhere. NULL if there is none. Where widgets overlap, the one
 * painted last. */
static struct widget *widget_at(struct widget_panel *p, int x, int y, int *part)
{
    struct widget *found = NULL;
    *part = -1;
    /* The last one wins, as it is painted last, on top. */
    for (struct widget *wd = p->first; wd; wd = wd->next) {
        if (!interactive(wd) || !rect_contains(wd->r, x, y))
            continue;
        if (!has_parts(wd)) {
            found = wd;
            *part = -1;
            continue;
        }
        for (int i = 0; i < wd->count; i++) {
            if (rect_contains(part_rect(wd, i), x, y)) {
                found = wd;
                *part = i;
                break;
            }
        }
    }
    return found;
}

/* ---------- state ---------- */

static void repaint(struct widget *wd)
{
    if (wd->panel && wd->panel->win)
        wm_invalidate_content(wd->panel->win, outer(wd));
}

/* Is the pointer over option part of wd (-1 for a widget without options), with no button
 * held? */
static int hovered(const struct widget_panel *p, const struct widget *wd, int part)
{
    return !p->pressed && p->hot == wd && p->hot_part == part;
}

/* Is option part of wd held down, with the pointer still over it? */
static int held_down(const struct widget_panel *p, const struct widget *wd, int part)
{
    return p->pressed == wd && p->pressed_part == part && p->hot == wd;
}

static void set_hot(struct widget_panel *p, struct widget *wd, int part)
{
    if (!wd)
        part = -1;
    if (wd == p->hot && part == p->hot_part)
        return;
    if (p->hot)
        repaint(p->hot);
    p->hot = wd;
    p->hot_part = part;
    if (wd)
        repaint(wd);
}

static void set_focus(struct widget_panel *p, struct widget *wd, int shown)
{
    if (wd == p->focus && shown == p->focus_shown)
        return;
    if (p->focus)
        repaint(p->focus);
    p->focus = wd;
    p->focus_shown = shown;
    if (wd)
        repaint(wd);
}

/* Takes away whatever wd had of the panel, when it is disabled or hidden. */
static void forget(struct widget *wd)
{
    struct widget_panel *p = wd->panel;
    if (!p)
        return;
    if (p->focus == wd)
        p->focus = NULL;
    if (p->hot == wd)
        p->hot = NULL;
    if (p->pressed == wd)
        p->pressed = NULL;
}

/* Sets the value the user chose and tells the app. It is the last thing any input path
 * does, because on_change may destroy the window. */
static void user_change(struct widget *wd, int value)
{
    value = clamped(wd, value);
    if (value == wd->value)
        return;
    wd->value = value;
    repaint(wd);
    if (wd->on_change)
        wd->on_change(wd, wd->change_user);
}

/* A click on option part of wd, or Space: also the last thing an input path does. */
static void activate(struct widget *wd, int part)
{
    switch (wd->kind) {
    case WIDGET_BUTTON:
        if (wd->on_click)
            wd->on_click(wd, wd->click_user);
        break;
    case WIDGET_CHECKBOX:
        user_change(wd, !wd->value);
        break;
    case WIDGET_RADIO:
    case WIDGET_SEGMENTED:
        user_change(wd, part);
        break;
    default:
        break;
    }
}

/* ---------- drawing ---------- */

static void frame(struct rect r, int width, uint32_t color)
{
    gfx_fill(r.x, r.y, r.w, width, color);
    gfx_fill(r.x, r.y + r.h - width, r.w, width, color);
    gfx_fill(r.x, r.y + width, width, r.h - 2 * width, color);
    gfx_fill(r.x + r.w - width, r.y + width, width, r.h - 2 * width, color);
}

/* The focus ring: RING px, RING_OUT - RING px outside r. */
static void focus_ring(struct rect r)
{
    frame(rect_make(r.x - RING_OUT, r.y - RING_OUT, r.w + 2 * RING_OUT, r.h + 2 * RING_OUT), RING,
          theme_current()->surface_accent);
}

/* text in the middle of r, cut off at its edges. */
static void centered_text(struct rect r, const char *text, uint32_t color)
{
    struct rect saved = gfx_narrow_clip(r);
    gfx_text(r.x + (r.w - text_w(text)) / 2, r.y + (r.h - GFX_GLYPH_H) / 2, text, color, 0, 0);
    gfx_set_clip(saved);
}

static void draw_label(const struct widget *wd)
{
    const struct theme *t = theme_current();
    uint32_t color = !wd->enabled                  ? t->text_disabled
                     : wd->style == WIDGET_HEADING ? t->surface_accent
                     : wd->style == WIDGET_MUTED   ? t->surface_text_muted
                                                   : t->surface_text;
    gfx_text(wd->r.x, wd->r.y, wd->text, color, 0, 0);
}

static void draw_button(const struct widget_panel *p, const struct widget *wd)
{
    const struct theme *t = theme_current();
    int primary = wd->style == WIDGET_PRIMARY;
    uint32_t bg, fg = primary ? t->accent_text : t->surface_text;

    if (!wd->enabled) {
        bg = t->control;
        fg = t->text_disabled;
    } else if (held_down(p, wd, -1)) {
        bg = primary ? t->accent_pressed : t->control_pressed;
    } else if (hovered(p, wd, -1)) {
        bg = primary ? t->accent_hover : t->control_hover;
    } else {
        bg = primary ? t->accent : t->control;
    }
    gfx_fill(wd->r.x, wd->r.y, wd->r.w, wd->r.h, bg);
    centered_text(wd->r, wd->text, fg);
}

/* The 16 x 16 box of a checkbox or a radio button at (x, y), and its text. under: the
 * pointer is over it, or it is held down. */
static void draw_box(int x, int y, const char *text, int enabled, int under, int checked, int radio)
{
    const struct theme *t = theme_current();
    struct rect box = rect_make(x, y, BOX, BOX);

    if (!enabled) {
        if (checked && !radio) {
            gfx_fill(x, y, BOX, BOX, t->text_disabled);
            gfx_bitmap(x + CHECK_X, y + CHECK_Y, CHECK_W, CHECK_H, check_mark, t->field);
        } else {
            gfx_fill(x, y, BOX, BOX, t->control);
            frame(box, 1, t->text_disabled);
            if (checked)
                gfx_fill(x + (BOX - DOT) / 2, y + (BOX - DOT) / 2, DOT, DOT, t->text_disabled);
        }
    } else if (checked && !radio) {
        gfx_fill(x, y, BOX, BOX, t->surface_accent);
        gfx_bitmap(x + CHECK_X, y + CHECK_Y, CHECK_W, CHECK_H, check_mark, t->field);
    } else {
        gfx_fill(x, y, BOX, BOX, t->field);
        frame(box, 1, under || checked ? t->surface_accent : t->control_border);
        if (checked)
            gfx_fill(x + (BOX - DOT) / 2, y + (BOX - DOT) / 2, DOT, DOT, t->surface_accent);
    }
    gfx_text(x + BOX + BOX_GAP, y, text, enabled ? t->surface_text : t->text_disabled, 0, 0);
}

static void draw_checkbox(const struct widget_panel *p, const struct widget *wd)
{
    int under = hovered(p, wd, -1) || held_down(p, wd, -1);
    draw_box(wd->r.x, wd->r.y, wd->text, wd->enabled, under, wd->value, 0);
}

static void draw_radio(const struct widget_panel *p, const struct widget *wd)
{
    for (int i = 0; i < wd->count; i++) {
        struct rect r = part_rect(wd, i);
        int under = hovered(p, wd, i) || held_down(p, wd, i);
        draw_box(r.x, r.y, wd->options[i], wd->enabled, under, i == wd->value, 1);
    }
}

/* The chosen segment is surface-accent with field text: the accent with white text in the
 * light theme, and the lighter accent with dark text in the dark theme, where the accent
 * itself would stand out from the other segments only 1.94:1. */
static void draw_segmented(const struct widget_panel *p, const struct widget *wd)
{
    const struct theme *t = theme_current();
    for (int i = 0; i < wd->count; i++) {
        struct rect r = part_rect(wd, i);
        int chosen = i == wd->value;
        uint32_t bg, fg;
        if (chosen) {
            bg = wd->enabled ? t->surface_accent : t->text_disabled;
            fg = t->field;
        } else {
            bg = !wd->enabled          ? t->control
                 : held_down(p, wd, i) ? t->control_pressed
                 : hovered(p, wd, i)   ? t->control_hover
                                       : t->control;
            fg = wd->enabled ? t->surface_text : t->text_disabled;
        }
        gfx_fill(r.x, r.y, r.w, r.h, bg);
        centered_text(r, wd->options[i], fg);
    }
}

static void draw_slider(const struct widget *wd)
{
    const struct theme *t = theme_current();
    uint32_t mark = wd->enabled ? t->surface_accent : t->text_disabled;
    int x = thumb_x(wd);
    gfx_fill(wd->r.x, wd->r.y + TRACK_Y, wd->r.w, TRACK_H, t->control);
    gfx_fill(wd->r.x, wd->r.y + TRACK_Y, x - wd->r.x, TRACK_H, mark);
    gfx_fill(x, wd->r.y, THUMB_W, SLIDER_H, mark);
}

/* Where the focus ring goes: around the chosen option of a radio group, the thumb of a
 * slider, and the whole of anything else. */
static struct rect ring_rect(const struct widget *wd)
{
    if (wd->kind == WIDGET_RADIO)
        return part_rect(wd, wd->value);
    if (wd->kind == WIDGET_SLIDER)
        return rect_make(thumb_x(wd), wd->r.y, THUMB_W, SLIDER_H);
    return wd->r;
}

static void draw_widget(const struct widget_panel *p, const struct widget *wd)
{
    /* Keep the text of a widget inside what its repaint covers. */
    struct rect saved = gfx_narrow_clip(outer(wd));
    switch (wd->kind) {
    case WIDGET_LABEL:
        draw_label(wd);
        break;
    case WIDGET_BUTTON:
        draw_button(p, wd);
        break;
    case WIDGET_CHECKBOX:
        draw_checkbox(p, wd);
        break;
    case WIDGET_RADIO:
        draw_radio(p, wd);
        break;
    case WIDGET_SEGMENTED:
        draw_segmented(p, wd);
        break;
    case WIDGET_SLIDER:
        draw_slider(wd);
        break;
    }
    /* The ring shows only once the keyboard is used, and only in the focused window. */
    if (p->focus == wd && p->focus_shown && wm_focused() == p->win)
        focus_ring(ring_rect(wd));
    gfx_set_clip(saved);
}

/* ---------- panels ---------- */

void widget_panel_init(struct widget_panel *p, struct window *win)
{
    p->win = win;
    p->first = p->last = NULL;
    p->focus = p->hot = p->pressed = NULL;
    p->focus_shown = 0;
    p->hot_part = p->pressed_part = -1;
}

void widget_panel_draw(struct widget_panel *p, struct rect damage)
{
    for (struct widget *wd = p->first; wd; wd = wd->next)
        if (wd->visible && !rect_empty(rect_intersect(outer(wd), damage)))
            draw_widget(p, wd);
}

void widget_panel_mouse(struct widget_panel *p, const struct wm_mouse_event *e)
{
    int part;
    struct widget *wd = widget_at(p, e->x, e->y, &part);
    struct widget *held = p->pressed;

    switch (e->action) {
    case WM_MOUSE_DOWN:
        /* A click moves the focus to the widget, or clears it between widgets, and hides
         * the ring. */
        set_focus(p, wd, 0);
        if (!wd)
            return;
        p->pressed = wd;
        p->pressed_part = part;
        set_hot(p, wd, part);
        if (wd->kind == WIDGET_SLIDER)
            user_change(wd, slider_value_at(wd, e->x));
        return;

    case WM_MOUSE_MOVE:
        if (held) {
            /* Shown pressed only while the pointer is over what was pressed. */
            set_hot(p, wd == held && part == p->pressed_part ? held : NULL, part);
            if (held->kind == WIDGET_SLIDER)
                user_change(held, slider_value_at(held, e->x));
        } else if (e->buttons & 1) {
            set_hot(p, NULL, -1);               /* a press that started between widgets */
        } else {
            hover_moves = 1;
            set_hot(p, wd, part);
        }
        return;

    case WM_MOUSE_UP:
        p->pressed = NULL;
        if (held)
            repaint(held);
        set_hot(p, hover_moves ? wd : NULL, part);
        /* A click: released over what was pressed. A slider has moved already. */
        if (held && held == wd && part == p->pressed_part && held->kind != WIDGET_SLIDER)
            activate(held, part);
        return;

    case WM_MOUSE_CANCEL:
    default:                                    /* whatever else ends a hover */
        p->pressed = NULL;
        if (held)
            repaint(held);
        set_hot(p, NULL, -1);
        return;
    }
}

/* The next widget after from that can take the focus, round to the first; from itself if
 * no other can, NULL if none can. */
static struct widget *next_focusable(struct widget_panel *p, struct widget *from)
{
    struct widget *wd = from;
    for (struct widget *n = p->first; n; n = n->next) {   /* once round */
        wd = wd && wd->next ? wd->next : p->first;
        if (interactive(wd))
            return wd;
    }
    return NULL;
}

/* The same backwards, round to the last. */
static struct widget *prev_focusable(struct widget_panel *p, struct widget *from)
{
    struct widget *before = NULL, *last = NULL;
    int passed = 0;
    for (struct widget *wd = p->first; wd; wd = wd->next) {
        if (wd == from)
            passed = 1;
        if (interactive(wd)) {
            if (!passed)
                before = wd;
            last = wd;
        }
    }
    return before ? before : last;
}

/* The visible primary button, which Enter runs, enabled or not, or NULL. */
static struct widget *primary_button(struct widget_panel *p)
{
    for (struct widget *wd = p->first; wd; wd = wd->next)
        if (wd->kind == WIDGET_BUTTON && wd->style == WIDGET_PRIMARY && wd->visible)
            return wd;
    return NULL;
}

/* An arrow, Home or End for the focused widget f. Returns 0 if f has no use for it. */
static int move_value(struct widget_panel *p, struct widget *f, int c)
{
    int lo = f->kind == WIDGET_SLIDER ? f->min : 0;
    int hi = f->kind == WIDGET_SLIDER ? f->max : f->count - 1;
    int v;

    if (!has_parts(f) && f->kind != WIDGET_SLIDER) {
        return 0;                               /* buttons and checkboxes leave them */
    } else if (c == KEY_HOME) {
        v = lo;
    } else if (c == KEY_END) {
        v = hi;
    } else if (f->kind == WIDGET_RADIO) {
        if (c == KEY_UP || c == KEY_LEFT)
            v = f->value - 1;
        else
            v = f->value + 1;
    } else if (f->kind == WIDGET_SEGMENTED) {
        if (c == KEY_LEFT)
            v = f->value - 1;
        else if (c == KEY_RIGHT)
            v = f->value + 1;
        else
            return 0;                           /* a row of options: Up and Down are free */
    } else {                                    /* the slider */
        if (c == KEY_LEFT || c == KEY_DOWN)
            v = f->value - 1;
        else
            v = f->value + 1;
    }
    set_focus(p, f, 1);
    user_change(f, v);
    return 1;
}

int widget_panel_key(struct widget_panel *p, int c)
{
    struct widget *f = p->focus, *target;

    switch (c) {
    case '\t':
    case KEY_BACKTAB:
        target = c == '\t' ? next_focusable(p, f) : prev_focusable(p, f);
        if (!target)
            return 0;
        set_focus(p, target, 1);
        return 1;

    case ' ':
        if (!f)
            return 0;
        set_focus(p, f, 1);
        activate(f, f->value);
        return 1;

    case '\n':
        /* The focused button, else the window's default action, else the focused widget.
         * A disabled default action takes Enter and does nothing. */
        target = f && f->kind == WIDGET_BUTTON ? f : primary_button(p);
        if (!target)
            target = f;
        if (!target)
            return 0;
        if (f)
            set_focus(p, f, 1);
        if (interactive(target))
            activate(target, target->value);
        return 1;

    case KEY_UP:
    case KEY_DOWN:
    case KEY_LEFT:
    case KEY_RIGHT:
    case KEY_HOME:
    case KEY_END:
        return f ? move_value(p, f, c) : 0;
    }
    return 0;
}

void widget_window_draw(struct window *w, struct rect damage)
{
    widget_panel_draw(w->data, damage);
}

void widget_window_mouse(struct window *w, const struct wm_mouse_event *e)
{
    widget_panel_mouse(w->data, e);
}

void widget_window_key(struct window *w, int c)
{
    widget_panel_key(w->data, c);
}

/* ---------- widgets ---------- */

static void add(struct widget_panel *p, struct widget *wd, enum widget_kind kind, int x, int y,
                int w, int h)
{
    memset(wd, 0, sizeof(*wd));
    wd->kind = kind;
    wd->r = rect_make(x, y, w, h);
    wd->enabled = 1;
    wd->visible = 1;
    wd->panel = p;
    if (p->last)
        p->last->next = wd;
    else
        p->first = wd;
    p->last = wd;
}

/* The widest of count strings, in pixels. */
static int widest(const char *const *options, int count)
{
    int w = 0;
    for (int i = 0; i < count; i++)
        if (text_w(options[i]) > w)
            w = text_w(options[i]);
    return w;
}

void widget_label(struct widget_panel *p, struct widget *wd, int x, int y, int w, const char *text)
{
    add(p, wd, WIDGET_LABEL, x, y, w > 0 ? w : text_w(text), GFX_GLYPH_H);
    wd->text = text;
    repaint(wd);
}

void widget_button(struct widget_panel *p, struct widget *wd, int x, int y, int w, const char *text)
{
    if (w <= 0) {
        w = round_up4(text_w(text) + 2 * BUTTON_PAD);
        if (w < BUTTON_MIN_W)
            w = BUTTON_MIN_W;
    }
    add(p, wd, WIDGET_BUTTON, x, y, w, BUTTON_H);
    wd->text = text;
    repaint(wd);
}

void widget_checkbox(struct widget_panel *p, struct widget *wd, int x, int y, const char *text,
                     int checked)
{
    add(p, wd, WIDGET_CHECKBOX, x, y, BOX + BOX_GAP + text_w(text), BOX);
    wd->text = text;
    wd->value = checked != 0;
    repaint(wd);
}

void widget_radio(struct widget_panel *p, struct widget *wd, int x, int y,
                  const char *const *options, int count, int selected)
{
    add(p, wd, WIDGET_RADIO, x, y, BOX + BOX_GAP + widest(options, count),
        (count - 1) * OPTION_STEP + BOX);
    wd->options = options;
    wd->count = count;
    wd->value = clamped(wd, selected);
    repaint(wd);
}

void widget_segmented(struct widget_panel *p, struct widget *wd, int x, int y,
                      const char *const *options, int count, int selected)
{
    int w = round_up4(widest(options, count) + 2 * BUTTON_PAD);
    if (w < BUTTON_MIN_W)
        w = BUTTON_MIN_W;
    add(p, wd, WIDGET_SEGMENTED, x, y, w * count, BUTTON_H);
    wd->options = options;
    wd->count = count;
    wd->value = clamped(wd, selected);
    repaint(wd);
}

void widget_slider(struct widget_panel *p, struct widget *wd, int x, int y, int w, int min, int max,
                   int value)
{
    add(p, wd, WIDGET_SLIDER, x, y, w, SLIDER_H);
    wd->min = min;
    wd->max = max > min ? max : min;            /* a slider with one value cannot move */
    wd->value = clamped(wd, value);
    repaint(wd);
}

void widget_on_click(struct widget *wd, widget_fn fn, void *user)
{
    wd->on_click = fn;
    wd->click_user = user;
}

void widget_on_change(struct widget *wd, widget_fn fn, void *user)
{
    wd->on_change = fn;
    wd->change_user = user;
}

void widget_set_style(struct widget *wd, enum widget_style style)
{
    wd->style = style;
    repaint(wd);
}

void widget_set_text(struct widget *wd, const char *text)
{
    wd->text = text;
    repaint(wd);
}

void widget_set_value(struct widget *wd, int value)
{
    value = clamped(wd, value);
    if (value == wd->value)
        return;
    wd->value = value;
    repaint(wd);
}

void widget_set_enabled(struct widget *wd, int enabled)
{
    enabled = enabled != 0;
    if (enabled == wd->enabled)
        return;
    if (!enabled)
        forget(wd);
    wd->enabled = enabled;
    repaint(wd);
}

void widget_set_visible(struct widget *wd, int visible)
{
    visible = visible != 0;
    if (visible == wd->visible)
        return;
    if (!visible)
        forget(wd);
    repaint(wd);                                /* before hiding: the area must be cleared */
    wd->visible = visible;
}

void widget_focus(struct widget *wd)
{
    if (wd->panel && interactive(wd))
        set_focus(wd->panel, wd, 1);
}
