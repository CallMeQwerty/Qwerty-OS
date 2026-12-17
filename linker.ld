/* Load the kernel at 1 MiB. The Multiboot header must sit in the first 8 KiB
 * of the file, so it goes first in .text. */
ENTRY(_start)

SECTIONS
{
    . = 1M;

    /* kernel_start and kernel_end bound the whole image, .bss included; the page
     * frame allocator keeps every frame between them reserved. */
    kernel_start = .;

    .text BLOCK(4K) : ALIGN(4K)
    {
        KEEP(*(.multiboot))
        *(.text .text.*)
    }

    .rodata BLOCK(4K) : ALIGN(4K)
    {
        *(.rodata .rodata.*)
    }

    .data BLOCK(4K) : ALIGN(4K)
    {
        *(.data .data.*)
    }

    .bss BLOCK(4K) : ALIGN(4K)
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
