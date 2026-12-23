/*
 * munge.c — the surface-cache lighting bake (see munge.h).
 *
 * Pure integer arithmetic over caller memory; no libc, no allocation. The whole
 * point of this stage is that it runs once per face (lazily, when the face is
 * first drawn at a mip) so the span drawer downstream is a byte copy with no
 * per-pixel lighting (renderer.md §0.1, §8).
 *
 * Provenance: spec-derived (GPL v2 posture), see munge.h.
 */
#include "munge.h"

int Munge_LightToRow(int light)
{
    int v = light;

    if (v < MUNGE_MINLIGHT) {
        v = MUNGE_MINLIGHT;
    }
    if (v > 0xff) {
        v = 0xff;
    }
    return (0xff - v) >> 2;
}

/* The cells between the light samples, 16 >> mip texels each way; a single sample gets one
 * cell of its own (retail bakes nothing for it). */
int Munge_SurfaceDims(int su, int sv, int mip, int *outW, int *outH)
{
    if (su <= 0 || sv <= 0 || su > MUNGE_MAX_SAMPLES || sv > MUNGE_MAX_SAMPLES ||
        mip < 0 || mip >= MUNGE_MIPS) {
        return 0;
    }
    if (outW != NULL) { *outW = (su > 1 ? su - 1 : 1) * (MUNGE_SURFACE_SCALE >> mip); }
    if (outH != NULL) { *outH = (sv > 1 ? sv - 1 : 1) * (MUNGE_SURFACE_SCALE >> mip); }
    return 1;
}

/* PINNED: MungeTexture uses the stored 7-bit sample as is (the loader halved it,
 * decomp:124910). Checked against the retail capture at the same camera: undoubled light
 * plus the 0.8 gamma table reproduces its floor and wall colours within 2 levels. */
int Munge_StoredToLight(int stored)
{
    return stored < 0 ? 0 : stored > 255 ? 255 : stored;
}

/* The software renderer's choice at 0x48d890 (decomp 119905-119924). Not ported, because no
 * D3D path is: the distances are doubled when the D3D renderer is on (DAT_00692720), and mip 0
 * is forced while _DAT_006b828c is set. */
int Munge_MipForDepth(float depth, int wall)
{
    const float d = wall ? MUNGE_MIPDIST_WALL : MUNGE_MIPDIST;

    return d * 4.0f < depth ? 3 : d + d <= depth ? 2 : d <= depth ? 1 : 0;
}

int Munge_Bake(const uint8_t *decoded, int su, int sv,
               const uint8_t *tex, int texW, int texH,
               int offU, int offV,
               const uint8_t *colormap, int mip, uint8_t *out)
{
    int top[MUNGE_MAX_SAMPLES + 1], drop[MUNGE_MAX_SAMPLES + 1];
    int w, h, scale, cells, sy, i;

    if (decoded == NULL || tex == NULL || colormap == NULL || out == NULL ||
        texW <= 0 || texH <= 0 || !Munge_SurfaceDims(su, sv, mip, &w, &h)) {
        return 0;
    }
    scale = MUNGE_SURFACE_SCALE >> mip;
    /* PINNED (decomp: `0x16900 < H * (16 + W)`, 16 >> mip there): the staging copy is the
     * texture with one cell of wrapped columns. (Reading it as W*(W+H) refused every
     * 256x128 wall.) */
    if ((size_t) texH * ((size_t) texW + (size_t) scale) > MUNGE_STAGING_LIMIT) {
        return 0;
    }
    offU = ((offU % texW) + texW) % texW;
    offV = ((offV % texH) + texH) % texH;
    cells = w / scale;

    /* PINNED (MungeTexture 0x4a05e0 and its blitters 0x4a13f0, 0x4a15dc, 0x4a1750,
     * 0x4a188a, one per mip): samples sit on cell CORNERS; each is turned into a colormap
     * row in 8.8 first. Down the cell the row starts at the upper sample; across it the
     * LAST texel has the right-hand sample's row and the others step away from it. Every
     * division is exact: the values are multiples of 256. */
    for (sy = 0; sy < h; sy++) {
        const int      fy = sy % scale;
        const uint8_t *texRow = tex + (size_t) ((sy + offV) % texH) * (size_t) texW;
        int            tx = offU;

        if (fy == 0) {
            const uint8_t *upper = decoded + (size_t) (sy / scale) * (size_t) su;
            const uint8_t *lower = (sy / scale + 1 < sv) ? upper + su : upper;

            for (i = 0; i <= cells; i++) {
                const int lx = i < su ? i : su - 1;

                top[i]  = Munge_LightToRow(Munge_StoredToLight(upper[lx])) << 8;
                drop[i] = ((Munge_LightToRow(Munge_StoredToLight(lower[lx])) << 8) - top[i]) /
                          scale;
            }
        }
        for (i = 0; i < cells; i++) {
            const int right = top[i + 1] + drop[i + 1] * fy;
            const int step = (right - (top[i] + drop[i] * fy)) / scale;
            int       row = right - (scale - 1) * step, k = scale;

            /* a colormap row is 256 entries, so the 8.8 row without its fraction is the
             * offset of the row */
            while (k > 0) {
                int            run = (texW - tx < k) ? texW - tx : k;
                const uint8_t *src = texRow + tx;

                k -= run;
                tx = (tx + run == texW) ? 0 : tx + run;
                for (; run > 0; run--) {
                    *out++ = colormap[(row & ~0xff) + *src++];
                    row += step;
                }
            }
        }
    }
    return 1;
}
