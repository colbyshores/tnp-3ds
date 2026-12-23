/*
 * view_selftest.c — exact-value unit tests for view setup, camera basis and
 * frustum culling (src/engine/render/view).
 *
 * Every assertion is either an exact float comparison (where the arithmetic is
 * exact in binary: halves of integers, cosf(0)/sinf(0), a plane through the
 * origin) or a fabsf() tolerance of 1e-6 for results that carry libm error.
 *
 *   make check        build and run (no arguments, no assets, headless)
 *
 * Cases: the pinned §5 constants for 320x200 and 640x480; the identity and
 * yaw=90 basis plus pitch/roll handling; unit-length planes; and sphere culling
 * behind-near / inside / beyond-side / beyond-top / beyond-far / straddling,
 * with the frustum translated and rotated to prove it follows the camera.
 *
 * Provenance: original.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "view.h"

static int failures;
static int checks;

#define CHECK(cond, name) \
    do { \
        checks++; \
        if (!(cond)) { failures++; printf("FAIL: %s\n", (name)); } \
    } while (0)

#define EPS 1e-6f

static int nearf(float got, float want)
{
    return fabsf(got - want) < EPS;
}

static int vec_near(Ren_Vec3 v, float x, float y, float z)
{
    return nearf(v.x, x) && nearf(v.y, y) && nearf(v.z, z);
}

static int vec_unit(Ren_Vec3 v)
{
    return nearf(sqrtf(Ren_V3Dot(v, v)), 1.0f);
}

static int vec_orth(Ren_Vec3 a, Ren_Vec3 b)
{
    return fabsf(Ren_V3Dot(a, b)) < EPS;
}

static int plane_unit(const Ren_View *v, int i)
{
    const float *p = v->frustum[i];
    float len = sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);

    return nearf(len, 1.0f);
}

static Ren_Camera cam_at(float x, float y, float z,
                         float yaw, float pitch, float roll)
{
    Ren_Camera c;

    c.origin = Ren_V3(x, y, z);
    c.yaw = yaw; c.pitch = pitch; c.roll = roll;
    return c;
}

#define YAW90  1.5707963f   /* pi/2 as float */
#define FOV90  1.5707963f   /* 90 deg full vertical FOV */

/* ------------------------------------------------------------------ */
/* pinned screen metrics (renderer.md §5)                              */
/* ------------------------------------------------------------------ */

static void test_constants_320x200(void)
{
    Ren_View v;

    memset(&v, 0xA5, sizeof v);
    View_Setup(&v, 320, 200);

    printf("320x200: centreX=%.6f centreY=%.6f xScale=%.6f yScale=%.6f aspect=%.8f\n",
           v.centreX, v.centreY, v.xScale, v.yScale, v.aspect);

    CHECK(v.width == 320 && v.height == 200, "320x200 width/height stored");
    CHECK(v.centreX == 160.0f, "320x200 centreX == width*0.5 == 160");
    CHECK(v.centreY == 100.0f, "320x200 centreY == height*0.5 == 100");
    CHECK(v.xScale  == 160.0f, "320x200 xScale == width*0.5 == 160");
    CHECK(v.yScale  == 100.0f, "320x200 yScale == height*0.5 == 100");
    CHECK(nearf(v.aspect, (200.0f / 320.0f) * 1.3333334f),
          "320x200 aspect == (h/w)*1.3333334 == 0.8333334");
    CHECK(nearf(v.aspect, 0.8333334f), "320x200 aspect numeric == 0.8333334");
}

