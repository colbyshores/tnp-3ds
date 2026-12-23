/*
 * view.c — view setup: screen metrics, camera basis, frustum planes.
 *
 * `View_Setup` is the pinned half of `R_SetupView` (0x484640): the six screen
 * metrics of renderer.md §5, one-for-one. `View_SetCamera` is the basis +
 * frustum half of `FUN_0043e720` (§5/§6): §5 and §6 prove that a view matrix
 * and six frustum planes exist at `DAT_006b8128` and that a face is rejected
 * against them (`FUN_0048f460`), but the note records no plane arithmetic, so
 * the construction below is a standard-frustum PORT DECISION, not a reverse
 * -engineered fact. See view/README.md for the split and the derivation.
 *
 * Runs OUTSIDE the x87 24-bit/chop bracket (renderer.md §3, §6 call order:
 * `FUN_0043e720` / `FUN_00484640` precede `FUN_0047e360`'s effect on the draw
 * passes), so plain IEEE-754 float here is correct and no chop semantics are
 * needed.
 *
 * Provenance: spec-derived (GPL v2 posture), see view.h.
 */
#include <math.h>

#include "view.h"

/* Unit vector, or `fallback` when `v` is degenerate (zero length or NaN). */
static Ren_Vec3 view_normalize(Ren_Vec3 v, Ren_Vec3 fallback)
{
    float len = sqrtf(Ren_V3Dot(v, v));

    if (!(len > 0.0f))
        return fallback;
    return Ren_V3Scale(v, 1.0f / len);
}

/*
 * A unit vector perpendicular to the unit `axis`. The world Z-up axis is used
 * unless `axis` is (near-)parallel to it — the pitch = +/-90 deg gimbal case,
 * where forward == worldUp and cross(forward, worldUp) collapses. Falling back
 * to +X keeps the basis continuous with yaw = 0 and never yields a zero vector.
 */
static Ren_Vec3 view_perp(Ren_Vec3 axis)
{
    Ren_Vec3 cand = Ren_V3Cross(axis, Ren_V3(0.0f, 0.0f, 1.0f));

    if (Ren_V3Dot(cand, cand) < 1e-12f)
        cand = Ren_V3Cross(axis, Ren_V3(1.0f, 0.0f, 0.0f));
    if (Ren_V3Dot(cand, cand) < 1e-12f)
        cand = Ren_V3Cross(axis, Ren_V3(0.0f, 1.0f, 0.0f));
    return view_normalize(cand, Ren_V3(0.0f, -1.0f, 0.0f));
}

/*
 * Store plane `i` as a unit-normal plane (a,b,c,d) with inside ==
 * a*x + b*y + c*z + d >= 0. Normalising is what makes `View_CullSphere` a
 * radius test rather than a scaled-dot test; the note never says whether the
 * original's planes at `DAT_006b8128` are normalised (port decision).
 */
static void view_set_plane(Ren_View *v, int i, Ren_Vec3 n, float d)
{
    float len = sqrtf(Ren_V3Dot(n, n));
    float inv = (len > 0.0f) ? 1.0f / len : 0.0f;

    v->frustum[i][0] = n.x * inv;
    v->frustum[i][1] = n.y * inv;
    v->frustum[i][2] = n.z * inv;
    v->frustum[i][3] = d * inv;
}

void View_Setup(Ren_View *v, int width, int height)
{
    float w = (float)width;
    float h = (float)height;
    int   i;

    v->width  = width;
    v->height = height;

    /* renderer.md §5, pinned: DAT_006b6228 / DAT_006b61f4 / DAT_006b61f0 /
     * DAT_006b73c8 / _DAT_006b8080. The note names the X operands `stride`;
     * the lane brief maps them to the render width (see README). */
    v->centreX = w * 0.5f;
    v->centreY = h * 0.5f;
    v->xScale  = w * 0.5f;
    v->yScale  = h * 0.5f;
    v->aspect  = (width > 0) ? (h / w) * VIEW_PIXEL_ASPECT_FIX : 0.0f;

    /* FOV divisor default (projection.md §1.2). View_SetCamera overrides this
     * from the threaded vertical FOV; a view that skips it renders at the
     * engine's compiled default. */
    v->vpFov   = VIEW_DEFAULT_VP_FOV;

    /* Port decision: an unbuilt frustum culls nothing. A zero plane scores
     * 0 >= 0 for every point, so a caller that forgets View_SetCamera draws
     * the world instead of an empty screen. */
    for (i = 0; i < VIEW_PLANES; i++) {
        v->frustum[i][0] = 0.0f;
        v->frustum[i][1] = 0.0f;
        v->frustum[i][2] = 0.0f;
        v->frustum[i][3] = 0.0f;
    }
}

