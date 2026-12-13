#pragma once
/* The formatter and string routines have the same interface in both builds. */
#include <prizma/lib.h>

char *strstr(const char *hay, const char *needle);
char *strpbrk(const char *s, const char *accept);
