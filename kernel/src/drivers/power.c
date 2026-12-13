#include <prizma/drivers.h>
#include <prizma/cpu.h>
#include <prizma/io.h>

void qemu_debug_exit(uint8_t code) {
    outl(0xF4, code); /* only does something with -device isa-debug-exit,iobase=0xf4 */
}

void power_reboot(void) {
    cli();
    for (int i = 0; i < 100000 && (inb(0x64) & 0x02); i++) {}
    outb(0x64, 0xFE);                 /* 8042 pulse reset line */
    outb(0xCF9, 0x06);                /* PCI reset control */
    struct { uint16_t limit; uint64_t base; } PACKED null_idt = { 0, 0 };
    __asm__ volatile("lidt %0; int3" :: "m"(null_idt)); /* triple fault */
    halt_forever();
}

void power_off(void) {
    cli();
    outw(0x604, 0x2000);  /* QEMU q35/i440fx ACPI PM1a (pre-ACPI-parsing shortcut) */
    outw(0xB004, 0x2000); /* Bochs / older QEMU */
    outw(0x4004, 0x3400); /* VirtualBox */
    halt_forever();
}
