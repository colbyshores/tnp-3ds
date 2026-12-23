/*
 * render.h — Take No Prisoners (Vampire engine) RENDERER subsystem: frame
 * structure (the R_RenderFrame 0x486670 shape).
 *
 * Phase 3 renderer slice. The frame skeleton mirrors renderer.md §6:
 *
 *   frame counter++
 *   [light-style animation loop]            — HOOK: owned by the map/dimmer lane
 *   --- outside the x87 bracket (64-bit/nearest, renderer.md §0.4) ---
 *   clear framebuffer / clear Z             — implemented here
 *   [view setup, row tables, visible set]   — HOOK: out of this slice's scope
 *   --- PAL_FpuBeginRender: x87 -> 24-bit / chop ---
 *   world pass (BSP traversal -> span core) — placeholder: calls ONLY the span
 *                                             core via the registered hook
 *   [entities / sprites / translucent]      — HOOK: out of this slice's scope
 *   player / underwater overlay (last)      — hook, inside the bracket
 *   --- PAL_FpuEndRender: x87 -> 64-bit / nearest ---
 *
 * The bracket scope is the corrected one (renderer.md §0.4 / §13.1,
 * PHASE2-FINDINGS §4 "x87 rounding"): BSP -> entities -> sprites ->
 * translucent -> overlay ONLY. Clears, view setup and the visible-set build
 * run at default 64-bit/nearest, exactly as the audit pinned.
 *
 * This slice deliberately does NOT wire into the subsystem table or
 * engine_frame.c (task constraint): the coordinator calls Ren_RenderFrame from
 * the render phase when it is ready.
 *
 * Platform surface: PAL only (PAL_FpuBeginRender / PAL_FpuEndRender, and
 * PAL_Video_GetFramebuffer through fb.h). Portable C11, no libc.
 *
 * Provenance: spec-derived (GPL v2 posture), from renderer.md.
 */
#ifndef TNP_RENDER_RENDER_H
#define TNP_RENDER_RENDER_H

#include "fb.h"
#include "span.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A render pass receives the frame's draw state (framebuffer + full-frame
 * clip + Z stage when one is attached) and its user pointer. Passes draw
 * through the span core (Ren_DrawSolidSpan / Ren_DrawTexturedSpan).
 */
typedef void (*Ren_PassFn)(Ren_DrawState *ds, void *user);

/* Reset frame state (counter, hooks). Call before the first frame. */
void Ren_Init(void);

/*
 * Register the world pass (the BSP traversal, once the map lane exists) and
 * the overlay pass (the Vp_main.c player/underwater overlay, which the frame
 * runs LAST, inside the FPU bracket). Either may be NULL (no-op).
 */
void Ren_SetWorldPass(Ren_PassFn fn, void *user);
void Ren_SetOverlayPass(Ren_PassFn fn, void *user);

/*
 * One frame. `fb` is the target (caller-owned, headless-friendly). `zbuf` /
 * `zstride` optionally attach the 16-bit Z buffer (NULL = no Z buffer; the
 * buffer must cover zstride x fb->height and zstride >= fb->stride; a smaller
 * zstride is rejected as "no Z" rather than risking an out-of-bounds write).
 * opaque world path does not need one, renderer.md §10). The framebuffer is
 * cleared to `clearIndex` and the Z buffer to the far value 0xFFFF (port
 * decision — the note pins that both are cleared per frame, not the Z clear
 * constant) before the bracket opens.
 */
void Ren_RenderFrame(Ren_Framebuffer *fb, uint16_t *zbuf, int zstride,
                     uint8_t clearIndex);

/* Frame counter, the DAT_006bc5d0 analogue (increments once per frame). */
long Ren_FrameCount(void);

/* The Z far/clear value used by Ren_RenderFrame. */
#define REN_Z_FAR 0xffffu

/*
 * Presentation gate bridge (Blit Overlays -> PAL present seam).
 *
 * The render lane computes the effective Blit Overlays gate (video_sink.h, the
 * DAT_0051b830 analogue) but does NOT own presentation — PAL does, and the gate
 * gates the presentation flip/blit, not the in-frame overlay (video_sink.h).
 * These helpers push that gate to the PAL presentation seam
 * (PAL_Present_SetBlitGate) so the coordinator can drive it from the present
 * step without the render lane owning the flip/blit itself. The render gate and
 * the PAL gate are the same pinned DAT_0051b830 value (0 = blit path, 1 = flip
 * path), so the value mapping is the identity; these are the traced seam between
 * the two lanes.
 *
 * Ren_Present_PushBlitGate(decision, auto_detect) resolves the menu decision
 * (1 = ON, 0 = OFF, -1 = AUTO) against the auto-detect value exactly as
 * Ren_SetBlitOverlays does, stores it in render state, forwards it to the PAL,
 * and returns the value pushed. Ren_Present_SyncBlitGate() forwards the
 * already-stored render gate only after a push; before any push it returns -1
 * and leaves PAL alone, so the reset placeholder cannot overwrite the retail
 * default. Calling Ren_SetBlitOverlays directly bypasses the push gate.
 *
 * Defaults differ by layer and are intentional: the render gate resets to 0
 * (Ren_VideoSinkReset, port default off until a coordinator push), while the PAL
 * gate defaults to 1 (retail DAT_0051b830 init, FUN_004a4200 :134282). A push
 * reconciles them; a bare sync before a decision is a no-op.
 */
int Ren_Present_PushBlitGate(int decision, int auto_detect);
int Ren_Present_SyncBlitGate(void);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_RENDER_H */
