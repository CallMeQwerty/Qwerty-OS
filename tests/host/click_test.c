/* Runs the mouse driver, src/drivers/mouse.c, the window manager, src/gui/wm.c, and the widgets,
 * src/gui/widget.c, on the host, with simulated time: how long the desktop is busy, and how long a
 * repaint takes. On a slow computer it gets to a click long after that came. A click must do what
 * it would have done at once, and must not answer or press something that was not on the screen when
 * it came. The limits are exact here, to the tick, which they cannot be in the GUI tests.
 *
 * Each test runs in a process of its own, because the modules have no way to start over, and at
 * several times, so that the ticks start again from 0 at different places in it. */
#include "arch/x86/idt.h"
#include "arch/x86/io.h"
#include "drivers/input.h"
#include "drivers/keyboard.h"
#include "drivers/mouse.h"
#include "drivers/timer.h"
#include "gui/desktop.h"
#include "gui/gfx.h"
#include "gui/taskbar.h"
#include "gui/theme.h"
#include "gui/widget.h"
#include "gui/wm.h"
#include "kernel/heap.h"
#include "kernel/panic.h"
#include "kernel/thread.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(ok, ...)                           \
    do {                                         \
        if (!(ok)) {                             \
            printf("      line %d: ", __LINE__); \
            printf(__VA_ARGS__);                 \
            printf("\n");                        \
            exit(1);                             \
        }                                        \
    } while (0)

#define HALF WM_DOUBLE_CLICK_TICKS

/* ---------- what the code needs of the kernel ---------- */

static uint32_t now;

uint32_t timer_ticks(void)
{
    return now;
}

void *kzalloc(size_t size)
{
    return calloc(1, size);
}

void kfree(void *p)
{
    free(p);
}

int thread_is_main(void)
{
    return 1;
}

struct thread *thread_current(void)
{
    return NULL;
}

int panic_active(void)
{
    return 0;
}

void panic(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("      panic: ");
    vprintf(fmt, ap);
    printf("\n");
    exit(1);
}

int keyboard_repeated(void)
{
    return 0;
}

/* ---------- the screen, of which only the time that it takes counts ---------- */

static int screen_w = 1024, screen_h = 768;
static uint32_t paint_takes;                    /* ticks, for each repaint */
static struct rect clip;

int gfx_width(void)
{
    return screen_w;
}

int gfx_height(void)
{
    return screen_h;
}

void gfx_set_clip(struct rect r)
{
    clip = r;
}

struct rect gfx_get_clip(void)
{
    return clip;
}

struct rect gfx_narrow_clip(struct rect r)
{
    struct rect old = clip;
    clip = rect_intersect(clip, r);
    return old;
}

void gfx_present(struct rect r)
{
    (void)r;
    now += paint_takes;
}

void gfx_set_origin(int x, int y)
{
    (void)x, (void)y;
}

void gfx_fill(int x, int y, int w, int h, uint32_t color)
{
    (void)x, (void)y, (void)w, (void)h, (void)color;
}

void gfx_char(int x, int y, unsigned char c, uint32_t fg, uint32_t bg, int opaque)
{
    (void)x, (void)y, (void)c, (void)fg, (void)bg, (void)opaque;
}

void gfx_text(int x, int y, const char *s, uint32_t fg, uint32_t bg, int opaque)
{
    (void)x, (void)y, (void)s, (void)fg, (void)bg, (void)opaque;
}

void gfx_bitmap(int x, int y, int w, int h, const uint8_t *bits, uint32_t color)
{
    (void)x, (void)y, (void)w, (void)h, (void)bits, (void)color;
}

struct rect taskbar_rect(void)
{
    return rect_make(0, screen_h - 32, screen_w, 32);
}

struct rect desktop_rect(void)
{
    return rect_make(0, 0, screen_w, screen_h - 32);
}

void desktop_draw(struct rect r)
{
    (void)r;
}

void taskbar_draw(void)
{
}

void taskbar_mouse(const struct wm_mouse_event *e)
{
    (void)e;
}

void taskbar_forget(const struct window *w)
{
    (void)w;
}

/* ---------- the mouse ---------- */

