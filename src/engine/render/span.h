/*
 * span.h — Take No Prisoners (Vampire engine) RENDERER subsystem: the span
 * rasteriser core.
 *
 * Phase 3 renderer slice. This is the port of the span-drawer family described
 * in research/notes/analysis/renderer.md §7/§8: the per-span drawers installed
 * into DAT_006b5ca4 by R_EmitFace 0x48d740 — chiefly the default opaque affine
 * copier R_PolysetDrawSpans8 0x49d410, and the Z-tested flat fill
 * R_FillSpanZ 0x48d670.
 *
 * WHAT THE NOTE PINS (all citations renderer.md):
 *   - The main drawer is a PURE AFFINE BYTE COPY out of the baked surface cache:
 *     no per-pixel colormap, no lightmap read (§0.1, §8 "There is no colormap
 *     lookup and no lightmap read in this loop"). Lighting is baked by
 *     MungeTexture, which is NOT this lane.
 *   - Texture coordinates are 16.16 fixed point (§13.7), stepped per pixel in
 *     16.16 (§8 step 3), indexed into the surface with a row stride
 *     (§8 step 3, DAT_006b5d4c).
 *   - Per span start the original computes U = round(U_num * 65536 / w) +
 *     scroll and clamps into [0, clampMax], clampMax = (dim-1)*scale*0x10000 -
 *     0x10000 with scale = 0x10 >> mip (§6 mip-select, §8 step 2). The clamp
 *     maxima are PRECOMPUTED per face (DAT_006afc3c / DAT_006afc44), so this
 *     API takes them as texture state, exactly like the original.
 *   - The Z buffer is 16-bit (§0.2, §10). Retail's Z-tested fills keep 1/depth, larger is
 *     nearer, and write where `zbuf < z` (FUN_0048d670, FUN_0048d6c0). THE PORT KEEPS THE
 *     COMPLEMENT, 65535 minus that: smaller is nearer, 0xffff is empty, and a span writes
 *     where `z < zbuf`. (Sprites, which carry a z per pixel, pass on equality too,
 *     sprite.c.) Everything that fills or reads `zbuf` here uses that one convention.
 *     Opaque world spans do NOT depth-test (BSP order does that; §10 "the Z buffer is not
 *     used for opaque BSP ordering"), so the Z stage is opt-in: zbuf == NULL means no test
 *     and no update.
 *   - The float->fixed conversion at span start is an (int) cast under the
 *     x87 24-bit/chop context (§3), i.e. truncation toward zero. Ren_FixedFromWorld
 *     reproduces the chop (portable: C's (int) cast truncates toward zero);
 *     the 24-bit MANTISSA truncation is not reproducible portably and is a
 *     documented deviation (renderer.md §13.1, render/README.md).
 *
 * PORT DECISIONS where the note is silent (see render/README.md):
 *   - Texel extraction is (u >> 16) / (v >> 16) (the note says "stepping U/V in
 *     16.16 and indexing the baked surface" without the shift; >>16 is the only
 *     reading consistent with the 16.16 coordinates and the clamp formula).
 *   - The clamp is applied per pixel, not only at span start (the note pins the
 *     span-start clamp; per-pixel clamping is the memory-safe generalisation).
 *   - Raw (non-munged) caller textures default to a last-texel-inclusive clamp
 *     (dim-1)*0x10000 + 0xFFFF; the pinned mip formula is available via
 *     Ren_MipClampMax() for munged surfaces.
 *   - Far Z clear value 0xFFFF (the note pins that Z is cleared per frame and
 *     that the retail test is zbuf < z (reverse-Z), not the clear constant).
 *
 * DELIBERATE HOOKS (not implemented, clearly marked in span.c):
 *   - translucency (transtbl.lmp blend, FUN_0048d6c0) — needs the transtbl
 *     table, owned by the tex/colour lane.
 *   - lightmap/colormap blending — baked away for world faces (§0.1); sprites
 *     need the 64x256 colormap, owned by the tex/colour lane.
 *   - per-16-pixel w/U/V re-derivation (the perspective span-start division is
 *     the caller's: this core consumes u0/v0/du/dv).
 *
 * Platform surface: none (pure integer arithmetic over caller memory).
 * Portable C11; no libc beyond <stdint.h>/<stddef.h>, no memcpy/memset.
 *
 * Provenance: spec-derived (GPL v2 posture), from renderer.md.
 */
#ifndef TNP_RENDER_SPAN_H
#define TNP_RENDER_SPAN_H

#include <stdint.h>

#include "fb.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 16.16 fixed-point unit (renderer.md §13.7). */
#define REN_FIXED_ONE 0x10000

/* Depth of a pixel as retail stores it: (REN_Z_SCALE / w - REN_Z_OFFSET) / 65536 in 16 bits;
 * the port's zbuf holds 65535 minus that. */
#define REN_Z_SCALE  85943240704.0f
#define REN_Z_OFFSET 2686504.25f

