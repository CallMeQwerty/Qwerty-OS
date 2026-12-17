#include "drivers/serial.h"
#include "arch/x86/io.h"

#include <stdint.h>

#define COM1 0x3F8

void serial_init(void)
{
    outb(COM1 + 1, 0x00);                   /* no serial interrupts, we poll */
    outb(COM1 + 3, 0x80);                   /* DLAB on */
    outb(COM1 + 0, 0x03);                   /* divisor 3 -> 38400 baud */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);                   /* DLAB off, 8 bits, no parity, 1 stop */
    outb(COM1 + 2, 0xC7);                   /* enable + clear FIFOs */
    outb(COM1 + 4, 0x03);                   /* DTR + RTS */
}

static void serial_raw(char c)
{
    /* Bounded wait: if the line never drains, drop the byte instead of hanging. */
    for (int i = 0; i < 100000 && !(inb(COM1 + 5) & 0x20); i++)
        ;
    outb(COM1, (uint8_t)c);
}

void serial_putchar(char c)
{
    if (c == '\n') {
        serial_raw('\r');
        serial_raw('\n');
    } else if (c == '\b') {
        serial_raw('\b');
        serial_raw(' ');
        serial_raw('\b');
    } else {
        serial_raw(c);
    }
}

int serial_read(void)
{
    uint8_t lsr = inb(COM1 + 5);
    if (lsr == 0xFF || !(lsr & 0x01))       /* 0xFF: no UART present */
        return -1;
    return inb(COM1);
}

int serial_getkey(void)
{
    int s = serial_read();
    if (s == '\r')
        return '\n';
    if (s == 0x7F)
        return '\b';                        /* terminals send DEL for backspace */
    return s;
}
