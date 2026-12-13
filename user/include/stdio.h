#pragma once
#include <prizma/lib.h>

int printf(const char *fmt, ...) PRINTF_LIKE(1, 2);
int puts(const char *s);
int putchar(int c);
int write_all(int fd, const void *buf, size_t len);
