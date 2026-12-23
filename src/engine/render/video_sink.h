/*
 * video_sink.h — Take No Prisoners (Vampire engine) RENDERER subsystem: the
 * render-side CONSUMERS for the two pinned Video-menu type-4 sinks (Blit
 * Overlays, Screen Size).
 *
 * The SINKS live in the scene lane (Scene_SetBlitOverlays / Scene_SetScreenSize
 * and their getters, scene.h "Renderer option sinks"); they store exactly the
 * retail globals the menu callbacks write. This module is the CONSUMER: it turns
 * those stored globals into the render effect the retail code actually applies.
 *
 * DEPENDENCY DIRECTION. scene.c calls Ren_* (scene -> render), so render must
 * NOT call Scene_* — that would invert the dependency and would not link in the
 * standalone render selftest. Every consumer here therefore takes the sink
 * VALUES as arguments (scale, nudge, decision, flag); the coordinator reads the
 * Scene_* getters and pushes them in (engine_frame wiring is the coordinator's,
 * not this lane's).
 *
 * ------------------------------------------------------------------
 * BLIT OVERLAYS — what the flag actually gates (evidence, not assumption)
 * ------------------------------------------------------------------
 * The sink stores the pair (force_on @ DAT_0069920c, force_off @ DAT_006991cc)
 * (callback 0x4449a0 :58493; AUTO=(0,1) ON=(1,0) OFF=(0,0)). The consumer rule
 * is at tnp_decompiled.c:134383 (FUN_004a4310) and :134560 (FUN_004a4680):
 *
 *     if (force_off <= 0.5) DAT_0051b830 = (force_on > 0.5);   // ON->1, OFF->0
 *     else                  DAT_0051b830 = DAT_00692724;        // AUTO -> auto-detect
 *
 * DAT_0051b830 is READ only in FUN_00403d30 / FUN_00403d80 / FUN_00403da0
 * (:2485 / :2502 / :2522), which drive the DirectDraw/D3D device DAT_00524620
 * (surface lock/unlock FUN_00408b10 / FUN_00408bb0). renderer.md §4 (:218-225)
 * records DAT_0051b830 as the back-buffer index used by the flip/blit through
 * the renderer object. The frame/overlay function FUN_00486670 does NOT read it.
 *
 * => The retail "Blit Overlays" flag gates the PRESENTATION flip/blit path (the
 * DirectDraw/D3D overlay surface), NOT the in-frame Vp_main.c player overlay
 * that Ren_SetOverlayPass registers. The render lane does not own DirectDraw
 * presentation (PAL does), so the smallest pinned state use is to expose the
 * effective gate value for the coordinator to wire to the presentation path.
 * The player overlay pass is NOT suppressed by this flag — gating it would be an
 * invented visual with no supporting evidence.
 *
 * ------------------------------------------------------------------
 * SCREEN SIZE — the pinned sub-rect / scale consumer
 * ------------------------------------------------------------------
 * The sink stores the scale DAT_006bc5d4 (table {0.5,0.6,0.7,0.8,0.9,1.0,1.0},
 * callback 0x444f20 :59100) and the nudge DAT_006b8068 (+0.8 rising / -0.8
 * falling / unchanged equal). The scale is clamped to [0.5,1.0] by the +/-0.1
 * adjust path (:115519 <0.5->0.5, :115538 >1.01->1.0). The frame function
 * FUN_00486670 eases an ANIMATED scale DAT_006b81e4 toward the target at
 * nudge*dt (:116309-116318) and CENTRES the render sub-rectangle in the surface
 * (:116321-116330, renderer.md §4 :203-213, confidence G):
 *
 *     horiz = (stride - render_w) / 2
 *     vert  = (surface_h - render_h) / 2
 *     colour_row[y] = row_table[y + vert] + horiz
 *
 * GAP (documented, not invented): the exact scale -> render_w/render_h rounding
 * is applied through the x87 stack (FUN_0043e510 float->int, described as a
 * ROUND) OUTSIDE the 24-bit/chop span bracket, and is not exposed by the decompile, so
 * the precise formula is not pinned. The port rounds to nearest (half-up) and
 * centres by /2. There is NO resampling: the sub-rect is a 1:1 pixel window of
 * the surface, exactly as the /2 centring implies.
 *
 * Platform surface: none (pure integer/float arithmetic over caller memory).
 * Portable C11; no libc beyond <stdint.h>/<stddef.h>.
 *
 * Provenance: spec-derived (GPL v2 posture), from renderer.md.
 */
