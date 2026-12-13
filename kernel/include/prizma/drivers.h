#pragma once
#include <prizma/types.h>

/* serial.c: COM1, 115200 8N1 */
void serial_init(void);
void serial_putc(char c);
bool serial_received(void);
void serial_enable_irq(void);
char serial_getc(void);

/* console.c: framebuffer text console with a small ANSI subset (colors, clear) */
void console_init(void);
bool console_ready(void);
void console_putc(char c);
void console_clear(void);
void console_get_size(uint32_t *cols, uint32_t *rows);

/* pic.c: legacy 8259 PICs remapped to vectors 32..47 */
#define IRQ_BASE 32
void pic_init(void);
void pic_unmask(uint8_t irq);
void pic_mask(uint8_t irq);
void pic_eoi(uint8_t irq);

/* pit.c: system timer */
#define TIMER_HZ 100
void pit_init(void);
uint64_t timer_ticks(void);
uint64_t timer_uptime_ms(void);
void timer_sleep_ms(uint64_t ms);

/* keyboard.c: PS/2 keyboard, scancode set 1, Turkish Q (default) or US layout */
void keyboard_init(void);
/* Returns the next byte of typed text (UTF-8), or -1 if none is pending. Non-blocking. */
int keyboard_getc(void);
bool keyboard_set_layout(const char *name);
const char *keyboard_layout(void);

/* Routes a key to the display owner as an event, or its text to the console input (display.c). */
void input_key_event(uint32_t keycode, bool pressed, uint32_t modifiers, const char *text);
/* Routes mouse motion to the display owner (display.c). */
void input_mouse_event(int32_t dx, int32_t dy, uint32_t buttons, int32_t wheel);
/* Absolute pointer position, x and y scaled 0..65535 across the screen (display.c). */
void input_mouse_absolute(uint32_t x, uint32_t y, uint32_t buttons, int32_t wheel);

/* bga.c: Bochs/QEMU VGA mode setting */
void bga_init(void);
bool bga_present(void);
bool bga_mode_ok(uint32_t w, uint32_t h);
uint64_t bga_set_mode(uint32_t w, uint32_t h);

/* mouse.c: PS/2 mouse on IRQ12 (IntelliMouse wheel when available) */
void mouse_init(void);
bool mouse_is_absolute(void);

/* rtc.c: CMOS real-time clock */
struct prizma_time;
void rtc_read(struct prizma_time *out);

/* console.c: the display server takes the framebuffer over; the console then writes to serial only */
void console_set_enabled(bool enabled);

/* Queues typed text (UTF-8) from an input driver and wakes readers. */
void input_push(const char *s);
/* Blocking read of one byte of typed text from the keyboard or the serial port. */
char input_getc(void);

/* power.c */
NORETURN void power_reboot(void);
NORETURN void power_off(void);
void qemu_debug_exit(uint8_t code);
