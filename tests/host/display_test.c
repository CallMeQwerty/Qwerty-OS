/* Runs the screen resolution, src/gui/display.c, on the host, with src/gui/gfx.c, the driver
 * src/drivers/bga.c and a simulated adapter and heap. The adapter in QEMU offers every mode and
 * never refuses one. Here it can have less memory, be an older one that does not tell its
 * limits, or refuse a mode, and the heap can run out at any time: the screen must stay as it was.
 * The clock is simulated, too: a mode that nobody keeps goes after 15 seconds.
 *
 * Each test runs in a process of its own, because the modules have no way to start over. */
#define _GNU_SOURCE                             /* memfd_create */
#include "arch/x86/io.h"
#include "drivers/bga.h"
#include "drivers/pci.h"
#include "drivers/timer.h"
#include "gui/display.h"
#include "gui/gfx.h"
#include "kernel/heap.h"
#include "kernel/vmm.h"

#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#define MIB   (1024u * 1024)
#define ALL   DISPLAY_MODES_MAX                 /* what an adapter without limits offers */
#define GUARD 0x5A                              /* fills the video memory */
#define ROOM  (2 * VMM_PAGE_SIZE)               /* what a back buffer may take for its place */
#define TLB   (64 * VMM_PAGE_SIZE)              /* what QEMU's smallest table covers */
#define INTO  0x160                             /* where the kernel's block is in its first page */

#define CHECK(ok, ...)                           \
    do {                                         \
        if (!(ok)) {                             \
            printf("      line %d: ", __LINE__); \
            printf(__VA_ARGS__);                 \
            printf("\n");                        \
            exit(1);                             \
        }                                        \
    } while (0)

/* ---------- the clock ---------- */

static uint32_t ticks;

uint32_t timer_ticks(void)
{
    return ticks;
}

/* ---------- the adapter ---------- */

enum { ID, XRES, YRES, BPP, ENABLE, VIRT_WIDTH = 6, MEMORY = 10, REGISTERS = 16 };
enum { ENABLED = 0x01, GET_CAPS = 0x02 };

static struct {
    uint16_t id;
    int max_w, max_h;
    uint32_t memory;
    int refused_w;                              /* it takes no mode of this width */
    int stays_off;                              /* a mode that does not fit is not turned on, as
                                                 * in VirtualBox; or it gets fewer rows, as in
                                                 * QEMU */
    uint16_t reg[REGISTERS], index;
    uint32_t takes;                             /* ticks for a switch */
    int switches;                               /* how often a mode was turned on */
    int writes;
} adapter;

static uint8_t *video;                          /* adapter.memory bytes, and as many after them */
static int video_file;                          /* the same bytes, to be mapped once more */

static void enable(uint16_t value)
{
    uint16_t *reg = adapter.reg;
    int on = (value & ENABLED) && !(reg[ENABLE] & ENABLED);
    reg[ENABLE] = value;
    if (!on)
        return;
    if (reg[XRES] > adapter.max_w)
        reg[XRES] = (uint16_t)adapter.max_w;
    if (reg[YRES] > adapter.max_h)
        reg[YRES] = (uint16_t)adapter.max_h;
    if (reg[XRES] == adapter.refused_w)
        reg[XRES] = 640;
    uint32_t row = reg[XRES] * 4u;
    if (row * reg[YRES] > adapter.memory) {
        if (adapter.stays_off) {
            reg[ENABLE] = 0;
            return;
        }
        reg[YRES] = (uint16_t)(adapter.memory / row);
    }
    reg[VIRT_WIDTH] = reg[XRES];
    memset(video, 0, adapter.memory);
    ticks += adapter.takes;
    adapter.switches++;
}

void outw(uint16_t port, uint16_t value)
{
    if (port == 0x01CE) {
        adapter.index = value;
        return;
    }
    CHECK(port == 0x01CF && adapter.index < REGISTERS, "a write to port %#x", port);
    adapter.writes++;
    if (adapter.index == ENABLE)
        enable(value);
    else if (adapter.index == XRES || adapter.index == YRES || adapter.index == BPP)
        adapter.reg[adapter.index] = value;
}

