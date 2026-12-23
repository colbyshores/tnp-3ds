/* mipgen.c — see mipgen.h.
 * Provenance: spec-derived, see mipgen.h. */
#include "mipgen.h"

#include "formats.h"

#include <stdlib.h>
#include <string.h>

void mip_halve(const uint8_t *src, int w, int h, const uint8_t pal[PAL_BYTES],
               uint8_t *dst)
{
    int x, y, k;
    for (y = 0; y < h / 2; y++) {
        const uint8_t *r0 = src + (size_t)(2 * y) * (size_t)w;
        for (x = 0; x < w / 2; x++) {
            int c[4], sum[3] = { 0, 0, 0 }, n = 0, v = 0;
            c[0] = r0[2 * x]; c[1] = r0[2 * x + 1];
            c[2] = r0[w + 2 * x]; c[3] = r0[w + 2 * x + 1];
            for (k = 0; k < 4; k++) {
                if (c[k] == 0) continue;
                sum[0] += pal[3 * c[k]];
                sum[1] += pal[3 * c[k] + 1];
                sum[2] += pal[3 * c[k] + 2];
                n++;
            }
            if (n > 0) {
                v = pal_nearest(pal, sum[0] / n, sum[1] / n, sum[2] / n);
                if (v == 0) v = 1;
            }
            *dst++ = (uint8_t)v;
        }
    }
}

int tex_build(const uint8_t *mip0, int w, int h, const uint8_t pal[PAL_BYTES],
              const uint8_t *const mips[4], outbuf_t *out, tool_err err)
{
    const uint8_t *level = mip0;
    uint32_t ofs = 20;
    int i;

    if (w < TEX_DIM_MIN || h < TEX_DIM_MIN || w > TEX_DIM_MAX || h > TEX_DIM_MAX ||
        (w & (w - 1)) != 0 || (h & (h - 1)) != 0)
        return tool_fail(err, "a texture side must be a power of two from %d to %d; this is %dx%d",
                         TEX_DIM_MIN, TEX_DIM_MAX, w, h);
    ob_u16(out, (uint32_t)w);
    ob_u16(out, (uint32_t)h);
    for (i = 0; i < 4; i++) {
        ob_u32(out, ofs);
        ofs += (uint32_t)((w >> i) * (h >> i));
    }
    ob_put(out, mip0, (size_t)w * (size_t)h);
    for (i = 1; i < 4; i++) {
        size_t   sz = (size_t)(w >> i) * (size_t)(h >> i), at = out->n;
        uint8_t *tmp;
        if (mips != NULL && mips[i] != NULL) {
            ob_put(out, mips[i], sz);
        } else {
            tmp = (uint8_t *)malloc(sz);
            if (tmp == NULL) return tool_fail(err, "out of memory");
            mip_halve(level, w >> (i - 1), h >> (i - 1), pal, tmp);
            ob_put(out, tmp, sz);
            free(tmp);
        }
        if (out->oom) return tool_fail(err, "out of memory");
        level = out->p + at;   /* the next append comes after its last use */
    }
    return 0;
}

int tex_open(const uint8_t *d, size_t n, int *w, int *h,
             const uint8_t *mips[4], tool_err err)
{
    fmt_result_t r;
    int i;
    if (tex_validate(d, n, &r) != 0) return tool_fail(err, "%.250s", r.msg);
    *w = rds16(d);
    *h = rds16(d + 2);
    for (i = 0; i < 4; i++) mips[i] = d + rd32(d + 4 + 4 * i);
    return 0;
}
