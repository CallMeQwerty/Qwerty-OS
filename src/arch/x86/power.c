#include "arch/x86/power.h"
#include "arch/x86/cpu.h"
#include "arch/x86/io.h"

#include <stdint.h>

/* 8042 keyboard controller */
#define KBC_STATUS      0x64
#define KBC_CMD         0x64
#define KBC_INPUT_FULL  0x02                    /* status: the last byte is not taken yet */
#define KBC_PULSE_RESET 0xFE                    /* pulse output port bit 0, the CPU reset line */

/* PM1a control register of the emulated ACPI. Setting SLP_EN with SLP_TYP 0 enters S5
 * (soft off) on QEMU and Bochs. Real hardware takes the port and SLP_TYP from the ACPI
 * tables, which the kernel does not read yet. */
#define ACPI_PM1A_CNT_QEMU  0x604               /* PM base 0x600, set by SeaBIOS (PIIX4, ICH9) */
#define ACPI_PM1A_CNT_BOCHS 0xB004              /* PM base 0xB000: Bochs BIOS, older QEMU */
#define ACPI_SLP_EN         0x2000              /* bit 13; SLP_TYP (bits 10-12) is 0 */

/* QEMU powers off from its main loop, so the CPU runs on for a moment after the write.
 * power_off() waits this many port 0x80 writes before it returns, so its caller does not
 * report a failure just before the machine goes off. That is about 0.2 s on real
 * hardware (about 1 us each) and about 10 ms in QEMU without KVM. */
#define POWER_OFF_WAIT 200000

void power_reboot(void)
{
    __asm__ volatile ("cli");
    for (int i = 0; i < 100000 && (inb(KBC_STATUS) & KBC_INPUT_FULL); i++)
        ;
    outb(KBC_CMD, KBC_PULSE_RESET);

    /* Fallback: with an empty IDT, neither int3 nor the faults it raises can be
     * delivered, and the CPU resets on the resulting triple fault. */
    static const struct {
        uint16_t limit;
        uint32_t base;
    } __attribute__((packed)) no_idt = { 0, 0 };
    __asm__ volatile ("lidt %0; int3" : : "m"(no_idt));
    halt_forever();
}

void power_off(void)
{
    outw(ACPI_PM1A_CNT_QEMU, ACPI_SLP_EN);
    outw(ACPI_PM1A_CNT_BOCHS, ACPI_SLP_EN);

    for (int i = 0; i < POWER_OFF_WAIT; i++)
        io_wait();
}