static irq_handler_t handler;
static uint8_t bytes[3];
static int next_byte = 3;

void irq_install(int irq, irq_handler_t h)
{
    if (irq == 12)
        handler = h;
}

void outb(uint16_t port, uint8_t val)
{
    (void)port, (void)val;
}

/* The controller always has a byte ready, so that mouse_init does not wait for one. */
uint8_t inb(uint16_t port)
{
    if (port == 0x64)
        return 0x01;
    return next_byte < 3 ? bytes[next_byte++] : 0xFA;
}

void input_arrived(void)
{
}

static int hand_x, hand_y;                      /* where the packets so far move the pointer */

static void packet(int dx, int dy, int button)
{
    bytes[0] = (uint8_t)(0x08 | button | (dx < 0 ? 0x10 : 0) | (-dy < 0 ? 0x20 : 0));
    bytes[1] = (uint8_t)dx;
    bytes[2] = (uint8_t)-dy;
    next_byte = 0;
    for (int i = 0; i < 3; i++)
        handler(NULL);
}

/* The user moves the mouse there. */
static void aim(int x, int y)
{
    while (hand_x != x || hand_y != y) {
        int dx = x - hand_x, dy = y - hand_y;
        dx = dx > 100 ? 100 : dx < -100 ? -100 : dx;
        dy = dy > 100 ? 100 : dy < -100 ? -100 : dy;
        packet(dx, dy, 0);
        hand_x += dx;
        hand_y += dy;
    }
}

/* The user clicks there, in no time. The desktop learns of it in handle(). */
static void click(int x, int y)
{
    aim(x, y);
    packet(0, 0, 1);
    packet(0, 0, 0);
}

static int at_x, at_y;

/* The desktop gets to the mouse, as in src/gui/gui.c. */
static void handle(void)
{
    struct mouse_event e;
    while (mouse_poll(&e)) {
        at_x += e.dx;
        at_y += e.dy;
        wm_mouse(at_x, at_y, e.buttons, e.tick);
    }
}

/* One turn of the desktop: the mouse, and a repaint. */
static void turn(void)
{
    handle();
    wm_compose();
}

/* ---------- a window with a question ---------- */

/* In the same place, one after the other: the button that asks, the answer, and what is there after
 * the answer. Beside it the safe answer. */
static struct widget_panel panel;
static struct widget ask, yes, after, no;
static struct window *win;
static int answers, cancels, afters, asked;

#define BUTTON_X 40                             /* in the window, the middle of a button */
#define BUTTON_Y 40
#define SAFE_X   240

static void show(struct widget *wd)
{
    ask.visible = wd == &ask;
    yes.visible = no.visible = wd == &yes;
    after.visible = wd == &after;
    wm_invalidate_content(win, rect_make(0, 0, win->content_w, win->content_h));
}

static void on_ask(struct widget *wd, void *user)
{
    (void)wd, (void)user;
    asked++;
    show(&yes);
    widget_panel_ask(&panel, &no);
}

static void on_yes(struct widget *wd, void *user)
{
    (void)wd, (void)user;
    answers++;
    show(&after);
    widget_panel_ask(&panel, NULL);
}

static void on_no(struct widget *wd, void *user)
{
    (void)wd, (void)user;
    cancels++;
    show(&ask);
    widget_panel_ask(&panel, NULL);
}

static void on_after(struct widget *wd, void *user)
{
    (void)wd, (void)user;
    afters++;
}

static const struct window_class question_class = {
    .draw = widget_window_draw,
    .mouse = widget_window_mouse,
};

static void open_question(int x, int y)
{
    win = wm_create(&question_class, "Question", x, y, 400, 200, &panel);
    widget_panel_init(&panel, win);
    widget_button(&panel, &ask, 0, 28, 80, "Ask");
    widget_button(&panel, &yes, 0, 28, 80, "Yes");
    widget_button(&panel, &after, 0, 28, 80, "After");
    widget_button(&panel, &no, 200, 28, 80, "No");
    widget_on_click(&ask, on_ask, NULL);
    widget_on_click(&yes, on_yes, NULL);
    widget_on_click(&after, on_after, NULL);
    widget_on_click(&no, on_no, NULL);
    show(&ask);
}

