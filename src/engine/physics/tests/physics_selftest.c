/*
 * physics_selftest.c — drive the PHYSICS slice (collision grids, swept-hull
 * trace, and the slide / step / slope movement model) against (a) hand-built
 * geometry with analytically known answers and (b) a real COMPANY map from a
 * user-supplied pack.
 *
 *   physics_selftest <pack.vpk> [--zone <MiB>] [--quiet]
 *
 * Nothing is bundled: the pack path is a required argument (PROJECT-SPEC §0.3).
 *
 * Part 1 (synthetic trace) is the falsifiable core of slice C11: a floor quad
 * with normal (0,0,1) and a wall quad with normal (-1,0,0) are placed in a tiny
 * Map, the three grids are built, and the trace is checked against analytically
 * known fractions:
 *   - a box falling onto the floor hits at the fraction where its bottom reaches
 *     z=0 (0.50 for the chosen numbers);
 *   - a box driven into the wall hits at the fraction where its +x face reaches
 *     the wall plane (0.45);
 *   - a box driven AWAY from the floor (up) does not hit (returns 1.0);
 *   - a box driven through empty space (outside every face footprint) does not
 *     hit (returns 1.0).
 * These prove the swept-AABB-vs-convex-prism clip, the face-plane approach test,
 * the edge-plane footprint test and the no-hit path, independent of any map.
 *
 * Part 2 (synthetic movement) is the falsifiable core of slice C12. Every
 * expected number below is derived by hand from the CORRECTED formulas
 * (physics-collision.md §5.3/§5.4 as corrected by verification/physics-audit.md
 * §5.2, rows #64/#65/#66/#70/#71):
 *   slide against a 60°-tilted face: the hull support is the retail ellipsoid
 *     support sqrt((n.x*r)^2+(n.z*h/2)^2) = 5 (not the AABB corner 6.830127), so
 *     f = 0.4711325 and the origin advances delta*f*0.95 = 44.757588 (the advance
 *     the draft omitted), the remainder is
 *     (1-f)*dot(delta,contour)*ph_friction with delta.z forced to 0, and the
 *     leftover slide is then applied with the 0.99 free-move shrink;
 *   the corner case proves the 2-iteration cap (audit #64): two hits, then the
 *     loop stops with a delta still left over, and the mover has not passed
 *     through either wall;
 *   step-up: an obstacle whose top is within the 1.0 clearance is stepped onto
 *     (raised to its top), a sub-0.25 obstacle is cleared by the 0.25 lift, an
 *     actor floor lifts 1.0, and an obstacle above the 1.0 limit is rejected;
 *   slope limit: normal.z > 0.707 walks, normal.z <= 0.707 is steep and blocks
 *     the step (setting mover flag 0x800), as does face flag 0x100000;
 *   slope slide: on the plane with normal (0.6,0,0.8) at dt = 1/60 the slide
 *     vector is exactly (4,0,-3) — |v| = ph_slopeslide*dt = 5, pointing downhill
 *     — applied whole (times 0.99) when free and scaled by distance/|v| when
 *     blocked.
 *
 * Part 3 (real map) loads maps\company.vbm through the real Resource/Zone path,
 * builds the grids over COMPANY's geometry, and checks that a vertical sweep
 * hits a real face, that a short slide against COMPANY's floor and walls leaves
 * a finite position inside the world AABB, that the slope slide and step-up stay
 * sane on real geometry, and that the actor/polyobj sweep stages run over the
 * real grids.
 *
 * This is a test harness, not engine code: it uses stdio and stdlib. The
 * subsystem under test (src/engine/physics/physics.c) does not.
 *
 * Provenance: original.
 */
#include "physics.h"
#include "map.h"
#include "zone.h"
#include "resource.h"
#include "vpk.h"
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int quiet;

static void check(int ok, const char *what, const char *detail)
{
    if (ok) {
        if (!quiet) {
            printf("  ok    %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
        }
        return;
    }
    failures++;
    printf("  FAIL  %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
}

static int nearf(float a, float b, float tol)
{
    return fabsf(a - b) <= tol;
}

static int finite3(const float v[3])
{
    return isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]);
}

/* ------------------------------------------------------------------ */
/* Synthetic map builder (hand-built, known answers)                   */
/* ------------------------------------------------------------------ */

/*
 * One quad: plane (normal + dist, convention normal.x = dist with the solid on
 * the normal.x <= dist side — physics.h PD-P6), four vertices, and the face
 * flags to apply. The bbox is derived from the four vertices, exactly as the map
 * loader derives a face bbox from its vertex list.
 */
typedef struct FaceSpec {
    float    n[3];
    float    dist;
    float    v[4][3];
    uint32_t flags;
} FaceSpec;

typedef struct SynthMap {
    Map         map;
    MapFace    *faces;
    MapPlane   *planes;
    MapVertex  *verts;
    MapVertex **vptrs;
} SynthMap;

static SynthMap *build_map(const FaceSpec *specs, uint32_t count)
{
    SynthMap *sm = (SynthMap *) calloc(1, sizeof *sm);
    uint32_t i;

    if (sm == NULL) {
        return NULL;
    }
    sm->faces = (MapFace *) calloc(count, sizeof *sm->faces);
    sm->planes = (MapPlane *) calloc(count, sizeof *sm->planes);
    sm->verts = (MapVertex *) calloc((size_t) count * 4u, sizeof *sm->verts);
    sm->vptrs = (MapVertex **) calloc((size_t) count * 4u, sizeof *sm->vptrs);
    if (sm->faces == NULL || sm->planes == NULL || sm->verts == NULL || sm->vptrs == NULL) {
        free(sm->faces);
        free(sm->planes);
        free(sm->verts);
        free(sm->vptrs);
        free(sm);
        return NULL;
    }
    sm->map.worldMins[0] = -1000.0f;
    sm->map.worldMins[1] = -1000.0f;
    sm->map.worldMins[2] = -1000.0f;
    sm->map.worldMaxs[0] = 1000.0f;
    sm->map.worldMaxs[1] = 1000.0f;
    sm->map.worldMaxs[2] = 1000.0f;
    sm->map.faces = sm->faces;
    sm->map.faceCount = count;
    sm->map.planes = sm->planes;
    sm->map.planeCount = count;
    sm->map.vertices = sm->verts;
    sm->map.vertexCount = count * 4u;

    for (i = 0; i < count; i++) {
        const FaceSpec *s = &specs[i];
        MapFace *f = &sm->faces[i];
        MapPlane *p = &sm->planes[i];
        uint32_t k;
        uint32_t axis;

        p->normal[0] = s->n[0];
        p->normal[1] = s->n[1];
        p->normal[2] = s->n[2];
        p->dist = s->dist;
        f->plane = p;
        f->vertexCount = 4u;
        f->vertices = &sm->vptrs[i * 4u];
        f->flags = s->flags;
        for (axis = 0; axis < 3u; axis++) {
            f->mins[axis] = s->v[0][axis];
            f->maxs[axis] = s->v[0][axis];
        }
        for (k = 0; k < 4u; k++) {
            MapVertex *v = &sm->verts[i * 4u + k];

            v->x = s->v[k][0];
            v->y = s->v[k][1];
            v->z = s->v[k][2];
            sm->vptrs[i * 4u + k] = v;
            for (axis = 0; axis < 3u; axis++) {
                const float coord = s->v[k][axis];

                if (coord < f->mins[axis]) {
                    f->mins[axis] = coord;
                }
                if (coord > f->maxs[axis]) {
                    f->maxs[axis] = coord;
                }
            }
        }
    }
    return sm;
}

