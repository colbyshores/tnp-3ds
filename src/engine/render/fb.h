/*
 * fb.h — Take No Prisoners (Vampire engine) RENDERER subsystem: the INDEX8
 * framebuffer abstraction.
 *
 * Phase 3 renderer slice (span rasteriser core + frame structure). The
 * original drew palette indices straight into the DirectDraw primary surface
 * through a per-row pointer table (renderer.md §4: DAT_00691560 colour rows
 * over the row-offset table DAT_006bc5f8, stride DAT_006bc608, height
 * DAT_006bc600). This module is the minimal portable equivalent: a byte buffer,
 * a stride, and a drawable width/height, either supplied by the caller (so the
 * span core is unit-testable headless) or attached from the PAL surface.
 *
 * The original centres a letterboxed render sub-rectangle inside the surface
 * (renderer.md §4, the /2 centring in FUN_00486670). That centring is a view
 * setup concern and is NOT modelled here: Ren_Framebuffer is the raw target,
 * and the clip rectangle in span.h is where a future view setup will express
 * the sub-rectangle.
 *
 * Platform surface: PAL only (PAL_Video_GetFramebuffer). Portable C11, no libc
 * beyond <stdint.h>/<stddef.h>.
 *
 * Provenance: spec-derived (GPL v2 posture), from renderer.md.
 */
#ifndef TNP_RENDER_FB_H
#define TNP_RENDER_FB_H

#include <stdint.h>

#include "pal.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * An 8-bit INDEX8 target. `pixels` is `height` rows of `stride` bytes; only
 * the first `width` bytes of each row are drawable (stride may exceed width,
 * matching the original's stride/width split DAT_006bc608 / DAT_006b8320).
 */
typedef struct Ren_Framebuffer {
    uint8_t *pixels;
    int      stride;   /* bytes per row                      */
    int      width;    /* drawable columns, 0..width-1       */
    int      height;   /* drawable rows,     0..height-1     */
} Ren_Framebuffer;

/*
 * Bind a caller-owned buffer (unit tests, offscreen targets). The renderer
 * never allocates or frees the pixel store; the caller owns its lifetime.
 */
void Ren_FramebufferBind(Ren_Framebuffer *fb, uint8_t *pixels,
                         int stride, int width, int height);

/*
 * Attach the live PAL surface (PAL_Video_GetFramebuffer). Returns PAL_NOTREADY
 * when video is not initialised — i.e. this is headless-safe: the caller can
 * fall back to Ren_FramebufferBind with an internal buffer.
 */
pal_result Ren_FramebufferFromPal(Ren_Framebuffer *fb);

/* Fill the drawable rectangle (width x height) with one palette index. */
void Ren_Clear(const Ren_Framebuffer *fb, uint8_t index);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_FB_H */