uint16_t inw(uint16_t port)
{
    CHECK(port == 0x01CF && adapter.index < REGISTERS, "a read from port %#x", port);
    int caps = adapter.id >= 0xB0C3 && (adapter.reg[ENABLE] & GET_CAPS);
    switch (adapter.index) {
    case ID:     return adapter.id;
    case XRES:   return caps ? (uint16_t)adapter.max_w : adapter.reg[XRES];
    case YRES:   return caps ? (uint16_t)adapter.max_h : adapter.reg[YRES];
    case MEMORY: return adapter.id >= 0xB0C5 ? (uint16_t)(adapter.memory >> 16) : 1;
    default:     return adapter.reg[adapter.index];
    }
}

uint32_t pci_config_read32(struct pci_address a, uint8_t offset)
{
    (void)a;
    (void)offset;
    return 0xFD000008u;
}

int pci_find_device(uint16_t vendor, uint16_t device, struct pci_address *out)
{
    *out = (struct pci_address){ 0, 2, 0 };
    return vendor == 0x1234 && device == 0x1111;
}

/* ---------- the memory ----------
 *
 * malloc gives a large block a page of its own. The kernel's heap has other blocks and a header
 * before it, so here a block begins INTO bytes after malloc's. */

static int blocks;                              /* in use */
static size_t bytes, room = SIZE_MAX;           /* in use, and how many there are */
static int cannot_shrink, cannot_map;
static void *newest;                            /* the block that the heap handed out last */

void *kmalloc(size_t size)
{
    uint8_t *p = size > room - bytes ? NULL : malloc(size + INTO);
    if (!p)
        return NULL;
    p += INTO;
    memset(p, 0xEE, size);
    blocks++;
    bytes += size;
    newest = p;
    return p;
}

void kfree(void *p)
{
    if (p) {
        blocks--;
        p = (uint8_t *)p - INTO;
        bytes -= malloc_usable_size(p) - INTO;  /* what was asked for, with ASan */
    }
    free(p);
}

void *krealloc(void *p, size_t size)
{
    CHECK(p, "krealloc gets no block");
    p = (uint8_t *)p - INTO;
    size_t old = malloc_usable_size(p) - INTO;
    CHECK(size > 0 && size <= old, "krealloc makes %zu bytes of %zu", size, old);
    if (cannot_shrink)
        return NULL;
    bytes -= old - size;
    uint8_t *q = realloc(p, size + INTO);
    CHECK(q, "no memory for the test");
    return newest = q + INTO;
}

/* Whenever more of the framebuffer is needed than before, it gets a new address, as in a kernel
 * that has mapped another device after it. With map_page it gets one each time, that many pages
 * after a multiple of 256 KiB. */
static uint8_t *mapped;
static int map_page = -1;

uintptr_t vmm_map_device(uint32_t phys, uint32_t size)
{
    static uint32_t mapped_size;
    CHECK(phys == 0xFD000000u, "the framebuffer is mapped at %#x", phys);
    CHECK(size <= 2 * adapter.memory, "%u bytes of video memory are mapped", size);
    if (cannot_map)
        return 0;
    if (map_page >= 0) {
        uint8_t *area = mmap(NULL, size + 2 * TLB, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        CHECK(area != MAP_FAILED, "no memory for the test");
        area += (TLB - (uintptr_t)area % TLB) % TLB + (uint32_t)map_page * VMM_PAGE_SIZE;
        mapped = mmap(area, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, video_file, 0);
        CHECK(mapped != MAP_FAILED, "no memory for the test");
    } else if (size > mapped_size) {
        mapped = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, video_file, 0);
        CHECK(mapped != MAP_FAILED, "no memory for the test");
        mapped_size = size;
    }
    return (uintptr_t)mapped;
}

/* ---------- the screen ---------- */

static int calls;                               /* of the listener */

static void count_call(void)
{
    calls++;
}

static void plug_in(uint16_t id, int max_w, int max_h, uint32_t memory)
{
    adapter.id = id;
    adapter.max_w = max_w;
    adapter.max_h = max_h;
    adapter.memory = memory;
    video_file = memfd_create("video", 0);
    CHECK(video_file >= 0 && ftruncate(video_file, 2 * memory) == 0, "no memory for the test");
    video = mmap(NULL, 2 * memory, PROT_READ | PROT_WRITE, MAP_SHARED, video_file, 0);
    CHECK(video != MAP_FAILED, "no memory for the test");
    memset(video, GUARD, 2 * memory);
    CHECK(display_add_listener(count_call) == 0, "no room for a listener");
}

/* The usual adapter, in its default mode. */
static void start(void)
{
    plug_in(0xB0C5, 16000, 12000, 16 * MIB);
    CHECK(display_start(), "the display did not start");
}