/* 0x499c3b: that value for one 1/w, stored as its complement, so that smaller is nearer. */
static inline uint16_t Ren_Z16(float invDepth)
{
    const float z = (invDepth * REN_Z_SCALE - REN_Z_OFFSET) / 65536.0f;

    if (!(z > 0.0f))
        return 0xFFFFu;
    return z < 65535.0f ? (uint16_t) (65535 - (int) z) : 0;
}

/*
 * A baked surface-cache record: the byte buffer MungeTexture would have
 * produced (row-major palette indices, `stride` bytes per row). The clamp
 * maxima are 16.16 and precomputed, mirroring DAT_006afc3c / DAT_006afc44.
 * Ren_TextureInit sets the raw-texture default clamp (see README); a caller
 * porting the munge path overwrites them with Ren_MipClampMax(dim, 0x10 >> mip).
 */
typedef struct Ren_Texture {
    const uint8_t *pixels;
    int     width;       /* texels per row (logical)          */
    int     height;      /* rows                              */
    int     stride;      /* bytes per row (>= width)          */
    int32_t uClampMax;   /* inclusive 16.16 U clamp           */
    int32_t vClampMax;   /* inclusive 16.16 V clamp           */
    int            wrap;        /* repeat instead of clamping (raw world textures) */
} Ren_Texture;

/* Init with the raw last-texel-inclusive clamp (port decision, README). */
void Ren_TextureInit(Ren_Texture *tex, const uint8_t *pixels,
                     int width, int height, int stride);

/*
 * The pinned mip-aware clamp maximum: (dim - 1) * scale * 0x10000 - 0x10000
 * (renderer.md §6), guarded to >= 0 so degenerate dimensions clamp to texel 0
 * instead of producing a negative range. `scale` is 0x10 >> mip for a munged
 * surface, 1 for a raw texture.
 */
int32_t Ren_MipClampMax(int dim, int scale);

/*
 * Per-draw target state: framebuffer + clip rectangle (inclusive bounds,
 * mirroring the original's clipped span bounds) + optional 16-bit Z stage.
 * zbuf == NULL disables the Z stage entirely (the opaque world path).
 * When enabled, a span's pixel is written iff `z < zbuf` (smaller is nearer, see above), and
 * z is stored wherever a pixel is written when zWrite is set.
 */
typedef struct Ren_DrawState {
    Ren_Framebuffer *fb;
    int clipX0, clipX1;   /* inclusive column bounds */
    int clipY0, clipY1;   /* inclusive row bounds    */
    uint16_t *zbuf;       /* NULL = no Z stage       */
    int       zstride;    /* entries per Z row       */
    uint16_t  z;          /* constant span depth     */
    int       zTest;      /* 1 = gate writes on z < zbuf */
    int       zWrite;     /* 1 = store z where a pixel is written */
    /* When set, zbuf holds nothing until it is asked for: call this with the inclusive
     * rectangle that is about to be read or written, clipped to the frame, and the largest
     * and the smallest 1/depth of what is to be drawn there (0 = not known). Returns 0, and
     * leaves the rectangle as it was, when all of zbuf there is nearer than the largest, i.e.
     * the test would fail at every pixel. */
    int     (*zNeed)(struct Ren_DrawState *ds, int x0, int y0, int x1, int y1, float near,
                     float least);
    void     *zUser;      /* for zNeed */
} Ren_DrawState;

/* Full-framebuffer clip, no Z stage. */
void Ren_DrawStateInit(Ren_DrawState *ds, Ren_Framebuffer *fb);

/*
 * Solid span, the R_FillSpanZ 0x48d670 shape: fill x0..x1 (inclusive) on row y
 * with `color`, honouring the clip rect and the optional Z stage.
 */
void Ren_DrawSolidSpan(Ren_DrawState *ds, int x0, int x1, int y, uint8_t color);

/*
 * Affine texture-mapped span, the R_PolysetDrawSpans8 0x49d410 shape minus the
 * baked-lighting precondition's mip machinery: at x0 the coordinate pair is
 * (u0, v0); each pixel steps U += du, V += dv in 16.16; the texel is
 * tex->pixels[(v >> 16) * tex->stride + (u >> 16)]; u/v are clamped per pixel
 * into [0, uClampMax] / [0, vClampMax]. Clipping advances the coordinates
 * consistently (the first written pixel at x uses u0 + (x - x0) * du).
 *
 * The 16-pixel unroll of the original (§8 step 3) is an optimisation, not
 * semantics, and is not reproduced.
 */
void Ren_DrawTexturedSpan(Ren_DrawState *ds, int x0, int x1, int y,
                          const Ren_Texture *tex,
                          int32_t u0, int32_t v0, int32_t du, int32_t dv);

/*
 * The pinned span-start float->fixed conversion: (int)(num * 65536 / w), i.e.
 * truncation toward zero (the chop the x87 bracket enabled, renderer.md §3).
 * The 24-bit mantissa half of the bracket is NOT emulated (README deviation).
 */
int32_t Ren_FixedFromWorld(double num, double w);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_SPAN_H */
