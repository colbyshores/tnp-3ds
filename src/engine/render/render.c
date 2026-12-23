/*
 * render.c — frame structure (see render.h for the evidence map).
 *
 * No libc; the clears are explicit loops (engine boundary rule).
 *
 * Provenance: spec-derived (GPL v2 posture), see render.h.
 */
#include "render.h"
#include "video_sink.h"

typedef struct {
    long frame_count;          /* DAT_006bc5d0 analogue                    */
    Ren_PassFn world_fn;       /* BSP traversal placeholder                */
    void      *world_user;
    Ren_PassFn overlay_fn;     /* Vp_main.c player/underwater overlay      */
    void      *overlay_user;
} ren_state_t;

static ren_state_t ren;

static int g_present_pushed = 0;

void Ren_Init(void)
{
    g_present_pushed = 0;
    ren.frame_count  = 0;
    ren.world_fn     = 0;
    ren.world_user   = 0;
    ren.overlay_fn   = 0;
    ren.overlay_user = 0;
    Ren_VideoSinkReset();
}

void Ren_SetWorldPass(Ren_PassFn fn, void *user)   { ren.world_fn = fn;   ren.world_user = user; }
void Ren_SetOverlayPass(Ren_PassFn fn, void *user) { ren.overlay_fn = fn; ren.overlay_user = user; }

long Ren_FrameCount(void) { return ren.frame_count; }

/* Z clear: far = REN_Z_FAR (port decision, render/README.md). */
static void clear_z(uint16_t *zbuf, int zstride, int width, int height)
{
    int y, x;

    for (y = 0; y < height; y++) {
        uint16_t *row = zbuf + (size_t)y * (size_t)zstride;
        for (x = 0; x < width; x++)
            row[x] = REN_Z_FAR;
    }
}

void Ren_RenderFrame(Ren_Framebuffer *fb, uint16_t *zbuf, int zstride,
                     uint8_t clearIndex)
{
    Ren_DrawState    ds;
    Ren_Rect         sub;
    Ren_Framebuffer  target;

    if (!fb || !fb->pixels)
        return;
    if (zbuf != NULL && zstride < fb->stride)
        zbuf = NULL;                 /* unsafe pitch: treat as no Z buffer */

    ren.frame_count++;

    /*
     * HOOK — light-style animation loop (renderer.md §8: the DAT_006b80a4
     * style table integrated per frame and pushed through
     * VP_DimmerSetIntensity 0x4a11f0). Owned by the map/dimmer lane; not
     * this slice.
     */

    /* --- outside the bracket: 64-bit / nearest (renderer.md §0.4) --- */
    /*
     * Screen Size view setup (FUN_00486670 :116321-116330) runs outside the
     * x87 chop bracket, like the retail R_SetupView row-table build. The
     * horizontal centre uses the surface STRIDE (DAT_006bc608), not the
     * drawable width; PAL sets width == stride, so this is faithful there.
     */
    Ren_ScreenSubRect(fb->stride, fb->height, Ren_ScreenScale(), &sub);
    Ren_Clear(fb, clearIndex);
    if (zbuf) {
        /* The Z buffer is a full-surface stride×height buffer, addressed in
         * sub-rect-local coordinates: offset the base to the sub-rect origin
         * and keep the caller's stride. A caller must provide at least
         * stride×height entries; at scale 1 the offset is zero. */
        clear_z(zbuf + (size_t)sub.y * (size_t)zstride + (size_t)sub.x,
                zstride, sub.w, sub.h);
    }
    /*
     * HOOK — view setup, render-rectangle row table, span/Z list init,
     * visible-set build (R_SetupView 0x484640, R_InitSpanLists 0x4990a0,
     * R_BuildVisibleSet 0x486b90). Out of this slice's scope.
     */

    /* --- x87 bracket: BSP -> entities -> sprites -> translucent -> overlay --- */
    PAL_FpuBeginRender();

    Ren_FramebufferSubRect(fb, &sub, &target);

    Ren_DrawStateInit(&ds, &target);
    ds.zbuf    = zbuf ? zbuf + (size_t)sub.y * (size_t)zstride + (size_t)sub.x
                      : NULL;
    ds.zstride = zstride;
    ds.z       = REN_Z_FAR;
    /*
     * Opaque world spans do not depth-test (renderer.md §10); passes that do
     * (translucent, sprites) set zTest/zWrite themselves.
     */

    if (ren.world_fn)
        ren.world_fn(&ds, ren.world_user);   /* world pass: span core only */

    /*
     * HOOK — R_DrawEntities 0x486ac0, sprite/beam pass 0x48ca50, translucent
     * sort+draw 0x493970 (renderer.md §6/§10/§11). Out of this slice's scope.
     */

    if (ren.overlay_fn)
        ren.overlay_fn(&ds, ren.overlay_user); /* overlay LAST, inside bracket */

    PAL_FpuEndRender();
}

/*
 * Presentation gate bridge (see render.h). The render lane owns the Blit
 * Overlays decision (video_sink.h) but not presentation; these forward the
 * pinned DAT_0051b830 gate value to the PAL present seam. The value mapping is
 * the identity (both lanes carry the same 0/1); the helpers are the traced seam.
 */
int Ren_Present_PushBlitGate(int decision, int auto_detect)
{
    int gate;
    Ren_SetBlitOverlays(decision, auto_detect);   /* resolve + store render gate */
    gate = Ren_BlitOverlaysEnabled();
    g_present_pushed = 1;
    PAL_Present_SetBlitGate(gate);                /* forward to the PAL present path */
    return gate;
}

/* Before any menu decision, leave PAL at its retail-init 1: render's reset
 * placeholder 0 is not a decision and must not overwrite it. */
int Ren_Present_SyncBlitGate(void)
{
    int gate;
    if (!g_present_pushed)
        return -1;
    gate = Ren_BlitOverlaysEnabled();
    PAL_Present_SetBlitGate(gate);
    return gate;
}
