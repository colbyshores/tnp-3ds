/*
 * view.h — view setup: screen metrics, camera basis, frustum planes.
 *
 * Port of `R_SetupView` (0x484640) plus the view basis / frustum built by
 * `R_BeginWorldFrame` 0x4856b0 (planes land at `DAT_006b8128`); `FUN_0043e720` is
 * `VectorNormalize`, not the view build. Evidence:
 * `research/notes/analysis/renderer.md` §5 (view constants), §6 (call order,
 * frustum reject site), §3 (FPU bracket — this module runs OUTSIDE it).
 *
 * Pinned vs port-decision split is documented in `view/README.md`. Nothing here
 * is copied from the binary; the decompiled bodies are specification only.
 *
 * Conventions (r3d.h): right-handed, Z up, angles in radians, yaw about +Z,
 * pitch about the right axis, roll about forward.
 *
 * Provenance: spec-derived (GPL v2 posture), from renderer.md and projection.md.
 */
#ifndef TNP_RENDER_VIEW_H
#define TNP_RENDER_VIEW_H

/* r3d.h uses int32_t without including <stdint.h>; include it first so this
 * header is self-contained. (r3d.h is coordinator-owned and out of this lane.) */
#include <stdint.h>

#include "../r3d.h"

/* ---- pinned literal (renderer.md §5, `_DAT_006b8080`) ------------------ */

/*
 * The engine's 4:3 pixel-aspect correction. §5 pins the expression
 * `(height / stride) * 1.3333334` and its meaning ("the engine renders a
 * non-4:3 buffer and rescales to correct for non-square pixels"), so the
 * display target is 4:3 by construction.
 */
#define VIEW_PIXEL_ASPECT_FIX 1.3333334f

/*
 * The engine's FOV divisor `vp_fov` (`_DAT_006bc538`), compiled default
 * `0x3fc00000` = 1.5 (projection.md §1.2, decomp `:119136`). `R_TransformPoly`
 * projects with focal `fx = width/vp_fov`, `fy = fx*aspect`, so the default
 * gives hFOV 73.74 deg / vFOV 58.72 deg. `View_Setup` seeds this; a view that
 * never calls `View_SetCamera` renders at the engine default.
 */
#define VIEW_DEFAULT_VP_FOV 1.5f

/* ---- port decisions (renderer.md is silent) ---------------------------- */

/*
 * Clip distances. §5/§6 prove six planes exist and are used for a face reject,
 * never what their distances are. These follow the Quake-1 lineage (near 4,
 * far 65536) and are overridable through `View_SetCameraFrustum`.
 */
#define VIEW_NEAR_Z 4.0f
#define VIEW_FAR_Z  65536.0f

/* Plane slots, in the order documented by `Ren_View.frustum` in r3d.h. */
enum {
    VIEW_PLANE_LEFT   = 0,
    VIEW_PLANE_RIGHT  = 1,
    VIEW_PLANE_BOTTOM = 2,
    VIEW_PLANE_TOP    = 3,
    VIEW_PLANE_NEAR   = 4,
    VIEW_PLANE_FAR    = 5
};
#define VIEW_PLANES 6

/*
 * Screen metrics — the pinned part of `R_SetupView` (renderer.md §5).
 * Sets width/height/centreX/centreY/xScale/yScale/aspect and clears the
 * frustum so an unbuilt view culls nothing (fail-open). The camera basis is
 * left untouched; call `View_SetCamera` before culling.
 */
void View_Setup(Ren_View *v, int width, int height);

/*
 * Build the orthonormal basis from the camera pose and extract the six frustum
 * planes with the default clip distances. `fovYRadians` is the FULL vertical
 * field of view in corrected display space.
 */
void View_SetCamera(Ren_View *v, const Ren_Camera *cam, float fovYRadians);

/* Same, with explicit near/far distances (> 0, near < far). */
void View_SetCameraFrustum(Ren_View *v, const Ren_Camera *cam,
                           float fovYRadians, float nearZ, float farZ);

/* Signed distance from `p` to plane `i` (unit normal, so a true distance). */
float View_PlaneDistance(const Ren_View *v, int i, const Ren_Vec3 *p);

/* 1 if `p` satisfies every plane (a*x+b*y+c*z+d >= 0), else 0. */
int View_PointInside(const Ren_View *v, const Ren_Vec3 *p);

/*
 * 1 = visible (or straddling), 0 = the sphere is entirely outside at least one
 * plane. A sphere exactly on a plane is kept: culling must never discard a
 * straddling volume.
 */
int View_CullSphere(const Ren_View *v, const Ren_Vec3 *c, float radius);

#endif /* TNP_RENDER_VIEW_H */
