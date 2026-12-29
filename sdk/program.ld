/* Where the parts of a program go. The code, the constants and the data each start on a page of
 * their own, so that the kernel can keep the program from writing to the first two. */
ENTRY(_start)

SECTIONS
{
    . = 0x00400000;                             /* SYS_PROGRAM_START in qwerty/abi.h */

    .text :
    {
        *(.text .text.*)
    }

    /* Not as a part of the sections: that would do nothing if one of them is empty. */
    . = ALIGN(4K);
    .rodata :
    {
        *(.rodata .rodata.*)
    }

    . = ALIGN(4K);
    .data :
    {
        *(.data .data.*)
    }

    .bss :
    {
        *(COMMON)
        *(.bss .bss.*)
    }

    /* Nobody would run or set these up, and the program would only notice when it runs. */
    .missing :
    {
        KEEP(*(.preinit_array .init_array .init_array.* .ctors .ctors.*))
        KEEP(*(.fini_array .fini_array.* .dtors .dtors.*))
        KEEP(*(.tdata .tdata.* .tbss .tbss.*))
    }
    ASSERT(SIZEOF(.missing) == 0,
           "Constructors, destructors and _Thread_local do not work in Qwerty OS yet")
    /* SYS_PROGRAM_END - SYS_STACK_SIZE, and a page that stays free: a stack that grows too large
     * faults there and does not write into the variables. */
    ASSERT(. <= 0xBFFBE000, "The program is too large: it would reach its stack")

    /DISCARD/ :
    {
        *(.comment)
        *(.note .note.*)
        *(.eh_frame .eh_frame_hdr)
    }
}
