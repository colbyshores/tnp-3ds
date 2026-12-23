/*
 * prims_query_selftest.c — QUERY prims (prims_query.c) over a hand-built level
 * through the real provider (world/world_query.c). No game data needed.
 *
 * Expected values are worked out from the retail bodies, not read back from the port.
 * The door is owned and posed by world/world_effects.c, as in the engine.
 * Build (from src/engine, output somewhere local): compile this file with
 *   -std=c11 -Wall -Wextra -I. -I../pal -Iresource -Izone -Imap -I../asset
 * and link it with every engine object except engine_main.o, ../asset/libasset.a,
 * ../pal/libpal.a, the SDL2 libraries and -lm.
 *
 * Provenance: original.
 */
#include "../prims_internal.h"
#include "../prims_query.h"
#include "../../world/world_effects.h"
#include "../../world/world_query.h"
#include "../../physics/physics.h"
#include "pal.h"
#include "zone.h"

#include <stdio.h>
#include <stdlib.h>

static int g_fail, g_checks;

#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_fail++; \
    printf("  FAIL %s:%d ", __func__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define PI2 6.2831855f

/* ---- level ---------------------------------------------------------- */

#define N_FACES 9
static Map        g_map;
static MapFace    g_faces[N_FACES];
static MapPlane   g_planes[N_FACES];
static MapTexSys  g_texsys[N_FACES];
static MapVertex  g_verts[N_FACES * 4];
static MapVertex *g_vptr[N_FACES * 4];
static MapPolyobj g_poly[1];
static MapWorldActor g_wa[1];
static MapKeyValuePair g_kv[1];
static int32_t    g_kvi[1];
static float      g_pmin[3], g_pmax[3];

static int g_reversed;          /* vertex order: 1 = as map.c loads it, 0 = as retail */

/* An axis-aligned quad at `axis` = at, facing `side`, wound counter-clockwise about
 * its effective normal, or clockwise when g_reversed. With FF_DISAGREE the STORED plane is the opposite one. */
static void quad(int i, int axis, float at, float side, float a0, float a1, float b0,
                 float b1, uint32_t flags)
{
    MapFace *f = &g_faces[i];
    int      u = (axis + 1) % 3, v = (axis + 2) % 3, k, c;
    float    s = (flags & PHYS_FF_DISAGREE) ? -side : side;
    float    uv[4][2] = { { a0, b0 }, { a1, b0 }, { a1, b1 }, { a0, b1 } };

    memset(&g_planes[i], 0, sizeof g_planes[i]);
    g_planes[i].normal[axis] = s;
    g_planes[i].dist = s * at;
    f->plane = &g_planes[i];
    f->texSys = &g_texsys[i];
    f->flags = flags;
    f->vertexCount = 4;
    f->vertices = &g_vptr[i * 4];
    for (k = 0; k < 4; k++) {
        int   src = (side > 0.0f) != (g_reversed != 0) ? k : 3 - k;
        float p[3];

        p[axis] = at;
        p[u] = uv[src][0];
        p[v] = uv[src][1];
        g_verts[i * 4 + k].x = p[0];
        g_verts[i * 4 + k].y = p[1];
        g_verts[i * 4 + k].z = p[2];
        g_vptr[i * 4 + k] = &g_verts[i * 4 + k];
        for (c = 0; c < 3; c++) {
            if (k == 0 || p[c] < f->mins[c]) f->mins[c] = p[c];
            if (k == 0 || p[c] > f->maxs[c]) f->maxs[c] = p[c];
        }
    }
}

#define WALL2_FLAGS (PHYS_FF_DISAGREE | 0x00100000u)

static void build_level(Zone *zone)
{
    int i, c;

    quad(0, 2, 0.0f, 1.0f, -1000, 1000, -1000, 1000, 1u);         /* floor z=0          */
    quad(1, 0, 100.0f, -1.0f, -200, 200, 0, 120, 0x4000u);        /* wall x=100, face -x */
    quad(2, 0, -100.0f, 1.0f, -200, 200, 0, 120, PHYS_FF_NOCLIP); /* ghost wall x=-100   */
    quad(3, 1, 300.0f, -1.0f, 0, 120, -200, 200, WALL2_FLAGS);    /* wall y=300, face -y */
    quad(4, 2, 80.0f, -1.0f, -700, -500, -100, 100, 0u);          /* ceiling z=80        */
    /* a door: box x 0..100, y -304..-296, z 0..100, hinged at (0,-300,0) */
    quad(5, 1, -296.0f, 1.0f, 0, 100, 0, 100, 0u);
    quad(6, 1, -304.0f, -1.0f, 0, 100, 0, 100, 0u);
    quad(7, 0, 100.0f, 1.0f, -304, -296, 0, 100, 0u);
    quad(8, 0, 0.0f, -1.0f, -304, -296, 0, 100, 0u);
    for (c = 0; c < 3; c++) {
        g_pmin[c] = 1e9f;
        g_pmax[c] = -1e9f;
        for (i = 5; i < 9; i++) {
            if (g_faces[i].mins[c] < g_pmin[c]) g_pmin[c] = g_faces[i].mins[c];
            if (g_faces[i].maxs[c] > g_pmax[c]) g_pmax[c] = g_faces[i].maxs[c];
        }
    }
    g_poly[0].startFace = 5;
    g_poly[0].faceCount = 4;
    g_wa[0].polyIndex = 0;
    g_wa[0].origin[1] = -300.0f;
    g_wa[0].kvIndices = g_kvi;

    g_map.zone = zone;
    for (c = 0; c < 3; c++) {
        g_map.worldMins[c] = -1024.0f;
        g_map.worldMaxs[c] = 1023.0f;
    }
    g_map.faceGrid.cols = g_map.faceGrid.rows = 8;
    g_map.faceGrid.originX = g_map.faceGrid.originY = -1024.0f;
    g_map.faces = g_faces;       g_map.faceCount = N_FACES;
    g_map.planes = g_planes;     g_map.planeCount = N_FACES;
    g_map.vertices = g_verts;    g_map.vertexCount = N_FACES * 4;
    g_map.polyobjs = g_poly;     g_map.polyobjCount = 1;
    g_map.worldActors = g_wa;    g_map.worldActorCount = 1;
    g_map.kvpairs = g_kv;        g_map.kvCount = 1;
    g_map.polyobjMins = g_pmin;  g_map.polyobjMaxs = g_pmax;
}

/* ---- world ---------------------------------------------------------- */

static EntityPool g_pool;
static World      g_world;
static PcodeVm    g_vm;

static uint8_t *ent(int s) { return Entity_At(&g_pool, s)->bytes; }

static int spawn(float x, float y, float z, float yaw, float r, float h)
{
    int s = Entity_Spawn(&g_pool, x, y, z, 0.0f, 0.0f, 0.0f);

    primi_setf(ent(s), 0xa4u, yaw);
    primi_setf(ent(s), 0xdcu, r);
    primi_setf(ent(s), 0xe0u, h);
    primi_seti(ent(s), 0x54u, 1);
    primi_seti(ent(s), 0x58u, 1);
    Entity_OrFlags(Entity_At(&g_pool, s), 4u);
    return s;
}

static void place(int s, float x, float y, float z)
{
    Entity_SetOrigin(Entity_At(&g_pool, s), x, y, z);
}

static void install(void)
{
    CHECK(WorldEffects_Install(&g_world, &g_map, &g_pool, NULL) == 0, "effects");
    (void)WorldQuery_Install(&g_world, &g_map, &g_pool);
}

static void reset(void)
{
    WorldEffects_Uninstall();
    EntityPool_Init(&g_pool);
    PcodeVm_Init(&g_vm);
    PcodeVm_SetSelf(&g_vm, Entity_VMSelf(&g_pool, 0), 0);
    memset(g_kv, 0, sizeof g_kv);
    g_wa[0].kvCount = 0;
    install();
}

static int door(void)
{
    int s = spawn(0.0f, -300.0f, 0.0f, 0.0f, 2.0f, 2.0f);

    Entity_SetInt(Entity_At(&g_pool, s), 2u, 0);
    Entity_SetKVIndex(Entity_At(&g_pool, s), 0);
    Entity_OrFlags(Entity_At(&g_pool, s), ENTITY_FLAG_POLYOBJ);
    CHECK(WorldEffects_InitPolyobj(s) == 1, "door claims its brush");
    return s;
}

/* Put the door somewhere and relink its brush, as a world tick does. */
static void pose(int d, float x, float y, float z, float yaw)
{
    place(d, x, y, z);
    primi_setf(ent(d), 0xa4u, yaw);
    WorldEffects_Tick(0.0f);
}

/* ---- calling prims -------------------------------------------------- */

static PcodeValue I(int v)   { PcodeValue x; memset(&x, 0, sizeof x); x.tag = PCV_INT;    x.v.i = v; return x; }
static PcodeValue E_(int v)  { PcodeValue x; memset(&x, 0, sizeof x); x.tag = PCV_ENTITY; x.v.i = v; return x; }
static PcodeValue F(float v) { PcodeValue x; memset(&x, 0, sizeof x); x.tag = PCV_FLOAT;  x.v.f = v; return x; }

/* Calls like the interpreter: results end up on g_vm.stack[0..sp). */
static int call(const char *name, int argc, const PcodeValue *args)
{
    PcodePrim *p = PcodePrims_FindByName(name);
    PcodeValue ret;
    int        rc;

    g_vm.sp = 0;
    g_vm.fault = 0;
    if (p == NULL || p->arity != argc) {
        CHECK(0, "%s missing or wrong arity", name);
        return -1;
    }
    if (p->multifn != NULL)
        return PcodePrim_MultiCall(p, &g_vm, args, argc);
    memset(&ret, 0, sizeof ret);
    rc = PcodePrim_Call(p, &g_vm, args, argc, &ret);
    if (rc == 0)
        (void)PcodeVm_Push(&g_vm, ret);
    return rc;
}
#define CALL(name, ...) do { PcodeValue a_[] = { __VA_ARGS__ }; \
    int rc_ = call(name, (int)(sizeof a_ / sizeof a_[0]), a_); \
    CHECK(rc_ == 0, "%s rc %d", name, rc_); } while (0)

