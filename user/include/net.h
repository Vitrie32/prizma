#pragma once
/* libnet: HTTP(S) on top of the kernel's TCP sockets (and BearSSL for https).
 * Blocking calls: the caller waits until the whole response is in, or an error. */
#include <stddef.h>
#include <stdint.h>

struct fetch_result {
    int status;                 /* HTTP status (200, 404, ...); 0 if no response */
    char *body;                 /* malloc'd, NUL-terminated (also for binary data; use length) */
    size_t length;
    char content_type[128];     /* e.g. "text/html; charset=utf-8" */
    char final_url[1024];       /* after redirects */
    char error[128];            /* Turkish message when status is 0 */
};

/* GET url. Follows up to 8 redirects. Supports http://, https:// and file paths
 * ("Ev:/a.html", "Sistem:/..."). Returns 0 on any HTTP response, negative on failure. */
int net_fetch(const char *url, struct fetch_result *out);
/* POST a body (e.g. application/x-www-form-urlencoded). */
int net_post(const char *url, const char *content_type, const void *body, size_t len, struct fetch_result *out);
void fetch_free(struct fetch_result *r);

/* Resolves a possibly relative reference against a base URL into out ("a/b.html", "/x", "//host/y", "#frag"). */
void url_resolve(const char *base, const char *ref, char *out, size_t size);

/* Cookies. One jar serves all requests of the process: net_fetch and net_post send what matches and
 * keep what the servers set. Scripts use the same jar through these two calls (HttpOnly cookies stay
 * hidden from them). */
#include <stdbool.h>
void net_cookie_set(const char *url, const char *set_cookie, bool from_script);
size_t net_cookie_header(const char *url, bool for_script, char *out, size_t size);
