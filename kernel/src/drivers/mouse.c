#include <prizma/drivers.h>
#include <prizma/arch.h>
#include <prizma/io.h>

#define PS2_STATUS 0x64
#define PS2_CMD    0x64
#define PS2_DATA   0x60

static uint8_t packet[4];
static int packet_len = 3, packet_pos;

static bool wait_write(void) {
    for (int i = 0; i < 100000; i++) if (!(inb(PS2_STATUS) & 2)) return true;
    return false;
}

static bool wait_read(void) {
    for (int i = 0; i < 100000; i++) if (inb(PS2_STATUS) & 1) return true;
    return false;
}

static uint8_t mouse_cmd(uint8_t byte) {
    wait_write(); outb(PS2_CMD, 0xD4);   /* next data byte goes to the aux port */
    wait_write(); outb(PS2_DATA, byte);
    return wait_read() ? inb(PS2_DATA) : 0; /* 0xFA = ACK */
}

static void mouse_irq(struct interrupt_frame *f) {
    UNUSED(f);
    uint8_t status = inb(PS2_STATUS);
    if (!(status & 1) || !(status & 0x20)) return;
    uint8_t b = inb(PS2_DATA);
    if (packet_pos == 0 && !(b & 0x08)) return; /* bit 3 is always set in the first byte: resync */
    packet[packet_pos++] = b;
    if (packet_pos < packet_len) return;
    packet_pos = 0;

    uint8_t flags = packet[0];
    if (flags & 0xC0) return; /* overflow: drop the packet */
    int32_t dx = packet[1] - ((flags & 0x10) ? 256 : 0);
    int32_t dy = packet[2] - ((flags & 0x20) ? 256 : 0);
    int32_t wheel = packet_len == 4 ? (int8_t)(packet[3] << 4) >> 4 : 0;
    uint32_t buttons = flags & 7; /* bit0 left, bit1 right, bit2 middle: same as PRIZMA_MOUSE_* */
    input_mouse_event(dx, -dy, buttons, wheel);
}

void mouse_init(void) {
    wait_write(); outb(PS2_CMD, 0xA8);      /* enable the aux port */
    wait_write(); outb(PS2_CMD, 0x20);      /* read the controller config byte */
    if (!wait_read()) return;
    uint8_t config = inb(PS2_DATA);
    config |= 0x02;                         /* IRQ12 on */
    config &= ~0x20;                        /* aux clock on */
    wait_write(); outb(PS2_CMD, 0x60);
    wait_write(); outb(PS2_DATA, config);

    mouse_cmd(0xF6);                        /* defaults */
    /* IntelliMouse handshake: sample rates 200, 100, 80, then the ID becomes 3 (wheel, 4-byte packets). */
    static const uint8_t rates[] = { 200, 100, 80 };
    for (int i = 0; i < 3; i++) { mouse_cmd(0xF3); mouse_cmd(rates[i]); }
    mouse_cmd(0xF2);
    if (wait_read() && inb(PS2_DATA) == 3) packet_len = 4;
    mouse_cmd(0xF3); mouse_cmd(100);        /* 100 reports per second */
    mouse_cmd(0xF4);                        /* start streaming */
    while (inb(PS2_STATUS) & 1) (void)inb(PS2_DATA);
    irq_register(12, mouse_irq);
}