static int   tag(int i) { return g_vm.stack[i].tag; }
static int   vi(int i)  { return g_vm.stack[i].v.i; }
static float vf(int i)  { return g_vm.stack[i].v.f; }
static int   near_(float a, float b, float t) { return fabsf(a - b) <= t; }

static void want_f(const char *what, float w)
{
    CHECK(g_vm.sp == 1 && tag(0) == PCV_FLOAT && near_(vf(0), w, 2e-3f),
          "%s: sp %d tag %d got %g want %g", what, g_vm.sp, tag(0), (double)vf(0), (double)w);
}
static void want_i(const char *what, int t, int w)
{
    CHECK(g_vm.sp == 1 && tag(0) == t && vi(0) == w, "%s: sp %d tag %d got %d want %d",
          what, g_vm.sp, tag(0), vi(0), w);
}
/* entities (tag 5) in push order, then the int count */
static void want_list(const char *what, int n, const int *s)
{
    int i, ok = g_vm.sp == n + 1 && tag(n) == PCV_INT && vi(n) == n;

    for (i = 0; ok && i < n; i++)
        ok = tag(i) == PCV_ENTITY && vi(i) == s[i];
    CHECK(ok, "%s: sp %d first %d count %d", what, g_vm.sp, vi(0), vi(g_vm.sp > 0 ? g_vm.sp - 1 : 0));
}
#define LIST(what, ...) do { int l_[] = { __VA_ARGS__ }; \
    want_list(what, (int)(sizeof l_ / sizeof l_[0]), l_); } while (0)

/* z, y, x, detail, kind */
static void want_verbose(const char *what, float x, float y, float z, int detail, int kind)
{
    CHECK(g_vm.sp == 5 && tag(0) == PCV_FLOAT && tag(1) == PCV_FLOAT && tag(2) == PCV_FLOAT &&
          tag(3) == PCV_INT && tag(4) == PCV_INT && near_(vf(2), x, 0.05f) &&
          near_(vf(1), y, 0.05f) && near_(vf(0), z, 0.05f) && vi(3) == detail && vi(4) == kind,
          "%s: sp %d xyz %g,%g,%g detail %#x kind %d", what, g_vm.sp, (double)vf(2),
          (double)vf(1), (double)vf(0), (unsigned)vi(3), vi(4));
}

/* ---- tests ---------------------------------------------------------- */

