#pragma once
/* The formatter and string routines have the same interface in both builds. */
#include <prizma/lib.h>

char *strstr(const char *hay, const char *needle);
char *strpbrk(const char *s, const char *accept);
char *strrchr(const char *s, int c);
void *memchr(const void *s, int c, size_t n);
