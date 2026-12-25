/*
 * etc1.h - ETC1 and ETC1A4 as the PICA200 stores them: tiles of 8 x 8 texels, four blocks in each; a block is 8 bytes, the
 * usual ones in reverse order, with transparency 8 bytes of that before it. The first row in memory is the picture's last
 * one, as with every texture of the 3DS backend (n3ds/texels.h).
 *
 * Provenance: original; the format is public.
 */
#ifndef TNP_PAL_ETC1_H
#define TNP_PAL_ETC1_H

#include <stddef.h>
#include <stdint.h>

static const int16_t g_etc1Step[8][2] = { { 2, 8 }, { 5, 17 }, { 9, 29 }, { 13, 42 }, { 18, 60 }, { 24, 80 }, { 33, 106 }, { 47, 183 } };

static inline uint32_t etc1_bytes(int w, int h, int alpha) { return (uint32_t)(w * h) >> (alpha ? 0 : 1); }

/* The two colours of a block, 8 bits a channel. b[7] is the first byte of the usual order. */
static inline void etc1_colors(const uint8_t *b, int c[2][3])
{
    int k;

    for (k = 0; k < 3; k++) {
        const int v = b[7 - k];

        if (b[4] & 2) {
            const int p = v >> 3, d = (v & 7) > 3 ? (v & 7) - 8 : v & 7, q = p + d < 0 ? 0 : p + d > 31 ? 31 : p + d;

            c[0][k] = p << 3 | p >> 2;
            c[1][k] = q << 3 | q >> 2;
        } else {
            c[0][k] = (v >> 4) * 17;
            c[1][k] = (v & 15) * 17;
        }
    }
}

/* One level to rows of RGBA, the picture's first row first. tone: what each value of a channel becomes, or NULL. */
static inline void etc1_decode(const uint8_t *from, int w, int h, int alpha, const uint8_t *tone, uint8_t *to)
{
    int bx, by, x, y, k;

    for (by = 0; by < h / 4; by++)
        for (bx = 0; bx < w / 4; bx++) {
            const uint8_t *a = from + (size_t)(((by / 2 * (w / 8) + bx / 2) * 4 + by % 2 * 2 + bx % 2) * (alpha ? 16 : 8));
            const uint8_t *b = alpha ? a + 8 : a;
            const unsigned high = b[2] | (unsigned)b[3] << 8, low = b[0] | (unsigned)b[1] << 8;
            int            c[2][3];

            etc1_colors(b, c);
            for (x = 0; x < 4; x++)
                for (y = 0; y < 4; y++) {
                    const int  n = x * 4 + y, second = b[4] & 1 ? y >= 2 : x >= 2;
                    const int  s = g_etc1Step[second ? b[4] >> 2 & 7 : b[4] >> 5 & 7][low >> n & 1];
                    uint8_t   *out = to + ((size_t)(h - 1 - (by * 4 + y)) * (size_t)w + (size_t)(bx * 4 + x)) * 4u;

                    for (k = 0; k < 3; k++) {
                        int v = c[second][k] + (high >> n & 1 ? -s : s);

                        v = v < 0 ? 0 : v > 255 ? 255 : v;
                        out[k] = tone != NULL ? tone[v] : (uint8_t)v;
                    }
                    out[3] = alpha ? (uint8_t)((n % 2 ? a[n / 2] >> 4 : a[n / 2] & 15) * 17) : 255u;
                }
        }
}

/* The same tone, but the blocks stay blocks: their colours go through it, the steps between a block's texels stay. */
static inline void etc1_tone(uint8_t *at, uint32_t bytes, int alpha, const uint8_t tone[256])
{
    uint8_t *const end = at + bytes;

    for (; at < end; at += alpha ? 16 : 8) {
        uint8_t *b = alpha ? at + 8 : at;
        int      c[2][3], k;

        etc1_colors(b, c);
        for (k = 0; k < 3; k++) {
            const int p = tone[c[0][k]], q = tone[c[1][k]];

            if (b[4] & 2) {
                const int u = (p * 31 + 127) / 255, v = (q * 31 + 127) / 255, d = v - u < -4 ? -4 : v - u > 3 ? 3 : v - u;

                b[7 - k] = (uint8_t)(u << 3 | (d & 7));
            } else {
                b[7 - k] = (uint8_t)((p * 15 + 127) / 255 << 4 | (q * 15 + 127) / 255);
            }
        }
    }
}

#endif /* TNP_PAL_ETC1_H */
