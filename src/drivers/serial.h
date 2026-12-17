#ifndef QWERTY_DRIVERS_SERIAL_H
#define QWERTY_DRIVERS_SERIAL_H

/* COM1 at 38400 baud 8N1, polled. The console is mirrored here, and keys typed
 * into the terminal on the other end reach the shell (that is how the tests
 * drive it). */

void serial_init(void);
/* Writes c for a terminal: '\n' becomes CR LF and '\b' erases the last character. */
void serial_putchar(char c);
/* Next raw byte received, or -1 when nothing is waiting. */
int  serial_read(void);
/* Next key received (CR -> '\n', DEL -> '\b'), or -1. */
int  serial_getkey(void);

#endif
