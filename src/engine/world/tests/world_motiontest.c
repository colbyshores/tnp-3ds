/*
 * world_motiontest.c — mover-motion validation for the runtime tick driver
 * (Phase 3, C11). This is the falsifiable core of the C11 motion slice: it drives
 * World_Tick over entities with velocity and checks that the physics core moves
 * them correctly.
 *
 * It is a SEPARATE harness from world_selftest because mover motion pulls in the
 * physics core (physics.c) and, through Phys_BuildGrids, the zone + map layers and
 * the real PAL — exactly the heavy link set world_selftest deliberately avoids so
 * it stays asset-free. Keeping the motion tests here leaves world_selftest (268)
 * and physics_selftest (65) untouched.
 *
 *   make -f Makefile.world motioncheck                 synthetic only (no pack)
 *   make -f Makefile.world motionreal MAPS=...TC/MAPS.VPK   + real COMPANY map
 *
 * Synthetic checks (no game data):
 *   - a free mover advances by velocity*dt each tick (modulo the pinned 0.99
 *     free-move shrink, physics.h PHYS_SHRINK_FREE);
 *   - a mover driven at a wall advances over ticks, then stops short of the wall,
 *     keeping its velocity (0x461700 never touches x/y speed at a wall: the script
 *     reacts to message 0x0f instead);
 *   - a static entity (zero velocity, no gravity bit) never moves;
 *   - an actor with the gravity bit falls and a floor holds it 0.25 above itself.
 * The mover's details are in world_collide_selftest.c.
 * Real COMPANY check (needs a pack): spawn the real actors, give one velocity,
 * tick, and assert its origin changes, stays finite and stays inside the map AABB.
 *
 * Provenance: original.
 */
#include "world.h"

#include "../entity/entity.h"
#include "../physics/physics.h"
#include "../map/map.h"
#include "../zone/zone.h"
#include "../resource/resource.h"

#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void pre_boost(World *w, Entity *e, int slot)
{
    (void)w; (void)slot;
    Entity_SetVelocity(e, 60.0f, 0.0f, 0.0f);
}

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
/* Synthetic map builder (same shape as physics_selftest.c)            */
/* ------------------------------------------------------------------ */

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
    uint32_t  i;

    if (sm == NULL) {
        return NULL;
    }
    sm->faces  = (MapFace *)   calloc(count, sizeof *sm->faces);
    sm->planes = (MapPlane *)  calloc(count, sizeof *sm->planes);
    sm->verts  = (MapVertex *) calloc((size_t) count * 4u, sizeof *sm->verts);
    sm->vptrs  = (MapVertex **)calloc((size_t) count * 4u, sizeof *sm->vptrs);
    if (sm->faces == NULL || sm->planes == NULL || sm->verts == NULL || sm->vptrs == NULL) {
        free(sm->faces); free(sm->planes); free(sm->verts); free(sm->vptrs); free(sm);
        return NULL;
    }
    sm->map.worldMins[0] = -1000.0f; sm->map.worldMins[1] = -1000.0f; sm->map.worldMins[2] = -1000.0f;
    sm->map.worldMaxs[0] =  1000.0f; sm->map.worldMaxs[1] =  1000.0f; sm->map.worldMaxs[2] =  1000.0f;
    sm->map.faces = sm->faces;   sm->map.faceCount   = count;
    sm->map.planes = sm->planes; sm->map.planeCount  = count;
    sm->map.vertices = sm->verts; sm->map.vertexCount = count * 4u;

    for (i = 0; i < count; i++) {
        const FaceSpec *s = &specs[i];
        MapFace  *f = &sm->faces[i];
        MapPlane *p = &sm->planes[i];
        uint32_t  k, axis;

        p->normal[0] = s->n[0]; p->normal[1] = s->n[1]; p->normal[2] = s->n[2];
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
            const float *at = s->v[3u - k];         /* the file has them clockwise */
            v->x = at[0]; v->y = at[1]; v->z = at[2];
            sm->vptrs[i * 4u + k] = v;
            for (axis = 0; axis < 3u; axis++) {
                const float c = s->v[k][axis];
                if (c < f->mins[axis]) f->mins[axis] = c;
                if (c > f->maxs[axis]) f->maxs[axis] = c;
            }
        }
    }
    return sm;
}