static int in_list(int w, int h)
{
    int found = 0;
    for (int i = 0; i < display_mode_count(); i++)
        found += display_mode_at(i).w == w && display_mode_at(i).h == h;
    return found;
}

static void choose(int w, int h)
{
    display_choose((struct display_mode){ w, h });
}

static uint32_t pixel(int x, int y)
{
    uint32_t p;
    memcpy(&p, video + ((uint32_t)y * adapter.reg[VIRT_WIDTH] + (uint32_t)x) * 4, 4);
    return p;
}

/* Paints the whole screen in color, with its last pixel in another, and shows it. */
static void paint(uint32_t color)
{
    int w = gfx_width(), h = gfx_height();
    gfx_fill(0, 0, w, h, color);
    gfx_fill(w - 1, h - 1, 1, 1, ~color);
    gfx_present(rect_make(0, 0, w, h));
}

static void check_painted(uint32_t color)
{
    int w = gfx_width(), h = gfx_height();
    CHECK(pixel(0, 0) == color && pixel(w - 1, 0) == color && pixel(0, h - 1) == color,
          "the screen does not show what was painted");
    CHECK(pixel(w - 1, h - 1) == ~color, "the last pixel is not in its place");
    for (uint32_t i = adapter.memory; i < 2 * adapter.memory; i++)
        CHECK(video[i] == GUARD, "byte %u of the video memory was written", i);
}

/* The adapter, gfx and the list agree on the mode, and there is one back buffer. */
static void check_mode(int w, int h)
{
    CHECK(adapter.reg[ENABLE] & ENABLED, "the adapter is in text mode");
    CHECK(adapter.reg[XRES] == w && adapter.reg[YRES] == h && adapter.reg[BPP] == 32,
          "the adapter shows %dx%dx%d, not %dx%d", adapter.reg[XRES], adapter.reg[YRES],
          adapter.reg[BPP], w, h);
    CHECK(gfx_width() == w && gfx_height() == h, "gfx has %dx%d", gfx_width(), gfx_height());
    int i = display_current();
    CHECK(i >= 0 && display_mode_at(i).w == w && display_mode_at(i).h == h,
          "the current mode is number %d", i);
    CHECK(blocks == 1, "%d blocks are in use", blocks);
    size_t pixels = (size_t)w * (size_t)h * 4;
    CHECK(cannot_shrink || (bytes >= pixels && bytes <= pixels + ROOM), "%zu bytes are in use",
          bytes);
}

/* No pixel's page in the back buffer has the number of its page on the screen in the lowest 6
 * bits. gfx tells nobody where the back buffer is: its first pixel gets a color of its own. */
static void check_apart(void)
{
    gfx_fill(0, 0, gfx_width(), 1, 0);
    gfx_fill(0, 0, 1, 1, 0x5EA4C8);
    uint32_t *back = newest;
    while ((uint8_t *)back < (uint8_t *)newest + ROOM && *back != 0x5EA4C8)
        back++;
    CHECK(*back == 0x5EA4C8, "the back buffer starts more than %u bytes into its block", ROOM);
    for (uint32_t at = 0; at < VMM_PAGE_SIZE; at += 4)
        CHECK((((uintptr_t)back + at) / VMM_PAGE_SIZE -
               ((uintptr_t)mapped + at) / VMM_PAGE_SIZE) % 64 != 0,
              "%dx%d: QEMU finds the back buffer at %p and the screen at %p in the same entry",
              gfx_width(), gfx_height(), (void *)back, (void *)mapped);
    gfx_fill(0, 0, 1, 1, 0);                    /* the next one can start later in the same block */
}

static void check_error(const char *want)
{
    const char *error = display_error();
    CHECK(want ? error && strcmp(error, want) == 0 : !error, "the error is '%s'",
          error ? error : "none");
}

/* The mode to go back to, and for how many seconds the one on the screen is still on trial. */
static void check_trial(int kept_w, int kept_h, int seconds)
{
    struct display_mode kept = display_kept();
    CHECK(kept.w == kept_w && kept.h == kept_h, "%dx%d is kept, not %dx%d", kept.w, kept.h, kept_w,
          kept_h);
    CHECK(display_seconds_left() == seconds, "%d seconds are left, not %d", display_seconds_left(),
          seconds);
}

