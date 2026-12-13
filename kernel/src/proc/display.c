#include <prizma/proc.h>
#include <prizma/boot.h>
#include <prizma/cpu.h>
#include <prizma/drivers.h>
#include <prizma/mm.h>

/* One process at a time may own the display. It gets the framebuffer mapped into its address
 * space and receives all keyboard and mouse input as kernel messages; the text console then
 * goes quiet (serial keeps working) until the owner exits. */

static int owner_pid;

/* The mode the display is in now. It starts as Limine's framebuffer; the owner may change it
 * (bga.c) and it goes back to the boot mode when the owner exits, for the text console. */
static struct { uint64_t phys; uint32_t width, height, pitch; bool set; } mode, boot_mode;

static bool current_mode(void) {
    if (mode.set) return true;
    struct limine_framebuffer *fb = boot_framebuffer();
    if (!fb || fb->bpp != 32) return false;
    mode.phys = virt_to_phys_hhdm(fb->address);
    mode.width = (uint32_t)fb->width;
    mode.height = (uint32_t)fb->height;
    mode.pitch = (uint32_t)fb->pitch;
    mode.set = true;
    boot_mode = mode;
    return true;
}

static uint64_t mode_pages(void) { return DIV_ROUND_UP((uint64_t)mode.pitch * mode.height, PAGE_SIZE); }

static void unmap_fb(struct process *p) {
    for (uint64_t i = 0; i < mode_pages(); i++) vmm_unmap_in(p->space, FB_USER_BASE + i * PAGE_SIZE);
}

static int64_t map_fb(struct process *p, struct prizma_fb_info *info) {
    for (uint64_t i = 0; i < mode_pages(); i++)
        if (!vmm_map_in(p->space, FB_USER_BASE + i * PAGE_SIZE, mode.phys + i * PAGE_SIZE,
                        VMM_USER | VMM_WRITE | VMM_NX | VMM_PWT))  /* write-through: drawing reaches the screen at once */
            return -PRIZMA_ENOMEM;
    p->fb_mapped = true;
    *info = (struct prizma_fb_info){ .address = FB_USER_BASE, .width = mode.width, .height = mode.height,
                                     .pitch = mode.pitch, .bpp = 32 };
    return 0;
}

int64_t display_map(struct process *p, struct prizma_fb_info *info) {
    if (!current_mode()) return -PRIZMA_ENOENT;
    uint64_t f = irq_save();
    if (owner_pid && owner_pid != p->pid) {
        struct process *o = process_find(owner_pid);
        if (o && o->state == PROC_ALIVE) { irq_restore(f); return -PRIZMA_EBUSY; }
    }
    owner_pid = p->pid;
    irq_restore(f);
    if (p->fb_mapped) unmap_fb(p);
    int64_t r = map_fb(p, info);
    if (!r) console_set_enabled(false);
    return r;
}

/* Changes the resolution for the display owner and remaps its framebuffer. */
int64_t display_set_mode(struct process *p, uint32_t w, uint32_t h, struct prizma_fb_info *info) {
    if (owner_pid != p->pid || !current_mode()) return -PRIZMA_EPERM;
    if (!bga_present()) return -PRIZMA_ENOSYS;
    if (!bga_mode_ok(w, h)) return -PRIZMA_EINVAL;
    if (p->fb_mapped) unmap_fb(p);
    uint64_t phys = bga_set_mode(w, h);
    if (!phys) {
        bga_set_mode(mode.width, mode.height);
        map_fb(p, info);
        return -PRIZMA_EINVAL;
    }
    mode.phys = phys;
    mode.width = w;
    mode.height = h;
    mode.pitch = w * 4;
    return map_fb(p, info);
}

/* Called on exit, before the address space is destroyed: the framebuffer is not ours to free. */
void display_release(struct process *p) {
    if (p->fb_mapped) {
        unmap_fb(p);
        p->fb_mapped = false;
    }
    if (owner_pid == p->pid) {
        owner_pid = 0;
        if (mode.set && (mode.width != boot_mode.width || mode.height != boot_mode.height)) {
            bga_set_mode(boot_mode.width, boot_mode.height);
            mode = boot_mode;
        }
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
    if (!owner_pid || !current_mode()) return;
    struct prizma_input_event ev = { .type = PRIZMA_INPUT_MOUSE, .buttons = buttons, .wheel = wheel, .absolute = 1,
                                     .x = (int32_t)((uint64_t)x * (mode.width - 1) / 0xFFFF),
                                     .y = (int32_t)((uint64_t)y * (mode.height - 1) / 0xFFFF) };
    ipc_send_input(owner_pid, &ev);
}

void input_mouse_event(int32_t dx, int32_t dy, uint32_t buttons, int32_t wheel) {
    if (!owner_pid) return;
    struct prizma_input_event ev = { .type = PRIZMA_INPUT_MOUSE, .dx = dx, .dy = dy,
                                     .buttons = buttons, .wheel = wheel };
    ipc_send_input(owner_pid, &ev);
}
