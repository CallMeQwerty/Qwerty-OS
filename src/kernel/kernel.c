#include "arch/x86/cpu.h"
#include "arch/x86/gdt.h"
#include "arch/x86/idt.h"
#include "arch/x86/pic.h"
#include "drivers/ata.h"
#include "drivers/input.h"
#include "drivers/keyboard.h"
#include "drivers/mouse.h"
#include "drivers/timer.h"
#include "fs/fs_test.h"
#include "fs/initrd.h"
#include "fs/ramfs.h"
#include "fs/storage.h"
#include "fs/vfs.h"
#include "gui/gui.h"
#include "gui/settings_file.h"
#include "kernel/bootinfo.h"
#include "kernel/console.h"
#include "kernel/heap.h"
#include "kernel/memory.h"
#include "kernel/multiboot.h"
#include "kernel/panic.h"
#include "kernel/phys.h"
#include "kernel/pmm.h"
#include "kernel/request.h"
#include "kernel/thread.h"
#include "kernel/vmm.h"
#include "shell/input.h"
#include "shell/shell.h"

#include <stdint.h>

void kernel_main(uint32_t magic, uint32_t info);

/* What `main` does without the desktop: gui_run has the same loop with more in it. */
static __attribute__((noreturn)) void run_text_mode(void)
{
    for (;;) {
        int c;
        while ((c = keyboard_poll()) >= 0)
            shell_input((char)c);
        shell_input_serial();
        request_serve();
        settings_file_update(0);                /* at once: there is no desktop to keep smooth */

        uint32_t flags = irq_save();
        if (!keyboard_pending() && !request_pending())
            input_wait();                       /* a tick at most, to poll the serial port */
        irq_restore(flags);
    }
}

/* boot.asm passes what the boot loader left in the registers. info is the physical address of the
 * Multiboot information. */
void kernel_main(uint32_t magic, uint32_t info)
{
    console_init();

    if (magic != MULTIBOOT_BOOTLOADER_MAGIC) {
        console_set_color(VGA_WHITE, VGA_RED);
        kprintf("Not loaded by a Multiboot boot loader (magic %08x). Halting.\n", magic);
        halt_forever();
    }
    const struct multiboot_info *mbi = phys_to_virt(info);
    bootinfo_save(mbi);                         /* for the System window */

    gdt_init();
    pic_init();                                 /* remap IRQs off the exception vectors */
    idt_init();
    pmm_init(mbi);                              /* before anything allocates a frame */
    const char *pmm_failure = pmm_self_test();  /* needs every frame free: right away */
    if (pmm_failure)                            /* the allocator's state is unknown now */
        panic("Page frame allocator self-test failed\n%s.", pmm_failure);
    vmm_init();                                 /* paging on: maps RAM up to pmm's end */
    const char *vmm_failure = vmm_self_test();
    if (vmm_failure)
        panic("Paging self-test failed\n%s.", vmm_failure);
    heap_init();                                /* in the free window above the RAM map */
    const char *heap_failure = heap_self_test();
    if (heap_failure)
        panic("Kernel heap self-test failed\n%s.", heap_failure);
    thread_init();                              /* this code is the thread "main" from now on */
    const char *fs_failure = fs_self_test();    /* before there is a root to leave traces in */
    if (fs_failure)
        panic("File system self-test failed\n%s.", fs_failure);
    struct filesystem *root = ramfs_create();
    if (!root || vfs_mount("/", root) != 0)
        panic("The root file system could not be mounted");
    timer_init();
    keyboard_init();
    mouse_init();                               /* polls the PS/2 controller: before sti */
    irq_enable();
    ata_init();                                 /* its time limits need the timer: after sti */

    console_set_color(VGA_LIGHT_CYAN, VGA_BLACK);
    kprintf("Qwerty OS %s\n", QWERTY_VERSION);
    console_set_color(VGA_LIGHT_GREY, VGA_BLACK);
    kprintf("GDT, IDT, PIC, paging, timer, keyboard and mouse ready.\n");
    struct memory_usable usable;
    memory_usable(mbi, &usable);
    uint32_t tenths = memory_mib_tenths(usable.below_4g_kib);
    kprintf("%u.%u MiB of usable memory below 4 GiB.\n", tenths / 10, tenths % 10);
    if (usable.above_4g_kib) {
        tenths = memory_mib_tenths(usable.above_4g_kib);
        kprintf("%u.%u MiB above 4 GiB, which the kernel cannot use.\n", tenths / 10, tenths % 10);
    }
    kprintf("Page frames: %u of %u free, self-test passed.\n", pmm_free_frames(),
            pmm_total_frames());
    struct heap_stats heap;
    heap_get_stats(&heap);
    kprintf("Kernel heap at %p, self-test passed.\n", (void *)heap.start);
    shell_start();                              /* before the files take the memory */
    initrd_unpack(mbi, gui_heap_bytes());       /* prints only errors */
    storage_init();                             /* last, so no initial file lands on a disk */
    settings_file_load();                       /* before anything of the desktop shows */

    if (gui_run(mbi) == 0)                      /* returns only if the desktop cannot run */
        kprintf("No Bochs/QEMU display adapter found, staying in text mode.\n");
    else
        kprintf("Display adapter found, but setting up graphics failed (framebuffer\n"
                "mapping, back buffer or mode switch). Staying in text mode.\n");
    shell_greet(mbi);
    settings_file_watch();
    run_text_mode();
}
