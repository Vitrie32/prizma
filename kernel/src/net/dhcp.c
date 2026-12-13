#include <prizma/net.h>
#include <prizma/cpu.h>
#include <prizma/lib.h>
#include <prizma/log.h>

/* DHCP client: DISCOVER -> OFFER -> REQUEST -> ACK, retried every two seconds until it works. */

#define DHCP_MAGIC 0x63825363

struct dhcp_msg {
    uint8_t op, htype, hlen, hops;
    uint32_t xid;
    uint16_t secs, flags;
    uint32_t ciaddr, yiaddr, siaddr, giaddr;
    uint8_t chaddr[16], sname[64], file[128];
    uint32_t magic;
    uint8_t options[312];
} PACKED;

static uint32_t xid, offered, server;
static enum { IDLE, DISCOVERING, REQUESTING, BOUND } state;
static uint64_t retry_at;

static void send_msg(uint8_t type) {
    struct dhcp_msg m;
    memset(&m, 0, sizeof(m));
    m.op = 1; m.htype = 1; m.hlen = 6;
    m.xid = htonl(xid);
    m.flags = htons(0x8000); /* ask for broadcast replies: we have no address yet */
    memcpy(m.chaddr, netif.mac, 6);
    m.magic = htonl(DHCP_MAGIC);
    uint8_t *o = m.options;
    *o++ = 53; *o++ = 1; *o++ = type;
    if (type == 3) {
        uint32_t ip = htonl(offered), sid = htonl(server);
        *o++ = 50; *o++ = 4; memcpy(o, &ip, 4); o += 4;
        *o++ = 54; *o++ = 4; memcpy(o, &sid, 4); o += 4;
    }
    *o++ = 55; *o++ = 3; *o++ = 1; *o++ = 3; *o++ = 6; /* want: netmask, router, DNS */
    *o++ = 255;
    udp_send(0xFFFFFFFF, 68, 67, &m, sizeof(m));
}

static void handle(uint32_t src, uint16_t sport, const uint8_t *data, size_t len) {
    UNUSED(src);
    if (sport != 67 || len < offsetof(struct dhcp_msg, options)) return;
    const struct dhcp_msg *m = (const void *)data;
    if (m->op != 2 || ntohl(m->xid) != xid || ntohl(m->magic) != DHCP_MAGIC) return;
    uint8_t type = 0;
    uint32_t mask = 0, router = 0, dns = 0, sid = 0;
    const uint8_t *o = m->options, *end = data + len;
    while (o < end && *o != 255) {
        if (*o == 0) { o++; continue; }
        if (o + 2 > end || o + 2 + o[1] > end) break;
        uint8_t code = o[0], n = o[1];
        const uint8_t *v = o + 2;
        uint32_t word = 0;
        if (n >= 4) { memcpy(&word, v, 4); word = ntohl(word); }
        if (code == 53 && n >= 1) type = v[0];
        else if (code == 1 && n >= 4) mask = word;
        else if (code == 3 && n >= 4) router = word;
        else if (code == 6 && n >= 4) dns = word;
        else if (code == 54 && n >= 4) sid = word;
        o += 2 + n;
    }
    if (type == 2 && state == DISCOVERING) {          /* OFFER */
        offered = ntohl(m->yiaddr);
        server = sid;
        state = REQUESTING;
        send_msg(3);
        retry_at = 0;
    } else if (type == 5 && state == REQUESTING) {    /* ACK */
        netif.ip = ntohl(m->yiaddr);
        netif.netmask = mask ? mask : 0xFFFFFF00;
        netif.gateway = router;
        netif.dns = dns ? dns : router;
        netif.up = true;
        state = BOUND;
        LOG_OK("Network up: %u.%u.%u.%u, gateway %u.%u.%u.%u", netif.ip >> 24, (netif.ip >> 16) & 255,
               (netif.ip >> 8) & 255, netif.ip & 255, router >> 24, (router >> 16) & 255, (router >> 8) & 255, router & 255);
        eth_send_ipv4(netif.gateway, "", 0); /* warm the ARP cache for the gateway; the empty packet is dropped */
    } else if (type == 6) {                           /* NAK: start over */
        state = DISCOVERING;
        retry_at = 0;
    }
}

void dhcp_start(void) {
    xid = (uint32_t)rdtsc();
    udp_bind(68, handle);
    state = DISCOVERING;
    retry_at = 0;
}

void dhcp_tick(uint64_t now) {
    if (state == BOUND || state == IDLE || now < retry_at) return;
    retry_at = now + 2000;
    send_msg(state == DISCOVERING ? 1 : 3);
}