static void test_constants_640x480(void)
{
    Ren_View v;

    memset(&v, 0xA5, sizeof v);
    View_Setup(&v, 640, 480);

    printf("640x480: centreX=%.6f centreY=%.6f xScale=%.6f yScale=%.6f aspect=%.8f\n",
           v.centreX, v.centreY, v.xScale, v.yScale, v.aspect);

    CHECK(v.width == 640 && v.height == 480, "640x480 width/height stored");
    CHECK(v.centreX == 320.0f, "640x480 centreX == width*0.5 == 320");
    CHECK(v.centreY == 240.0f, "640x480 centreY == height*0.5 == 240");
    CHECK(v.xScale  == 320.0f, "640x480 xScale == width*0.5 == 320");
    CHECK(v.yScale  == 240.0f, "640x480 yScale == height*0.5 == 240");
    /* A 4:3 buffer needs no pixel-aspect correction: the literal lands on 1. */
    CHECK(nearf(v.aspect, (480.0f / 640.0f) * 1.3333334f),
          "640x480 aspect == (h/w)*1.3333334");
    CHECK(nearf(v.aspect, 1.0f), "640x480 aspect == 1.0 (4:3 buffer)");
}

static void test_constants_degenerate(void)
{
    Ren_View v;
    Ren_Vec3 behind = Ren_V3(-999.0f, 0.0f, 0.0f);

    memset(&v, 0xA5, sizeof v);
    View_Setup(&v, 0, 200);

    printf("0x200:   centreX=%.6f aspect=%.6f\n", v.centreX, v.aspect);

    CHECK(v.centreX == 0.0f && v.xScale == 0.0f, "zero width -> zero x metrics");
    CHECK(v.aspect == 0.0f, "zero width -> aspect 0, no division by zero");
    CHECK(View_CullSphere(&v, &behind, 1.0f) == 1,
          "View_Setup alone leaves the frustum fail-open (nothing culled)");
}

/* ------------------------------------------------------------------ */
/* camera basis                                                        */
/* ------------------------------------------------------------------ */

static void test_basis_identity(void)
{
    Ren_View v;
    Ren_Camera c = cam_at(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);

    View_Setup(&v, 640, 480);
    View_SetCamera(&v, &c, FOV90);

    printf("identity: forward=(%.6f,%.6f,%.6f) right=(%.6f,%.6f,%.6f) up=(%.6f,%.6f,%.6f)\n",
           v.forward.x, v.forward.y, v.forward.z,
           v.right.x, v.right.y, v.right.z,
           v.up.x, v.up.y, v.up.z);

    /* cosf(0)/sinf(0) are exact, so the identity basis is exact. */
    CHECK(v.forward.x == 1.0f && v.forward.y == 0.0f && v.forward.z == 0.0f,
          "yaw=pitch=roll=0 -> forward == (1,0,0) exactly");
    CHECK(v.right.x == 0.0f && v.right.y == -1.0f && v.right.z == 0.0f,
          "identity -> right == cross(forward,worldUp) == (0,-1,0) exactly");
    CHECK(v.up.x == 0.0f && v.up.y == 0.0f && v.up.z == 1.0f,
          "identity -> up == cross(right,forward) == (0,0,1) exactly");
    CHECK(vec_unit(v.forward) && vec_unit(v.right) && vec_unit(v.up),
          "identity basis is unit length");
    CHECK(vec_orth(v.right, v.forward) && vec_orth(v.up, v.forward)
          && vec_orth(v.right, v.up), "identity basis is mutually orthogonal");
    CHECK(vec_near(v.up, Ren_V3Cross(v.right, v.forward).x,
                   Ren_V3Cross(v.right, v.forward).y,
                   Ren_V3Cross(v.right, v.forward).z),
          "up == cross(right,forward) by construction");
}