void View_SetCameraFrustum(Ren_View *v, const Ren_Camera *cam,
                           float fovYRadians, float nearZ, float farZ)
{
    Ren_Vec3 f, r, u, p;
    float    cy = cosf(cam->yaw),   sy = sinf(cam->yaw);
    float    cp = cosf(cam->pitch), sp = sinf(cam->pitch);
    float    tanY, tanX, cr, sr;

    /* --- basis: forward from yaw/pitch, Z up (r3d.h convention) --------- */
    f = Ren_V3(cp * cy, cp * sy, sp);
    r = view_perp(f);                 /* right = normalize(cross(forward, worldUp)) */
    u = view_normalize(Ren_V3Cross(r, f), Ren_V3(0.0f, 0.0f, 1.0f));

    /* Roll about forward, right-hand sense: right' = r*cos - u*sin,
     * up' = u*cos + r*sin (r3d.h pins "roll about forward"; the sign is a
     * port decision). cosf(0)/sinf(0) are exact, so roll = 0 leaves the basis
     * bit-identical without a special case. */
    {
        Ren_Vec3 r0 = r;
        Ren_Vec3 u0 = u;

        cr = cosf(cam->roll);
        sr = sinf(cam->roll);
        r = Ren_V3Add(Ren_V3Scale(r0, cr), Ren_V3Scale(u0, -sr));
        u = Ren_V3Add(Ren_V3Scale(u0, cr), Ren_V3Scale(r0, sr));
    }

    v->forward = f;
    v->origin = cam->origin;
    v->right   = r;
    v->up      = u;

    /* --- frustum -------------------------------------------------------- */
    if (!(nearZ > 0.0f)) nearZ = VIEW_NEAR_Z;
    if (!(farZ > nearZ)) farZ  = VIEW_FAR_Z;

    tanY = tanf(fovYRadians * 0.5f);
    /* fovY is the vertical full angle in corrected display space; the display
     * is 4:3 by the pinned aspect literal, so the horizontal tangent is the
     * vertical one scaled by the same 4/3 (derivation in README). */
    tanX = VIEW_PIXEL_ASPECT_FIX * tanY;

    /*
     * Thread the FOV into the projection divisor (projection.md §4). The engine
     * derives its focal from `vp_fov` with `fy = (height/vp_fov)*1.3333334`;
     * matching that to `fy = (height/2)/tan(fovY/2)` gives
     * `vp_fov = 2*1.3333334*tan(fovY/2)`. A degenerate FOV (<=0 or >=180 deg)
     * leaves the View_Setup default in place rather than dividing by ~0.
     */
    if (tanY > 0.0f)
        v->vpFov = 2.0f * VIEW_PIXEL_ASPECT_FIX * tanY;

    p = cam->origin;

    /* Inward normals: each side plane passes through the camera origin and is
     * perpendicular to its boundary direction f +/- axis*tan. */
    view_set_plane(v, VIEW_PLANE_LEFT,
                   Ren_V3Add(Ren_V3Scale(f, tanX), r), -Ren_V3Dot(Ren_V3Add(Ren_V3Scale(f, tanX), r), p));
    view_set_plane(v, VIEW_PLANE_RIGHT,
                   Ren_V3Sub(Ren_V3Scale(f, tanX), r), -Ren_V3Dot(Ren_V3Sub(Ren_V3Scale(f, tanX), r), p));
    view_set_plane(v, VIEW_PLANE_BOTTOM,
                   Ren_V3Add(Ren_V3Scale(f, tanY), u), -Ren_V3Dot(Ren_V3Add(Ren_V3Scale(f, tanY), u), p));
    view_set_plane(v, VIEW_PLANE_TOP,
                   Ren_V3Sub(Ren_V3Scale(f, tanY), u), -Ren_V3Dot(Ren_V3Sub(Ren_V3Scale(f, tanY), u), p));
    view_set_plane(v, VIEW_PLANE_NEAR, f, -Ren_V3Dot(f, p) - nearZ);
    view_set_plane(v, VIEW_PLANE_FAR,
                   Ren_V3Scale(f, -1.0f), Ren_V3Dot(f, p) + farZ);
}

void View_SetCamera(Ren_View *v, const Ren_Camera *cam, float fovYRadians)
{
    View_SetCameraFrustum(v, cam, fovYRadians, VIEW_NEAR_Z, VIEW_FAR_Z);
}

float View_PlaneDistance(const Ren_View *v, int i, const Ren_Vec3 *p)
{
    const float *pl = v->frustum[i];

    return pl[0] * p->x + pl[1] * p->y + pl[2] * p->z + pl[3];
}

int View_PointInside(const Ren_View *v, const Ren_Vec3 *p)
{
    int i;

    for (i = 0; i < VIEW_PLANES; i++)
        if (View_PlaneDistance(v, i, p) < 0.0f)
            return 0;
    return 1;
}

int View_CullSphere(const Ren_View *v, const Ren_Vec3 *c, float radius)
{
    float rad = fabsf(radius);
    int   i;

    for (i = 0; i < VIEW_PLANES; i++)
        if (View_PlaneDistance(v, i, c) < -rad)
            return 0;
    return 1;
}