static void free_map(SynthMap *sm)
{
    if (sm == NULL) return;
    free(sm->faces); free(sm->planes); free(sm->verts); free(sm->vptrs); free(sm);
}

/* floor at z=0 (normal +z) + wall at x=50 (normal -x, solid on the +x side). */
static const FaceSpec ROOM_FACES[2] = {
    { { 0.0f, 0.0f, 1.0f }, 0.0f,
      { { -200.0f, -200.0f, 0.0f }, { 200.0f, -200.0f, 0.0f },
        { 200.0f, 200.0f, 0.0f }, { -200.0f, 200.0f, 0.0f } }, 0u },
    { { -1.0f, 0.0f, 0.0f }, -50.0f,
      { { 50.0f, 200.0f, 0.0f }, { 50.0f, -200.0f, 0.0f },
        { 50.0f, -200.0f, 120.0f }, { 50.0f, 200.0f, 120.0f } }, 0u }
};

/* A mover sized like the physics selftest (r5 h10) so the hull is predictable. */
static void set_hull(Entity *e, float radius, float height)
{
    Entity_SetFloat(e, ENTITY_O_RADIUS / 4u, radius);
    Entity_SetFloat(e, ENTITY_O_HEIGHT / 4u, height);
}

/* ------------------------------------------------------------------ */
/* Synthetic motion checks                                             */
/* ------------------------------------------------------------------ */

