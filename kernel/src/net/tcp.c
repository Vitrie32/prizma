#include <prizma/net.h>
#include <prizma/cpu.h>
#include <prizma/drivers.h>
#include <prizma/lib.h>
#include <prizma/mm.h>
#include <prizma/proc.h>

/* TCP client connections (no listening sockets yet).
 * - In-order receive only: a segment that is not exactly next is dropped and re-acknowledged;
 *   the sender retransmits it.
 * - Go-back-N retransmission with an exponential timeout.
 * - Every connection has 64 KiB send and receive rings. All of it runs under net_lock. */

#define RING 65536
#define MSS 1460
#define RTO_MIN 250
#define RTO_MAX 8000
#define MAX_RETRIES 10

#define F_FIN 0x01
#define F_SYN 0x02
#define F_RST 0x04
#define F_PSH 0x08
#define F_ACK 0x10

enum state { CLOSED, SYN_SENT, ESTABLISHED, FIN_WAIT_1, FIN_WAIT_2, CLOSE_WAIT, LAST_ACK, TIME_WAIT };

struct tcp_hdr {
    uint16_t sport, dport;
    uint32_t seq, ack;
    uint8_t off, flags;
    uint16_t window, sum, urgent;
} PACKED;

struct tcp_conn {
    enum state state;
    uint32_t rip;
    uint16_t lport, rport;
    uint32_t snd_una, snd_nxt, snd_wnd, iss;
    uint32_t rcv_nxt;
    uint8_t *snd, *rcv;       /* rings */
    uint32_t snd_len;         /* bytes in snd starting at snd_una (sent or not) */
    uint32_t rcv_head, rcv_len;
    bool fin_queued, fin_sent, fin_rcvd, user_closed;
    int error;
    uint32_t rto, retries;
    uint64_t rto_at, time_wait_until;
    struct waitqueue wait;
    struct tcp_conn *next;
};

static struct tcp_conn *conns;
static uint16_t next_port;

static bool seq_lt(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }
static bool seq_le(uint32_t a, uint32_t b) { return (int32_t)(a - b) <= 0; }

static void wake(struct tcp_conn *c) { waitqueue_wake_all(&c->wait); waitqueue_wake_all(&poll_waiters); }

static uint16_t window_of(struct tcp_conn *c) {
    uint32_t free = RING - c->rcv_len;
    return (uint16_t)(free > 65535 ? 65535 : free);
}

static void send_segment(struct tcp_conn *c, uint32_t seq, uint8_t flags, const uint8_t *data, size_t len) {
    uint8_t buf[sizeof(struct tcp_hdr) + 4 + MSS];
    size_t hlen = sizeof(struct tcp_hdr) + ((flags & F_SYN) ? 4 : 0);
    struct tcp_hdr *h = (struct tcp_hdr *)buf;
    *h = (struct tcp_hdr){ htons(c->lport), htons(c->rport), htonl(seq), htonl((flags & F_ACK) ? c->rcv_nxt : 0),
                           (uint8_t)((hlen / 4) << 4), flags, htons(window_of(c)), 0, 0 };
    if (flags & F_SYN) { buf[20] = 2; buf[21] = 4; buf[22] = MSS >> 8; buf[23] = MSS & 255; } /* MSS option */
    if (len) memcpy(buf + hlen, data, len);
    /* Checksum over the pseudo-header (addresses, protocol, length) and the segment. */
    uint32_t src = netif.ip, dst = c->rip, sum = 0;
    sum += src >> 16; sum += src & 0xFFFF; sum += dst >> 16; sum += dst & 0xFFFF;
    sum += 6; sum += (uint32_t)(hlen + len);
    h->sum = ip_checksum(buf, hlen + len, sum);
    ip_send(c->rip, 6, buf, hlen + len);
}

static void send_ack(struct tcp_conn *c) { send_segment(c, c->snd_nxt, F_ACK, NULL, 0); }

