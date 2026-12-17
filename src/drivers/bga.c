#include "drivers/bga.h"
#include "arch/x86/io.h"
#include "drivers/pci.h"

#include <stdint.h>

#define BGA_INDEX 0x01CE
#define BGA_DATA  0x01CF

enum {
    BGA_ID, BGA_XRES, BGA_YRES, BGA_BPP, BGA_ENABLE,
    BGA_BANK, BGA_VIRT_WIDTH, BGA_VIRT_HEIGHT, BGA_X_OFFSET, BGA_Y_OFFSET,
};

#define BGA_ENABLED      0x01
#define BGA_LFB_ENABLED  0x40

static void bga_write(uint16_t index, uint16_t value)
{
    outw(BGA_INDEX, index);
    outw(BGA_DATA, value);
}

static uint16_t bga_read(uint16_t index)
{
    outw(BGA_INDEX, index);
    return inw(BGA_DATA);
}

int bga_detect(void)
{
    uint16_t id = bga_read(BGA_ID);
    return id >= 0xB0C2 && id <= 0xB0CF;        /* 0xB0C2+ supports 32 bpp */
}

int bga_set_mode(int width, int height, int bpp)
{
    bga_write(BGA_ENABLE, 0);
    bga_write(BGA_XRES, (uint16_t)width);
    bga_write(BGA_YRES, (uint16_t)height);
    bga_write(BGA_BPP, (uint16_t)bpp);
    bga_write(BGA_ENABLE, BGA_ENABLED | BGA_LFB_ENABLED);

    /* Read the mode back: the adapter may not support it. */
    if (bga_read(BGA_XRES) != width || bga_read(BGA_YRES) != height || bga_read(BGA_BPP) != bpp) {
        bga_write(BGA_ENABLE, 0);
        return 0;
    }
    return 1;
}

int bga_virtual_width(void)
{
    return bga_read(BGA_VIRT_WIDTH);
}

/* The framebuffer address is BAR 0 of the display adapter's PCI function. */
uint32_t bga_framebuffer(void)
{
    struct pci_address a;
    if (pci_find_device(0x1234, 0x1111, &a) ||     /* QEMU/Bochs std VGA */
        pci_find_device(0x80EE, 0xBEEF, &a))       /* VirtualBox VGA */
        return pci_config_read32(a, PCI_BAR0) & 0xFFFFFFF0u;   /* low bits are flags */
    return 0xE0000000u;                             /* Bochs' fixed default */
}
