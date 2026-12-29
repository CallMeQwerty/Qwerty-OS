#include "drivers/mouse.h"
#include "arch/x86/idt.h"
#include "arch/x86/io.h"
#include "drivers/input.h"
#include "drivers/timer.h"
#include "lib/listeners.h"

#include <stdint.h>

/* PS/2 mouse on the controller's second (aux) port, standard 3-byte packets, IRQ 12. */

#define PS2_DATA   0x60
#define PS2_STATUS 0x64
#define PS2_CMD    0x64

#define QUEUE_SIZE 64
static volatile int q_dx[QUEUE_SIZE], q_dy[QUEUE_SIZE], q_btn[QUEUE_SIZE];
static volatile uint32_t q_tick[QUEUE_SIZE];
static volatile unsigned head, tail;

/* The pointer speed and what scaling left over. mouse_poll and mouse_set_speed use them,
 * both from the main loop; the IRQ handler never does. */
static int speed = MOUSE_SPEED_DEFAULT;
static int rest_x, rest_y;
static struct listeners listeners;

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
    q_tick[head] = timer_ticks();
    head = next;
    input_arrived();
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

/* Scales a movement of d counts by the speed. *rest keeps what was left over, in units of
 * 1 / MOUSE_SPEED_DEFAULT pixel, with the sign of its direction: the division truncates
 * toward zero, so both directions carry the same. At the default speed nothing is left. */
static int scale(int d, int *rest)
{
    int v = d * speed + *rest;
    *rest = v % MOUSE_SPEED_DEFAULT;
    return v / MOUSE_SPEED_DEFAULT;
}

int mouse_poll(struct mouse_event *e)
{
    if (head == tail)
        return 0;
    e->dx = scale(q_dx[tail], &rest_x);
    e->dy = scale(q_dy[tail], &rest_y);
    e->buttons = q_btn[tail];
    e->tick = q_tick[tail];
    tail = (tail + 1) % QUEUE_SIZE;
    return 1;
}

int mouse_get_speed(void)
{
    return speed;
}

void mouse_set_speed(int s)
{
    if (s < MOUSE_SPEED_MIN)
        s = MOUSE_SPEED_MIN;
    if (s > MOUSE_SPEED_MAX)
        s = MOUSE_SPEED_MAX;
    speed = s;
    rest_x = rest_y = 0;
    listeners_call(&listeners);
}

int mouse_add_listener(void (*fn)(void))
{
    return listeners_add(&listeners, fn);
}

void mouse_remove_listener(void (*fn)(void))
{
    listeners_remove(&listeners, fn);
}

int mouse_pending(void)
{
    return head != tail;
}

uint32_t mouse_next_tick(void)
{
    return q_tick[tail];
}
