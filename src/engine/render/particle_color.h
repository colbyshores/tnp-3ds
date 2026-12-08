/*
 * particle_color.h — the deterministic colour-selection + software box-fill half of
 * the particle render consumer. Render lane (Ren_*). Companion to particle.h, which
 * owns the pool + the pinned centred draw projection (Ren_ParticleProject) + the
 * rasterise seam (Ren_ParticleRasterFn).
 *
 * This module closes the two gaps particle.h explicitly left open: the colour pick
 * (FUN_0048cfc0 + the FUN_00482920 palette->RGB lookup) and the software fill
 * (FUN_0048d230 -> the flat span fill FUN_0048d670). It ports ONLY the deterministic
 * half and keeps every RNG / palette-content / blend / Direct3D dependency as an
 * explicit caller seam — no colour, palette, or RNG visual is invented here.
 *
 * WHAT IS PINNED (read-only snapshot ~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c;
 * cited by address, which is stable across snapshot line-number offsets):
 *
 *   COLOUR SELECTOR — FUN_0048cfc0 @ 0x48cfc0 (size 465, 3 callers). The consumer sets
 *     DAT_0069157c = the current particle record, then calls it. It reads, per record:
 *       +0x18 (byte)  sprite byte  -> base palette index  (bVar1)
 *       +0x1c (float) scalar5      -> float threshold     (fVar2)
 *       +0x28 (byte)  effect byte  -> style selector      (the switch value)
 *     and switches on the effect byte:
 *       * DEFAULT (and every byte not listed below) -> returns the sprite byte (bVar1)
 *         UNCHANGED. This is fully deterministic: no RNG, no table. The palette index IS
 *         the sprite byte.
 *       * RNG, 4-bit quantised (0xd,0xf,0x11,0x1b,0x1e,0x21,0x29,0x2a,0x2c):
 *         (&DAT_0051a9c0)[((rand & 0xff) >> 4) + sprite*0x10] — a 512-byte noise table
 *         at 0x51a9c0 (renderer.md §7) indexed by a 4-bit random column + a sprite row.
 *       * RNG, full random (0x17,0x2e,0x31, and the fall-through cases 0x01,0x04,0x06,
 *         0x07,0x08,0x09,0x10,0x19,0x24,0x25,0x26,0x28):
 *         (&DAT_0051a9c0)[rand + sprite*0x10].
 *       * 0x27: conditional — either ((rand & 0xff) >> 5) + 0x12 (RNG) or the sprite
 *         byte, depending on scalar5 vs a random float. Reported as its own kind.
 *     The RNG is the MSVC LCG FUN_004aed40 (renderer.md §13.8) and the table content is
 *     runtime data; BOTH are caller seams (Ren_ParticleColorIndex reports the kind and
 *     does NOT compute the index). The deterministic set is exactly the DEFAULT bytes:
 *       {0x00,0x02,0x03,0x05,0x0a,0x0b,0x0c,0x0e,0x12,0x13,0x14,0x15,0x16,0x18,0x1a,
 *        0x1c,0x1d,0x1f,0x20,0x22,0x23,0x2b,0x2d,0x2f,0x30}  (25 bytes; plus any byte
 *        > 0x31, which also falls to DEFAULT).
 *
 *   PALETTE -> RGB — FUN_00482920 @ 0x482920 (size 101, 10 callers). Given a palette
 *     index and the two runtime palette tables, it writes r,g,b:
 *       if (DAT_00691440 != 0) {                 // palette-loaded flag
 *         i = (index & 0xff) * 3;
 *         r = rgb[ remap[i+0] ];                // remap = DAT_006bc604 (3 bytes/index)
 *         g = rgb[ remap[i+1] ];                // rgb   = DAT_0069154c (byte table)
 *         b = rgb[ remap[i+2] ];
 *       }
 *     The FORMAT is pinned (two-level: a 3-byte-per-index remap into a byte table). The
 *     TABLE CONTENT is runtime data loaded from vampire.pal / colormap at boot and is
 *     NOT pinned — the caller owns both tables (Ren_ParticlePalette). The port never
 *     invents palette bytes. Bounds: index & 0xff (0..255) so remap needs >= 768 bytes;
 *     a remap byte is 0..255 so rgb needs >= 256 bytes.
 *
 *   SOFTWARE SPRITE BOX — FUN_0048d230 @ 0x48d230 (size 1087, 1 caller; the software
 *     path, taken when DAT_00692720 == 0). It projects the record to an ABSOLUTE-pixel
 *     axis-aligned box and fills it row by row with a span drawer. The geometry is
 *     deterministic (no RNG):
 *       d = pos - eye;  (rx,ry,w) = basis . d
 *       gate: draw only when w > 20
 *       invw = 1/w
 *       sx = rx*invw*fx + (centreX - 0.5)        // DAT_006b61e4 = centreX-0.5
 *       sy = (centreY - 0.5) - ry*invw*fy        // DAT_006b61e0 = centreY-0.5
 *       base = width*1.5 | width | width*0.25    (effect-byte class, see below)
 *       half = base/w
 *       halfX = clamp(half, stride*0.003125*0.5, stride*0.003125*4.0)   // DAT_006bc608
 *       halfY = clamp(half, fbHeight*0.005*0.5,  fbHeight*0.005*4.0)    // DAT_006bc600
 *       box = [sx-halfX, sx+halfX] x [sy-halfY, sy+halfY]
 *       if (left == right) right += 1;  if (top == bottom) bottom += 1   // degenerate nudge
 *       reject if NOT (top < renderHeight && 0 < bottom && left < renderWidth && 0 < right)
 *       clamp: if (top < 0) top = 0;  if (renderHeight <= bottom) bottom = renderHeight-1
 *       draw only when top < bottom after clamp
 *     The effect-byte class here keys BOTH the span drawer (blend vs opaque) and the base
 *     size; the blend grouping is identical to Ren_ParticleRenderClass (additive for
 *     {0x06,0x19,0x07,0x1c,0x2d,0x2f,0x1d,0x30,0x04,0x0a,0x11}, opaque otherwise), so the
 *     blend flag is reused from there. The base size differs from the D3D path:
 *       additive {0x06,0x19,0x07,0x1c,0x2d,0x2f,0x1d,0x30} -> width*1.5
 *       additive 0x04                                       -> width
 *       additive {0x0a,0x11}                               -> width*0.25
 *       opaque   {0x0d,0x31}                               -> width*1.5
 *       opaque   default                                    -> width*0.25
 *     The float->int truncation of the box edges is the (int) cast under the x87 24-bit/
 *     chop bracket (renderer.md §3); reproduced as a C (int) cast (truncation toward
 *     zero). The 24-bit mantissa half is NOT emulated — the same documented deviation as
 *     span.c / Ren_FixedFromWorld.
 *
 *   OPAQUE SPAN FILL — FUN_0048d670 @ 0x48d670 (size 78): fill x0..x1 (x1 exclusive) on
 *     row y with a flat colour where zbuf < z (retail reverse-Z; the port zTest stage is disabled/inert and uses its own orientation). This is exactly the Ren_DrawSolidSpan
 *     shape (span.h), so Ren_ParticleFillBox fills the opaque box through it.
 *
 * WHAT IS UNPINNED / KEPT AS A CALLER SEAM (no invented visuals):
 *   - RNG colour bytes (the 24 listed + 0x27): the index needs the MSVC LCG + the
 *     DAT_0051a9c0 noise table. Ren_ParticleColorIndex reports the kind and does NOT
 *     compute the index; the caller supplies it (or skips the particle). Ren_ParticleColor
 *     carries the resolved index so the caller can pass a deterministic OR an RNG-derived
 *     index to the fill uniformly.
 *   - The palette tables (DAT_006bc604 remap, DAT_0069154c rgb) are runtime content; the
 *     caller owns them via Ren_ParticlePalette. An inactive palette yields r=g=b=0, as
 *     the retail guard does.
 *   - The BLEND span drawer FUN_0048d6c0 @ 0x48d6c0 needs the transtbl.lmp table
 *     (DAT_006b7e50), owned by the tex/colour lane. Ren_ParticleFillBox does NOT fill a
 *     blend box — it returns REN_PARTICLE_FILL_SEAM_BLEND and touches nothing.
 *   - The Direct3D quad/triangle fill FUN_004044c0 @ 0x4044c0 is a renderer-object vtable
 *     dispatch (Direct3D 2.x retained mode, renderer.md §3) — out of this lane entirely.
 *     The D3D-path centred projection already lives in particle.h (Ren_ParticleProject);
 *     its polygon fill is the caller's renderer object.
 *   - The per-particle z value (invw*_DAT_0051aa84 + _DAT_0051aa80) uses two unpinned
 *     globals. Ren_ParticleBox exposes invDepth; the caller sets Ren_DrawState.z (and the
 *     Z stage) from it. The fill never invents a z.
 *
 * Platform surface: <stdint.h>/<stddef.h> only for the pure-computation half; the fill
 * pulls span.h (Ren_DrawState / Ren_DrawSolidSpan) and therefore fb.h/pal.h transitively.
 * The pure-computation entry points (colour kind, index, palette RGB, box geometry) read
 * no globals and allocate nothing.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. Decompiled bodies
 * are cited by address as specification only; nothing here is copied from the binary.
 */