#ifndef TNP_RENDER_VIDEO_SINK_H
#define TNP_RENDER_VIDEO_SINK_H

#include "fb.h"

#ifdef __cplusplus
extern "C" {
#endif

/* An inclusive-exclusive integer rectangle {x,y,w,h} (x,y = top-left origin). */
typedef struct {
    int x, y, w, h;
} Ren_Rect;

/* ------------------------------------------------------------------ */
/* Blit Overlays consumer (pinned rule :134383 / :134560)              */
/* ------------------------------------------------------------------ */

/*
 * The pinned consumer rule. `decision` is the value Scene_BlitOverlayDecision()
 * returns: 1 = force ON, 0 = force OFF, -1 = AUTO (defer to auto-detect).
 * `auto_detect` is the retail DAT_00692724 auto-detect value (the video layer's
 * answer to "does this mode support overlay blits"); it is only consulted when
 * decision == -1. Returns the effective flag: 1 = blit overlays on, 0 = off.
 */
int Ren_BlitOverlayGate(int decision, int auto_detect);

/* Store the effective flag as render state (DAT_0051b830 analogue). The
 * coordinator calls this with (Scene_BlitOverlayDecision(), auto_detect). */
void Ren_SetBlitOverlays(int decision, int auto_detect);

/* Read back the stored presentation gate (0/1). NOT a gate on the player
 * overlay pass — see the header note; the coordinator wires it to presentation. */
int Ren_BlitOverlaysEnabled(void);

/* ------------------------------------------------------------------ */
/* Screen Size consumer (pinned centring :116321-116330)               */
/* ------------------------------------------------------------------ */

/*
 * The effective render scale the frame centres by (DAT_006bc5d4 / animated
 * DAT_006b81e4 analogue). Default 1.0 = full frame (no letterbox). The
 * coordinator pushes the eased scale each frame (Ren_ScreenScaleEase).
 */
void  Ren_SetScreenScale(float scale);
float Ren_ScreenScale(void);

/*
 * Compute the centred render sub-rect for `scale` inside a surface_w x surface_h
 * target. `scale` is clamped to [0.5,1.0] (the pinned adjust-path bounds).
 * render_w = round(surface_w*scale), render_h = round(surface_h*scale) (port
 * decision — the retail rounding is FPU-stack, see header GAP); the sub-rect is
 * centred: x = (surface_w - render_w)/2, y = (surface_h - render_h)/2. No
 * resampling. `out` may be NULL (no-op).
 */
void Ren_ScreenSubRect(int surface_w, int surface_h, float scale, Ren_Rect *out);

/*
 * Bind `out` to the centred sub-rect of `surface`: same stride, pixel pointer
 * offset by (sub->y, sub->x), drawable size sub->w x sub->h. This is the
 * letterboxed render target the passes draw into (1:1 pixels, no scaling).
 */
void Ren_FramebufferSubRect(const Ren_Framebuffer *surface,
                            const Ren_Rect *sub, Ren_Framebuffer *out);

/*
 * The pinned animated-scale easing (FUN_00486670 :116309-116318). Advances the
 * animated scale toward `target` by nudge*dt and snaps to the target (clearing
 * the nudge) once it reaches or passes it. When nudge == 0 the original skips the
 * step entirely, so `animated` and the nudge are returned unchanged. `dt` is the
 * frame delta (DAT_006bc684). `out_nudge` (may be NULL) receives the next nudge.
 * Returns the next animated scale.
 */
float Ren_ScreenScaleEase(float animated, float target, float nudge,
                          float dt, float *out_nudge);

/*
 * Record the 0x41d8c0 statbar-sprite request (Scene_ScreenSizeFlags(): 1 = the
 * index-5 request, 0 = the index-6 request, -1 = none). The statbar sprite
 * consumer is NOT in the render lane, so this only records the last request for
 * a future consumer / tests; it has no render effect.
 */
void Ren_SetScreenSizeFlags(int flags);
int  Ren_ScreenSizeFlags(void);

/* Reset all video-sink state to the retail init values (scale 1.0, gate off,
 * flags -1). Called by Ren_Init. */
void Ren_VideoSinkReset(void);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_VIDEO_SINK_H */