static void test_angles(void)
{
    int a, b;

    reset();
    a = spawn(10, 20, 30, 0.0f, 5, 40);
    b = spawn(13, 24, 42, 0.0f, 5, 80);
    CALL("distToActor", E_(a), E_(b));               want_f("dist 3-4-12", 13.0f);
    CALL("distToActorCompare", E_(a), E_(b), F(13)); want_i("dist == range", PCV_INT, 1);
    CALL("distToActorCompare", E_(a), E_(b), I(14)); want_i("closer than int range", PCV_INT, -1);
    CALL("distToActorCompare", E_(a), E_(b), F(12)); want_i("beyond range", PCV_INT, 1);
    CALL("atan", F(1.0f));                           want_f("atan 1", 0.785398f);
    CALL("atan", I(-1));                             want_f("atan int", -0.785398f);
    /* a float index is rounded, not truncated */
    CALL("distToActor", F((float)b - 0.4f), E_(a));  want_f("rounded index", 13.0f);

    place(b, 10, -80, 30);                            /* due -y: heading 3pi/2 */
    CALL("angleToXY", E_(a), F(10), F(-80));         want_f("angleToXY", 0.75f * PI2);
    CALL("angleToXY", E_(a), I(110), I(20));         want_f("angleToXY int args", 0.0f);
    CALL("shortestAngleToActor", E_(a), E_(b));      want_f("near yaw 0 -> -pi/2", -0.25f * PI2);
    primi_setf(ent(a), 0xa4u, 6.0f);
    CALL("shortestAngleToActor", E_(a), E_(b));      want_f("near yaw 6 -> 3pi/2", 0.75f * PI2);
    CALL("shortestAngleToVector", E_(a), F(10), F(-80), F(999)); want_f("vector", 0.75f * PI2);
    primi_setf(ent(a), 0xa4u, 20.0f);
    CALL("shortestAngleToActor", E_(a), E_(b));      want_f("near yaw 20", 0.75f * PI2 + 2 * PI2);
    CALL("shortestAngleToActor", E_(a), E_(a));      want_f("coincident actor wraps 0", 3 * PI2);
    CALL("shortestAngleToVector", E_(a), F(10), F(20), F(0)); want_f("coincident point is 0", 0.0f);

    place(b, 110, 20, 130);                           /* 45 degrees up */
    CALL("pitchToActor", E_(a), E_(b));              want_f("pitch up", 0.125f * PI2);
    CALL("pitchToActor", E_(b), E_(a));              want_f("pitch down wraps", 0.875f * PI2);
    /* 3/4 heights: a +30, b +60 -> dz 130 over 100 */
    CALL("pitchToActorFireOffset", E_(a), E_(b));    want_f("fire up", atanf(1.3f));
    CALL("pitchToActorFireOffset", E_(b), E_(a));    want_f("fire down negative", -atanf(1.3f));
    place(b, 10, 20, 100);
    CALL("pitchToActor", E_(a), E_(b));              want_f("straight up", 0.25f * PI2);
    CALL("pitchToActor", E_(b), E_(a));              want_f("straight down", -0.25f * PI2);
    place(b, 500, 20, 30);
    CALL("pitchToActor", E_(a), E_(b));              want_f("level", 0.0f);
}

