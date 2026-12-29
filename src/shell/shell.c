#include "shell/shell.h"
#include "apps/widgets.h"
#include "arch/x86/cpu.h"
#include "arch/x86/power.h"
#include "drivers/block.h"
#include "drivers/mouse.h"
#include "drivers/rtc.h"
#include "drivers/timer.h"
#include "fs/fs_test.h"
#include "fs/storage.h"
#include "fs/vfs.h"
#include "gui/clock.h"
#include "gui/gfx.h"
#include "gui/settings_file.h"
#include "gui/theme.h"
#include "gui/wallpaper.h"
#include "gui/widget.h"
#include "gui/wm.h"
#include "kernel/bootinfo.h"
#include "kernel/console.h"
#include "kernel/heap.h"
#include "kernel/memory.h"
#include "kernel/multiboot.h"
#include "kernel/phys.h"
#include "kernel/pmm.h"
#include "kernel/process.h"
#include "kernel/request.h"
#include "kernel/thread.h"
#include "kernel/vmm.h"
#include "lib/kstring.h"
#include "shell/disktest.h"
#include "shell/files.h"
#include "shell/input.h"

#include <stddef.h>
#include <stdint.h>

static const struct multiboot_info *boot_info;

/* ---------- commands ---------- */

static void cmd_help(const char *args);

static void cmd_about(const char *args)
{
    (void)args;
    kprintf("Qwerty OS %s - a small 32-bit x86 operating system\n", QWERTY_VERSION);
    kprintf("Multiboot, flat GDT, IDT + remapped PIC, %u Hz PIT, PS/2 keyboard and mouse,\n", TIMER_HZ);
    if (gfx_width())
        kprintf("CMOS clock, %dx%d desktop with windows, console mirrored to COM1.\n",
                gfx_width(), gfx_height());
    else
        kprintf("CMOS clock, text mode, console mirrored to COM1.\n");
    if (bootinfo_loader_name())
        kprintf("Booted by: %s\n", bootinfo_loader_name());
    if ((boot_info->flags & MB_INFO_CMDLINE) && boot_info->cmdline)
        kprintf("Command line: %s\n", (const char *)phys_to_virt(boot_info->cmdline));
}

static void cmd_clear(const char *args)
{
    (void)args;
    console_clear();
}

static void cmd_echo(const char *args)
{
    kprintf("%s\n", args);
}

static void cmd_uptime(const char *args)
{
    (void)args;
    uint32_t secs = timer_ticks() / TIMER_HZ;
    kprintf("up %u h %u min %u s (%u ticks)\n",
            secs / 3600, (secs / 60) % 60, secs % 60, timer_ticks());
}

/* Prints kib as "<kib> KiB (<MiB with one decimal> MiB)", without a newline. */
static void print_kib(uint32_t kib)
{
    uint32_t tenths = memory_mib_tenths(kib);
    kprintf("%u KiB (%u.%u MiB)", kib, tenths / 10, tenths % 10);
}

