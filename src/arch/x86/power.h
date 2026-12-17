#ifndef QWERTY_ARCH_X86_POWER_H
#define QWERTY_ARCH_X86_POWER_H

/* Restarting and switching off the machine, for the shell and a future power menu. */

/* Restarts the machine: pulses the CPU reset line through the 8042 keyboard
 * controller, and triple faults if that does not work. */
__attribute__((noreturn)) void power_reboot(void);

/* Switches the machine off through the emulated ACPI of QEMU or Bochs. Returns only
 * if the machine is still running a moment later; the caller can then tell the user
 * and call halt_forever(). */
void power_off(void);

#endif