static void run_motion(Zone *zone)
{
    static const float DT = 1.0f / 60.0f;
    SynthMap   *sm;
    EntityPool  pool;
    World       world;
    int         slot;
    int         i;
    char        detail[192];

    printf("mover motion (synthetic)\n");
    sm = build_map(ROOM_FACES, 2u);
    if (sm == NULL) {
        check(0, "build synthetic room", "calloc failed");
        return;
    }
    sm->map.zone = zone;

    EntityPool_Init(&pool);
    World_Init(&world, &pool, NULL);
    check(World_SetMotion(&world, &sm->map, NULL) == WORLD_OK, "World_SetMotion builds grids", NULL);
    check(World_MotionEnabled(&world) == 1, "motion enabled after SetMotion", NULL);

    /* --- 1. free mover advances by velocity*dt each tick (no gravity/friction) */
    slot = Entity_Spawn(&pool, 0.0f, 0.0f, 20.0f, 0.0f, 0.0f, 0.0f);
    check(slot >= 0, "spawn free mover", NULL);
    set_hull(Entity_At(&pool, slot), 5.0f, 10.0f);
    Entity_SetVelocity(Entity_At(&pool, slot), 60.0f, 0.0f, 0.0f);
    World_SetMotionGravity(&world, 0);
    World_SetMotionFriction(&world, 0);
    for (i = 0; i < 10; i++) {
        (void) World_Tick(&world, DT);
    }
    {
        float o[3];
        Entity_GetOrigin(Entity_At(&pool, slot), o);
        /* each free tick advances delta*0.99 = velocity*dt*PHYS_SHRINK_FREE */
        snprintf(detail, sizeof detail, "x=%.5f expected=%.5f (10*60*dt*0.99)",
                 o[0], 10.0f * 60.0f * DT * PHYS_SHRINK_FREE);
        check(nearf(o[0], 10.0f * 60.0f * DT * PHYS_SHRINK_FREE, 1e-3f)
              && nearf(o[1], 0.0f, 1e-6f) && nearf(o[2], 20.0f, 1e-6f),
              "free mover advances by velocity*dt each tick", detail);
    }
    Entity_Destroy(&pool, slot);

    /* --- 2. mover driven at the wall stops short with velocity killed --------- */
    slot = Entity_Spawn(&pool, 0.0f, 0.0f, 20.0f, 0.0f, 0.0f, 0.0f);
    set_hull(Entity_At(&pool, slot), 5.0f, 10.0f);
    Entity_SetVelocity(Entity_At(&pool, slot), 200.0f, 0.0f, 0.0f);
    for (i = 0; i < 60; i++) {
        (void) World_Tick(&world, DT);
    }
    {
        float o[3], v[3];
        Entity_GetOrigin(Entity_At(&pool, slot), o);
        Entity_GetVelocity(Entity_At(&pool, slot), v);
        snprintf(detail, sizeof detail, "x=%.4f v=(%.4f,%.4f,%.4f)", o[0], v[0], v[1], v[2]);
        check(o[0] > 0.0f && o[0] < 45.0f, "wall mover advanced then stopped short of the wall", detail);
        check(nearf(v[0], 200.0f, 1e-3f) && fabsf(v[1]) < 1e-3f && fabsf(v[2]) < 1e-3f,
              "the wall leaves the velocity alone", detail);
        check(finite3(o) && finite3(v), "wall mover stayed finite", NULL);
    }
    Entity_Destroy(&pool, slot);

    /* --- 3. static entity (zero velocity) never moves ------------------------ */
    slot = Entity_Spawn(&pool, 7.0f, 3.0f, 20.0f, 0.0f, 0.0f, 0.0f);
    set_hull(Entity_At(&pool, slot), 5.0f, 10.0f);
    /* velocity left at the pinned init 0 */
    for (i = 0; i < 5; i++) {
        (void) World_Tick(&world, DT);
    }
    {
        float o[3];
        Entity_GetOrigin(Entity_At(&pool, slot), o);
        snprintf(detail, sizeof detail, "origin=(%.4f,%.4f,%.4f)", o[0], o[1], o[2]);
        check(nearf(o[0], 7.0f, 1e-6f) && nearf(o[1], 3.0f, 1e-6f) && nearf(o[2], 20.0f, 1e-6f),
              "static entity (zero velocity) does not move", detail);
    }
    Entity_Destroy(&pool, slot);

    /* --- 4. gravity makes a mover fall and the floor holds it ----------------- */
    World_SetMotionGravity(&world, 1);
    World_SetMotionFriction(&world, 0);
    slot = Entity_Spawn(&pool, 0.0f, 0.0f, 100.0f, 0.0f, 0.0f, 0.0f);
    set_hull(Entity_At(&pool, slot), 5.0f, 10.0f);
    Entity_OrFlags(Entity_At(&pool, slot), 0x8u);        /* +0x11c bit 3: has gravity */
    for (i = 0; i < 70; i++) {
        (void) World_Tick(&world, DT);
    }
    {
        float o[3], v[3];
        Entity_GetOrigin(Entity_At(&pool, slot), o);
        Entity_GetVelocity(Entity_At(&pool, slot), v);
        snprintf(detail, sizeof detail, "z=%.4f vz=%.4f", o[2], v[2]);
        check(nearf(o[2], 0.25f, 1e-3f), "gravity fell the mover onto the floor", detail);
        check(fabsf(v[2]) < 1e-2f, "floor killed the downward velocity", detail);
        check(finite3(o) && finite3(v), "falling mover stayed finite", NULL);
    }
    Entity_Destroy(&pool, slot);

    /* --- 5. grounded horizontal walk (resting contact must not freeze XY) ---- */
    World_SetMotionGravity(&world, 1);
    World_SetMotionFriction(&world, 0);
    slot = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    set_hull(Entity_At(&pool, slot), 5.0f, 10.0f);
    Entity_OrFlags(Entity_At(&pool, slot), 0x8u);
    Entity_SetVelocity(Entity_At(&pool, slot), 60.0f, 0.0f, 0.0f);
    for (i = 0; i < 10; i++) {
        (void) World_Tick(&world, DT);
    }
    {
        float o[3], v[3];
        Entity_GetOrigin(Entity_At(&pool, slot), o);
        Entity_GetVelocity(Entity_At(&pool, slot), v);
        snprintf(detail, sizeof detail,
                 "x=%.5f expected=%.5f z=%.5f vz=%.5f",
                 o[0], 10.0f * 60.0f * DT * PHYS_SHRINK_FREE, o[2], v[2]);
        check(nearf(o[0], 10.0f * 60.0f * DT * PHYS_SHRINK_FREE, 1e-3f)
              && nearf(o[1], 0.0f, 1e-6f),
              "grounded mover keeps its horizontal walk", detail);
        check(nearf(o[2], 0.25f, 1.0e-3f) && fabsf(v[2]) <= 1.0e-3f,
              "grounded mover rests 0.25 above the floor", detail);
    }
    Entity_Destroy(&pool, slot);

    /* --- 6. pre-motion hook overrides a zero-velocity actor --------------- */
    World_SetMotionGravity(&world, 0);
    World_SetMotionFriction(&world, 0);
    slot = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    set_hull(Entity_At(&pool, slot), 5.0f, 10.0f);
    Entity_SetVelocity(Entity_At(&pool, slot), 0.0f, 0.0f, 0.0f);
    World_SetPreMotion(&world, pre_boost);
    for (i = 0; i < 10; i++) {
        (void) World_Tick(&world, DT);
    }
    {
        float o[3];
        Entity_GetOrigin(Entity_At(&pool, slot), o);
        snprintf(detail, sizeof detail, "x=%.5f", o[0]);
        check(nearf(o[0], 10.0f * 60.0f * DT * PHYS_SHRINK_FREE, 1e-3f),
              "pre-motion hook can drive a zero-velocity mover", detail);
    }
    World_SetPreMotion(&world, NULL);
    Entity_Destroy(&pool, slot);

    World_DisableMotion(&world);
    check(World_MotionEnabled(&world) == 0, "motion disabled after DisableMotion", NULL);

    Phys_FreeGrids(&world.embeddedGrids);
    free_map(sm);
}