static void click_in(struct window *w, int x, int y)
{
    struct rect r = wm_content_rect(w);
    click(r.x + x, r.y + y);
}

/* A click on the middle of the button that is there. */
static void click_button(void)
{
    click_in(win, BUTTON_X, BUTTON_Y);
}

/* The question is on the screen from now on, and the click that asked it is long over. */
static void open_and_ask(void)
{
    open_question(100, 100);
    turn();
    now += 10 * HALF;
    on_ask(NULL, NULL);
    turn();
}

/* ---------- windows that count what they get ---------- */

static int presses, last_clicks;

static void count_draw(struct window *w, struct rect damage)
{
    (void)w, (void)damage;
}

static void count_mouse(struct window *w, const struct wm_mouse_event *e)
{
    (void)w;
    if (e->action != WM_MOUSE_DOWN)
        return;
    presses++;
    last_clicks = e->clicks;
}

static const struct window_class count_class = { .draw = count_draw, .mouse = count_mouse };

static struct window *open_window(void)
{
    return wm_create(&count_class, "Window", 100, 100, 400, 200, NULL);
}

static int windows(void)
{
    int n = 0;
    for (struct window *w = wm_first(); w; w = wm_next(w))
        n++;
    return n;
}

/* The middle of the close button of a window that open_window has opened. */
static void click_close(void)
{
    struct rect r = wm_content_rect(wm_first());
    click(r.x + r.w - 10, r.y - 10);
}

/* ---------- the tests ---------- */

/* However late mouse_poll is, an event has the time of its interrupt. */
static void test_event_time(void)
{
    struct mouse_event e;
    uint32_t first = now;
    packet(3, -4, 1);
    now += 7;
    packet(0, 0, 0);
    now += 1000;
    CHECK(mouse_next_tick() == first, "the first came at %u", mouse_next_tick() - first);
    CHECK(mouse_poll(&e) && e.tick == first && e.dx == 3 && e.dy == -4 && e.buttons == 1,
          "the first: tick %u", e.tick - first);
    CHECK(mouse_next_tick() == first + 7, "the second came at %u", mouse_next_tick() - first);
    CHECK(mouse_poll(&e) && e.tick == first + 7 && e.buttons == 0, "the second: tick %u",
          e.tick - first);
    CHECK(!mouse_poll(&e), "a third");
}

/* Two clicks, gap ticks apart, and the desktop gets to them after so many ticks. */
static int clicks_of_second(uint32_t gap, uint32_t before_first, uint32_t before_second)
{
    struct window *w = open_window();
    turn();
    now += 10 * HALF;
    uint32_t start = now;
    click_in(w, 50, 50);
    if (before_first < gap) {
        now = start + before_first;
        turn();
    }
    now = start + gap;
    click_in(w, 50, 50);
    now = start + gap + before_second;
    turn();
    CHECK(presses == 2, "%d presses", presses);
    return last_clicks;
}

static void test_double_click_at_once(void)
{
    CHECK(clicks_of_second(HALF, 0, 0) == 2, "no double click after half a second");
}

static void test_slow_clicks_at_once(void)
{
    CHECK(clicks_of_second(HALF + 1, 0, 0) == 1, "a double click after more than half a second");
}

static void test_double_click_late(void)
{
    CHECK(clicks_of_second(HALF, 0, 5 * HALF) == 2, "the desktop was busy, so no double click");
}

static void test_slow_clicks_together(void)
{
    CHECK(clicks_of_second(HALF + 1, 3 * HALF, 3 * HALF) == 1,
          "slow clicks that were handled together are a double click");
}

/* Two windows on top of each other. The first click closes the upper one, which takes the desktop
 * busy ticks; the second comes gap ticks after the first. Returns the windows that are left. */
static int close_twice(uint32_t gap, uint32_t busy)
{
    open_window();
    open_window();
    turn();
    now += 10 * HALF;
    uint32_t start = now;
    click_close();
    handle();
    if (busy <= gap) {
        now = start + busy;
        wm_compose();
        now = start + gap;
        click_close();
    } else {
        now = start + gap;
        click_close();
        now = start + busy;
        wm_compose();
    }
    turn();
    return windows();
}