/* Sends whatever the peer's window allows, starting at snd_nxt; then a FIN once all data is out. */
static void output(struct tcp_conn *c) {
    if (c->state != ESTABLISHED && c->state != CLOSE_WAIT && c->state != FIN_WAIT_1 && c->state != LAST_ACK) return;
    uint32_t window = c->snd_wnd ? c->snd_wnd : 1; /* probe a closed window with one byte */
    for (;;) {
        uint32_t sent = c->snd_nxt - c->snd_una;
        if (sent >= c->snd_len || sent >= window) break;
        uint32_t n = c->snd_len - sent;
        if (n > window - sent) n = window - sent;
        if (n > MSS) n = MSS;
        uint8_t chunk[MSS];
        for (uint32_t i = 0; i < n; i++) chunk[i] = c->snd[(c->snd_una + sent + i) % RING];
        send_segment(c, c->snd_nxt, F_ACK | F_PSH, chunk, n);
        c->snd_nxt += n;
        if (!c->rto_at) c->rto_at = timer_uptime_ms() + c->rto;
    }
    if (c->fin_queued && !c->fin_sent && c->snd_nxt - c->snd_una == c->snd_len) {
        send_segment(c, c->snd_nxt, F_FIN | F_ACK, NULL, 0);
        c->snd_nxt++;
        c->fin_sent = true;
        c->state = c->state == CLOSE_WAIT ? LAST_ACK : FIN_WAIT_1;
        if (!c->rto_at) c->rto_at = timer_uptime_ms() + c->rto;
    }
}

static void destroy(struct tcp_conn *c) {
    for (struct tcp_conn **pp = &conns; *pp; pp = &(*pp)->next)
        if (*pp == c) { *pp = c->next; break; }
    kfree(c->snd);
    kfree(c->rcv);
    kfree(c);
}

static void fail(struct tcp_conn *c, int error) {
    c->error = error;
    c->state = CLOSED;
    wake(c);
}

static void send_rst(uint32_t to, uint16_t sport, uint16_t dport, uint32_t seq, uint32_t ack, bool with_ack) {
    struct tcp_conn tmp = { .rip = to, .lport = sport, .rport = dport, .rcv_nxt = ack };
    send_segment(&tmp, seq, F_RST | (with_ack ? F_ACK : 0), NULL, 0);
}