static void test_sight(void)
{
    int a, b, c, d;

    reset();
    a = spawn(0, 0, 0, 0, 10, 40);
    b = spawn(80, 0, 0, 0, 10, 40);
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("target itself is clear", PCV_INT, 1);
    c = spawn(40, 0, 0, 0, 10, 40);
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("actor in between", PCV_INT, 0);
    CALL("clearLineOfSightNoActors", E_(a), E_(b));  want_i("ignoring actors", PCV_INT, 1);
    CALL("clearLineOfSightVerbose", E_(a), E_(b));   want_verbose("hits c", 30, 0, 20, c, 1);
    CALL("clearLineOfSightVerbose", E_(b), E_(a));   want_verbose("hits c back", 50, 0, 20, c, 1);
    Entity_AndFlags(Entity_At(&g_pool, c), ~4u);
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("non-solid actor", PCV_INT, 1);
    CALL("clearLineOfSightVerbose", E_(a), E_(b));   want_verbose("hits target", 70, 0, 20, b, 1);
    Entity_AndFlags(Entity_At(&g_pool, b), ~4u);
    CALL("clearLineOfSightVerbose", E_(a), E_(b));   want_verbose("nothing", 0, 0, 0, 0, 0);
    Entity_OrFlags(Entity_At(&g_pool, b), 4u);

    place(b, 180, 0, 0);
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("wall", PCV_INT, 0);
    CALL("clearLineOfSightNoActors", E_(a), E_(b));  want_i("wall, no actors", PCV_INT, 0);
    CALL("clearLineOfSight", E_(b), E_(a));          want_i("wall is one-sided", PCV_INT, 1);
    CALL("clearLineOfSightVerbose", E_(a), E_(b));   want_verbose("wall flags", 100, 0, 20, 0x4000, 2);
    place(b, -180, 0, 0);
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("noclip wall", PCV_INT, 1);

    CALL("clearLineOfSightPosVerbose", E_(a), I(0), I(500), I(20));
    want_verbose("disagree wall", 0, 300, 20, (int)WALL2_FLAGS, 2);
    CALL("clearLineOfSightPosPosVerbose", I(0), I(0), I(130), I(200), I(0), I(130));
    want_verbose("over the wall", 0, 0, 0, 0, 0);
    /* long enough to cross several cells, and off the edge of the grid */
    CALL("clearLineOfSightPosPosVerbose", F(-900), F(-10), F(50), F(5000), F(-10), F(50));
    want_verbose("long ray", 100, -10, 50, 0x4000, 2);
    CALL("clearLineOfSightPosPosVerbose", F(-900), F(10), F(50), F(-900), F(10), F(-50));
    want_verbose("straight down", -900, 10, 0, 1, 2);
    CALL("clearLineOfSightPosPosVerbose", F(-900), F(10), F(-50), F(-900), F(10), F(50));
    want_verbose("floor from below", -900, 10, 0, 1, 2);
    CALL("clearLineOfSightPosPosVerbose", F(-600), F(0), F(200), F(-600), F(0), F(100));
    want_verbose("ceiling from above", 0, 0, 0, 0, 0);
    CALL("clearLineOfSightPosPosVerbose", F(99.5f), F(0), F(50), F(100.2f), F(0), F(50));
    want_verbose("under one unit", 0, 0, 0, 0, 0);
    CALL("clearLineOfSightPosPosVerbose", F(5000), F(0), F(50), F(0), F(0), F(50));
    want_verbose("starts off grid", 0, 0, 0, 0, 0);

    /* PosNoActors starts at the ORIGIN, not the eye: from 130 up the wall is cleared
     * only because the start is the feet. */
    place(a, 0, 0, 130);
    CALL("clearLineOfSightPosNoActors", E_(a), F(200), F(0), F(115));
    want_i("feet start passes over the wall", PCV_INT, 1);
    CALL("clearLineOfSightPosNoActors", E_(a), F(200), F(0), F(95));
    want_i("feet start hits the wall", PCV_INT, 0);

    /* the door: an entity to the traces, and only while its owner is solid */
    d = door();
    place(a, 50, -200, 0);
    place(b, 50, -400, 0);
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("door blocks", PCV_INT, 0);
    CALL("clearLineOfSightNoActors", E_(a), E_(b));  want_i("door blocks w/o actors", PCV_INT, 0);
    CALL("clearLineOfSightVerbose", E_(a), E_(b));   want_verbose("door", 50, -296, 20, d, 1);
    place(b, 50, -300, 0);                            /* b's cylinder pokes through it */
    CALL("clearLineOfSightPosVerbose", E_(a), F(50), F(-400), F(20));
    want_verbose("nearest of actor and door", 50, -290, 20, b, 1);
    place(b, 50, -400, 0);
    pose(d, 0, -300, 200, 0);
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("raised door", PCV_INT, 1);
    pose(d, 0, -300, 0, 0.25f * PI2);                 /* swung open along +y */
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("open door", PCV_INT, 1);
    CALL("clearLineOfSightPosPosVerbose", F(-50), F(-250), F(20), F(50), F(-250), F(20));
    want_verbose("open door edge-on", -4, -250, 20, d, 1);
    /* moved AND turned: leaf now x 396..404, y -500..-400, z 50..150 */
    pose(d, 400, -500, 50, 0.25f * PI2);
    CALL("clearLineOfSightPosPosVerbose", F(-50), F(-250), F(20), F(50), F(-250), F(20));
    want_verbose("gone from the turned place", 0, 0, 0, 0, 0);
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("gone from the first place", PCV_INT, 1);
    CALL("clearLineOfSightPosPosVerbose", F(350), F(-450), F(60), F(450), F(-450), F(60));
    want_verbose("moved and turned door", 396, -450, 60, d, 1);
    CALL("clearLineOfSightPosPosVerbose", F(450), F(-450), F(60), F(350), F(-450), F(60));
    want_verbose("its other side", 404, -450, 60, d, 1);
    CALL("clearLineOfSightPosPosVerbose", F(350), F(-450), F(40), F(450), F(-450), F(40));
    want_verbose("under it", 0, 0, 0, 0, 0);
    CALL("clearLineOfSightPosPosVerbose", F(350), F(-510), F(60), F(450), F(-510), F(60));
    want_verbose("before its hinge", 0, 0, 0, 0, 0);
    CALL("clearLineOfSightPosPosVerbose", F(410), F(-350), F(60), F(410), F(-550), F(60));
    want_verbose("along its face", 0, 0, 0, 0, 0);
    pose(d, 0, -300, 0, 0);
    Entity_AndFlags(Entity_At(&g_pool, d), ~4u);
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("non-solid door", PCV_INT, 1);
    Entity_OrFlags(Entity_At(&g_pool, d), 4u);

    /* An "angle" key is the rest pose, so that yaw leaves the door where it was. */
    memcpy(g_kv[0].key, "angle", 6);
    memcpy(g_kv[0].value, "90", 3);
    g_wa[0].kvCount = 1;
    primi_setf(ent(d), 0xa4u, 0.25f * PI2);
    install();
    CALL("clearLineOfSightVerbose", E_(a), E_(b));   want_verbose("rest angle", 50, -296, 20, d, 1);
    pose(d, 0, -300, 0, 0.5f * PI2);                  /* a quarter past the rest pose */
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("open from a rest angle", PCV_INT, 1);
    CALL("clearLineOfSightPosPosVerbose", F(-50), F(-250), F(20), F(50), F(-250), F(20));
    want_verbose("rest angle plus a quarter", -4, -250, 20, d, 1);
    memcpy(g_kv[0].key, "noclip", 7);
    primi_setf(ent(d), 0xa4u, 0.0f);
    install();
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("noclip door", PCV_INT, 1);
}

/* A wall with an inward corner is as solid as its outline without it (0x46d6a0 makes the
 * edge planes of 0x7d/0x80, which the loader fills): x = 100, corners (y, z) (-200, 0),
 * (200, 0), (-100, 40), (-200, 120). */
static void test_notch(void)
{
    static uint8_t kept[8];
    MapFace       *f = &g_faces[1];
    uint32_t       i, n;
    int            a, b;

    for (i = 0; i < 4u; i++)
        if (f->vertices[i]->y > 0.0f && f->vertices[i]->z > 0.0f) {
            f->vertices[i]->y = -100.0f;
            f->vertices[i]->z = 40.0f;
        }
    n = Map_ConvexOutline(f, kept, sizeof kept);
    CHECK(n == 3u, "the inward corner goes, %u left", (unsigned)n);
    f->expandedIndices = kept;
    f->expandedCount = (uint8_t)(n + 2u);
    reset();
    CALL("clearLineOfSightPosPosVerbose", F(0), F(-100), F(60), F(180), F(-100), F(60));
    want_verbose("in the notch", 100, -100, 60, 0x4000, 2);
    CALL("clearLineOfSightPosPosVerbose", F(0), F(-100), F(100), F(180), F(-100), F(100));
    want_verbose("above the outline", 0, 0, 0, 0, 0);
    a = spawn(0, -100, 60, 0, 1, 2);
    b = spawn(180, -100, 60, 0, 1, 2);
    CALL("clearLineOfMotion", E_(a), E_(b));         want_i("a walk into the notch", PCV_INT, 0);
    /* what stands there is measured against the face itself (0x466c00) */
    CALL("checkPosition", E_(a), F(100), F(-100), F(60)); want_i("standing in it", PCV_INT, 1);
    CALL("checkPosition", E_(a), F(100), F(-100), F(39.5f)); want_i("touching its corner", PCV_INT, 0);
    CALL("checkPosition", E_(a), F(100), F(0), F(5)); want_i("in the wall", PCV_INT, 0);
    f->expandedIndices = NULL;
    f->expandedCount = 0;
}

