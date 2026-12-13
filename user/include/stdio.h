#pragma once
#include <prizma/lib.h>

int printf(const char *fmt, ...) PRINTF_LIKE(1, 2);
int puts(const char *s);
int putchar(int c);
int write_all(int fd, const void *buf, size_t len);

/* Unbuffered streams on the three standard descriptors. */
typedef struct { int fd; } FILE;
extern FILE __stdio_files[3];
#define stdin  (&__stdio_files[0])
#define stdout (&__stdio_files[1])
#define stderr (&__stdio_files[2])
#define EOF (-1)

int vprintf(const char *fmt, va_list ap);
int fprintf(FILE *f, const char *fmt, ...) PRINTF_LIKE(2, 3);
int vfprintf(FILE *f, const char *fmt, va_list ap);
int fputs(const char *s, FILE *f);
int fputc(int c, FILE *f);
int putc(int c, FILE *f);
size_t fwrite(const void *data, size_t size, size_t count, FILE *f);
int fflush(FILE *f);
