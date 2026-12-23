/*
 * r3d.h — shared 3-D math types for the renderer world pass.
 *
 * Coordinator-provided so the view, traversal and projection modules share one
 * set of types without racing on a header. Conventions:
 *   - Right-handed, Z up (the engine's world is Z-up: origin is +0x68/6c/70 xyz,
 *     angles are {yaw=+0xa4, pitch=+0xa8, roll=+0xac} — entity-axis.md).
 *   - yaw rotates about +Z, pitch about the right axis, roll about forward.
 *   - A screen vertex carries 1/w for perspective-correct interpolation.
 *
 * These are shared *types and primitives*, not renderer policy. The view setup,
 * frustum, traversal and projection live in their own modules.
 *
 * Provenance: spec-derived (GPL v2 posture), from entity-axis.md.
 */
#ifndef TNP_RENDER_R3D_H
#define TNP_RENDER_R3D_H

#include <stdint.h>

typedef struct { float x, y, z; } Ren_Vec3;
typedef struct { float u, v; }    Ren_Vec2;

/* Camera pose in world space. Angles in radians. */
typedef struct {
    Ren_Vec3 origin;
    float    yaw, pitch, roll;
} Ren_Camera;

/* A built view: screen metrics + basis + frustum planes.
 * Each frustum plane is (a,b,c,d) with the inside test a*x+b*y+c*z+d >= 0. */
typedef struct {
    int      width, height;
    float    centreX, centreY;   /* screen centre (R_SetupView DAT_006b6228/61f4) */
    float    xScale, yScale;     /* DAT_006b61f0 / DAT_006b73c8                    */
    float    aspect;             /* (height/width)*1.3333334 (DAT_006b8080)        */
    /*
     * The engine's FOV divisor `vp_fov` (`_DAT_006bc538`, compiled default 1.5).
     * R_TransformPoly projects with focal fx = width/vpFov, fy = fx*aspect
     * (projection.md §1). Set by View_Setup (default) and View_SetCamera (from
     * the threaded vertical FOV). Added by the projection lane; additive so no
     * existing reader of Ren_View is affected.
     */
    float    vpFov;
    Ren_Vec3 origin;             /* camera eye (DAT_006b8270..78), set by View_SetCamera */
    Ren_Vec3 right, up, forward; /* camera basis                                  */
    float    frustum[6][4];      /* left,right,bottom,top,near,far                 */
} Ren_View;

/*
 * Near-plane depth, in view units. PINNED: 0x4856b0 puts the fifth plane of the view volume
 * (DAT_006b8180) 20 units in front of the eye, 0x48fc10 clips every world face against it, and
 * the sprite quads (0x491000) as well. The camera floats 384 units above the player, often in
 * the middle of a wall or a ceiling, so this is what keeps those from smearing over the view.
 */
#define REN_NEAR_W 20.0f

/* A projected screen vertex. w is 1/depth (0 invalid); u,v are 16.16 texels. */
typedef struct {
    float x, y;
    int32_t u, v;
    float w;
} Ren_ScreenVert;

static inline Ren_Vec3 Ren_V3(float x, float y, float z) { Ren_Vec3 r; r.x=x; r.y=y; r.z=z; return r; }
static inline Ren_Vec3 Ren_V3Add(Ren_Vec3 a, Ren_Vec3 b) { return Ren_V3(a.x+b.x, a.y+b.y, a.z+b.z); }
static inline Ren_Vec3 Ren_V3Sub(Ren_Vec3 a, Ren_Vec3 b) { return Ren_V3(a.x-b.x, a.y-b.y, a.z-b.z); }
static inline Ren_Vec3 Ren_V3Scale(Ren_Vec3 a, float s)  { return Ren_V3(a.x*s, a.y*s, a.z*s); }
static inline float    Ren_V3Dot(Ren_Vec3 a, Ren_Vec3 b)  { return a.x*b.x + a.y*b.y + a.z*b.z; }
static inline Ren_Vec3 Ren_V3Cross(Ren_Vec3 a, Ren_Vec3 b) {
    return Ren_V3(a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x);
}

#endif /* TNP_RENDER_R3D_H */
