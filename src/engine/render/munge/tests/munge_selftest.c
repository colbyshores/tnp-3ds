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
    check_eq(Munge_LightToRow(0), 63, "row(light=0)");
    check_eq(Munge_LightToRow(-5), 63, "row(light<MINLIGHT clamps to 63)");
    check_eq(Munge_LightToRow(300), 0, "row(light>255 clamps to 0)");

    /* --- 2. surface dims ----------------------------------------------- */
    {
        int w = 0, h = 0;

        check_eq(Munge_SurfaceDims(2, 3, &w, &h), 1, "dims(2,3) ok");
        check_eq(w, 32, "dims(2,3).w");
        check_eq(h, 48, "dims(2,3).h");
        check_eq(Munge_SurfaceDims(0, 4, &w, &h), 0, "dims(0,4) rejected");
        /* 16*16 = 256x256 = 65536 <= 0x16900 (92416) -> accepted. */
        check_eq(Munge_SurfaceDims(16, 16, &w, &h), 1, "dims(16,16)=256x256 ok");
        check_eq(w, 256, "dims(16,16).w");
        /* 20*16 = 320; 320*320 = 102400 > 0x16900 (92416) -> rejected. */
        check_eq(Munge_SurfaceDims(20, 20, &w, &h), 0, "dims(20,20) over cap");
    }

    /* --- 3a. 1x1 lightmap, uniform row, mip0 wrap ---------------------- */
    {
        uint8_t decoded[1] = { 100 };          /* light = 200 -> row 13 */
        uint8_t mip0[4] = { 10, 20, 30, 40 };  /* 2x2 */
        uint8_t out[16 * 16];
        uint8_t want[16 * 16];
        int sx, sy;

        check_eq(Munge_Bake(decoded, 1, 1, mip0, 2, 2, cm, out, 16, 16), 1,
                 "bake 1x1 ok");
        /* row = (255 - 200) >> 2 = 13. colormap[13*256 + p] = (39 + p) & 0xff. */
        for (sy = 0; sy < 16; sy++) {
            for (sx = 0; sx < 16; sx++) {
                int tx = sx % 2, ty = sy % 2;
                int p = mip0[ty * 2 + tx];

                want[sy * 16 + sx] = (uint8_t) ((3 * 13 + p) & 0xff);
            }
        }
        /* Headline literals: out[0]=39+10=49, out[1]=39+20=59, out[16]=39+30=69. */
        check_eq(out[0], 49, "1x1 out[0]");
        check_eq(out[1], 59, "1x1 out[1]");
        check_eq(out[16], 69, "1x1 out[16] (ty wraps to mip0 row 1)");
        check_eq(out[17], 79, "1x1 out[17]");
        check_bytes(out, want, 16 * 16, "1x1 full surface");
    }

    /* --- 3b. 2x2 lightmap, per-texel row + mip0 wrap ------------------- */
    {
        uint8_t decoded[4] = { 127, 64, 0, 127 };  /* rows 32, 63, 63, 32 */
        uint8_t mip0[4] = { 1, 2, 3, 4 };          /* 2x2 */
        uint8_t out[32 * 32];
        uint8_t want[32 * 32];
        int sx, sy;

        check_eq(Munge_Bake(decoded, 2, 2, mip0, 2, 2, cm, out, 32, 32), 1,
                 "bake 2x2 ok");
        for (sy = 0; sy < 32; sy++) {
            int ly = sy / 16;
            if (ly > 1) { ly = 1; }
            for (sx = 0; sx < 32; sx++) {
                int lx = sx / 16;
                int light, row, tx, ty, p;

                if (lx > 1) { lx = 1; }
                light = decoded[ly * 2 + lx] << 1;
                row = (255 - light) >> 2;
                if (light < MUNGE_MINLIGHT) { row = (255 - MUNGE_MINLIGHT) >> 2; }
                tx = sx % 2; ty = sy % 2; p = mip0[ty * 2 + tx];
                want[sy * 32 + sx] = (uint8_t) ((3 * row + p) & 0xff);
            }
        }
        /* Quadrant rows: (0,0)->light254->row0; (16,0)->light128->row31;
         * (0,16)->light0->row63; (16,16)->light254->row0. */
        check_eq(out[0], (uint8_t) ((3 * 0 + 1) & 0xff), "2x2 out[0] row0");
        check_eq(out[16], (uint8_t) ((3 * 31 + 1) & 0xff), "2x2 out[16] row31");
        check_eq(out[16 * 32], (uint8_t) ((3 * 63 + 1) & 0xff), "2x2 out[32] row63");
        check_eq(out[16 * 32 + 16], (uint8_t) ((3 * 0 + 1) & 0xff), "2x2 out[528] row0");
        check_bytes(out, want, 32 * 32, "2x2 full surface");
    }

    /* --- 3c. bad args rejected ----------------------------------------- */
    {
        uint8_t d[1] = { 0 };
        uint8_t m[1] = { 0 };
        uint8_t o[16];

        check_eq(Munge_Bake(NULL, 1, 1, m, 1, 1, cm, o, 16, 16), 0, "bake null decoded");
        check_eq(Munge_Bake(d, 0, 1, m, 1, 1, cm, o, 16, 16), 0, "bake su=0");
        check_eq(Munge_Bake(d, 1, 1, m, 1, 1, NULL, o, 16, 16), 0, "bake null cm");
    }

    if (failures == 0) {
        printf("munge_selftest: all checks passed\n");
        return 0;
    }
    printf("munge_selftest: %d FAILURE(S)\n", failures);
    return 1;
}
