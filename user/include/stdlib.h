#pragma once
#include <stddef.h>

_Noreturn void exit(int code);
void *malloc(size_t size);
void free(void *ptr);
void *realloc(void *ptr, size_t size);
void *calloc(size_t count, size_t size);
long strtol(const char *s, char **end, int base);
int atoi(const char *s);

_Noreturn void abort(void);
void qsort(void *base, size_t count, size_t size, int (*cmp)(const void *, const void *));
int abs(int v);
long labs(long v);
/* Size of the usable area of a block returned by malloc. */
size_t malloc_usable_size(void *ptr);
#define alloca(n) __builtin_alloca(n)
