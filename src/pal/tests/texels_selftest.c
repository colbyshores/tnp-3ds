/*
 * texels_selftest.c - the order of texels for the 3DS (n3ds/texels.h), against the bit by bit rule.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>

#include "../n3ds/texels.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

/* Where texel (x, y) of a picture is: tiles by rows from the last, in them y2 x2 y1 x1 y0 x0. */
static int place(int x, int y, int w, int h)
{
    const int r = h - 1 - y;

    return (r / 8 * (w / 8) + x / 8) * 64 + ((x & 1) | (r & 1) << 1 | (x & 2) << 1 | (r & 2) << 2 | (x & 4) << 2 |
                                             (r & 4) << 3);
}

int main(void)
{
    static uint8_t  px[64 * 32], page[64 * 32], over[320 * 200], shown[320 * 200];
    static uint16_t tex[512 * 256 + 1], again[512 * 256];
    static const int size[][2] = { { 8, 8 }, { 64, 8 }, { 8, 32 }, { 64, 32 } };
    uint16_t        color[256];
    int             i, x, y, wrong;

    CHECK(texel_5551((const uint8_t[4]) { 255, 0, 0, 255 }) == 0xf801);
    CHECK(texel_5551((const uint8_t[4]) { 0, 255, 0, 255 }) == 0x07c1);
    CHECK(texel_5551((const uint8_t[4]) { 7, 15, 255, 0 }) == (1 << 6 | 31 << 1));     /* cut, not rounded */
    for (i = 0; i < 256; i++)
        color[i] = (uint16_t)(i * 251 + 3);
    for (i = 0; i < 64 * 32; i++)
        px[i] = (uint8_t)(rand() >> 5);
    for (i = 0; i < 4; i++) {
        const int w = size[i][0], h = size[i][1];

        memset(tex, 0, sizeof tex);
        texels_5551(tex, px, w, h, color);
        texels_8(page, px, w, h);
        for (wrong = y = 0; y < h; y++)
            for (x = 0; x < w; x++)
                wrong += tex[place(x, y, w, h)] != color[px[y * w + x]] || page[place(x, y, w, h)] != px[y * w + x];
        CHECK(wrong == 0 && tex[w * h] == 0);
    }
    memset(tex, 0, sizeof tex);
    /* the picture over everything: all of it once, then only what is new */
    for (i = 0; i < 320 * 200; i++)
        over[i] = (uint8_t)(rand() >> 4);
    CHECK(texels_renew(tex, 512, 256, over, shown, 320, 200, color, 1) == 1000);
    CHECK(texels_renew(tex, 512, 256, over, shown, 320, 200, color, 0) == 0);
    over[8 * 320 + 17] ^= 1;
    over[199 * 320 + 319] ^= 255;
    CHECK(texels_renew(tex, 512, 256, over, shown, 320, 200, color, 0) == 2);
    CHECK(memcmp(over, shown, sizeof over) == 0);
    for (wrong = y = 0; y < 200; y++)
        for (x = 0; x < 320; x++)
            wrong += tex[place(x, y, 512, 256)] != color[over[y * 320 + x]];
    CHECK(wrong == 0);
    for (wrong = y = 0; y < 256; y++)     /* nothing beside it */
        for (x = y < 200 ? 320 : 0; x < 512; x++)
            wrong += tex[place(x, y, 512, 256)] != 0;
    memcpy(again, tex, sizeof again);
    CHECK(wrong == 0);
    for (i = 0; i < 256; i++)             /* other colours: everything again */
        color[i] ^= 0x1110;
    CHECK(texels_renew(again, 512, 256, over, shown, 320, 200, color, 1) == 1000);
    CHECK(again[place(5, 5, 512, 256)] == (tex[place(5, 5, 512, 256)] ^ 0x1110));
    printf("texels_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
