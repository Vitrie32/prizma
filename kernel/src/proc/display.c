#include <prizma/proc.h>
#include <prizma/boot.h>
#include <prizma/cpu.h>
#include <prizma/drivers.h>
#include <prizma/mm.h>

/* One process at a time may own the display. It gets the framebuffer mapped into its address
 * space and receives all keyboard and mouse input as kernel messages; the text console then
 * goes quiet (serial keeps working) until the owner exits. */

static int owner_pid;

static uint64_t fb_pages(struct limine_framebuffer *fb) {
    return DIV_ROUND_UP(fb->pitch * fb->height, PAGE_SIZE);
}

int64_t display_map(struct process *p, struct prizma_fb_info *info) {
    struct limine_framebuffer *fb = boot_framebuffer();
    if (!fb || fb->bpp != 32) return -PRIZMA_ENOENT;
    uint64_t f = irq_save();
    if (owner_pid && owner_pid != p->pid) {
        struct process *o = process_find(owner_pid);
        if (o && o->state == PROC_ALIVE) { irq_restore(f); return -PRIZMA_EBUSY; }
    }
    owner_pid = p->pid;
    irq_restore(f);

    if (!p->fb_mapped) {
        uint64_t phys = virt_to_phys_hhdm(fb->address);
        for (uint64_t i = 0; i < fb_pages(fb); i++)
            if (!vmm_map_in(p->space, FB_USER_BASE + i * PAGE_SIZE, phys + i * PAGE_SIZE, VMM_USER | VMM_WRITE | VMM_NX))
                return -PRIZMA_ENOMEM;
        p->fb_mapped = true;
    }
    console_set_enabled(false);
    *info = (struct prizma_fb_info){
        .address = FB_USER_BASE, .width = (uint32_t)fb->width, .height = (uint32_t)fb->height,
        .pitch = (uint32_t)fb->pitch, .bpp = 32,
    };
    return 0;
}

/* Called on exit, before the address space is destroyed: the framebuffer is not ours to free. */
void display_release(struct process *p) {
    if (p->fb_mapped) {
        struct limine_framebuffer *fb = boot_framebuffer();
        for (uint64_t i = 0; i < fb_pages(fb); i++) vmm_unmap_in(p->space, FB_USER_BASE + i * PAGE_SIZE);
        p->fb_mapped = false;
    }
    if (owner_pid == p->pid) {
        owner_pid = 0;
        console_set_enabled(true);
    }
}

void input_key_event(uint32_t keycode, bool pressed, uint32_t modifiers, const char *text) {
    if (owner_pid) {
        struct prizma_input_event ev = { .type = PRIZMA_INPUT_KEY, .modifiers = modifiers,
                                         .keycode = keycode, .pressed = pressed };
        for (int i = 0; text && text[i] && i < 7; i++) ev.text[i] = text[i];
        ipc_send_input(owner_pid, &ev);
        return;
    }
    if (pressed && text) input_push(text);
}

void input_mouse_absolute(uint32_t x, uint32_t y, uint32_t buttons, int32_t wheel) {
    struct limine_framebuffer *fb = boot_framebuffer();
    if (!owner_pid || !fb) return;
    struct prizma_input_event ev = { .type = PRIZMA_INPUT_MOUSE, .buttons = buttons, .wheel = wheel, .absolute = 1,
                                     .x = (int32_t)((uint64_t)x * (fb->width - 1) / 0xFFFF),
                                     .y = (int32_t)((uint64_t)y * (fb->height - 1) / 0xFFFF) };
    ipc_send_input(owner_pid, &ev);
}

void input_mouse_event(int32_t dx, int32_t dy, uint32_t buttons, int32_t wheel) {
    if (!owner_pid) return;
    struct prizma_input_event ev = { .type = PRIZMA_INPUT_MOUSE, .dx = dx, .dy = dy,
                                     .buttons = buttons, .wheel = wheel };
    ipc_send_input(owner_pid, &ev);
}
