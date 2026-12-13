#include <prizma/drivers.h>
#include <prizma/block.h>
#include <prizma/io.h>
#include <prizma/log.h>

/* Bochs / QEMU standard VGA ("BGA", the VBE DISPI interface): lets us change the resolution at
 * run time. The linear framebuffer is PCI BAR 0 of the display device (1234:1111). */

#define DISPI_INDEX 0x01CE
#define DISPI_DATA  0x01CF
#define REG_ID      0
#define REG_XRES    1
#define REG_YRES    2
#define REG_BPP     3
#define REG_ENABLE  4
#define REG_VIRT_W  6
#define REG_VIRT_H  7
#define REG_X_OFF   8
#define REG_Y_OFF   9
#define REG_VRAM_64K 10
#define ENABLED     0x01
#define LFB_ENABLED 0x40

static bool present;
static uint64_t lfb_phys, vram_bytes;

static void reg_write(uint16_t reg, uint16_t v) { outw(DISPI_INDEX, reg); outw(DISPI_DATA, v); }
static uint16_t reg_read(uint16_t reg) { outw(DISPI_INDEX, reg); return inw(DISPI_DATA); }

void bga_init(void) {
    struct pci_device dev;
    if (!pci_find(0x1234, 0x1111, &dev)) return;
    uint16_t id = reg_read(REG_ID);
    if (id < 0xB0C0 || id > 0xB0CF) return;
    lfb_phys = pci_read32(&dev, 0x10) & ~0xFULL;
    uint16_t vram = reg_read(REG_VRAM_64K);
    vram_bytes = vram ? (uint64_t)vram * 65536 : 16ULL << 20;
    present = lfb_phys != 0;
    if (present) LOG_OK("Display: Bochs/QEMU VGA, %lu MiB video memory, resolution can change", vram_bytes >> 20);
}

bool bga_present(void) { return present; }

bool bga_mode_ok(uint32_t w, uint32_t h) {
    return present && w >= 640 && h >= 480 && w <= 4096 && h <= 2160 && w % 8 == 0 &&
           (uint64_t)w * h * 4 <= vram_bytes;
}

/* Sets w x h at 32 bits per pixel; returns the framebuffer's physical address, or 0. */
uint64_t bga_set_mode(uint32_t w, uint32_t h) {
    if (!bga_mode_ok(w, h)) return 0;
    reg_write(REG_ENABLE, 0);
    reg_write(REG_XRES, (uint16_t)w);
    reg_write(REG_YRES, (uint16_t)h);
    reg_write(REG_BPP, 32);
    reg_write(REG_VIRT_W, (uint16_t)w);
    reg_write(REG_VIRT_H, (uint16_t)h);
    reg_write(REG_X_OFF, 0);
    reg_write(REG_Y_OFF, 0);
    reg_write(REG_ENABLE, ENABLED | LFB_ENABLED);
    if (reg_read(REG_XRES) != w || reg_read(REG_YRES) != h) return 0;
    return lfb_phys;
}
