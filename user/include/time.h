#pragma once
#include <stdint.h>

typedef int64_t time_t;
typedef int64_t suseconds_t;
typedef int clockid_t;

struct timespec { time_t tv_sec; long tv_nsec; };

struct tm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
    long tm_gmtoff;
    const char *tm_zone;
};

#define CLOCK_REALTIME  0
#define CLOCK_MONOTONIC 1

/* The RTC keeps local time and there is no time zone database: local time is the RTC time and
 * the offset from UTC is always 0. */
time_t time(time_t *out);
int clock_gettime(clockid_t clock, struct timespec *out);
struct tm *gmtime(const time_t *t);
struct tm *localtime(const time_t *t);
struct tm *gmtime_r(const time_t *t, struct tm *out);
struct tm *localtime_r(const time_t *t, struct tm *out);
time_t mktime(struct tm *tm);
time_t timegm(struct tm *tm);
