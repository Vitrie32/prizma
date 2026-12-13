#include <prizma/drivers.h>
#include <prizma/io.h>
#include <prizma/arch.h>

#define COM1 0x3F8

static bool present;

void serial_init(void) {
    outb(COM1 + 1, 0x00); /* no interrupts */
    outb(COM1 + 3, 0x80); /* DLAB on */
    outb(COM1 + 0, 0x01); /* divisor 1 -> 115200 baud */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03); /* 8N1 */
    outb(COM1 + 2, 0xC7); /* FIFO on, cleared, 14-byte threshold */
    outb(COM1 + 4, 0x1E); /* loopback for self-check */
    outb(COM1 + 0, 0xAE);
    present = inb(COM1 + 0) == 0xAE;
    outb(COM1 + 4, 0x0F); /* normal mode */
}

void serial_putc(char c) {
    if (!present) return;
    for (int spin = 0; spin < 100000 && !(inb(COM1 + 5) & 0x20); spin++) {}
    outb(COM1, (uint8_t)c);
}

bool serial_received(void) { return present && (inb(COM1 + 5) & 0x01); }

char serial_getc(void) { return (char)inb(COM1); }

/* Received bytes go into the shared input ring; a terminal sends CR for Enter and DEL for Backspace. */
static void serial_irq(struct interrupt_frame *f) {
    UNUSED(f);
    while (serial_received()) {
        char c = serial_getc();
        char s[2] = { c == '\r' ? '\n' : c == 0x7F ? '\b' : c, 0 };
        if (s[0]) input_push(s);
    }
}

void serial_enable_irq(void) {
    if (!present) return;
    irq_register(4, serial_irq);
    outb(COM1 + 1, 0x01); /* interrupt on received data */
}