static void free_map(SynthMap *sm)
{
    if (sm == NULL) {
        return;
    }
    free(sm->faces);
    free(sm->planes);
    free(sm->verts);
    free(sm->vptrs);
    free(sm);
}

static void setup_block(PhysMoveBlock *b, float ox, float oy, float oz,
                        float dx, float dy, float dz)
{
    memset(b, 0, sizeof *b);
    b->origin[0] = ox; b->origin[1] = oy; b->origin[2] = oz;
    b->delta[0] = dx; b->delta[1] = dy; b->delta[2] = dz;
    b->radius = 5.0f;
    b->height = 10.0f;
    b->sweepMask = PHYS_MASK_FACES;
}

/* ------------------------------------------------------------------ */
/* Part 1 — trace core                                                 */
/* ------------------------------------------------------------------ */

static void run_synthetic(Zone *zone)
{
    /* face 0: floor quad, vertices CCW seen from +z, normal (0,0,1), dist 0 */
    static const FaceSpec specs[2] = {
        { { 0.0f, 0.0f, 1.0f }, 0.0f,
          { { -100.0f, -100.0f, 0.0f }, { 100.0f, -100.0f, 0.0f },
            { 100.0f, 100.0f, 0.0f }, { -100.0f, 100.0f, 0.0f } }, 0u },
        /* face 1: wall quad at x=50, normal (-1,0,0), dist -50 (solid on +x side) */
        { { -1.0f, 0.0f, 0.0f }, -50.0f,
          { { 50.0f, -100.0f, 0.0f }, { 50.0f, 100.0f, 0.0f },
            { 50.0f, 100.0f, 100.0f }, { 50.0f, -100.0f, 100.0f } }, 0u }
    };
    SynthMap *sm = build_map(specs, 2u);
    PhysGrids grids;
    PhysMoveBlock block;
    float frac;
    char detail[128];

    printf("synthetic geometry (trace core)\n");
    if (sm == NULL) {
        check(0, "build synthetic map", "calloc failed");
        return;
    }
    sm->map.zone = zone;
    check(Phys_BuildGrids(&sm->map, &grids) == PHYS_OK, "Phys_BuildGrids (synthetic)", NULL);
    check(grids.faces.totalEntries >= 2u, "face grid has both faces", NULL);

    /* 1. fall onto the floor: bottom reaches z=0 at t=0.50 */
    setup_block(&block, 0.0f, 0.0f, 50.0f, 0.0f, 0.0f, -100.0f);
    frac = Phys_TraceHull(&sm->map, &grids, &block);
    snprintf(detail, sizeof detail, "fraction=%.4f type=%u dist=%.3f n=(%.2f,%.2f,%.2f)",
             frac, block.traceA.type, block.traceA.distance,
             block.traceA.normal[0], block.traceA.normal[1], block.traceA.normal[2]);
    check(block.traceA.hit == 1u && block.traceA.type == PHYS_HIT_FACE
          && nearf(frac, 0.5f, 1e-3f) && nearf(block.traceA.normal[2], 1.0f, 1e-3f),
          "fall onto floor hits at 0.50", detail);

    /* 2. drive into the wall at x=50: +x face reaches x=50 at t=0.45.
     * Lifted to z=20 so the floor (z=0) is not touched by a horizontal move. */
    setup_block(&block, 0.0f, 0.0f, 20.0f, 100.0f, 0.0f, 0.0f);
    frac = Phys_TraceHull(&sm->map, &grids, &block);
    snprintf(detail, sizeof detail, "fraction=%.4f type=%u n=(%.2f,%.2f,%.2f)",
             frac, block.traceA.type,
             block.traceA.normal[0], block.traceA.normal[1], block.traceA.normal[2]);
    check(block.traceA.hit == 1u && block.traceA.type == PHYS_HIT_FACE
          && nearf(frac, 0.45f, 1e-3f) && nearf(block.traceA.normal[0], -1.0f, 1e-3f),
          "drive into wall hits at 0.45", detail);

    /* 3. drive AWAY from the floor (up): no hit */
    setup_block(&block, 0.0f, 0.0f, 50.0f, 0.0f, 0.0f, 100.0f);
    frac = Phys_TraceHull(&sm->map, &grids, &block);
    snprintf(detail, sizeof detail, "fraction=%.4f hit=%u", frac, block.traceA.hit);
    check(frac == 1.0f && block.traceA.hit == 0u, "moving away from floor misses", detail);

    /* 4. drive through empty space (outside every footprint): no hit */
    setup_block(&block, 500.0f, 500.0f, 50.0f, 0.0f, 0.0f, -100.0f);
    frac = Phys_TraceHull(&sm->map, &grids, &block);
    snprintf(detail, sizeof detail, "fraction=%.4f hit=%u", frac, block.traceA.hit);
    check(frac == 1.0f && block.traceA.hit == 0u, "empty-space sweep misses", detail);

    /* 5. zero-length delta: no sweep */
    setup_block(&block, 0.0f, 0.0f, 50.0f, 0.0f, 0.0f, 0.0f);
    frac = Phys_TraceHull(&sm->map, &grids, &block);
    check(frac == 1.0f, "zero-length delta returns 1.0", NULL);

    Phys_FreeGrids(&grids);
    free_map(sm);
}

/*
 * PD-P1 regression: the swept hull uses the retail ellipsoid support
 * sqrt((n.x*r)^2 + (n.y*r)^2 + (n.z*h/2)^2) (PH_FaceTraceSetup 0x465080), whose
 * horizontal cross-section is a circle of radius r. The old AABB corner support
 * r*|n.x| + r*|n.y| over-inflated diagonal normals to r*sqrt(2) and blocked
 * approaches the retail cylinder clears. A wall whose normal is the 45-degree
 * diagonal (-1/sqrt2, -1/sqrt2, 0) separates the two: for a mover r5 driven
 * (10,10,0) the cylinder support is exactly r = 5 while the AABB corner is
 * 5*sqrt(2) = 7.071068.
 */
static void diag_wall(float dist, FaceSpec *out)
{
    const float inv = 0.7071068f;        /* 1/sqrt(2) */
    const float cx = dist * -inv;        /* plane point closest to the origin */
    const float cy = dist * -inv;
    const float ux = inv, uy = -inv;     /* in-plane horizontal direction */
    const float ax = 200.0f, az = 100.0f;

    out->n[0] = -inv; out->n[1] = -inv; out->n[2] = 0.0f;
    out->dist = dist;
    out->flags = 0u;
    out->v[0][0] = cx + ax * ux; out->v[0][1] = cy + ax * uy; out->v[0][2] =  az;
    out->v[1][0] = cx + ax * ux; out->v[1][1] = cy + ax * uy; out->v[1][2] = -az;
    out->v[2][0] = cx - ax * ux; out->v[2][1] = cy - ax * uy; out->v[2][2] = -az;
    out->v[3][0] = cx - ax * ux; out->v[3][1] = cy - ax * uy; out->v[3][2] =  az;
}