/* ------------------------------------------------------------------ */
/* Real COMPANY check (needs a pack)                                   */
/* ------------------------------------------------------------------ */

static void run_real(const char *mapName)
{
    static const float DT = 1.0f / 60.0f;
    static float before[ENTITY_MAX_SLOTS][3];
    Map        *map;
    EntityPool  pool;
    World       world;
    int         slot;
    int         i;
    int         liveSeen = 0;
    int         moved = 0;
    int         allFinite = 1;
    int         allInBounds = 1;
    char        detail[192];

    printf("\nreal map: %s\n", mapName);
    map = Map_Load(mapName);
    if (map == NULL) {
        check(0, "Map_Load", Map_LastError());
        return;
    }
    /* The collision outline: only where corners went, and convex by the loader's measure. */
    {
        uint32_t f, k, reduced = 0, bad = 0;

        for (f = 0; f < map->faceCount; f++) {
            const MapFace *a = &map->faces[f];
            uint8_t        again[255];

            if (a->expandedCount == 0u)
                continue;
            reduced++;
            if (a->expandedIndices == NULL || a->expandedCount - 2u >= a->vertexCount ||
                a->expandedCount < 5u ||
                Map_ConvexOutline(a, again, sizeof again) != a->expandedCount - 2u ||
                memcmp(again, a->expandedIndices, a->expandedCount - 2u) != 0) {
                bad++;
                continue;
            }
            for (k = 0; k < a->expandedCount - 2u; k++)
                if (a->expandedIndices[k] >= a->vertexCount)
                    bad++;
        }
        snprintf(detail, sizeof detail, "%u of %u faces", reduced, map->faceCount);
        check(reduced > 0u && bad == 0u, "the loader stores the reduced collision outlines", detail);
    }

    EntityPool_Init(&pool);
    if (Entity_World_Spawn(&pool, map, NULL) <= 0) {
        check(0, "Entity_World_Spawn spawned entities", NULL);
        Map_Free(map);
        return;
    }
    World_Init(&world, &pool, NULL);
    check(World_SetMotion(&world, map, NULL) == WORLD_OK, "World_SetMotion on real map", NULL);
    /* Horizontal shove only: gravity off so a mover with no floor under it cannot
     * fall out of the world AABB; walls bound the horizontal travel. */
    World_SetMotionGravity(&world, 0);
    World_SetMotionFriction(&world, 1);

    /* Give every live entity a horizontal velocity and record where it started. */
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        Entity *e;
        if (!Entity_IsLive(&pool, slot)) {
            continue;
        }
        e = Entity_At(&pool, slot);
        Entity_GetOrigin(e, before[slot]);
        Entity_SetVelocity(e, 80.0f, 0.0f, 0.0f);
        liveSeen++;
    }
    check(liveSeen > 0, "real map has live entities to move", NULL);

    for (i = 0; i < 5; i++) {
        (void) World_Tick(&world, DT);
    }

    /* At least one mover must have advanced; every mover must stay finite and
     * inside the map world AABB (no NaN, no tunnelling out of the level). */
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        Entity *e;
        float   o[3];
        if (!Entity_IsLive(&pool, slot)) {
            continue;
        }
        e = Entity_At(&pool, slot);
        Entity_GetOrigin(e, o);
        if (!finite3(o)) {
            allFinite = 0;
        }
        if (!(o[0] >= map->worldMins[0] - 1.0f && o[0] <= map->worldMaxs[0] + 1.0f
              && o[1] >= map->worldMins[1] - 1.0f && o[1] <= map->worldMaxs[1] + 1.0f
              && o[2] >= map->worldMins[2] - 1.0f && o[2] <= map->worldMaxs[2] + 1.0f)) {
            allInBounds = 0;
        }
        if (!nearf(o[0], before[slot][0], 1e-3f)
            || !nearf(o[1], before[slot][1], 1e-3f)
            || !nearf(o[2], before[slot][2], 1e-3f)) {
            moved++;
        }
    }
    snprintf(detail, sizeof detail, "live=%d moved=%d", liveSeen, moved);
    check(moved > 0, "real COMPANY movers advanced after being given velocity", detail);
    check(allFinite, "every real mover origin stayed finite (no NaN)", NULL);
    check(allInBounds, "every real mover stayed inside the map world AABB", NULL);

    World_DisableMotion(&world);
    Phys_FreeGrids(&world.embeddedGrids);
    Map_Free(map);
}

