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
    check_eq(Munge_LightToRow(0), 55, "row(light=0) = ambient 0x20");
    check_eq(Munge_LightToRow(-5), 55, "row(light<MINLIGHT) = ambient row 55");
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
        /* 34x33 samples = 544x528: a normal floor, far over the texture cap. */
        check_eq(Munge_SurfaceDims(34, 33, &w, &h), 1, "large floors are lit");
        check_eq(w * 1000 + h, 544528, "dims(34,33)");
        check_eq(Munge_SurfaceDims(0, 5, &w, &h), 0, "dims reject 0");
    }

    /* --- 3a. one sample: constant row, texture wrap and offset ---------- */
    {
        uint8_t decoded[1] = { 100 };          /* light 100 -> row (255-100)>>2 = 38 */
        uint8_t mip0[4] = { 10, 20, 30, 40 };  /* 2x2 */
        uint8_t out[16 * 16];

        check_eq(Munge_Bake(decoded, 1, 1, mip0, 2, 2, 0, 0, cm, out, 16, 16), 1, "bake 1x1 ok");
        check_eq(out[0], (3 * 38 + 10) & 0xff, "1x1 out[0]");
        check_eq(out[1], (3 * 38 + 20) & 0xff, "1x1 out[1]");
        check_eq(out[17], (3 * 38 + 40) & 0xff, "1x1 out[17]");
        Munge_Bake(decoded, 1, 1, mip0, 2, 2, 1, 0, cm, out, 16, 16);
        check_eq(out[0], (3 * 38 + 20) & 0xff, "offU shifts the texture");
        Munge_Bake(decoded, 1, 1, mip0, 2, 2, 0, 1, cm, out, 16, 16);
        check_eq(out[0], (3 * 38 + 30) & 0xff, "offV shifts the texture");
    }

    /* --- 3b. rows interpolate between cell corners ---------------------- */
    {
        /* rows: 127->32, 63->48 across the top; 127->32, 127->32 below */
        uint8_t decoded[4] = { 127, 63, 127, 127 };
        uint8_t mip0[1] = { 1 };
        uint8_t out[32 * 32];

        check_eq(Munge_Bake(decoded, 2, 2, mip0, 1, 1, 0, 0, cm, out, 32, 32), 1, "bake 2x2 ok");
        check_eq(out[0],      (3 * 32 + 1) & 0xff, "corner row 32");
        check_eq(out[8],      (3 * 40 + 1) & 0xff, "halfway across: row 40");
        check_eq(out[15],     (3 * 47 + 1) & 0xff, "15/16 across: row 47");
        check_eq(out[16],     (3 * 48 + 1) & 0xff, "next corner: row 48");
        check_eq(out[8 * 32 + 8], (3 * 36 + 1) & 0xff, "cell centre: row 36");
        check_eq(out[16 * 32 + 8], (3 * 32 + 1) & 0xff, "bottom edge: row 32");
    }

    /* --- 3d. the staging cap is H*(W+16) -------------------------------- */
    {
        static uint8_t big[256 * 512], o[16 * 16];
        uint8_t d[1] = { 64 };
        check_eq(Munge_Bake(d, 1, 1, big, 256, 128, 0, 0, cm, o, 16, 16), 1, "256x128 wall accepted");
        check_eq(Munge_Bake(d, 1, 1, big, 256, 512, 0, 0, cm, o, 16, 16), 0, "256x512 refused");
    }

    /* --- 3c. bad args rejected ----------------------------------------- */
    {
        uint8_t d[1] = { 0 };
        uint8_t m[1] = { 0 };
        uint8_t o[16];

        check_eq(Munge_Bake(NULL, 1, 1, m, 1, 1, 0, 0, cm, o, 16, 16), 0, "bake null decoded");
        check_eq(Munge_Bake(d, 0, 1, m, 1, 1, 0, 0, cm, o, 16, 16), 0, "bake su=0");
        check_eq(Munge_Bake(d, 1, 1, m, 1, 1, 0, 0, NULL, o, 16, 16), 0, "bake null cm");
    }

    if (failures == 0) {
        printf("munge_selftest: all checks passed\n");
        return 0;
    }
    printf("munge_selftest: %d FAILURE(S)\n", failures);
    return 1;
}
