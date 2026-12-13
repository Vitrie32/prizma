#pragma once
#include <stddef.h>

_Noreturn void exit(int code);
void *malloc(size_t size);
void free(void *ptr);
void *realloc(void *ptr, size_t size);
void *calloc(size_t count, size_t size);
long strtol(const char *s, char **end, int base);
int atoi(const char *s);