/* The event loop for n ticks. */
static void run(uint32_t n)
{
    for (; n > 0; n--) {
        ticks++;
        display_update();
    }
}

/* ---------- the tests ---------- */

static void test_all_modes(void)
{
    start();
    CHECK(display_mode_count() == ALL, "%d modes", display_mode_count());
    for (int i = 1; i < ALL; i++) {
        struct display_mode a = display_mode_at(i - 1), b = display_mode_at(i);
        CHECK(a.w < b.w || (a.w == b.w && a.h < b.h), "%dx%d comes before %dx%d", a.w, a.h, b.w,
              b.h);
    }
    CHECK(in_list(800, 600) && in_list(1024, 768) && in_list(1920, 1080), "a mode is missing");
    check_mode(1024, 768);
    check_error(NULL);
    check_trial(1024, 768, 0);                  /* the desktop starts without a question */
    CHECK(adapter.switches == 1, "%d switches", adapter.switches);
}

static void test_little_memory(void)
{
    plug_in(0xB0C5, 16000, 12000, 4 * MIB);
    CHECK(display_start(), "the display did not start");
    CHECK(display_mode_count() == 6, "%d modes", display_mode_count());
    CHECK(in_list(1360, 768) && !in_list(1280, 1024) && !in_list(1920, 1080), "the wrong modes");
    for (int i = 0; i < display_mode_count(); i++) {
        struct display_mode m = display_mode_at(i);
        choose(m.w, m.h);
        display_update();
        check_error(NULL);
        check_mode(m.w, m.h);
    }
}

static void test_small_limits(void)
{
    plug_in(0xB0C5, 1280, 800, 16 * MIB);
    CHECK(display_start(), "the display did not start");
    CHECK(display_mode_count() == 4, "%d modes", display_mode_count());
    CHECK(in_list(1280, 800) && !in_list(1152, 864) && !in_list(1360, 768), "the wrong modes");
}

/* VirtualBox has no register for the memory, but answers with 1 there. */
static void test_unknown_memory(void)
{
    plug_in(0xB0C4, 16384, 16384, 4 * MIB);
    adapter.stays_off = 1;
    CHECK(display_start(), "the display did not start");
    CHECK(display_mode_count() == ALL, "%d modes", display_mode_count());
    check_mode(1024, 768);
}

/* The oldest adapter answers with the size in its registers, here one that the firmware left. */
static void test_unknown_limits(void)
{
    plug_in(0xB0C2, 1024, 768, 4 * MIB);
    adapter.reg[XRES] = 640;
    adapter.reg[YRES] = 480;
    CHECK(display_start(), "the display did not start");
    CHECK(display_mode_count() == ALL, "%d modes", display_mode_count());
    check_mode(1024, 768);
}

/* The adapter has less memory than 1920x1080 takes, but does not tell. */
static void check_refused(void)
{
    CHECK(display_start(), "the display did not start");
    paint(0x123456);
    choose(1920, 1080);
    display_update();
    check_error("The display does not support 1920x1080.");
    check_mode(1024, 768);
    check_trial(1024, 768, 0);                  /* there is nothing to keep */
    check_painted(0x123456);
    CHECK(calls == 1, "%d calls of the listener", calls);

    choose(800, 600);                           /* and it goes on */
    display_update();
    check_error(NULL);
    check_mode(800, 600);
    paint(0x654321);
    check_painted(0x654321);
}

static void test_refused_stays_off(void)
{
    plug_in(0xB0C4, 16384, 16384, 4 * MIB);
    adapter.stays_off = 1;
    check_refused();
}

static void test_refused_fewer_rows(void)
{
    plug_in(0xB0C4, 16384, 16384, 4 * MIB);
    check_refused();
}

static void test_no_adapter(void)
{
    plug_in(0xFFFF, 0, 0, 4 * MIB);
    CHECK(!display_start(), "the display started");
    CHECK(display_current() == -1 && display_mode_count() == 0, "there is a mode");
    check_trial(0, 0, 0);
}

/* What a file with the settings does. */
static void test_chosen_before_start(void)
{
    plug_in(0xB0C5, 16000, 12000, 16 * MIB);
    choose(1280, 720);
    CHECK(display_start(), "the display did not start");
    check_mode(1280, 720);
    CHECK(adapter.switches == 1, "%d switches", adapter.switches);
    check_trial(1280, 720, 0);
    display_update();                           /* nothing is left to do */
    CHECK(adapter.switches == 1 && calls == 0, "the switch came twice");
}