int main(int argc, char **argv)
{
    const char *packPath = NULL;
    const char *mapName  = "maps\\company.vbm";
    size_t      zoneMiB  = 512u;
    Zone       *zone;
    int         i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "--zone") == 0 && i + 1 < argc) {
            zoneMiB = (size_t) strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--map") == 0 && i + 1 < argc) {
            mapName = argv[++i];
        } else if (packPath == NULL) {
            packPath = argv[i];
        }
    }

    if (PAL_Init() != PAL_OK) {
        fprintf(stderr, "PAL_Init failed\n");
        return 1;
    }
    zone = Zone_Create("world_motiontest", zoneMiB * 1024u * 1024u);
    if (zone == NULL) {
        fprintf(stderr, "Zone_Create(%u MiB) failed\n", (unsigned) zoneMiB);
        PAL_Shutdown();
        return 1;
    }
    Zone_SetCurrent(zone);

    run_motion(zone);

    if (packPath != NULL) {
        if (Resource_Init(packPath) == RESOURCE_OK) {
            run_real(mapName);
            Resource_Shutdown();
        } else {
            printf("\nreal map skipped: Resource_Init('%s') failed\n", packPath);
        }
    } else {
        printf("\nreal map skipped: no pack argument\n");
    }

    printf("\n%s\n", failures == 0 ? "PASS" : "FAIL");

    Zone_Destroy(zone);
    PAL_Shutdown();
    return failures == 0 ? 0 : 1;
}
