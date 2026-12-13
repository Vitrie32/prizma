#pragma once
#include <prizma/types.h>

/* pci.c: legacy configuration space access (ports 0xCF8/0xCFC) */
struct pci_device { uint8_t bus, slot, func; uint16_t vendor, device; };
uint32_t pci_read32(const struct pci_device *d, uint8_t offset);
void pci_write32(const struct pci_device *d, uint8_t offset, uint32_t value);
bool pci_find(uint16_t vendor, uint16_t device, struct pci_device *out);

/* One block device for now: the first virtio-blk disk. Sectors are 512 bytes. */
#define SECTOR_SIZE 512
bool disk_present(void);
uint64_t disk_sectors(void);
int disk_read(uint64_t sector, uint32_t count, void *buf);   /* 0 or -PRIZMA_EIO */
int disk_write(uint64_t sector, uint32_t count, const void *buf);
void virtio_blk_init(void);

/* cache.c: write-through sector cache in front of the disk */
int bcache_read(uint64_t sector, void *buf);   /* one sector */
int bcache_write(uint64_t sector, const void *buf);
