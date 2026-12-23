/*
 * prims_motion_selftest.c — MOTION/WORLD prims (prims_motion.c) driven through the real
 * registry, with the engine provider (world/world_effects.c) behind them. Asset-free:
 * a hand-built map (one 64-unit brush, two walls, two BSP nodes), a five-frame sequence
 * table and a five-entry string table. Real code under test besides the two files:
 * entity.c, physics.c, zone.c, particle.c, object.c, prims.c, vm.c, render/world/world.c.
 *
 * Provenance: original.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define World_Stats Ren_World_Stats
#include "render/world/world.h"
#undef World_Stats
#include "entity/entity.h"
#include "map/map.h"
#include "pal.h"
#include "pcode/object.h"
#include "pcode/prims.h"
#include "pcode/prims_motion.h"
#include "physics/physics.h"
#include "render/particle.h"
#include "seq/seq.h"
#include "world/world.h"
#include "world/world_effects.h"
#include "zone/zone.h"

static int checks, failures;
#define CHECK(c, m) do { checks++; if (!(c)) { failures++; \
    printf("  FAIL %s (line %d)\n", m, __LINE__); } } while (0)
#define NEAR(a, b) (fabsf((float)(a) - (float)(b)) < 1e-3f)

/* ---- stubs -------------------------------------------------------------- */

static char last_log[256];
void PAL_Log(const char *m) { (void)snprintf(last_log, sizeof last_log, "%s", m); }
void PAL_FatalError(const char *m) { printf("  PAL_FatalError: %s\n", m); exit(2); }
void *PAL_Mem_Alloc(size_t n) { return calloc(1, n); }
void  PAL_Mem_Free(void *p) { free(p); }

static float clock_now;
float World_Time(const World *w) { (void)w; return clock_now; }
static struct { int slot, type; float p[4]; } msgs[64];
static int msg_count;
int World_PostMessage(World *w, int slot, int type, float a, float b, float c, float d)
{
    (void)w;
    if (msg_count < 64) {
        msgs[msg_count].slot = slot; msgs[msg_count].type = type;
        msgs[msg_count].p[0] = a; msgs[msg_count].p[1] = b;
        msgs[msg_count].p[2] = c; msgs[msg_count].p[3] = d;
    }
    msg_count++;
    return 1;
}
void World_ClearMessages(World *w, int slot) { (void)w; (void)slot; }

static int keyeq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if ((*a | 32) != (*b | 32)) return 0;
    return *a == *b;
}
const MapKeyValuePair *Map_FindKey(const Map *m, uint32_t wa, const char *key)
{
    int i;
    if (wa >= m->worldActorCount) return NULL;
    for (i = 0; i < m->worldActors[wa].kvCount; i++)
        if (keyeq(m->kvpairs[m->worldActors[wa].kvIndices[i]].key, key))
            return &m->kvpairs[m->worldActors[wa].kvIndices[i]];
    return NULL;
}

/* State 1: frames 1->2->3, ends. State 2: frames 4->5->4 (ring). */
static const SeqFrame frames[6] = {
    { 0, 0, -1, -1, 0.0f,  0x00, 0 },
    { 0, 0, -1,  2, 0.5f,  0x00, 0 },
    { 0, 1, 33,  3, 0.25f, 0x01, 0 },   /* sound 33, sets flag 0x200 */
    { 0, 2, -1, -1, 1.0f,  0x0a, 9 },   /* event 9 -> 9; clears 0x200, sets 0x400000 */
    { 0, 3, -1,  5, 0.1f,  0x00, 1 },   /* event 1 -> 72 */
    { 0, 4, -1,  4, 0.3f,  0x00, 0 },
};
static const int starts[3] = { 0, 1, 4 };
int Seq_IsLoaded(void)  { return 1; }
int Seq_AnimCount(void) { return 3; }
int Seq_FrameCount(void) { return 6; }
int Seq_FrameAt(int i, SeqFrame *o)
{ if (i < 0 || i > 5 || !o) return 0; *o = frames[i]; return 1; }
int Seq_StartFrameForState(int s, int *o)
{ *o = -1; if (s < 0 || s > 2) return 0; *o = starts[s]; return 1; }

/* ---- fixture ------------------------------------------------------------ */

#define WALLS 2
#define FACES (WALLS + 12)     /* the door, and a crate for test_cells */
static Map             map;
static MapFace         face[FACES];
static MapPlane        plane[FACES + 2];
static MapVertex       vert[FACES * 4];
static MapVertex      *vptr[FACES * 4];
static MapTexSys       ts[FACES];
static MapTexture      tex[2];
static char            texNames[2 * 32];
static MapKeyValuePair kv[8];
static int32_t         kvi[8];
static MapWorldActor   wa[4];
static MapPolyobj      po[2];
static MapBspNode      node[2];
static float           pmin[6], pmax[6];
static EntityPool      pool;
static World           world;
static PcodeObject     object;
static PcodeVm         vm;
static Ren_ParticlePool particles;

/* The surface coordinate of a corner, as Proj_Face forms it: relative to the surface origin. */
static float surface_at(const MapFace *f, int corner, int axis)
{
    const MapVertex *v = f->vertices[corner];
    const float     *t = &f->texSys->uv[axis * 3];

    return (v->x - f->uv[2]) * t[0] + (v->y - f->uv[3]) * t[1] + (v->z - f->f50) * t[2];
}

/* What a baked surface depends on, before and after the brush moved. */
static float glue0[8];
static int texture_glued(const MapFace *f)
{
    int i, ok = f->uv[0] == 5.0f && f->uv[1] == 7.0f;

    for (i = 0; i < 8; i++)
        ok = ok && fabsf(surface_at(f, i / 2, i & 1) - glue0[i]) < 0.01f;
    return ok;
}

static const float ORG[3] = { 100.0f, 50.0f, 0.0f };
static const float CRATE[3] = { 700.0f, 700.0f, 0.0f };