static void cmd_mem(const char *args)
{
    (void)args;
    if (!(boot_info->flags & MB_INFO_MEMORY)) {
        kprintf("The boot loader did not report memory.\n");
        return;
    }
    struct memory_usable usable;
    memory_usable(boot_info, &usable);

    kprintf("Lower memory: %u KiB\n", boot_info->mem_lower);
    kprintf("Upper memory: ");
    print_kib(boot_info->mem_upper);
    kprintf("\nUsable RAM:   ");
    print_kib(usable.below_4g_kib);
    kprintf(" below 4 GiB\n");
    /* Without PAE the CPU cannot reach it, so the page frame allocator and 'free' leave
     * it out. */
    if (usable.above_4g_kib) {
        kprintf("Above 4 GiB:  ");
        print_kib(usable.above_4g_kib);
        kprintf(", which the kernel cannot use\n");
    }
    kprintf("Boot data:    at %p\n", (void *)virt_to_phys(boot_info));
    if ((boot_info->flags & MB_INFO_MODS) && boot_info->mods_count) {
        const struct multiboot_module *mods = phys_to_virt(boot_info->mods_addr);
        for (uint32_t i = 0; i < boot_info->mods_count; i++)
            kprintf("Boot module:  %p - %p\n", (void *)mods[i].mod_start,
                    (void *)(mods[i].mod_end - 1));
    }

    if (!(boot_info->flags & MB_INFO_MEM_MAP))
        return;

    kprintf("Memory map:\n");
    uint32_t p   = boot_info->mmap_addr;
    uint32_t end = boot_info->mmap_addr + boot_info->mmap_length;
    while (p < end) {
        const struct multiboot_mmap_entry *e = phys_to_virt(p);
        p += e->size + sizeof(e->size);
        if (e->len == 0)
            continue;
        uint64_t last = e->addr + e->len - 1;
        kprintf("  %08x%08x - %08x%08x  %s\n",
                (uint32_t)(e->addr >> 32), (uint32_t)e->addr,
                (uint32_t)(last >> 32), (uint32_t)last,
                e->type == 1 ? "usable" : "reserved");
    }
}

static uint32_t frames_kib(uint32_t frames)
{
    return frames * (PMM_FRAME_SIZE / 1024);
}

/* One row of 'free': label, frames in KiB, tenths of a MiB, then note. */
static void print_frames(const char *label, uint32_t frames, uint32_t tenths, const char *note)
{
    kprintf("%s%9u KiB %5u.%u MiB%s\n", label, frames_kib(frames), tenths / 10, tenths % 10,
            note);
}

/* The page frame allocator's counts, which cover usable RAM below 4 GiB only, and the
 * heap's. The heap's pages are allocated frames, so its free bytes are not free RAM.
 * The KiB are exact. The MiB of total, used and reserved are rounded down, and those of
 * free and allocated are what is left, so the MiB add up the way the KiB do. */
static void cmd_free(const char *args)
{
    (void)args;
    uint32_t total = pmm_total_frames(), used = pmm_used_frames();
    uint32_t reserved = pmm_reserved_frames();
    uint32_t total_tenths = memory_mib_tenths(frames_kib(total));
    uint32_t used_tenths = memory_mib_tenths(frames_kib(used));
    uint32_t reserved_tenths = memory_mib_tenths(frames_kib(reserved));
    struct heap_stats heap;
    heap_get_stats(&heap);

    kprintf("RAM below 4 GiB, in page frames:\n");
    print_frames("  total      ", total, total_tenths, "");
    print_frames("  used       ", used, used_tenths, "");
    print_frames("    reserved ", reserved, reserved_tenths, "  at boot");
    print_frames("    allocated", used - reserved, used_tenths - reserved_tenths, "  since boot");
    print_frames("  free       ", total - used, total_tenths - used_tenths, "");
    kprintf("Kernel heap (counted in allocated): %u bytes mapped\n", heap.size);
    kprintf("  %u bytes in use in %u allocation%s, %u bytes free\n", heap.used_bytes,
            heap.allocations, heap.allocations == 1 ? "" : "s", heap.free_bytes);
}

static void cmd_color(const char *args)
{
    unsigned fg, bg = VGA_BLACK;
    char first[4];
    const char *end = args;

    while (*end && *end != ' ')
        end++;
    size_t len = (size_t)(end - args);
    const char *rest = end;
    while (*rest == ' ')
        rest++;

    int bad = len == 0 || len >= sizeof(first);
    if (!bad) {
        memcpy(first, args, len);
        first[len] = '\0';
        bad = parse_uint(first, &fg) || fg > 15 || (*rest && (parse_uint(rest, &bg) || bg > 15));
    }
    if (bad) {
        kprintf("usage: color <fg 0-15> [bg 0-15]\n");
        return;
    }
    console_set_color((uint8_t)fg, (uint8_t)bg);
}

/* The theme, accent, wallpaper, clock and mouse commands change what the Settings window
 * changes, so that scripts and the tests can do it too. The window follows them. */
