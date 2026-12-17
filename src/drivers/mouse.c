#include "drivers/mouse.h"
#include "arch/x86/idt.h"
#include "arch/x86/io.h"

#include <stdint.h>

/* PS/2 mouse on the controller's second (aux) port, standard 3-byte packets, IRQ 12. */

#define PS2_DATA   0x60
#define PS2_STATUS 0x64
#define PS2_CMD    0x64

#define QUEUE_SIZE 64
static volatile int q_dx[QUEUE_SIZE], q_dy[QUEUE_SIZE], q_btn[QUEUE_SIZE];
static volatile unsigned head, tail;

static uint8_t packet[3];
static int cycle;

static void wait_write(void)
{
    for (int i = 0; i < 100000 && (inb(PS2_STATUS) & 0x02); i++)
        ;
}

static int wait_read(void)
{
    for (int i = 0; i < 100000; i++)
        if (inb(PS2_STATUS) & 0x01)
            return 1;
    return 0;
}

static void mouse_command(uint8_t cmd)
{
    wait_write();
    outb(PS2_CMD, 0xD4);                        /* next data byte goes to the mouse */
    wait_write();
    outb(PS2_DATA, cmd);
    if (wait_read())
        inb(PS2_DATA);                          /* 0xFA acknowledge */
}

static void mouse_irq(struct regs *r)
{
    (void)r;
    if (!(inb(PS2_STATUS) & 0x01))
        return;
    uint8_t b = inb(PS2_DATA);

    if (cycle == 0 && !(b & 0x08))              /* bit 3 is always set in byte 0: resync */
        return;
    packet[cycle++] = b;
    if (cycle < 3)
        return;
    cycle = 0;

    if (packet[0] & 0xC0)                       /* overflow: drop the packet */
        return;

    /* 9-bit two's complement: the sign bits live in byte 0 (bit 4 = X, bit 5 = Y). */
    int dx = (int)packet[1] - ((packet[0] << 4) & 0x100);
    int dy = (int)packet[2] - ((packet[0] << 3) & 0x100);

    unsigned next = (head + 1) % QUEUE_SIZE;
    if (next == tail)
        return;                                 /* queue full */
    q_dx[head]  = dx;
    q_dy[head]  = -dy;                          /* mouse +y is up, screen +y is down */
    q_btn[head] = packet[0] & 0x07;
    head = next;
}

void mouse_init(void)
{
    if (inb(PS2_STATUS) == 0xFF)                /* no PS/2 controller */
        return;

    wait_write();
    outb(PS2_CMD, 0xA8);                        /* enable the aux port */

    wait_write();
    outb(PS2_CMD, 0x20);                        /* read controller config byte */
    uint8_t config = wait_read() ? inb(PS2_DATA) : 0x01;
    config |= 0x02;                             /* IRQ 12 on */
    config &= (uint8_t)~0x20;                   /* aux clock on */
    wait_write();
    outb(PS2_CMD, 0x60);                        /* write config byte */
    wait_write();
    outb(PS2_DATA, config);

    mouse_command(0xF6);                        /* defaults */
    mouse_command(0xF4);                        /* start streaming packets */

    irq_install(12, mouse_irq);
}

int mouse_poll(struct mouse_event *e)
{
    if (head == tail)
        return 0;
    e->dx = q_dx[tail];
    e->dy = q_dy[tail];
    e->buttons = q_btn[tail];
    tail = (tail + 1) % QUEUE_SIZE;
    return 1;
}

int mouse_pending(void)
{
    return head != tail;
}
