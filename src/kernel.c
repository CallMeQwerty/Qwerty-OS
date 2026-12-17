#include "console.h"
#include "cpu.h"
#include "drivers.h"
#include "gui.h"
#include "io.h"
#include "multiboot.h"
#include "shell.h"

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
    idt_init();
    timer_init();
    keyboard_init();
    mouse_init();                               /* polls the PS/2 controller: before sti */
    __asm__ volatile ("sti");

    console_set_color(VGA_LIGHT_CYAN, VGA_BLACK);
    kprintf("Qwerty OS %s\n", QWERTY_VERSION);
    console_set_color(VGA_LIGHT_GREY, VGA_BLACK);
    kprintf("GDT, IDT, PIC, timer, keyboard and mouse ready.\n");
    kprintf("%u MiB of usable memory.\n", memory_usable_mib(mbi));

    gui_run(mbi);                               /* only returns without a display adapter */

    kprintf("No Bochs/QEMU display adapter found, staying in text mode.\n");
    shell_init(mbi);
    for (;;)
        shell_input(keyboard_getchar());
}