static void print_theme(void)
{
    kprintf("Theme: %s, accent %s\n", theme_get_mode() == THEME_DARK ? "dark" : "light",
            theme_get_accent()->name);
    if (!theme_is_shown())
        kprintf("The theme applies to the desktop only, which is not running.\n");
}

static void cmd_theme(const char *args)
{
    if (strcmp(args, "light") == 0) {
        theme_set_mode(THEME_LIGHT);
    } else if (strcmp(args, "dark") == 0) {
        theme_set_mode(THEME_DARK);
    } else {
        kprintf("usage: theme light|dark\n");
        return;
    }
    print_theme();
}

static void cmd_accent(const char *args)
{
    for (int i = 0; i < THEME_NUM_ACCENTS; i++) {
        if (strcmp(args, theme_accents[i].name) == 0) {
            theme_set_accent(&theme_accents[i]);
            print_theme();
            return;
        }
    }
    kprintf("usage: accent ");
    for (int i = 0; i < THEME_NUM_ACCENTS; i++)
        kprintf("%s%s", i > 0 ? "|" : "", theme_accents[i].name);
    kprintf("\n");
}

static void cmd_wallpaper(const char *args)
{
    for (int i = 0; i < WALLPAPER_COUNT; i++) {
        if (strcmp(args, wallpapers[i].name) == 0) {
            wallpaper_set(&wallpapers[i]);
            kprintf("Wallpaper: %s\n", wallpaper_get()->name);
            if (!wallpaper_is_shown())
                kprintf("The wallpaper applies to the desktop only, which is not running.\n");
            return;
        }
    }
    kprintf("usage: wallpaper ");
    for (int i = 0; i < WALLPAPER_COUNT; i++)
        kprintf("%s%s", i > 0 ? "|" : "", wallpapers[i].name);
    kprintf("\n");
}

static void cmd_clock(const char *args)
{
    if (strcmp(args, "24") == 0) {
        clock_set_format(CLOCK_24H);
    } else if (strcmp(args, "12") == 0) {
        clock_set_format(CLOCK_12H);
    } else {
        kprintf("usage: clock 12|24\n");
        return;
    }
    /* The time as the taskbar shows it, without the space before a one-digit hour. */
    int h, m, s;
    char now[CLOCK_TEXT_MAX];
    const char *shown = now;
    rtc_time(&h, &m, &s);
    clock_format_time(now, sizeof(now), h, m, s);
    while (*shown == ' ')
        shown++;
    kprintf("Clock: %s-hour, now %s\n", clock_get_format() == CLOCK_12H ? "12" : "24", shown);
    if (!theme_is_shown())
        kprintf("The clock format applies to the desktop only, which is not running.\n");
}

static void cmd_mouse(const char *args)
{
    unsigned speed;
    if (parse_uint(args, &speed) || speed < MOUSE_SPEED_MIN || speed > MOUSE_SPEED_MAX) {
        kprintf("usage: mouse <speed, %d to %d; %d is the default>\n", MOUSE_SPEED_MIN,
                MOUSE_SPEED_MAX, MOUSE_SPEED_DEFAULT);
        return;
    }
    mouse_set_speed((int)speed);
    kprintf("Mouse speed: %d\n", mouse_get_speed());
    if (!theme_is_shown())
        kprintf("The mouse speed applies to the desktop only, which is not running.\n");
}

/* Nothing can stop a command yet, so the wait is capped at one minute. */
#define SLEEP_MAX_MS 60000u

static void cmd_sleep(const char *args)
{
    unsigned ms;
    if (parse_uint(args, &ms) || ms > SLEEP_MAX_MS) {
        kprintf("usage: sleep <milliseconds, at most %u>\n", SLEEP_MAX_MS);
        return;
    }
    timer_sleep_ms(ms);
}

