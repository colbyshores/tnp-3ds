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
 * PROJECTION (recovered from `R_TransformPoly` FUN_0048f250 and `R_SetupView`
 * FUN_00484640 — see research/notes/analysis/projection.md §1, which decompiles
 * the transform renderer.md §6 only named):
 *
 *     d  = p - eye
 *     w  = dot(d, forward)      view depth (near test, divisor)
 *     rx = dot(d, right)        view lateral
 *     ry = dot(d, up)           view vertical
 *     fx = width  / vp_fov      X focal (DAT_006b82a8 = stride/vp_fov)
 *     fy = fx * aspect          Y focal (DAT_006b8388 = DAT_006b82a8*_DAT_006b8080)
 *     sx = (rx / w) * fx + (centreX - 0.5)
 *     sy = (centreY - 0.5) - (ry / w) * fy
 *     out.w = 1 / w             (r3d.h: "w is 1/depth (0 invalid)")
 *
 * It is a true perspective divide by `w`. The 4:3 pixel-aspect factor
 * (`aspect`, `_DAT_006b8080`) multiplies the **Y** focal, not the X focal — the
 * previous port formula had it on X and a fixed 90 deg FOV, both wrong. `vp_fov`
 * (`_DAT_006bc538`, engine default 1.5 -> hFOV 73.74 / vFOV 58.72 deg) is
 * threaded on `Ren_View.vpFov` by the view lane so `--fov` drives the geometry.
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

/* Everything is clipped at retail's near plane, see r3d.h. */
#define PROJ_NEAR_W REN_NEAR_W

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
 * Vertices nearer than the near plane (w < PROJ_NEAR_W) are clipped away with
 * Sutherland-Hodgman against that one half-space, interpolating x/y/u/v along
 * the crossing edges, so a straddling face still yields >= 3 vertices. A face
 * entirely behind the near plane returns PROJ_REJECT.
 *
 * Returns the vertex count (>= 3) written to `out`, PROJ_REJECT, or a negative
 * PROJ_ERR_*. `out` is untouched unless a positive count is returned.
 */
int Proj_Face(const Ren_View *v, const MapFace *f, Ren_ScreenVert *out, int maxOut);

/* Proj_Face without the texture coordinates (u = v = 0): the same outline and depths, for
 * visibility and depth passes. */
int Proj_FaceShape(const Ren_View *v, const MapFace *f, Ren_ScreenVert *out, int maxOut);

/* Proj_Face for the face the last call was about, in the same view and unchanged: cheaper. */
int Proj_FaceAgain(const Ren_View *v, const MapFace *f, Ren_ScreenVert *out, int maxOut);

/* The view depth of the nearest corner of the polygon the last Proj_Face or Proj_FaceShape
 * returned, clipped as it was. Not the same as 1 / w: 1 / (1 / 250.0f) is below 250. */
float Proj_NearestDepth(void);

/* Open pixel intervals per row; see Proj_CoverInit in project.c. */
#ifndef PROJ_COVER_ROWS                     /* the largest frame; a platform may set its own */
#define PROJ_COVER_WIDTH 640
#define PROJ_COVER_ROWS  480
#endif
#define PROJ_COVER_SPANS (PROJ_COVER_WIDTH / 2 + 1)
typedef struct { int16_t a, b; } ProjInterval;
/* How far away the filled part of the frame can be at most, kept while a ProjCover is drawn
 * through: per run of PROJ_FAR_TILE pixels in a row, the smallest 1/w drawn there, or 0 as
 * long as a pixel is missing. An outline whose largest 1/w is below that is behind
 * everything there. A pixel within PROJ_FAR_EDGE of the end of its span does not count as
 * filled, so that the bound also holds for a rasteriser that rounds its edges otherwise. */
#define PROJ_FAR_TILE 32
#define PROJ_FAR_EDGE 0.0005
typedef struct ProjFar {
    int      tiles;                          /* per row */
    uint8_t *open;                           /* [rows * tiles] pixels still missing; the    */
    float   *least;                          /* caller sets these to the run's length, a    */
    float   *tile;                           /* huge number and 0                           */
    float    all;                            /* smallest 1/w of any pixel drawn, edges too  */
    float   *most;                           /* per run, the largest 1/w drawn in it, edges
                                              * too; starts at 0. NULL = not wanted         */
} ProjFar;
/* Pixels a..b of row y of some polygon, claimed but not drawn yet. */
typedef struct ProjPiece { int16_t y, a, b; } ProjPiece;
typedef struct ProjPieces {
    ProjPiece *at;
    int        n, cap;
} ProjPieces;

