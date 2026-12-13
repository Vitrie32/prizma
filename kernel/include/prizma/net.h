#pragma once
#include <prizma/types.h>
#include <prizma/abi.h>
#include <prizma/sched.h>

/* IPv4 networking: one interface (virtio-net), configured by DHCP.
 * All protocol state is protected by net_lock; a kernel thread ("net") polls the device
 * every timer tick, processes received frames and runs TCP timers. */

struct netif {
    bool present, up;
    uint8_t mac[6];
    uint32_t ip, netmask, gateway, dns;   /* host byte order */
    uint64_t rx, tx;
};
extern struct netif netif;
extern struct mutex net_lock;

/* byte order */
static inline uint16_t htons(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static inline uint16_t ntohs(uint16_t v) { return htons(v); }
static inline uint32_t htonl(uint32_t v) { return __builtin_bswap32(v); }
static inline uint32_t ntohl(uint32_t v) { return __builtin_bswap32(v); }

/* virtio_net.c */
bool netdev_init(void);
bool netdev_send(const void *frame, size_t len);
/* Calls handler for every received frame; returns how many. */
int netdev_poll(void (*handler)(const uint8_t *frame, size_t len));

/* eth.c: Ethernet + ARP */
void eth_input(const uint8_t *frame, size_t len);
/* Sends an IPv4 packet to next_hop (host order); false if the MAC is not known yet (an ARP request went out). */
bool eth_send_ipv4(uint32_t next_hop, const void *packet, size_t len);

/* ip.c: IPv4, ICMP, UDP */
uint16_t ip_checksum(const void *data, size_t len, uint32_t initial);
void ip_input(const uint8_t *packet, size_t len);
bool ip_send(uint32_t dst, uint8_t proto, const void *payload, size_t len);
bool udp_send(uint32_t dst, uint16_t sport, uint16_t dport, const void *data, size_t len);
typedef void (*udp_handler)(uint32_t src, uint16_t sport, const uint8_t *data, size_t len);
void udp_bind(uint16_t port, udp_handler handler);
void udp_unbind(uint16_t port);
int net_ping(uint32_t dst, uint32_t timeout_ms);

/* dhcp.c, dns.c */
void dhcp_start(void);
void dhcp_tick(uint64_t now_ms);
int dns_resolve(const char *name, uint32_t *ip);

/* tcp.c */
struct tcp_conn;
void tcp_input(uint32_t src, uint32_t dst, const uint8_t *seg, size_t len);
void tcp_tick(uint64_t now_ms);
struct tcp_conn *tcp_open(void);
int tcp_connect(struct tcp_conn *c, uint32_t ip, uint16_t port, uint32_t timeout_ms);
int64_t tcp_read(struct tcp_conn *c, void *buf, size_t len);   /* blocks; 0 = peer closed */
int64_t tcp_write(struct tcp_conn *c, const void *buf, size_t len);
uint16_t tcp_poll_events(struct tcp_conn *c);                   /* PRIZMA_POLL_* ready now */
void tcp_close(struct tcp_conn *c);                              /* releases the caller's reference */

void net_init(void);