/* Opens the window that shows every widget of the toolkit (#8). */
static void cmd_widgets(const char *args)
{
    (void)args;
    if (!theme_is_shown())
        kprintf("widgets: the desktop is not running\n");
    else if (!widgets_open())
        kprintf("widgets: out of memory\n");
    else
        kprintf("Opened the Widgets window.\n");
}

static void cmd_vm(const char *args)
{
    (void)args;
    vmm_print_map();
}

#define HEAPTEST_DEFAULT 20000u
#define HEAPTEST_MAX     10000000u

static void cmd_heaptest(const char *args)
{
    unsigned operations = HEAPTEST_DEFAULT;
    if (strcmp(args, "oom") == 0) {
        heap_oom_test();
        return;
    }
    if (*args && (parse_uint(args, &operations) || operations == 0 || operations > HEAPTEST_MAX)) {
        kprintf("usage: heaptest [operations, 1 to %u] or heaptest oom\n", HEAPTEST_MAX);
        return;
    }
    heap_stress_test(operations);
}

/* Each is asked for on its own, so one that ends meanwhile can hide the one after it. */
static void cmd_threads(const char *args)
{
    (void)args;
    struct thread_info t;
    for (unsigned i = 0; thread_get_info(i, &t) == 0; i++)
        kprintf("  %s%s%s%s%u of %u bytes of stack used\n", t.name,
                "                " + strlen(t.name), t.state, "         " + strlen(t.state),
                t.stack_used, t.stack_size);
}

#define THREADTEST_DEFAULT 200u
#define THREADTEST_MAX     100000u

static void cmd_threadtest(const char *args)
{
    unsigned rounds = THREADTEST_DEFAULT;
    if (*args && (parse_uint(args, &rounds) || rounds == 0 || rounds > THREADTEST_MAX))
        kprintf("usage: threadtest [rounds, 1 to %u]\n", THREADTEST_MAX);
    else
        thread_stress_test(rounds);
}

static void cmd_usertest(const char *args)
{
    unsigned programs;
    if (!*args)
        process_test();
    else if (parse_uint(args, &programs) || programs == 0 || programs > PROCESS_MAX)
        kprintf("usage: usertest [busy programs, 1 to %u]\n", PROCESS_MAX);
    else
        process_busy_test(programs);
}

#define FSTEST_DEFAULT      20000u
#define FSTEST_DISK_DEFAULT 5000u
#define FSTEST_MAX          10000000u

static void cmd_fstest(const char *args)
{
    unsigned operations = FSTEST_DEFAULT;
    if (strcmp(args, "oom") == 0) {
        fs_oom_test();
        return;
    }
    if (strcmp(args, "files") == 0) {
        fs_list_files();
        return;
    }
    if (strcmp(args, "shell") == 0) {
        files_test();
        return;
    }
    size_t len = strlen(STORAGE_PATH);
    int disk = strlen(args) >= len && memcmp(args, STORAGE_PATH, len) == 0 &&
               (args[len] == ' ' || args[len] == '\0');
    if (disk) {
        operations = FSTEST_DISK_DEFAULT;
        args += len + (args[len] == ' ');
    }
    if (*args && (parse_uint(args, &operations) || operations == 0 || operations > FSTEST_MAX)) {
        kprintf("usage: fstest [" STORAGE_PATH "] [operations, 1 to %u], "
                "fstest oom, files or shell\n", FSTEST_MAX);
        return;
    }
    if (disk)
        fs_disk_test(operations);
    else
        fs_stress_test(operations);
}

static void cmd_disks(const char *args)
{
    (void)args;
    for (unsigned i = 0; i < block_count(); i++) {
        const struct block_device *dev = block_get(i);
        uint32_t tenths = memory_mib_tenths(dev->sectors / 2);
        kprintf("Disk %u: %s, %u.%u MiB (%u sectors), %s\n", i, dev->model, tenths / 10,
                tenths % 10, dev->sectors, dev->location);
        storage_print(i);
    }
    if (block_count() == 0)
        kprintf("No disks.\n");
}

