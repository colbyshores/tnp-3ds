/* image.h — picture files in, palette-indexed pixels out.
 *
 * Reads 1/4/8-bit and 24/32-bit uncompressed BMP (plus RLE8), 8-bit and
 * 3x8-bit PCX, and 8-bit colour-mapped, 16/24/32-bit and grey TGA (plain or
 * RLE). Writes 8-bit BMP and PCX. Original code from the public format
 * descriptions. */
#ifndef TNP_TOOL_IMAGE_H
#define TNP_TOOL_IMAGE_H

#include "common.h"

#define PAL_BYTES 768

typedef struct {
    int      w, h;
    uint8_t *idx;                 /* w*h palette indices, or NULL            */
    uint8_t *rgba;                /* w*h*4 when the file is not indexed      */
    uint8_t  pal[PAL_BYTES];      /* the file's own palette when idx != NULL */
} image_t;

int  image_decode(const uint8_t *d, size_t n, image_t *im, tool_err err);
int  image_load(const char *path, image_t *im, tool_err err);
void image_free(image_t *im);

/* First index with the least squared RGB distance, as Animator Pro picks. */
int  pal_nearest(const uint8_t pal[PAL_BYTES], int r, int g, int b);

/* Turn `im` into indices of `pal` (in place; rgba is dropped).
 *   - an indexed image whose palette equals `pal`, or keep != 0, keeps its
 *     indices
 *   - otherwise every pixel gets the nearest colour, never index 0
 *   - in both cases alpha < 128 and pixels of the colour key (0xRRGGBB in the
 *     picture's own palette, or -1 for none) become index 0, the transparent
 *     one. */
int  image_to_palette(image_t *im, const uint8_t pal[PAL_BYTES], int keep,
                      long key, tool_err err);

int  image_encode_bmp(const uint8_t *idx, int w, int h,
                      const uint8_t pal[PAL_BYTES], outbuf_t *out, tool_err err);
int  image_encode_pcx(const uint8_t *idx, int w, int h,
                      const uint8_t pal[PAL_BYTES], outbuf_t *out, tool_err err);

/* A 768-byte RGB palette (VAMPIRE.PAL). */
int  pal_load(const char *path, uint8_t pal[PAL_BYTES], tool_err err);

#endif /* TNP_TOOL_IMAGE_H */
