#include <prizma/block.h>
#include <prizma/abi.h>
#include <prizma/boot.h>
#include <prizma/cpu.h>
#include <prizma/io.h>
#include <prizma/lib.h>
#include <prizma/log.h>
#include <prizma/mm.h>
#include <prizma/sched.h>

/* virtio-blk through the legacy (0.9.5) PCI interface: one virtqueue, polled completion.
 * QEMU: -device virtio-blk-pci,drive=...,disable-legacy=off */

#define VIRTIO_VENDOR 0x1AF4
#define VIRTIO_BLK_LEGACY 0x1001

#define REG_DEVICE_FEATURES 0x00
#define REG_GUEST_FEATURES  0x04
#define REG_QUEUE_PFN       0x08
#define REG_QUEUE_SIZE      0x0C
#define REG_QUEUE_SELECT    0x0E
#define REG_QUEUE_NOTIFY    0x10
#define REG_STATUS          0x12
#define REG_CAPACITY        0x14

#define STATUS_ACK 1
#define STATUS_DRIVER 2
#define STATUS_DRIVER_OK 4

#define VRING_DESC_F_NEXT  1
#define VRING_DESC_F_WRITE 2

#define BLK_T_IN  0
#define BLK_T_OUT 1

struct vring_desc { uint64_t addr; uint32_t len; uint16_t flags, next; } PACKED;
struct vring_avail { uint16_t flags, idx, ring[]; } PACKED;
struct vring_used_elem { uint32_t id, len; } PACKED;
struct vring_used { uint16_t flags, idx; struct vring_used_elem ring[]; } PACKED;

struct blk_req { uint32_t type, reserved; uint64_t sector; } PACKED;

static uint16_t io;
static uint16_t qsize;
static struct vring_desc *desc;
static struct vring_avail *avail;
static volatile struct vring_used *used;
static uint16_t last_used;
static uint64_t capacity;
static bool present;
static struct mutex lock;

/* One request at a time; the header, status and a bounce buffer live in one physical page. */
static uint64_t req_phys;
static struct blk_req *req_hdr;
static volatile uint8_t *req_status;
#define BOUNCE_PAGES 16
static uint64_t bounce_phys;
static uint8_t *bounce;

bool disk_present(void) { return present; }
uint64_t disk_sectors(void) { return capacity; }

void virtio_blk_init(void) {
    struct pci_device dev;
    if (!pci_find(VIRTIO_VENDOR, VIRTIO_BLK_LEGACY, &dev)) return;
    uint32_t bar0 = pci_read32(&dev, 0x10);
    if (!(bar0 & 1)) { kprintf("virtio-blk: no legacy I/O BAR (start QEMU with disable-legacy=off)\n"); return; }
    io = bar0 & ~3U;
    pci_write32(&dev, 0x04, pci_read32(&dev, 0x04) | 0x05); /* I/O space + bus master */

    outb(io + REG_STATUS, 0);
    outb(io + REG_STATUS, STATUS_ACK | STATUS_DRIVER);
    outl(io + REG_GUEST_FEATURES, 0); /* nothing optional needed */

    outw(io + REG_QUEUE_SELECT, 0);
    qsize = inw(io + REG_QUEUE_SIZE);
    if (!qsize) return;
    /* Legacy layout: descriptors, then the available ring, then the used ring on the next page. */
    size_t avail_end = 16UL * qsize + 6 + 2UL * qsize;
    size_t used_off = ALIGN_UP(avail_end, PAGE_SIZE);
    size_t bytes = used_off + ALIGN_UP(6 + 8UL * qsize, PAGE_SIZE);
    uint64_t ring = pmm_alloc_contig(bytes / PAGE_SIZE);
    req_phys = pmm_alloc();
    bounce_phys = pmm_alloc_contig(BOUNCE_PAGES);
    if (!ring || !req_phys || !bounce_phys) { kprintf("virtio-blk: out of memory\n"); return; }
    desc = phys_to_virt(ring);
    avail = (struct vring_avail *)((uint8_t *)desc + 16UL * qsize);
    used = (struct vring_used *)((uint8_t *)desc + used_off);
    req_hdr = phys_to_virt(req_phys);
    req_status = (uint8_t *)req_hdr + 64;
    bounce = phys_to_virt(bounce_phys);
    outl(io + REG_QUEUE_PFN, (uint32_t)(ring >> 12));

    outb(io + REG_STATUS, STATUS_ACK | STATUS_DRIVER | STATUS_DRIVER_OK);
    capacity = inl(io + REG_CAPACITY) | ((uint64_t)inl(io + REG_CAPACITY + 4) << 32);
    present = true;
    LOG_OK("Disk: virtio-blk, %lu MiB", capacity * SECTOR_SIZE >> 20);
}

static int transfer(uint32_t type, uint64_t sector, uint32_t count, void *buf) {
    if (!present) return -PRIZMA_EIO;
    if (sector + count > capacity) return -PRIZMA_EIO;
    mutex_lock(&lock);
    int result = 0;
    while (count && !result) {
        uint32_t n = count > BOUNCE_PAGES * 8 ? BOUNCE_PAGES * 8 : count;
        if (type == BLK_T_OUT) memcpy(bounce, buf, n * SECTOR_SIZE);
        *req_hdr = (struct blk_req){ .type = type, .sector = sector };
        *req_status = 0xFF;
        desc[0] = (struct vring_desc){ req_phys, sizeof(struct blk_req), VRING_DESC_F_NEXT, 1 };
        desc[1] = (struct vring_desc){ bounce_phys, n * SECTOR_SIZE,
                                       (uint16_t)(VRING_DESC_F_NEXT | (type == BLK_T_IN ? VRING_DESC_F_WRITE : 0)), 2 };
        desc[2] = (struct vring_desc){ req_phys + 64, 1, VRING_DESC_F_WRITE, 0 };
        avail->ring[avail->idx % qsize] = 0;
        __asm__ volatile("" ::: "memory");
        avail->idx++;
        __asm__ volatile("mfence" ::: "memory");
        outw(io + REG_QUEUE_NOTIFY, 0);
        /* Requests finish quickly under QEMU; poll instead of wiring up the interrupt. */
        while (used->idx == last_used) __asm__ volatile("pause");
        last_used = used->idx;
        if (*req_status != 0) result = -PRIZMA_EIO;
        else if (type == BLK_T_IN) memcpy(buf, bounce, n * SECTOR_SIZE);
        sector += n;
        count -= n;
        buf = (uint8_t *)buf + n * SECTOR_SIZE;
    }
    mutex_unlock(&lock);
    return result;
}

int disk_read(uint64_t sector, uint32_t count, void *buf) { return transfer(BLK_T_IN, sector, count, buf); }
int disk_write(uint64_t sector, uint32_t count, const void *buf) { return transfer(BLK_T_OUT, sector, count, (void *)buf); }
