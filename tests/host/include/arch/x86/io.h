#ifndef QWERTY_TESTS_HOST_IO_H
#define QWERTY_TESTS_HOST_IO_H

#include <stdint.h>

/* Takes the place of src/arch/x86/io.h in the host tests: the test has the devices. */

void outb(uint16_t port, uint8_t val);
uint8_t inb(uint16_t port);
void outw(uint16_t port, uint16_t val);
uint16_t inw(uint16_t port);
void insw(uint16_t port, void *dst, uint32_t count);
void outsw(uint16_t port, const void *src, uint32_t count);

#endif
