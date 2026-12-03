/*
 * munge.c — the surface-cache lighting bake (see munge.h).
 *
 * Pure integer arithmetic over caller memory; no libc, no allocation. The whole
 * point of this stage is that it runs once per face (lazily, when the face is
 * first drawn at a mip) so the span drawer downstream is a byte copy with no
 * per-pixel lighting (renderer.md §0.1, §8).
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

int Munge_SurfaceDims(int su, int sv, int *outW, int *outH)
{
    long w;
    long h;

    if (outW == NULL || outH == NULL || su <= 0 || sv <= 0) {
        return 0;
    }
    w = (long) su * MUNGE_SURFACE_SCALE;
    h = (long) sv * MUNGE_SURFACE_SCALE;
    if (w <= 0 || h <= 0) {
        return 0;
    }
    if ((unsigned long) (w * h) > (unsigned long) MUNGE_MAX_SURFACE_TEXELS) {
        return 0;
    }
    *outW = (int) w;
    *outH = (int) h;
    return 1;
}

int Munge_Bake(const uint8_t *decoded, int su, int sv,
               const uint8_t *mip0, int texW, int texH,
               const uint8_t *colormap,
               uint8_t *out, int outW, int outH)
{
    int sx;
    int sy;

    if (decoded == NULL || mip0 == NULL || colormap == NULL || out == NULL) {
        return 0;
    }
    if (su <= 0 || sv <= 0 || texW <= 0 || texH <= 0 || outW <= 0 || outH <= 0) {
        return 0;
    }

    for (sy = 0; sy < outH; sy++) {
        int ly = sy / MUNGE_SURFACE_SCALE;
        int rowBase = sy * outW;

        if (ly >= sv) {
            ly = sv - 1;
        }
        for (sx = 0; sx < outW; sx++) {
            int lx = sx / MUNGE_SURFACE_SCALE;
            int light;
            int row;
            int tx;
            int ty;

            if (lx >= su) {
                lx = su - 1;
            }
            /* Reconstruct the full-range light from the stored 7-bit value. */
            light = (int) decoded[ly * su + lx] << 1;
            row = Munge_LightToRow(light);

            /* Wrap the raw mip0 into the (larger) surface. */
            tx = sx % texW;
            ty = sy % texH;

            out[rowBase + sx] =
                colormap[(size_t) row * MUNGE_COLORMAP_COLS + (size_t) mip0[(size_t) ty * texW + (size_t) tx]];
        }
    }
    return 1;
}
