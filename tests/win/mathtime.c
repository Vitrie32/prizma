/* Floating point formatting and parsing, math, time, sorting, sscanf. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

int main(void) {
    printf("sqrt2=%.6f sin1=%.6f cos1=%.6f atan2=%.6f\n", sqrt(2.0), sin(1.0), cos(1.0), atan2(1.0, 2.0));
    printf("pow=%g exp=%g log=%g floor=%g ceil=%g fmod=%g\n", pow(2.0, 10.0), exp(1.0), log(10.0), floor(-2.5), ceil(-2.5), fmod(7.5, 2.0));
    printf("%.0f %.1f %.2f %10.4f|%-10.1f|\n", 3.5, 0.05, 1.005, M_PI, M_E);
    printf("%e %E %g %G %g\n", 123456.789, 0.000123, 1234567.0, 1e-10, 100000.0);
    printf("float: %f %f\n", (double)(1.0f / 3.0f), 1e15 + 0.5);
    printf("inf: %f -inf: %f\n", HUGE_VAL, -HUGE_VAL);
    printf("strtod: %g %g %g %g\n", strtod("3.14159", NULL), strtod("-2.5e3", NULL), atof("0.1"), strtod("1e-5xyz", NULL));
    char *end;
    double d = strtod("12.5abc", &end);
    printf("strtod end: %g <%s>\n", d, end);
    printf("strtol: %ld %ld %ld %lu\n", strtol("1234", NULL, 10), strtol("-0x1f", NULL, 16), strtol("777", NULL, 8), strtoul("4294967295", NULL, 10));
    printf("atoi: %d %d\n", atoi("  42xyz"), atoi("-17"));

    int a, b;
    double x;
    char word[32];
    int n = sscanf("12 34 5.75 hello", "%d %d %lf %31s", &a, &b, &x, word);
    printf("sscanf: n=%d a=%d b=%d x=%.2f word=%s\n", n, a, b, x, word);
    n = sscanf("key=value", "%[^=]=%s", word, word + 16);
    printf("sscanf set: n=%d <%s> <%s>\n", n, word, word + 16);

    int nums[] = { 5, 3, 9, 1, 7, 2, 8, 6, 4, 0, 11, 15, 13, 12, 14, 10 };
    qsort(nums, 16, sizeof(int), cmp_int);
    for (int i = 0; i < 16; i++) printf("%d ", nums[i]);
    printf("\n");
    int key = 11;
    int *found = bsearch(&key, nums, 16, sizeof(int), cmp_int);
    printf("bsearch: %d at %d\n", found != NULL, found ? (int)(found - nums) : -1);
    char *strs[] = { "elma", "armut", "muz", "kiraz" };
    qsort(strs, 4, sizeof(char *), cmp_str);
    printf("%s %s %s %s\n", strs[0], strs[1], strs[2], strs[3]);

    char buf[32];
    volatile size_t cap = 8;
    int r = snprintf(buf, cap, "%s", "0123456789");
    printf("snprintf: r=%d buf=%s\n", r, buf);

    /* time: a fixed date goes through mktime and gmtime unchanged */
    struct tm t = { .tm_year = 2024 - 1900, .tm_mon = 2, .tm_mday = 15, .tm_hour = 12, .tm_min = 30, .tm_sec = 45 };
    time_t tt = mktime(&t);
    struct tm *g = gmtime(&tt);
    printf("mktime: wday=%d yday=%d back=%04d-%02d-%02d %02d:%02d:%02d\n", t.tm_wday, t.tm_yday, g->tm_year + 1900, g->tm_mon + 1, g->tm_mday, g->tm_hour, g->tm_min, g->tm_sec);
    char tb[64];
    strftime(tb, sizeof(tb), "%Y-%m-%d %H:%M:%S %A %B %j", g);
    printf("strftime: %s\n", tb);
    time_t now = time(NULL);
    struct tm *lt = localtime(&now);
    printf("now plausible: %d\n", lt->tm_year + 1900 >= 2024 && lt->tm_mon >= 0 && lt->tm_mon < 12);
    clock_t c0 = clock();
    printf("clock ok: %d\n", c0 >= 0);
    return 0;
}