static void test_chosen_not_offered(void)
{
    plug_in(0xB0C5, 16000, 12000, 4 * MIB);
    choose(1920, 1080);
    CHECK(display_start(), "the display did not start");
    check_mode(1024, 768);
    check_trial(1024, 768, 0);
    check_error(NULL);
}

/* The adapter would show 640x480, but the list does not have it. */
static void test_chosen_nonsense(void)
{
    static const int sizes[][2] = { { -5, 0x7FFFFFFF }, { 0, 0 }, { 640, 480 }, { 768, 1024 } };
    plug_in(0xB0C5, 16000, 12000, 16 * MIB);
    choose(640, 480);
    CHECK(display_start(), "the display did not start");
    check_mode(1024, 768);
    for (int i = 0; i < (int)(sizeof(sizes) / sizeof(sizes[0])); i++) {
        choose(sizes[i][0], sizes[i][1]);
        display_update();
        check_mode(1024, 768);
        CHECK(display_error(), "%dx%d has no error", sizes[i][0], sizes[i][1]);
    }
}

static void test_no_memory_at_start(void)
{
    plug_in(0xB0C5, 16000, 12000, 16 * MIB);
    room = 0;
    CHECK(!display_start(), "the display started");
    CHECK(!(adapter.reg[ENABLE] & ENABLED), "the adapter is not in text mode");
    CHECK(display_current() == -1 && gfx_width() == 0 && blocks == 0, "something is left");
}

static void fail_to_1920(void)
{
    paint(0xABCDEF);
    int writes = adapter.writes;
    choose(1920, 1080);
    display_update();
    check_error("Not enough memory for 1920x1080.");
    check_mode(1024, 768);
    check_painted(0xABCDEF);
    CHECK(adapter.writes == writes, "the adapter was touched");
    CHECK(calls == 1, "%d calls of the listener", calls);
}

/* The desktop then stays in text mode, with the memory as it was. */
static void test_no_mapping_at_start(void)
{
    plug_in(0xB0C5, 16000, 12000, 16 * MIB);
    cannot_map = 1;
    CHECK(!display_start(), "the display started");
    CHECK(gfx_width() == 0 && adapter.switches == 0, "the adapter was switched");
    CHECK(blocks == 0, "%d blocks are in use", blocks);
}

static void test_no_memory(void)
{
    start();
    room = bytes;
    fail_to_1920();
    room = SIZE_MAX;
    choose(1920, 1080);
    display_update();
    check_error(NULL);
    check_mode(1920, 1080);
}

/* Enough for the picture, but not for a choice of its place. */
static void test_no_room_for_a_place(void)
{
    plug_in(0xB0C5, 16000, 12000, 16 * MIB);
    room = 1024 * 768 * 4;
    CHECK(display_start(), "the display did not start");
    check_mode(1024, 768);
    paint(0x123456);
    check_painted(0x123456);
    room = bytes + 1920 * 1080 * 4;
    choose(1920, 1080);
    display_update();
    check_error(NULL);
    check_mode(1920, 1080);
    CHECK(bytes == 1920 * 1080 * 4, "%zu bytes are in use", bytes);
    paint(0x654321);
    check_painted(0x654321);
}

/* Wherever the screen is mapped, and in every resolution. With no memory for a second back buffer,
 * the way down has to find a new place in the old one. */
static void test_apart(void)
{
    start();
    for (map_page = 0; map_page < 64; map_page++) {
        room = SIZE_MAX;
        for (int i = ALL - 1; i >= 0; i--) {
            struct display_mode m = display_mode_at(i);
            if (m.w * m.h > gfx_width() * gfx_height())
                room = SIZE_MAX;
            choose(m.w, m.h);
            display_update();
            check_error(NULL);
            check_mode(m.w, m.h);
            check_apart();
            room = bytes;
        }
    }
}

static void test_no_mapping(void)
{
    start();
    cannot_map = 1;
    fail_to_1920();
    room = bytes;                               /* and a smaller one, for the same buffer */
    choose(800, 600);
    display_update();
    check_error("Not enough memory for 800x600.");
    check_mode(1024, 768);
    check_painted(0xABCDEF);
}

/* A desktop that starts in 1920x1080 and has no memory for a second back buffer, or for a small
 * one only: every mode that is not larger can be reached, one after the other and at once. The
 * adapter refuses the first of them, and the picture before stays. */
