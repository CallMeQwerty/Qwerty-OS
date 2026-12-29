/* The kernel is loaded at 1 MiB and runs at KERNEL_OFFSET above that, the same as in
 * kernel/phys.h. Only .boot runs where it is loaded: the Multiboot header, which must sit in the
 * first 8 KiB of the file, and the code that turns paging on. */
ENTRY(_start)

KERNEL_OFFSET = 0xC0000000;

SECTIONS
{
    . = 1M;

    /* kernel_start and kernel_end bound the whole image, .bss included; the page
     * frame allocator keeps every frame between them reserved. */
    kernel_start = . + KERNEL_OFFSET;

    .boot :
    {
        KEEP(*(.multiboot))
        *(.boot)
    }

    . += KERNEL_OFFSET;

    .text BLOCK(4K) : AT(ADDR(.text) - KERNEL_OFFSET) ALIGN(4K)
    {
        *(.text .text.*)
    }

    .rodata BLOCK(4K) : AT(ADDR(.rodata) - KERNEL_OFFSET) ALIGN(4K)
    {
        *(.rodata .rodata.*)
        /* The instructions in kernel/usercopy.c that may fault. */
        . = ALIGN(4);
        __start_may_fault = .;
        KEEP(*(may_fault))
        __stop_may_fault = .;
    }

    /* vmm_init makes everything from kernel_start up to here read-only. */
    . = ALIGN(4K);
    kernel_data = .;

    .data BLOCK(4K) : AT(ADDR(.data) - KERNEL_OFFSET) ALIGN(4K)
    {
        *(.data .data.*)
    }

    .bss BLOCK(4K) : AT(ADDR(.bss) - KERNEL_OFFSET) ALIGN(4K)
    {
        *(COMMON)
        *(.bss .bss.*)
    }

    kernel_end = .;

    /DISCARD/ :
    {
        *(.comment)
        *(.note .note.*)
        *(.eh_frame .eh_frame_hdr)
    }
}

/* Only the first 4 MiB of RAM are mapped in 4 KiB pages, of which one can be left out and some can
 * be read-only. The boot stack comes after the code. */
ASSERT(boot_stack_guard < KERNEL_OFFSET + 4M, "The boot stack is not in the first 4 MiB")
