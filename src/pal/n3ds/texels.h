/*
 * texels.h - textures as the PICA200 wants them: tiles of 8 x 8 texels, in a tile the bits of x and y take
 * turns, and the first row in memory is the one with the largest v. pal.h's v grows from a picture's first
 * row, so the rows are turned round. Apart from pal_gpu_n3ds.c so that tests/texels_selftest.c can run it
 * on the desktop.
 *
 * Provenance: original.
 */
#ifndef TNP_PAL_TEXELS_H
#define TNP_PAL_TEXELS_H

#include <stdint.h>
#include <string.h>

/* The places of a tile's row y are g_texelX[x] | g_texelX[y] << 1. */
static const uint8_t g_texelX[8] = { 0, 1, 4, 5, 16, 17, 20, 21 };

/* 5 bits a channel, cut as the original's cards did, and one of alpha. */
static uint16_t texel_5551(const uint8_t c[4])
{
    return (uint16_t)((c[0] >> 3) << 11 | (c[1] >> 3) << 6 | (c[2] >> 3) << 1 | c[3] >> 7);
}

/* w x h texels, both at least 8 and a power of two. The eight places are written out: a sprite that moves wants
 * several of these for a picture. */
static void texels_5551(uint16_t *to, const uint8_t *px, int w, int h, const uint16_t color[256])
{
    int x, y;

    for (y = 0; y < h; y++) {
        const int       row = h - 1 - y;
        uint16_t       *t = to + (row & ~7) * w + (g_texelX[row & 7] << 1);
        const uint8_t  *from = px + y * w;

        for (x = 0; x < w; x += 8, t += 64, from += 8) {
            t[0] = color[from[0]];
            t[1] = color[from[1]];
            t[4] = color[from[2]];
            t[5] = color[from[3]];
            t[16] = color[from[4]];
            t[17] = color[from[5]];
            t[20] = color[from[6]];
            t[21] = color[from[7]];
        }
    }
}

static void texels_8(uint8_t *to, const uint8_t *px, int w, int h)
{
    int x, y, i;

    for (y = 0; y < h; y++) {
        const int      row = h - 1 - y;
        uint8_t       *t = to + (row & ~7) * w + (g_texelX[row & 7] << 1);
        const uint8_t *from = px + y * w;

        for (x = 0; x < w; x += 8, t += 64, from += 8)
            for (i = 0; i < 8; i++)
                t[g_texelX[i]] = from[i];
    }
}

/* Bring a texture of tw x th up to date with a picture of w x h, both multiples of 8, in its first rows and
 * columns. `shown` is what it holds, and takes the new picture; tiles that are the same are left alone. Returns
 * how many were not. */
static int texels_renew(uint16_t *to, int tw, int th, const uint8_t *px, uint8_t *shown, int w, int h,
                        const uint16_t color[256], int all)
{
    int x, y, i, k, n = 0;

    for (y = 0; y < h; y += 8)
        for (x = 0; x < w; x += 8) {
            const uint8_t *from = px + y * w + x;
            uint8_t       *old = shown + y * w + x;
            uint16_t      *t = to + (th - 8 - y) * tw + x * 8;
            uint32_t       change = (uint32_t)all;

            for (i = 0; change == 0u && i < 8; i++) {
                uint32_t a[2], b[2];

                memcpy(a, from + i * w, 8);
                memcpy(b, old + i * w, 8);
                change = (a[0] ^ b[0]) | (a[1] ^ b[1]);
            }
            if (change == 0u)
                continue;
            n++;
            for (i = 0; i < 8; i++, from += w, old += w) {
                uint16_t *line = t + (g_texelX[7 - i] << 1);

                for (k = 0; k < 8; k++)
                    line[g_texelX[k]] = color[from[k]];
                memcpy(old, from, 8);
            }
        }
    return n;
}

#endif /* TNP_PAL_TEXELS_H */