/* Calls itself until the stack ends. The limit only keeps the compiler from warning about a
 * function that never returns; the stack ends long before. */
static __attribute__((noinline)) unsigned overflow_stack(unsigned depth)
{
    volatile unsigned here[16];
    here[0] = depth;
    return depth == UINT32_MAX ? 0 : overflow_stack(depth + 1) + here[0];
}

static void use_up_stack(void *arg)
{
    (void)arg;
    overflow_stack(0);
}

/* The page fault comes in the middle of a kprintf, which holds the console's lock. */
static void print_nowhere(void *arg)
{
    kprintf("This text is at address 16: %s\n", (const char *)arg);
}

#define STACK_LEFT 900                          /* bytes: a panic that paints takes more */

static void cmd_crash(const char *args)
{
    /* In a thread of its own, to show that the panic names it. */
    int stack = strcmp(args, "stack") == 0;
    if (stack || strcmp(args, "lock") == 0) {
        struct thread *t = stack ? thread_create("deep", use_up_stack, NULL)
                                 : thread_create("printer", print_nowhere, (void *)16);
        if (t)
            thread_join(t);
        kprintf(t ? "The thread ended without a panic.\n" : "crash: out of memory\n");
        return;
    }
    if (strcmp(args, "full") == 0) {
        /* An invalid instruction with little stack left. */
        __asm__ volatile ("mov %0, %%esp; ud2" : : "r"(thread_current()->stack + STACK_LEFT));
        __builtin_unreachable();
    }
    if (strcmp(args, "lost") == 0) {
        /* The stack pointer leads to the first page. The push faults, and so does the CPU when it
         * pushes the page fault's frame: a double fault, but not because a stack was used up. */
        __asm__ volatile ("mov $0x800, %%esp; push $0" : : : "memory");
        __builtin_unreachable();
    }
    if (strcmp(args, "heap") == 0) {
        /* Frees a block twice: the heap must notice and panic. */
        void *p = kmalloc(32);
        kfree(p);
        kfree(p);
        kprintf("Freed a block twice without a panic: the heap missed the double free.\n");
        return;
    }
    if (strcmp(args, "null") == 0) {
        /* A load from address 0, in asm because gcc turns a null dereference in C into
         * ud2. The first page is not mapped, so this raises #PF. */
        __asm__ volatile ("movl 0, %%eax" : : : "eax", "memory");
        kprintf("Read address 0 without a page fault: the first page is mapped.\n");
        return;
    }
    if (strcmp(args, "low") == 0) {
        /* The physical address where the kernel is loaded: RAM, but no address of the kernel's. */
        __asm__ volatile ("movl 0x100000, %%eax" : : : "eax", "memory");
        kprintf("Read address 0x100000 without a page fault: low addresses are mapped.\n");
        return;
    }
    if (strcmp(args, "call") == 0) {
        /* The code for the end of a program would take the kernel's thread apart. */
        __asm__ volatile ("int $0x80" : : "a"(SYS_EXIT) : "memory");
        kprintf("Made a system call without a panic.\n");
        return;
    }
    if (strcmp(args, "program") == 0) {
        process_touch_test();
        return;
    }
    if (strcmp(args, "code") == 0) {
        /* Writes the first byte of this function back as it is. */
        volatile uint8_t *code = (volatile uint8_t *)(uintptr_t)cmd_crash;
        *code = *code;
        kprintf("Wrote to the kernel's code without a page fault: it is not read-only.\n");
        return;
    }
    if (*args) {
        kprintf("usage: crash [null|low|code|heap|stack|full|lost|lock|call|program]\n");
        return;
    }
    /* A real div instruction: in C, gcc rewrites 1/x without dividing. Raises #DE. */
    __asm__ volatile ("mov $1, %%eax; xor %%edx, %%edx; xor %%ecx, %%ecx; div %%ecx"
                      : : : "eax", "ecx", "edx");
}

#define UNSAVED_NAME_MAX 60                     /* so the message takes two lines at most */

