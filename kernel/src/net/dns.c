#include <prizma/net.h>
#include <prizma/cpu.h>
#include <prizma/drivers.h>
#include <prizma/lib.h>

/* DNS A-record lookups over UDP with a small cache. Names may also be dotted addresses. */

#define CACHE 32
static struct { char name[128]; uint32_t ip; uint64_t expires; } cache[CACHE];
static unsigned cache_next;

static struct { uint16_t id, port; bool done; int result; uint32_t ip; uint32_t ttl; struct waitqueue wait; } q;

static bool parse_dotted(const char *s, uint32_t *ip) {
    uint32_t v = 0;
    for (int part = 0; part < 4; part++) {
        if (*s < '0' || *s > '9') return false;
        uint32_t n = 0;
        while (*s >= '0' && *s <= '9') { n = n * 10 + (uint32_t)(*s++ - '0'); if (n > 255) return false; }
        v = v << 8 | n;
        if (part < 3 && *s++ != '.') return false;
    }
    if (*s) return false;
    *ip = v;
    return true;
}

/* Skips a (possibly compressed) name; returns the offset after it, or 0 if malformed. */
static size_t skip_name(const uint8_t *m, size_t len, size_t off) {
    for (int guard = 0; off < len && guard < 128; guard++) {
        uint8_t l = m[off];
        if (l == 0) return off + 1;
        if ((l & 0xC0) == 0xC0) return off + 2 <= len ? off + 2 : 0;
        off += 1 + l;
    }
    return 0;
}

static void handle(uint32_t src, uint16_t sport, const uint8_t *m, size_t len) {
    UNUSED(src);
    if (sport != 53 || len < 12 || q.done) return;
    uint16_t id = (uint16_t)(m[0] << 8 | m[1]);
    if (id != q.id) return;
    q.done = true;
    q.result = -PRIZMA_ENOENT;
    uint16_t qd = (uint16_t)(m[4] << 8 | m[5]), an = (uint16_t)(m[6] << 8 | m[7]);
    size_t off = 12;
    for (int i = 0; i < qd && off; i++) { off = skip_name(m, len, off); if (off) off += 4; }
    for (int i = 0; i < an && off && off < len; i++) {
        off = skip_name(m, len, off);
        if (!off || off + 10 > len) break;
        uint16_t type = (uint16_t)(m[off] << 8 | m[off + 1]), rdlen = (uint16_t)(m[off + 8] << 8 | m[off + 9]);
        uint32_t ttl = (uint32_t)m[off + 4] << 24 | (uint32_t)m[off + 5] << 16 | (uint32_t)m[off + 6] << 8 | m[off + 7];
        off += 10;
        if (off + rdlen > len) break;
        if (type == 1 && rdlen == 4) {  /* the first A record wins; CNAMEs before it are skipped */
            q.ip = (uint32_t)m[off] << 24 | (uint32_t)m[off + 1] << 16 | (uint32_t)m[off + 2] << 8 | m[off + 3];
            q.ttl = ttl;
            q.result = 0;
            break;
        }
        off += rdlen;
    }
    waitqueue_wake_all(&q.wait);
}

static int query(const char *name, uint32_t *ip, uint64_t now);

int dns_resolve(const char *name, uint32_t *ip) {
    if (parse_dotted(name, ip)) return 0;
    size_t n = strlen(name);
    if (!n || n >= sizeof(cache[0].name)) return -PRIZMA_EINVAL;
    uint64_t now = timer_uptime_ms();
    for (int i = 0; i < CACHE; i++)
        if (!strcmp(cache[i].name, name) && cache[i].expires > now) { *ip = cache[i].ip; return 0; }
    if (!netif.up) return -PRIZMA_ENETDOWN;
    /* One query at a time: the reply matching state is shared. */
    static bool busy;
    while (busy) {
        mutex_unlock(&net_lock);
        thread_sleep_ms(20);
        mutex_lock(&net_lock);
    }
    busy = true;
    int r = query(name, ip, now);
    busy = false;
    return r;
}

static int query(const char *name, uint32_t *ip, uint64_t now) {

    uint8_t msg[300];
    size_t len = 12;
    memset(msg, 0, 12);
    q.id = (uint16_t)rdtsc();
    msg[0] = (uint8_t)(q.id >> 8); msg[1] = (uint8_t)q.id;
    msg[2] = 0x01;                 /* recursion desired */
    msg[5] = 1;                    /* one question */
    for (const char *label = name; *label;) {
        const char *dot = label;
        while (*dot && *dot != '.') dot++;
        size_t l = (size_t)(dot - label);
        if (!l || l > 63 || len + l + 6 > sizeof(msg)) return -PRIZMA_EINVAL;
        msg[len++] = (uint8_t)l;
        memcpy(msg + len, label, l);
        len += l;
        label = *dot ? dot + 1 : dot;
    }
    msg[len++] = 0;
    msg[len++] = 0; msg[len++] = 1;  /* type A */
    msg[len++] = 0; msg[len++] = 1;  /* class IN */

    q.port = (uint16_t)(49152 + (rdtsc() & 0x3FFF));
    q.done = false;
    udp_bind(q.port, handle);
    uint64_t deadline = now + 5000, next_send = 0;
    while (!q.done && timer_uptime_ms() < deadline) {
        if (timer_uptime_ms() >= next_send) { udp_send(netif.dns, q.port, 53, msg, len); next_send = timer_uptime_ms() + 1000; }
        mutex_unlock(&net_lock);
        uint64_t f = irq_save();
        waitqueue_sleep_timeout(&q.wait, 20);
        irq_restore(f);
        mutex_lock(&net_lock);
    }
    udp_unbind(q.port);
    if (!q.done) return -PRIZMA_ETIMEDOUT;
    if (q.result) return q.result;
    unsigned slot = cache_next++ % CACHE;
    strncpy(cache[slot].name, name, sizeof(cache[slot].name) - 1);
    cache[slot].ip = q.ip;
    cache[slot].expires = now + (uint64_t)(q.ttl < 60 ? 60 : q.ttl > 3600 ? 3600 : q.ttl) * 1000;
    *ip = q.ip;
    return 0;
}
