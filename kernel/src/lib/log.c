#include <prizma/log.h>
#include <prizma/lib.h>
#include <prizma/drivers.h>
#include <prizma/cpu.h>

static volatile int in_panic;

void kputc(char c) {
    if (c == '\n') serial_putc('\r');
    serial_putc(c);
    if (console_ready()) console_putc(c);
}

void kputs(const char *s) {
    while (*s) kputc(*s++);
}

int vkprintf(const char *fmt, va_list ap) {
    char buf[512];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    uint64_t f = irq_save();
    kputs(buf);
    irq_restore(f);
    return n;
}

int kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vkprintf(fmt, ap);
    va_end(ap);
    return n;
}

void panic(const char *fmt, ...) {
    cli();
    if (in_panic++) halt_forever();
    kputs("\n\x1b[41;97m KERNEL PANIC \x1b[0m ");
    va_list ap;
    va_start(ap, fmt);
    vkprintf(fmt, ap);
    va_end(ap);
    kputs("\nSystem halted.\n");
    halt_forever();
}
