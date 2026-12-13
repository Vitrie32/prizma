/* The rest of the C library that the JavaScript engine needs: errno, abort, qsort, time. */
#include <prizma.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

int errno;

_Noreturn void abort(void) {
    static const char msg[] = "abort() çağrıldı\n";
    write(2, msg, sizeof(msg) - 1);
    exit(134);
}

_Noreturn void __assert_fail(const char *expr, const char *file, int line) {
    fprintf(stderr, "Doğrulama hatası: %s (%s:%d)\n", expr, file, line);
    abort();
}

/* Heap sort: no recursion and no allocation, so it is safe when the comparator re-enters the
 * interpreter or memory is short. */
static void swap_bytes(char *a, char *b, size_t size) {
    while (size--) { char t = *a; *a++ = *b; *b++ = t; }
}

static void sift_down(char *base, size_t size, size_t root, size_t count,
                      int (*cmp)(const void *, const void *)) {
    for (;;) {
        size_t child = 2 * root + 1;
        if (child >= count) return;
        if (child + 1 < count && cmp(base + child * size, base + (child + 1) * size) < 0) child++;
        if (cmp(base + root * size, base + child * size) >= 0) return;
        swap_bytes(base + root * size, base + child * size, size);
        root = child;
    }
}

void qsort(void *base, size_t count, size_t size, int (*cmp)(const void *, const void *)) {
    char *p = base;
    if (count < 2) return;
    for (size_t i = count / 2; i-- > 0;) sift_down(p, size, i, count, cmp);
    for (size_t end = count - 1; end > 0; end--) {
        swap_bytes(p, p + end * size, size);
        sift_down(p, size, 0, end, cmp);
    }
}

int abs(int v) { return v < 0 ? -v : v; }
long labs(long v) { return v < 0 ? -v : v; }

char *strrchr(const char *s, int c) {
    const char *last = NULL;
    for (;; s++) {
        if (*s == (char)c) last = s;
        if (!*s) return (char *)last;
    }
}

void *memchr(const void *s, int c, size_t n) {
    const unsigned char *p = s;
    for (; n; n--, p++)
        if (*p == (unsigned char)c) return (void *)p;
    return NULL;
}

/* ---- time ---- */

/* Days since 1970-01-01 of a proleptic Gregorian date (month 1-12). */
static int64_t days_from_civil(int64_t y, int m, int d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static struct tm *civil_from_time(time_t t, struct tm *out) {
    int64_t days = t / 86400, rest = t % 86400;
    if (rest < 0) { rest += 86400; days--; }
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int month = (int)(mp < 10 ? mp + 3 : mp - 9);
    int64_t year = yoe + era * 400 + (month <= 2);
    out->tm_sec = (int)(rest % 60);
    out->tm_min = (int)(rest / 60 % 60);
    out->tm_hour = (int)(rest / 3600);
    out->tm_mday = (int)(doy - (153 * mp + 2) / 5 + 1);
    out->tm_mon = month - 1;
    out->tm_year = (int)(year - 1900);
    out->tm_wday = (int)((days % 7 + 11) % 7);   /* 1970-01-01 was a Thursday */
    out->tm_yday = (int)(days - days_from_civil(year, 1, 1));
    out->tm_isdst = 0;
    out->tm_gmtoff = 0;
    out->tm_zone = "UTC";
    return out;
}

struct tm *gmtime_r(const time_t *t, struct tm *out) { return civil_from_time(*t, out); }
struct tm *localtime_r(const time_t *t, struct tm *out) { return civil_from_time(*t, out); }

struct tm *gmtime(const time_t *t) {
    static struct tm buf;
    return gmtime_r(t, &buf);
}

struct tm *localtime(const time_t *t) {
    static struct tm buf;
    return localtime_r(t, &buf);
}

time_t timegm(struct tm *tm) {
    /* Out-of-range months carry into the year, the other fields are linear. */
    int64_t month = tm->tm_mon, year = tm->tm_year + 1900;
    year += month >= 0 ? month / 12 : -((11 - month) / 12);
    month = ((month % 12) + 12) % 12;
    time_t t = days_from_civil(year, (int)month + 1, 1) * 86400 + (int64_t)(tm->tm_mday - 1) * 86400 +
               tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec;
    civil_from_time(t, tm);
    return t;
}

time_t mktime(struct tm *tm) { return timegm(tm); }

static time_t rtc_seconds(void) {
    struct prizma_time now;
    if (wall_time(&now) < 0) return 0;
    return days_from_civil(now.year, now.month, now.day) * 86400 + now.hour * 3600 + now.minute * 60 + now.second;
}

/* The RTC ticks in whole seconds; the uptime counter supplies the milliseconds. The fraction
 * restarts at each newly seen second and never reaches 1000, so the clock does not go back. */
static int64_t wall_millis(void) {
    static time_t last_second = -1;
    static int64_t second_seen_at;
    time_t sec = rtc_seconds();
    int64_t up = uptime();
    if (sec != last_second) { last_second = sec; second_seen_at = up; }
    int64_t frac = up - second_seen_at;
    return sec * 1000 + (frac > 999 ? 999 : frac);
}

time_t time(time_t *out) {
    time_t t = rtc_seconds();
    if (out) *out = t;
    return t;
}

int gettimeofday(struct timeval *tv, struct timezone *tz) {
    int64_t ms = wall_millis();
    if (tv) { tv->tv_sec = ms / 1000; tv->tv_usec = ms % 1000 * 1000; }
    if (tz) { tz->tz_minuteswest = 0; tz->tz_dsttime = 0; }
    return 0;
}

int clock_gettime(clockid_t clock, struct timespec *out) {
    int64_t ms = clock == CLOCK_MONOTONIC ? uptime() : wall_millis();
    out->tv_sec = ms / 1000;
    out->tv_nsec = ms % 1000 * 1000000;
    return 0;
}

/* The compiler calls this for unsigned __int128 division (the engine's BigInt code). A 64-bit
 * divisor, the common case, takes two hardware divisions; the rest is shift and subtract. */
typedef unsigned __int128 u128;

u128 __udivti3(u128 n, u128 d) {
    if (!d) abort();
    if (!(d >> 64)) {
        uint64_t hi = (uint64_t)(n >> 64), lo = (uint64_t)n, div = (uint64_t)d, rem = hi % div, q_lo;
        __asm__("divq %2" : "=a"(q_lo), "+d"(rem) : "r"(div), "0"(lo));
        return (u128)(hi / div) << 64 | q_lo;
    }
    u128 q = 0, r = 0;
    for (int i = 127; i >= 0; i--) {
        r = r << 1 | (n >> i & 1);
        if (r >= d) { r -= d; q |= (u128)1 << i; }
    }
    return q;
}