#ifndef TNP_RENDER_PARTICLE_COLOR_H
#define TNP_RENDER_PARTICLE_COLOR_H

#include <stdint.h>

#include "r3d.h"
#include "span.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The dispatcher's effect-id range (particle.h REN_PARTICLE_CASE_MAX). Bytes above this
 * still reach the colour selector's DEFAULT arm and are deterministic. */
#define REN_PARTICLE_COLOR_CASE_MAX 0x31

/* ---- Colour-selection kind (FUN_0048cfc0 style switch) ---------------------- */
typedef enum ren_particle_color_kind {
    REN_PARTICLE_COLOR_INDEX   = 0,  /* deterministic: palette index = sprite byte      */
    REN_PARTICLE_COLOR_RNG4    = 1,  /* RNG: noise[(rand & 0xff) >> 4 + sprite*0x10]    */
    REN_PARTICLE_COLOR_RNGFULL = 2,  /* RNG: noise[rand + sprite*0x10]                  */
    REN_PARTICLE_COLOR_RNGCOND = 3   /* 0x27: RNG ((rand&0xff)>>5 + 0x12) OR sprite byte */
} ren_particle_color_kind;

/*
 * Classify the colour selection for an effect byte (the FUN_0048cfc0 switch). Returns a
 * ren_particle_color_kind. Every byte NOT in the explicit RNG case list — including 0x00
 * and any byte > 0x31 — is REN_PARTICLE_COLOR_INDEX (the DEFAULT arm returns the sprite
 * byte). The RNG kinds report WHICH noise formula applies so the caller can reproduce it
 * against its own RNG + noise table; this module never computes the index itself.
 */