static void test_position(void)
{
    int a, b, d;

    reset();
    a = spawn(0, 0, 0, 0, 20, 60);
#define AT(what, x, y, z, w) do { CALL("checkPosition", E_(a), F(x), F(y), F(z)); \
        want_i(what, PCV_INT, w); } while (0)
    AT("open, resting on the floor", 0, 0, 0, 1);
    AT("into the floor", 0, 0, -10, 0);
    AT("against the wall", 85, 0, 1, 0);
    AT("just clear of the wall", 79, 0, 1, 1);
    AT("past the wall's end", 85, 225, 1, 1);
    AT("noclip wall", -95, 0, 1, 1);
    AT("over the wall", 85, 0, 130, 1);
    CALL("checkPosition", E_(a), I(85), I(0), I(1)); want_i("int coordinates", PCV_INT, 0);
    CHECK(primi_getf(ent(a), 0x68u) == 0.0f, "checkPosition moved the entity");

    b = spawn(-500, -500, 0, 0, 20, 60);
    AT("overlapping an actor", -480, -500, 1, 0);
    AT("less than one unit of overlap", -460.5f, -500, 1, 1);
    AT("dead centre is allowed", -500, -500, 1, 1);
    AT("standing above", -480, -500, 61, 1);
    primi_seti(ent(b), 0x24u, a);
    AT("own offspring", -480, -500, 1, 1);
    primi_seti(ent(b), 0x24u, 77);
    AT("someone else's", -480, -500, 1, 0);
    primi_seti(ent(a), 0x24u, 77);
    AT("sibling", -480, -500, 1, 1);
    primi_seti(ent(a), 0x24u, b);
    primi_seti(ent(b), 0x24u, -1);
    AT("own spawner", -480, -500, 1, 1);
    primi_seti(ent(a), 0x24u, -1);
    AT("no owners again", -480, -500, 1, 0);
    Entity_OrFlags(Entity_At(&g_pool, a), 0x40u);
    AT("no-clip mover", 85, 0, 1, 1);
    Entity_AndFlags(Entity_At(&g_pool, a), ~0x40u);
    Entity_OrFlags(Entity_At(&g_pool, a), 0x02000000u);
    AT("faces-only mover ignores actors", -480, -500, 1, 1);
    AT("faces-only mover still hits walls", 85, 0, 1, 0);
    Entity_AndFlags(Entity_At(&g_pool, a), ~0x02000000u);

    d = door();
    AT("in the door", 50, -285, 1, 0);
    Entity_AndFlags(Entity_At(&g_pool, d), ~4u);
    AT("a non-solid door still counts here", 50, -285, 1, 0);
    pose(d, 0, -300, 200, 0);
    AT("raised door", 50, -285, 1, 1);
    AT("under the raised door's box", 85, -300, 1, 1);
    pose(d, 400, -500, 0, 0.25f * PI2);
    AT("in the moved, turned door", 385, -450, 1, 0);
    AT("beside it", 375, -450, 1, 1);
    AT("where its unturned leaf would be", 450, -500, 1, 1);
#undef AT
}

static void test_motion(void)
{
    int a, b, c, d;

    reset();
    a = spawn(0, 0, 0, 0, 20, 60);
    b = spawn(70, 0, 0, 0, 5, 60);
    CALL("clearLineOfMotion", E_(a), E_(b));         want_i("reaches the target", PCV_INT, 1);
    c = spawn(35, 24, 0, 0, 10, 60);                  /* misses the eye line, not the hull */
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("sees past c", PCV_INT, 1);
    CALL("clearLineOfMotion", E_(a), E_(b));         want_i("but cannot pass", PCV_INT, 0);
    Entity_AndFlags(Entity_At(&g_pool, c), ~4u);
    CALL("clearLineOfMotion", E_(a), E_(b));         want_i("non-solid c", PCV_INT, 1);
    place(b, 160, 0, 0);
    CALL("clearLineOfMotion", E_(a), E_(b));         want_i("wall", PCV_INT, 0);
    place(a, 0, 210, 0);
    place(b, 160, 210, 0);
    CALL("clearLineOfSight", E_(a), E_(b));          want_i("ray clears the wall end", PCV_INT, 1);
    CALL("clearLineOfMotion", E_(a), E_(b));         want_i("hull clips the wall end", PCV_INT, 0);
    place(a, 0, 0, 0);
    place(b, 160, 0, 125);
    CALL("clearLineOfMotion", E_(a), E_(b));         want_i("lifted over the wall", PCV_INT, 1);

    c = spawn(-300, 0, 25, 0, 10, 20);                /* hovers at 25..45 */
    place(a, -600, 0, 0);
    place(b, -200, 0, 100);
    CALL("clearLineOfMotion", E_(a), E_(b));         want_i("ceiling caps the lift", PCV_INT, 0);
    place(a, -600, 300, 0);
    place(c, -300, 300, 25);
    place(b, -200, 300, 100);
    CALL("clearLineOfMotion", E_(a), E_(b));         want_i("no ceiling, lifted over c", PCV_INT, 1);

    d = door();                                       /* moved to x 396..404, y -500..-400 */
    place(a, 300, -450, 0);
    place(b, 500, -450, 0);
    CALL("clearLineOfMotion", E_(a), E_(b));         want_i("no door there yet", PCV_INT, 1);
    pose(d, 400, -500, 0, 0.25f * PI2);
    CALL("clearLineOfMotion", E_(a), E_(b));         want_i("moved, turned door", PCV_INT, 0);
    pose(d, 400, -500, 200, 0.25f * PI2);
    CALL("clearLineOfMotion", E_(a), E_(b));         want_i("the same raised", PCV_INT, 1);
}

static void test_swing(void)
{
    int d, a;

    reset();
    d = door();
    a = spawn(80, -250, 0, 0, 10, 40);                /* on the +y side of the leaf */
    CALL("swingDirection", E_(d), E_(a));            want_f("+yaw comes toward a", -1.0f);
    place(a, 80, -350, 0);
    CALL("swingDirection", E_(d), E_(a));            want_f("+yaw goes away from a", 1.0f);
    pose(d, 0, -300, 0, 0.5f * PI2);                  /* leaf now points to -x */
    place(a, -80, -350, 0);
    CALL("swingDirection", E_(d), E_(a));            want_f("turned door", -1.0f);
    pose(d, 400, -500, 0, 0.25f * PI2);               /* leaf along +y from (400,-500) */
    place(a, 350, -420, 0);
    CALL("swingDirection", E_(d), E_(a));            want_f("moved door, a on -x", -1.0f);
    place(a, 450, -420, 0);
    CALL("swingDirection", E_(d), E_(a));            want_f("moved door, a on +x", 1.0f);
}

