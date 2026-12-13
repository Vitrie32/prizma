#include <prizma/net.h>
#include <prizma/block.h>
#include <prizma/boot.h>
#include <prizma/io.h>
#include <prizma/lib.h>
#include <prizma/log.h>
#include <prizma/mm.h>

/* virtio-net through the legacy PCI interface, polled. Queue 0 receives, queue 1 transmits.
 * QEMU: -netdev user,id=n0 -device virtio-net-pci,netdev=n0,disable-legacy=off */

#define VIRTIO_NET_LEGACY 0x1000
#define REG_DEVICE_FEATURES 0x00
#define REG_GUEST_FEATURES  0x04
#define REG_QUEUE_PFN       0x08
#define REG_QUEUE_SIZE      0x0C
#define REG_QUEUE_SELECT    0x0E
#define REG_QUEUE_NOTIFY    0x10
#define REG_STATUS          0x12
#define REG_MAC             0x14
#define F_MAC (1U << 5)

#define DESC_NEXT  1
#define DESC_WRITE 2

struct desc { uint64_t addr; uint32_t len; uint16_t flags, next; } PACKED;
struct avail { uint16_t flags, idx, ring[]; } PACKED;
struct used_elem { uint32_t id, len; } PACKED;
struct used { uint16_t flags, idx; struct used_elem ring[]; } PACKED;

#define HDR 10              /* legacy virtio_net_hdr without mergeable buffers */
#define BUF 1536            /* one Ethernet frame */
#define RX_BUFS 64
#define TX_SLOTS 32

struct queue {
    uint16_t size, last_used, free_head;
    struct desc *desc;
    struct avail *avail;
    volatile struct used *used;
};

static uint16_t io;
static struct queue rxq, txq;
static uint8_t *rx_mem, *tx_mem;     /* RX_BUFS / TX_SLOTS * (HDR + BUF) */
static uint64_t rx_phys, tx_phys;
static uint16_t tx_free[TX_SLOTS], tx_free_count;

static bool setup_queue(uint16_t index, struct queue *q) {
    outw(io + REG_QUEUE_SELECT, index);
    q->size = inw(io + REG_QUEUE_SIZE);
    if (!q->size) return false;
    size_t avail_end = 16UL * q->size + 6 + 2UL * q->size;
    size_t used_off = ALIGN_UP(avail_end, PAGE_SIZE);
    size_t bytes = used_off + ALIGN_UP(6 + 8UL * q->size, PAGE_SIZE);
    uint64_t ring = pmm_alloc_contig(bytes / PAGE_SIZE);
    if (!ring) return false;
    q->desc = phys_to_virt(ring);
    q->avail = (struct avail *)((uint8_t *)q->desc + 16UL * q->size);
    q->used = (struct used *)((uint8_t *)q->desc + used_off);
    outl(io + REG_QUEUE_PFN, (uint32_t)(ring >> 12));
    return true;
}

static void rx_post(uint16_t buf) {
    /* Descriptors 2*buf (header) and 2*buf+1 (frame) belong to buffer buf. */
    uint16_t d = (uint16_t)(2 * buf);
    uint64_t phys = rx_phys + (uint64_t)buf * (HDR + BUF);
    rxq.desc[d] = (struct desc){ phys, HDR, DESC_NEXT | DESC_WRITE, (uint16_t)(d + 1) };
    rxq.desc[d + 1] = (struct desc){ phys + HDR, BUF, DESC_WRITE, 0 };
    rxq.avail->ring[rxq.avail->idx % rxq.size] = d;
    __asm__ volatile("" ::: "memory");
    rxq.avail->idx++;
}

