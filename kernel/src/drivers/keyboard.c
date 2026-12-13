#include <prizma/drivers.h>
void keyboard_init(void) {}
int keyboard_getc(void) { return -1; }
char input_getc(void) { for (;;) { if (serial_received()) return serial_getc(); __asm__ volatile("hlt"); } }
