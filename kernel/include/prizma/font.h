#pragma once
#include <prizma/types.h>

#define FONT_WIDTH 8
#define FONT_HEIGHT 16
#define FONT_FIRST 0x20
#define FONT_GLYPHS (0x7F - FONT_FIRST)

extern const uint8_t font_glyphs[FONT_GLYPHS][FONT_HEIGHT];
