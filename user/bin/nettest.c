/* Network tests, run by `make test`. The build starts a small HTTP server on the host that QEMU
 * user networking exposes as 10.0.2.2:8781 (tools/nettest_server.py); no internet is needed.
 * Exits 0 iff every check passes. */
#include <net.h>
#include <prizma.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HOST "http://10.0.2.2:8781"

static int failures;

static void check(const char *name, bool pass) {
    printf("[%s] %s\n", pass ? "PASS" : "FAIL", name);
    if (!pass) failures++;
}

static uint32_t fnv1a(const char *data, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) h = (h ^ (uint8_t)data[i]) * 16777619u;
    return h;
}

int main(void) {
    /* DHCP runs in the background after boot; give it a moment. */
    struct prizma_netinfo info;
    for (int i = 0; i < 100 && (netinfo(&info) < 0 || !info.up); i++) sleep(100);
    check("DHCP gave an address", info.up && info.ip == 0x0A00020F);
    check("ping the gateway", ping(0x0A000202, 2000) >= 0);
    uint32_t ip = 0;
    check("dotted address resolves locally", resolve("10.0.2.2", &ip) == 0 && ip == 0x0A000202);

    struct fetch_result r;
    static const char small[] = "Prizma ağ testi: merhaba dünya\n";
    int rc = net_fetch(HOST "/small.txt", &r);
    check("HTTP GET", rc == 0 && r.status == 200 && r.length == sizeof(small) - 1 && !memcmp(r.body, small, r.length));
    fetch_free(&r);

    /* 1 MiB in many segments: a broken window, retransmission or ring bug corrupts it. */
    rc = net_fetch(HOST "/big.bin", &r);
    struct fetch_result sum;
    int rc2 = net_fetch(HOST "/big.sum", &sum);
    uint32_t want = rc2 == 0 ? (uint32_t)strtol(sum.body, NULL, 16) : 0;
    check("1 MiB download is intact", rc == 0 && r.length == 1 << 20 && fnv1a(r.body, r.length) == want);
    fetch_free(&r);
    fetch_free(&sum);

    rc = net_fetch(HOST "/redirect", &r);
    check("redirect is followed", rc == 0 && r.status == 200 && strstr(r.final_url, "/small.txt") != NULL);
    fetch_free(&r);

    rc = net_fetch(HOST "/missing", &r);
    check("404 is reported", rc == 0 && r.status == 404);
    fetch_free(&r);

    static const char form[] = "ad=Prizma&dil=t%C3%BCrk%C3%A7e";
    rc = net_post(HOST "/echo", "application/x-www-form-urlencoded", form, sizeof(form) - 1, &r);
    check("POST body arrives", rc == 0 && r.status == 200 && r.length == sizeof(form) - 1 && !memcmp(r.body, form, r.length));
    fetch_free(&r);

    rc = net_fetch("http://10.0.2.2:1/", &r);
    check("closed port is refused", rc < 0);
    fetch_free(&r);

    char out[256];
    url_resolve("https://a.com/x/y/z.html?q=1", "../b.css", out, sizeof(out));
    bool ok = !strcmp(out, "https://a.com/x/b.css");
    url_resolve("https://a.com/x/y/z.html", "/root.js", out, sizeof(out));
    ok = ok && !strcmp(out, "https://a.com/root.js");
    url_resolve("https://a.com/x/", "//cdn.b.org/c.png", out, sizeof(out));
    ok = ok && !strcmp(out, "https://cdn.b.org/c.png");
    url_resolve("https://a.com/x/y.html", "#bolum", out, sizeof(out));
    ok = ok && !strcmp(out, "https://a.com/x/y.html#bolum");
    check("URL resolution", ok);

    printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