static void check_way_down(size_t more)
{
    plug_in(0xB0C5, 16000, 12000, 16 * MIB);
    choose(1920, 1080);
    CHECK(display_start(), "the display did not start");
    check_mode(1920, 1080);
    room = bytes + more;
    paint(0x123456);
    adapter.refused_w = 1680;
    choose(1680, 1050);
    display_update();
    check_error("The display does not support 1680x1050.");
    check_mode(1920, 1080);
    check_painted(0x123456);
    adapter.refused_w = 0;
    for (int i = ALL - 2; i >= 0; i--) {
        struct display_mode m = display_mode_at(i);
        if (m.w * m.h > gfx_width() * gfx_height())
            continue;                           /* 1280x1024 after 1360x768 */
        choose(m.w, m.h);
        display_update();
        check_error(NULL);
        check_mode(m.w, m.h);
        paint(0x123456u + (uint32_t)m.w);
        check_painted(0x123456u + (uint32_t)m.w);
    }
    check_mode(800, 600);
    choose(1920, 1080);                         /* what was given back is there again */
    room += (size_t)800 * 600 * 4;
    display_update();
    check_error(NULL);
    check_mode(1920, 1080);
    room = bytes;
    choose(800, 600);
    display_update();
    check_error(NULL);
    check_mode(800, 600);
    room = bytes;                               /* the buffer has no room for more now */
    choose(1024, 768);
    display_update();
    check_error("Not enough memory for 1024x768.");
    check_mode(800, 600);
}

static void test_way_down(void)
{
    check_way_down(0);
}

static void test_way_down_some_room(void)
{
    check_way_down(2 * MIB);
}

/* The heap keeps the buffer as it is if it cannot make it smaller. */
static void test_cannot_shrink(void)
{
    start();
    room = bytes;
    cannot_shrink = 1;
    choose(800, 600);
    display_update();
    check_error(NULL);
    check_mode(800, 600);
    paint(0xFEDCBA);
    check_painted(0xFEDCBA);
}

/* The error goes when the user chooses the mode that is on, and nothing is switched. */
static void test_error_goes(void)
{
    start();
    room = bytes;
    fail_to_1920();
    choose(1024, 768);
    display_update();
    check_error(NULL);
    CHECK(calls == 2 && adapter.switches == 1, "%d calls, %d switches", calls, adapter.switches);
    choose(1920, 1080);
    display_update();
    check_error("Not enough memory for 1920x1080.");
    display_clear_error();
    check_error(NULL);
    CHECK(calls == 3, "clearing the error called the listener");
}

static void test_last_choice_counts(void)
{
    start();
    choose(1280, 720);
    choose(1600, 900);
    choose(800, 600);
    check_mode(1024, 768);                      /* until the event is over */
    display_update();
    check_mode(800, 600);
    CHECK(adapter.switches == 2 && calls == 1, "%d switches", adapter.switches);
}

/* A pointer in the corner of a large screen is in the corner of a small one. */
static void test_pointer(void)
{
    start();
    choose(1920, 1080);
    display_update();
    gfx_set_cursor_colors(0x111111, 0x222222);
    paint(0x777777);
    gfx_cursor_move(1919, 1079);
    CHECK(pixel(1919, 1079) == 0x111111, "there is no pointer");
    choose(800, 600);
    display_update();
    gfx_fill(0, 0, 800, 600, 0x777777);
    gfx_present(rect_make(0, 0, 800, 600));
    CHECK(pixel(799, 599) == 0x111111, "the pointer is not in the corner");
    CHECK(pixel(798, 599) == 0x777777 && pixel(799, 598) == 0x777777, "it is somewhere else");
    gfx_cursor_move(400, 300);
    CHECK(pixel(799, 599) == 0x777777, "the pointer left something behind");
}

static void test_hundred_switches(void)
{
    start();
    for (int i = 1; i <= 100; i++) {
        struct display_mode m = display_mode_at(i * 7 % ALL);   /* larger and smaller ones */
        choose(m.w, m.h);
        display_update();
        check_error(NULL);
        check_mode(m.w, m.h);
        paint(0x10101u * (uint32_t)i);
        check_painted(0x10101u * (uint32_t)i);
        CHECK(calls == i, "%d calls of the listener after %d switches", calls, i);
    }
}

/* ---------- the tests of a mode on trial ---------- */