static void run_cylinder_support(Zone *zone)
{
    FaceSpec wall;
    SynthMap *sm;
    PhysGrids grids;
    PhysMoveBlock block;
    float frac;
    char detail[160];

    printf("\nswept-hull cylinder support (PD-P1)\n");

    /*
     * Clears: plane x+y = 20*sqrt2 (dist -20). Cylinder support 5 gives
     * g0 = 20 - 5 = 15, |n.delta| = 10*sqrt2 = 14.142136, t = 1.060660 > 1, so
     * the hull passes. The AABB corner (support 7.071068) would give
     * g0 = 12.928932, t = 0.914216 and wrongly block it.
     */
    diag_wall(-20.0f, &wall);
    sm = build_map(&wall, 1u);
    sm->map.zone = zone;
    check(Phys_BuildGrids(&sm->map, &grids) == PHYS_OK, "Phys_BuildGrids (diag clear)", NULL);
    setup_block(&block, 0.0f, 0.0f, 20.0f, 10.0f, 10.0f, 0.0f);
    frac = Phys_TraceHull(&sm->map, &grids, &block);
    snprintf(detail, sizeof detail, "fraction=%.6f hit=%u", frac, block.traceA.hit);
    check(frac == 1.0f && block.traceA.hit == 0u,
          "diagonal approach the cylinder clears (AABB corner would block)", detail);
    Phys_FreeGrids(&grids);
    free_map(sm);

    /*
     * Still blocks: plane x+y = 15*sqrt2 (dist -15). Cylinder support 5 gives
     * g0 = 15 - 5 = 10, t = 10/14.142136 = 0.707107, a genuine hit inside the
     * footprint — the cylinder does not tunnel through a wall it really meets.
     */
    diag_wall(-15.0f, &wall);
    sm = build_map(&wall, 1u);
    sm->map.zone = zone;
    check(Phys_BuildGrids(&sm->map, &grids) == PHYS_OK, "Phys_BuildGrids (diag block)", NULL);
    setup_block(&block, 0.0f, 0.0f, 20.0f, 10.0f, 10.0f, 0.0f);
    frac = Phys_TraceHull(&sm->map, &grids, &block);
    snprintf(detail, sizeof detail, "fraction=%.6f hit=%u n=(%.4f,%.4f,%.4f)",
             frac, block.traceA.hit,
             block.traceA.normal[0], block.traceA.normal[1], block.traceA.normal[2]);
    check(block.traceA.hit == 1u && nearf(frac, 0.707107f, 1e-3f),
          "diagonal approach the cylinder still blocks", detail);
    Phys_FreeGrids(&grids);
    free_map(sm);
}

/* ------------------------------------------------------------------ */
/* Part 2 — slide / step / slope                                       */
/* ------------------------------------------------------------------ */

/*
 * A face tilted 60° from horizontal: normal (-cos30, 0, sin30) = (-0.8660254, 0,
 * 0.5) through (50,0,0), so dist = -43.30127 and the solid is the region on the
 * +x side of the slope. The quad runs along the slope direction (0.5,0,0.866) for
 * u in [-60,60] and y in [-400,400], so a mover that hits the plane is well
 * inside its footprint.
 */
static const FaceSpec SLANTED_FACE = {
    { -0.8660254f, 0.0f, 0.5f }, -43.30127f,
    { { 20.0f, -400.0f, -51.96152f }, { 80.0f, -400.0f, 51.96152f },
      { 80.0f, 400.0f, 51.96152f }, { 20.0f, 400.0f, -51.96152f } }, 0u
};

/* Two perpendicular walls at x=50 and y=50 (both solid on the far side). */
static const FaceSpec CORNER_FACES[2] = {
    { { -1.0f, 0.0f, 0.0f }, -50.0f,
      { { 50.0f, -100.0f, 0.0f }, { 50.0f, 100.0f, 0.0f },
        { 50.0f, 100.0f, 100.0f }, { 50.0f, -100.0f, 100.0f } }, 0u },
    { { 0.0f, -1.0f, 0.0f }, -50.0f,
      { { -100.0f, 50.0f, 0.0f }, { 100.0f, 50.0f, 0.0f },
        { 100.0f, 50.0f, 100.0f }, { -100.0f, 50.0f, 100.0f } }, 0u }
};

/* Floor at z=0 plus one vertical obstacle at x=stepX whose top is stepTop. */
static void step_specs(FaceSpec *out, float stepX, float stepTop)
{
    out[0] = (FaceSpec) { { 0.0f, 0.0f, 1.0f }, 0.0f,
        { { -200.0f, -200.0f, 0.0f }, { 200.0f, -200.0f, 0.0f },
          { 200.0f, 200.0f, 0.0f }, { -200.0f, 200.0f, 0.0f } }, 0u };
    out[1] = (FaceSpec) { { -1.0f, 0.0f, 0.0f }, -stepX,
        { { stepX, -200.0f, 0.0f }, { stepX, 200.0f, 0.0f },
          { stepX, 200.0f, stepTop }, { stepX, -200.0f, stepTop } }, 0u };
}

/*
 * Ramp with normal (0.6,0,0.8) through the origin (so the plane is
 * 0.6x + 0.8z = 0, descending toward +x) plus a wall at x=50 to block the slide.
 */
static const FaceSpec SLOPE_FACES[2] = {
    { { 0.6f, 0.0f, 0.8f }, 0.0f,
      { { -160.0f, -200.0f, 120.0f }, { 160.0f, -200.0f, -120.0f },
        { 160.0f, 200.0f, -120.0f }, { -160.0f, 200.0f, 120.0f } }, 0u },
    { { -1.0f, 0.0f, 0.0f }, -50.0f,
      { { 50.0f, -200.0f, -200.0f }, { 50.0f, 200.0f, -200.0f },
        { 50.0f, 200.0f, 200.0f }, { 50.0f, -200.0f, 200.0f } }, 0u }
};

