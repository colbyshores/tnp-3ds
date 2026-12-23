/*
 * particle_color.c — deterministic colour-selection + software box-fill half of the
 * particle render consumer. See particle_color.h for the pinned/unpinned split and the
 * decomp citations (by address).
 *
 * The colour kind / index / palette-RGB / box-geometry entry points are pure computation
 * (no globals, no allocation). The fill pulls the span core (Ren_DrawSolidSpan).
 *
 * Provenance: spec-derived (GPL v2 posture), see particle_color.h.
 */
#include "particle_color.h"

#include <string.h>

#include "particle.h"   /* REN_PARTICLE_ERR_ARG + Ren_ParticleRenderClass (blend grouping) */

/* ---- Colour selection (FUN_0048cfc0 style switch) --------------------------- */
/*
 * The switch value is the effect byte (rec+0x28). The DEFAULT arm (and every byte not
 * listed) returns the sprite byte unchanged -> REN_PARTICLE_COLOR_INDEX. The listed arms
 * consume the MSVC LCG and index the DAT_0051a9c0 noise table -> RNG kinds.
 */
int Ren_ParticleColorKind(int effect)
{
    switch (effect & 0xff) {
    /* 4-bit quantised random column: noise[((rand & 0xff) >> 4) + sprite*0x10]. */
    case 0x0d: case 0x0f: case 0x11: case 0x1b: case 0x1e:
    case 0x21: case 0x29: case 0x2a: case 0x2c:
        return REN_PARTICLE_COLOR_RNG4;
    /* Full random index: noise[rand + sprite*0x10]. Includes the fall-through cases
     * (0x01,0x04,0x06,0x07,0x08,0x09,0x10,0x19,0x24,0x25,0x26,0x28) that break out of the
     * switch to the shared full-random tail, plus the explicit full-random cases. */
    case 0x01: case 0x04: case 0x06: case 0x07: case 0x08: case 0x09:
    case 0x10: case 0x17: case 0x19: case 0x24: case 0x25: case 0x26:
    case 0x28: case 0x2e: case 0x31:
        return REN_PARTICLE_COLOR_RNGFULL;
    /* Conditional: RNG ((rand & 0xff) >> 5) + 0x12 OR the sprite byte. */
    case 0x27:
        return REN_PARTICLE_COLOR_RNGCOND;
    /* DEFAULT: palette index = sprite byte (deterministic). */
    default:
        return REN_PARTICLE_COLOR_INDEX;
    }
}

int Ren_ParticleColorIsPinned(int effect)
{
    return Ren_ParticleColorKind(effect) == REN_PARTICLE_COLOR_INDEX;
}

int Ren_ParticleColorIndex(int effect, int sprite, int *index)
{
    if (index == NULL)
        return REN_PARTICLE_ERR_ARG;
    if (Ren_ParticleColorKind(effect) != REN_PARTICLE_COLOR_INDEX)
        return 0;                       /* RNG-driven: caller owns the index (seam) */
    *index = sprite & 0xff;             /* DEFAULT arm returns the sprite byte */
    return 1;
}

/* ---- Palette -> RGB (FUN_00482920 format) ----------------------------------- */
void Ren_ParticlePaletteRGB(const Ren_ParticlePalette *pal, int index,
                            uint8_t *r, uint8_t *g, uint8_t *b)
{
    int idx;
    int base;

    if (pal == NULL || !pal->active || pal->remap == NULL || pal->rgb == NULL) {
        if (r) *r = 0;
        if (g) *g = 0;
        if (b) *b = 0;
        return;
    }

    idx  = index & 0xff;                /* retail masks the palette index to a byte */
    base = idx * 3;
    if (r) *r = pal->rgb[pal->remap[base + 0]];
    if (g) *g = pal->rgb[pal->remap[base + 1]];
    if (b) *b = pal->rgb[pal->remap[base + 2]];
}

/* ---- Software sprite box (FUN_0048d230 geometry) ---------------------------- */

/* Saturating float -> int (truncation toward zero), guarding the (int) cast against a
 * pathological box edge. Visible boxes are bounded by the reject, but this keeps the cast
 * defined for any input. */
static int f2i_sat(float f)
{
    if (f >= 2147483648.0f)  return 2147483647;
    if (f <= -2147483648.0f) return (-2147483647 - 1);
    return (int)f;                      /* truncation toward zero (chop bracket) */
}

/* The software-path base size by effect class (differs from the D3D size class: the
 * "480"/"320" classes use width*1.5 / width here). */
static float software_base(int effect, int width)
{
    int lo = effect & 0xff;
    if (lo == 0x06 || lo == 0x19 || lo == 0x07 || lo == 0x1c ||
        lo == 0x2d || lo == 0x2f || lo == 0x1d || lo == 0x30)
        return (float)width * 1.5f;
    if (lo == 0x04)
        return (float)width;
    if (lo == 0x0a || lo == 0x11)
        return (float)width * 0.25f;
    if (lo == 0x0d || lo == 0x31)
        return (float)width * 1.5f;
    return (float)width * 0.25f;        /* default (opaque) */
}