typedef struct ProjCover {
    ProjFar     *far;                        /* NULL (Proj_CoverInit) = not wanted */
    ProjPieces  *later;                      /* the same; else see Proj_DrawPieces */
    int          rows, openRows;             /* openRows == 0: the frame is complete */
    uint16_t     n[PROJ_COVER_ROWS];
    int16_t      first[PROJ_COVER_ROWS];     /* leftmost and rightmost open pixel;     */
    int16_t      last[PROJ_COVER_ROWS];      /* first > last on a complete row         */
    ProjInterval iv[PROJ_COVER_ROWS][PROJ_COVER_SPANS];
} ProjCover;
/* 0 = the frame is larger than PROJ_COVER_WIDTH x PROJ_COVER_ROWS: the buffer is empty then,
 * nothing can be drawn through it. */
int  Proj_CoverInit(ProjCover *c, int width, int height);
int  Proj_CoverOpen(const ProjCover *c, int y, int x0, int x1);
int  Proj_CoverTake(ProjCover *c, int y, int x0, int x1, int *a, int *b);

/* Proj_DrawFace through a coverage buffer: near-to-far, only open pixels, which it then
 * closes. cov NULL = plain Proj_DrawFace. Proj_FaceVisible asks whether any pixel of
 * the polygon is still open, without drawing (so a hidden face is never baked). */
void Proj_DrawFaceCovered(Ren_DrawState *ds, const Ren_Texture *tex,
                          const Ren_ScreenVert *verts, int n, ProjCover *cov);
int  Proj_FaceVisible(const Ren_ScreenVert *verts, int n, const ProjCover *cov);

/* With cov->later set, Proj_DrawFaceCovered claims its pixels and notes them there instead of
 * drawing them (it draws those there is no room for). This draws such pieces of that polygon, in
 * any order and on any processor: each pixel belongs to one of them, and all are the same as if
 * drawn at once. Several pieces of one row should follow each other. */
void Proj_DrawPieces(Ren_DrawState *ds, const Ren_Texture *tex, const Ren_ScreenVert *verts, int n,
                     const ProjPiece *piece, int count);

/*
 * The see-through faces (retail 0x493970 and the drawers 0x4934c0 chooses): every pixel is
 * tested against ds->zbuf, equal passes.
 *   PROJ_CUT    0x49eb10, 0x49fa50: texel 0 is a hole; the rest is drawn and writes depth.
 *   PROJ_OVER   0x49de00, 0x49f450: trans[texel << 8 | what is there].
 *   PROJ_UNDER  0x49e420, 0x49f750: trans[what is there << 8 | texel].
 * `holes`: for the last two, texel 0 leaves the pixel alone (lit surfaces) or is blended like
 * any other (raw textures). Texels repeat when tex->wrap is set, which needs sizes that are
 * powers of two, and are clamped otherwise.
 */
enum { PROJ_CUT, PROJ_OVER, PROJ_UNDER };
void Proj_DrawFaceBlended(Ren_DrawState *ds, const Ren_Texture *tex,
                          const Ren_ScreenVert *verts, int n, int mode, int holes,
                          const uint8_t *trans);

/*
 * Scan-convert a projected convex polygon row by row and emit one span call per
 * row: `Ren_DrawTexturedSpan` when `tex != NULL`, `Ren_DrawSolidSpan` with
 * PROJ_SOLID_COLOR otherwise.
 *
 * Coverage convention: the transform maps the view axis to centre - 0.5 and the
 * visible range to [-0.5, dim - 0.5], so pixel row/column c sits AT coordinate c. It
 * is covered when c lies inside the polygon extent on that axis, with the extent
 * half-open [top, bottom) so a shared vertex is counted once; texture coordinates
 * are sampled at c. (Sampling at c + 0.5 lost the last row and column.)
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
