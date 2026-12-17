#include "drivers/pci.h"
#include "arch/x86/io.h"

#include <stdint.h>

#define PCI_CONFIG_ADDRESS 0xCF8
#define PCI_CONFIG_DATA    0xCFC

uint32_t pci_config_read32(struct pci_address addr, uint8_t offset)
{
    outl(PCI_CONFIG_ADDRESS, 0x80000000u | (uint32_t)addr.bus << 16 |
         (uint32_t)addr.device << 11 | (uint32_t)addr.function << 8 | (offset & 0xFCu));
    return inl(PCI_CONFIG_DATA);
}

int pci_find_device(uint16_t vendor, uint16_t device, struct pci_address *out)
{
    uint32_t wanted = (uint32_t)device << 16 | vendor;

    /* Brute force over every bus and slot: simple, and fast enough to do once at boot. */
    for (unsigned bus = 0; bus < 256; bus++) {
        for (unsigned dev = 0; dev < 32; dev++) {
            for (unsigned fn = 0; fn < 8; fn++) {
                struct pci_address a = { (uint8_t)bus, (uint8_t)dev, (uint8_t)fn };
                uint32_t id = pci_config_read32(a, PCI_ID);
                if ((id & 0xFFFF) == 0xFFFF) {
                    if (fn == 0)
                        break;                  /* empty slot */
                    continue;
                }
                if (id == wanted) {
                    *out = a;
                    return 1;
                }
                /* Only multi-function devices answer on functions 1-7; others may
                 * mirror function 0 there. */
                if (fn == 0 && !(pci_config_read32(a, PCI_HEADER_TYPE) & 0x00800000u))
                    break;
            }
        }
    }
    return 0;
}
