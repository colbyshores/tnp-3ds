/*
 * project.h — Take No Prisoners (Vampire engine) RENDERER subsystem: face
 * projection and polygon span emission.
 *
 * Phase 3 renderer slice: the front half of `R_DrawFace` FUN_0048d890
 * (research/notes/analysis/renderer.md §6, cited below as §n) — the
 * transform-to-screen step `FUN_0048f250` and the edge-setup / span-emit steps
 * `FUN_0048ff60` + `FUN_00499120` + `VP_InsertSpan` 0x499430 (§6/§7) — with the
 * per-span draw of `R_PolysetDrawSpans` FUN_00499780 replaced by a direct call
 * into this port's span core (src/engine/render/span.h).
 *
 * WHAT THIS LANE IS, AND IS NOT.
 *   IN  — one `MapFace` (src/engine/map/map.h) plus one built `Ren_View`
 *         (src/engine/render/r3d.h) and the camera origin (see
 *         Proj_SetCameraOrigin).
 *   OUT — screen-space `Ren_ScreenVert` records, and horizontal spans handed to
 *         `Ren_DrawTexturedSpan` / `Ren_DrawSolidSpan`.
 *   OUT OF SCOPE — frustum rejection of the whole face (`FUN_0048f460`, the view
 *         lane), bbox rejection (`FUN_0048fe80`), mip select, `MungeTexture`,
 *         the surface cache, lightmap/dimmer bake, translucency, and the
 *         per-16-pixel perspective re-derivation (§7, `DAT_006b5d3c/40/44`).
 *         Those are other lanes or later slices; see project/README.md.
 *
 * PROJECTION (port decision on pinned constants — §5 pins the constants, §6
 * names FUN_0048f250 as the transform but does not decompile it, §14.5 leaves
 * FUN_0048e520 unresolved):
 *
 *     d  = p - eye
 *     w  = dot(d, forward)      view depth (near test, divisor)
 *     rx = dot(d, right)        view lateral
 *     ry = dot(d, up)           view vertical
 *     sx = centreX + xScale * aspect * (rx / w)
 *     sy = centreY - yScale *        (ry / w)
 *     out.w = 1 / w             (r3d.h: "w is 1/depth (0 invalid)")
 *
 * `aspect` multiplies the lateral axis because §5's own algebra makes that the
 * only reading that is a pixel-aspect correction at all: with the pinned
 * `xScale = stride*0.5`, `yScale = height*0.5` and `aspect = (height/stride) *
 * 1.3333334`, `xScale * aspect == yScale * 1.3333334` for every buffer size — a
 * stride-independent 4:3 ratio between the effective horizontal and vertical
 * scales, which is the Quake-lineage fixed-horizontal-FOV relation the note
 * calls "4:3 pixel-aspect correction" (§5, `DAT_006b8080`). §5's
 * `DAT_006b8388 = DAT_006b82a8 * _DAT_006b8080` (view jitter x aspect) points
 * the same way: the aspect factor multiplies the lateral term.
 *
 * AFFINE ONLY. u/v are interpolated affinely across each span from the span
 * endpoints. The original's perspective step — `w = DAT_006b5d04*y +
 * DAT_006b5d00*x + DAT_006b5d18` and `U = round(U_num * 65536 / w)` re-derived
 * every 16 pixels (§7 steps 1-3) — is NOT reproduced; `Ren_ScreenVert.w` is
 * filled with 1/depth so a later slice can add it without changing this API.
 * See project/README.md "affine vs perspective".
 *
 * Platform surface: none. No libc beyond <stdint.h>/<stddef.h> (matching
 * span.c's freestanding discipline, so this object adds no libm symbol to the
 * engine boundary check even though <math.h> was permitted). Portable C11.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only — nothing
 * here is copied from the binary.
 */
#ifndef TNP_RENDER_PROJECT_H
#define TNP_RENDER_PROJECT_H

#include <stdint.h>

/*
 * Relative includes on purpose: this lane sits one level below src/engine/render,
 * so "map.h"/"r3d.h"/"span.h" would need three -I entries to resolve (and
 * src/engine/Makefile has none of them). Written as paths, the lane compiles
 * under src/engine's existing include flags unchanged; map.h's own "zone.h"
 * still resolves through the engine Makefile's -Izone.
 */
#include "../../map/map.h"   /* MapFace, MapVertex, MapTexSys        */
#include "../r3d.h"          /* Ren_View, Ren_ScreenVert             */
#include "../span.h"         /* Ren_DrawState, Ren_Texture           */

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Face vertex cap. §6 pins `if (face->vertexCount (+0x24) > 61) return` inside
 * R_DrawFace, and §13.6 lists "61 verts/face (> 0x3d reject)" among the hard
 * limits, so a face over this cap is rejected rather than truncated.
 */
#define PROJ_MAX_FACE_VERTS 61

