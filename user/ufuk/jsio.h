#pragma once
/* Operating system services for the scripting layer (see jsio.c). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int64_t uf_now_ms(void);
char *uf_file_read(const char *path, size_t *len);     /* malloc'd, NUL terminated; NULL if unreadable */
bool uf_file_write(const char *path, const char *data, size_t len);
void uf_make_dir(const char *path);
