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

/* Surface size in texels: 16 per light sample on each axis. The 0x16900 limit belongs
 * to the source-texture staging copy (Munge_Bake), NOT to the surface: applying it here
 * left every floor larger than 304x304 unlit. Only a sanity bound applies. */
int Munge_SurfaceDims(int su, int sv, int *outW, int *outH)
{
    if (su <= 0 || sv <= 0 || su > 256 || sv > 256) {
        return 0;
    }
    if (outW != NULL) { *outW = su * MUNGE_SURFACE_SCALE; }
    if (outH != NULL) { *outH = sv * MUNGE_SURFACE_SCALE; }
    return 1;
}

/* PINNED: MungeTexture uses the stored 7-bit sample as is (the loader halved it,
 * decomp:124910). Checked against the retail capture at the same camera: undoubled light
 * plus the 0.8 gamma table reproduces its floor and wall colours within 2 levels. */
int Munge_StoredToLight(int stored)
{
    return stored < 0 ? 0 : stored > 255 ? 255 : stored;
}

int Munge_Bake(const uint8_t *decoded, int su, int sv,
               const uint8_t *mip0, int texW, int texH,
               int offU, int offV,
               const uint8_t *colormap,
               uint8_t *out, int outW, int outH)
{
    int sx, sy;

    if (decoded == NULL || mip0 == NULL || colormap == NULL || out == NULL) {
        return 0;
    }
    if (su <= 0 || sv <= 0 || texW <= 0 || texH <= 0 || outW <= 0 || outH <= 0) {
        return 0;
    }
    /* PINNED (decomp: `0x16900 < H * (16 + W)`): the staging copy is the texture with
     * 16 wrapped columns. (Reading it as W*(W+H) refused every 256x128 wall.) */
    if ((size_t) texH * ((size_t) texW + MUNGE_SURFACE_SCALE) > MUNGE_STAGING_LIMIT) {
        return 0;
    }
    offU = ((offU % texW) + texW) % texW;
    offV = ((offV % texH) + texH) % texH;

    /* PINNED (MungeTexture 0x4a05e0): samples sit on 16-texel cell CORNERS; each is
     * turned into a colormap row in 8.8 first, and the row is then interpolated along
     * both cell axes. The last sample column/row has no cell to its right/below, so
     * the surface's last 16 texels simply hold it. */
    for (sy = 0; sy < outH; sy++) {
        int            ly = sy / MUNGE_SURFACE_SCALE, fy = sy % MUNGE_SURFACE_SCALE;
        int            ly1;
        const uint8_t *texRow = mip0 + (size_t) ((sy + offV) % texH) * (size_t) texW;
        uint8_t       *dst = out + (size_t) sy * (size_t) outW;
        int            tx = offU;

        if (ly >= sv) { ly = sv - 1; }
        ly1 = (ly + 1 < sv) ? ly + 1 : ly;
        for (sx = 0; sx < outW; sx += MUNGE_SURFACE_SCALE) {
            int lx = sx / MUNGE_SURFACE_SCALE, lx1, a, b, c, d, left, step, k;

            if (lx >= su) { lx = su - 1; }
            lx1 = (lx + 1 < su) ? lx + 1 : lx;
            a = Munge_LightToRow(Munge_StoredToLight(decoded[ly * su + lx])) << 8;
            b = Munge_LightToRow(Munge_StoredToLight(decoded[ly * su + lx1])) << 8;
            c = Munge_LightToRow(Munge_StoredToLight(decoded[ly1 * su + lx])) << 8;
            d = Munge_LightToRow(Munge_StoredToLight(decoded[ly1 * su + lx1])) << 8;
            left = a + (c - a) * fy / MUNGE_SURFACE_SCALE;
            step = (b + (d - b) * fy / MUNGE_SURFACE_SCALE - left) / MUNGE_SURFACE_SCALE;
            /* rows are 256 entries, so the 8.8 row without its fraction is an offset */
            k = (outW - sx < MUNGE_SURFACE_SCALE) ? outW - sx : MUNGE_SURFACE_SCALE;
            while (k > 0) {
                int            run = (texW - tx < k) ? texW - tx : k;
                const uint8_t *src = texRow + tx;

                k -= run;
                tx = (tx + run == texW) ? 0 : tx + run;
                for (; run > 0; run--) {
                    *dst++ = colormap[(left & ~0xff) + *src++];
                    left += step;
                }
            }
        }
    }
    return 1;
}
