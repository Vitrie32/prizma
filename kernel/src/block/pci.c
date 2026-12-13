#include <prizma/block.h>
#include <prizma/io.h>

static uint32_t address(const struct pci_device *d, uint8_t offset) {
    return 0x80000000U | ((uint32_t)d->bus << 16) | ((uint32_t)d->slot << 11) | ((uint32_t)d->func << 8) | (offset & 0xFC);
}

uint32_t pci_read32(const struct pci_device *d, uint8_t offset) {
    outl(0xCF8, address(d, offset));
    return inl(0xCFC);
}

void pci_write32(const struct pci_device *d, uint8_t offset, uint32_t value) {
    outl(0xCF8, address(d, offset));
    outl(0xCFC, value);
}

bool pci_find(uint16_t vendor, uint16_t device, struct pci_device *out) {
    for (unsigned bus = 0; bus < 256; bus++) {
        for (uint8_t slot = 0; slot < 32; slot++) {
            for (uint8_t func = 0; func < 8; func++) {
                struct pci_device d = { (uint8_t)bus, slot, func, 0, 0 };
                uint32_t id = pci_read32(&d, 0);
                if ((id & 0xFFFF) == 0xFFFF) { if (func == 0) break; continue; }
                if ((id & 0xFFFF) == vendor && (id >> 16) == device) {
                    d.vendor = vendor;
                    d.device = device;
                    *out = d;
                    return true;
                }
                if (func == 0 && !(pci_read32(&d, 0x0C) & 0x00800000)) break; /* not multi-function */
            }
        }
    }
    return false;
}
