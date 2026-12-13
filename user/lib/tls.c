/* TLS client on top of BearSSL: full certificate validation against the bundled Mozilla root
 * store (tls_anchors.c), SNI, TLS 1.0-1.2 with the modern cipher suites BearSSL enables. */
#include "tls.h"
#include <bearssl.h>
#include <prizma.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const br_x509_trust_anchor TAs[];
#define TAs_NUM 113

struct tls {
    br_ssl_client_context cc;
    br_x509_minimal_context xc;
    br_sslio_context io;
    int fd;
    unsigned char buf[BR_SSL_BUFSIZE_BIDI];
};

static int sock_read(void *ctx, unsigned char *buf, size_t len) {
    int64_t n = read(*(int *)ctx, buf, len);
    return n > 0 ? (int)n : -1;
}

static int sock_write(void *ctx, const unsigned char *buf, size_t len) {
    int64_t n = write(*(int *)ctx, buf, len);
    return n > 0 ? (int)n : -1;
}

/* Seed material: RDRAND when the CPU has it, mixed with timestamp-counter jitter. */
static void gather_entropy(unsigned char out[64]) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    bool rdrand = c & (1u << 30);
    for (int i = 0; i < 64; i += 8) {
        uint64_t v = 0;
        if (rdrand) {
            unsigned char ok = 0;
            for (int tries = 0; tries < 10 && !ok; tries++) __asm__ volatile("rdrand %0; setc %1" : "=r"(v), "=qm"(ok));
        }
        uint32_t lo, hi;
        for (int k = 0; k < 16; k++) {
            __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
            v = (v << 5 | v >> 59) ^ ((uint64_t)hi << 32 | lo);
            yield();
        }
        memcpy(out + i, &v, 8);
    }
}

/* Days since January 1st of year 0 (proleptic Gregorian), as BearSSL's validator expects. */
static uint32_t days_since_year0(unsigned y, unsigned m, unsigned d) {
    static const unsigned before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    uint32_t days = 365u * y + (y ? (y - 1) / 4 - (y - 1) / 100 + (y - 1) / 400 + 1 : 0);
    return days + before[(m - 1) % 12] + (m > 2 && leap) + d - 1;
}

static void describe(int err, char *error, size_t esize) {
    switch (err) {
    case BR_ERR_X509_EXPIRED: snprintf(error, esize, "Sitenin güvenlik sertifikasının süresi dolmuş"); break;
    case BR_ERR_X509_BAD_SERVER_NAME: snprintf(error, esize, "Güvenlik sertifikası bu siteye ait değil"); break;
    case BR_ERR_X509_NOT_TRUSTED: snprintf(error, esize, "Güvenlik sertifikası tanınan bir kuruluştan değil"); break;
    case BR_ERR_IO: snprintf(error, esize, "Güvenli bağlantı sırasında sunucu bağlantıyı kesti"); break;
    default:
        if (err >= BR_ERR_X509_OK) snprintf(error, esize, "Güvenlik sertifikası doğrulanamadı (kod %d)", err);
        else snprintf(error, esize, "Güvenli bağlantı kurulamadı (kod %d)", err);
    }
}

struct tls *tls_connect(int fd, const char *host, char *error, size_t esize) {
    struct tls *t = malloc(sizeof(*t));
    if (!t) { snprintf(error, esize, "Bellek yetmedi"); return NULL; }
    t->fd = fd;
    br_ssl_client_init_full(&t->cc, &t->xc, TAs, TAs_NUM);
    br_ssl_engine_set_buffer(&t->cc.eng, t->buf, sizeof(t->buf), 1);

    unsigned char seed[64];
    gather_entropy(seed);
    br_ssl_engine_inject_entropy(&t->cc.eng, seed, sizeof(seed));

    struct prizma_time now;
    if (!wall_time(&now))
        br_x509_minimal_set_time(&t->xc, days_since_year0(now.year, now.month, now.day),
                                 (uint32_t)now.hour * 3600 + now.minute * 60u + now.second);

    if (!br_ssl_client_reset(&t->cc, host, 0)) {
        describe(br_ssl_engine_last_error(&t->cc.eng), error, esize);
        free(t);
        return NULL;
    }
    br_sslio_init(&t->io, &t->cc.eng, sock_read, &t->fd, sock_write, &t->fd);
    /* Run the handshake now so certificate problems are reported here, not on the first read. */
    if (br_sslio_flush(&t->io) < 0 || br_ssl_engine_current_state(&t->cc.eng) == BR_SSL_CLOSED) {
        describe(br_ssl_engine_last_error(&t->cc.eng), error, esize);
        free(t);
        return NULL;
    }
    return t;
}

int64_t tls_read(struct tls *t, void *buf, size_t len) {
    int n = br_sslio_read(&t->io, buf, len);
    if (n > 0) return n;
    /* Many servers close the TCP connection without a TLS close_notify; treat that as the end. */
    int err = br_ssl_engine_last_error(&t->cc.eng);
    return err == BR_ERR_OK || err == BR_ERR_IO ? 0 : -1;
}

int64_t tls_write(struct tls *t, const void *buf, size_t len) {
    if (br_sslio_write_all(&t->io, buf, len) < 0 || br_sslio_flush(&t->io) < 0) return -1;
    return (int64_t)len;
}

void tls_free(struct tls *t) {
    if (br_ssl_engine_current_state(&t->cc.eng) != BR_SSL_CLOSED) br_sslio_close(&t->io);
    free(t);
}
