#include <prizma/drivers.h>
#include <prizma/arch.h>
#include <prizma/io.h>

#define PS2_STATUS 0x64
#define PS2_CMD    0x64
#define PS2_DATA   0x60

/* VMware's absolute pointer ("vmmouse", QEMU: -machine vmport=on). With it the host cursor moves
 * the guest cursor directly, so the VM window never has to grab the mouse. The PS/2 packets keep
 * arriving and serve only as a signal that the backdoor queue has data. */
#define VMPORT_MAGIC 0x564D5868U
#define VMPORT_PORT  0x5658
#define VM_GETVERSION 10
#define VM_ABS_DATA    39
#define VM_ABS_STATUS  40
#define VM_ABS_COMMAND 41
#define VM_CMD_ENABLE   0x45414552U
#define VM_CMD_ABSOLUTE 0x53424152U
#define VM_VERSION_ID   0x3442554aU
#define VM_ERROR        0xffff0000U

struct vmregs { uint32_t eax, ebx, ecx, edx; };

static struct vmregs vmport(uint32_t cmd, uint32_t arg) {
    struct vmregs r;
    __asm__ volatile("inl %%dx, %%eax"
                     : "=a"(r.eax), "=b"(r.ebx), "=c"(r.ecx), "=d"(r.edx)
                     : "a"(VMPORT_MAGIC), "b"(arg), "c"(cmd), "d"(VMPORT_PORT));
    return r;
}

static bool vmmouse;

static bool vmmouse_enable(void) {
    if (vmport(VM_GETVERSION, ~0U).ebx != VMPORT_MAGIC) return false;
    vmport(VM_ABS_COMMAND, VM_CMD_ENABLE);
    struct vmregs st = vmport(VM_ABS_STATUS, 0);
    if (st.eax == VM_ERROR || (st.eax & 0xFFFF) == 0) return false;
    if (vmport(VM_ABS_DATA, 1).eax != VM_VERSION_ID) return false;
    vmport(VM_ABS_COMMAND, VM_CMD_ABSOLUTE);
    return true;
}

static void vmmouse_poll(void) {
    for (;;) {
        struct vmregs st = vmport(VM_ABS_STATUS, 0);
        if (st.eax == VM_ERROR) { vmmouse = vmmouse_enable(); return; }
        if ((st.eax & 0xFFFF) < 4) return;
        struct vmregs d = vmport(VM_ABS_DATA, 4);
        uint32_t buttons = ((d.eax & 0x20) ? 1 : 0) | ((d.eax & 0x10) ? 2 : 0) | ((d.eax & 0x08) ? 4 : 0);
        input_mouse_absolute(d.ebx & 0xFFFF, d.ecx & 0xFFFF, buttons, (int8_t)d.edx);
    }
}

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
    if (vmmouse) { vmmouse_poll(); return; }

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
    vmmouse = vmmouse_enable();
    irq_register(12, mouse_irq);
}

bool mouse_is_absolute(void) { return vmmouse; }
