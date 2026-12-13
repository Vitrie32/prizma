#include <prizma/net.h>
#include <prizma/drivers.h>
#include <prizma/cpu.h>
#include <prizma/lib.h>

/* IPv4 (no fragmentation: we never send fragments and drop received ones), ICMP echo, UDP. */

#define PROTO_ICMP 1
#define PROTO_TCP  6
#define PROTO_UDP  17

struct ip_hdr {
    uint8_t ver_ihl, tos;
    uint16_t len, id, frag;
    uint8_t ttl, proto;
    uint16_t sum;
    uint32_t src, dst;
} PACKED;

struct udp_hdr { uint16_t sport, dport, len, sum; } PACKED;
struct icmp_echo { uint8_t type, code; uint16_t sum, id, seq; } PACKED;

static uint16_t ip_id;

uint16_t ip_checksum(const void *data, size_t len, uint32_t sum) {
    const uint8_t *p = data;
    for (; len > 1; p += 2, len -= 2) sum += (uint32_t)p[0] << 8 | p[1];
    if (len) sum += (uint32_t)p[0] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return htons((uint16_t)~sum);
}

bool ip_send(uint32_t dst, uint8_t proto, const void *payload, size_t len) {
    uint8_t packet[1500];
    if (len > sizeof(packet) - sizeof(struct ip_hdr)) return false;
    struct ip_hdr *h = (struct ip_hdr *)packet;
    *h = (struct ip_hdr){ 0x45, 0, htons((uint16_t)(sizeof(*h) + len)), htons(ip_id++), htons(0x4000), 64, proto, 0,
                          htonl(netif.ip), htonl(dst) };
    h->sum = ip_checksum(h, sizeof(*h), 0);
    memcpy(packet + sizeof(*h), payload, len);
    /* Same subnet: deliver directly; elsewhere: through the gateway. */
    uint32_t hop = dst;
    if (dst != 0xFFFFFFFF && netif.netmask && (dst & netif.netmask) != (netif.ip & netif.netmask)) hop = netif.gateway;
    return eth_send_ipv4(hop, packet, sizeof(*h) + len);
}

/* ---- UDP ---- */

#define UDP_BINDINGS 8
static struct { uint16_t port; udp_handler handler; } bindings[UDP_BINDINGS];

void udp_bind(uint16_t port, udp_handler handler) {
    for (int i = 0; i < UDP_BINDINGS; i++)
        if (!bindings[i].port) { bindings[i].port = port; bindings[i].handler = handler; return; }
}

void udp_unbind(uint16_t port) {
    for (int i = 0; i < UDP_BINDINGS; i++) if (bindings[i].port == port) bindings[i].port = 0;
}

bool udp_send(uint32_t dst, uint16_t sport, uint16_t dport, const void *data, size_t len) {
    uint8_t buf[1472 + sizeof(struct udp_hdr)];
    if (len > 1472) return false;
    struct udp_hdr *u = (struct udp_hdr *)buf;
    *u = (struct udp_hdr){ htons(sport), htons(dport), htons((uint16_t)(sizeof(*u) + len)), 0 }; /* checksum optional in IPv4 */
    memcpy(buf + sizeof(*u), data, len);
    return ip_send(dst, PROTO_UDP, buf, sizeof(*u) + len);
}

/* ---- ICMP echo (ping) ---- */

static struct { uint16_t seq; bool answered; struct waitqueue wait; } echo;
static int ping_once(uint32_t dst, uint32_t timeout_ms);

int net_ping(uint32_t dst, uint32_t timeout_ms) {
    static bool busy;
    while (busy) {
        mutex_unlock(&net_lock);
        thread_sleep_ms(20);
        mutex_lock(&net_lock);
    }
    busy = true;
    int r = ping_once(dst, timeout_ms);
    busy = false;
    return r;
}

static int ping_once(uint32_t dst, uint32_t timeout_ms) {
    struct icmp_echo e = { 8, 0, 0, htons(0x5052), htons(++echo.seq), };
    uint8_t buf[sizeof(e) + 32];
    memcpy(buf, &e, sizeof(e));
    for (int i = 0; i < 32; i++) buf[sizeof(e) + i] = (uint8_t)('a' + i % 26);
    ((struct icmp_echo *)buf)->sum = ip_checksum(buf, sizeof(buf), 0);
    uint64_t start = timer_uptime_ms(), deadline = start + timeout_ms, next_send = 0;
    echo.answered = false;
    while (!echo.answered) {
        uint64_t now = timer_uptime_ms();
        if (now >= deadline) return -PRIZMA_ETIMEDOUT;
        if (now >= next_send) { ip_send(dst, PROTO_ICMP, buf, sizeof(buf)); next_send = now + 500; } /* again if ARP was missing */
        mutex_unlock(&net_lock);
        uint64_t f = irq_save();
        waitqueue_sleep_timeout(&echo.wait, 20);
        irq_restore(f);
        mutex_lock(&net_lock);
    }
    return (int)(timer_uptime_ms() - start);
}

static void icmp_input(uint32_t src, const uint8_t *data, size_t len) {
    if (len < sizeof(struct icmp_echo)) return;
    struct icmp_echo e;
    memcpy(&e, data, sizeof(e));
    if (e.type == 8) {                 /* echo request: answer it */
        uint8_t reply[1472];
        if (len > sizeof(reply)) return;
        memcpy(reply, data, len);
        reply[0] = 0;
        reply[2] = reply[3] = 0;
        uint16_t sum = ip_checksum(reply, len, 0);
        memcpy(reply + 2, &sum, 2);
        ip_send(src, PROTO_ICMP, reply, len);
    } else if (e.type == 0 && ntohs(e.id) == 0x5052 && ntohs(e.seq) == echo.seq) {
        echo.answered = true;
        waitqueue_wake_all(&echo.wait);
    }
}

void ip_input(const uint8_t *packet, size_t len) {
    if (len < sizeof(struct ip_hdr)) return;
    struct ip_hdr h;
    memcpy(&h, packet, sizeof(h));
    size_t ihl = (size_t)(h.ver_ihl & 0x0F) * 4, total = ntohs(h.len);
    if ((h.ver_ihl >> 4) != 4 || ihl < sizeof(h) || total < ihl || total > len) return;
    if (ntohs(h.frag) & 0x3FFF) return;  /* fragments are not reassembled */
    uint32_t dst = ntohl(h.dst), src = ntohl(h.src);
    if (netif.ip && dst != netif.ip && dst != 0xFFFFFFFF) return;
    const uint8_t *payload = packet + ihl;
    size_t plen = total - ihl;
    if (h.proto == PROTO_ICMP) icmp_input(src, payload, plen);
    else if (h.proto == PROTO_TCP) tcp_input(src, dst, payload, plen);
    else if (h.proto == PROTO_UDP && plen >= sizeof(struct udp_hdr)) {
        struct udp_hdr u;
        memcpy(&u, payload, sizeof(u));
        size_t ulen = ntohs(u.len);
        if (ulen < sizeof(u) || ulen > plen) return;
        for (int i = 0; i < UDP_BINDINGS; i++)
            if (bindings[i].port && bindings[i].port == ntohs(u.dport))
                bindings[i].handler(src, ntohs(u.sport), payload + sizeof(u), ulen - sizeof(u));
    }
}