int Ren_ParticleSoftwareBox(const Ren_View *view, int stride, int fbHeight,
                            const float pos[3], int effect, Ren_ParticleBox *out)
{
    float dx, dy, dz;
    float rx, ry, w, invw;
    float fx, fy, sx, sy;
    float base, half, halfX, halfY;
    float minX, maxX, minY, maxY;
    float left, right, top, bottom;
    float renderW, renderH;
    int   blend, sizeClass;

    if (view == NULL || pos == NULL || out == NULL)
        return REN_PARTICLE_ERR_ARG;

    memset(out, 0, sizeof *out);
    out->effect = effect & 0xff;

    /* d = pos - eye (retail FUN_0043e820; eye = DAT_006b8090 = view->origin). */
    dx = pos[0] - view->origin.x;
    dy = pos[1] - view->origin.y;
    dz = pos[2] - view->origin.z;

    /* view basis -> (rx, ry, w) (retail FUN_00485610 / R_LoadTexVec). */
    rx = dx * view->right.x   + dy * view->right.y   + dz * view->right.z;
    ry = dx * view->up.x      + dy * view->up.y      + dz * view->up.z;
    w  = dx * view->forward.x + dy * view->forward.y + dz * view->forward.z;
    out->depth = w;

    /* Depth gate: retail draws only when 20.0 < w (local_10 <= 20.0 returns). A
     * non-positive or NaN w fails and is culled. */
    if (!(w > 20.0f)) {
        out->visible = 0;
        return 0;
    }
    invw = 1.0f / w;
    out->invDepth = invw;

    /* Focal (projection.md §1.2): fx = width/vpFov, fy = fx*aspect. A zero vpFov (an
     * unbuilt view) is culled rather than drawn at the centre (matches particle.c). */
    if (view->vpFov == 0.0f) {
        out->visible = 0;
        return 0;
    }
    fx = (float)view->width / view->vpFov;
    fy = fx * view->aspect;

    /* ABSOLUTE-pixel centre (retail fVar4 / fVar3): the rasteriser origins are
     * DAT_006b61e4 = centreX-0.5 and DAT_006b61e0 = centreY-0.5. */
    sx = rx * invw * fx + (view->centreX - 0.5f);
    sy = (view->centreY - 0.5f) - ry * invw * fy;

    /* Blend grouping is identical to the D3D path (Ren_ParticleRenderClass); the base
     * size differs (software_base). */
    sizeClass = Ren_ParticleRenderClass(effect, &blend);
    out->blend = blend;
    out->sizeClass = sizeClass;

    base = software_base(effect, view->width);
    half = base * invw;

    /* halfX = clamp(half, stride*0.003125*0.5, stride*0.003125*4.0) — reproduced with
     * the retail comparison structure (min initial, then max override). */
    minX  = (float)stride * 0.003125f * 0.5f;
    maxX  = (float)stride * 0.003125f * 4.0f;
    halfX = minX;
    if (minX <= half) {
        halfX = half;
        if (maxX < half) halfX = maxX;
    }
    /* halfY = clamp(half, fbHeight*0.005*0.5, fbHeight*0.005*4.0). */
    minY  = (float)fbHeight * 0.005f * 0.5f;
    maxY  = (float)fbHeight * 0.005f * 4.0f;
    halfY = minY;
    if (minY <= half) {
        halfY = half;
        if (maxY < half) halfY = maxY;
    }

    left   = sx - halfX;
    right  = sx + halfX;
    top    = sy - halfY;
    bottom = sy + halfY;
    if (left   == right)  right  += 1.0f;   /* retail degenerate nudge */
    if (top    == bottom) bottom += 1.0f;

    renderW = (float)view->width;           /* DAT_006b8320 */
    renderH = (float)view->height;          /* DAT_006b82b4 */

    /* Reject on the unclamped box (retail): top < renderH && 0 < bottom &&
     * left < renderW && 0 < right. */
    if (!(top < renderH && 0.0f < bottom && left < renderW && 0.0f < right)) {
        out->visible = 0;
        return 0;
    }

    /* Vertical clamp (retail clamps only top/bottom; the horizontal over-draw is bounded
     * by the Ren_DrawState clip rect in the fill). */
    if (top < 0.0f) top = 0.0f;
    if (renderH <= bottom) bottom = renderH - 1.0f;

    /* Degenerate after clamp (retail: if (top < bottom)). */
    if (!(top < bottom)) {
        out->left   = f2i_sat(left);   out->right  = f2i_sat(right);
        out->top    = f2i_sat(top);    out->bottom = f2i_sat(bottom);
        out->visible = 0;
        return 0;
    }

    out->left    = f2i_sat(left);
    out->right   = f2i_sat(right);
    out->top     = f2i_sat(top);
    out->bottom  = f2i_sat(bottom);
    out->visible = 1;
    return 1;
}

/* ---- Software box fill (FUN_0048d670 opaque path via Ren_DrawSolidSpan) ------ */
int Ren_ParticleFillBox(Ren_DrawState *ds, const Ren_ParticleBox *box, uint8_t color)
{
    int row;
    int rows = 0;

    if (ds == NULL || box == NULL)
        return REN_PARTICLE_ERR_ARG;
    if (!box->visible)
        return 0;
    /* The blend class (0x80) uses the transtbl blend drawer (out of lane) — do not fill
     * and do not invent a blend. Only the opaque class (0xff) maps to Ren_DrawSolidSpan. */
    if (box->blend != 0xff)
        return REN_PARTICLE_FILL_SEAM_BLEND;

    /* Rows [top, bottom); each row fills columns [left, right) = inclusive [left, right-1].
     * Ren_DrawSolidSpan clips to the draw-state rect, so an over-wide box cannot overrun
     * the framebuffer (the retail relies on the stride instead). */
    for (row = box->top; row < box->bottom; row++) {
        Ren_DrawSolidSpan(ds, box->left, box->right - 1, row, color);
        rows++;
    }
    return rows;
}