static void test_basis_yaw90(void)
{
    Ren_View v;
    Ren_Camera c = cam_at(0.0f, 0.0f, 0.0f, YAW90, 0.0f, 0.0f);

    View_Setup(&v, 640, 480);
    View_SetCamera(&v, &c, FOV90);

    printf("yaw=90:   forward=(%.6f,%.6f,%.6f) right=(%.6f,%.6f,%.6f) up=(%.6f,%.6f,%.6f)\n",
           v.forward.x, v.forward.y, v.forward.z,
           v.right.x, v.right.y, v.right.z,
           v.up.x, v.up.y, v.up.z);

    CHECK(vec_near(v.forward, 0.0f, 1.0f, 0.0f), "yaw=90 -> forward == (0,1,0)");
    CHECK(vec_near(v.right, 1.0f, 0.0f, 0.0f), "yaw=90 -> right == (1,0,0)");
    CHECK(vec_near(v.up, 0.0f, 0.0f, 1.0f), "yaw=90 -> up == (0,0,1)");
    CHECK(vec_unit(v.forward) && vec_unit(v.right) && vec_unit(v.up),
          "yaw=90 basis is unit length");
    CHECK(vec_orth(v.right, v.forward) && vec_orth(v.up, v.forward)
          && vec_orth(v.right, v.up), "yaw=90 basis is orthonormal");
}

static void test_basis_pitch90_gimbal(void)
{
    Ren_View v;
    Ren_Camera c = cam_at(0.0f, 0.0f, 0.0f, 0.0f, YAW90, 0.0f);

    View_Setup(&v, 640, 480);
    View_SetCamera(&v, &c, FOV90);

    printf("pitch=90: forward=(%.6f,%.6f,%.6f) right=(%.6f,%.6f,%.6f) up=(%.6f,%.6f,%.6f)\n",
           v.forward.x, v.forward.y, v.forward.z,
           v.right.x, v.right.y, v.right.z,
           v.up.x, v.up.y, v.up.z);

    /* forward is parallel to worldUp here: cross(forward,worldUp) collapses
     * and view_perp() falls back to the +X reference (port decision). */
    CHECK(vec_near(v.forward, 0.0f, 0.0f, 1.0f), "pitch=90 -> forward == (0,0,1)");
    CHECK(vec_near(v.right, 0.0f, 1.0f, 0.0f), "pitch=90 -> fallback right == (0,1,0)");
    CHECK(vec_near(v.up, 1.0f, 0.0f, 0.0f), "pitch=90 -> up == (1,0,0)");
    CHECK(vec_unit(v.forward) && vec_unit(v.right) && vec_unit(v.up),
          "pitch=90 basis stays unit length (no zero-normalize)");
    CHECK(vec_orth(v.right, v.forward) && vec_orth(v.up, v.forward)
          && vec_orth(v.right, v.up), "pitch=90 basis is orthonormal");
    CHECK(v.frustum[VIEW_PLANE_NEAR][0] == v.forward.x
          && v.frustum[VIEW_PLANE_NEAR][1] == v.forward.y,
          "pitch=90 near plane follows forward, no NaN");
}

static void test_basis_roll90(void)
{
    Ren_View v;
    Ren_Camera c = cam_at(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, YAW90);

    View_Setup(&v, 640, 480);
    View_SetCamera(&v, &c, FOV90);

    printf("roll=90:  forward=(%.6f,%.6f,%.6f) right=(%.6f,%.6f,%.6f) up=(%.6f,%.6f,%.6f)\n",
           v.forward.x, v.forward.y, v.forward.z,
           v.right.x, v.right.y, v.right.z,
           v.up.x, v.up.y, v.up.z);

    /* Right-hand rotation about +forward: up -> right, right -> -up. */
    CHECK(vec_near(v.forward, 1.0f, 0.0f, 0.0f), "roll=90 -> forward unchanged");
    CHECK(vec_near(v.right, 0.0f, 0.0f, -1.0f), "roll=90 -> right == (0,0,-1)");
    CHECK(vec_near(v.up, 0.0f, -1.0f, 0.0f), "roll=90 -> up == (0,-1,0)");
    CHECK(vec_unit(v.right) && vec_unit(v.up)
          && vec_orth(v.right, v.up), "roll=90 basis stays orthonormal");
}

/* ------------------------------------------------------------------ */
/* frustum                                                             */
/* ------------------------------------------------------------------ */