static void quad(int fi, int axis, float at, float sign, const float c[3], float half)
{
    static const float uv[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    MapFace *f = &face[fi];
    int      i, k, a = (axis + 1) % 3, b = (axis + 2) % 3;

    f->vertices = &vptr[fi * 4];
    f->vertexCount = 4;
    f->plane = &plane[fi];
    f->texSys = &ts[fi];
    plane[fi].normal[axis] = sign;
    plane[fi].dist = sign * at;
    ts[fi].uv[a] = 1.0f;             /* S along a, T along b */
    ts[fi].uv[3 + b] = 1.0f;
    f->uv[0] = 5.0f; f->uv[1] = 7.0f;
    f->uv[2] = c[0]; f->uv[3] = c[1]; f->f50 = c[2];
    f->textureId = 0;
    for (i = 0; i < 4; i++) {
        float v[3];
        v[axis] = at;
        k = sign > 0.0f ? 3 - i : i;                /* disk order: clockwise from outside */
        v[a] = c[a] + uv[k][0] * half;
        v[b] = c[b] + uv[k][1] * half;
        vert[fi * 4 + i].x = v[0]; vert[fi * 4 + i].y = v[1]; vert[fi * 4 + i].z = v[2];
        vptr[fi * 4 + i] = &vert[fi * 4 + i];
        for (k = 0; k < 3; k++) {
            if (i == 0 || v[k] < f->mins[k]) f->mins[k] = v[k];
            if (i == 0 || v[k] > f->maxs[k]) f->maxs[k] = v[k];
        }
    }
}

static void set_kv(int i, const char *k, const char *v)
{ (void)snprintf(kv[i].key, 32, "%s", k); (void)snprintf(kv[i].value, 32, "%s", v); kvi[i] = i; }

static void build(Zone *zone, int slots[4])
{
    static const char *const strings[5] = { "zero", "nothere", "switch02", "a", "b" };
    static char     blob[128];
    static uint32_t offs[5];
    const float     wall[3] = { 0.0f, 50.0f, 0.0f };
    size_t          at = 0;
    int             i, k;

    quad(0, 0, 200.0f, -1.0f, wall, 512.0f);
    quad(1, 0, 400.0f, -1.0f, wall, 512.0f);
    for (i = 0; i < 6; i++) {
        float sign = (i & 1) ? 1.0f : -1.0f, c[3] = { ORG[0], ORG[1], ORG[2] + 32.0f };
        quad(WALLS + i, i / 2, c[i / 2] + sign * 32.0f, sign, c, 32.0f);
        c[0] = CRATE[0]; c[1] = CRATE[1];
        quad(WALLS + 6 + i, i / 2, c[i / 2] + sign * 32.0f, sign, c, 32.0f);
    }
    pmin[3] = pmin[4] = 668; pmin[5] = 0; pmax[3] = pmax[4] = 732; pmax[5] = 64;
    pmin[0] = 68; pmin[1] = 18; pmin[2] = 0; pmax[0] = 132; pmax[1] = 82; pmax[2] = 64;
    plane[FACES].normal[0] = 1.0f;     plane[FACES].dist = 200.0f;
    plane[FACES + 1].normal[0] = 1.0f; plane[FACES + 1].dist = 400.0f;
    node[0].planeNum = FACES;     node[0].childFront = 1;  node[0].childBack = -1;
    node[0].countC = 0;           node[0].countD = 1;
    node[1].planeNum = FACES + 1; node[1].childFront = -1; node[1].childBack = -1;
    node[1].countC = 1;           node[1].countD = 1;
    (void)snprintf(&texNames[0], 32, "OLD");
    (void)snprintf(&texNames[32], 32, "SWITCH02");

    set_kv(0, "name", "door");   set_kv(1, "NewTexture", "switch02");
    set_kv(2, "target", "LAMP"); set_kv(3, "bad", "nobody");
    set_kv(4, "name", "other");  set_kv(5, "name", "lamp");
    wa[0].polyIndex = 0; memcpy(wa[0].origin, ORG, sizeof ORG); wa[0].kvIndices = &kvi[0]; wa[0].kvCount = 2;
    wa[1].polyIndex = -1; wa[1].kvIndices = &kvi[2]; wa[1].kvCount = 3;
    wa[2].polyIndex = -1; wa[2].kvIndices = &kvi[5]; wa[2].kvCount = 1;
    wa[3].polyIndex = 1; memcpy(wa[3].origin, CRATE, sizeof CRATE);
    po[0].startFace = WALLS; po[0].faceCount = 6;
    po[1].startFace = WALLS + 6; po[1].faceCount = 6;

    map.zone = zone;
    map.textureCount = 2; map.textures = tex; map.textureNames = texNames;
    map.kvCount = 6; map.kvpairs = kv;
    map.vertexCount = FACES * 4; map.vertices = vert;
    map.planeCount = FACES + 2; map.planes = plane;
    map.faceCount = FACES; map.faces = face;
    map.bspCount = 2; map.bspNodes = node;
    map.worldActorCount = 4; map.worldActors = wa;
    map.polyobjCount = 2; map.polyobjs = po; map.polyobjMins = pmin; map.polyobjMaxs = pmax;
    map.worldMins[0] = -512; map.worldMins[1] = -512; map.worldMins[2] = -512;
    map.worldMaxs[0] = 1024; map.worldMaxs[1] = 1024; map.worldMaxs[2] = 512;
    map.faceGrid.cols = 6; map.faceGrid.rows = 6;
    map.faceGrid.originX = -512; map.faceGrid.originY = -512;

    for (i = 0; i < 5; i++) {
        size_t n = strlen(strings[i]) + 1u;
        memcpy(blob + at, strings[i], n);
        offs[i] = (uint32_t)at;
        at += n;
    }
    object.blob = (const uint8_t *)blob;
    object.stringCount = 5;
    object.stringOffsets = offs;

    EntityPool_Init(&pool);
    for (i = 0; i < 4; i++) {
        slots[i] = (i == 0) ? Entity_Spawn(&pool, ORG[0], ORG[1], ORG[2], 0, 0, 0)
                            : Entity_Spawn(&pool, (float)(i * 10), -300.0f, 5.0f, 0, 0, 0);
        Entity_SetKVIndex(Entity_At(&pool, slots[i]), (i < 3) ? i : -1);
    }
    Entity_SetInt(Entity_At(&pool, slots[0]), 2u, 0);
    Entity_OrFlags(Entity_At(&pool, slots[0]), ENTITY_FLAG_POLYOBJ);
    world.pool = &pool;
    world.object = &object;
    k = (int)Phys_BuildGrids(&map, &world.embeddedGrids);
    CHECK(k == PHYS_OK, "grids build");
    world.grids = &world.embeddedGrids;
    PcodeVm_Init(&vm);
    PcodeVm_SetSelf(&vm, Entity_VMSelf(&pool, 0), slots[0]);
    vm.object = &object;
}

/* ---- calling prims ------------------------------------------------------ */

static PcodeValue I(int v)          { PcodeValue x; x.tag = PCV_INT;    x.v.i = v; return x; }
static PcodeValue E(int v)          { PcodeValue x; x.tag = PCV_ENTITY; x.v.i = v; return x; }
static PcodeValue F(float v)        { PcodeValue x; x.tag = PCV_FLOAT;  x.v.f = v; return x; }
static PcodeValue T(const char *s)  { PcodeValue x; memset(&x, 0, sizeof x); x.tag = PCV_STRING; x.v.s = s; return x; }

static PcodeValue call(const char *name, int argc, ...)
{
    PcodeValue args[9], ret;
    PcodePrim *p = PcodePrims_FindByName(name);
    va_list    ap;
    int        i;

    memset(&ret, 0, sizeof ret);
    va_start(ap, argc);
    for (i = 0; i < argc; i++) args[i] = va_arg(ap, PcodeValue);
    va_end(ap);
    if (p == NULL) { CHECK(0, name); return ret; }
    CHECK(p->arity == argc, name);
    CHECK(PcodePrim_Call(p, &vm, args, argc, &ret) == PCODE_PRIM_OK, name);
    return ret;
}

static float ef(int slot, unsigned off) { return Entity_GetFloat(Entity_At(&pool, slot), off / 4u); }
static int   ei(int slot, unsigned off) { return Entity_GetInt(Entity_At(&pool, slot), off / 4u); }
static void  sf(int slot, unsigned off, float v) { Entity_SetFloat(Entity_At(&pool, slot), off / 4u, v); }
static void  si(int slot, unsigned off, int v)   { Entity_SetInt(Entity_At(&pool, slot), off / 4u, v); }

/* Sweep a small box along x at (y, z); returns the x it reaches, `len` if unblocked. */
static float probe(float x, float y, float z, float len)
{
    PhysMoveBlock b;
    float         t;
    memset(&b, 0, sizeof b);
    b.origin[0] = x; b.origin[1] = y; b.origin[2] = z;
    b.delta[0] = len;
    b.radius = 1.0f; b.height = 2.0f; b.selfIndex = -1;
    b.sweepMask = PHYS_MASK_POLYOBJS;
    t = Phys_SweepActorsAndPolyobjs(&map, world.grids, &b);
    return b.traceA.hit ? x + t * len + 1.0f : x + len;
}

static int filed_in(float x, float y)
{
    uint32_t        n = 0, i, hits = 0;
    int             cell = Phys_CellIndex(&world.grids->polyobjs, x, y);
    const uint32_t *a = (cell >= 0) ? Phys_CellEntries(&world.grids->polyobjs, (uint32_t)cell, &n) : NULL;
    for (i = 0; i < n; i++) hits += (a[i] == 0u);
    return (int)hits;
}

/* ---- tests -------------------------------------------------------------- */

static void test_velocity(int s)
{
    sf(s, 0xa4, 0.5f); sf(s, 0xa8, 0.25f); sf(s, 0x7c, 9.0f);
    call("thrust", 2, E(s), F(100.0f));
    CHECK(NEAR(ef(s, 0x74), 100 * cosf(0.5f)) && NEAR(ef(s, 0x78), 100 * sinf(0.5f)), "thrust xy");
    CHECK(ef(s, 0x7c) == 9.0f, "thrust leaves z");
    call("thrust", 2, F((float)s + 0.4f), I(100));
    CHECK(NEAR(ef(s, 0x74), 100 * cosf(0.5f)), "thrust int speed is converted, float index rounds");
    call("thrust", 2, E(s), F(-0.009f));
    CHECK(ef(s, 0x74) == 0 && ef(s, 0x78) == 0 && ef(s, 0x7c) == 9.0f, "thrust stop keeps z");
    call("thrustPitch", 2, E(s), F(-40.0f));
    CHECK(NEAR(ef(s, 0x74), -40 * cosf(0.5f) * cosf(0.25f)) &&
          NEAR(ef(s, 0x78), -40 * sinf(0.5f) * cosf(0.25f)) &&
          NEAR(ef(s, 0x7c), -40 * sinf(0.25f)), "thrustPitch");
    call("thrustPitch", 2, E(s), F(0.0f));
    CHECK(ef(s, 0x7c) == 0 && ef(s, 0x74) == 0, "thrustPitch stop clears z");
    sf(s, 0x74, 3.0f);
    call("jump", 2, E(s), I(200));
    CHECK(ef(s, 0x7c) == 200.0f && ef(s, 0x74) == 3.0f, "jump sets only z");
    call("jump", 2, E(9999), F(1.0f));
    CHECK(call("pcBreak", 0).tag == PCV_VOID, "pcBreak returns nothing");
}

static void test_damage(int a, int v)
{
    int i;
    for (i = 0; i < 4; i++) { si(a, 0xf4u + 4u * (unsigned)i, 10 * (i + 1)); si(a, 0x104u + 4u * (unsigned)i, 1000); }
    si(v, 0xf4, 100); si(v, 0xf8, 0); si(v, 0xfc, -1); si(v, 0x100, 20);
    si(v, 0xec, 500);
    call("performDamage", 2, E(a), E(v));                 /* no RNG installed: roll 0 */
    CHECK(ei(v, 0xf4) == 90, "armour above damage/0.3 soaks everything");
    CHECK(ei(v, 0xf8) == 0 && ei(v, 0xfc) == -1, "class 1 bare, class 2 immune");
    CHECK(ei(v, 0x100) == 14, "class 3 armour loses 0.3 of itself");
    CHECK(ei(v, 0xec) == 500 - 20 - (40 - 6), "health takes the rest");
    si(v, 0xf4, 0); si(v, 0xf8, 0); si(v, 0xfc, 0); si(v, 0x100, 0);
}

static void test_names(int door, int other, int lamp, int plain)
{
    PcodeValue r = call("findTexture", 1, T("switch02"));
    CHECK(r.tag == PCV_INT && r.v.i == 2, "findTexture is the string index");
    CHECK(call("findTexture", 1, T("zero")).v.i == 0, "findTexture index 0");
    CHECK(call("findTexture", 1, T("missing")).v.i == -1, "findTexture unknown");
    CHECK(call("findTexture", 1, I(2)).v.i == -1, "findTexture non-string");
    r = call("keyValueActor", 2, E(other), T("target"));
    CHECK(r.tag == PCV_ENTITY && r.v.i == lamp, "keyValueActor finds by name, any case");
    last_log[0] = 0;
    r = call("keyValueActor", 2, E(other), T("absent"));
    CHECK(r.tag == PCV_ENTITY && r.v.i == -1 && last_log[0] == 0, "missing key is silent");
    CHECK(call("keyValueActor", 2, E(other), T("bad")).v.i == -1 && last_log[0] != 0, "bad name warns");
    CHECK(call("keyValueActor", 2, E(plain), T("target")).v.i == -1, "actor without keys");
    r = call("keyValueTexture", 1, T("newtexture"));
    CHECK(r.tag == PCV_INT && r.v.i == 1, "keyValueTexture reads SELF's key");
    CHECK(call("keyValueTexture", 1, T("oldtexture")).v.i == -1, "keyValueTexture absent");
    (void)door;
    CHECK(PcodePrimsMotion_IsRetailUnregistered("setFaceFlags") &&
          !PcodePrimsMotion_IsRetailUnregistered("thrust") &&
          PcodePrims_FindByName("setFaceFlags") == NULL, "setFaceFlags stays unregistered");
}

static void test_dupspawn(int s)
{
    PcodeValue r;
    unsigned   m;
    int        d;
    Entity     before = *Entity_At(&pool, s);

    for (m = 0; m < 0x69u; m++)
        if (m != 0x47u && !(m >= 0x1au && m <= 0x1cu) && !(m >= 0x29u && m <= 0x2bu))
            si(s, m * 4u, (int)(1000 + m));
    Entity_SetOrigin(Entity_At(&pool, s), 1.0f, 2.0f, 3.0f);
    Entity_SetAngles(Entity_At(&pool, s), 0.1f, 0.2f, 0.3f);
    r = call("dupspawn", 1, E(s));
    d = r.v.i;
    CHECK(r.tag == PCV_INT && d >= 0 && d != s && Entity_IsLive(&pool, d), "dupspawn makes an actor");
    for (m = 0; m < 0x64u; m++) {
        int skipped = m == 5 || m == 6 || m == 0x4b || (m >= 0x4e && m <= 0x52) || m == 0x62;
        if (m == 0x47u) continue;
        if (skipped) CHECK(ei(d, m * 4u) != ei(s, m * 4u), "member not copied");
        else         CHECK(ei(d, m * 4u) == ei(s, m * 4u), "member copied");
    }
    *Entity_At(&pool, s) = before;
    call("remove", 1, E(d));
    Entity_Destroy(&pool, d);
    CHECK(call("dupspawn", 1, I(-1)).v.i == -1, "dupspawn bad source");
}

static void test_subactors(int parent, int a, int b)
{
    int before;

    call("linkSubactor", 2, E(parent), E(a));
    call("linkSubactor", 2, E(parent), E(b));
    CHECK(ei(parent, 0x148) == b && ei(b, 0x148) == a && ei(a, 0x148) == -1, "chain is LIFO");
    CHECK(ei(a, 0x24) == parent && (ei(a, 0x11c) & 0x20000000), "child knows its parent");
    call("offsetSubactor", 4, E(a), F(10.0f), F(4.0f), F(2.0f));
    call("angleSubactor", 2, E(a), F(0.5f));
    sf(parent, 0x68, 100); sf(parent, 0x6c, 200); sf(parent, 0x70, 300);
    sf(parent, 0xa4, 1.0f); sf(parent, 0x74, 7.0f);
    WorldEffects_Tick(0.0f);
    CHECK(NEAR(ef(a, 0x68), 100 + 10 * cosf(1) + 4 * sinf(1)) &&
          NEAR(ef(a, 0x6c), 200 + 10 * sinf(1) - 4 * cosf(1)) && NEAR(ef(a, 0x70), 302), "follow offset");
    CHECK(NEAR(ef(a, 0xa4), 1.5f) && ef(a, 0x74) == 7.0f, "follow yaw and velocity");
    CHECK((ei(a, 0x11c) & 0x4000) == 0 && (ei(parent, 0x11c) & 0x4000), "only the parent is in the grid");
    call("unlinkSubactor", 2, E(parent), E(a));
    CHECK(ei(b, 0x148) == -1 && ei(parent, 0x148) == b && !(ei(a, 0x11c) & 0x20000000), "unlink from the tail");
    call("linkSubactor", 2, E(parent), E(a));
    call("unlinkSubactor", 2, E(parent), E(a));
    CHECK(ei(parent, 0x148) == b && ei(a, 0x148) == -1, "unlink from the head clears the child's link");
    call("linkSubactor", 2, E(parent), E(a));
    before = (int)EntityPool_LiveCount(&pool);
    WorldEffects_OnDestroy(parent);
    Entity_Destroy(&pool, parent);
    CHECK((int)EntityPool_LiveCount(&pool) == before - 3 && !Entity_IsLive(&pool, a), "children die with the parent");
}

static void test_anim(int s)
{
    clock_now = 10.0f;
    msg_count = 0;
    call("setAnim", 2, E(s), I(1));
    CHECK(ei(s, 0) == 0 && ei(s, 4) == 1 && ei(s, 8) == 1 && NEAR(ef(s, 0xc), 10.5f), "setAnim");
    si(s, 8, 3);
    call("setAnim", 2, E(s), I(1));
    CHECK(ei(s, 8) == 3, "setAnim same state is a no-op");
    call("forceAnim", 2, E(s), I(1));
    CHECK(ei(s, 8) == 1 && ei(s, 0) == 0, "forceAnim restarts, previous state kept");
    CHECK(NEAR(call("getAnimDuration", 1, E(s)).v.f, 0.5f + 0.25f + 1.0f), "getAnimDuration chain");

    CHECK(WorldEffects_AdvanceAnimation(s, 10.4f) == 0 && msg_count == 0, "not due yet");
    CHECK(WorldEffects_AdvanceAnimation(s, 10.6f) == 1 && ei(s, 8) == 2 && msg_count == 0, "frame 1 -> 2");
    CHECK((ei(s, 0x11c) & 0x200) != 0 && NEAR(ef(s, 0xc), 10.75f), "entered frame's flags and time");
    CHECK(WorldEffects_AdvanceAnimation(s, 10.8f) == 1 && msg_count == 1 && msgs[0].type == 1 &&
          msgs[0].p[0] == 33.0f && msgs[0].p[1] == 1.0f && msgs[0].p[2] == -1.0f && msgs[0].slot == s, "sound of the expiring frame");
    CHECK((ei(s, 0x11c) & 0x200) == 0 && (ei(s, 0x11c) & 0x400000), "clear and set bits");
    (void)WorldEffects_AdvanceAnimation(s, 20.0f);
    CHECK(msg_count == 3 && msgs[1].type == 9 && msgs[1].p[0] == 1.0f && msgs[1].p[1] == 2.0f &&
          msgs[2].type == 7 && msgs[2].p[1] == 2.0f, "event 9 then end message 7");
    CHECK(ef(s, 0xc) == -1.0f && ei(s, 8) == 3, "parked on the last frame");

    clock_now = 30.0f;
    si(s, 8, 2); sf(s, 0xc, 55.0f);
    call("setAnimMatch", 2, E(s), I(2));
    CHECK(ei(s, 0) == 1 && ei(s, 4) == 2 && ei(s, 8) == 5 && ef(s, 0xc) == 55.0f, "setAnimMatch keeps offset and deadline");
    si(s, 4, 1); si(s, 8, 3);
    call("setAnimMatch", 2, E(s), I(2));
    CHECK(ei(s, 8) == 4, "setAnimMatch follows the chain round");
    si(s, 8, 5);
    sf(s, 0xc, 30.0f); sf(s, 0x174, 2.0f); msg_count = 0;
    CHECK(WorldEffects_AdvanceAnimation(s, 30.0f) == 1 && ei(s, 8) == 4 && NEAR(ef(s, 0xc), 30.2f), "ring wraps, speed scales");
    CHECK(WorldEffects_AdvanceAnimation(s, 30.3f) == 1 && msg_count == 1 && msgs[0].type == 72, "sprtype 1 is message 72");
    call("setAnim", 2, E(s), I(1));
    CHECK(NEAR(ef(s, 0xc), 31.0f), "setAnim deadline uses the speed multiplier");
    si(s, 0x130, 5); sf(s, 0xc, 1.0f);
    CHECK(WorldEffects_AdvanceAnimation(s, 40.0f) == 0, "+0x130 >= 5 does not animate");
    si(s, 0x130, 2);
}

static void test_particles(int s)
{
    const WorldEffectsStats *st = WorldEffects_Stats();
    float                    p[3], v[3];
    int                      i;

    Entity_SetOrigin(Entity_At(&pool, s), 10.4f, 20.6f, -30.5f);
    sf(s, 0xa4, 1.25f);
    call("particle", 4, E(s), I(12), I(3), I(6));         /* thinker spawn */
    CHECK(Ren_ParticleThinkerActiveCount(&particles) == 1 &&
          Ren_ParticleGetThinkerEffect(&particles, 0) == 12 &&
          Ren_ParticleGetThinkerSprite(&particles, 0) == 3, "particle spawns type 12, sub 3");
    Ren_ParticleGetThinkerPos(&particles, 0, p);
    Ren_ParticleGetThinkerVel(&particles, 0, v);
    CHECK(p[0] == 10 && p[1] == 21 && p[2] == -30, "position is narrowed to int16");
    CHECK(v[0] == 1.25f && v[1] == 0 && Ren_ParticleGetThinkerLifetime(&particles, 0) == 6.0f, "yaw vector, f");
    call("particleXYZVector", 9, I(1), F(2.0f), I(3), I(0x1c), I(7), F(2.5f), F(4.0f), I(5), F(6.0f));
    i = Ren_ParticleActiveHead(&particles);
    CHECK(i >= 0 && Ren_ParticleGetSprite(&particles, i) == 7 && Ren_ParticleGetScalar5(&particles, i) == 2.5f, "XYZVector sub and f");
    if (i >= 0) {
        Ren_ParticleGetPos(&particles, i, p); Ren_ParticleGetVel(&particles, i, v);
        CHECK(p[0] == 1 && p[1] == 2 && p[2] == 3 && v[0] == 4 && v[1] == 5 && v[2] == 6, "XYZVector vectors");
    }
    call("particleXYZ", 6, I(1), I(2), I(3), I(37), I(0), F(1.0f));
    CHECK(st->particleRequests == 3 && st->particleSpawned == 3 && st->particleByType[37] == 1,
          "random effects spawn too");
    call("particleXYZ", 6, I(1), I(2), I(3), I(16), I(0), F(1.0f));
    CHECK(st->particleRequests == 4 && st->particleSpawned == 3 && st->particleUnported == 1,
          "there is no effect 16");
}

static void test_door(int d)
{
    const MapFace *px = &face[WALLS + 1];                     /* the brush's +x face */
    int            i;

    CHECK(px->vertices[0] != &vert[(WALLS + 1) * 4] && vert[(WALLS + 1) * 4].x == 132.0f, "private vertices");
    CHECK(NEAR(px->vertices[0]->x, 132) && NEAR(px->plane->dist, 132), "initial pose is the authored one");
    CHECK(NEAR(ef(d, 0xdc), sqrtf(32 * 32 * 2 + 64 * 64)) && ef(d, 0xe0) == 64 && ef(d, 0xe4) == 64, "collider from the brush");
    CHECK(NEAR(probe(0, 50, 20, 300), 68), "door blocks at its authored place");

    /* 300 units along +x at 200/s, destination 300 away: arrives, stops, is refiled. */
    for (i = 0; i < 8; i++)
        glue0[i] = surface_at(px, i / 2, i & 1);
    sf(d, 0x98, 400); sf(d, 0x9c, 50); sf(d, 0xa0, 0);
    sf(d, 0x74, 200); sf(d, 0x7c, 0);
    WorldEffects_Tick(0.5f);
    CHECK(NEAR(ef(d, 0x68), 200) && ef(d, 0x74) == 200 && NEAR(ef(d, 0x80), 200), "half way, still moving");
    CHECK(NEAR(px->vertices[0]->x, 232) && NEAR(px->maxs[0], 232) && NEAR(px->plane->dist, 232), "geometry follows");
    WorldEffects_Tick(1.5f);
    CHECK(ef(d, 0x68) == 400 && ef(d, 0x74) == 0, "clamped to the destination and stopped");
    CHECK(NEAR(probe(0, 50, 20, 800), 368), "collision moved with it");
    CHECK(filed_in(100, 50) == 0 && filed_in(400, 50) == 1, "refiled in the polyobj grid");
    CHECK(texture_glued(px), "texture stays glued after a move");

    /* Turn 90 degrees left at 1 rad/s: +x face ends up facing +y. */
    msg_count = 0;
    si(d, 0x120, 0x10);
    sf(d, 0xcc, 1.0f); sf(d, 0xd8, 1.5707964f);
    for (i = 0; i < 3; i++) WorldEffects_Tick(0.5f);
    CHECK(NEAR(ef(d, 0xa4), 1.5f) && msg_count == 0 && NEAR(ef(d, 0x94), -0.5f), "turning");
    WorldEffects_Tick(0.5f);
    CHECK(ef(d, 0xa4) == 1.5707964f && ef(d, 0xcc) == 0, "turn snaps to the target");
    CHECK(msg_count == 1 && msgs[0].type == 0x38 && msgs[0].slot == d && msgs[0].p[0] == 0 && msgs[0].p[2] == -1, "yaw-done message");
    CHECK(NEAR(px->plane->normal[1], 1) && NEAR(px->plane->normal[0], 0) && NEAR(px->plane->dist, 82), "plane turned");
    CHECK(texture_glued(px), "texture stays glued after a turn");

    /* linkPoly picks up a scripted move, and ignores an actor without the flag. */
    Entity_SetAngles(Entity_At(&pool, d), 0, 0, 0);
    Entity_SetOrigin(Entity_At(&pool, d), 300.0f, ORG[1], ORG[2]);
    Entity_AndFlags(Entity_At(&pool, d), ~ENTITY_FLAG_POLYOBJ);
    call("linkPoly", 1, E(d));
    CHECK(NEAR(px->plane->dist, 82), "linkPoly needs the polyobj flag");
    Entity_OrFlags(Entity_At(&pool, d), ENTITY_FLAG_POLYOBJ);
    call("linkPoly", 1, E(d));
    CHECK(NEAR(px->plane->dist, 332) && NEAR(px->plane->normal[0], 1), "linkPoly relinks");
}

/* The brushes of a cell in retail's order, head first, as decimal digits: 1 the door, 2 the
 * crate. The head is the end of the array. */
static int cell_order(float x, float y)
{
    uint32_t        n = 0;
    int             cell = Phys_CellIndex(&world.grids->polyobjs, x, y), v = 0;
    const uint32_t *a = Phys_CellEntries(&world.grids->polyobjs, (uint32_t)cell, &n);

    while (n-- > 0u) v = v * 10 + (int)a[n] + 1;
    return v;
}

static void put(int slot, float x, float y)
{
    Entity_SetOrigin(Entity_At(&pool, slot), x, y, 0.0f);
    WorldEffects_Tick(0.0f);
}

/* 0x4022f0: at the head of a cell it enters, unmoved in one it stays in. 0x498e00: a brush
 * that is set up, by a spawn or by a load, enters all its cells afresh. */
static void test_cells(int d)
{
    int c = Entity_Spawn(&pool, CRATE[0], CRATE[1], CRATE[2], 0, 0, 0);

    Entity_SetInt(Entity_At(&pool, c), 2u, 1);
    Entity_SetKVIndex(Entity_At(&pool, c), 3);
    Entity_OrFlags(Entity_At(&pool, c), ENTITY_FLAG_POLYOBJ);
    put(d, 100, 100);
    CHECK(WorldEffects_InitPolyobj(c) == 1 && cell_order(700, 700) == 2, "the crate is filed");
    put(c, 110, 100);
    CHECK(cell_order(100, 100) == 21 && cell_order(700, 700) == 0, "a brush enters at the head");
    put(d, 120, 110);
    CHECK(cell_order(100, 100) == 21, "one that moves within the cell keeps its place");
    put(d, 240, 110);
    CHECK(cell_order(100, 100) == 21 && cell_order(300, 100) == 1, "also when it reaches into another");
    put(c, 250, 110);
    CHECK(cell_order(100, 100) == 21 && cell_order(300, 100) == 21, "where the later one is the head");
    put(d, 300, 110);
    CHECK(cell_order(100, 100) == 2 && cell_order(300, 100) == 21, "it leaves only the cell it left");
    put(d, 240, 110);
    CHECK(cell_order(100, 100) == 12 && cell_order(300, 100) == 21, "and comes back at the head");
    (void)WorldEffects_InitPolyobj(d);
    CHECK(cell_order(100, 100) == 12 && cell_order(300, 100) == 12, "set up again: the head everywhere");
    (void)WorldEffects_InitPolyobj(c);
    CHECK(cell_order(100, 100) == 21 && cell_order(300, 100) == 21, "as after a load, in slot order");
    put(d, -5000, 0);
    CHECK(cell_order(100, 100) == 2 && cell_order(300, 100) == 2, "outside the map: in no cell");
    put(d, 240, 110);
    CHECK(cell_order(100, 100) == 12 && cell_order(300, 100) == 12, "and back");
    WorldEffects_OnDestroy(c);
    Entity_Destroy(&pool, c);
}

/* One frame of moving brushes: a 40 high actor at z 300, the crate rising 400 under it. */
static float lifted(int c, int a)
{
    Entity_SetOrigin(Entity_At(&pool, c), 100.0f, 50.0f, 0.0f);
    Entity_SetOrigin(Entity_At(&pool, a), 100.0f, 50.0f, 300.0f);
    WorldEffects_Tick(0.0f);
    sf(c, 0x98, 100); sf(c, 0x9c, 50); sf(c, 0xa0, 5000);
    sf(c, 0x74, 0); sf(c, 0x78, 0); sf(c, 0x7c, 4000);
    WorldEffects_Tick(0.1f);
    sf(c, 0x7c, 0);
    return ef(a, 0x70);
}

/* The mover keeps one list for all brushes of a frame: it has to notice that a brush of the
 * same frame has risen above all there was, and who has become solid since the last frame. */
static void test_lists(int d)
{
    const uint32_t solid = 0x88004000u | 4u, hollow = 0x88004000u;
    int            c = Entity_Spawn(&pool, CRATE[0], CRATE[1], CRATE[2], 0, 0, 0), a;

    Entity_SetInt(Entity_At(&pool, c), 2u, 1);
    Entity_SetKVIndex(Entity_At(&pool, c), 3);
    Entity_OrFlags(Entity_At(&pool, c), ENTITY_FLAG_POLYOBJ);
    si(c, 0x20, -1);
    CHECK(WorldEffects_InitPolyobj(c) == 1 && c > d, "the door moves first");
    a = Entity_Spawn(&pool, 100, 50, 300, 0, 0, 0);
    sf(a, 0xdc, 10); sf(a, 0xe0, 40);
    world.map = &map;
    Phys_DefaultParams(&world.params);
    put(d, 700, 100);
    memcpy(Entity_At(&pool, a)->bytes + 0x11c, &hollow, 4);
    CHECK(lifted(c, a) == 300.0f, "what is not solid is not pushed");
    memcpy(Entity_At(&pool, a)->bytes + 0x11c, &solid, 4);          /* as a script does */
    CHECK(lifted(c, a) > 420.0f, "what has become solid is");
    si(a, 0x24, d);                         /* the door's own: it passes through him */
    put(d, 100, 50);
    sf(d, 0x98, 100); sf(d, 0x9c, 50); sf(d, 0xa0, 5000); sf(d, 0x74, 0); sf(d, 0x7c, 3500);
    CHECK(lifted(c, a) < 311.0f && ef(d, 0x70) == 350.0f, "unless the door has risen over it");
    sf(d, 0x7c, 0);
    put(d, 240, 110);
    WorldEffects_OnDestroy(c);
    Entity_Destroy(&pool, c);
    Entity_Destroy(&pool, a);
    world.map = NULL;
}

static int order(const WorldFace *f, int n, int *doorAt)
{
    int i, first = -1, w0 = -1, w1 = -1;
    for (i = 0; i < n; i++) {
        long k = (long)(f[i].face - face);
        if (k == 0) w0 = i; else if (k == 1) w1 = i; else if (first < 0) first = i;
    }
    *doorAt = first;
    return w0 >= 0 && w1 > w0;
}

static void test_draw(int d)
{
    const Ren_Vec3 cam = { -300.0f, 50.0f, 20.0f };
    const float    eye[3] = { -300.0f, 50.0f, 20.0f };
    WorldFace      list[FACES];
    int            n, at, stop = 0;

    Entity_SetOrigin(Entity_At(&pool, d), 300.0f, ORG[1], ORG[2]);
    WorldEffects_Tick(0.0f);
    n = World_CollectFaces(NULL, &cam, &map, list, FACES, -1, &stop);
    CHECK(n == 2, "the BSP holds only the walls");
    n = WorldEffects_MergePolyFaces(&map, eye, list, n, FACES);
    CHECK(n == 3 && order(list, n, &at) && at == 1 && list[at].face == &face[WALLS], "door between the walls, -x face only");
    Entity_SetOrigin(Entity_At(&pool, d), 100.0f, ORG[1], ORG[2]);
    WorldEffects_Tick(0.0f);
    n = World_CollectFaces(NULL, &cam, &map, list, FACES, -1, &stop);
    n = WorldEffects_MergePolyFaces(&map, eye, list, n, FACES);
    CHECK(n == 3 && order(list, n, &at) && at == 0, "door in front of both walls");
    World_CullView(NULL);
    CHECK(WorldEffects_PolyFaces(&map, eye, list, FACES) == 1 && list[0].face == &face[WALLS] && list[0].brush &&
          !list[0].translucent, "the door alone, for the chip");
    face[WALLS].flags |= WORLD_FF_TRANSLUCENT;
    CHECK(WorldEffects_PolyFaces(&map, eye, list, FACES) == 1 && list[0].translucent, "a door of glass");
    CHECK(WorldEffects_PolyFaces(&map, eye, list, 0) == 0, "no room");
    face[WALLS].flags &= ~WORLD_FF_TRANSLUCENT;
    Entity_OrFlags(Entity_At(&pool, d), 0x20u);
    n = World_CollectFaces(NULL, &cam, &map, list, FACES, -1, &stop);
    CHECK(WorldEffects_MergePolyFaces(&map, eye, list, n, FACES) == 2, "hidden polyobj is not drawn");
    CHECK(WorldEffects_PolyFaces(&map, eye, list, FACES) == 0, "nor by the chip");
    Entity_AndFlags(Entity_At(&pool, d), ~0x20u);
}

static void test_texture(int d)
{
    call("polyChangeAllTextures", 2, E(d), I(0x70002));
    CHECK(ei(d, 0x1b8) % 65536 == 2 && face[WALLS].textureId == 1 && face[WALLS + 5].textureId == 1, "all faces retextured, id is 16 bit");
    CHECK(face[0].textureId == 0, "walls keep theirs");
    call("polyChangeAllTextures", 2, E(d), I(1));
    CHECK(face[WALLS].textureId == 0xffff && WorldEffects_Stats()->textureMissing == 1, "unloaded texture");
}

static void test_grid(int s)
{
    CHECK((ei(s, 0x11c) & 0x4000) != 0, "actors start linked");
    call("unlinkActor", 1, E(s));
    WorldEffects_Tick(0.0f);
    CHECK((ei(s, 0x11c) & 0x4000) == 0, "unlinkActor holds while still");
    call("moveActor", 4, E(s), F(5.0f), F(5.0f), F(5.0f));
    WorldEffects_Tick(0.0f);
    CHECK((ei(s, 0x11c) & 0x4000) != 0, "moving relinks");
    /* 0x402980 looks at 0x10000 only when it is to link: nothing happens to one that is in. */
    Entity_OrFlags(Entity_At(&pool, s), 0x10000u);
    WorldEffects_Tick(0.0f);
    CHECK((ei(s, 0x11c) & 0x4000) != 0, "blocked later, it stays in while it stands still");
    call("moveActor", 4, E(s), F(6.0f), F(5.0f), F(5.0f));
    WorldEffects_Tick(0.0f);
    CHECK((ei(s, 0x11c) & 0x4000) == 0, "and is out once it has moved");
    call("linkActor", 1, E(s));
    Entity_AndFlags(Entity_At(&pool, s), ~0x10000u);
    WorldEffects_Tick(0.0f);
    CHECK((ei(s, 0x11c) & 0x4000) == 0, "a link that was refused is not made up for");
    /* a copied actor: in only if it was, and if its place and flags allow it */
    WorldEffects_Relink(s);
    CHECK((ei(s, 0x11c) & 0x4000) == 0, "copied, and it was out");
    Entity_OrFlags(Entity_At(&pool, s), 0x14000u);
    WorldEffects_Relink(s);
    CHECK((ei(s, 0x11c) & 0x4000) == 0, "copied, and it is blocked");
    Entity_AndFlags(Entity_At(&pool, s), ~0x10000u);
    Entity_OrFlags(Entity_At(&pool, s), 0x4000u);
    WorldEffects_Relink(s);
    CHECK((ei(s, 0x11c) & 0x4000) != 0, "copied, and it was in");
    call("unlinkActor", 1, E(s));
    call("linkActor", 1, E(s));
    call("unlinkActor", 1, E(s));
    Entity_OrFlags(Entity_At(&pool, s), 0x10000u);
    call("linkActor", 1, E(s));
    CHECK((ei(s, 0x11c) & 0x4000) == 0, "blocked actor is not linked");
    Entity_AndFlags(Entity_At(&pool, s), ~0x10000u);
    Entity_OrFlags(Entity_At(&pool, s), 0x1000u);
    call("linkActor", 1, E(s));
    CHECK((ei(s, 0x11c) & 0x5000) == 0x5000, "flag 0x1000 does not block linking");
    Entity_AndFlags(Entity_At(&pool, s), ~0x1000u);
}

int main(void)
{
    Zone          *zone = Zone_Create("motion", 1u << 20);
    static MapFace saved[FACES];
    int            s[4], extra[3], i;

    build(zone, s);
    memcpy(saved, face, sizeof saved);
    Ren_ParticleInit(&particles);
    PcodePrimsMotion_Init();                  /* first, so its `particle` is the live one */
    PcodePrims_Init();

    /* No provider: retail stack effects survive. */
    CHECK(call("dupspawn", 1, E(s[1])).v.i == -1, "dupspawn without a host");
    CHECK(call("keyValueActor", 2, E(s[1]), T("target")).v.i == -1, "keyValueActor without a host");

    /* Installed before the actor is initialised: the brush must be inert. */
    Entity_AndFlags(Entity_At(&pool, s[0]), ~ENTITY_FLAG_POLYOBJ);
    CHECK(WorldEffects_Install(&world, &map, &pool, &particles) == 0, "install");
    CHECK(probe(0, 50, 20, 300) == 300, "an unowned brush does not collide");
    CHECK(WorldEffects_InitPolyobj(s[0]) == 0, "init refuses a sprite actor");
    Entity_OrFlags(Entity_At(&pool, s[0]), ENTITY_FLAG_POLYOBJ);
    CHECK(WorldEffects_InitPolyobj(s[0]) == 1, "init polyobj");

    test_velocity(s[3]);
    test_damage(s[1], s[3]);
    test_names(s[0], s[1], s[2], s[3]);
    test_dupspawn(s[3]);
    test_door(s[0]);
    test_texture(s[0]);
    memcpy(&face[WALLS].textureId, &saved[WALLS].textureId, sizeof face[0].textureId);
    test_cells(s[0]);
    test_lists(s[0]);
    test_draw(s[0]);
    test_grid(s[1]);
    test_anim(s[3]);
    test_particles(s[2]);
    for (i = 0; i < 3; i++) extra[i] = Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0);
    test_subactors(extra[0], extra[1], extra[2]);

    WorldEffects_OnDestroy(s[0]);
    Entity_Destroy(&pool, s[0]);
    CHECK(probe(0, 50, 20, 300) == 300, "a removed polyobj stops colliding");
    WorldEffects_Uninstall();
    CHECK(memcmp(saved, face, sizeof saved) == 0, "uninstall restores the map faces");
    CHECK(vptr[WALLS * 4] == &vert[WALLS * 4] && pmin[0] == 68 && pmax[2] == 64, "and vertices and boxes");
    Zone_Destroy(zone);
    printf("prims_motion_selftest: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