/*
 * Screen vertex cap. §13.6 pins "192 screen verts/poly (the local_300[192] /
 * local_604[193] / local_900[190] stack arrays in FUN_0048f250 and
 * FUN_0048e520)". Clipping a <=61-vertex face against one half-space can add at
 * most one vertex per entering edge (<= 122), so the clip buffer always fits.
 */
#define PROJ_MAX_SCREEN_VERTS 192

/*
 * Near-plane depth, in view units. §6 is silent on the near plane and §14.5
 * leaves the clipped-rasteriser FUN_0048e520 unresolved, so this is a port
 * decision: a small epsilon whose only job is to keep the 1/w divisor away from
 * zero. The real near plane belongs to the view lane's frustum planes
 * (`Ren_View.frustum[4]`, §5 `DAT_006b8128`); when that lane publishes one,
 * this constant is what gets replaced.
 */
#define PROJ_NEAR_W 0.001f

/*
 * Fill colour for the `tex == NULL` path. The original took it from the
 * surface-style selector `FUN_0048cfc0` (§7), which is not this lane; until
 * that lane exists the solid path paints a fixed, conspicuous index.
 */
#define PROJ_SOLID_COLOR 0xFFu

/* Proj_Face return codes. >0 is the projected vertex count. */
#define PROJ_REJECT        0    /* behind the near plane, or degenerate      */
#define PROJ_ERR_ARG      (-1)  /* NULL argument, or maxOut < 3              */
#define PROJ_ERR_TOOMANY  (-2)  /* vertexCount > PROJ_MAX_FACE_VERTS (§6)    */
#define PROJ_ERR_SMALL    (-3)  /* maxOut could not hold the clipped polygon */

/*
 * The camera origin, world space. `Ren_View` carries a basis and screen metrics
 * but no eye point, so it is supplied separately — exactly as the original did:
 * §5 pins `FUN_00486670` copying the camera position from `DAT_0051a380` into
 * `DAT_006b8270..78` once per frame before traversal. Call it once per frame
 * before Proj_Face; it defaults to the world origin.
 */
void Proj_SetCameraOrigin(Ren_Vec3 origin);

/* The origin Proj_Face will use (never NULL). */
const Ren_Vec3 *Proj_CameraOrigin(void);

/*
 * Transform one map face world -> view -> screen.
 *
 * `f->vertices[i]` are world positions; u/v are derived per vertex from the
 * face's texture basis (see project/README.md "uv -> vertex mapping"):
 *
 *     u = dot(p, texSys->uv[0..2]) + f->uv[0]
 *     v = dot(p, texSys->uv[3..5]) + f->uv[1]
 *
 * converted to 16.16 with the pinned span-start chop (Ren_FixedFromWorld,
 * renderer.md §3). A face with no texSys gets the constant (uv[0], uv[1]).
 *
 * Vertices at or behind the near plane (w <= PROJ_NEAR_W) are clipped away with
 * Sutherland-Hodgman against that one half-space, interpolating x/y/u/v along
 * the crossing edges, so a straddling face still yields >= 3 vertices. A face
 * entirely behind the near plane returns PROJ_REJECT.
 *
 * Returns the vertex count (>= 3) written to `out`, PROJ_REJECT, or a negative
 * PROJ_ERR_*. `out` is untouched unless a positive count is returned.
 */
int Proj_Face(const Ren_View *v, const MapFace *f, Ren_ScreenVert *out, int maxOut);

/*
 * Scan-convert a projected convex polygon row by row and emit one span call per
 * row: `Ren_DrawTexturedSpan` when `tex != NULL`, `Ren_DrawSolidSpan` with
 * PROJ_SOLID_COLOR otherwise.
 *
 * Coverage convention (port decision, Quake-lineage): pixel row/column c is
 * covered when its centre c + 0.5 lies inside the polygon extent on that axis,
 * with the extent half-open [top, bottom) so a shared vertex is counted once.
 * The texture coordinate sampled for pixel c is the affine interpolation at
 * c + 0.5, i.e. the pixel centre.
 *
 * Per row the leftmost and rightmost edge crossings give the span; u/v are
 * interpolated affinely between those two crossings and stepped per pixel as
 * integers. `du`/`dv` are the nearest integer 16.16 step, so the residual
 * |du - du_exact| <= 0.5/65536 accumulates across a span — the drift the
 * original's per-16-pixel re-derivation exists to remove (§7), deferred here.
 *
 * Rows and columns are clamped to `ds`'s inclusive clip rectangle before any
 * conversion to integer, and non-finite vertex coordinates reject the whole
 * polygon, so no input — concave, degenerate, off-screen or absurd — can write
 * outside the clip rectangle.
 */
void Proj_DrawFace(Ren_DrawState *ds, const Ren_Texture *tex,
                   const Ren_ScreenVert *verts, int n);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_PROJECT_H */