static void test_close_twice(void)
{
    CHECK(close_twice(HALF, 0) == 1, "a quick second click closed the window below");
}

static void test_close_slowly(void)
{
    CHECK(close_twice(HALF + 1, 0) == 0, "a later click did not close the window below");
}

/* A click that does nothing does not start the half second again. */
static void test_close_stack(void)
{
    open_window();
    open_window();
    turn();
    now += 10 * HALF;
    click_close();
    turn();
    now += HALF - 1;
    click_close();
    turn();
    CHECK(windows() == 1, "a quick second click closed the window below");
    now += 2;
    click_close();
    turn();
    CHECK(windows() == 0, "a click after one that did nothing did not count");
}

static void test_close_twice_busy(void)
{
    CHECK(close_twice(HALF / 2, 4 * HALF) == 1,
          "a quick second click that had to wait closed the window below");
}

/* Later than half a second, but the screen still showed the first window. */
static void test_close_unseen(void)
{
    CHECK(close_twice(2 * HALF, 4 * HALF) == 1,
          "a click closed a window that was not on the screen yet");
}

static void test_close_seen(void)
{
    CHECK(close_twice(2 * HALF, 2 * HALF - 1) == 0,
          "a click right after the repaint did not close the window that it shows");
}

/* A slow repaint counts to its end. */
static void test_close_slow_repaint(void)
{
    open_window();
    open_window();
    turn();
    now += 10 * HALF;
    click_close();
    handle();
    uint32_t start = now;
    paint_takes = HALF;                         /* for each rectangle: the window, the taskbar */
    wm_compose();
    uint32_t end = now;
    CHECK(end - start > HALF, "the repaint took %u ticks", end - start);
    now = end - 1;
    click_close();                              /* it came while the desktop painted */
    now = end;
    handle();
    CHECK(windows() == 1, "a click during the repaint closed the window below");
}

/* A button acts when it is let go, which can be long after the press was on the screen. */
static void test_close_held(void)
{
    open_window();
    open_window();
    turn();
    now += 10 * HALF;
    struct rect r = wm_content_rect(wm_first());
    aim(r.x + r.w - 10, r.y - 10);
    packet(0, 0, 1);
    turn();
    now += 4 * HALF;
    packet(0, 0, 0);
    handle();
    now += 2 * HALF;
    click_close();
    now += 2 * HALF;
    turn();
    CHECK(windows() == 1, "a click closed a window that was not on the screen yet");
}

/* Two clicks on different buttons count both, however late the desktop is. */
static void test_other_button_unseen(void)
{
    open_question(100, 100);
    after.visible = no.visible = 1;
    ask.visible = 0;
    turn();
    now += 10 * HALF;
    click_button();
    now += 2 * HALF;
    click_in(win, SAFE_X, BUTTON_Y);
    now += 2 * HALF;
    turn();
    CHECK(afters == 1 && cancels == 1, "%d and %d clicks counted", afters, cancels);
}

/* Two clicks on the same button count both, also when the desktop is late and nothing was repainted
 * in between. */
static void test_same_button_unseen(void)
{
    open_question(100, 100);
    show(&after);
    turn();
    now += 10 * HALF;
    click_button();
    now += 2 * HALF;
    click_button();
    now += 2 * HALF;
    turn();
    CHECK(afters == 2, "%d of 2 clicks counted", afters);
}

/* After the answer there is another button in its place. A second click that came before the screen
 * showed that is not for it, however late. One that came after it is. */
static void test_button_unseen(void)
{
    open_and_ask();
    now += 2 * HALF;
    click_button();
    now += 2 * HALF;
    click_button();
    now += 2 * HALF;
    turn();
    CHECK(answers == 1 && afters == 0, "%d answers, and %d clicks on what came after it", answers,
          afters);
    now += HALF + 1;
    click_button();
    turn();
    CHECK(afters == 1, "a later click did nothing");
}

/* A click gap ticks after the end of the repaint that shows the question. */
static int answer_after(uint32_t gap, uint32_t paint, uint32_t late)
{
    open_question(100, 100);
    turn();
    now += 10 * HALF;
    on_ask(NULL, NULL);
    now += 3 * HALF;                            /* busy before it paints */
    paint_takes = paint;
    turn();
    now += gap;
    click_button();
    now += late;
    turn();
    return answers;
}