static void test_planes_unit_and_oriented(void)
{
    Ren_View v;
    Ren_Camera c = cam_at(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    int i;

    View_Setup(&v, 640, 480);
    View_SetCamera(&v, &c, FOV90);   /* tanY = 1, tanX = 1.3333334 */

    printf("planes (a,b,c,d), fovY=90, camera at origin:\n");
    for (i = 0; i < VIEW_PLANES; i++)
        printf("  [%d] %a %a %a %a\n", i,
               v.frustum[i][0], v.frustum[i][1],
               v.frustum[i][2], v.frustum[i][3]);

    for (i = 0; i < VIEW_PLANES; i++) {
        char name[64];
        snprintf(name, sizeof name, "plane %d has a unit normal", i);
        CHECK(plane_unit(&v, i), name);
    }

    /* With tanY = 1 the left plane normal is (0.8,-0.6,0): a 3-4-5 triangle,
     * so these are exact in binary. */
    CHECK(nearf(v.frustum[VIEW_PLANE_LEFT][0], 0.8f)
          && nearf(v.frustum[VIEW_PLANE_LEFT][1], -0.6f)
          && nearf(v.frustum[VIEW_PLANE_LEFT][3], 0.0f),
          "left plane == normalize(f*tanX + right), through the camera");
    CHECK(nearf(v.frustum[VIEW_PLANE_RIGHT][0], 0.8f)
          && nearf(v.frustum[VIEW_PLANE_RIGHT][1], 0.6f),
          "right plane == normalize(f*tanX - right)");
    CHECK(nearf(v.frustum[VIEW_PLANE_NEAR][0], 1.0f)
          && nearf(v.frustum[VIEW_PLANE_NEAR][3], -VIEW_NEAR_Z),
          "near plane == (forward, -nearZ)");
    CHECK(nearf(v.frustum[VIEW_PLANE_FAR][0], -1.0f)
          && nearf(v.frustum[VIEW_PLANE_FAR][3], VIEW_FAR_Z),
          "far plane == (-forward, +farZ)");
    CHECK(View_PlaneDistance(&v, VIEW_PLANE_NEAR,
                             &(Ren_Vec3){VIEW_NEAR_Z, 0.0f, 0.0f}) == 0.0f,
          "point on the near plane scores exactly 0");
}

static void test_cull_behind_near(void)
{
    Ren_View v;
    Ren_Camera c = cam_at(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    Ren_Vec3 p = Ren_V3(-100.0f, 0.0f, 0.0f);

    View_Setup(&v, 640, 480);
    View_SetCamera(&v, &c, FOV90);

    printf("behind near: c=(-100,0,0) r=1 -> near distance %.3f -> %s\n",
           View_PlaneDistance(&v, VIEW_PLANE_NEAR, &p),
           View_CullSphere(&v, &p, 1.0f) ? "KEPT" : "CULLED");

    CHECK(View_CullSphere(&v, &p, 1.0f) == 0,
          "sphere far behind the near plane is culled");
    CHECK(View_PointInside(&v, &p) == 0, "point behind the camera is outside");
    CHECK(View_CullSphere(&v, &p, 200.0f) == 1,
          "a sphere that straddles the near plane is kept");
}

static void test_cull_ahead_inside(void)
{
    Ren_View v;
    Ren_Camera c = cam_at(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    Ren_Vec3 p = Ren_V3(100.0f, 0.0f, 0.0f);
    int i;

    View_Setup(&v, 640, 480);
    View_SetCamera(&v, &c, FOV90);

    printf("ahead:       c=(100,0,0) r=1 -> distances");
    for (i = 0; i < VIEW_PLANES; i++)
        printf(" %.3f", View_PlaneDistance(&v, i, &p));
    printf(" -> %s\n", View_CullSphere(&v, &p, 1.0f) ? "KEPT" : "CULLED");

    CHECK(View_CullSphere(&v, &p, 1.0f) == 1,
          "sphere straight ahead inside the frustum is kept");
    CHECK(View_PointInside(&v, &p) == 1, "point ahead on the axis is inside");
}

static void test_cull_beyond_sides(void)
{
    Ren_View v;
    Ren_Camera c = cam_at(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);

    View_Setup(&v, 640, 480);
    View_SetCamera(&v, &c, FOV90);

    /* Left plane is normalize(f*tanX + right) = (0.8,-0.6,0) at fovY=90. */
    Ren_Vec3 side = Ren_V3(10.0f, 100.0f, 0.0f);
    Ren_Vec3 top  = Ren_V3(0.0f, 0.0f, 100.0f);
    Ren_Vec3 far  = Ren_V3(70000.0f, 0.0f, 0.0f);

    printf("beyond side: c=(10,100,0) r=1 -> left distance %.3f -> %s\n",
           View_PlaneDistance(&v, VIEW_PLANE_LEFT, &side),
           View_CullSphere(&v, &side, 1.0f) ? "KEPT" : "CULLED");
    printf("beyond top:  c=(0,0,100) r=1 -> top distance  %.3f -> %s\n",
           View_PlaneDistance(&v, VIEW_PLANE_TOP, &top),
           View_CullSphere(&v, &top, 1.0f) ? "KEPT" : "CULLED");
    printf("beyond far:  c=(70000,0,0) r=1 -> far distance %.1f -> %s\n",
           View_PlaneDistance(&v, VIEW_PLANE_FAR, &far),
           View_CullSphere(&v, &far, 1.0f) ? "KEPT" : "CULLED");

    CHECK(View_CullSphere(&v, &side, 1.0f) == 0,
          "sphere beyond the left plane is culled");
    CHECK(View_CullSphere(&v, &top, 1.0f) == 0,
          "sphere beyond the top plane is culled");
    CHECK(View_CullSphere(&v, &far, 1.0f) == 0,
          "sphere beyond the far plane is culled");
}

static void test_cull_straddling(void)
{
    Ren_View v;
    Ren_Camera c = cam_at(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    /* (6,8,0) lies exactly on the left plane: 0.8*6 - 0.6*8 == 0. */
    Ren_Vec3 on   = Ren_V3(6.0f, 8.0f, 0.0f);
    Ren_Vec3 just = Ren_V3(6.0f, 8.5f, 0.0f);

    View_Setup(&v, 640, 480);
    View_SetCamera(&v, &c, FOV90);

    printf("straddle:    c=(6,8,0) r=0.5 -> left distance %.6f -> %s\n",
           View_PlaneDistance(&v, VIEW_PLANE_LEFT, &on),
           View_CullSphere(&v, &on, 0.5f) ? "KEPT" : "CULLED");
    printf("just out:    c=(6,8.5,0) r=0.1 -> left distance %.6f -> %s\n",
           View_PlaneDistance(&v, VIEW_PLANE_LEFT, &just),
           View_CullSphere(&v, &just, 0.1f) ? "KEPT" : "CULLED");

    CHECK(View_PlaneDistance(&v, VIEW_PLANE_LEFT, &on) == 0.0f,
          "test point sits exactly on the left plane");
    CHECK(View_CullSphere(&v, &on, 0.5f) == 1,
          "sphere straddling a plane is kept (never culled)");
    CHECK(View_PointInside(&v, &on) == 1,
          "point exactly on a plane counts as inside (>= 0)");
    CHECK(View_CullSphere(&v, &just, 0.1f) == 0,
          "sphere 0.3 past a plane with r=0.1 is culled");
    CHECK(View_CullSphere(&v, &just, 0.5f) == 1,
          "same sphere with r=0.5 straddles and is kept");
}

static void test_cull_follows_camera(void)
{
    Ren_View v;
    Ren_Camera moved = cam_at(0.0f, 50.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    Ren_Camera turned = cam_at(0.0f, 0.0f, 0.0f, YAW90, 0.0f, 0.0f);
    Ren_Vec3 ahead = Ren_V3(100.0f, 50.0f, 0.0f);
    Ren_Vec3 off   = Ren_V3(10.0f, -100.0f, 0.0f);
    Ren_Vec3 yawOff = Ren_V3(100.0f, 0.0f, 0.0f);

    View_Setup(&v, 640, 480);
    View_SetCamera(&v, &moved, FOV90);

    printf("camera (0,50,0): (100,50,0) -> %s ; (10,-100,0) -> %s\n",
           View_CullSphere(&v, &ahead, 1.0f) ? "KEPT" : "CULLED",
           View_CullSphere(&v, &off, 1.0f) ? "KEPT" : "CULLED");

    CHECK(View_CullSphere(&v, &ahead, 1.0f) == 1,
          "translated frustum keeps the point ahead of the moved camera");
    CHECK(View_CullSphere(&v, &off, 1.0f) == 0,
          "translated frustum culls past its side plane");

    View_SetCamera(&v, &turned, FOV90);
    printf("camera yaw=90: (100,0,0) -> %s\n",
           View_CullSphere(&v, &yawOff, 1.0f) ? "KEPT" : "CULLED");
    CHECK(View_CullSphere(&v, &yawOff, 1.0f) == 0,
          "rotated frustum culls what the yawed camera cannot see");
    CHECK(View_CullSphere(&v, &(Ren_Vec3){0.0f, 100.0f, 0.0f}, 1.0f) == 1,
          "rotated frustum keeps the point ahead of the yawed camera");
}

static void test_custom_near_far(void)
{
    Ren_View v;
    Ren_Camera c = cam_at(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    Ren_Vec3 nearish = Ren_V3(5.0f, 0.0f, 0.0f);

    View_Setup(&v, 640, 480);
    View_SetCamera(&v, &c, FOV90);
    CHECK(View_CullSphere(&v, &nearish, 1.0f) == 1,
          "default near (4) keeps a sphere at 5 units");

    View_SetCameraFrustum(&v, &c, FOV90, 10.0f, 200.0f);
    printf("near=10:     c=(5,0,0) r=1 -> near distance %.3f -> %s\n",
           View_PlaneDistance(&v, VIEW_PLANE_NEAR, &nearish),
           View_CullSphere(&v, &nearish, 1.0f) ? "KEPT" : "CULLED");
    CHECK(View_CullSphere(&v, &nearish, 1.0f) == 0,
          "explicit near (10) culls a sphere at 5 units");
    CHECK(nearf(v.frustum[VIEW_PLANE_NEAR][3], -10.0f),
          "explicit near distance reaches the plane");
    CHECK(nearf(v.frustum[VIEW_PLANE_FAR][3], 200.0f),
          "explicit far distance reaches the plane");

    /* Nonsensical distances fall back to the defaults rather than NaN. */
    View_SetCameraFrustum(&v, &c, FOV90, -1.0f, 0.0f);
    CHECK(nearf(v.frustum[VIEW_PLANE_NEAR][3], -VIEW_NEAR_Z)
          && nearf(v.frustum[VIEW_PLANE_FAR][3], VIEW_FAR_Z),
          "invalid near/far fall back to the defaults");
}

int main(void)
{
    printf("=== view_selftest: view setup + basis + frustum ===\n\n");

    test_constants_320x200();     printf("\n");
    test_constants_640x480();     printf("\n");
    test_constants_degenerate();  printf("\n");
    test_basis_identity();        printf("\n");
    test_basis_yaw90();           printf("\n");
    test_basis_pitch90_gimbal();  printf("\n");
    test_basis_roll90();          printf("\n");
    test_planes_unit_and_oriented(); printf("\n");
    test_cull_behind_near();      printf("\n");
    test_cull_ahead_inside();     printf("\n");
    test_cull_beyond_sides();     printf("\n");
    test_cull_straddling();       printf("\n");
    test_cull_follows_camera();   printf("\n");
    test_custom_near_far();       printf("\n");

    printf("=== %d checks, %d failures ===\n", checks, failures);
    return failures ? 1 : 0;
}