int Ren_ParticleColorKind(int effect);

/* 1 when the effect byte's colour is deterministic (index = sprite byte), else 0. */
int Ren_ParticleColorIsPinned(int effect);

/*
 * Resolve the deterministic palette index. On a deterministic effect byte, writes
 * *index = (sprite & 0xff) and returns 1. On an RNG-driven effect byte, leaves *index
 * untouched and returns 0 — the caller owns the RNG index (see the header). Negative
 * (REN_PARTICLE_ERR_ARG from particle.h) on a NULL out pointer.
 */
int Ren_ParticleColorIndex(int effect, int sprite, int *index);

/* ---- Palette -> RGB (FUN_00482920 format) ----------------------------------- */
/*
 * Caller-owned palette tables. `remap` is DAT_006bc604 (3 bytes per palette index, so
 * >= 768 bytes for the 256 indices); `rgb` is DAT_0069154c (a byte table indexed by a
 * remap byte, so >= 256 entries). `active` mirrors DAT_00691440 (0 = palette not loaded
 * -> RGB 0). The port never allocates or invents these; the caller loads them from the
 * game palette.
 */
typedef struct Ren_ParticlePalette {
    const uint8_t *remap;
    const uint8_t *rgb;
    int            active;
} Ren_ParticlePalette;

