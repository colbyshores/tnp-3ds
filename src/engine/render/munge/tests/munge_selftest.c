/*
 * munge_selftest.c — asset-less exact-byte checks for the surface-cache bake.
 *
 *   munge_selftest
 *
 * No pack is mounted: every input is hand-built so the bake's arithmetic is
 * pinned independently of any shipped asset. Three groups:
 *
 *   1. Munge_LightToRow — the colormap row law at the band edges and the
 *      measured COMPANY values (raw 88 -> light 88 -> row 41, raw 255 -> row 0).
 *   2. Munge_SurfaceDims — the 16x upscale and the oversized-face rejection.
 *   3. Munge_Bake — exact output bytes for a 1x1 and a 2x2 lightmap over a known
 *      colormap and mip0, including the mip0 wrap and the per-texel row.
 *
 * The expected bytes are written as literals (or from an independent closed
 * form), not by calling the code under test, so a regression in Munge_Bake
 * cannot silently redefine its own expectation.
 *
 * Provenance: original.
 */
#include "munge.h"

#include <stdio.h>

static int failures;

static void check_eq(int got, int want, const char *what)
{
    if (got == want) {
        return;
    }
    failures++;
    printf("  FAIL  %s: got %d want %d\n", what, got, want);
}

static void check_bytes(const uint8_t *got, const uint8_t *want, int n, const char *what)
{
    int i;

    for (i = 0; i < n; i++) {
        if (got[i] != want[i]) {
            failures++;
            printf("  FAIL  %s: byte %d got %u want %u\n", what, i,
                   (unsigned) got[i], (unsigned) want[i]);
            return;
        }
    }
}

/* A deterministic, non-identity colormap: row r, palette p -> (3r + p) & 0xff. */
static void fill_colormap(uint8_t *cm)
{
    int r, p;

    for (r = 0; r < MUNGE_COLORMAP_ROWS; r++) {
        for (p = 0; p < MUNGE_COLORMAP_COLS; p++) {
            cm[r * MUNGE_COLORMAP_COLS + p] = (uint8_t) ((3 * r + p) & 0xff);
        }
    }
}