/* May halt or reboot, which command says, end the session? Not while a window holds something
 * unsaved, unless the argument is "now". Says why not. */
static int may_end(const char *command, const char *args)
{
    if (strcmp(args, "now") == 0)
        return 1;
    if (*args) {
        kprintf("usage: %s [now]\n", command);
        return 0;
    }
    const char *what;
    const struct window *w = wm_unsaved(&what);
    if (!w)
        return 1;
    char name[UNSAVED_NAME_MAX + 1];
    widget_shorten(name, what, UNSAVED_NAME_MAX);
    kprintf("%s is not saved in the %s. Save it, or use \"%s now\".\n", name, w->title, command);
    return 0;
}

/* The last choice may be too fresh to be on the disk. */
static void save_settings(void)
{
    if (settings_file_save() != 0)
        kprintf("The settings were not saved. %s.\n", settings_file_error());
}

/* Before the power may go. No other thread is in the middle of a change then, and the files are on
 * the disks already, but a disk may still have them in its own cache. */
static void stop_disks(void)
{
    int r = vfs_stop();
    if (r != 0)
        kprintf("A disk may not have saved everything: %s.\n", vfs_error_text(r));
}

static void cmd_reboot(const char *args)
{
    if (!may_end("reboot", args))
        return;
    save_settings();
    stop_disks();
    kprintf("Rebooting...\n");
    power_reboot();
}

static void cmd_halt(const char *args)
{
    if (!may_end("halt", args))
        return;
    save_settings();
    stop_disks();
    kprintf("Powering off.\n");
    power_off();                                /* returns only if it did not work */
    kprintf("It is now safe to turn off your computer.\n");
    console_flush();                            /* in GUI mode, show it before halting */
    halt_forever();
}

/* Which thread runs a command. ANY is the shell's own, next to the desktop. MAIN is for those that
 * need what belongs to `main`: windows, theme, screen, mouse, settings. The desktop waits for them,
 * so they must be short. */
enum runs_in { ANY, MAIN };

struct command {
    const char *name;
    const char *help;
    void (*fn)(const char *args);
    enum runs_in where;
};

/* clang-format off */
static const struct command commands[] = {
    { "help",      "list commands",                                         cmd_help,      ANY  },
    { "about",     "what this is and who booted it",                        cmd_about,     MAIN },
    { "clear",     "clear the screen (also Ctrl+L)",                        cmd_clear,     ANY  },
    { "echo",      "print the text after it",                               cmd_echo,      ANY  },
    { "uptime",    "time since boot",                                       cmd_uptime,    ANY  },
    { "mem",       "memory reported by the boot loader",                    cmd_mem,       ANY  },
    { "free",      "used and free memory, and the kernel heap",             cmd_free,      ANY  },
    { "vm",        "paging state and the page map",                         cmd_vm,        ANY  },
    { "heaptest",  "heaptest [n|oom] - stress-test the kernel heap",        cmd_heaptest,  ANY  },
    { "fstest",    "fstest [/disk|n|oom|files|shell] - test or list files", cmd_fstest,    ANY  },
    { "color",     "color <fg> [bg] - set text colors",                     cmd_color,     ANY  },
    { "theme",     "theme light|dark - set the desktop theme",              cmd_theme,     MAIN },
    { "accent",    "accent <name> - set the accent color",                  cmd_accent,    MAIN },
    { "wallpaper", "wallpaper <name> - set the desktop wallpaper",          cmd_wallpaper, MAIN },
    { "clock",     "clock 12|24 - set the clock format",                    cmd_clock,     MAIN },
    { "mouse",     "mouse <1-10> - set the mouse speed",                    cmd_mouse,     MAIN },
    { "widgets",   "open a window with every kind of widget",               cmd_widgets,   MAIN },
    { "sleep",     "sleep <ms> - wait",                                     cmd_sleep,     ANY  },
    { "disks",     "list the disks and their free space",                   cmd_disks,     ANY  },
    { "disktest",  "disktest <disk> [write|check <n>] - test a disk",       disktest,      ANY  },
    { "threads",   "list the kernel's threads",                             cmd_threads,   ANY  },
    { "threadtest", "threadtest [n] - stress-test threads and locks",       cmd_threadtest, ANY  },
    { "usertest",  "usertest [n] - run programs that try things, or n busy ones",
                                                                            cmd_usertest,  ANY  },
    { "crash", "crash [null|low|code|heap|stack|full|lost|lock|call|program] - show a panic",
                                                                            cmd_crash,     ANY  },
    { "reboot",    "reboot [now] - restart the machine, now: lose unsaved text", cmd_reboot, MAIN },
    { "halt",      "halt [now] - power off or stop, now: lose unsaved text", cmd_halt,     MAIN },
};
/* clang-format on */

