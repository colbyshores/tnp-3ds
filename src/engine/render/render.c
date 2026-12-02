/*
 * render.c — frame structure (see render.h for the evidence map).
 *
 * No libc; the clears are explicit loops (engine boundary rule).
 */
#include "render.h"

typedef struct {
    long frame_count;          /* DAT_006bc5d0 analogue                    */
    Ren_PassFn world_fn;       /* BSP traversal placeholder                */
    void      *world_user;
    Ren_PassFn overlay_fn;     /* Vp_main.c player/underwater overlay      */
    void      *overlay_user;
} ren_state_t;

static ren_state_t ren;

void Ren_Init(void)
{
    ren.frame_count  = 0;
    ren.world_fn     = 0;
    ren.world_user   = 0;
    ren.overlay_fn   = 0;
    ren.overlay_user = 0;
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
    Ren_DrawState ds;

    if (!fb || !fb->pixels)
        return;

    ren.frame_count++;

    /*
     * HOOK — light-style animation loop (renderer.md §8: the DAT_006b80a4
     * style table integrated per frame and pushed through
     * VP_DimmerSetIntensity 0x4a11f0). Owned by the map/dimmer lane; not
     * this slice.
     */

    /* --- outside the bracket: 64-bit / nearest (renderer.md §0.4) --- */
    Ren_Clear(fb, clearIndex);
    if (zbuf)
        clear_z(zbuf, zstride, fb->width, fb->height);
    /*
     * HOOK — view setup, render-rectangle row table, span/Z list init,
     * visible-set build (R_SetupView 0x484640, R_InitSpanLists 0x4990a0,
     * R_BuildVisibleSet 0x486b90). Out of this slice's scope.
     */

    /* --- x87 bracket: BSP -> entities -> sprites -> translucent -> overlay --- */
    PAL_FpuBeginRender();

    Ren_DrawStateInit(&ds, fb);
    ds.zbuf    = zbuf;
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
