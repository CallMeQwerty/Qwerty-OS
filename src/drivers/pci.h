#ifndef QWERTY_DRIVERS_PCI_H
#define QWERTY_DRIVERS_PCI_H

#include <stdint.h>

/* PCI configuration space through the legacy I/O ports (configuration mechanism #1). */

/* Register offsets in every function's configuration header. */
#define PCI_ID          0x00            /* vendor ID | device ID << 16 */
#define PCI_HEADER_TYPE 0x0C            /* bits 16-23 of this dword; bit 23: multi-function */
#define PCI_BAR0        0x10            /* base address registers 0-5 follow, 4 bytes apart */

struct pci_address {
    uint8_t bus;
    uint8_t device;                     /* slot on the bus, 0-31 */
    uint8_t function;                   /* 0-7 */
};

/* Reads the aligned dword at offset (the low two bits are ignored). */
uint32_t pci_config_read32(struct pci_address addr, uint8_t offset);
/* Finds the first function with this vendor:device ID, scanning every bus.
 * Returns 1 and fills *out if there is one, 0 otherwise. */
int pci_find_device(uint16_t vendor, uint16_t device, struct pci_address *out);

#endif