static void test_counts(void)
{
    int s[4], i;

    reset();
    for (i = 0; i < 4; i++)
        s[i] = spawn((float)i * 100.0f, 500, 0, 0, 5, 40);
    primi_seti(ent(s[1]), 0x54u, 2);
    primi_seti(ent(s[2]), 0x58u, 2);
    for (i = 0; i < 4; i++)
        primi_seti(ent(s[i]), 0x1cu, i < 3 ? 7 : 8);
    PcodeVm_SetSelf(&g_vm, Entity_VMSelf(&g_pool, 0), s[0]);
    CALL("countActors", I(3), I(3));                 want_i("all but self", PCV_INT, 3);
    CALL("countActors", I(1), I(3));                 want_i("mask A", PCV_INT, 2);
    CALL("countActors", I(3), I(1));                 want_i("mask B", PCV_INT, 2);
    CALL("countActorsNamed", I(7));                  want_i("named, entity tag", PCV_ENTITY, 2);
    CALL("countActorsInRange", E_(s[0]), I(3), I(3), F(200)); want_i("range inclusive", PCV_INT, 2);
    CALL("countActorsInRange", E_(s[1]), I(3), I(3), F(150)); want_i("around another", PCV_INT, 2);
    Entity_Destroy(&g_pool, s[3]);
    CALL("countActors", I(3), I(3));                 want_i("dead not counted", PCV_INT, 2);
}

/* A tick as the engine has it, seen from here: the actor went somewhere and is linked again. */
static void moved(int s, float x, float y, float z)
{
    place(s, x, y, z);
    WorldEffects_Tick(0.0f);
}

/* Within a cell the actor linked last comes first (0x402980), and a move links again. */
static void test_link_order(void)
{
    int me, a, b, c, d;

    reset();
    me = spawn(-900, 500, 0.25f, 0, 5, 40);
    a = spawn(-890, 520, 0, 0, 5, 40);
    b = spawn(-890, 540, 0, 0, 5, 40);
    c = spawn(-890, 560, 0, 0, 5, 40);
    WorldEffects_Tick(0.0f);
#define NEAR_ME(what, ...) \
    CALL("findVisibleNoActorActorsInRange", E_(me), I(1), I(1), I(0), I(200), I(0), F(PI2), F(PI2)); \
    LIST(what, __VA_ARGS__)
    NEAR_ME("as spawned, last first", c, b, a);
    moved(a, -890, 521, 0);
    NEAR_ME("the one that moved is first", a, c, b);
    moved(c, -890, 561, 0);
    NEAR_ME("then the next", c, a, b);
    CALL("unlinkActor", E_(b));
    CALL("linkActor", E_(b));
    NEAR_ME("linkActor links again", b, c, a);
    CALL("linkActor", E_(a));
    NEAR_ME("but not one that is linked", b, c, a);
    WorldEffects_OnDestroy(a);
    Entity_Destroy(&g_pool, a);
    g_pool.cursor = (uint32_t)a;
    d = spawn(-890, 520, 0, 0, 5, 40);
    CHECK(d == a, "the slot is used again");
    NEAR_ME("a new actor is first at once", d, b, c);
    WorldEffects_Tick(0.0f);
    moved(b, -890, 541, 0);
    NEAR_ME("and has its place from then on", b, d, c);

    /* What happens between two ticks counts in the order it happens, whatever the slots. */
    CALL("moveActor", E_(c), F(-890), F(562), F(0));
    CALL("moveActor", E_(d), F(-890), F(522), F(0));
    CALL("moveActor", E_(b), F(-890), F(542), F(0));
    NEAR_ME("three moved by one script", b, d, c);
    WorldEffects_Tick(0.0f);
    NEAR_ME("the tick leaves that alone", b, d, c);
    CALL("moveActor", E_(c), F(-890), F(562), F(0));
    NEAR_ME("moved to where it was", c, b, d);
    Entity_Destroy(&g_pool, d);
    Entity_Destroy(&g_pool, b);
    g_pool.cursor = (uint32_t)b;
    b = spawn(-890, 542, 0, 0, 5, 40);
    g_pool.cursor = (uint32_t)d;
    d = spawn(-890, 522, 0, 0, 5, 40);
    CHECK(d < b, "slots in the other order");
    WorldEffects_Tick(0.0f);
    NEAR_ME("two spawned in one tick", d, b, c);

    /* Of two actors in the same place a trace hits the first. */
    reset();
    me = spawn(-900, 500, 0.25f, 0, 5, 40);
    a = spawn(-700, 500, 0, 0, 5, 40);
    b = spawn(-700, 500, 0, 0, 5, 40);
    WorldEffects_Tick(0.0f);
    CALL("findVisibleActorsInRange", E_(me), I(1), I(1), I(0), I(400), I(0), F(PI2), F(PI2));
    LIST("sees the one spawned last", b);
    CALL("clearLineOfMotion", E_(me), E_(b));        want_i("walks into it", PCV_INT, 1);
    CALL("clearLineOfMotion", E_(me), E_(a));        want_i("not into the other", PCV_INT, 0);
    moved(a, -700, 501, 0);
    moved(a, -700, 500, 0);
    CALL("findVisibleActorsInRange", E_(me), I(1), I(1), I(0), I(400), I(0), F(PI2), F(PI2));
    LIST("sees the one that moved since", a);
    CALL("clearLineOfMotion", E_(me), E_(a));        want_i("walks into that", PCV_INT, 1);
    CALL("clearLineOfMotion", E_(me), E_(b));        want_i("not into the other", PCV_INT, 0);
}

/* 0x402b80: every script, then every brush, then every other actor. */
static int   g_order_door;
static float g_order_seen;
static void order_probe(World *w, Entity *e, int slot, float dt)
{
    (void)w; (void)e; (void)dt;
    if (slot != g_order_door)
        g_order_seen = primi_getf(ent(g_order_door), 0x70u);
}

static void born(void *user, const Entity *e, int slot)
{
    (void)user; (void)e;
    WorldEffects_OnSpawn(slot);
}

static int linked(int s)
{
    return Entity_HasFlag(Entity_At(&g_pool, s), ENTITY_FLAG_GRID_LINKED);
}