void tcp_input(uint32_t src, uint32_t dst, const uint8_t *seg, size_t len) {
    UNUSED(dst);
    if (len < sizeof(struct tcp_hdr)) return;
    struct tcp_hdr h;
    memcpy(&h, seg, sizeof(h));
    size_t hlen = (size_t)(h.off >> 4) * 4;
    if (hlen < sizeof(h) || hlen > len) return;
    uint16_t sport = ntohs(h.sport), dport = ntohs(h.dport);
    uint32_t seq = ntohl(h.seq), ack = ntohl(h.ack);
    const uint8_t *data = seg + hlen;
    uint32_t dlen = (uint32_t)(len - hlen);

    struct tcp_conn *c = conns;
    while (c && !(c->rip == src && c->rport == sport && c->lport == dport)) c = c->next;
    if (!c || c->state == CLOSED) {
        if (!(h.flags & F_RST)) {
            if (h.flags & F_ACK) send_rst(src, dport, sport, ack, 0, false);
            else send_rst(src, dport, sport, 0, seq + dlen + ((h.flags & F_SYN) ? 1 : 0), true);
        }
        return;
    }

    if (h.flags & F_RST) {
        fail(c, c->state == SYN_SENT ? -PRIZMA_ECONNREFUSED : -PRIZMA_ECONNRESET);
        return;
    }

    if (c->state == SYN_SENT) {
        if ((h.flags & (F_SYN | F_ACK)) == (F_SYN | F_ACK) && ack == c->iss + 1) {
            c->rcv_nxt = seq + 1;
            c->snd_una = c->snd_nxt = ack;
            c->snd_wnd = ntohs(h.window);
            c->state = ESTABLISHED;
            c->rto_at = 0;
            c->retries = 0;
            send_ack(c);
            wake(c);
        }
        return;
    }

    /* ACK processing */
    if ((h.flags & F_ACK) && seq_lt(c->snd_una, ack) && seq_le(ack, c->snd_nxt)) {
        uint32_t acked = ack - c->snd_una;
        if (c->fin_sent && ack == c->snd_nxt) acked--; /* the FIN takes a sequence number, not a byte */
        if (acked > c->snd_len) acked = c->snd_len;
        c->snd_len -= acked;
        c->snd_una = ack;
        c->retries = 0;
        c->rto = c->rto > RTO_MIN * 2 ? c->rto / 2 : RTO_MIN;
        c->rto_at = c->snd_una == c->snd_nxt ? 0 : timer_uptime_ms() + c->rto;
        if (c->fin_sent && ack == c->snd_nxt) {
            if (c->state == FIN_WAIT_1) c->state = FIN_WAIT_2;
            else if (c->state == LAST_ACK) { c->state = CLOSED; wake(c); }
        }
        wake(c);
    }
    if (h.flags & F_ACK) c->snd_wnd = ntohs(h.window);

    /* Data and FIN, in order only */
    bool fin = h.flags & F_FIN;
    if (dlen || fin) {
        if (seq != c->rcv_nxt || c->fin_rcvd) { send_ack(c); return; }
        uint32_t room = RING - c->rcv_len, take = dlen < room ? dlen : room;
        for (uint32_t i = 0; i < take; i++) c->rcv[(c->rcv_head + c->rcv_len + i) % RING] = data[i];
        c->rcv_len += take;
        c->rcv_nxt += take;
        if (fin && take == dlen) {
            c->rcv_nxt++;
            c->fin_rcvd = true;
            if (c->state == ESTABLISHED) c->state = CLOSE_WAIT;
            else if (c->state == FIN_WAIT_1 || c->state == FIN_WAIT_2) {
                c->state = TIME_WAIT;
                c->time_wait_until = timer_uptime_ms() + 2000;
                c->rto_at = 0;
            }
        }
        send_ack(c);
        wake(c);
    }
    output(c);
}

void tcp_tick(uint64_t now) {
    for (struct tcp_conn *c = conns, *next; c; c = next) {
        next = c->next;
        /* TIME_WAIT ends after its short wait; a closed-by-us connection whose peer never sends
         * its FIN is given up after the same deadline. */
        if ((c->state == TIME_WAIT || c->user_closed) && c->time_wait_until && now >= c->time_wait_until) c->state = CLOSED;
        if (c->state == CLOSED) { if (c->user_closed) destroy(c); continue; }
        if (!c->rto_at || now < c->rto_at) continue;
        if (++c->retries > MAX_RETRIES) { fail(c, -PRIZMA_ETIMEDOUT); continue; }
        c->rto = c->rto * 2 > RTO_MAX ? RTO_MAX : c->rto * 2;
        c->rto_at = now + c->rto;
        if (c->state == SYN_SENT) {
            send_segment(c, c->iss, F_SYN, NULL, 0);
        } else {
            /* Go back to the oldest unacknowledged byte and send everything again. */
            c->snd_nxt = c->snd_una;
            if (c->fin_sent) { c->fin_sent = false; if (c->state == FIN_WAIT_1) c->state = ESTABLISHED; else if (c->state == LAST_ACK) c->state = CLOSE_WAIT; }
            output(c);
        }
    }
}

struct tcp_conn *tcp_open(void) {
    struct tcp_conn *c = kzalloc(sizeof(*c));
    if (!c) return NULL;
    c->snd = kmalloc(RING);
    c->rcv = kmalloc(RING);
    if (!c->snd || !c->rcv) { kfree(c->snd); kfree(c->rcv); kfree(c); return NULL; }
    c->rto = 1000;
    c->next = conns;
    conns = c;
    return c;
}

/* Sleeps on the connection with the lock released; returns false if the process was killed. */
static bool wait_on(struct tcp_conn *c, uint64_t ms) {
    mutex_unlock(&net_lock);
    uint64_t f = irq_save();
    waitqueue_sleep_timeout(&c->wait, ms);
    irq_restore(f);
    mutex_lock(&net_lock);
    struct process *p = process_current();
    return !(p && p->killed);
}

