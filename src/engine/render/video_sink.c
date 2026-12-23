/*
 * video_sink.c — render-side consumers for the pinned Video sinks (see
 * video_sink.h for the evidence map and the pinned-vs-port split).
 *
 * No libc; arithmetic only. The scale->dimension conversion rounds to nearest
 * (half-up). The retail conversion runs through the x87 stack (FUN_0043e510,
 * described as a float->int ROUND) OUTSIDE the 24-bit/chop span bracket, and the
 * the decompile does not expose the exact x87 rounding mode; nearest is
 * the port's documented choice (see video_sink.h GAP). It is not the chop used
 * at span start (Ren_FixedFromWorld), which is a different, pinned conversion.
 *
 * Provenance: spec-derived (GPL v2 posture), see video_sink.h.
 */
#include "video_sink.h"

/* ---- Blit Overlays state (DAT_0051b830 presentation-gate analogue) -------- */
static int g_blit_enabled = 0;

int Ren_BlitOverlayGate(int decision, int auto_detect)
{
    if (decision == 1)
        return 1;                       /* ON  : force_on > 0.5, force_off <= 0.5 */
    if (decision == 0)
        return 0;                       /* OFF : force_off <= 0.5, force_on <= 0.5 */
    return auto_detect ? 1 : 0;         /* AUTO: defer to auto-detect (DAT_00692724) */
}

void Ren_SetBlitOverlays(int decision, int auto_detect)
{
    g_blit_enabled = Ren_BlitOverlayGate(decision, auto_detect);
}

int Ren_BlitOverlaysEnabled(void)
{
    return g_blit_enabled;
}

/* ---- Screen Size state ---------------------------------------------------- */
static float g_render_scale = 1.0f;     /* DAT_006bc5d4 / animated DAT_006b81e4   */
static int   g_screen_flags = -1;       /* last 0x41d8c0 request (recorded only)  */

void  Ren_SetScreenScale(float scale) { g_render_scale = scale; }
float Ren_ScreenScale(void)           { return g_render_scale; }

void Ren_SetScreenSizeFlags(int flags) { g_screen_flags = flags; }
int  Ren_ScreenSizeFlags(void)         { return g_screen_flags; }

void Ren_VideoSinkReset(void)
{
    g_blit_enabled = 0;
    g_render_scale = 1.0f;
    g_screen_flags = -1;
}

/*
 * Pinned centring (FUN_00486670 :116321-116330, renderer.md §4 :203-213).
 * Scale clamped to the pinned [0.5,1.0] bounds (:115519 / :115538); the
 * comparison is written NaN-safe so a NaN scale falls to the low bound rather
 * than producing a negative rectangle.
 */
void Ren_ScreenSubRect(int surface_w, int surface_h, float scale, Ren_Rect *out)
{
    int rw, rh;

    if (!out)
        return;

    if (!(scale >= 0.5f))       /* also catches NaN */
        scale = 0.5f;
    if (scale > 1.0f)
        scale = 1.0f;

    /* Port decision: round-to-nearest (half-up). Retail rounds via the x87
     * view-setup control word rounds nearest-even; half-up differs only at exact
     * .5 ties (see the file header note). */
    rw = (int)((float)surface_w * scale + 0.5f);
    rh = (int)((float)surface_h * scale + 0.5f);

    if (rw < 1)        rw = 1;
    if (rw > surface_w) rw = surface_w;
    if (rh < 1)        rh = 1;
    if (rh > surface_h) rh = surface_h;

    out->w = rw;
    out->h = rh;
    out->x = (surface_w - rw) / 2;      /* horizontal centre, /2 (pinned) */
    out->y = (surface_h - rh) / 2;      /* vertical centre,   /2 (pinned) */
}

void Ren_FramebufferSubRect(const Ren_Framebuffer *surface,
                            const Ren_Rect *sub, Ren_Framebuffer *out)
{
    if (!out)
        return;
    if (!surface || !surface->pixels || !sub) {
        out->pixels = 0;
        out->stride = 0;
        out->width  = 0;
        out->height = 0;
        return;
    }
    out->pixels = surface->pixels
                + (size_t)sub->y * (size_t)surface->stride
                + (size_t)sub->x;
    out->stride = surface->stride;
    out->width  = sub->w;
    out->height = sub->h;
}

/*
 * Pinned animated-scale easing (FUN_00486670 :116309-116318):
 *   if (nudge == 0) skip (animated, nudge unchanged);
 *   animated += nudge * dt;
 *   if (nudge >= 0) { if (target < animated) { animated = target; nudge = 0; } }
 *   else            { if (animated < target) { animated = target; nudge = 0; } }
 */
float Ren_ScreenScaleEase(float animated, float target, float nudge,
                          float dt, float *out_nudge)
{
    if (nudge == 0.0f) {
        if (out_nudge)
            *out_nudge = nudge;
        return animated;
    }

    animated = nudge * dt + animated;

    if (nudge >= 0.0f) {
        if (target < animated) {
            animated = target;
            nudge    = 0.0f;
        }
    } else {
        if (animated < target) {
            animated = target;
            nudge    = 0.0f;
        }
    }

    if (out_nudge)
        *out_nudge = nudge;
    return animated;
}