static void test_answer_too_soon(void)
{
    CHECK(answer_after(HALF, 0, 0) == 0, "an answer half a second after the question");
}

static void test_answer(void)
{
    CHECK(answer_after(HALF + 1, 0, 0) == 1, "a later answer did not count");
}

static void test_answer_too_soon_but_late(void)
{
    CHECK(answer_after(HALF, 0, 10 * HALF) == 0, "a click that had to wait answered too soon");
}

static void test_answer_slow_repaint(void)
{
    CHECK(answer_after(HALF, 3 * HALF, 0) == 0,
          "an answer half a second after the end of a slow repaint");
}

/* The question is asked, but not painted yet, when the click comes, or when it is handled. */
static void test_answer_before_question(void)
{
    open_question(100, 100);
    turn();
    now += 10 * HALF;
    on_ask(NULL, NULL);
    now += 3 * HALF;
    click_button();
    now += 3 * HALF;
    handle();
    CHECK(answers == 0, "an answer to a question that was never on the screen");
    click_button();
    wm_compose();
    now += 3 * HALF;
    handle();
    CHECK(answers == 0, "an answer that is older than the question on the screen");
}

/* The click came before the question was even asked. */
static void test_answer_before_asking(void)
{
    open_question(100, 100);
    turn();
    now += 10 * HALF;
    click_button();                             /* asks */
    now += 2 * HALF;
    click_button();
    now += 2 * HALF;
    turn();
    CHECK(asked == 1 && answers == 0, "asked %d times, with %d answers", asked, answers);
}

/* The safe answer counts at once. */
static void test_safe_answer(void)
{
    open_and_ask();
    now++;
    click_in(win, SAFE_X, BUTTON_Y);
    turn();
    CHECK(cancels == 1, "Cancel did not count");
}

/* gap ticks after the end of another click, which was somewhere else. */
static int answer_after_click(uint32_t held, uint32_t gap)
{
    open_and_ask();
    now += 10 * HALF;
    aim(700, 600);                              /* on the desktop */
    packet(0, 0, 1);
    now += held;
    packet(0, 0, 0);
    now += gap;
    click_button();
    now += 10 * HALF;
    turn();
    return answers;
}

static void test_answer_after_click(void)
{
    CHECK(answer_after_click(0, HALF) == 0, "an answer half a second after another click");
}

static void test_answer_after_held_click(void)
{
    CHECK(answer_after_click(4 * HALF, HALF) == 0, "an answer half a second after a long click");
}

static void test_answer_long_after_click(void)
{
    CHECK(answer_after_click(0, HALF + 1) == 1, "an answer long after another click did not count");
}

/* Moving over the buttons repaints them, which does not start the time again. */
static void test_hover_is_no_question(void)
{
    open_and_ask();
    struct rect r = wm_content_rect(win);
    now += HALF;
    aim(r.x + SAFE_X, r.y + BUTTON_Y);
    turn();
    aim(r.x + BUTTON_X, r.y + BUTTON_Y);
    turn();
    now++;
    click_button();
    turn();
    CHECK(answers == 1, "the pointer over an answer started the time again");
}

/* A question that was hidden, or that a new resolution has moved, is on the screen anew. */
static void test_shown_again(void)
{
    open_and_ask();
    now += 10 * HALF;
    wm_hide(win);
    turn();
    now += 10 * HALF;
    wm_raise(win);
    turn();
    now += HALF;
    click_button();
    turn();
    CHECK(answers == 0, "an answer half a second after the window was shown again");
    now += HALF + 1;
    click_button();
    turn();
    CHECK(answers == 1, "a later answer did not count");
}

static void test_new_screen(void)
{
    open_and_ask();
    now += 10 * HALF;
    turn();
    click_button();                             /* it came before the switch */
    screen_w = 800;
    screen_h = 600;
    wm_screen_changed(at_x, at_y);
    now += 2 * HALF;
    turn();
    CHECK(answers == 0, "an answer from before the new resolution");
    now += HALF;
    click_button();
    turn();
    CHECK(answers == 0, "an answer half a second after the new resolution");
    now += HALF + 1;
    click_button();
    turn();
    CHECK(answers == 1, "a later answer did not count");
}

