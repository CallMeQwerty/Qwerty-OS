#include "gui/gui.h"
#include "apps/editor.h"
#include "apps/files.h"
#include "apps/settings.h"
#include "apps/system.h"
#include "apps/terminal.h"
#include "apps/welcome.h"
#include "apps/widgets.h"
#include "arch/x86/cpu.h"
#include "drivers/input.h"
#include "drivers/keyboard.h"
#include "drivers/mouse.h"
#include "drivers/timer.h"
#include "drivers/vga.h"
#include "gui/app.h"
#include "gui/clock.h"
#include "gui/display.h"
#include "gui/gfx.h"
#include "gui/settings_file.h"
#include "gui/startmenu.h"
#include "gui/taskbar.h"
#include "gui/theme.h"
#include "gui/wallpaper.h"
#include "gui/wm.h"
#include "kernel/console.h"
#include "kernel/multiboot.h"
#include "kernel/panic.h"
#include "kernel/request.h"
#include "shell/input.h"
#include "shell/shell.h"

#include <stdint.h>

static uint8_t font[256 * 16];

static int mouse_x, mouse_y;                    /* the pointer; starts in the middle */

static struct rect screen_rect(void)
{
    return rect_make(0, 0, gfx_width(), gfx_height());
}

/* A theme switch changes colors only, because both themes share their sizes, so a full
 * repaint is enough. A theme with other sizes would also have to clamp the windows again
 * (wm_move) and adjust a drag in progress. */
static void apply_theme(void)
{
    const struct theme *t = theme_current();
    gfx_set_cursor_colors(t->cursor_outline, t->cursor_fill);
    wm_invalidate(screen_rect());
}

/* The 12-hour clock is wider than the 24-hour one, and the window buttons share what is
 * left of the taskbar, so the whole taskbar is repainted. */
static void apply_clock_format(void)
{
    wm_invalidate(taskbar_rect());
}

/* The screen has another size, or the switch to one failed, which redrew the screen: brings the
 * pointer and the windows onto it and repaints everything. */
static void apply_display(void)
{
    if (mouse_x > gfx_width() - 1)
        mouse_x = gfx_width() - 1;
    if (mouse_y > gfx_height() - 1)
        mouse_y = gfx_height() - 1;
    wm_screen_changed(mouse_x, mouse_y);
}

/* Registers the apps, in the start menu's order, and opens the windows the desktop starts
 * with, in the taskbar's order. The Terminal ends up on top, with the focus, so typing goes
 * to the shell. */
static void start_apps(void)
{
    static const struct app *const menu[] = { &terminal_app, &files_app,   &editor_app,
                                              &system_app,   &welcome_app, &widgets_app,
                                              &settings_app };
    static const struct app *const at_boot[] = { &terminal_app, &welcome_app };
    for (unsigned i = 0; i < sizeof(menu) / sizeof(menu[0]); i++)
        app_register(menu[i]);
    for (unsigned i = 0; i < sizeof(at_boot) / sizeof(at_boot[0]); i++)
        at_boot[i]->open();
    struct window *terminal = terminal_window();
    if (terminal)
        wm_raise(terminal);
}

static void handle_mouse(void)
{
    struct mouse_event e;
    if (!mouse_poll(&e))
        return;
    mouse_x += e.dx;
    mouse_y += e.dy;
    if (mouse_x < 0) mouse_x = 0;
    if (mouse_y < 0) mouse_y = 0;
    if (mouse_x > gfx_width() - 1) mouse_x = gfx_width() - 1;
    if (mouse_y > gfx_height() - 1) mouse_y = gfx_height() - 1;
    wm_mouse(mouse_x, mouse_y, e.buttons, e.tick);
}

/* The start menu's shortcut works whatever has the focus, and nothing else sees it. The other keys
 * go to the open popup or the window with the focus; the Terminal passes them to the shell. */
static void handle_key(void)
{
    int c = keyboard_poll();
    if (c == KEY_START)
        startmenu_toggle();
    else if (c >= 0)
        wm_key(c);
}

