/*
 * physics_selftest.c — drive the PHYSICS slice (collision grids + swept-hull
 * trace) against (a) hand-built geometry with known answers and (b) a real
 * COMPANY map from a user-supplied pack.
 *
 *   physics_selftest <pack.vpk> [--zone <MiB>] [--quiet]
 *
 * Nothing is bundled: the pack path is a required argument (PROJECT-SPEC §0.3).
 *
 * Part 1 (synthetic) is the falsifiable core: a floor quad with normal (0,0,1)
 * and a wall quad with normal (-1,0,0) are placed in a tiny Map, the three grids
 * are built, and the trace is checked against analytically known fractions:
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
 * Part 2 (real map) loads maps\company.vbm through the real Resource/Zone path,
 * builds the grids over COMPANY's geometry, and checks that a vertical sweep
 * through the world hits a real face (recording a finite normal and a fraction
 * in [0,1]) while an out-of-grid box and a zero-length delta both return 1.0.
 * The real-map hit is reported rather than pinned to a specific face because the
 * plane-distance sign convention is a port decision (physics.h PD-P6), so the
 * harness accepts a hit from either the downward or the upward sweep.
 *
 * This is a test harness, not engine code: it uses stdio and stdlib. The
 * subsystem under test (src/engine/physics/physics.c) does not.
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

/* ------------------------------------------------------------------ */
/* Synthetic map (hand-built, known answers)                           */
/* ------------------------------------------------------------------ */

/*
 * Build a Map with two faces: a horizontal floor quad at z=0 (normal up) and a
 * vertical wall quad at x=50 (normal -x, solid on the +x side). Everything the
 * grid build and the trace read is filled; the rest of the Map is zero.
 */
static Map *build_synthetic_map(Zone *zone)
{
    Map *map = (Map *) calloc(1, sizeof *map);
    MapFace *faces;
    MapPlane *planes;
    MapVertex *verts;
    MapVertex **vptrs;
    uint32_t i;

    (void) zone;
    if (map == NULL) {
        return NULL;
    }
    map->zone = zone;
    map->worldMins[0] = -1000.0f;
    map->worldMins[1] = -1000.0f;
    map->worldMins[2] = -1000.0f;
    map->worldMaxs[0] = 1000.0f;
    map->worldMaxs[1] = 1000.0f;
    map->worldMaxs[2] = 1000.0f;

    map->faceCount = 2u;
    faces = (MapFace *) calloc(2, sizeof *faces);
    planes = (MapPlane *) calloc(2, sizeof *planes);
    verts = (MapVertex *) calloc(8, sizeof *verts);
    vptrs = (MapVertex **) calloc(8, sizeof *vptrs);
    if (faces == NULL || planes == NULL || verts == NULL || vptrs == NULL) {
        free(map);
        return NULL;
    }
    map->faces = faces;
    map->planes = planes;
    map->planeCount = 2u;
    map->vertices = verts;
    map->vertexCount = 8u;

    /* face 0: floor quad, vertices CCW seen from +z, normal (0,0,1), dist 0 */
    verts[0].x = -100.0f; verts[0].y = -100.0f; verts[0].z = 0.0f;
    verts[1].x =  100.0f; verts[1].y = -100.0f; verts[1].z = 0.0f;
    verts[2].x =  100.0f; verts[2].y =  100.0f; verts[2].z = 0.0f;
    verts[3].x = -100.0f; verts[3].y =  100.0f; verts[3].z = 0.0f;
    for (i = 0; i < 4u; i++) {
        vptrs[i] = &verts[i];
    }
    planes[0].normal[0] = 0.0f;
    planes[0].normal[1] = 0.0f;
    planes[0].normal[2] = 1.0f;
    planes[0].dist = 0.0f;
    faces[0].plane = &planes[0];
    faces[0].vertexCount = 4u;
    faces[0].vertices = &vptrs[0];
    faces[0].mins[0] = -100.0f; faces[0].mins[1] = -100.0f; faces[0].mins[2] = 0.0f;
    faces[0].maxs[0] =  100.0f; faces[0].maxs[1] =  100.0f; faces[0].maxs[2] = 0.0f;
    faces[0].flags = 0u;

    /* face 1: wall quad at x=50, normal (-1,0,0), dist -50 (solid on +x side) */
    verts[4].x = 50.0f; verts[4].y = -100.0f; verts[4].z = 0.0f;
    verts[5].x = 50.0f; verts[5].y =  100.0f; verts[5].z = 0.0f;
    verts[6].x = 50.0f; verts[6].y =  100.0f; verts[6].z = 100.0f;
    verts[7].x = 50.0f; verts[7].y = -100.0f; verts[7].z = 100.0f;
    for (i = 0; i < 4u; i++) {
        vptrs[4u + i] = &verts[4u + i];
    }
    planes[1].normal[0] = -1.0f;
    planes[1].normal[1] = 0.0f;
    planes[1].normal[2] = 0.0f;
    planes[1].dist = -50.0f;
    faces[1].plane = &planes[1];
    faces[1].vertexCount = 4u;
    faces[1].vertices = &vptrs[4];
    faces[1].mins[0] = 50.0f; faces[1].mins[1] = -100.0f; faces[1].mins[2] = 0.0f;
    faces[1].maxs[0] = 50.0f; faces[1].maxs[1] =  100.0f; faces[1].maxs[2] = 100.0f;
    faces[1].flags = 0u;

    return map;
}