/* ---------- a question that something covers ---------- */

/* A popup over the question's answer, which closes when the button goes up in it, and one that
 * ignores the mouse. */
static void menu_mouse(struct wm_popup *p, const struct wm_mouse_event *e)
{
    (void)p;
    if (e->action == WM_MOUSE_UP)
        wm_close_popup();
}

static void menu_draw(struct wm_popup *p, struct rect damage)
{
    (void)p, (void)damage;
}

static struct wm_popup menu = { .rect = { 90, 90, 300, 200 }, .draw = menu_draw,
                                .mouse = menu_mouse };
static struct window *cover;

static void click_close_button(void)
{
    struct rect r = wm_content_rect(cover);
    click(r.x + r.w - 10, r.y - 10);
}

static void click_minimize(void)
{
    struct rect r = wm_content_rect(cover);
    click(r.x + r.w - 50, r.y - 10);
}

static void drag_away(void)
{
    struct rect r = wm_content_rect(cover);
    aim(r.x + 100, r.y - 10);
    packet(0, 0, 1);
    for (int i = 0; i < 4; i++)
        packet(100, 0, 1);
    hand_x += 400;
    packet(0, 0, 0);
}

static void drag_edge(void)
{
    struct rect r = wm_content_rect(cover);
    aim(r.x, r.y + 100);
    packet(0, 0, 1);
    packet(100, 0, 1);
    hand_x += 100;
    packet(0, 0, 0);
}

static void double_click_title(void)
{
    struct rect r = wm_content_rect(cover);
    click(r.x + 100, r.y - 10);
    click(r.x + 100, r.y - 10);
}

static void click_beside_menu(void)
{
    click(700, 600);
}

static void click_in_menu(void)
{
    click(380, 280);
}

/* The bottom of the question's window, which the cover leaves free. */
static void click_free_part(void)
{
    click_in(win, BUTTON_X, 190);
}

static void click_title(void)
{
    struct rect r = wm_content_rect(win);
    click(r.x + 100, r.y - 10);
}

static void close_it(void)
{
    wm_close(cover);
}

static void hide_it(void)
{
    wm_hide(cover);
}

static void move_it(void)
{
    wm_move(cover, 550, 100);
}

static void restore_it(void)
{
    wm_restore(cover);
}

static void shrink_it(void)
{
    wm_move(cover, 550, 100);
    wm_resize(cover, 200, 100);
}

static void raise_question(void)
{
    wm_raise(win);
}

static void close_menu(void)
{
    wm_close_popup();
}

static void cover_all(void)
{
    cover = open_window();
}

static void cover_upper_half(void)
{
    cover = open_window();
    wm_resize(cover, 400, 100);
}

static void cover_content(void)
{
    cover = open_window();
    wm_move(cover, 100, 130);
}

/* It is at (550, 100), beside the question, once it is restored. */
static void cover_maximized(void)
{
    cover = open_window();
    wm_move(cover, 550, 100);
    wm_maximize(cover);
}

static void cover_menu(void)
{
    wm_open_popup(&menu);
}

static const struct {
    const char *name;
    void (*cover)(void);
    void (*click)(void);                        /* what takes it away, one of these: with the */
    void (*key)(void);                          /* mouse, or as a key does it */
} covers[] = {
    { "a click closes the window above", cover_all, click_close_button, NULL },
    { "a click minimizes it", cover_all, click_minimize, NULL },
    { "it is dragged away", cover_all, drag_away, NULL },
    { "its edge is dragged", cover_all, drag_edge, NULL },
    { "a double click restores it", cover_maximized, double_click_title, NULL },
    { "a click beside a menu closes it", cover_menu, click_beside_menu, NULL },
    { "a click in a menu closes it", cover_menu, click_in_menu, NULL },
    { "a click raises the question", cover_upper_half, click_free_part, NULL },
    { "a click on its title bar does", cover_content, click_title, NULL },
    { "a key closes the window above", cover_all, NULL, close_it },
    { "a key hides it", cover_all, NULL, hide_it },
    { "a key moves it", cover_all, NULL, move_it },
    { "a key restores it", cover_maximized, NULL, restore_it },
    { "a key makes it smaller", cover_all, NULL, shrink_it },
    { "a key raises the question", cover_all, NULL, raise_question },
    { "a key closes a menu", cover_menu, NULL, close_menu },
};

