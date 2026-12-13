#include <prizma/arch.h>
#include <prizma/drivers.h>
#include <prizma/io.h>
#include <prizma/lib.h>
#include <prizma/sched.h>
#include <prizma/abi.h>
#include <prizma/proc.h>
#include <stdatomic.h>

#define PS2_STATUS 0x64
#define PS2_DATA   0x60

/* One key: text for plain, Shift and AltGr (UTF-8), and whether Caps Lock affects it.
 * Indexed by scancode set 1 make code. QEMU sends scancodes by physical key position,
 * so the layout here must match the layout printed on the user's keyboard. */
struct key { const char *plain, *shift, *altgr; bool letter; };
#define L(p, s) { p, s, NULL, true }
#define K(p, s) { p, s, NULL, false }
#define KA(p, s, a) { p, s, a, false }
#define LA(p, s, a) { p, s, a, true }

struct layout { const char *name; struct key keys[128]; };

static const struct layout layout_us = { "us", {
    [0x02] = K("1", "!"), K("2", "@"), K("3", "#"), K("4", "$"), K("5", "%"), K("6", "^"),
             K("7", "&"), K("8", "*"), K("9", "("), K("0", ")"), K("-", "_"), K("=", "+"),
    [0x0E] = K("\b", "\b"), K("\t", "\t"),
    [0x10] = L("q", "Q"), L("w", "W"), L("e", "E"), L("r", "R"), L("t", "T"), L("y", "Y"),
             L("u", "U"), L("i", "I"), L("o", "O"), L("p", "P"), K("[", "{"), K("]", "}"), K("\n", "\n"),
    [0x1E] = L("a", "A"), L("s", "S"), L("d", "D"), L("f", "F"), L("g", "G"), L("h", "H"),
             L("j", "J"), L("k", "K"), L("l", "L"), K(";", ":"), K("'", "\""), K("`", "~"),
    [0x2B] = K("\\", "|"), L("z", "Z"), L("x", "X"), L("c", "C"), L("v", "V"), L("b", "B"),
             L("n", "N"), L("m", "M"), K(",", "<"), K(".", ">"), K("/", "?"),
    [0x37] = K("*", "*"), [0x39] = K(" ", " "), [0x56] = K("\\", "|"),
}};

/* Turkish Q, the standard layout on Turkish keyboards. */
static const struct layout layout_tr = { "tr", {
    [0x29] = KA("\"", "é", "<"),
    [0x02] = KA("1", "!", ">"), KA("2", "'", "£"), KA("3", "^", "#"), KA("4", "+", "$"),
             KA("5", "%", "½"), K("6", "&"), KA("7", "/", "{"), KA("8", "(", "["),
             KA("9", ")", "]"), KA("0", "=", "}"), KA("*", "?", "\\"), KA("-", "_", "|"),
    [0x0E] = K("\b", "\b"), K("\t", "\t"),
    [0x10] = LA("q", "Q", "@"), L("w", "W"), LA("e", "E", "€"), L("r", "R"), L("t", "T"),
             L("y", "Y"), L("u", "U"), L("ı", "I"), L("o", "O"), L("p", "P"),
             LA("ğ", "Ğ", "¨"), LA("ü", "Ü", "~"), K("\n", "\n"),
    [0x1E] = LA("a", "A", "æ"), LA("s", "S", "ß"), L("d", "D"), L("f", "F"), L("g", "G"),
             L("h", "H"), L("j", "J"), L("k", "K"), L("l", "L"), LA("ş", "Ş", "´"),
             L("i", "İ"),
    [0x2B] = KA(",", ";", "`"),
    [0x2C] = L("z", "Z"), L("x", "X"), L("c", "C"), L("v", "V"), L("b", "B"), L("n", "N"),
             L("m", "M"), L("ö", "Ö"), L("ç", "Ç"), K(".", ":"),
    [0x37] = K("*", "*"), [0x39] = K(" ", " "), [0x56] = KA("<", ">", "|"),
}};

static const struct layout *const layouts[] = { &layout_tr, &layout_us };
static const struct layout *layout = &layout_tr;

static bool left_shift, right_shift, left_ctrl, right_ctrl, left_alt, altgr, caps, caps_down, extended;
static unsigned pause_remaining;
static uint8_t buf[256];
static _Atomic unsigned head, tail;
static struct waitqueue input_waiters;

/* Input ring shared by the keyboard and the serial port, filled from their IRQs.
 * A multi-byte character is queued whole or not at all. */