/*
 * r = rgb[remap[3*idx]], g = rgb[remap[3*idx+1]], b = rgb[remap[3*idx+2]] with
 * idx = index & 0xff (the retail masks the index to a byte). When the palette is
 * inactive, either table is NULL, or out pointers are NULL, the corresponding channel is
 * written 0 (or skipped for a NULL channel pointer) — matching the retail guard and
 * staying in-bounds. No table is read when inactive.
 */
void Ren_ParticlePaletteRGB(const Ren_ParticlePalette *pal, int index,
                            uint8_t *r, uint8_t *g, uint8_t *b);

/* ---- Software sprite box (FUN_0048d230 geometry) ---------------------------- */
/*
 * The absolute-pixel axis-aligned box the software path fills. Coordinates are the retail
 * float box truncated toward zero to ints (the chop-bracket (int) cast). The fill covers
 * rows [top, bottom) and columns [left, right) — the retail span loops are half-open.
 */
typedef struct Ren_ParticleBox {
    int   visible;     /* 1 = passes depth gate + reject + non-degenerate clamp */
    int   effect;      /* effect byte (low byte of the effect id)               */
    int   blend;       /* 0x80 additive (blend drawer) / 0xff opaque (flat fill)*/
    int   sizeClass;   /* REN_PARTICLE_SIZE_* (class grouping, from particle.h) */
    float depth;       /* view depth w                                          */
    float invDepth;    /* 1/w — the caller derives z from the unpinned globals  */
    int   left, right; /* column range [left, right)                            */
    int   top, bottom; /* row range    [top, bottom)                            */
} Ren_ParticleBox;

/*
 * Project one particle to the software-path absolute-pixel box. `view` supplies the basis
 * + focal + centre + render width/height (view->width = DAT_006b8320, view->height =
 * DAT_006b82b4). `stride` is the framebuffer stride (DAT_006bc608) and `fbHeight` the
 * framebuffer height (DAT_006bc600) — the half-size clamps key on these, NOT on the
 * render rect. Returns 1 when visible (out->visible == 1), 0 when culled (out still
 * carries depth/invDepth/effect/blend/sizeClass for diagnostics), or REN_PARTICLE_ERR_ARG
 * on a NULL view / pos / out. A zero vpFov (unbuilt view) is culled rather than drawn.
 */
int Ren_ParticleSoftwareBox(const Ren_View *view, int stride, int fbHeight,
                            const float pos[3], int effect, Ren_ParticleBox *out);

/* ---- Software box fill (FUN_0048d670 opaque path via Ren_DrawSolidSpan) ------ */
/* Returned by Ren_ParticleFillBox when the box is the blend class: the blend drawer
 * needs the transtbl table (out of lane), so nothing is filled. */
#define REN_PARTICLE_FILL_SEAM_BLEND (-100)

/*
 * Fill an opaque software box through the span core. For a visible box with blend == 0xff
 * (opaque), fills rows [top, bottom) with Ren_DrawSolidSpan(left, right-1, row, color) —
 * the Ren_DrawSolidSpan clip rect bounds the write, so an over-wide box cannot overrun the
 * framebuffer (the retail relies on the stride instead). The colour is the caller-resolved
 * palette index (deterministic via Ren_ParticleColorIndex, or an RNG index the caller
 * computed). The Z stage is whatever the caller configured on `ds` (ds->z / zTest / zWrite)
 * — the fill never derives a z. Returns the number of rows filled (>= 0). For a blend box
 * returns REN_PARTICLE_FILL_SEAM_BLEND and writes nothing; for a culled box returns 0;
 * REN_PARTICLE_ERR_ARG on a NULL ds / out box.
 */
int Ren_ParticleFillBox(Ren_DrawState *ds, const Ren_ParticleBox *box, uint8_t color);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_PARTICLE_COLOR_H */