/* Chooses a mode that works. 1024x768 is the one to go back to. */
static void try_mode(int w, int h)
{
    choose(w, h);
    display_update();
    check_error(NULL);
    check_mode(w, h);
    check_trial(1024, 768, DISPLAY_TRIAL_SECONDS);
}

static void test_keep(void)
{
    start();
    try_mode(1280, 720);
    run(5 * TIMER_HZ);
    check_trial(1024, 768, 10);
    display_keep();
    check_trial(1280, 720, 0);
    CHECK(calls == 1, "%d calls of the listener", calls);
    run(60 * TIMER_HZ);
    display_go_back();                          /* nothing is on trial any more */
    display_keep();
    display_update();
    check_mode(1280, 720);
    CHECK(adapter.switches == 2 && calls == 1, "%d switches", adapter.switches);

    choose(800, 600);                           /* the next one goes back to the one just kept */
    display_update();
    check_trial(1280, 720, DISPLAY_TRIAL_SECONDS);
    display_go_back();
    display_update();
    check_mode(1280, 720);
    check_trial(1280, 720, 0);
}

static void test_go_back(void)
{
    start();
    try_mode(1280, 720);
    display_go_back();
    check_mode(1280, 720);                      /* until the event is over */
    display_update();
    check_error(NULL);
    check_mode(1024, 768);
    check_trial(1024, 768, 0);
    CHECK(calls == 2, "%d calls of the listener", calls);
    run(60 * TIMER_HZ);
    CHECK(adapter.switches == 3 && calls == 2, "%d switches", adapter.switches);
}

/* Nobody answers. The 15 seconds begin when the picture is there, which takes 3 here, and the tick
 * counter starts over in the middle of them. */
static void test_no_answer(void)
{
    start();
    ticks = UINT32_MAX - 10 * TIMER_HZ;
    adapter.takes = 3 * TIMER_HZ;
    try_mode(1920, 1080);
    CHECK(ticks > UINT32_MAX - 8 * TIMER_HZ, "the switch took no time");
    adapter.takes = 0;
    for (int left = DISPLAY_TRIAL_SECONDS; left > 0; left--) {
        for (int i = 0; i < TIMER_HZ; i++) {
            check_mode(1920, 1080);
            check_trial(1024, 768, left);
            run(1);
        }
    }
    CHECK(ticks < 8 * TIMER_HZ, "the counter did not start over");
    check_error(NULL);
    check_mode(1024, 768);
    check_trial(1024, 768, 0);
    run(60 * TIMER_HZ);
    CHECK(adapter.switches == 3 && calls == 2, "%d switches, %d calls", adapter.switches, calls);
}

/* An event that takes a minute: the question is still open, and then its time is over. */
static void test_late(void)
{
    start();
    try_mode(1920, 1080);
    ticks += 60 * TIMER_HZ;
    check_trial(1024, 768, 1);
    display_update();
    check_mode(1024, 768);
    check_trial(1024, 768, 0);
}

/* Each choice gets the whole time. The way back is to the one that was kept, not to the one
 * before. */
static void test_another_choice(void)
{
    start();
    try_mode(1280, 720);
    run(10 * TIMER_HZ);
    try_mode(800, 600);
    run(15 * TIMER_HZ - 1);
    check_mode(800, 600);
    check_trial(1024, 768, 1);
    run(1);
    check_mode(1024, 768);
    check_trial(1024, 768, 0);

    try_mode(1280, 720);                        /* choosing the old one is an answer */
    choose(1024, 768);
    display_update();
    check_mode(1024, 768);
    check_trial(1024, 768, 0);

    try_mode(1280, 720);                        /* chosen in the moment when the time is over */
    run(15 * TIMER_HZ - 1);
    ticks++;
    choose(800, 600);
    display_update();
    check_mode(800, 600);
    check_trial(1024, 768, DISPLAY_TRIAL_SECONDS);
}

/* The one on trial stays there for the rest of its time. */
static void test_another_choice_fails(void)
{
    start();
    try_mode(1280, 720);
    run(10 * TIMER_HZ);
    adapter.refused_w = 1920;
    choose(1920, 1080);
    display_update();
    check_error("The display does not support 1920x1080.");
    check_mode(1280, 720);
    check_trial(1024, 768, 5);
    run(5 * TIMER_HZ - 1);
    check_mode(1280, 720);
    run(1);
    check_error(NULL);
    check_mode(1024, 768);
    check_trial(1024, 768, 0);
}