/* The question was on the screen, and then something covers it for long. When that goes, a click
 * from before the repaint that shows the question again is not the answer, and neither is one at
 * most half a second later. */
static void uncover(int i)
{
    open_and_ask();
    now += 10 * HALF;
    covers[i].cover();
    turn();
    now += 10 * HALF;
    turn();
    if (covers[i].click)
        covers[i].click();
    else
        covers[i].key();
    now += 2 * HALF;
    click_button();
    now += 2 * HALF;
    turn();
    CHECK(answers == 0, "%s: a click from before the repaint answered", covers[i].name);
    now += HALF;
    click_button();
    turn();
    CHECK(answers == 0, "%s: an answer half a second after the repaint", covers[i].name);
    now += HALF + 1;
    click_button();
    turn();
    CHECK(answers == 1, "%s: a later answer did not count", covers[i].name);
}

static void test_uncovered(void)
{
    for (int i = 0; i < (int)(sizeof(covers) / sizeof(covers[0])); i++) {
        pid_t child = fork();
        if (child == 0) {
            uncover(i);
            fflush(stdout);
            _exit(0);
        }
        int status = 1;
        waitpid(child, &status, 0);
        if (status != 0)
            exit(1);
    }
}

/* An answer that can be seen counts, although its window is behind another one. The next press must
 * wait, because the rest of the window comes into view only now. */
static void test_answer_behind(void)
{
    open_and_ask();
    now += 10 * HALF;
    cover = open_window();
    wm_move(cover, 300, 100);                   /* the safe answer is below it, the other is not */
    turn();
    now += 10 * HALF;
    click_button();
    now += 10 * HALF;
    turn();
    CHECK(answers == 1, "an answer that could be seen did not count");
}

/* The question is in front. A click beside its answers, or raising its window once more, changes
 * nothing about how long it has been on the screen. */
static void test_click_in_front(void)
{
    open_and_ask();
    now += 10 * HALF;
    click_free_part();
    wm_raise(win);
    now += HALF + 1;
    click_button();
    now += 10 * HALF;
    turn();
    CHECK(answers == 1, "a click in the same window, or raising it, started the time again");
}

/* A press that does nothing counts as the last one for a question all the same. */
static void test_ignored_press(void)
{
    open_and_ask();
    now += 10 * HALF;
    cover = open_window();
    turn();
    now += 10 * HALF;
    click_close_button();
    turn();
    now += HALF - 5;
    click(hand_x, hand_y);                      /* now the question's close button is there */
    turn();
    CHECK(windows() == 1, "a quick second click closed the window below");
    now += 7;
    click_button();
    turn();
    CHECK(answers == 0, "an answer right after a click that did nothing");
}

/* The button goes up in a menu at another place than where it went down, and that closes the menu.
 * A click there that came before the screen showed it was for the menu. */
static void test_release_elsewhere(void)
{
    open_window();
    wm_open_popup(&menu);
    turn();
    now += 10 * HALF;
    aim(150, 150);
    packet(0, 0, 1);
    packet(50, 50, 1);
    packet(0, 0, 0);
    hand_x += 50;
    hand_y += 50;
    now += 2 * HALF;
    click(200, 200);
    now += 2 * HALF;
    turn();
    CHECK(!wm_current_popup() && presses == 0, "a click for the menu went to the window below it");
}

/* A double click opens a folder: the list has other items now. Another one at the same place, which
 * came before the screen showed them, must not open one of those. */
static struct widget list;
static int opened;
static const char *const items[] = { "One", "Two", "Three", "Four" };

static void on_open(struct widget *wd, void *user)
{
    (void)user;
    opened++;
    widget_set_items(wd, items, 4, 0);
}

