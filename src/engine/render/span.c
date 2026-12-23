/*
 * span.c — span rasteriser core (see span.h for the evidence map).
 *
 * Pure integer arithmetic over caller memory: no libc beyond <stdint.h>, no
 * memcpy/memset, so this object contributes no non-PAL undefined symbols to
 * the engine boundary check.
 *
 * Provenance: spec-derived (GPL v2 posture), see span.h.
 */
#include "span.h"

void Ren_TextureInit(Ren_Texture *tex, const uint8_t *pixels,
                     int width, int height, int stride)
{
    if (!tex)
        return;
    tex->pixels = pixels;
    tex->width  = width;
    tex->height = height;
    tex->stride = stride > 0 ? stride : width;
    tex->wrap   = 0;
    /* Raw-texture default clamp: last texel inclusive (port decision). */
    {   /* compute in 64-bit and saturate: (dim-1)*65536 overflows int32 for dim>32769 */
        int64_t uc = (width  > 0) ? (int64_t)(width  - 1) * REN_FIXED_ONE + (REN_FIXED_ONE - 1) : 0;
        int64_t vc = (height > 0) ? (int64_t)(height - 1) * REN_FIXED_ONE + (REN_FIXED_ONE - 1) : 0;
        tex->uClampMax = uc > INT32_MAX ? INT32_MAX : (int32_t)uc;
        tex->vClampMax = vc > INT32_MAX ? INT32_MAX : (int32_t)vc;
    }
}

int32_t Ren_MipClampMax(int dim, int scale)
{
    long long v;

    if (dim <= 0 || scale <= 0)
        return 0;
    /* Pinned formula (renderer.md §6): (dim - 1) * scale * 0x10000 - 0x10000. */
    v = (long long)(dim - 1) * (long long)scale * 0x10000LL - 0x10000LL;
    if (v < 0)
        v = 0;                 /* degenerate guard, see span.h */
    if (v > 0x7fffffffLL)
        v = 0x7fffffffLL;
    return (int32_t)v;
}

void Ren_DrawStateInit(Ren_DrawState *ds, Ren_Framebuffer *fb)
{
    if (!ds)
        return;
    ds->fb      = fb;
    ds->clipX0  = 0;
    ds->clipX1  = fb ? fb->width  - 1 : -1;
    ds->clipY0  = 0;
    ds->clipY1  = fb ? fb->height - 1 : -1;
    ds->zbuf    = 0;
    ds->zstride = 0;
    ds->z       = 0xffffu;     /* far: the port's Z clear value (README) */
    ds->zTest   = 0;
    ds->zWrite  = 0;
    ds->zNeed   = 0;
    ds->zUser   = 0;
}

/* Clip a span to the draw state. Returns 0 when the span is fully outside. */
static int clip_span(const Ren_DrawState *ds, int *x0, int *x1, int y)
{
    if (!ds || !ds->fb || !ds->fb->pixels)
        return 0;
    if (y < ds->clipY0 || y > ds->clipY1)
        return 0;
    if (*x0 < ds->clipX0)
        *x0 = ds->clipX0;
    if (*x1 > ds->clipX1)
        *x1 = ds->clipX1;
    return *x0 <= *x1;
}

/* A span writes where it is strictly nearer: z < zbuf, small values being near (span.h). */
static int z_pass(const Ren_DrawState *ds, int y, int x)
{
    if (!ds->zbuf || !ds->zTest)
        return 1;
    return ds->z < ds->zbuf[(size_t)y * (size_t)ds->zstride + (size_t)x];
}

static void z_store(const Ren_DrawState *ds, int y, int x)
{
    if (ds->zbuf && ds->zWrite)
        ds->zbuf[(size_t)y * (size_t)ds->zstride + (size_t)x] = ds->z;
}

/* Have a zbuf that is filled on demand filled under the span. A span carries no 1/depth, so
 * it claims to be nearer than anything; the answer is then always "go on". */
static int z_ready(Ren_DrawState *ds, int y, int x0, int x1)
{
    if (ds->zbuf == NULL || ds->zNeed == NULL || (!ds->zTest && !ds->zWrite))
        return 1;
    return ds->zNeed(ds, x0, y, x1, y, 1.0e30f, 0.0f) || !ds->zTest;
}

void Ren_DrawSolidSpan(Ren_DrawState *ds, int x0, int x1, int y, uint8_t color)
{
    int x;

    if (!clip_span(ds, &x0, &x1, y) || !z_ready(ds, y, x0, x1))
        return;
    for (x = x0; x <= x1; x++) {
        if (!z_pass(ds, y, x))
            continue;
        ds->fb->pixels[(size_t)y * (size_t)ds->fb->stride + (size_t)x] = color;
        z_store(ds, y, x);
    }
}

/* n texels along (u, v) += (du, dv) in 16.16, all known to lie inside the texture. */
static void span_copy(uint8_t *dst, int n, const uint8_t *src, size_t stride,
                      uint32_t u, uint32_t v, uint32_t du, uint32_t dv)
{
    for (; n >= 4; n -= 4, dst += 4) {
        dst[0] = src[(v >> 16) * stride + (u >> 16)]; u += du; v += dv;
        dst[1] = src[(v >> 16) * stride + (u >> 16)]; u += du; v += dv;
        dst[2] = src[(v >> 16) * stride + (u >> 16)]; u += du; v += dv;
        dst[3] = src[(v >> 16) * stride + (u >> 16)]; u += du; v += dv;
    }
    for (; n > 0; n--) {
        *dst++ = src[(v >> 16) * stride + (u >> 16)];
        u += du;
        v += dv;
    }
}