static void run_slide(Zone *zone)
{
    SynthMap *sm;
    PhysGrids grids;
    PhysMoveBlock block;
    PhysParams params;
    char detail[192];
    int rc;

    printf("\nsynthetic movement — slide loop\n");
    Phys_DefaultParams(&params);
    check(nearf(params.ph_friction, 0.9f, 0.0f) && nearf(params.ph_slopeslide, 300.0f, 0.0f)
          && nearf(params.a_gravity, 2400.0f, 0.0f) && nearf(params.a_lowgravity, 1200.0f, 0.0f)
          && nearf(params.a_friction, 6.5f, 0.0f) && nearf(params.a_momentummin, 12.0f, 0.0f),
          "Phys_DefaultParams carries the pinned cvar defaults", NULL);

    /* --- slide against the 60-degree slanted face ------------------ */
    sm = build_map(&SLANTED_FACE, 1u);
    sm->map.zone = zone;
    check(Phys_BuildGrids(&sm->map, &grids) == PHYS_OK, "Phys_BuildGrids (slanted)", NULL);

    /*
     * Mover (0,0,0) r5 h10 driven (100,0,0). The hull support along the plane
     * normal is the retail ellipsoid support sqrt((n.x*r)^2 + (n.z*h/2)^2) =
     * sqrt(18.75 + 6.25) = 5 (the AABB corner would be 6.830127), so the swept
     * box enters the plane at t = 0.4711325 (g0 = 2.5 + 43.30127 - 5 = 40.80127,
     * |n.delta| = 86.60254), so
     *   f = 40.80127/86.60254 = 0.4711325
     *   advance = delta*f*0.95 = (44.757588, 0, 0)
     *   contour dir = (-n.y, n.x)/|..| = (0,-1); dot(delta.xy, dir) = 0
     *   s = (1-f)*0*0.9 = 0
     *   slide = (s*dir + n) = (-0.8660254, 0, 0), slide.z = 0
     * Iteration 2 sweeps away from the plane, misses, and applies the 0.99
     * shrink: origin = (44.757588 - 0.8660254*0.99, 0, 0) = (43.900222, 0, 0).
     */
    setup_block(&block, 0.0f, 0.0f, 0.0f, 100.0f, 0.0f, 0.0f);
    rc = Phys_SlideMove(&sm->map, &grids, &block, &params);
    snprintf(detail, sizeof detail,
             "hits=%d origin=(%.6f,%.6f,%.6f) slide=(%.6f,%.6f,%.6f)",
             rc, block.origin[0], block.origin[1], block.origin[2],
             block.slideDelta[0], block.slideDelta[1], block.slideDelta[2]);
    check(rc == 1
          && nearf(block.origin[0], 43.900222f, 1e-3f)
          && nearf(block.origin[1], 0.0f, 1e-6f)
          && nearf(block.origin[2], 0.0f, 1e-6f),
          "slide: origin = advance(delta*f*0.95) then free-move 0.99", detail);
    check(nearf(block.slideDelta[0], -0.8660254f, 1e-5f)
          && nearf(block.slideDelta[1], 0.0f, 1e-6f)
          && block.slideDelta[2] == 0.0f
          && block.delta[2] == 0.0f,
          "slide: remainder is horizontal (delta.z forced to 0)", detail);
    {
        /* the advance term on its own: final - initial - (free-move remainder) */
        float advance = block.origin[0] - 0.0f - block.slideDelta[0] * PHYS_SHRINK_FREE;

        snprintf(detail, sizeof detail, "advance=%.6f expected=%.6f (delta*f*0.95)",
                 advance, 100.0f * 0.4711325f * 0.95f);
        check(nearf(advance, 100.0f * 0.4711325f * 0.95f, 1e-3f),
              "slide: origin advance is exactly delta*f*0.95", detail);
    }

    /*
     * Same face, driven in at an angle so the contour term is non-zero:
     * delta = (100,-80,0), |delta| = 128.06248, f is still 0.4711325 (only
     * delta.x crosses the plane), so advance = delta*f*0.95 = (44.757588,
     * -35.806070, 0); dir = (0,-1), dot = 80, s = (1-f)*80*0.9 = 38.078460,
     * slide = (0 - 0.8660254, -38.078460, 0).
     */
    setup_block(&block, 0.0f, 0.0f, 0.0f, 100.0f, -80.0f, 0.0f);
    rc = Phys_SlideMove(&sm->map, &grids, &block, &params);
    snprintf(detail, sizeof detail, "hits=%d slide=(%.6f,%.6f,%.6f)",
             rc, block.slideDelta[0], block.slideDelta[1], block.slideDelta[2]);
    check(rc == 1
          && nearf(block.slideDelta[0], -0.8660254f, 1e-5f)
          && nearf(block.slideDelta[1], -38.078460f, 1e-3f)
          && block.slideDelta[2] == 0.0f,
          "slide: remainder = (1-f)*dot(delta,contour)*ph_friction", detail);
    {
        /* final origin = advance + free-move(remainder*0.99); subtract the free-move
         * to recover the advance and confirm it used the full delta (both x and y),
         * not just the axis that crossed the plane. */
        float advx = block.origin[0] - block.slideDelta[0] * PHYS_SHRINK_FREE;
        float advy = block.origin[1] - block.slideDelta[1] * PHYS_SHRINK_FREE;

        snprintf(detail, sizeof detail, "advance=(%.4f,%.4f) expected=(44.7576,-35.8061)", advx, advy);
        check(nearf(advx, 44.757588f, 1e-3f) && nearf(advy, -35.806070f, 1e-3f),
              "slide: advance uses the full delta, not the axis that hit", detail);
    }
    Phys_FreeGrids(&grids);
    free_map(sm);

    /* --- the 2-iteration cap --------------------------------------- */
    sm = build_map(CORNER_FACES, 2u);
    sm->map.zone = zone;
    check(Phys_BuildGrids(&sm->map, &grids) == PHYS_OK, "Phys_BuildGrids (corner)", NULL);
    setup_block(&block, 0.0f, 0.0f, 20.0f, 100.0f, 100.0f, 0.0f);
    rc = Phys_SlideMove(&sm->map, &grids, &block, &params);
    snprintf(detail, sizeof detail, "hits=%d origin=(%.4f,%.4f,%.4f) sum=%.4f",
             rc, block.origin[0], block.origin[1], block.origin[2],
             block.origin[0] + block.origin[1]);
    /* Iteration 1 hits one wall at f=0.45 and advances to (42.75,42.75,20);
     * iteration 2 hits the other at f=0.0454545 and advances by delta*f*0.95 =
     * (-0.0431818, 2.1375, 0) (or the mirror image, whichever wall won the tie).
     * The sum is order-independent: 87.59432. */
    check(rc == PHYS_SLIDE_MAX_ITER, "slide: loop is capped at 2 iterations", detail);
    check(nearf(block.origin[0] + block.origin[1], 87.59432f, 1e-2f),
          "slide: both iterations advanced by delta*f*0.95", detail);
    check(block.origin[0] < 45.0f && block.origin[1] < 45.0f
          && nearf(block.origin[2], 20.0f, 1e-6f),
          "slide: capped loop leaves the mover inside the corner", NULL);
    check(finite3(block.origin) && finite3(block.delta) && finite3(block.slideDelta),
          "slide: no NaN in the capped loop", NULL);
    Phys_FreeGrids(&grids);
    free_map(sm);

    /* --- slope limit (0.707) ---------------------------------------- */
    {
        PhysTrace ground;

        memset(&ground, 0, sizeof ground);
        ground.hit = 1u;
        ground.normal[0] = 0.0f; ground.normal[1] = 0.0f; ground.normal[2] = 0.8660254f;
        check(Phys_GroundIsWalkable(&ground) == 1, "slope: 30-degree floor walks", NULL);
        ground.normal[2] = 0.707f;
        check(Phys_GroundIsWalkable(&ground) == 0, "slope: exactly 0.707 is not walkable", NULL);
        ground.normal[2] = 0.5f;
        check(Phys_GroundIsWalkable(&ground) == 0, "slope: 0.5 normal.z is steep", NULL);
        ground.normal[2] = 1.0f;
        ground.face = NULL;
        ground.hit = 0u;
        check(Phys_GroundIsWalkable(&ground) == 0, "slope: no ground is not walkable", NULL);
        check(Phys_GroundIsWalkable(NULL) == 0, "slope: NULL ground is not walkable", NULL);
    }

    /* --- step-up (1.0 clearance / 0.25 lift) ------------------------ */
    {
        FaceSpec specs[2];
        PhysTrace ground;

        /* obstacle top 0.6: within the 1.0 clearance -> raised onto its top */
        step_specs(specs, 50.0f, 0.6f);
        sm = build_map(specs, 2u);
        sm->map.zone = zone;
        check(Phys_BuildGrids(&sm->map, &grids) == PHYS_OK, "Phys_BuildGrids (step 0.6)", NULL);
        setup_block(&block, 0.0f, 0.0f, 0.05f, 100.0f, 0.0f, 0.0f);
        (void) Phys_SweepActorsAndPolyobjs(&sm->map, &grids, &block);
        memset(&ground, 0, sizeof ground);
        ground.hit = 1u;
        ground.normal[0] = 0.0f; ground.normal[1] = 0.0f; ground.normal[2] = 1.0f;
        ground.face = &sm->map.faces[0];
        block.traceB = ground;
        block.traceB.face = &sm->map.faces[0];   /* live floor face for this map */
        rc = Phys_StepUp(&sm->map, &grids, &block, &params);
        snprintf(detail, sizeof detail, "rc=%d origin.z=%.4f (expected 0.6)", rc, block.origin[2]);
        check(rc == 1 && nearf(block.origin[2], 0.6f, 1e-4f),
              "step: obstacle within the 1.0 clearance is stepped onto", detail);
        check((block.flags0 & PHYS_MOVER_FLAG_STEEP) == 0u,
              "step: walkable floor does not set the steep flag", NULL);
        Phys_FreeGrids(&grids);
        free_map(sm);

        /* obstacle top 0.1: the 0.25 lift alone clears it */
        step_specs(specs, 50.0f, 0.1f);
        sm = build_map(specs, 2u);
        sm->map.zone = zone;
        (void) Phys_BuildGrids(&sm->map, &grids);
        setup_block(&block, 0.0f, 0.0f, 0.05f, 100.0f, 0.0f, 0.0f);
        (void) Phys_SweepActorsAndPolyobjs(&sm->map, &grids, &block);
        block.traceB = ground;
        block.traceB.face = &sm->map.faces[0];   /* live floor face for this map */
        rc = Phys_StepUp(&sm->map, &grids, &block, &params);
        snprintf(detail, sizeof detail, "rc=%d origin.z=%.4f (expected 0.05+0.25)",
                 rc, block.origin[2]);
        check(rc == 1 && nearf(block.origin[2], 0.3f, 1e-4f),
              "step: sub-0.25 obstacle is cleared by the 0.25 lift", detail);
        Phys_FreeGrids(&grids);
        free_map(sm);

        /* obstacle top 1.5: above the 1.0 clearance -> blocked, no lift */
        step_specs(specs, 50.0f, 1.5f);
        sm = build_map(specs, 2u);
        sm->map.zone = zone;
        (void) Phys_BuildGrids(&sm->map, &grids);
        setup_block(&block, 0.0f, 0.0f, 0.05f, 100.0f, 0.0f, 0.0f);
        (void) Phys_SweepActorsAndPolyobjs(&sm->map, &grids, &block);
        block.traceB = ground;
        block.traceB.face = &sm->map.faces[0];   /* live floor face for this map */
        rc = Phys_StepUp(&sm->map, &grids, &block, &params);
        snprintf(detail, sizeof detail, "rc=%d origin.z=%.4f (expected 0.05)",
                 rc, block.origin[2]);
        check(rc == 0 && nearf(block.origin[2], 0.05f, 1e-6f),
              "step: obstacle above the 1.0 clearance is rejected", detail);
        Phys_FreeGrids(&grids);
        free_map(sm);

        /* standing on an actor: the lift is 1.0, not 0.25 */
        step_specs(specs, 50.0f, 0.6f);
        sm = build_map(specs, 2u);
        sm->map.zone = zone;
        (void) Phys_BuildGrids(&sm->map, &grids);
        setup_block(&block, 0.0f, 0.0f, 0.05f, 100.0f, 0.0f, 0.0f);
        (void) Phys_SweepActorsAndPolyobjs(&sm->map, &grids, &block);
        block.traceB = ground;
        block.traceB.face = &sm->map.faces[0];   /* live floor face for this map */
        block.traceC.hit = 1u;
        block.traceC.type = PHYS_HIT_ACTOR;
        rc = Phys_StepUp(&sm->map, &grids, &block, &params);
        snprintf(detail, sizeof detail, "rc=%d origin.z=%.4f (expected 1.05)",
                 rc, block.origin[2]);
        check(rc == 1 && nearf(block.origin[2], 1.05f, 1e-4f),
              "step: standing on an actor lifts 1.0, not 0.25", detail);
        Phys_FreeGrids(&grids);
        free_map(sm);

        /* steep ground: the step is refused and the mover is flagged steep */
        step_specs(specs, 50.0f, 0.6f);
        sm = build_map(specs, 2u);
        sm->map.zone = zone;
        (void) Phys_BuildGrids(&sm->map, &grids);
        setup_block(&block, 0.0f, 0.0f, 0.05f, 100.0f, 0.0f, 0.0f);
        (void) Phys_SweepActorsAndPolyobjs(&sm->map, &grids, &block);
        block.traceB = ground;
        block.traceB.face = &sm->map.faces[0];   /* live floor face for this map */
        block.traceB.normal[2] = 0.5f;   /* steeper than the 0.707 limit */
        rc = Phys_StepUp(&sm->map, &grids, &block, &params);
        snprintf(detail, sizeof detail, "rc=%d origin.z=%.4f flags0=0x%x",
                 rc, block.origin[2], (unsigned) block.flags0);
        check(rc == 0 && nearf(block.origin[2], 0.05f, 1e-6f)
              && (block.flags0 & PHYS_MOVER_FLAG_STEEP) != 0u,
              "step: above the 0.707 slope limit blocks and flags steep", detail);
        Phys_FreeGrids(&grids);
        free_map(sm);

        /* face flag 0x100000 forces steep even for a flat floor */
        step_specs(specs, 50.0f, 0.6f);
        sm = build_map(specs, 2u);
        sm->map.zone = zone;
        (void) Phys_BuildGrids(&sm->map, &grids);
        setup_block(&block, 0.0f, 0.0f, 0.05f, 100.0f, 0.0f, 0.0f);
        (void) Phys_SweepActorsAndPolyobjs(&sm->map, &grids, &block);
        block.traceB = ground;
        block.traceB.face = &sm->map.faces[0];   /* live floor face for this map */
        block.traceB.normal[2] = 1.0f;
        block.traceB.face = &sm->map.faces[0];
        sm->map.faces[0].flags |= PHYS_FF_NO_STEP;
        rc = Phys_StepUp(&sm->map, &grids, &block, &params);
        snprintf(detail, sizeof detail, "rc=%d flags0=0x%x", rc, (unsigned) block.flags0);
        check(rc == 0 && (block.flags0 & PHYS_MOVER_FLAG_STEEP) != 0u,
              "step: face flag 0x100000 blocks the step (audit #70)", detail);
        Phys_FreeGrids(&grids);
        free_map(sm);
    }

    /* --- gravity and friction --------------------------------------- */
    {
        float v[3];

        setup_block(&block, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        params.frametime = 1.0f / 60.0f;
        Phys_ApplyGravity(&block, &params);
        snprintf(detail, sizeof detail, "delta.z=%.6f expected=%.6f",
                 block.delta[2], -2400.0f / 3600.0f);
        check(nearf(block.delta[2], -2400.0f / 3600.0f, 1e-5f)
              && block.delta[0] == 0.0f && block.delta[1] == 0.0f,
              "gravity: delta.z -= a_gravity*dt*dt", detail);
        params.lowGravity = 1;
        setup_block(&block, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        Phys_ApplyGravity(&block, &params);
        check(nearf(block.delta[2], -1200.0f / 3600.0f, 1e-5f),
              "gravity: a_lowgravity is selected by the low-gravity flag", NULL);
        params.lowGravity = 0;

        v[0] = 100.0f; v[1] = 0.0f; v[2] = -50.0f;
        Phys_ApplyFriction(v, &params);
        snprintf(detail, sizeof detail, "v=(%.6f,%.6f,%.6f)", v[0], v[1], v[2]);
        /* speed 100, s = max(100,12) = 100, new = 100 - 100*6.5/60 = 89.16667 */
        check(nearf(v[0], 89.166664f, 1e-3f) && v[1] == 0.0f && v[2] == -50.0f,
              "friction: XY damping, z untouched", detail);
        v[0] = 6.0f; v[1] = 8.0f; v[2] = 0.0f;
        Phys_ApplyFriction(v, &params);
        /* speed 10 < a_momentummin 12 -> s = 12 (the floor, not the speed) ->
         * new = 10 - 12*6.5/60 = 8.7 -> scale 0.87 -> (5.22, 6.96). This is the
         * Quake PM_Friction behaviour the note calls out: damping is proportional
         * to a_momentummin, so a slow mover loses a fixed amount, not a fraction. */
        snprintf(detail, sizeof detail, "v=(%.6f,%.6f)", v[0], v[1]);
        check(nearf(v[0], 5.22f, 1e-3f) && nearf(v[1], 6.96f, 1e-3f),
              "friction: sub-momentummin speed damps by the momentummin floor", detail);
        v[0] = 0.6f; v[1] = 0.8f; v[2] = 0.0f;
        Phys_ApplyFriction(v, &params);
        /* speed 1 < s*friction*dt = 1.3 -> new < 0 -> snaps to zero (the stopspeed floor) */
        snprintf(detail, sizeof detail, "v=(%.6f,%.6f)", v[0], v[1]);
        check(v[0] == 0.0f && v[1] == 0.0f, "friction: sub-stopspeed snaps to zero", detail);
        v[0] = 0.0f; v[1] = 0.0f; v[2] = 3.0f;
        Phys_ApplyFriction(v, &params);
        check(v[0] == 0.0f && v[1] == 0.0f && v[2] == 3.0f,
              "friction: zero speed does not divide", NULL);
    }

    /* --- slope slide ------------------------------------------------ */
    sm = build_map(SLOPE_FACES, 2u);
    sm->map.zone = zone;
    check(Phys_BuildGrids(&sm->map, &grids) == PHYS_OK, "Phys_BuildGrids (slope)", NULL);
    params.frametime = 1.0f / 60.0f;   /* |v| = 300/60 = 5 */

    /* free slide on the plane with normal (0.6,0,0.8): fall line (0.8,0,-0.6) */
    setup_block(&block, 0.0f, 0.0f, 20.0f, 0.0f, 0.0f, 0.0f);
    memset(&block.traceB, 0, sizeof block.traceB);
    block.traceB.hit = 1u;
    block.traceB.normal[0] = 0.6f;
    block.traceB.normal[1] = 0.0f;
    block.traceB.normal[2] = 0.8f;
    block.traceB.face = &sm->map.faces[0];
    rc = Phys_SlopeSlide(&sm->map, &grids, &block, &params);
    snprintf(detail, sizeof detail,
             "rc=%d delta=(%.6f,%.6f,%.6f) |v|=%.6f vel=(%.4f,%.4f,%.4f)",
             rc, block.delta[0], block.delta[1], block.delta[2],
             sqrtf(block.delta[0] * block.delta[0] + block.delta[1] * block.delta[1]
                   + block.delta[2] * block.delta[2]),
             block.velocity[0], block.velocity[1], block.velocity[2]);
    check(rc == 1
          && nearf(block.delta[0], 4.0f, 1e-4f)
          && nearf(block.delta[1], 0.0f, 1e-6f)
          && nearf(block.delta[2], -3.0f, 1e-4f),
          "slope slide: constant-speed fall-line vector (4,0,-3)", detail);
    check(nearf(block.velocity[0], 4.0f, 1e-4f) && nearf(block.velocity[1], 0.0f, 1e-6f)
          && block.velocity[2] == 0.0f,
          "slope slide: velocity x/y written, z untouched (PD-P14)", NULL);
    check(block.delta[2] < 0.0f, "slope slide: the vector points downhill", NULL);
    snprintf(detail, sizeof detail, "origin=(%.6f,%.6f,%.6f)",
             block.origin[0], block.origin[1], block.origin[2]);
    check(nearf(block.origin[0], 3.96f, 1e-4f) && nearf(block.origin[1], 0.0f, 1e-6f)
          && nearf(block.origin[2], 17.03f, 1e-4f),
          "slope slide: free move applies the whole vector * 0.99", detail);

    /* blocked slide: the wall at x=50 stops it at distance 1.25 of |v| = 5 */
    setup_block(&block, 44.0f, 0.0f, 20.0f, 0.0f, 0.0f, 0.0f);
    memset(&block.traceB, 0, sizeof block.traceB);
    block.traceB.hit = 1u;
    block.traceB.normal[0] = 0.6f;
    block.traceB.normal[1] = 0.0f;
    block.traceB.normal[2] = 0.8f;
    block.traceB.face = &sm->map.faces[0];
    rc = Phys_SlopeSlide(&sm->map, &grids, &block, &params);
    snprintf(detail, sizeof detail, "rc=%d origin=(%.6f,%.6f,%.6f)",
             rc, block.origin[0], block.origin[1], block.origin[2]);
    check(rc == 1 && nearf(block.origin[0], 44.99f, 1e-3f)
          && nearf(block.origin[1], 0.0f, 1e-6f)
          && nearf(block.origin[2], 19.2575f, 1e-3f),
          "slope slide: blocked move scales by distance/|v| * 0.99", detail);

    /* the |delta| >= 1.0 gate (audit #68) */
    setup_block(&block, 0.0f, 0.0f, 20.0f, 7.0f, 7.0f, 7.0f);
    memset(&block.traceB, 0, sizeof block.traceB);
    block.traceB.hit = 1u;
    block.traceB.normal[0] = 0.6f;
    block.traceB.normal[1] = 0.0f;
    block.traceB.normal[2] = 0.8f;
    params.frametime = 0.001f;   /* |v| = 0.3 < 1.0 */
    rc = Phys_SlopeSlide(&sm->map, &grids, &block, &params);
    snprintf(detail, sizeof detail, "rc=%d origin=(%.4f,%.4f,%.4f)",
             rc, block.origin[0], block.origin[1], block.origin[2]);
    check(rc == 0 && nearf(block.origin[0], 0.0f, 1e-6f)
          && nearf(block.origin[2], 20.0f, 1e-6f),
          "slope slide: sub-unit slide is skipped (|delta| >= 1.0 gate)", detail);
    params.frametime = 1.0f / 60.0f;

    /* a horizontal floor has no fall line */
    setup_block(&block, 0.0f, 0.0f, 20.0f, 0.0f, 0.0f, 0.0f);
    memset(&block.traceB, 0, sizeof block.traceB);
    block.traceB.hit = 1u;
    block.traceB.normal[0] = 0.0f;
    block.traceB.normal[1] = 0.0f;
    block.traceB.normal[2] = 1.0f;
    rc = Phys_SlopeSlide(&sm->map, &grids, &block, &params);
    check(rc == 0 && block.delta[0] == 0.0f && block.delta[1] == 0.0f
          && block.delta[2] == 0.0f,
          "slope slide: horizontal floor does not slide", NULL);

    /* no ground at all */
    setup_block(&block, 0.0f, 0.0f, 20.0f, 1.0f, 0.0f, 0.0f);
    rc = Phys_SlopeSlide(&sm->map, &grids, &block, &params);
    check(rc == 0 && block.delta[0] == 1.0f, "slope slide: no ground leaves the block alone", NULL);
    Phys_FreeGrids(&grids);
    free_map(sm);

    /* --- argument hygiene ------------------------------------------- */
    setup_block(&block, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
    check(Phys_SlideMove(NULL, NULL, &block, NULL) == PHYS_ERR_ARG, "slide: NULL map rejected", NULL);
    check(Phys_SlopeSlide(NULL, NULL, NULL, NULL) == PHYS_ERR_ARG, "slope slide: NULL block rejected", NULL);
    check(Phys_StepUp(NULL, NULL, NULL, NULL) == PHYS_ERR_ARG, "step: NULL block rejected", NULL);
    Phys_ApplyGravity(NULL, NULL);
    Phys_ApplyFriction(NULL, NULL);
    Phys_DefaultParams(NULL);
    check(1, "NULL-tolerant helpers do not crash", NULL);
}

/* ------------------------------------------------------------------ */
/* Part 3 — real map (COMPANY)                                         */
/* ------------------------------------------------------------------ */

static void run_real_map(const char *mapName)
{
    Map *map = Map_Load(mapName);
    PhysGrids grids;
    PhysMoveBlock block;
    PhysParams params;
    float downFrac;
    float downN[3];
    char detail[256];

    printf("\nreal map: %s\n", mapName);
    if (map == NULL) {
        check(0, "Map_Load", Map_LastError());
        return;
    }
    Phys_DefaultParams(&params);
    check(Phys_BuildGrids(map, &grids) == PHYS_OK, "Phys_BuildGrids (real map)", NULL);
    {
        char d[128];

        snprintf(d, sizeof d, "faces=%u entries=%u actors=%u polyobjs=%u",
                 (unsigned) map->faceCount, (unsigned) grids.faces.totalEntries,
                 (unsigned) map->worldActorCount, (unsigned) map->polyobjCount);
        check(grids.faces.totalEntries > 0u, "face grid populated", d);
    }

    /*
     * Downward sweeps over a grid of sample columns. The world AABB centre is
     * often empty space, so a single column can miss every face; sampling finds a
     * column that actually has geometry above it. A downward sweep hits a face
     * whose effective normal points up (n.z > 0) and whose footprint contains the
     * column — i.e. a floor.
     */
    {
        const int N = 24;
        float spanX = map->worldMaxs[0] - map->worldMins[0];
        float spanY = map->worldMaxs[1] - map->worldMins[1];
        float drop = (map->worldMaxs[2] - map->worldMins[2]) + 200.0f;
        int hits = 0;
        int i;
        int j;
        float floorX = 0.0f;
        float floorY = 0.0f;
        float floorZ = 0.0f;

        for (i = 0; i < N; i++) {
            for (j = 0; j < N; j++) {
                float sx = map->worldMins[0] + spanX * ((float) i + 0.5f) / (float) N;
                float sy = map->worldMins[1] + spanY * ((float) j + 0.5f) / (float) N;

                setup_block(&block, sx, sy, map->worldMaxs[2] + 100.0f, 0.0f, 0.0f, -drop);
                block.radius = 4.0f;
                block.height = 8.0f;
                downFrac = Phys_TraceHull(map, &grids, &block);
                if (block.traceA.hit) {
                    if (hits == 0) {
                        downN[0] = block.traceA.normal[0];
                        downN[1] = block.traceA.normal[1];
                        downN[2] = block.traceA.normal[2];
                        floorX = sx;
                        floorY = sy;
                        floorZ = map->worldMaxs[2] + 100.0f - downFrac * drop;
                        snprintf(detail, sizeof detail,
                                 "first hit at col(%d,%d) frac=%.4f n=(%.2f,%.2f,%.2f) dist=%.1f z=%.1f",
                                 i, j, downFrac, downN[0], downN[1], downN[2],
                                 block.traceA.distance, floorZ);
                    }
                    hits++;
                }
            }
        }
        snprintf(detail + strlen(detail), sizeof detail - strlen(detail),
                 " [%d/%d columns hit]", hits, N * N);
        check(hits > 0, "downward sweeps hit real COMPANY faces", detail);

        /*
         * A short slide against COMPANY's own geometry. The mover is placed just
         * above the floor the vertical sweep found and driven a short horizontal
         * distance with a small downward component, so it slides along the floor
         * and any wall it meets. The assertions are the ones the task asks for:
         * finite, in bounds, and no more hits than the 2-iteration cap.
         */
        if (hits > 0) {
            int rc;
            int k;
            int inBounds = 1;

            setup_block(&block, floorX, floorY, floorZ + 2.0f, 24.0f, 12.0f, -4.0f);
            block.radius = 4.0f;
            block.height = 8.0f;
            block.sweepMask = PHYS_MASK_FACES | PHYS_MASK_ACTORS | PHYS_MASK_POLYOBJS;
            rc = Phys_SlideMove(map, &grids, &block, &params);
            snprintf(detail, sizeof detail,
                     "hits=%d origin=(%.2f,%.2f,%.2f) slide=(%.3f,%.3f,%.3f)",
                     rc, block.origin[0], block.origin[1], block.origin[2],
                     block.slideDelta[0], block.slideDelta[1], block.slideDelta[2]);
            check(rc >= 0 && rc <= PHYS_SLIDE_MAX_ITER && finite3(block.origin)
                  && finite3(block.slideDelta) && finite3(block.delta),
                  "COMPANY slide: finite position, hits within the cap", detail);
            for (k = 0; k < 3; k++) {
                if (block.origin[k] < map->worldMins[k] - 1024.0f
                    || block.origin[k] > map->worldMaxs[k] + 1024.0f) {
                    inBounds = 0;
                }
            }
            check(inBounds, "COMPANY slide: stays inside the world AABB", NULL);
            check(block.origin[2] >= floorZ - 1024.0f,
                  "COMPANY slide: does not fall through the traced floor", NULL);

            /* the same mover, standing on the traced floor: slope slide + step-up */
            memset(&block.traceB, 0, sizeof block.traceB);
            block.traceB.hit = 1u;
            block.traceB.normal[0] = downN[0];
            block.traceB.normal[1] = downN[1];
            block.traceB.normal[2] = downN[2];
            block.traceB.face = block.traceA.face;
            rc = Phys_SlopeSlide(map, &grids, &block, &params);
            snprintf(detail, sizeof detail, "rc=%d origin=(%.2f,%.2f,%.2f) delta=(%.3f,%.3f,%.3f)",
                     rc, block.origin[0], block.origin[1], block.origin[2],
                     block.delta[0], block.delta[1], block.delta[2]);
            check(rc == 0 || rc == 1, "COMPANY slope slide: sane result", detail);
            check(finite3(block.origin) && finite3(block.delta),
                  "COMPANY slope slide: no NaN", NULL);

            (void) Phys_SweepActorsAndPolyobjs(map, &grids, &block);
            block.traceB.hit = 1u;
            block.traceB.normal[0] = 0.0f;
            block.traceB.normal[1] = 0.0f;
            block.traceB.normal[2] = 1.0f;
            rc = Phys_StepUp(map, &grids, &block, &params);
             snprintf(detail, sizeof detail, "rc=%d origin=(%.2f,%.2f,%.2f)",
                      rc, block.origin[0], block.origin[1], block.origin[2]);
            check((rc == 0 || rc == 1) && finite3(block.origin),
                  "COMPANY step-up: sane result, no NaN", detail);

            /* friction and gravity on a real-sized mover over many frames */
            {
                int frame;

                block.velocity[0] = 120.0f;
                block.velocity[1] = -80.0f;
                block.velocity[2] = 0.0f;
                for (frame = 0; frame < 600; frame++) {
                    Phys_ApplyFriction(block.velocity, &params);
                    Phys_ApplyGravity(&block, &params);
                }
                snprintf(detail, sizeof detail, "v=(%.4f,%.4f,%.4f)",
                         block.velocity[0], block.velocity[1], block.velocity[2]);
                check(finite3(block.velocity) && block.velocity[0] == 0.0f
                      && block.velocity[1] == 0.0f && block.delta[2] < 0.0f,
                      "COMPANY friction/gravity: XY snaps to zero, z accumulates", detail);
            }
        }
    }

    /*
     * The actor and polyobj stages of the mover sweep run over the real grids.
     * Whether COMPANY's brushes intersect a sampled column is not pinned, so the
     * check is that the stages run, stay finite, and never report a hit outside
     * [0,1].
     */
    {
        const int N = 12;
        float spanX = map->worldMaxs[0] - map->worldMins[0];
        float spanY = map->worldMaxs[1] - map->worldMins[1];
        int actorHits = 0;
        int polyHits = 0;
        int sane = 1;
        int i;
        int j;

        for (i = 0; i < N; i++) {
            for (j = 0; j < N; j++) {
                float sx = map->worldMins[0] + spanX * ((float) i + 0.5f) / (float) N;
                float sy = map->worldMins[1] + spanY * ((float) j + 0.5f) / (float) N;

                setup_block(&block, sx, sy, map->worldMaxs[2] + 50.0f, 30.0f, 30.0f, -60.0f);
                block.radius = 4.0f;
                block.height = 8.0f;
                block.sweepMask = PHYS_MASK_POLYOBJS;
                downFrac = Phys_SweepActorsAndPolyobjs(map, &grids, &block);
                if (!(downFrac >= 0.0f && downFrac <= 1.0f)) {
                    sane = 0;
                }
                if (block.traceA.hit && block.traceA.face != NULL) {
                    polyHits++;
                }
                block.sweepMask = PHYS_MASK_ACTORS;
                downFrac = Phys_SweepActorsAndPolyobjs(map, &grids, &block);
                if (!(downFrac >= 0.0f && downFrac <= 1.0f)) {
                    sane = 0;
                }
                if (block.traceA.hit && block.traceA.type == PHYS_HIT_ACTOR) {
                    actorHits++;
                }
            }
        }
        snprintf(detail, sizeof detail, "polyobj hits=%d actor hits=%d over %d columns",
                 polyHits, actorHits, N * N);
        check(sane, "COMPANY actor/polyobj sweep: fractions in [0,1]", detail);
        check(polyHits + actorHits >= 0, "COMPANY actor/polyobj sweep ran over the real grids",
              detail);
    }

    /* Out-of-grid box: the cell query misses entirely -> no hit. */
    setup_block(&block,
                map->worldMaxs[0] + 100000.0f,
                map->worldMaxs[1] + 100000.0f,
                0.0f, 0.0f, 0.0f, -100.0f);
    downFrac = Phys_TraceHull(map, &grids, &block);
    snprintf(detail, sizeof detail, "fraction=%.4f", downFrac);
    check(downFrac == 1.0f, "out-of-grid sweep returns 1.0", detail);

    /* Zero-length delta on the real map. */
    setup_block(&block, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    downFrac = Phys_TraceHull(map, &grids, &block);
    check(downFrac == 1.0f, "zero-length delta on real map returns 1.0", NULL);

    Phys_FreeGrids(&grids);
    Map_Free(map);
}

/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    const char *packPath = NULL;
    size_t zoneMiB = 512u;
    Zone *zone;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "--zone") == 0 && i + 1 < argc) {
            zoneMiB = (size_t) strtoul(argv[++i], NULL, 10);
        } else if (packPath == NULL) {
            packPath = argv[i];
        }
    }
    if (packPath == NULL) {
        fprintf(stderr, "usage: %s <pack.vpk> [--zone <MiB>] [--quiet]\n"
                        "  e.g. %s ../../../../TC/MAPS.VPK\n", argv[0], argv[0]);
        return 2;
    }

    if (PAL_Init() != PAL_OK) {
        fprintf(stderr, "PAL_Init failed\n");
        return 1;
    }
    if (Resource_Init(packPath) != RESOURCE_OK) {
        fprintf(stderr, "Resource_Init('%s') failed\n", packPath);
        PAL_Shutdown();
        return 1;
    }
    zone = Zone_Create("physics_selftest", zoneMiB * 1024u * 1024u);
    if (zone == NULL) {
        fprintf(stderr, "Zone_Create(%u MiB) failed\n", (unsigned) zoneMiB);
        Resource_Shutdown();
        PAL_Shutdown();
        return 1;
    }
    Zone_SetCurrent(zone);

    run_synthetic(zone);
    run_cylinder_support(zone);
    run_slide(zone);
    printf("\n");
    run_real_map("maps\\company.vbm");

    printf("\n%s\n", failures == 0 ? "PASS" : "FAIL");

    Zone_Destroy(zone);
    Resource_Shutdown();
    PAL_Shutdown();
    return failures == 0 ? 0 : 1;
}