/* Handles what the mouse and the keyboard have sent in the order in which it came, because a click
 * can be meant for what the key before it does. If the desktop was busy, both have waited. */
static void handle_input(void)
{
    int x = mouse_x, y = mouse_y;
    while (mouse_pending() || keyboard_pending()) {
        if (!keyboard_pending() ||
            (mouse_pending() && (int32_t)(mouse_next_tick() - keyboard_next_tick()) <= 0))
            handle_mouse();
        else
            handle_key();
    }
    if (mouse_x != x || mouse_y != y)
        gfx_cursor_move(mouse_x, mouse_y);
    /* Serial input always reaches the shell (that is how the tests drive it). */
    shell_input_serial();
}

/* Once a second: repaints the taskbar clock and what the windows show of the time, such
 * as the System window's uptime and clock. They stay separate rectangles of damage. */
static void second_passed(void)
{
    taskbar_every_second();
    wm_every_second();
    wm_compose();
}

/* Before a kernel panic halts the CPU: bring the terminal up and paint everything. The
 * panic may have come from an app, so no app code runs here apart from draw and
 * terminal_show_end, which only sets variables and marks what to repaint. */
static void panic_repaint(void)
{
    wm_cancel_mouse();
    taskbar_cancel_mouse();                     /* no taskbar button hovered or held */
    wm_cancel_popup();                          /* the start menu could cover the Terminal */
    struct window *terminal = terminal_window();
    if (terminal) {
        terminal_show_end();                    /* where the panic message is */
        wm_raise(terminal);
    }
    wm_invalidate(screen_rect());
    wm_compose();
}

uint32_t gui_heap_bytes(void)
{
    /* The back buffer, and a few pages for its header and the windows that open at boot, which
     * take less than 1 KiB. */
    return gfx_detect() ? DISPLAY_DEFAULT_W * DISPLAY_DEFAULT_H * 4 + 16 * 1024 : 0;
}

int gui_run(const struct multiboot_info *mbi)
{
    if (!gfx_detect())
        return 0;

    console_use_memory();                       /* keep the boot messages */
    vga_font_load(font);                        /* must happen while still in text mode */
    if (!display_start()) {
        console_use_vga();
        return -1;
    }
    gfx_set_font(font);
    mouse_x = gfx_width() / 2;
    mouse_y = gfx_height() / 2;
    wm_set_pointer(mouse_x, mouse_y);
    apply_theme();
    /* Whether UI Settings or the shell changes a setting, these repaint the desktop: the
     * whole screen for the theme, the accent and the wallpaper, the taskbar for the clock
     * format. A new resolution also moves the windows; this listener is the first, so that
     * the others find them in their new places. The windows that show a setting add listeners of
     * their own. */
    if (theme_add_listener(apply_theme) || wallpaper_add_listener(apply_theme) ||
        clock_add_listener(apply_clock_format) || display_add_listener(apply_display))
        panic("Desktop: a list of setting listeners is full");
    start_apps();
    console_set_flush_hook(panic_repaint);

    kprintf("Graphics: %dx%d, 32-bit, framebuffer at %p\n", gfx_width(), gfx_height(),
            (void *)(uintptr_t)gfx_framebuffer());
    shell_greet(mbi);

    wm_invalidate(screen_rect());
    wm_compose();
    gfx_cursor_move(mouse_x, mouse_y);

    settings_file_watch();
    uint32_t last_second = timer_ticks() / TIMER_HZ;
    for (;;) {
        handle_input();
        request_serve();
        display_update();                       /* between two events, not inside a callback */
        settings_file_update(SETTINGS_FILE_SETTLE);
        terminal_sync();
        wm_compose();

        uint32_t second = timer_ticks() / TIMER_HZ;
        if (second != last_second) {
            last_second = second;
            second_passed();
        }

        /* Wait for input or the next tick, unless some is there already. */
        uint32_t flags = irq_save();
        if (!keyboard_pending() && !mouse_pending() && !request_pending())
            input_wait();
        irq_restore(flags);
    }
}