static void test_list_unseen(void)
{
    win = wm_create(&question_class, "List", 100, 100, 400, 200, &panel);
    widget_panel_init(&panel, win);
    widget_list(&panel, &list, 20, 20, 200, 4, items, 4, 0);
    widget_on_submit(&list, on_open, NULL);
    turn();
    now += 10 * HALF;
    click_in(win, 60, 50);
    click_in(win, 60, 50);
    now += 2 * HALF;
    click_in(win, 60, 50);
    click_in(win, 60, 50);
    now += 2 * HALF;
    turn();
    CHECK(opened == 1, "%d items were opened", opened);
    now++;
    click_in(win, 60, 50);
    click_in(win, 60, 50);
    turn();
    CHECK(opened == 2, "a double click on the new items did nothing");
}

static const struct {
    const char *name;
    void (*run)(void);
} tests[] = {
    { "an event has the time when it came", test_event_time },
    { "two clicks half a second apart", test_double_click_at_once },
    { "two clicks a tick further apart", test_slow_clicks_at_once },
    { "a double click that has to wait", test_double_click_late },
    { "two slow clicks that wait for each other", test_slow_clicks_together },
    { "a second click where the first closed a window", test_close_twice },
    { "a later one, which is for the window below", test_close_slowly },
    { "the same after one that did nothing", test_close_stack },
    { "a second click that has to wait", test_close_twice_busy },
    { "a later one, before the window below is on the screen", test_close_unseen },
    { "a later one, right after that", test_close_seen },
    { "a click during a slow repaint", test_close_slow_repaint },
    { "a click after a long one, before the screen shows what that did", test_close_held },
    { "two slow clicks on two buttons, handled together", test_other_button_unseen },
    { "two slow clicks on the same button, handled together", test_same_button_unseen },
    { "the same, with another button there after the first", test_button_unseen },
    { "an answer half a second after the question", test_answer_too_soon },
    { "an answer a tick later", test_answer },
    { "an answer that came too soon and has to wait", test_answer_too_soon_but_late },
    { "an answer after a slow repaint", test_answer_slow_repaint },
    { "an answer before the question is on the screen", test_answer_before_question },
    { "an answer before the question was asked", test_answer_before_asking },
    { "the safe answer counts at once", test_safe_answer },
    { "an answer half a second after a click elsewhere", test_answer_after_click },
    { "an answer half a second after a long click", test_answer_after_held_click },
    { "an answer a tick later than that", test_answer_long_after_click },
    { "the pointer over the answers", test_hover_is_no_question },
    { "a window that is shown again with its question", test_shown_again },
    { "a new resolution during a question", test_new_screen },
    { "a question that something covered", test_uncovered },
    { "an answer in a window behind another one", test_answer_behind },
    { "a click beside the answers", test_click_in_front },
    { "an answer after a click that did nothing", test_ignored_press },
    { "a menu where the button goes up at another place", test_release_elsewhere },
    { "a double click on items that nobody has seen", test_list_unseen },
};

/* When each test starts: a normal time, and in the seconds before the ticks start again from 0.
 * Somebody has clicked on the desktop just before. */
static const uint32_t starts[] = {
    1000, 0u - 1, 0u - HALF, 0u - 10 * HALF, 0u - 11 * HALF, 0u - 12 * HALF, 0u - 13 * HALF,
    0u - 14 * HALF, 0u - 20 * HALF, 0u - 21 * HALF, 0u - 23 * HALF, 0u - 25 * HALF,
};

static int passes(void (*run)(void), uint32_t start)
{
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        now = start;
        mouse_init();
        click(700, 700);
        turn();
        run();
        fflush(stdout);
        _exit(0);
    }
    int status = 1;
    waitpid(child, &status, 0);
    if (status != 0)
        printf("      (from tick %#x)\n", start);
    return status == 0;
}

int main(void)
{
    int failed = 0;
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        int ok = 1;
        for (size_t s = 0; ok && s < sizeof(starts) / sizeof(starts[0]); s++)
            ok = passes(tests[i].run, starts[s]);
        printf("%s  %s\n", ok ? "ok  " : "FAIL", tests[i].name);
        failed += !ok;
    }
    if (failed)
        printf("click_test: %d of the tests failed\n", failed);
    return failed != 0;
}
