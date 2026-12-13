#include <prizma/net.h>
#include <prizma/lib.h>

/* Ethernet framing and ARP. Packets to an unknown neighbour are dropped after sending an
 * ARP request; TCP retransmits and DNS/DHCP retry, so the next attempt finds the address. */

#define ETH_IPV4 0x0800
#define ETH_ARP  0x0806
#define ARP_SIZE 16

struct eth_hdr { uint8_t dst[6], src[6]; uint16_t type; } PACKED;
struct arp_pkt {
    uint16_t htype, ptype;
    uint8_t hlen, plen;
    uint16_t op;
    uint8_t sha[6]; uint32_t spa;
    uint8_t tha[6]; uint32_t tpa;
} PACKED;

static struct { uint32_t ip; uint8_t mac[6]; bool valid; } arp_cache[ARP_SIZE];
static unsigned arp_next;
static const uint8_t broadcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

static void arp_learn(uint32_t ip, const uint8_t mac[6]) {
    for (int i = 0; i < ARP_SIZE; i++)
        if (arp_cache[i].valid && arp_cache[i].ip == ip) { memcpy(arp_cache[i].mac, mac, 6); return; }
    unsigned i = arp_next++ % ARP_SIZE;
    arp_cache[i].ip = ip;
    memcpy(arp_cache[i].mac, mac, 6);
    arp_cache[i].valid = true;
}

static bool send_frame(const uint8_t dst[6], uint16_t type, const void *payload, size_t len) {
    uint8_t frame[1514];
    if (len > sizeof(frame) - sizeof(struct eth_hdr)) return false;
    struct eth_hdr *h = (struct eth_hdr *)frame;
    memcpy(h->dst, dst, 6);
    memcpy(h->src, netif.mac, 6);
    h->type = htons(type);
    memcpy(frame + sizeof(*h), payload, len);
    size_t total = sizeof(*h) + len;
    if (total < 60) { memset(frame + total, 0, 60 - total); total = 60; } /* minimum frame size */
    return netdev_send(frame, total);
}

static void arp_send(uint16_t op, const uint8_t tha[6], uint32_t tpa, const uint8_t dst[6]) {
    struct arp_pkt a = { htons(1), htons(ETH_IPV4), 6, 4, htons(op), { 0 }, htonl(netif.ip), { 0 }, htonl(tpa) };
    memcpy(a.sha, netif.mac, 6);
    memcpy(a.tha, tha, 6);
    send_frame(dst, ETH_ARP, &a, sizeof(a));
}

bool eth_send_ipv4(uint32_t next_hop, const void *packet, size_t len) {
    if (next_hop == 0xFFFFFFFF) return send_frame(broadcast, ETH_IPV4, packet, len);
    for (int i = 0; i < ARP_SIZE; i++)
        if (arp_cache[i].valid && arp_cache[i].ip == next_hop) return send_frame(arp_cache[i].mac, ETH_IPV4, packet, len);
    static const uint8_t zero[6];
    arp_send(1, zero, next_hop, broadcast);
    return false;
}

void eth_input(const uint8_t *frame, size_t len) {
    if (len < sizeof(struct eth_hdr)) return;
    const struct eth_hdr *h = (const void *)frame;
    const uint8_t *payload = frame + sizeof(*h);
    size_t plen = len - sizeof(*h);
    uint16_t type = ntohs(h->type);
    if (type == ETH_IPV4) {
        ip_input(payload, plen);
    } else if (type == ETH_ARP && plen >= sizeof(struct arp_pkt)) {
        struct arp_pkt a;
        memcpy(&a, payload, sizeof(a));
        if (ntohs(a.htype) != 1 || ntohs(a.ptype) != ETH_IPV4 || a.hlen != 6 || a.plen != 4) return;
        uint32_t spa = ntohl(a.spa), tpa = ntohl(a.tpa);
        if (spa) arp_learn(spa, a.sha);
        if (ntohs(a.op) == 1 && netif.ip && tpa == netif.ip) arp_send(2, a.sha, spa, a.sha);
    }
}