bool netdev_init(void) {
    struct pci_device dev;
    if (!pci_find(0x1AF4, VIRTIO_NET_LEGACY, &dev)) return false;
    uint32_t bar0 = pci_read32(&dev, 0x10);
    if (!(bar0 & 1)) { kprintf("virtio-net: no legacy I/O BAR (start QEMU with disable-legacy=off)\n"); return false; }
    io = bar0 & ~3U;
    pci_write32(&dev, 0x04, pci_read32(&dev, 0x04) | 0x05);
    outb(io + REG_STATUS, 0);
    outb(io + REG_STATUS, 1 | 2);
    uint32_t features = inl(io + REG_DEVICE_FEATURES);
    outl(io + REG_GUEST_FEATURES, features & F_MAC);
    if (!setup_queue(0, &rxq) || !setup_queue(1, &txq) || rxq.size < 2 * RX_BUFS || txq.size < 2 * TX_SLOTS) return false;
    size_t rx_bytes = ALIGN_UP((size_t)RX_BUFS * (HDR + BUF), PAGE_SIZE), tx_bytes = ALIGN_UP((size_t)TX_SLOTS * (HDR + BUF), PAGE_SIZE);
    rx_phys = pmm_alloc_contig(rx_bytes / PAGE_SIZE);
    tx_phys = pmm_alloc_contig(tx_bytes / PAGE_SIZE);
    if (!rx_phys || !tx_phys) return false;
    rx_mem = phys_to_virt(rx_phys);
    tx_mem = phys_to_virt(tx_phys);
    for (uint16_t i = 0; i < RX_BUFS; i++) rx_post(i);
    for (uint16_t i = 0; i < TX_SLOTS; i++) tx_free[i] = i;
    tx_free_count = TX_SLOTS;
    for (int i = 0; i < 6; i++) netif.mac[i] = (features & F_MAC) ? inb(io + REG_MAC + i) : (uint8_t)(0x52 + i);
    outb(io + REG_STATUS, 1 | 2 | 4);
    outw(io + REG_QUEUE_NOTIFY, 0);
    netif.present = true;
    LOG_OK("Network: virtio-net, MAC %02x:%02x:%02x:%02x:%02x:%02x",
           netif.mac[0], netif.mac[1], netif.mac[2], netif.mac[3], netif.mac[4], netif.mac[5]);
    return true;
}

static void tx_reclaim(void) {
    while (txq.last_used != txq.used->idx) {
        uint32_t id = txq.used->ring[txq.last_used % txq.size].id;
        txq.last_used++;
        tx_free[tx_free_count++] = (uint16_t)(id / 2);
    }
}

bool netdev_send(const void *frame, size_t len) {
    if (!netif.present || len > BUF) return false;
    tx_reclaim();
    if (!tx_free_count) return false;
    uint16_t slot = tx_free[--tx_free_count], d = (uint16_t)(2 * slot);
    uint8_t *buf = tx_mem + (size_t)slot * (HDR + BUF);
    uint64_t phys = tx_phys + (uint64_t)slot * (HDR + BUF);
    memset(buf, 0, HDR);
    memcpy(buf + HDR, frame, len);
    txq.desc[d] = (struct desc){ phys, HDR, DESC_NEXT, (uint16_t)(d + 1) };
    txq.desc[d + 1] = (struct desc){ phys + HDR, (uint32_t)len, 0, 0 };
    txq.avail->ring[txq.avail->idx % txq.size] = d;
    __asm__ volatile("" ::: "memory");
    txq.avail->idx++;
    __asm__ volatile("mfence" ::: "memory");
    outw(io + REG_QUEUE_NOTIFY, 1);
    netif.tx++;
    return true;
}

int netdev_poll(void (*handler)(const uint8_t *frame, size_t len)) {
    if (!netif.present) return 0;
    int n = 0;
    while (rxq.last_used != rxq.used->idx) {
        struct used_elem e = rxq.used->ring[rxq.last_used % rxq.size];
        rxq.last_used++;
        uint16_t buf = (uint16_t)(e.id / 2);
        if (buf < RX_BUFS && e.len > HDR) {
            netif.rx++;
            handler(rx_mem + (size_t)buf * (HDR + BUF) + HDR, e.len - HDR);
        }
        if (buf < RX_BUFS) rx_post(buf);
        n++;
    }
    if (n) outw(io + REG_QUEUE_NOTIFY, 0);
    return n;
}
