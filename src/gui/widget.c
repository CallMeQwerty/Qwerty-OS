#include "gui/widget.h"
#include "drivers/keyboard.h"
#include "drivers/timer.h"
#include "gui/gfx.h"
#include "gui/icons.h"
#include "gui/theme.h"
#include "gui/wm.h"
#include "lib/kstring.h"
#include "lib/printf.h"

#include <stddef.h>
#include <stdint.h>

/* Sizes from the component rules in docs/design/README.md, in pixels. */
#define BUTTON_H      24                        /* buttons, segmented controls, text fields */
#define BUTTON_MIN_W  80                        /* buttons and segments */
#define BUTTON_PAD    12                        /* text inset in buttons and segments */
#define BOX           16                        /* checkbox and radio button */
#define BOX_GAP       8                         /* from the box to its text */
#define OPTION_STEP   24                        /* from one radio option to the next */
#define DOT           8                         /* the mark of the chosen radio option */
#define SLIDER_H      16
#define TRACK_Y       6                         /* the slider's track, inside its height */
#define TRACK_H       4
#define THUMB_W       8
#define RING          2                         /* focus ring width */
#define RING_OUT      4                         /* how far the ring reaches out: 2 px gap */
#define FIELD_PAD_X   8                         /* a text field's text, from its left edge */
#define FIELD_PAD_Y   4                         /* and from its top */
#define FOCUS_BORDER  2                         /* a focused text field's or list's border */
#define ROW_H         20                        /* a list's rows */
#define ROW_PAD_X     8                         /* a list's text, from its left edge */
#define ROW_PAD_Y     2                         /* and from the row's top */
#define ROW_ICON_GAP  8                         /* from a row's icon to its text */
#define ROW_GAP       16                        /* from a row's text to its detail, at least */
#define VIEW_PAD_X    8                         /* a view's lines, from its left and right edge */
#define VIEW_PAD_Y    4                         /* and from its top and bottom */
#define BAR_W         12                        /* scrollbar */
#define BAR_INSET     2                         /* its thumb, inside the track */
#define BAR_THUMB_MIN 24                        /* the thumb's shortest length */
#define SWATCH        24
#define SWATCH_STEP   32                        /* from one swatch to the next: 8 px apart */

/* The parts of a widget that the pointer can be over, besides the options, items and swatches,
 * which count from 0. */
#define PART_NONE  (-1)                         /* the widget as a whole, or none of its parts */
#define PART_THUMB (-2)                         /* a scrollbar's thumb */
#define PART_TRACK (-3)                         /* the track above or below it */

/* The check mark of a checked box: 10 x 7, 2 px strokes, drawn at (3, 4) in the box, and in
 * the middle of a chosen swatch. */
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

/* ---------- geometry ---------- */

static int text_w(const char *s)
{
    return (int)strlen(s) * GFX_GLYPH_W;
}

static int round_up4(int v)
{
    return (v + 3) & ~3;
}

/* Does wd take the mouse only on its options: a radio group, segmented control or swatch
 * group? */
static int has_parts(const struct widget *wd)
{
    return wd->kind == WIDGET_RADIO || wd->kind == WIDGET_SEGMENTED || wd->kind == WIDGET_SWATCHES;
}

/* Can wd take the focus and input? Labels cannot, nor a widget that chooses from no options or
 * colors. A list without items can: they may come later. */
static int interactive(const struct widget *wd)
{
    if (has_parts(wd) && wd->count <= 0)
        return 0;
    if (wd->kind == WIDGET_SCROLLBAR && wd->total <= wd->page)
        return 0;                               /* nothing to scroll */
    return wd->kind != WIDGET_LABEL && wd->enabled && wd->visible;
}

/* Does wd show the focus with its own border instead of the focus ring? */
static int own_focus_border(const struct widget *wd)
{
    return wd->kind == WIDGET_TEXTFIELD || wd->kind == WIDGET_LIST || wd->kind == WIDGET_VIEW;
}

/* Is wd edited with the keyboard: does it take characters, and Enter and Space among them? */
static int takes_text(const struct widget *wd)
{
    return wd->kind == WIDGET_TEXTFIELD || wd->kind == WIDGET_VIEW;
}

/* What a repaint of wd covers: its bounds and, if it can have it, the focus ring. */
static struct rect outer(const struct widget *wd)
{
    if (wd->kind == WIDGET_LABEL || own_focus_border(wd))
        return wd->r;
    return rect_make(wd->r.x - RING_OUT, wd->r.y - RING_OUT, wd->r.w + 2 * RING_OUT,
                     wd->r.h + 2 * RING_OUT);
}

/* Option i of a radio group, a segmented control or a swatch group: the box and its text, the
 * segment or the swatch. */