static void test_brush_order(void)
{
    int d, s;

    reset();
    (void)spawn(-500, 0, 0, 0, 5, 40);          /* a lower slot than the brush's */
    g_order_door = d = door();
    g_order_seen = -1.0f;
    g_world.pool = &g_pool;
    g_world.motionFn = order_probe;
    primi_setf(ent(d), 0x7cu, 200.0f);          /* rises at 200 to z 100 */
    primi_setf(ent(d), 0x98u, 0.0f);
    primi_setf(ent(d), 0x9cu, -300.0f);
    primi_setf(ent(d), 0xa0u, 100.0f);
    (void)World_Tick(&g_world, 0.25f);
    CHECK(g_order_seen == 50.0f, "an actor meets the brush where this frame has put it");
    WorldEffects_Tick(0.25f);
    CHECK(primi_getf(ent(d), 0x70u) == 50.0f, "and the brush moves once a frame");
    WorldEffects_Tick(0.25f);
    CHECK(primi_getf(ent(d), 0x70u) == 100.0f, "without World_Tick it moves here");

    /* 0x401370: an actor made in this frame is in the way of a brush that moves in it. */
    g_world.motionFn = NULL;
    reset();
    EntityPool_SetEventCallbacks(&g_pool, born, NULL, NULL);
    d = door();
    primi_setf(ent(d), 0x74u, 200.0f);          /* to the right at 200, the door is 0..100 */
    primi_setf(ent(d), 0x98u, 200.0f);
    primi_setf(ent(d), 0x9cu, -300.0f);
    g_world.map = &g_map;                       /* what a push needs */
    s = spawn(120, -300, 0, 0, 5, 40);
    CHECK(linked(s), "in the grid from the start");
    (void)World_Tick(&g_world, 0.25f);
    CHECK(primi_getf(ent(s), 0x68u) >= 150.0f, "a brush pushes an actor that is new");
    WorldEffects_Tick(0.0f);                    /* a saved game in between */
    WorldEffects_Tick(0.25f);
    CHECK(primi_getf(ent(d), 0x68u) == 50.0f, "one move, whatever comes between the two");

    /* unlinkActor lasts until the actor moves, if only down, and also right after its birth. */
    s = spawn(-890, 520, 50, 0, 5, 40);
    CALL("unlinkActor", E_(s));
    WorldEffects_Tick(0.0f);
    CHECK(!linked(s), "a new one that was taken out stays out");
    primi_setf(ent(s), 0x70u, 40.0f);           /* what world_motion.c does with one that falls */
    Entity_OrFlags(Entity_At(&g_pool, s), ENTITY_FLAG_GRID_LINKED);
    Entity_Linked(&g_pool, s);
    WorldEffects_Tick(0.0f);
    CHECK(linked(s), "until it falls");
    EntityPool_SetEventCallbacks(&g_pool, NULL, NULL, NULL);
    g_world.pool = NULL;
    g_world.map = NULL;
}

static void test_finders(void)
{
    int me, ahead, left, behind, high;

    reset();
    /* 0.25 up: where the retail mover leaves an actor standing on z = 0 */
    me = spawn(-900, 500, 0.25f, 0, 5, 40);
    ahead = spawn(-700, 500, 0, 0, 5, 40);
    left = spawn(-900, 700, 0, 0, 5, 40);
    behind = spawn(-1000, 501, 1, 0, 5, 40);          /* dy, dz > 0: avoids the shortcut */
    high = spawn(-800, 500, 100, 0, 5, 40);           /* 45 degrees up, ahead */

    /* rows of cells first, then columns, then descending slot */
    CALL("findVisibleActorsInRange", E_(me), I(1), I(1), I(0), I(400), I(0), F(PI2), F(PI2));
    LIST("everything, cell order", high, behind, ahead, left);
    CALL("findVisibleActorsInRange", E_(me), I(1), I(1), I(0), I(400), I(2), F(PI2), F(PI2));
    LIST("cap 2", high, behind);
    CALL("findVisibleActorsInRange", E_(me), I(1), I(1), I(150), I(400), I(0), F(PI2), F(PI2));
    LIST("min distance", ahead, left);
    CALL("findVisibleActorsInRange", E_(me), I(1), I(1), I(0), I(400), I(0), F(1.0f), F(1.0f));
    LIST("60 degree cones", ahead);
    /* heading uses the 3-D distance: `high` reads as 45 degrees off, needs hCone > 90 */
    CALL("findVisibleActorsInRange", E_(me), I(1), I(1), I(0), I(400), I(0), F(1.0f), F(PI2));
    LIST("heading quirk", ahead);
    CALL("findVisibleActorsInRange", E_(me), I(1), I(1), I(0), I(400), I(0), F(1.7f), F(PI2));
    LIST("wide enough for high", high, ahead);
    primi_seti(ent(me), 0x24u, ahead);
    CALL("findVisibleActorsInRange", E_(me), I(1), I(1), I(0), I(400), I(0), F(1.0f), F(1.0f));
    want_list("owner skipped", 0, NULL);
    CALL("findVisibleNoActorActorsInRange", E_(me), I(1), I(1), I(0), I(400), I(0), F(1.0f), F(1.0f));
    LIST("owner kept here", ahead);
    primi_seti(ent(me), 0x24u, -1);

    /* AtPitch / InCone: yaw frame and an explicit pitch */
    CALL("findActorsInCone", E_(me), I(1), I(1), I(0), I(400), I(0), F(0.5f), F(0.5f), F(0.0f));
    LIST("level cone", ahead);
    CALL("findActorsInCone", E_(me), I(1), I(1), I(0), I(400), I(0), F(0.5f), F(0.5f), F(0.7854f));
    LIST("45 degree pitch", high);
    primi_setf(ent(me), 0xa4u, 0.25f * PI2);
    CALL("findActorsInCone", E_(me), I(1), I(1), I(0), I(400), I(0), F(0.5f), F(0.5f), F(0.0f));
    LIST("turned left", left);
    primi_setf(ent(me), 0xa4u, 0.0f);

    /* a blocker: InCone does not look, AtPitch does, NoActor looks past actors */
    left = spawn(-800, 500, 0, 0, 10, 60);
    primi_seti(ent(left), 0x54u, 4);
    CALL("findActorsInCone", E_(me), I(1), I(1), I(0), I(400), I(0), F(0.5f), F(0.5f), F(0.0f));
    LIST("cone ignores sight", ahead);
    CALL("findVisibleActorsAtPitch", E_(me), I(1), I(1), I(0), I(400), I(0), F(0.5f), F(0.5f), F(0.0f));
    want_list("at pitch blocked", 0, NULL);
    CALL("findVisibleActorsInRange", E_(me), I(1), I(1), I(0), I(400), I(0), F(0.5f), F(0.5f));
    want_list("in range blocked", 0, NULL);
    CALL("findVisibleNoActorActorsInRange", E_(me), I(1), I(1), I(0), I(400), I(0), F(0.5f), F(0.5f));
    LIST("past the actor", ahead);
    /* that sight line starts at the feet, and floors block upward rays from t = 0 */
    place(me, -900, 500, 0);
    CALL("findVisibleNoActorActorsInRange", E_(me), I(1), I(1), I(0), I(400), I(0), F(0.5f), F(0.5f));
    want_list("feet exactly on the floor", 0, NULL);
    place(me, -900, 500, 0.25f);

    /* the all-deltas-below-0.001 shortcut: behind, below min distance, no cone match */
    place(behind, -1000, 500, 0);
    CALL("findVisibleActorsInRange", E_(me), I(1), I(1), I(300), I(400), I(0), F(0.1f), F(0.1f));
    LIST("shortcut", behind);
    CALL("findActorsInCone", E_(me), I(1), I(1), I(300), I(400), I(0), F(0.1f), F(0.1f), F(0.0f));
    want_list("no shortcut in the cone prims", 0, NULL);
}

