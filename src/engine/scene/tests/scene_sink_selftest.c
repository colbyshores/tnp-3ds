/*
 * scene_sink_selftest.c — the Video-menu type-4 renderer sinks (scene.h).
 *
 * These sinks store the pinned renderer globals the Blit Overlays (0x4449a0) and
 * Screen Size (0x444f20) item callbacks write (menu-values.md §3.2). The port has
 * no consumer for them yet, so this harness checks only the stored state against
 * the decompiled callbacks — no pack is needed, and no render effect is exercised.
 *
 * Evidence (tnp_snapshot_v2/decomp/tnp_decompiled.c):
 *   Blit Overlays pair  :58565/:58602/:58639  (AUTO/ON/OFF -> force_on/force_off)
 *   consumer rule       :134383/:134560       (force_off<=0.5 -> force_on>0.5)
 *   re-seed on open     :58331-:58340         (0x444820)
 *   Screen Size table   :59100-:59134         (scale + nudge + 0x41d8c0(1)/(0))
 *
 * Provenance: original.
 */
#include "scene/scene.h"

#include <math.h>
#include <stdio.h>

static int checks, failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static int nearly(float a, float b) { return fabsf(a - b) < 1e-5f; }

int main(void)
{
    float on = -1.0f, off = -1.0f;

    /* --- Blit Overlays (0x4449a0) ---------------------------------------- */
    /* Retail AUTO default: force_on 0, force_off 1 (the sink's init state). */
    Scene_GetBlitOverlays(&on, &off);
    check(nearly(on, 0.0f) && nearly(off, 1.0f), "Blit Overlays starts AUTO (0,1)");
    check(Scene_BlitOverlayIndex() == 0, "AUTO re-seeds index 0");
    check(Scene_BlitOverlayDecision() == -1, "AUTO defers to auto-detect");

    Scene_SetBlitOverlays(1);
    Scene_GetBlitOverlays(&on, &off);
    check(nearly(on, 1.0f) && nearly(off, 0.0f), "ON writes (1,0)");
    check(Scene_BlitOverlayIndex() == 1, "ON re-seeds index 1");
    check(Scene_BlitOverlayDecision() == 1, "ON forces blit overlays on");

    Scene_SetBlitOverlays(2);
    Scene_GetBlitOverlays(&on, &off);
    check(nearly(on, 0.0f) && nearly(off, 0.0f), "OFF writes (0,0)");
    check(Scene_BlitOverlayIndex() == 2, "OFF re-seeds index 2");
    check(Scene_BlitOverlayDecision() == 0, "OFF forces blit overlays off");

    Scene_SetBlitOverlays(0);
    Scene_GetBlitOverlays(&on, &off);
    check(nearly(on, 0.0f) && nearly(off, 1.0f), "AUTO writes (0,1)");

    Scene_SetBlitOverlays(3);   /* out of range: no-op, still AUTO */
    Scene_GetBlitOverlays(&on, &off);
    check(nearly(on, 0.0f) && nearly(off, 1.0f), "out-of-range index is a no-op");

    /* --- Screen Size (0x444f20) ------------------------------------------ */
    /* Retail init DAT_006bc5d4 = 1.0 (:114908); nudge 0; no flag request yet. */
    check(nearly(Scene_ScreenScale(), 1.0f), "screen scale inits to 1.0");
    check(nearly(Scene_ScreenScaleNudge(), 0.0f), "screen nudge inits to 0");
    check(Scene_ScreenSizeFlags() == -1, "no 0x41d8c0 request before any set");

    Scene_SetScreenSize(0);     /* 0.5 < 1.0 -> nudge -0.8 */
    check(nearly(Scene_ScreenScale(), 0.5f), "index 0 -> scale 0.5");
    check(nearly(Scene_ScreenScaleNudge(), -0.8f), "falling scale sets nudge -0.8");

    Scene_SetScreenSize(4);     /* 0.9 > 0.5 -> nudge +0.8 */
    check(nearly(Scene_ScreenScale(), 0.9f), "index 4 -> scale 0.9");
    check(nearly(Scene_ScreenScaleNudge(), 0.8f), "rising scale sets nudge +0.8");

    Scene_SetScreenSize(4);     /* equal -> nudge unchanged */
    check(nearly(Scene_ScreenScale(), 0.9f), "equal index keeps scale 0.9");
    check(nearly(Scene_ScreenScaleNudge(), 0.8f), "equal scale leaves nudge unchanged");

    Scene_SetScreenSize(5);     /* 1.0 > 0.9 -> nudge +0.8, flags set */
    check(nearly(Scene_ScreenScale(), 1.0f), "index 5 -> scale 1.0");
    check(nearly(Scene_ScreenScaleNudge(), 0.8f), "index 5 rising -> nudge +0.8");
    check(Scene_ScreenSizeFlags() == 1, "index 5 requests 0x41d8c0(1)");

    Scene_SetScreenSize(6);     /* 1.0 == 1.0 -> nudge unchanged, 0x41d8c0(0) set request */
    check(nearly(Scene_ScreenScale(), 1.0f), "index 6 -> scale 1.0");
    check(nearly(Scene_ScreenScaleNudge(), 0.8f), "index 6 equal -> nudge unchanged");
    check(Scene_ScreenSizeFlags() == 0, "index 6 requests 0x41d8c0(0)");

    Scene_SetScreenSize(2);     /* 0.7 < 1.0 -> nudge -0.8 */
    check(nearly(Scene_ScreenScale(), 0.7f), "index 2 -> scale 0.7");
    check(nearly(Scene_ScreenScaleNudge(), -0.8f), "index 2 falling -> nudge -0.8");

    Scene_SetScreenSize(7);     /* out of range: no-op */
    check(nearly(Scene_ScreenScale(), 0.7f), "out-of-range screen index is a no-op");

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
