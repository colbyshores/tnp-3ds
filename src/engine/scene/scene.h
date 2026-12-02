/*
 * scene.h — Take No Prisoners (Vampire engine) SCENE lane: the world-pass
 * wiring that turns a loaded Map into one INDEX8 frame, Phase 3 C11.
 *
 * This is the coordinator's lane that glues the four renderer submodules the
 * other Phase 3 lanes delivered — view setup (render/view), BSP face collection
 * (render/world), face projection + span emission (render/project) and the span
 * core (render/span) — into a single end-to-end call. It owns no rasterisation
 * of its own: it builds a view, places a camera, collects the world faces, and
 * hands each opaque face to the projection lane, which emits spans into a
 * caller-owned framebuffer.
 *
 * FIRST-IMAGE SCOPE. Each opaque face is drawn TEXTURED: its textureId resolves
 * through the map lane's texture-name path to a `.TEX`, whose mip0 is sampled
 * affinely by the projection lane (mip selection is unpinned, so mip0 is used).
 * A face whose texture cannot be resolved falls back to a flat palette index
 * derived from its textureId, so geometry always shows. Lightmaps, dimmers,
 * translucency and the per-16-pixel perspective re-derivation are later slices.
 * Translucent faces are skipped this slice.
 *
 * Platform surface: PAL only (PAL_Mem_Alloc / PAL_Mem_Free for the transient
 * collected-face scratch). No libc, no libm, no stdio. Portable C11.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative.
 */
#ifndef TNP_SCENE_H
#define TNP_SCENE_H

#include <stdint.h>

#include "map/map.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Scene_RenderMapToIndex8 — render one view of `map` into an INDEX8 buffer.
 *
 *   map        a loaded map (read-only). Its BSP is traversed from the root.
 *   w, h       framebuffer dimensions in pixels; `fb` is w*h bytes, stride w.
 *   fb         destination, caller-owned, w*h bytes. Cleared to index 0 first.
 *   facesDrawn receives the number of opaque faces that projected in front of
 *              the near plane and had spans emitted. May be NULL.
 *
 * Camera: placed at the centre of the map's world AABB (map->worldMins/Maxs),
 * looking along +X (yaw = pitch = roll = 0). See scene.c for the rationale.
 *
 * Returns the number of faces drawn (>= 0), or -1 on a bad argument, an empty
 * map (no faces or no BSP), or a scratch-allocation failure.
 */
int Scene_RenderMapToIndex8(const Map *map, int w, int h, uint8_t *fb, int *facesDrawn);

#ifdef __cplusplus
}
#endif

#endif /* TNP_SCENE_H */