#define NUM_COMMANDS (sizeof(commands) / sizeof(commands[0]))

static void cmd_help(const char *args)
{
    if (strcmp(args, "files") == 0) {
        files_help();
        return;
    }
    for (unsigned i = 0; i < NUM_COMMANDS; i++)
        kprintf("  %s%s- %s\n", commands[i].name, "           " + strlen(commands[i].name),
                commands[i].help);
    kprintf("For files: ls, cd, pwd, cat, touch, mkdir, rm, cp, mv. 'help files' tells more.\n");
}

/* ---------- line editing ---------- */

struct call {
    const struct command *command;
    const char *args;
};

static void run(void *call)
{
    const struct call *c = call;
    c->command->fn(c->args);
}

static void run_command(const char *name, char *args)
{
    for (unsigned i = 0; i < NUM_COMMANDS; i++) {
        if (strcmp(name, commands[i].name) == 0) {
            struct call c = { &commands[i], args };
            if (commands[i].where == MAIN)
                request_run(run, &c);
            else
                run(&c);
            return;
        }
    }
    if (files_run(name, args) != 0)
        return;
    kprintf("%s: command not found (try 'help')\n", name);
}

static void execute(char *line)
{
    while (*line == ' ')
        line++;
    if (!*line)
        return;

    char *args = line;
    while (*args && *args != ' ')
        args++;
    if (*args) {
        *args++ = '\0';
        while (*args == ' ')
            args++;
    }
    /* trim trailing spaces from the arguments */
    for (size_t n = strlen(args); n > 0 && args[n - 1] == ' '; n--)
        args[n - 1] = '\0';

    shell_command_starts(line);
    run_command(line, args);
    shell_command_ended();
}

static char line[SHELL_LINE_MAX];
static int line_len;

static void handle_key(char c)
{
    if (c == '\n') {
        console_putchar('\n');
        line[line_len] = '\0';
        execute(line);
        line_len = 0;
        kprintf("> ");
        return;
    }
    if (c == '\b') {
        if (line_len > 0) {
            line_len--;
            console_putchar('\b');
        }
        return;
    }
    if (c == 3) {                               /* Ctrl+C: abandon the line */
        kprintf("^C\n> ");
        line_len = 0;
        return;
    }
    if (c == 12) {                              /* Ctrl+L: clear, keep what was typed */
        console_clear();
        line[line_len] = '\0';
        kprintf("> %s", line);
        return;
    }
    if ((unsigned char)c < 32 || (unsigned char)c > 126)
        return;                                 /* other control chars, Esc, tab */
    if (line_len < SHELL_LINE_MAX - 1) {
        line[line_len++] = c;
        console_putchar(c);
    }
}

static void shell_run(void *arg)
{
    (void)arg;
    for (;;)
        handle_key(shell_input_next());
}

static int started;

void shell_start(void)
{
    started = thread_create("shell", shell_run, NULL) != NULL;
}

void shell_greet(const struct multiboot_info *mbi)
{
    boot_info = mbi;
    if (started)
        kprintf("Type 'help' for a list of commands.\n\n> ");
    else
        kprintf("The shell cannot run: out of memory.\n");
}
