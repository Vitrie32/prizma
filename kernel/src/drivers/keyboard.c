#include <prizma/arch.h>
#include <prizma/drivers.h>
#include <prizma/io.h>
#include <stdatomic.h>

#define PS2_STATUS 0x64
#define PS2_DATA   0x60

static const char keymap[128][3] = {
    [0x02] = "1!", "2@", "3#", "4$", "5%", "6^", "7&", "8*", "9(", "0)", "-_", "=+",
    [0x0e] = "\b\b", "\t\t", "qQ", "wW", "eE", "rR", "tT", "yY", "uU", "iI", "oO", "pP",
    [0x1a] = "[{", "]}", "\n\n",
    [0x1e] = "aA", "sS", "dD", "fF", "gG", "hH", "jJ", "kK", "lL", ";:", "'\"", "`~",
    [0x2b] = "\\|", "zZ", "xX", "cC", "vV", "bB", "nN", "mM", ",<", ".>", "/?",
    [0x37] = "**", [0x39] = "  ",
};

static bool left_shift, right_shift, left_ctrl, right_ctrl, caps, caps_down, extended;
static unsigned pause_remaining;
static uint8_t keys[256];
static _Atomic unsigned head, tail;

static void enqueue(char c) {
    unsigned write = atomic_load_explicit(&head, memory_order_relaxed);
    unsigned read = atomic_load_explicit(&tail, memory_order_acquire);
    if (write - read == ARRAY_SIZE(keys)) return;
    keys[write % ARRAY_SIZE(keys)] = c;
    atomic_store_explicit(&head, write + 1, memory_order_release);
}

static void keyboard_irq(struct interrupt_frame *frame) {
    UNUSED(frame);
    if (!(inb(PS2_STATUS) & 1)) return;
    uint8_t code = inb(PS2_DATA);
    if (pause_remaining) { pause_remaining--; return; }
    if (code == 0xe1) { pause_remaining = 5; return; } /* Pause contains fake Ctrl codes. */
    if (code == 0xe0) { extended = true; return; }

    bool down = !(code & 0x80);
    code &= 0x7f;
    if (extended) {
        extended = false;
        if (code == 0x1d) right_ctrl = down;
        if (down && code == 0x1c) enqueue('\n'); /* keypad Enter */
        if (down && code == 0x35) enqueue('/');
        return;
    }

    switch (code) {
    case 0x2a: left_shift = down; return;
    case 0x36: right_shift = down; return;
    case 0x1d: left_ctrl = down; return;
    case 0x3a:
        if (down && !caps_down) caps = !caps;
        caps_down = down;
        return;
    }
    char base = keymap[code][0];
    if (!down || !base) return;
    bool shifted = left_shift || right_shift;
    if (base >= 'a' && base <= 'z') {
        if (left_ctrl || right_ctrl) { enqueue(base - 'a' + 1); return; }
        shifted ^= caps;
    }
    enqueue(keymap[code][shifted]);
}

void keyboard_init(void) {
    while (inb(PS2_STATUS) & 1) (void)inb(PS2_DATA);
    irq_register(1, keyboard_irq);
}

int keyboard_getc(void) {
    unsigned read = atomic_load_explicit(&tail, memory_order_relaxed);
    if (read == atomic_load_explicit(&head, memory_order_acquire)) return -1;
    int c = keys[read % ARRAY_SIZE(keys)];
    atomic_store_explicit(&tail, read + 1, memory_order_release);
    return c;
}

char input_getc(void) {
    for (;;) {
        int c = keyboard_getc();
        if (c >= 0) return (char)c;
        if (serial_received()) {
            char byte = serial_getc();
            if (byte == '\r') return '\n';
            if (byte == 0x7f) return '\b';
            return byte;
        }
        hlt(); /* The PIT bounds the wait if input arrives just before hlt. */
    }
}
