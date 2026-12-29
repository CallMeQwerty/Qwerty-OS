#include "drivers/vga.h"
#include "arch/x86/io.h"
#include "kernel/phys.h"

#include <stdint.h>

void vga_set_cursor(int row, int col)
{
    uint16_t pos = (uint16_t)(row * VGA_TEXT_COLS + col);
    outb(0x3D4, 0x0F);                          /* CRTC cursor location low */
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);                          /* CRTC cursor location high */
    outb(0x3D5, (uint8_t)(pos >> 8));
}

/* In text mode the VGA card keeps the character set in plane 2 of its memory,
 * 32 bytes per glyph (only the first 16 rows are used by the 8x16 font).
 * Temporarily switch the card to flat plane access, copy it, then restore. */
void vga_font_load(uint8_t *dst)
{
    /* outw(index_port, value << 8 | index) writes the index and its data port together. */
    outw(0x3C4, 0x0402);                        /* sequencer map mask: plane 2 */
    outw(0x3C4, 0x0704);                        /* sequencer memory mode: sequential */
    outw(0x3CE, 0x0204);                        /* graphics read map select: plane 2 */
    outw(0x3CE, 0x0005);                        /* graphics mode: odd/even off */
    outw(0x3CE, 0x0406);                        /* misc: map 0xA0000, 64 KiB */

    const volatile uint8_t *src = phys_to_virt(0xA0000);
    for (int c = 0; c < 256; c++)
        for (int row = 0; row < 16; row++)
            dst[c * 16 + row] = src[c * 32 + row];

    outw(0x3C4, 0x0302);                        /* map mask: planes 0 and 1 */
    outw(0x3C4, 0x0304);                        /* memory mode: odd/even */
    outw(0x3CE, 0x0004);                        /* read map select: plane 0 */
    outw(0x3CE, 0x1005);                        /* graphics mode: odd/even on */
    outw(0x3CE, 0x0E06);                        /* misc: map 0xB8000, text */
}
