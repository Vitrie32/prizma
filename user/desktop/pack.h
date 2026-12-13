#pragma once
#include <gfx.h>
/* A window image kept in compact form while its client sleeps. The image is cut into square tiles
 * that are coded independently, so a damage rectangle decodes only the tiles it touches. */
typedef struct {
    int w, h, columns;
    uint32_t bytes;       /* size of the whole allocation: the memory this image costs */
    const uint32_t *offset; /* offset[i]..offset[i+1] is tile i (row-major) within data */
    const uint8_t *data;
} Packed;
/* Codes src (read in full, so it must be a real w x h image). Colours keep their low 24 bits.
 * Returns false if memory is short; *p is then untouched. */
bool pack_image(Packed *p, Canvas src);
void pack_free(Packed *p);
/* Like blit, with the packed image as the source. */
void pack_blit(Canvas c, int x, int y, const Packed *p, Rect region);