/* It is over, with the reason, and does not start again by itself. */
static void check_no_way_back(const char *why)
{
    check_error(why);
    check_mode(800, 600);
    check_trial(1024, 768, 0);
    CHECK(calls == 2, "%d calls of the listener", calls);
    int writes = adapter.writes;
    run(60 * TIMER_HZ);
    display_go_back();
    display_update();
    check_error(why);
    CHECK(adapter.writes == writes && calls == 2, "it tries again");
    adapter.refused_w = 0;
    room = SIZE_MAX;
    try_mode(800, 600);                         /* the one on the screen: it can be kept now */
    display_keep();
    check_trial(800, 600, 0);
}

static void test_no_way_back_time(void)
{
    start();
    try_mode(800, 600);
    adapter.refused_w = 1024;
    run(15 * TIMER_HZ);
    check_no_way_back("The display does not support 1024x768.");
}

static void test_no_way_back_answer(void)
{
    start();
    try_mode(800, 600);
    room = bytes;
    display_go_back();
    display_update();
    check_no_way_back("Not enough memory for 1024x768.");
}

/* Two answers in one event, before anything is switched. */
static void test_answer_before_switch(void)
{
    start();
    choose(800, 600);
    display_go_back();
    display_update();
    check_mode(1024, 768);
    check_trial(1024, 768, 0);
    CHECK(adapter.switches == 1, "%d switches", adapter.switches);

    try_mode(800, 600);
    choose(1280, 720);
    display_keep();                             /* 800x600, or 1280x720, which nobody saw? */
    check_trial(1024, 768, 15);
    display_update();
    check_mode(1280, 720);
    check_trial(1024, 768, 15);
    display_go_back();
    display_keep();                             /* too late */
    display_update();
    check_mode(1024, 768);
    check_trial(1024, 768, 0);
}

static const struct {
    const char *name;
    void (*run)(void);
} tests[] = {
    { "an adapter without limits offers every mode", test_all_modes },
    { "little video memory: fewer modes", test_little_memory },
    { "a small largest mode: fewer modes", test_small_limits },
    { "an adapter that does not tell its memory", test_unknown_memory },
    { "an adapter that does not tell its largest mode", test_unknown_limits },
    { "a refused mode, and the adapter stays off", test_refused_stays_off },
    { "a refused mode, and the adapter shows fewer rows", test_refused_fewer_rows },
    { "no adapter", test_no_adapter },
    { "a mode chosen before the start", test_chosen_before_start },
    { "a mode chosen before the start that is not offered", test_chosen_not_offered },
    { "sizes that are not in the list", test_chosen_nonsense },
    { "no memory at the start", test_no_memory_at_start },
    { "no room to map the screen at the start", test_no_mapping_at_start },
    { "no memory for a back buffer", test_no_memory },
    { "memory for a back buffer, but not for the choice of its place", test_no_room_for_a_place },
    { "the back buffer and the screen in QEMU's table", test_apart },
    { "from 1920x1080 down without memory for a second back buffer", test_way_down },
    { "the same with memory for a small one", test_way_down_some_room },
    { "a back buffer that cannot be made smaller", test_cannot_shrink },
    { "no room to map the screen", test_no_mapping },
    { "choosing the mode that is on clears the error", test_error_goes },
    { "the last choice in an event counts", test_last_choice_counts },
    { "the pointer moves onto a smaller screen", test_pointer },
    { "100 switches", test_hundred_switches },
    { "a new mode is kept", test_keep },
    { "going back from a new mode", test_go_back },
    { "no answer: it goes back after 15 seconds", test_no_answer },
    { "no answer, and an event that takes a minute", test_late },
    { "another choice while a mode is on trial", test_another_choice },
    { "another choice that fails", test_another_choice_fails },
    { "no way back when the time is over", test_no_way_back_time },
    { "no way back when the user wants it", test_no_way_back_answer },
    { "an answer before the switch", test_answer_before_switch },
};

int main(void)
{
    int failed = 0;
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        fflush(stdout);
        pid_t child = fork();
        if (child == 0) {
            tests[i].run();
            fflush(stdout);
            _exit(0);
        }
        int status = 1;
        waitpid(child, &status, 0);
        printf("%s  %s\n", status == 0 ? "ok  " : "FAIL", tests[i].name);
        failed += status != 0;
    }
    if (failed)
        printf("display_test: %d of the tests failed\n", failed);
    return failed != 0;
}