static void test_non_thinking(void)
{
    int me, a, b;

    reset();
    me = spawn(-900, 500, 100, 0.0f, 5, 40);
    a = spawn(-1000, 500, 0, 0, 5, 40);               /* behind and below */
    b = spawn(-1000, 500, 0, 0, 5, 40);
    primi_setf(ent(a), 0x64u, -1.0f);
    primi_seti(ent(a), 0xecu, 10);
    primi_setf(ent(b), 0x64u, 5.0f);                  /* still thinking */
    primi_seti(ent(b), 0xecu, 10);
    /* ahead = -100, dz = -100: first angle acos(0.7071) = 45 deg.
     * side = 0: second vector is (0,0,-1): acos(0) = 90, reflected to 270 deg. */
    CALL("findNonThinkingVisible", E_(me), I(-1), I(-1), I(0), I(850), I(-1), F(2), F(2), F(0.75f * PI2));
    LIST("entities below the count", a);
    CALL("findNonThinkingVisible", E_(me), I(-1), I(-1), I(0), I(850), I(-1), F(1.5f), F(2), F(0.75f * PI2));
    want_list("first cone", 0, NULL);
    CALL("findNonThinkingVisible", E_(me), I(-1), I(-1), I(0), I(850), I(-1), F(2), F(2), F(0.25f * PI2));
    want_list("pitch reference", 0, NULL);
    primi_setf(ent(b), 0x64u, -1.0f);
    CALL("findNonThinkingVisible", E_(me), I(-1), I(-1), I(0), I(850), I(1), F(2), F(2), F(0.75f * PI2));
    LIST("cap 1", b);
    primi_seti(ent(b), 0xecu, 0);
    CALL("findNonThinkingVisible", E_(me), I(-1), I(-1), I(0), I(850), I(0), F(2), F(2), F(0.75f * PI2));
    LIST("dead skipped", a);
    /* The count-only core record exists only when the core table registers before this
     * family (PcodePrims_Init runs the families first); its seam must agree then. */
    if (PcodePrims_FindByName("findNonThinkingVisible")->fn != NULL) {
        PcodePrim *p = PcodePrims_FindByName("findNonThinkingVisible");
        PcodeValue ar[9] = { E_(me), I(-1), I(-1), I(0), I(850), I(0), F(2), F(2), F(0.75f * PI2) };
        PcodeValue r;

        CHECK(p->fn(&g_vm, ar, 9, &r) == 0 &&
              r.tag == PCV_INT && r.v.i == 1, "count seam");
    }
}

static void test_edges(void)
{
    PcodeValue bad[2];
    int        a;

    reset();
    a = spawn(3, 4, 0, 0, 5, 0);
    CALL("distToActor", E_(a), E_(-1));              want_f("bad index reads as zeros", 5.0f);
    CALL("distToActor", E_(a), I(100000));           want_f("huge index", 5.0f);
    CALL("clearLineOfSight", E_(-1), E_(9999));      CHECK(g_vm.sp == 1, "bad LOS");
    CALL("checkPosition", E_(-1), F(0), F(0), F(0)); want_i("bad checkPosition", PCV_INT, 1);
    CALL("swingDirection", E_(a), E_(a));            want_f("not a polyobj", -1.0f);
    primi_setf(ent(a), 0xa4u, NAN);
    CALL("shortestAngleToActor", E_(a), E_(0));      CHECK(g_vm.sp == 1, "nan yaw");
    primi_setf(ent(a), 0xa4u, 1e30f);
    CALL("shortestAngleToActor", E_(a), E_(0));      CHECK(g_vm.sp == 1, "huge yaw");
    CALL("clearLineOfSightPosVerbose", E_(a), F(NAN), F(INFINITY), F(0)); CHECK(g_vm.sp == 5, "nan ray");
    CALL("checkPosition", E_(a), F(NAN), F(1e30f), F(0)); CHECK(g_vm.sp == 1, "nan position");
    bad[0] = E_(a);
    CHECK(PcodePrims_FindByName("distToActor")->fn(&g_vm, bad, 1, &bad[1]) != 0, "argc check");

    /* without a level nothing blocks, and one cell holds everything */
    WorldQuery_Uninstall();
    WorldEffects_Uninstall();
    primi_setf(ent(a), 0xa4u, 0.0f);
    (void)spawn(500, 4, 0, 0, 5, 40);
    CALL("clearLineOfSightPosVerbose", E_(a), F(900), F(0), F(-50)); want_verbose("no level", 0, 0, 0, 0, 0);
    CALL("checkPosition", E_(a), F(0), F(0), F(-10));                want_i("no level", PCV_INT, 1);
    CALL("countActorsInRange", E_(a), I(1), I(1), I(600));           want_i("no level", PCV_INT, 1);
}

int main(void)
{
    Zone *zone;

    if (PAL_Init() != PAL_OK || (zone = Zone_Create("prims_query", 16u << 20)) == NULL) {
        printf("setup failed\n");
        return 1;
    }
    Zone_SetCurrent(zone);
    build_level(zone);
    CHECK(Phys_BuildGrids(&g_map, &g_world.embeddedGrids) == PHYS_OK, "grids");
    g_world.grids = &g_world.embeddedGrids;
    PcodePrims_Init();
    PcodePrimsQuery_Init();
    PcodePrimsQuery_Init();                           /* idempotent */

    for (g_reversed = 0; g_reversed < 2; g_reversed++) {
        WorldEffects_Uninstall();
        build_level(zone);
        test_angles();
        test_sight();
        test_position();
        test_motion();
        test_swing();
        if (g_reversed != 0)
            test_notch();
    }
    test_counts();
    test_brush_order();
    test_finders();
    test_link_order();
    test_non_thinking();
    test_edges();

    printf("prims_query_selftest: %d checks, %d failures\n", g_checks, g_fail);
    Zone_Destroy(zone);
    PAL_Shutdown();
    return g_fail != 0;
}