int tcp_connect(struct tcp_conn *c, uint32_t ip, uint16_t port, uint32_t timeout_ms) {
    if (!netif.up) return -PRIZMA_ENETDOWN;
    if (c->state != CLOSED) return -PRIZMA_EINVAL;
    if (!next_port) next_port = (uint16_t)(49152 + (rdtsc() & 0x3FFF));
    c->rip = ip;
    c->rport = port;
    c->lport = next_port++;
    if (next_port < 49152) next_port = 49152;
    c->iss = (uint32_t)rdtsc();
    c->snd_una = c->iss;
    c->snd_nxt = c->iss + 1;
    c->state = SYN_SENT;
    c->error = 0;
    send_segment(c, c->iss, F_SYN, NULL, 0);
    c->rto_at = timer_uptime_ms() + 500; /* the first SYN may only trigger ARP */
    c->rto = 500;
    uint64_t deadline = timer_uptime_ms() + timeout_ms;
    while (c->state == SYN_SENT) {
        if (timer_uptime_ms() >= deadline) { c->state = CLOSED; return -PRIZMA_ETIMEDOUT; }
        if (!wait_on(c, 20)) { c->state = CLOSED; return -PRIZMA_ETIMEDOUT; }
    }
    return c->state == ESTABLISHED ? 0 : (c->error ? c->error : -PRIZMA_ECONNREFUSED);
}

int64_t tcp_read(struct tcp_conn *c, void *buf, size_t len) {
    while (!c->rcv_len) {
        if (c->fin_rcvd) return 0;
        if (c->error) return c->error;
        if (c->state == CLOSED) return 0;
        if (!wait_on(c, 50)) return 0;
    }
    size_t n = len < c->rcv_len ? len : c->rcv_len;
    for (size_t i = 0; i < n; i++) ((uint8_t *)buf)[i] = c->rcv[(c->rcv_head + i) % RING];
    bool was_full = window_of(c) < MSS;
    c->rcv_head = (uint32_t)((c->rcv_head + n) % RING);
    c->rcv_len -= (uint32_t)n;
    if (was_full) send_ack(c); /* tell the peer the window opened again */
    return (int64_t)n;
}

int64_t tcp_write(struct tcp_conn *c, const void *buf, size_t len) {
    size_t done = 0;
    while (done < len) {
        if (c->error) return done ? (int64_t)done : c->error;
        if (c->state != ESTABLISHED && c->state != CLOSE_WAIT) return done ? (int64_t)done : -PRIZMA_EPIPE;
        uint32_t room = RING - c->snd_len;
        if (!room) { if (!wait_on(c, 50)) break; continue; }
        size_t n = len - done < room ? len - done : room;
        for (size_t i = 0; i < n; i++) c->snd[(c->snd_una + c->snd_len + i) % RING] = ((const uint8_t *)buf)[done + i];
        c->snd_len += (uint32_t)n;
        done += n;
        output(c);
    }
    return (int64_t)done;
}

uint16_t tcp_poll_events(struct tcp_conn *c) {
    uint16_t ev = 0;
    if (c->rcv_len || c->fin_rcvd || c->error || c->state == CLOSED) ev |= PRIZMA_POLL_IN;
    if (c->snd_len < RING && (c->state == ESTABLISHED || c->state == CLOSE_WAIT)) ev |= PRIZMA_POLL_OUT;
    return ev;
}

void tcp_close(struct tcp_conn *c) {
    c->user_closed = true;
    c->time_wait_until = timer_uptime_ms() + 30000;
    if (c->state == ESTABLISHED || c->state == CLOSE_WAIT) {
        c->fin_queued = true;
        output(c);
    } else if (c->state == SYN_SENT) {
        c->state = CLOSED;
    }
    /* The connection lingers until the FIN exchange finishes; tcp_tick frees it once CLOSED. */
    if (c->state == CLOSED) destroy(c);
}