int main(void)
{
    uint8_t cm[MUNGE_COLORMAP_ROWS * MUNGE_COLORMAP_COLS];

    fill_colormap(cm);

    /* --- 1. colormap row law ------------------------------------------- */
    check_eq(Munge_LightToRow(255), 0, "row(light=255)");
    check_eq(Munge_LightToRow(254), 0, "row(light=254)");
    check_eq(Munge_LightToRow(127), 32, "row(light=127)");
    check_eq(Munge_LightToRow(128), 31, "row(light=128)");
    check_eq(Munge_LightToRow(88), 41, "row(light=88) COMPANY floor");
    check_eq(Munge_LightToRow(44), 52, "row(light=44)");
    check_eq(Munge_LightToRow(0), 55, "row(light=0) = ambient 0x20");
    check_eq(Munge_LightToRow(-5), 55, "row(light<MINLIGHT) = ambient row 55");
    check_eq(Munge_LightToRow(300), 0, "row(light>255 clamps to 0)");

    /* --- 2. surface dims: the cells between the samples ----------------- */
    {
        int w = 0, h = 0, m;

        check_eq(Munge_SurfaceDims(3, 4, 0, &w, &h), 1, "dims(3,4) ok");
        check_eq(w * 1000 + h, 32048, "dims(3,4) = 2 x 3 cells of 16");
        for (m = 1; m < 4; m++) {
            check_eq(Munge_SurfaceDims(3, 4, m, &w, &h), 1, "dims at a mip");
            check_eq(w * 1000 + h, 32000 / (1 << m) + 48 / (1 << m), "cells of 16 >> mip");
        }
        check_eq(Munge_SurfaceDims(1, 1, 0, &w, &h), 1, "one sample gets one cell");
        check_eq(w * 1000 + h, 16016, "dims(1,1)");
        /* a normal floor, far over the texture cap */
        check_eq(Munge_SurfaceDims(35, 34, 0, &w, &h), 1, "large floors are lit");
        check_eq(w * 1000 + h, 544528, "dims(35,34)");
        check_eq(Munge_SurfaceDims(0, 5, 0, &w, &h), 0, "dims reject 0");
        check_eq(Munge_SurfaceDims(257, 5, 0, &w, &h), 0, "dims reject 257");
        check_eq(Munge_SurfaceDims(2, 2, 4, &w, &h), 0, "dims reject mip 4");
        check_eq(Munge_SurfaceDims(2, 2, -1, &w, &h), 0, "dims reject mip -1");
    }

    /* --- 2b. mip by distance (0x48d9a0): <, <=, <= as retail compares ---- */
    check_eq(Munge_MipForDepth(249.9f, 0), 0, "floor, near");
    check_eq(Munge_MipForDepth(250.0f, 0), 1, "floor at vp_mipdist");
    check_eq(Munge_MipForDepth(499.9f, 0), 1, "floor below twice");
    check_eq(Munge_MipForDepth(500.0f, 0), 2, "floor at twice");
    check_eq(Munge_MipForDepth(1000.0f, 0), 2, "floor at four times is still 2");
    check_eq(Munge_MipForDepth(1000.1f, 0), 3, "floor beyond");
    check_eq(Munge_MipForDepth(159.0f, 1), 0, "wall, near");
    check_eq(Munge_MipForDepth(160.0f, 1), 1, "wall at vp_mipdistwall");
    check_eq(Munge_MipForDepth(640.5f, 1), 3, "wall beyond four times");

    /* --- 3a. one sample: constant row, texture wrap and offset ---------- */
    {
        uint8_t decoded[1] = { 100 };          /* light 100 -> row (255-100)>>2 = 38 */
        uint8_t mip0[4] = { 10, 20, 30, 40 };  /* 2x2 */
        uint8_t out[16 * 16];

        check_eq(Munge_Bake(decoded, 1, 1, mip0, 2, 2, 0, 0, cm, 0, out), 1, "bake 1x1 ok");
        check_eq(out[0], (3 * 38 + 10) & 0xff, "1x1 out[0]");
        check_eq(out[1], (3 * 38 + 20) & 0xff, "1x1 out[1]");
        check_eq(out[17], (3 * 38 + 40) & 0xff, "1x1 out[17]");
        Munge_Bake(decoded, 1, 1, mip0, 2, 2, 1, 0, cm, 0, out);
        check_eq(out[0], (3 * 38 + 20) & 0xff, "offU shifts the texture");
        Munge_Bake(decoded, 1, 1, mip0, 2, 2, 0, 1, cm, 0, out);
        check_eq(out[0], (3 * 38 + 30) & 0xff, "offV shifts the texture");
    }

    /* --- 3b. rows between cell corners, at every mip --------------------- *
     * Upper samples 127->row 32, 63->row 48; lower both row 32. Down the cell the row
     * starts at the upper sample; across it the last texel has the right-hand row and the
     * others step away from it (blitter 0x4a13f0 writes texel 15 first, from the right). */
    {
        uint8_t decoded[4] = { 127, 63, 127, 127 };
        uint8_t mip0[1] = { 1 };
        uint8_t out[16 * 16];
        int     m, x, y;

        for (m = 0; m < 4; m++) {
            const int s = 16 >> m;

            check_eq(Munge_Bake(decoded, 2, 2, mip0, 1, 1, 0, 0, cm, m, out), 1, "bake 2x2 ok");
            for (y = 0; y < s; y++)
                for (x = 0; x < s; x++) {
                    const int right = 48 * 256 - 16 * 256 / s * y, left = 32 * 256;
                    const int row = (right - (s - 1 - x) * ((right - left) / s)) / 256;

                    check_eq(out[y * s + x], (3 * row + 1) & 0xff, "interpolated row");
                }
        }
        Munge_Bake(decoded, 2, 2, mip0, 1, 1, 0, 0, cm, 0, out);
        check_eq(out[0],      (3 * 33 + 1) & 0xff, "first texel: a step off row 32");
        check_eq(out[7],      (3 * 40 + 1) & 0xff, "half way: row 40");
        check_eq(out[15],     (3 * 48 + 1) & 0xff, "last texel: row 48");
        check_eq(out[8 * 16 + 15], (3 * 40 + 1) & 0xff, "half way down the right: row 40");
    }

    /* --- 3b'. cells follow each other, packed --------------------------- */
    {
        uint8_t decoded[6] = { 255, 127, 63, 255, 127, 63 };    /* rows 0, 32, 48 */
        uint8_t mip3[4] = { 1, 2, 3, 4 };
        uint8_t out[4 * 2 + 1];

        out[8] = 0xA5;
        check_eq(Munge_Bake(decoded, 3, 2, mip3, 4, 1, 0, 0, cm, 3, out), 1, "bake 3x2 at mip 3");
        check_eq(out[0], (3 * 16 + 1) & 0xff, "cell 0, texel 0: row 16");
        check_eq(out[1], (3 * 32 + 2) & 0xff, "cell 0, texel 1: row 32");
        check_eq(out[2], (3 * 40 + 3) & 0xff, "cell 1, texel 0: row 40");
        check_eq(out[3], (3 * 48 + 4) & 0xff, "cell 1, texel 1: row 48");
        check_eq(out[4], out[0], "second line");
        check_eq(out[8], 0xA5, "nothing behind the surface");
    }

    /* --- 3b''. some cells of a finished surface -------------------------- */
    {
        uint8_t decoded[20], tex[12 * 10], was[64 * 48], now[64 * 48], want[64 * 48];
        int     m, i, x, y;

        for (i = 0; i < 20; i++) decoded[i] = (uint8_t) (i * 37 % 200);
        for (i = 0; i < 120; i++) tex[i] = (uint8_t) i;
        for (m = 0; m < 4; m++) {
            const int cells[4] = { 1, 1, 3, 2 }, s = 16 >> m, w = 4 * s, h = 3 * s;
            int       bad = 0;

            for (i = 0; i < 64 * 48; i++) was[i] = now[i] = 0xEE;
            check_eq(Munge_Bake(decoded, 5, 4, tex, 12, 10, 5, 7, cm, m, want), 1, "bake 5x4");
            check_eq(Munge_BakeCells(decoded, 5, 4, tex, 12, 10, 5, 7, cm, m, cells, now), 1,
                     "bake two cells");
            for (y = 0; y < h; y++)
                for (x = 0; x < w; x++) {
                    const int in = x >= s && x < 3 * s && y >= s && y < 2 * s;

                    bad += now[y * w + x] != (in ? want : was)[y * w + x];
                }
            check_eq(bad, 0, "those cells and no others");
        }
    }

    /* --- 3e. a moving light ---------------------------------------------- */
    {
        uint8_t s[5 * 5] = { 0 };
        int     i;

        /* 48 away from the plane, radius 80: reach 64 on it, strength 100 * 32/80 = 40.
         * Over sample (1, 1); each 16 texels take off 10. */
        s[6] = 230;
        check_eq(Munge_AddLight(s, 5, 5, 16.0f, 16.0f, 48.0f, 80.0f, 100), 1, "in reach");
        check_eq(s[6], 255, "bounded to 255");
        check_eq(s[7], 30, "one sample on");
        check_eq(s[8], 20, "two");
        check_eq(s[0], 25, "across: the longer leg and half the shorter");
        check_eq(s[2 * 5 + 3], 15, "two and one");
        check_eq(s[4], 0, "the last column is left out");
        check_eq(s[4 * 5 + 1], 0, "and the last row");
        for (i = 0; i < 25; i++) s[i] = 7;
        check_eq(Munge_AddLight(s, 5, 5, 16.0f, 16.0f, 81.0f, 80.0f, 100), 0, "too far off");
        check_eq(Munge_AddLight(s, 5, 5, -80.0f, 16.0f, 48.0f, 80.0f, 100), 0, "beside it");
        check_eq(Munge_AddLight(s, 5, 5, 16.0f, 144.0f, 48.0f, 80.0f, 100), 0, "below it");
        check_eq(Munge_AddLight(s, 5, 5, 16.0f, 1e30f, 48.0f, 80.0f, 100), 0, "nowhere");
        for (i = 0; i < 25 && s[i] == 7; i++) {}
        check_eq(i, 25, "nothing touched");
        check_eq(Munge_AddLight(NULL, 5, 5, 16.0f, 16.0f, 48.0f, 80.0f, 100), 1, "only asking");
    }

    /* --- 3d. the staging cap is H*(W+16) -------------------------------- */
    {
        static uint8_t big[256 * 512], o[16 * 16];
        uint8_t d[1] = { 64 };
        check_eq(Munge_Bake(d, 1, 1, big, 256, 128, 0, 0, cm, 0, o), 1, "256x128 wall accepted");
        check_eq(Munge_Bake(d, 1, 1, big, 256, 512, 0, 0, cm, 0, o), 0, "256x512 refused");
        check_eq(Munge_Bake(d, 1, 1, big, 256, 350, 0, 0, cm, 0, o), 0, "350*(256+16) refused");
        check_eq(Munge_Bake(d, 1, 1, big, 256, 350, 0, 0, cm, 1, o), 1, "350*(256+8) accepted");
    }

    /* --- 3c. bad args rejected ----------------------------------------- */
    {
        uint8_t d[1] = { 0 };
        uint8_t m[1] = { 0 };
        uint8_t o[16 * 16];

        check_eq(Munge_Bake(NULL, 1, 1, m, 1, 1, 0, 0, cm, 0, o), 0, "bake null decoded");
        check_eq(Munge_Bake(d, 0, 1, m, 1, 1, 0, 0, cm, 0, o), 0, "bake su=0");
        check_eq(Munge_Bake(d, 1, 1, m, 1, 1, 0, 0, NULL, 0, o), 0, "bake null cm");
        check_eq(Munge_Bake(d, 1, 1, m, 0, 1, 0, 0, cm, 0, o), 0, "bake empty texture");
    }

    if (failures == 0) {
        printf("munge_selftest: all checks passed\n");
        return 0;
    }
    printf("munge_selftest: %d FAILURE(S)\n", failures);
    return 1;
}