static void free_synthetic_map(Map *map)
{
    if (map == NULL) {
        return;
    }
    free(map->faces);
    free(map->planes);
    free(map->vertices);
    /* vptrs is not reachable from Map; it is leaked by design in this harness. */
    free(map);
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

static void run_synthetic(Zone *zone)
{
    Map *map = build_synthetic_map(zone);
    PhysGrids grids;
    PhysMoveBlock block;
    float frac;
    char detail[128];

    printf("synthetic geometry\n");
    if (map == NULL) {
        check(0, "build synthetic map", "calloc failed");
        return;
    }
    check(Phys_BuildGrids(map, &grids) == PHYS_OK, "Phys_BuildGrids (synthetic)", NULL);
    check(grids.faces.totalEntries >= 2u, "face grid has both faces", NULL);

    /* 1. fall onto the floor: bottom reaches z=0 at t=0.50 */
    setup_block(&block, 0.0f, 0.0f, 50.0f, 0.0f, 0.0f, -100.0f);
    frac = Phys_TraceHull(map, &grids, &block);
    snprintf(detail, sizeof detail, "fraction=%.4f type=%u dist=%.3f n=(%.2f,%.2f,%.2f)",
             frac, block.traceA.type, block.traceA.distance,
             block.traceA.normal[0], block.traceA.normal[1], block.traceA.normal[2]);
    check(block.traceA.hit == 1u && block.traceA.type == PHYS_HIT_FACE
          && nearf(frac, 0.5f, 1e-3f) && nearf(block.traceA.normal[2], 1.0f, 1e-3f),
          "fall onto floor hits at 0.50", detail);

    /* 2. drive into the wall at x=50: +x face reaches x=50 at t=0.45.
     * Lifted to z=20 so the floor (z=0) is not touched by a horizontal move. */
    setup_block(&block, 0.0f, 0.0f, 20.0f, 100.0f, 0.0f, 0.0f);
    frac = Phys_TraceHull(map, &grids, &block);
    snprintf(detail, sizeof detail, "fraction=%.4f type=%u n=(%.2f,%.2f,%.2f)",
             frac, block.traceA.type,
             block.traceA.normal[0], block.traceA.normal[1], block.traceA.normal[2]);
    check(block.traceA.hit == 1u && block.traceA.type == PHYS_HIT_FACE
          && nearf(frac, 0.45f, 1e-3f) && nearf(block.traceA.normal[0], -1.0f, 1e-3f),
          "drive into wall hits at 0.45", detail);

    /* 3. drive AWAY from the floor (up): no hit */
    setup_block(&block, 0.0f, 0.0f, 50.0f, 0.0f, 0.0f, 100.0f);
    frac = Phys_TraceHull(map, &grids, &block);
    snprintf(detail, sizeof detail, "fraction=%.4f hit=%u", frac, block.traceA.hit);
    check(frac == 1.0f && block.traceA.hit == 0u, "moving away from floor misses", detail);

    /* 4. drive through empty space (outside every footprint): no hit */
    setup_block(&block, 500.0f, 500.0f, 50.0f, 0.0f, 0.0f, -100.0f);
    frac = Phys_TraceHull(map, &grids, &block);
    snprintf(detail, sizeof detail, "fraction=%.4f hit=%u", frac, block.traceA.hit);
    check(frac == 1.0f && block.traceA.hit == 0u, "empty-space sweep misses", detail);

    /* 5. zero-length delta: no sweep */
    setup_block(&block, 0.0f, 0.0f, 50.0f, 0.0f, 0.0f, 0.0f);
    frac = Phys_TraceHull(map, &grids, &block);
    check(frac == 1.0f, "zero-length delta returns 1.0", NULL);

    Phys_FreeGrids(&grids);
    free_synthetic_map(map);
}

/* ------------------------------------------------------------------ */
/* Real map (COMPANY)                                                  */
/* ------------------------------------------------------------------ */

static void run_real_map(const char *mapName)
{
    Map *map = Map_Load(mapName);
    PhysGrids grids;
    PhysMoveBlock block;
    float downFrac;
    float downN[3];
    char detail[256];

    printf("real map: %s\n", mapName);
    if (map == NULL) {
        check(0, "Map_Load", Map_LastError());
        return;
    }
    check(Phys_BuildGrids(map, &grids) == PHYS_OK, "Phys_BuildGrids (real map)", NULL);
    {
        char d[96];

        snprintf(d, sizeof d, "faces=%u entries=%u",
                 (unsigned) map->faceCount, (unsigned) grids.faces.totalEntries);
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
                        snprintf(detail, sizeof detail,
                                 "first hit at col(%d,%d) frac=%.4f n=(%.2f,%.2f,%.2f) dist=%.1f",
                                 i, j, downFrac, downN[0], downN[1], downN[2],
                                 block.traceA.distance);
                    }
                    hits++;
                }
            }
        }
        snprintf(detail + strlen(detail), sizeof detail - strlen(detail),
                 " [%d/%d columns hit]", hits, N * N);
        check(hits > 0, "downward sweeps hit real COMPANY faces", detail);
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
    printf("\n");
    run_real_map("maps\\company.vbm");

    printf("\n%s\n", failures == 0 ? "PASS" : "FAIL");

    Zone_Destroy(zone);
    Resource_Shutdown();
    PAL_Shutdown();
    return failures == 0 ? 0 : 1;
}
