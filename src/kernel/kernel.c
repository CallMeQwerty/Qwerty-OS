#include "arch/x86/cpu.h"
#include "arch/x86/gdt.h"
#include "arch/x86/idt.h"
#include "arch/x86/pic.h"
#include "drivers/keyboard.h"
#include "drivers/mouse.h"
#include "drivers/timer.h"
#include "gui/gui.h"
#include "kernel/console.h"
#include "kernel/memory.h"
#include "kernel/multiboot.h"
#include "kernel/pmm.h"
#include "shell/shell.h"

#include <stdint.h>

void kernel_main(uint32_t magic, const struct multiboot_info *mbi);

void kernel_main(uint32_t magic, const struct multiboot_info *mbi)
{
    console_init();

    if (magic != MULTIBOOT_BOOTLOADER_MAGIC) {
        console_set_color(VGA_WHITE, VGA_RED);
        kprintf("Not loaded by a Multiboot boot loader (magic %08x). Halting.\n", magic);
        halt_forever();
    }

    gdt_init();
    pic_init();                                 /* remap IRQs off the exception vectors */
    idt_init();
    pmm_init(mbi);                              /* before anything allocates a frame */
    const char *pmm_failure = pmm_self_test();  /* needs every frame free: right away */
    if (pmm_failure) {
        /* The allocator's state is unknown now, so nothing can rely on it. */
        console_set_color(VGA_WHITE, VGA_RED);
        kprintf("Page frame allocator self-test failed: %s. Halting.\n", pmm_failure);
        halt_forever();
    }
    timer_init();
    keyboard_init();
    mouse_init();                               /* polls the PS/2 controller: before sti */
    __asm__ volatile ("sti");

    console_set_color(VGA_LIGHT_CYAN, VGA_BLACK);
    kprintf("Qwerty OS %s\n", QWERTY_VERSION);
    console_set_color(VGA_LIGHT_GREY, VGA_BLACK);
    kprintf("GDT, IDT, PIC, timer, keyboard and mouse ready.\n");
    kprintf("%u MiB of usable memory.\n", memory_usable_mib(mbi));
    kprintf("Page frames: %u of %u free, self-test passed.\n", pmm_free_frames(),
            pmm_total_frames());

    gui_run(mbi);                               /* only returns without a display adapter */

    kprintf("No Bochs/QEMU display adapter found, staying in text mode.\n");
    shell_init(mbi);
    for (;;)
        shell_input(console_getchar());
}
