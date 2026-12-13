#pragma once
#include <prizma/types.h>

/* kprintf writes to the serial port and the framebuffer console. */
int kprintf(const char *fmt, ...) PRINTF_LIKE(1, 2);
int vkprintf(const char *fmt, va_list ap);
void kputs(const char *s);
void kputc(char c);

NORETURN void panic(const char *fmt, ...) PRINTF_LIKE(1, 2);

#define KASSERT(cond) do { if (!(cond)) panic("assertion failed: %s (%s:%d)", #cond, __FILE__, __LINE__); } while (0)

#define LOG_OK(fmt, ...)   kprintf("[ \x1b[32mOK\x1b[0m ] " fmt "\n", ##__VA_ARGS__)
#define LOG_INFO(fmt, ...) kprintf("[ \x1b[36m..\x1b[0m ] " fmt "\n", ##__VA_ARGS__)