void Ren_DrawTexturedSpan(Ren_DrawState *ds, int x0, int x1, int y,
                          const Ren_Texture *tex,
                          int32_t u0, int32_t v0, int32_t du, int32_t dv)
{
    int64_t u, v;               /* 64-bit accumulators: u0+du*len must not overflow int32 */
    int64_t uMax, vMax, uLast, vLast;
    int origX0 = x0;
    int x, noZ;

    if (!clip_span(ds, &x0, &x1, y))
        return;
    if (!tex || !tex->pixels || tex->width <= 0 || tex->height <= 0
        || tex->stride < tex->width || !z_ready(ds, y, x0, x1))
        return;

    /*
     * Per-pixel clamp bounds (port decision: the note pins the span-start
     * clamp; per-pixel is the memory-safe generalisation). Never exceed the
     * real texture extent regardless of what clamp the caller set.
     */
    uLast = (int64_t)(tex->width  - 1) * REN_FIXED_ONE + (REN_FIXED_ONE - 1);
    vLast = (int64_t)(tex->height - 1) * REN_FIXED_ONE + (REN_FIXED_ONE - 1);
    uMax = tex->uClampMax > 0 ? tex->uClampMax : uLast;
    vMax = tex->vClampMax > 0 ? tex->vClampMax : vLast;
    if (uMax > uLast) uMax = uLast;
    if (vMax > vLast) vMax = vLast;
    if (uMax < 0) uMax = 0;
    if (vMax < 0) vMax = 0;

    /* Clipping advances the affine coordinates consistently. */
    u = (int64_t)u0 + ((int64_t)x0 - (int64_t)origX0) * (int64_t)du;
    v = (int64_t)v0 + ((int64_t)x0 - (int64_t)origX0) * (int64_t)dv;

    /* The common case: no Z stage and both ends inside the clamp range, hence every pixel
     * between them too, so nothing below would ever clamp. */
    noZ = ds->zbuf == 0 || (!ds->zTest && !ds->zWrite);
    if (noZ && !tex->wrap && uMax <= INT32_MAX && vMax <= INT32_MAX) {
        int     n = x1 - x0 + 1;
        int64_t ue = u + (int64_t)du * (n - 1), ve = v + (int64_t)dv * (n - 1);

        if (u >= 0 && u <= uMax && ue >= 0 && ue <= uMax &&
            v >= 0 && v <= vMax && ve >= 0 && ve <= vMax) {
            span_copy(&ds->fb->pixels[(size_t)y * (size_t)ds->fb->stride + (size_t)x0], n,
                      tex->pixels, (size_t)tex->stride, (uint32_t)u, (uint32_t)v,
                      (uint32_t)du, (uint32_t)dv);
            return;
        }
    }

    if (tex->wrap) {
        const int64_t uSize = (int64_t)tex->width * REN_FIXED_ONE;
        const int64_t vSize = (int64_t)tex->height * REN_FIXED_ONE;

        if (u < 0 || u >= uSize) { u %= uSize; if (u < 0) u += uSize; }
        if (v < 0 || v >= vSize) { v %= vSize; if (v < 0) v += vSize; }
        if (noZ && uSize < 0x40000000 && vSize < 0x40000000 &&
            du > -uSize && du < uSize && dv > -vSize && dv < vSize) {
            /* same steps in 32 bits: one wrap per step is enough */
            const uint8_t *src = tex->pixels;
            uint8_t       *dst = &ds->fb->pixels[(size_t)y * (size_t)ds->fb->stride];
            const size_t   stride = (size_t)tex->stride;
            const int32_t  us = (int32_t)uSize, vs = (int32_t)vSize;
            int32_t        a = (int32_t)u, b = (int32_t)v;

            for (x = x0; x <= x1; x++) {
                dst[x] = src[(size_t)(b >> 16) * stride + (size_t)(a >> 16)];
                a += du; if (a >= us) a -= us; else if (a < 0) a += us;
                b += dv; if (b >= vs) b -= vs; else if (b < 0) b += vs;
            }
            return;
        }
        for (x = x0; x <= x1; x++) {
            if (z_pass(ds, y, x)) {
                ds->fb->pixels[(size_t)y * (size_t)ds->fb->stride + (size_t)x] =
                    tex->pixels[(size_t)(v >> 16) * (size_t)tex->stride + (size_t)(u >> 16)];
                z_store(ds, y, x);
            }
            u += du; while (u >= uSize) u -= uSize; while (u < 0) u += uSize;
            v += dv; while (v >= vSize) v -= vSize; while (v < 0) v += vSize;
        }
        return;
    }

    for (x = x0; x <= x1; x++) {
        int32_t su, sv;

        if (u < 0)          u = 0;
        else if (u > uMax)  u = uMax;
        if (v < 0)          v = 0;
        else if (v > vMax)  v = vMax;

        su = (int32_t)(u >> 16);
        sv = (int32_t)(v >> 16);

        if (z_pass(ds, y, x)) {
            ds->fb->pixels[(size_t)y * (size_t)ds->fb->stride + (size_t)x] =
                tex->pixels[(size_t)sv * (size_t)tex->stride + (size_t)su];
            z_store(ds, y, x);
        }
        u += (int64_t)du;
        v += (int64_t)dv;
    }
}

int32_t Ren_FixedFromWorld(double num, double w)
{
    double q;

    if (w == 0.0)
        return 0;              /* documented guard: the original divided unchecked */
    q = num * 65536.0 / w;
    /*
     * Chop = truncation toward zero, which is what C's (int) cast does (the
     * x87 bracket made the original's casts chop, renderer.md §3). Out-of-range
     * saturates instead of invoking UB; the original's fistp produced
     * 0x80000000 (documented deviation, README).
     */
    if (q >= 2147483648.0)
        return 0x7fffffff;
    if (q <= -2147483648.0)
        return (int32_t)-2147483647LL - 1;
    return (int32_t)q;
}