static struct rect part_rect(const struct widget *wd, int i)
{
    if (wd->kind == WIDGET_RADIO)
        return rect_make(wd->r.x, wd->r.y + i * OPTION_STEP, BOX + BOX_GAP + text_w(wd->options[i]),
                         BOX);
    if (wd->kind == WIDGET_SEGMENTED) {
        int w = wd->count > 0 ? wd->r.w / wd->count : 0;
        return rect_make(wd->r.x + i * w, wd->r.y, w, wd->r.h);
    }
    if (wd->kind == WIDGET_SWATCHES)
        return rect_make(wd->r.x + i * SWATCH_STEP, wd->r.y, SWATCH, SWATCH);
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

/* How many characters a text field shows at once. */
static int field_chars(const struct widget *wd)
{
    int n = (wd->r.w - 2 * FIELD_PAD_X) / GFX_GLYPH_W;
    return n > 0 ? n : 0;
}

/* Scrolls a text field sideways so that the caret shows, and no room is left empty after the
 * text while some of it is scrolled out on the left. */
static void field_show_caret(struct widget *wd)
{
    int len = (int)strlen(wd->buf), n = field_chars(wd);
    if (wd->value > len)
        wd->value = len;                        /* the app shortened buf behind the field */
    if (wd->scroll > len - n)
        wd->scroll = len - n;
    if (wd->scroll > wd->value)
        wd->scroll = wd->value;
    if (wd->scroll < wd->value - n)
        wd->scroll = wd->value - n;
    if (wd->scroll < 0)
        wd->scroll = 0;
}

/* Where a click at x puts a text field's caret: at the gap between characters nearest to x. */
static int field_caret_at(const struct widget *wd, int x)
{
    int col = x - (wd->r.x + FIELD_PAD_X) + GFX_GLYPH_W / 2;
    int at = wd->scroll + (col > 0 ? col / GFX_GLYPH_W : 0);
    int len = (int)strlen(wd->buf);
    return at < len ? at : len;
}

/* The highest first item or line a list or a view can scroll to. */
static int list_max_scroll(const struct widget *wd)
{
    return wd->count > wd->rows ? wd->count - wd->rows : 0;
}

/* A scrollbar: a standalone one, or a list's or a view's. pos is the first line in view, page how
 * many lines are in view, of total. */
struct bar {
    struct rect track;
    int pos, total, page;
};

/* wd's scrollbar, in *b. Returns 0 if wd has none: it is not a scrollbar, or a list or a view
 * whose items or lines all fit. Theirs is inside the right border. */
static int bar_of(const struct widget *wd, struct bar *b)
{
    if (wd->kind == WIDGET_SCROLLBAR) {
        b->track = wd->r;
        b->pos = wd->value;
        b->total = wd->total;
        b->page = wd->page;
        return 1;
    }
    if ((wd->kind == WIDGET_LIST || wd->kind == WIDGET_VIEW) && wd->count > wd->rows) {
        b->track = rect_make(wd->r.x + wd->r.w - 1 - BAR_W, wd->r.y + 1, BAR_W, wd->r.h - 2);
        b->pos = wd->scroll;
        b->total = wd->count;
        b->page = wd->rows;
        return 1;
    }
    return 0;
}

/* The last line a scrollbar can put first in view. */
static int bar_max(const struct bar *b)
{
    return b->total > b->page ? b->total - b->page : 0;
}

/* The thumb: BAR_INSET px inside the track, as long as the share of the lines in view but at
 * least BAR_THUMB_MIN, and as far down the track as the view is down the lines. With nothing
 * to scroll it fills the track. */
static struct rect thumb_rect(const struct bar *b)
{
    int len = b->track.h - 2 * BAR_INSET, max = bar_max(b), thumb, top = 0;
    if (len < 0)
        len = 0;
    thumb = len;
    if (max > 0) {
        /* page < total and pos <= max keep both quotients within mul_div's range. */
        thumb = (int)mul_div((uint32_t)len, (uint32_t)b->page, 0, (uint32_t)b->total);
        if (thumb < BAR_THUMB_MIN)
            thumb = BAR_THUMB_MIN;
        if (thumb > len)
            thumb = len;
        top = (int)mul_div((uint32_t)b->pos, (uint32_t)(len - thumb), (uint32_t)max / 2,
                           (uint32_t)max);
    }
    return rect_make(b->track.x + BAR_INSET, b->track.y + BAR_INSET + top,
                     b->track.w - 2 * BAR_INSET, thumb);
}

/* The first line in view when the thumb's top is dragged to y: the nearest one. A thumb that
 * fills the track cannot be dragged anywhere: the view stays. */
static int bar_pos_at(const struct bar *b, int y)
{
    struct rect t = thumb_rect(b);
    int travel = b->track.h - 2 * BAR_INSET - t.h, max = bar_max(b);
    int off = y - (b->track.y + BAR_INSET);
    if (travel <= 0 || max <= 0)
        return b->pos;
    if (off < 0)
        off = 0;
    if (off > travel)
        off = travel;
    return (int)mul_div((uint32_t)off, (uint32_t)max, (uint32_t)travel / 2, (uint32_t)travel);
}

/* value, kept in wd's range. */
static int clamped(const struct widget *wd, int value)
{
    int lo = 0, hi;
    switch (wd->kind) {
    case WIDGET_CHECKBOX:
        return value != 0;
    case WIDGET_RADIO:
    case WIDGET_SEGMENTED:
    case WIDGET_LIST:
    case WIDGET_SWATCHES:
        hi = wd->count > 0 ? wd->count - 1 : 0;
        break;
    case WIDGET_SLIDER:
        lo = wd->min;
        hi = wd->max;
        break;
    case WIDGET_TEXTFIELD:                      /* the caret */
        hi = (int)strlen(wd->buf);
        break;
    case WIDGET_SCROLLBAR:
        hi = wd->total > wd->page ? wd->total - wd->page : 0;
        break;
    default:
        return value;
    }
    return value < lo ? lo : value > hi ? hi : value;
}

/* Is the pointer at (x, y) on wd, which must take input? In *part goes the option, item or
 * swatch there, a scrollbar's thumb or track, or PART_NONE. A radio group, segmented control
 * or swatch group takes the mouse only on its options; a list on the whole of its bounds,
 * where PART_NONE is its border and the room below its last item. */
static int hit(const struct widget *wd, int x, int y, int *part)
{
    struct bar b;
    *part = PART_NONE;
    if (!interactive(wd) || !rect_contains(wd->r, x, y))
        return 0;
    if (has_parts(wd)) {
        for (int i = 0; i < wd->count; i++) {
            if (rect_contains(part_rect(wd, i), x, y)) {
                *part = i;
                return 1;
            }
        }
        return 0;
    }
    if (bar_of(wd, &b) && rect_contains(b.track, x, y)) {
        struct rect t = thumb_rect(&b);
        *part = y >= t.y && y < t.y + t.h ? PART_THUMB : PART_TRACK;
    } else if (wd->kind == WIDGET_LIST) {
        int row = y - (wd->r.y + 1);
        if (row >= 0 && row < wd->rows * ROW_H && wd->scroll + row / ROW_H < wd->count)
            *part = wd->scroll + row / ROW_H;
    }
    return 1;
}

/* The interactive widget at (x, y) and its part there (see hit), or NULL with PART_NONE.
 * Where widgets overlap, the one painted last. */
static struct widget *widget_at(struct widget_panel *p, int x, int y, int *part)
{
    struct widget *found = NULL;
    int at;
    *part = PART_NONE;
    /* The last one wins, as it is painted last, on top. */
    for (struct widget *wd = p->first; wd; wd = wd->next) {
        if (hit(wd, x, y, &at)) {
            found = wd;
            *part = at;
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

/* Is the pointer over part of wd (PART_NONE for the widget as a whole), with no button
 * held? */
static int hovered(const struct widget_panel *p, const struct widget *wd, int part)
{
    return !p->pressed && p->hot == wd && p->hot_part == part;
}

/* Is part of wd held down, with the pointer still over it? */
static int held_down(const struct widget_panel *p, const struct widget *wd, int part)
{
    return p->pressed == wd && p->pressed_part == part && p->hot == wd;
}

/* Is wd's scrollbar thumb being dragged? */
static int dragging_thumb(const struct widget_panel *p, const struct widget *wd)
{
    return p->pressed == wd && p->pressed_part == PART_THUMB;
}

/* Does wd show that it has the focus? Only while its window has the focus, and only after a
 * key, but in a text field or a view, whose caret must show at once. */
static int shows_focus(const struct widget_panel *p, const struct widget *wd)
{
    return p->focus == wd && wm_focused() == p->win &&
           (p->focus_shown || takes_text(wd));
}

static void set_hot(struct widget_panel *p, struct widget *wd, int part)
{
    if (!wd)
        part = PART_NONE;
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

/* wd's items or thumb moved, and what the pointer is over with them: the hover goes until
 * the pointer moves. The caller repaints wd. */
static void moved_under_pointer(struct widget *wd)
{
    struct widget_panel *p = wd->panel;
    if (p && p->hot == wd) {
        p->hot = NULL;
        p->hot_part = PART_NONE;
    }
}

/* Scrolls a list or a view to first, kept in range, and repaints it. */
static void list_scroll(struct widget *wd, int first)
{
    int max = list_max_scroll(wd);
    first = first < 0 ? 0 : first > max ? max : first;
    if (first == wd->scroll)
        return;
    wd->scroll = first;
    moved_under_pointer(wd);
    repaint(wd);
}

/* Scrolls a list or a view as little as it takes to show item. */
static void list_show(struct widget *wd, int item)
{
    if (item < wd->scroll)
        list_scroll(wd, item);
    else if (item >= wd->scroll + wd->rows)
        list_scroll(wd, item - wd->rows + 1);
}

/* Sets the value the user chose and tells the app; a list scrolls it into view, even if it
 * was chosen already. It is the last thing any input path does, because on_change may
 * destroy the window. */
static void user_change(struct widget *wd, int value)
{
    value = clamped(wd, value);
    if (wd->kind == WIDGET_LIST)
        list_show(wd, value);
    if (value == wd->value)
        return;
    wd->value = value;
    if (wd->kind == WIDGET_SCROLLBAR)
        moved_under_pointer(wd);
    repaint(wd);
    if (wd->on_change)
        wd->on_change(wd, wd->change_user);
}

/* Scrolls the user's way: a list or a view to its first item or line first, a scrollbar to its
 * line first, which tells the app. Also the last thing an input path does. */
static void user_scroll(struct widget *wd, int first)
{
    if (wd->kind == WIDGET_SCROLLBAR)
        user_change(wd, first);
    else
        list_scroll(wd, first);
}

/* Enter or a double click on the chosen item of a list, which has on_submit. The same. */
static void submit_item(struct widget *wd)
{
    if (wd->count > 0)
        wd->on_submit(wd, wd->submit_user);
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
    case WIDGET_SWATCHES:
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

/* The border of a text field, a list or a view: 1 px of control_border, or FOCUS_BORDER px of
 * surface_accent while it shows the focus, drawn inward so that nothing inside moves. */
static void field_border(const struct widget_panel *p, const struct widget *wd)
{
    const struct theme *t = theme_current();
    if (!wd->enabled)
        frame(wd->r, 1, t->text_disabled);
    else if (shows_focus(p, wd))
        frame(wd->r, FOCUS_BORDER, t->surface_accent);
    else
        frame(wd->r, 1, t->control_border);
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
    } else if (held_down(p, wd, PART_NONE)) {
        bg = primary ? t->accent_pressed : t->control_pressed;
    } else if (hovered(p, wd, PART_NONE)) {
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
    int under = hovered(p, wd, PART_NONE) || held_down(p, wd, PART_NONE);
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

/* The text, or the placeholder while it is empty, from the first character in view, and the
 * caret while the field has the focus. */
static void draw_textfield(const struct widget_panel *p, const struct widget *wd)
{
    const struct theme *t = theme_current();
    int x = wd->r.x + FIELD_PAD_X, y = wd->r.y + FIELD_PAD_Y;
    /* Kept within the text, in case the app shortened buf behind the field: draw cannot
     * change the widget, so the next edit or widget_set_text puts them right. */
    int len = (int)strlen(wd->buf);
    int at = wd->value < len ? wd->value : len, first = wd->scroll < at ? wd->scroll : at;
    struct rect saved;

    gfx_fill(wd->r.x, wd->r.y, wd->r.w, wd->r.h, wd->enabled ? t->field : t->control);
    field_border(p, wd);
    /* Only whole characters: the room to the right of the last one stays empty. */
    saved = gfx_narrow_clip(rect_make(x, y, field_chars(wd) * GFX_GLYPH_W, GFX_GLYPH_H));
    if (wd->buf[0])
        gfx_text(x, y, wd->buf + first, wd->enabled ? t->surface_text : t->text_disabled, 0, 0);
    else if (wd->placeholder)
        gfx_text(x, y, wd->placeholder, wd->enabled ? t->surface_text_muted : t->text_disabled, 0,
                 0);
    gfx_set_clip(saved);
    /* In the last pixel column before the character after it, which the font leaves empty. */
    if (shows_focus(p, wd))
        gfx_fill(x + (at - first) * GFX_GLYPH_W - 1, y, 1, GFX_GLYPH_H, t->surface_text);
}

/* A scrollbar: the track and its thumb, which is surface_accent while it is dragged and
 * surface_text_muted while the pointer is over it. */
static void draw_bar(const struct widget_panel *p, const struct widget *wd, const struct bar *b)
{
    const struct theme *t = theme_current();
    struct rect thumb = thumb_rect(b);
    uint32_t color = !wd->enabled                 ? t->text_disabled
                     : dragging_thumb(p, wd)      ? t->surface_accent
                     : hovered(p, wd, PART_THUMB) ? t->surface_text_muted
                                                  : t->control_border;
    gfx_fill(b->track.x, b->track.y, b->track.w, b->track.h, t->control);
    gfx_fill(thumb.x, thumb.y, thumb.w, thumb.h, color);
}

/* What a row of a list shows, all of it in fg, from left to right: its icon, its text and,
 * against right, its detail. */
static void draw_row(const struct widget *wd, int item, int y, int right, uint32_t fg)
{
    struct widget_row row = { NULL, "", "" };
    char text[WIDGET_LINE_MAX + 1];
    int x = wd->r.x + ROW_PAD_X, chars;

    if (wd->on_row)
        wd->on_row(item, &row, wd->row_user);
    else
        row.text = wd->options[item];
    if (row.icon) {
        gfx_bitmap(x, y, ICON_SIZE, ICON_SIZE, row.icon, fg);
        x += ICON_SIZE + ROW_ICON_GAP;
    }
    if (row.detail[0]) {
        right -= text_w(row.detail);
        gfx_text(right, y, row.detail, fg, 0, 0);
        right -= ROW_GAP;
    }
    chars = (right - x) / GFX_GLYPH_W;
    widget_shorten(text, row.text, chars < WIDGET_LINE_MAX ? chars : WIDGET_LINE_MAX);
    gfx_text(x, y, text, fg, 0, 0);
}

/* The rows in view, the selected one in surface_accent with field text like a chosen
 * segment, the scrollbar if the items overflow, and the border. */
static void draw_list(const struct widget_panel *p, const struct widget *wd)
{
    const struct theme *t = theme_current();
    struct bar b;
    int has_bar = bar_of(wd, &b);
    int row_w = wd->r.w - 2 - (has_bar ? BAR_W : 0);
    int right = wd->r.x + wd->r.w - ROW_PAD_X - (has_bar ? BAR_W : 0);

    gfx_fill(wd->r.x, wd->r.y, wd->r.w, wd->r.h, wd->enabled ? t->field : t->control);
    for (int i = 0; i < wd->rows && wd->scroll + i < wd->count; i++) {
        int item = wd->scroll + i;
        struct rect row = rect_make(wd->r.x + 1, wd->r.y + 1 + i * ROW_H, row_w, ROW_H);
        uint32_t fg = wd->enabled ? t->surface_text : t->text_disabled;
        if (item == wd->value) {
            gfx_fill(row.x, row.y, row.w, row.h,
                     wd->enabled ? t->surface_accent : t->text_disabled);
            fg = t->field;
        } else if (hovered(p, wd, item)) {
            gfx_fill(row.x, row.y, row.w, row.h, t->control_hover);
        }
        struct rect saved = gfx_narrow_clip(row);
        draw_row(wd, item, row.y + ROW_PAD_Y, right, fg);
        gfx_set_clip(saved);
    }
    if (has_bar)
        draw_bar(p, wd, &b);
    field_border(p, wd);
}

struct rect widget_view_area(const struct widget *wd)
{
    struct bar b;
    int w = wd->r.w - 2 * VIEW_PAD_X - (bar_of(wd, &b) ? BAR_W : 0);
    return rect_make(wd->r.x + VIEW_PAD_X, wd->r.y + VIEW_PAD_Y, w, wd->rows * GFX_GLYPH_H);
}

/* The app draws the lines, between the background and the scrollbar. */
static void draw_view(const struct widget_panel *p, struct widget *wd)
{
    const struct theme *t = theme_current();
    struct rect area = widget_view_area(wd);
    struct bar b;

    gfx_fill(wd->r.x, wd->r.y, wd->r.w, wd->r.h, wd->enabled ? t->field : t->control);
    struct rect saved = gfx_narrow_clip(rect_make(area.x - 1, area.y, area.w + 1, area.h));
    wd->view->draw(wd, area, shows_focus(p, wd));
    gfx_set_clip(saved);
    if (bar_of(wd, &b))
        draw_bar(p, wd, &b);
    field_border(p, wd);
}

/* Each swatch in its color with a 1 px border: control_border, or surface_text while the
 * pointer is over it or holds it. The chosen one has the check mark in accent_text. Disabled,
 * they look like disabled checkboxes. */
static void draw_swatches(const struct widget_panel *p, const struct widget *wd)
{
    const struct theme *t = theme_current();
    int mark_x = (SWATCH - CHECK_W) / 2, mark_y = (SWATCH - CHECK_H) / 2;

    for (int i = 0; i < wd->count; i++) {
        struct rect r = part_rect(wd, i);
        int chosen = i == wd->value;
        if (!wd->enabled) {
            gfx_fill(r.x, r.y, r.w, r.h, chosen ? t->text_disabled : t->control);
            if (chosen)
                gfx_bitmap(r.x + mark_x, r.y + mark_y, CHECK_W, CHECK_H, check_mark, t->field);
            else
                frame(r, 1, t->text_disabled);
            continue;
        }
        int under = hovered(p, wd, i) || held_down(p, wd, i);
        gfx_fill(r.x, r.y, r.w, r.h, wd->colors ? wd->colors[i] : theme_accents[i].color);
        frame(r, 1, under ? t->surface_text : t->control_border);
        if (chosen)
            gfx_bitmap(r.x + mark_x, r.y + mark_y, CHECK_W, CHECK_H, check_mark, t->accent_text);
    }
}

/* Where the focus ring goes: around the chosen option of a radio group or swatch group, the
 * thumb of a slider, and the whole of anything else. */
static struct rect ring_rect(const struct widget *wd)
{
    if (wd->kind == WIDGET_RADIO || wd->kind == WIDGET_SWATCHES)
        return part_rect(wd, wd->value);
    if (wd->kind == WIDGET_SLIDER)
        return rect_make(thumb_x(wd), wd->r.y, THUMB_W, SLIDER_H);
    return wd->r;
}

static void draw_widget(const struct widget_panel *p, struct widget *wd)
{
    struct bar b;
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
    case WIDGET_TEXTFIELD:
        draw_textfield(p, wd);
        break;
    case WIDGET_LIST:
        draw_list(p, wd);
        break;
    case WIDGET_SCROLLBAR:
        if (bar_of(wd, &b))
            draw_bar(p, wd, &b);
        break;
    case WIDGET_SWATCHES:
        draw_swatches(p, wd);
        break;
    case WIDGET_VIEW:
        draw_view(p, wd);
        break;
    }
    /* The ring shows only once the keyboard is used, and only in the focused window. */
    if (!own_focus_border(wd) && shows_focus(p, wd))
        focus_ring(ring_rect(wd));
    gfx_set_clip(saved);
}

/* ---------- panels ---------- */

void widget_panel_init(struct widget_panel *p, struct window *win)
{
    p->win = win;
    p->first = p->last = NULL;
    p->focus = p->hot = p->pressed = p->clicked = NULL;
    p->key_focus = NULL;
    p->key_used = 0;
    p->focus_shown = 0;
    p->safe = NULL;
    p->hot_part = p->pressed_part = PART_NONE;
    p->grab = 0;
}

void widget_panel_draw(struct widget_panel *p, struct rect damage)
{
    for (struct widget *wd = p->first; wd; wd = wd->next)
        if (wd->visible && !rect_empty(rect_intersect(outer(wd), damage)))
            draw_widget(p, wd);
}

/* What a press on part of wd, with the event e, does at once, besides showing it pressed: a
 * slider's thumb jumps under the pointer, a text field's caret goes there, a list chooses the
 * item, or submits it at the second press of a double click (twice), a scrollbar's track
 * scrolls a page that way, and a view leaves the rest to the app. The last thing the input path
 * does. */
static void press(struct widget_panel *p, struct widget *wd, int part,
                  const struct wm_mouse_event *e, int twice)
{
    struct bar b;
    int x = e->x, y = e->y;
    if (wd->kind == WIDGET_SLIDER) {
        user_change(wd, slider_value_at(wd, x));
    } else if (wd->kind == WIDGET_TEXTFIELD) {
        wd->value = field_caret_at(wd, x);
        field_show_caret(wd);
        repaint(wd);
    } else if (part == PART_THUMB && bar_of(wd, &b)) {
        p->grab = y - thumb_rect(&b).y;         /* the thumb keeps its place under the pointer */
    } else if (part == PART_TRACK && bar_of(wd, &b)) {
        user_scroll(wd, b.pos + (y < thumb_rect(&b).y ? -b.page : b.page));
    } else if (wd->kind == WIDGET_LIST && part >= 0) {
        /* The first press chose the item. If it is another one now, the pointer moved to it. */
        if (twice && part == wd->value && wd->on_submit)
            submit_item(wd);
        else
            user_change(wd, part);
    } else if (wd->kind == WIDGET_VIEW) {
        wd->view->mouse(wd, widget_view_area(wd), e);
    }
}

void widget_panel_ask(struct widget_panel *p, struct widget *safe)
{
    if (p->pressed)
        repaint(p->pressed);
    p->pressed = NULL;
    p->safe = safe;
    p->key_focus = NULL;                        /* nor does a key that is held go on */
    p->asked_tick = timer_ticks();
    if (safe)
        widget_focus(safe);
}

/* Is a press on wd now too soon to answer the question of widget_panel_ask, after that or after
 * another press? */
static int too_soon(const struct widget_panel *p, const struct widget *wd)
{
    uint32_t now = timer_ticks();
    return p->safe && wd != p->safe &&
           (now - p->asked_tick <= WM_DOUBLE_CLICK_TICKS ||
            now - wm_press_end() <= WM_DOUBLE_CLICK_TICKS);
}

void widget_panel_mouse(struct widget_panel *p, const struct wm_mouse_event *e)
{
    int part, twice;
    struct widget *wd = widget_at(p, e->x, e->y, &part);
    struct widget *held = p->pressed;
    struct bar b;

    switch (e->action) {
    case WM_MOUSE_DOWN:
        if (too_soon(p, wd))
            return;
        /* The second press of a double click belongs to the widget that got the first one, if
         * one did. If another is there now, it can still choose in a list, but does nothing
         * else. */
        twice = e->clicks == 2 && wd == p->clicked;
        if (e->clicks == 2 && !twice && p->clicked && !(wd && wd->kind == WIDGET_LIST))
            return;
        p->clicked = wd;
        /* A click moves the focus to the widget, or clears it between widgets, and hides
         * the ring. */
        set_focus(p, wd, 0);
        if (!wd)
            return;
        p->pressed = wd;
        p->pressed_part = part;
        set_hot(p, wd, part);
        repaint(wd);                            /* it can have the hover and the focus already */
        press(p, wd, part, e, twice);
        return;

    case WM_MOUSE_MOVE:
        if (held) {
            /* Shown pressed only while the pointer is over what was pressed. */
            set_hot(p, wd == held && part == p->pressed_part ? held : NULL, part);
            if (held->kind == WIDGET_SLIDER)
                user_change(held, slider_value_at(held, e->x));
            else if (dragging_thumb(p, held) && bar_of(held, &b))
                user_scroll(held, bar_pos_at(&b, e->y - p->grab));
            else if (held->kind == WIDGET_VIEW && p->pressed_part == PART_NONE)
                held->view->mouse(held, widget_view_area(held), e);
        } else if (e->buttons & 1) {
            set_hot(p, NULL, PART_NONE);        /* a press that started between widgets */
        } else {
            set_hot(p, wd, part);               /* hover */
        }
        return;

    case WM_MOUSE_UP:
        p->pressed = NULL;
        if (held)
            repaint(held);
        set_hot(p, wd, part);                   /* hover, until a move or a LEAVE */
        /* A click: released over what was pressed. A slider has moved already, and a press
         * on a text field, a list, a scrollbar or a view did all it does. */
        if (held && held == wd && part == p->pressed_part)
            activate(held, part);
        return;

    case WM_MOUSE_CANCEL:
    case WM_MOUSE_LEAVE:                        /* the pointer left: the hover goes */
        p->pressed = NULL;
        if (held)
            repaint(held);
        set_hot(p, NULL, PART_NONE);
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

/* A key for the focused text field f: a character to insert at the caret, Backspace, Delete,
 * Left, Right, Home and End, and Enter if it has on_submit. Returns 0 if f has no use for
 * it. */
static int edit_text(struct widget *f, int c)
{
    char *s = f->buf;
    int len = (int)strlen(s), at = f->value, changed = 0;

    if (at > len)
        at = len;                               /* the app shortened buf behind the field */

    if (c == '\n') {
        if (!f->on_submit)
            return 0;                           /* Enter runs the primary button */
        f->on_submit(f, f->submit_user);
        return 1;
    }
    if (c >= ' ' && c <= '~') {
        if (len < f->max_len) {                 /* a full field takes the key and drops it */
            memmove(s + at + 1, s + at, (size_t)(len - at + 1));
            s[at++] = (char)c;
            changed = 1;
        }
    } else if (c == '\b') {
        if (at > 0) {
            memmove(s + at - 1, s + at, (size_t)(len - at + 1));
            at--;
            changed = 1;
        }
    } else if (c == KEY_DELETE) {
        if (at < len) {
            memmove(s + at, s + at + 1, (size_t)(len - at));
            changed = 1;
        }
    } else if (c == KEY_LEFT) {
        at = at > 0 ? at - 1 : 0;
    } else if (c == KEY_RIGHT) {
        at = at < len ? at + 1 : len;
    } else if (c == KEY_HOME) {
        at = 0;
    } else if (c == KEY_END) {
        at = len;
    } else {
        return 0;
    }
    if (changed || at != f->value) {
        f->value = at;
        field_show_caret(f);
        repaint(f);
    }
    if (changed && f->on_change)
        f->on_change(f, f->change_user);
    return 1;
}

/* An arrow, Home or End for the focused widget f: the arrows step back and forward through
 * the values, Home and End go to the ends, and the choice stops there. Returns 0 if f has no
 * use for the key. */
static int move_value(struct widget *f, int c)
{
    int back, forward, v;

    switch (f->kind) {
    case WIDGET_RADIO:                          /* a column, and a row that wraps like text */
    case WIDGET_SWATCHES:
        back = c == KEY_UP || c == KEY_LEFT;
        forward = c == KEY_DOWN || c == KEY_RIGHT;
        break;
    case WIDGET_SEGMENTED:                      /* a row: Up and Down are free */
        back = c == KEY_LEFT;
        forward = c == KEY_RIGHT;
        break;
    case WIDGET_SLIDER:                         /* down is less */
        back = c == KEY_LEFT || c == KEY_DOWN;
        forward = c == KEY_RIGHT || c == KEY_UP;
        break;
    case WIDGET_LIST:                           /* a column: Left and Right are free */
    case WIDGET_SCROLLBAR:
        back = c == KEY_UP;
        forward = c == KEY_DOWN;
        break;
    default:
        return 0;                               /* buttons, checkboxes, text fields */
    }
    if (c == KEY_HOME)
        v = clamped(f, -__INT_MAX__ - 1);       /* the lowest value: INT_MIN */
    else if (c == KEY_END)
        v = clamped(f, __INT_MAX__);
    else if (back)
        v = f->value - 1;
    else if (forward)
        v = f->value + 1;
    else
        return 0;
    user_change(f, v);
    return 1;
}

/* Returns 1 if a widget used the key. If it returns 0, no handler did anything. */
static int use_key(struct widget_panel *p, int c, int repeated)
{
    struct widget *f = p->focus, *target;
    int view = f && f->kind == WIDGET_VIEW, plain = KEY_PLAIN(c);

    if (!repeated)
        p->key_focus = f;
    if (f)
        set_focus(p, f, 1);                     /* also for a key that the window uses itself */
    /* A Tab goes into a view, and moves on from a text field. */
    if (f && takes_text(f) && c != KEY_BACKTAB && (view || c != '\t')) {
        if (p->key_focus != f)
            return 1;                           /* pressed before f got the focus */
        if (view ? f->view->key(f, c) : edit_text(f, plain))
            return 1;
    }
    c = plain;                                  /* no other widget selects with Shift, say */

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
        if (!repeated)
            activate(f, f->value);
        return 1;

    case '\n':
        if (f && f->kind == WIDGET_LIST && f->on_submit) {
            if (!repeated)
                submit_item(f);
            return 1;
        }
        /* The focused button, else the window's default action, else the focused widget.
         * A disabled default action takes Enter and does nothing. */
        target = f && f->kind == WIDGET_BUTTON ? f : primary_button(p);
        if (!target)
            target = f;
        if (!target)
            return 0;
        if (!repeated && interactive(target))
            activate(target, target->value);
        return 1;

    case KEY_UP:
    case KEY_DOWN:
    case KEY_LEFT:
    case KEY_RIGHT:
    case KEY_HOME:
    case KEY_END:
        return f && p->key_focus == f ? move_value(f, c) : 0;
    }
    return 0;
}

int widget_panel_key(struct widget_panel *p, int c)
{
    int repeated = keyboard_repeated();
    if (!repeated)
        p->key_used = 1;                        /* now: a handler may destroy the window */
    if (use_key(p, c, repeated))
        return 1;
    if (!repeated)
        p->key_used = 0;
    return p->key_used;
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

void widget_textfield(struct widget_panel *p, struct widget *wd, int x, int y, int w, char *buf,
                      int max_len)
{
    if (max_len < 0)
        max_len = 0;
    if (w <= 0)
        w = round_up4(max_len * GFX_GLYPH_W + 2 * FIELD_PAD_X);
    add(p, wd, WIDGET_TEXTFIELD, x, y, w, BUTTON_H);
    wd->buf = buf;
    wd->max_len = max_len;
    if ((int)strlen(buf) > max_len)
        buf[max_len] = '\0';
    wd->value = (int)strlen(buf);
    field_show_caret(wd);
    repaint(wd);
}

void widget_list(struct widget_panel *p, struct widget *wd, int x, int y, int w, int rows,
                 const char *const *items, int count, int selected)
{
    if (rows < 1)
        rows = 1;
    if (w <= 0)
        w = round_up4(widest(items, count) + 2 * ROW_PAD_X + (count > rows ? BAR_W : 0));
    add(p, wd, WIDGET_LIST, x, y, w, rows * ROW_H + 2);
    wd->options = items;
    wd->count = count;
    wd->rows = rows;
    wd->value = clamped(wd, selected);
    list_show(wd, wd->value);
    repaint(wd);
}

void widget_scrollbar(struct widget_panel *p, struct widget *wd, int x, int y, int h, int total,
                      int page, int value)
{
    add(p, wd, WIDGET_SCROLLBAR, x, y, BAR_W, h);
    wd->total = total > 0 ? total : 0;
    wd->page = page > 0 ? page : 1;
    wd->value = clamped(wd, value);
    repaint(wd);
}

void widget_swatches(struct widget_panel *p, struct widget *wd, int x, int y,
                     const uint32_t *colors, int count, int selected)
{
    if (!colors && count > THEME_NUM_ACCENTS)
        count = THEME_NUM_ACCENTS;
    add(p, wd, WIDGET_SWATCHES, x, y, count > 0 ? count * SWATCH_STEP - (SWATCH_STEP - SWATCH) : 0,
        SWATCH);
    wd->colors = colors;
    wd->count = count;
    wd->value = clamped(wd, selected);
    repaint(wd);
}

void widget_view(struct widget_panel *p, struct widget *wd, int x, int y, int w, int h,
                 const struct widget_view_class *view)
{
    add(p, wd, WIDGET_VIEW, x, y, w, h);
    wd->view = view;
    widget_set_rect(wd, wd->r);                 /* how many lines fit */
}

void widget_accent_swatches(struct widget_panel *p, struct widget *wd, int x, int y, int selected)
{
    widget_swatches(p, wd, x, y, NULL, THEME_NUM_ACCENTS, selected);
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

void widget_on_submit(struct widget *wd, widget_fn fn, void *user)
{
    wd->on_submit = fn;
    wd->submit_user = user;
}

void widget_on_row(struct widget *wd, widget_row_fn fn, void *user)
{
    wd->on_row = fn;
    wd->row_user = user;
}

void widget_set_style(struct widget *wd, enum widget_style style)
{
    wd->style = style;
    repaint(wd);
}

void widget_set_text(struct widget *wd, const char *text)
{
    if (wd->kind == WIDGET_TEXTFIELD) {
        size_t n = strlen(text);
        if (n > (size_t)wd->max_len)
            n = (size_t)wd->max_len;
        memmove(wd->buf, text, n);              /* text may be the buffer itself */
        wd->buf[n] = '\0';
        wd->value = (int)n;
        field_show_caret(wd);
    } else {
        wd->text = text;
    }
    repaint(wd);
}

void widget_set_placeholder(struct widget *wd, const char *text)
{
    wd->placeholder = text;
    repaint(wd);
}

void widget_set_value(struct widget *wd, int value)
{
    value = clamped(wd, value);
    if (wd->kind == WIDGET_LIST)
        list_show(wd, value);
    if (value == wd->value)
        return;
    wd->value = value;
    if (wd->kind == WIDGET_TEXTFIELD)
        field_show_caret(wd);
    if (wd->kind == WIDGET_SCROLLBAR)
        moved_under_pointer(wd);
    repaint(wd);
}

void widget_set_items(struct widget *wd, const char *const *items, int count, int selected)
{
    int row = wd->value - wd->scroll;           /* can be out of view */
    int max;
    wd->options = items;
    wd->count = count > 0 ? count : 0;
    wd->value = clamped(wd, selected);
    max = list_max_scroll(wd);
    wd->scroll = wd->value - row;
    if (wd->scroll > max)
        wd->scroll = max;
    if (wd->scroll < 0)
        wd->scroll = 0;
    moved_under_pointer(wd);
    if (wd->panel && wd->panel->clicked == wd)
        wd->panel->clicked = NULL;
    repaint(wd);
}

void widget_set_lines(struct widget *wd, int count)
{
    if (wd->kind == WIDGET_SCROLLBAR) {
        if (count == wd->total)
            return;
        wd->total = count;
        wd->value = clamped(wd, wd->value);
        moved_under_pointer(wd);
        repaint(wd);
        return;
    }
    if (count == wd->count)
        return;
    wd->count = count;
    list_scroll(wd, wd->scroll);
    moved_under_pointer(wd);
    repaint(wd);
}

void widget_scroll_to(struct widget *wd, int first)
{
    list_scroll(wd, first);
}

void widget_show_line(struct widget *wd, int line)
{
    list_show(wd, line);
}

void widget_repaint(struct widget *wd)
{
    repaint(wd);
}

void widget_set_rect(struct widget *wd, struct rect r)
{
    int row = wd->value - wd->scroll, in_view = row >= 0 && row < wd->rows;
    repaint(wd);
    wd->r = r;
    if (wd->kind == WIDGET_TEXTFIELD) {
        field_show_caret(wd);
    } else if (wd->kind == WIDGET_LIST) {
        wd->rows = r.h >= ROW_H + 2 ? (r.h - 2) / ROW_H : 1;
        list_scroll(wd, wd->scroll);            /* no further than there are items */
        if (in_view)
            list_show(wd, wd->value);
    } else if (wd->kind == WIDGET_VIEW) {
        wd->rows = (r.h - 2 * VIEW_PAD_Y) / GFX_GLYPH_H;
        if (wd->rows < 1)
            wd->rows = 1;
        list_scroll(wd, wd->scroll);
    }
    moved_under_pointer(wd);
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
        set_focus(wd->panel, wd, wd->panel->focus_shown);
}

void widget_shorten(char *out, const char *text, int max)
{
    int len = (int)strlen(text);
    if (max < 0)
        max = 0;
    if (len <= max) {
        memcpy(out, text, (size_t)len + 1);
        return;
    }
    memcpy(out, text, (size_t)max);
    if (max > 3) {                              /* less has no room for the dots */
        int tail = (max - 3) / 3;
        memcpy(out + max - tail - 3, "...", 3);
        memcpy(out + max - tail, text + len - tail, (size_t)tail);
    }
    out[max] = '\0';
}

void widget_compose(char *out, int width, const char *before, const char *name, const char *after)
{
    char fitted[WIDGET_LINE_MAX + 1];
    int chars = width / GFX_GLYPH_W;
    if (chars > WIDGET_LINE_MAX)
        chars = WIDGET_LINE_MAX;
    widget_shorten(fitted, name, chars - (int)strlen(before) - (int)strlen(after));
    ksnprintf(out, WIDGET_LINE_MAX + 1, "%s%s%s", before, fitted, after);
}