void input_push(const char *s) {
    size_t n = strlen(s);
    unsigned write = atomic_load_explicit(&head, memory_order_relaxed);
    unsigned read = atomic_load_explicit(&tail, memory_order_acquire);
    if (ARRAY_SIZE(buf) - (write - read) < n) return;
    for (size_t i = 0; i < n; i++) buf[(write + i) % ARRAY_SIZE(buf)] = (uint8_t)s[i];
    atomic_store_explicit(&head, write + n, memory_order_release);
    waitqueue_wake_all(&input_waiters);
}

static uint32_t modifiers(void) {
    return ((left_shift || right_shift) ? PRIZMA_MOD_SHIFT : 0) | ((left_ctrl || right_ctrl) ? PRIZMA_MOD_CTRL : 0) |
           (left_alt ? PRIZMA_MOD_ALT : 0) | (altgr ? PRIZMA_MOD_ALTGR : 0);
}

/* Text a key produces in the current layout and modifier state, or NULL. */
static const char *key_text(uint32_t keycode) {
    if (keycode == 0x11C) return "\n"; /* keypad Enter */
    if (keycode == 0x135) return "/";   /* keypad / */
    if (keycode >= 0x80) return NULL;
    const struct key *k = &layout->keys[keycode];
    if (!k->plain) return NULL;
    if (altgr) return k->altgr;
    if (left_ctrl || right_ctrl) {
        /* Ctrl+letter -> control code, using the US letter on that key so shortcuts stay put. */
        static char ctrl[2];
        const char *us = layout_us.keys[keycode].plain;
        if (!us || us[0] < 'a' || us[0] > 'z' || us[1]) return NULL;
        ctrl[0] = (char)(us[0] - 'a' + 1);
        return ctrl;
    }
    if (left_alt) return NULL;
    bool shifted = left_shift || right_shift;
    if (k->letter) shifted ^= caps;
    return shifted ? k->shift : k->plain;
}

static void keyboard_irq(struct interrupt_frame *frame) {
    UNUSED(frame);
    uint8_t status = inb(PS2_STATUS);
    if (!(status & 1) || (status & 0x20)) return; /* nothing, or a mouse byte (IRQ12 takes it) */
    uint8_t code = inb(PS2_DATA);
    if (pause_remaining) { pause_remaining--; return; }
    if (code == 0xE1) { pause_remaining = 5; return; } /* Pause sends a fake Ctrl sequence */
    if (code == 0xE0) { extended = true; return; }

    bool down = !(code & 0x80);
    uint32_t keycode = (code & 0x7F) | (extended ? 0x100 : 0);
    extended = false;

    switch (keycode) {
    case 0x2A: left_shift = down; break;
    case 0x36: right_shift = down; break;
    case 0x1D: left_ctrl = down; break;
    case 0x11D: right_ctrl = down; break;
    case 0x38: left_alt = down; break;
    case 0x138: altgr = down; break;
    case 0x3A:
        if (down && !caps_down) caps = !caps;
        caps_down = down;
        break;
    }
    const char *text = down ? key_text(keycode) : NULL;
    input_key_event(keycode, down, modifiers(), text);
}

void keyboard_init(void) {
    while (inb(PS2_STATUS) & 1) (void)inb(PS2_DATA);
    irq_register(1, keyboard_irq);
}

bool keyboard_set_layout(const char *name) {
    for (size_t i = 0; i < ARRAY_SIZE(layouts); i++) {
        if (strcmp(layouts[i]->name, name) == 0) { layout = layouts[i]; return true; }
    }
    return false;
}

const char *keyboard_layout(void) { return layout->name; }

int keyboard_getc(void) {
    unsigned read = atomic_load_explicit(&tail, memory_order_relaxed);
    if (read == atomic_load_explicit(&head, memory_order_acquire)) return -1;
    int c = buf[read % ARRAY_SIZE(buf)];
    atomic_store_explicit(&tail, read + 1, memory_order_release);
    return c;
}

char input_getc(void) {
    for (;;) {
        int c = keyboard_getc();
        if (c >= 0) return (char)c;
        struct process *p = process_current();
        if (p && p->killed) return 0x03; /* end the read so the syscall exit path can kill it */
        uint64_t f = irq_save();
        /* Re-check with interrupts off so a key arriving now cannot be missed. */
        if (atomic_load(&head) == atomic_load(&tail)) waitqueue_sleep(&input_waiters);
        irq_restore(f);
    }
}
