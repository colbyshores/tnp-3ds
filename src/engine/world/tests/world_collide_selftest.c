/*
 * world_collide_selftest.c — the actor mover against hand-built geometry: world_collide.c
 * and the driver in world_motion.c. No game data.
 *
 * Every expected number is worked out from the retail routines the module cites, not read
 * back from the port. Build: see MCOLLIDE in Makefile.world (same link set as
 * world_motiontest).
 *
 * Provenance: original.
 */
#include "../world.h"
#include "../world_collide.h"
#include "../world_msg.h"

#include "../../entity/entity.h"
#include "../../map/map.h"
#include "../../pcode/prims.h"
#include "../../physics/physics.h"
#include "../../zone/zone.h"

#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DT     (1.0f / 30.0f)
#define PI     3.14159265f
#define MOVER  (WC_F_SOLID | WC_F_GRAVITY | WC_F_FRICTION)
#define QUADS  32

static int failures;

static void ok(int cond, const char *what)
{
    if (!cond) failures++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

static void near_(float got, float want, float tol, const char *what)
{
    int good = fabsf(got - want) <= tol;
    if (!good) failures++;
    printf("  %s  %s (got %.5f, want %.5f)\n", good ? "ok  " : "FAIL", what, (double)got,
           (double)want);
}

/* ---- a map of quads ------------------------------------------------------ */

static struct {
    Map         map;
    MapFace     face[QUADS];
    MapPlane    plane[QUADS];
    MapVertex   vert[QUADS * 4];
    MapVertex  *ptr[QUADS * 4];
    MapPolyobj  poly[2];
    float       pmin[6], pmax[6];
    EntityPool  pool;
    World       world;
    int         gridsUp;
} T;

static void face_box(int i)
{
    int k, c;
    for (c = 0; c < 3; c++) {
        T.face[i].mins[c] = 1e30f;
        T.face[i].maxs[c] = -1e30f;
    }
    for (k = 0; k < 4; k++) {
        const float v[3] = { T.vert[i * 4 + k].x, T.vert[i * 4 + k].y, T.vert[i * 4 + k].z };
        for (c = 0; c < 3; c++) {
            if (v[c] < T.face[i].mins[c]) T.face[i].mins[c] = v[c];
            if (v[c] > T.face[i].maxs[c]) T.face[i].maxs[c] = v[c];
        }
    }
}

/* Corner a and the two edges leaving it; the visible side is u x v. Corners go in disk
 * order, clockwise seen from there. */
static int quad(const float a[3], const float u[3], const float v[3], uint32_t flags)
{
    int       i = (int)T.map.faceCount++, k;
    float     n[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2],
                       u[0] * v[1] - u[1] * v[0] };
    float     l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    MapFace  *f = &T.face[i];

    for (k = 0; k < 4; k++) {
        float fu = (k >= 2) ? 1.0f : 0.0f, fv = (k == 1 || k == 2) ? 1.0f : 0.0f;
        MapVertex *m = &T.vert[i * 4 + k];
        m->x = a[0] + u[0] * fu + v[0] * fv;
        m->y = a[1] + u[1] * fu + v[1] * fv;
        m->z = a[2] + u[2] * fu + v[2] * fv;
        T.ptr[i * 4 + k] = m;
    }
    for (k = 0; k < 3; k++)
        T.plane[i].normal[k] = n[k] / l;
    T.plane[i].dist = (n[0] * a[0] + n[1] * a[1] + n[2] * a[2]) / l;
    f->plane = &T.plane[i];
    f->vertices = &T.ptr[i * 4];
    f->vertexCount = 4u;
    f->flags = flags;
    face_box(i);
    return i;
}

/* A level face through n corners given counter-clockwise from above, which is retail's
 * order in memory; the file, and so the port, has them the other way round. Loaded as
 * parse_faces would, outline included when `outlined`. Occupies up to two quads' room. */
static uint8_t g_kept[16];

static int polygon(const float (*c)[2], int n, float z, int outlined)
{
    int      i = (int)T.map.faceCount, k, x;
    MapFace *f = &T.face[i];

    T.map.faceCount += 2u;
    for (k = 0; k < n; k++) {
        T.vert[i * 4 + k].x = c[n - 1 - k][0];
        T.vert[i * 4 + k].y = c[n - 1 - k][1];
        T.vert[i * 4 + k].z = z;
        T.ptr[i * 4 + k] = &T.vert[i * 4 + k];
    }
    T.plane[i].normal[2] = 1.0f;
    T.plane[i].dist = z;
    f->plane = &T.plane[i];
    f->vertices = &T.ptr[i * 4];
    f->vertexCount = (uint16_t)n;
    face_box(i);
    for (k = 4; k < n; k++)
        for (x = 0; x < 3; x++) {
            const float v = (x == 0) ? T.vert[i * 4 + k].x : (x == 1) ? T.vert[i * 4 + k].y : z;
            if (v < f->mins[x]) f->mins[x] = v;
            if (v > f->maxs[x]) f->maxs[x] = v;
        }
    f[1] = *f;                              /* the spare slot: same face, never solid */
    f[1].flags = MAP_FF_NOCLIP;
    if (outlined) {
        uint32_t kept = Map_ConvexOutline(f, g_kept, sizeof g_kept);
        if (kept != 0u && kept < (uint32_t)n) {
            f->expandedIndices = g_kept;
            f->expandedCount = (uint8_t)(kept + 2u);
        }
    }
    return i;
}

static int floor_at(float x0, float y0, float x1, float y1, float z, uint32_t flags)
{
    const float a[3] = { x0, y0, z }, u[3] = { x1 - x0, 0, 0 }, v[3] = { 0, y1 - y0, 0 };
    return quad(a, u, v, flags);
}

/* A wall at x facing -x, i.e. solid beyond x. */
static int wall_at(float x, float y0, float y1, float z0, float z1, uint32_t flags)
{
    const float a[3] = { x, y0, z0 }, u[3] = { 0, 0, z1 - z0 }, v[3] = { 0, y1 - y0, 0 };
    return quad(a, u, v, flags);
}

static void poly_box(int p)
{
    int i, c;
    for (c = 0; c < 3; c++) {
        T.pmin[p * 3 + c] = 1e30f;
        T.pmax[p * 3 + c] = -1e30f;
        for (i = T.poly[p].startFace; i < T.poly[p].startFace + T.poly[p].faceCount; i++) {
            if (T.face[i].mins[c] < T.pmin[p * 3 + c]) T.pmin[p * 3 + c] = T.face[i].mins[c];
            if (T.face[i].maxs[c] > T.pmax[p * 3 + c]) T.pmax[p * 3 + c] = T.face[i].maxs[c];
        }
    }
}

/* Axis-aligned box brush: all six faces, normals outward. */
static void brush(int p, const float lo[3], const float hi[3], uint32_t flags)
{
    const float dx[3] = { hi[0] - lo[0], 0, 0 }, dy[3] = { 0, hi[1] - lo[1], 0 };
    const float dz[3] = { 0, 0, hi[2] - lo[2] };
    const float nx[3] = { -dx[0], 0, 0 }, ny[3] = { 0, -dy[1], 0 }, nz[3] = { 0, 0, -dz[2] };

    T.poly[p].startFace = (int)T.map.faceCount;
    T.poly[p].faceCount = 6;
    (void)quad(lo, dy, dx, flags);
    (void)quad(lo, dz, dy, flags);
    (void)quad(lo, dx, dz, flags);
    (void)quad(hi, nx, ny, flags);
    (void)quad(hi, ny, nz, flags);
    (void)quad(hi, nz, nx, flags);
    T.map.polyobjCount = (uint32_t)p + 1u;
    poly_box(p);
}

static void brush_shift(int p, float x, float y, float z)
{
    int i, k;
    for (i = T.poly[p].startFace; i < T.poly[p].startFace + T.poly[p].faceCount; i++) {
        for (k = 0; k < 4; k++) {
            T.vert[i * 4 + k].x += x;
            T.vert[i * 4 + k].y += y;
            T.vert[i * 4 + k].z += z;
        }
        T.plane[i].dist += T.plane[i].normal[0] * x + T.plane[i].normal[1] * y +
                           T.plane[i].normal[2] * z;
        face_box(i);
    }
    poly_box(p);
}

static void reset(void)
{
    Zone *z = T.map.zone;

    if (T.gridsUp)
        Phys_FreeGrids(&T.world.embeddedGrids);
    memset(&T, 0, sizeof T);
    T.map.zone = z;
    T.map.faces = T.face;
    T.map.planes = T.plane;
    T.map.vertices = T.vert;
    T.map.polyobjs = T.poly;
    T.map.polyobjMins = T.pmin;
    T.map.polyobjMaxs = T.pmax;
    T.map.worldMins[0] = T.map.worldMins[1] = T.map.worldMins[2] = -1000.0f;
    T.map.worldMaxs[0] = T.map.worldMaxs[1] = T.map.worldMaxs[2] = 1000.0f;
    EntityPool_Init(&T.pool);
}

static void start(void)
{
    T.map.planeCount = T.map.faceCount;
    T.map.vertexCount = T.map.faceCount * 4u;
    World_Init(&T.world, &T.pool, NULL);
    if (World_SetMotion(&T.world, &T.map, NULL) != WORLD_OK) {
        printf("no grids\n");
        exit(1);
    }
    T.gridsUp = 1;
    (void)Entity_Spawn(&T.pool, 0, 0, 900, 0, 0, 0);    /* keeps slot 0 out of the tests */
}

/* An actor that messages can be queued for. */
static Entity *actor(int *slot, float x, float y, float z, uint32_t flags)
{
    int     s = Entity_Spawn(&T.pool, x, y, z, 0, 0, 0);
    Entity *e = Entity_At(&T.pool, s);

    Entity_SetFloat(e, ENTITY_O_RADIUS / 4u, 10.0f);
    Entity_SetFloat(e, ENTITY_O_HEIGHT / 4u, 40.0f);
    Entity_SetFlags(e, ENTITY_FLAG_IN_USE | ENTITY_FLAG_GRID_LINKED | flags);
    Entity_SetInt(e, 0x60u / 4u, 1);
    if (slot != NULL) *slot = s;
    return e;
}

static Entity *brush_actor(int *slot, int p, uint32_t flags)
{
    Entity *e = actor(slot, 0, 0, 0, ENTITY_FLAG_POLYOBJ | WC_F_SOLID | flags);
    Entity_SetInt(e, ENTITY_O_UNION_08 / 4u, p);
    return e;
}

static void step(int n)
{
    int i, s;
    for (; n > 0; n--)
        for (i = 0, s = 0; s < ENTITY_MAX_SLOTS; s++, i++)
            if (Entity_IsLive(&T.pool, s))
                T.world.motionFn(&T.world, Entity_At(&T.pool, s), s, DT);
}

static float pos(const Entity *e, int axis) { return Entity_GetFloat(e, ENTITY_O_ORIGIN_X / 4u + (unsigned)axis); }
static float vel(const Entity *e, int axis) { return Entity_GetFloat(e, ENTITY_O_VELOCITY_X / 4u + (unsigned)axis); }
static uint32_t f1(const Entity *e) { return Entity_GetRaw(e, ENTITY_O_PCSAV_FLAG / 4u); }

/* The first queued message of a type; NULL when there is none. *count = how many. */
static const WorldMsg *msg(int slot, int type, int *count)
{
    const uint8_t  *e = Entity_ConstAt(&T.pool, slot)->bytes;
    const WorldMsg *found = NULL;
    int16_t         h;
    int             i, n = 0;

    memcpy(&h, e + 0x1acu, sizeof h);
    for (i = h; i > 0; i = T.world.msg.pool[i].next)
        if (T.world.msg.pool[i].type == type && n++ == 0)
            found = &T.world.msg.pool[i];
    if (count != NULL) *count = n;
    return found;
}

/* Place of the first message of a type in the queue, -1 when absent. */
static int msg_place(int slot, int type)
{
    int16_t h;
    int     i, n = 0;

    memcpy(&h, Entity_ConstAt(&T.pool, slot)->bytes + 0x1acu, sizeof h);
    for (i = h; i > 0; i = T.world.msg.pool[i].next, n++)
        if (T.world.msg.pool[i].type == type)
            return n;
    return -1;
}

static int is_msg(const WorldMsg *m, float a, float b, float c, float d)
{
    return m != NULL && fabsf(m->p[0] - a) < 1e-3f && fabsf(m->p[1] - b) < 1e-3f &&
           fabsf(m->p[2] - c) < 1e-3f && fabsf(m->p[3] - d) < 1e-3f;
}

static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, sizeof u); return u; }

/* ---- tests --------------------------------------------------------------- */

static void falling(void)
{
    Entity         *e, *l, *n;
    const WorldMsg *m;
    int             s, c;

    printf("falling and landing\n");
    reset();
    (void)floor_at(-400, -400, 400, 400, 0, 0x4001u);
    start();
    e = actor(&s, 0, 0, 40, MOVER);
    l = actor(NULL, 100, 0, 40, MOVER | WC_F_LOW_GRAVITY);
    n = actor(NULL, 200, 0, 40, WC_F_SOLID);
    step(1);
    near_(pos(e, 2), 40.0f - 2400.0f * DT * DT, 1e-3f, "first frame falls g*dt^2");
    near_(vel(e, 2), -2400.0f * DT, 1e-3f, "and gains g*dt");
    near_(vel(l, 2), -1200.0f * DT, 1e-3f, "0x800000 falls at a_lowgravity");
    ok(!Entity_HasFlag(e, WC_F_GROUNDED), "not grounded in the air");
    step(20);
    near_(pos(e, 2), 0.25f, 1e-3f, "rests 0.25 above the floor");
    near_(vel(e, 2), 0.0f, 1e-4f, "landing stops the fall");
    ok(Entity_HasFlag(e, WC_F_GROUNDED) && (f1(e) & WC_F1_RESTING), "grounded and resting");
    m = msg(s, 0x12, &c);
    ok(c == 1, "one landing message, then the actor sleeps");
    /* 40 -> 0 takes 5 frames of 8/3, 16/3 ... ; the 5th starts at -320 u/s */
    ok(is_msg(m, -320.0f, (float)0x4001, 0.0f, 1.0f), "0x12 = fall speed, face flags, angle, nz");
    near_(pos(n, 2), 40.0f, 0.0f, "without the gravity bit nothing falls");
}

static void friction(void)
{
    Entity *e, *a;
    float   x;

    printf("friction\n");
    reset();
    (void)floor_at(-900, -900, 900, 900, 0, 0);
    start();
    e = actor(NULL, 0, 0, 0.25f, MOVER);
    Entity_SetVelocity(e, 100, 0, 0);
    a = actor(NULL, 0, 300, 500, MOVER);
    Entity_SetVelocity(a, 100, 0, 0);
    step(1);
    near_(pos(e, 0), 100.0f * DT * 0.99f, 1e-3f, "the move uses the speed before friction");
    near_(vel(e, 0), 100.0f * (1.0f - 6.5f * DT), 1e-3f, "then speed drops by a_friction*dt");
    near_(vel(a, 0), 100.0f, 1e-4f, "no friction in the air");
    Entity_SetVelocity(e, 5, 0, 0);
    step(1);
    near_(vel(e, 0), 5.0f - 12.0f * 6.5f * DT, 1e-3f, "below a_momentummin the drop is constant");
    reset();
    (void)floor_at(-900, -900, 900, 900, 0, 0);
    start();
    e = actor(NULL, 0, 0, 0.25f, WC_F_SOLID | WC_F_GRAVITY);
    Entity_SetVelocity(e, 100, 0, 0);
    step(2);
    x = vel(e, 0);
    near_(x, 100.0f, 1e-4f, "no friction without +0x11c bit 1");
}

static void walls(void)
{
    Entity         *e, *p;
    const WorldMsg *m;
    int             s, c, w;

    printf("walls\n");
    reset();
    (void)floor_at(-400, -400, 400, 400, 0, 0);
    w = wall_at(50, -400, 400, 0, 200, 0x4000u);
    start();
    e = actor(&s, 0, 0, 0.25f, WC_F_SOLID | WC_F_GRAVITY);
    Entity_SetVelocity(e, 300, 0, 0);
    step(30);
    ok(pos(e, 0) > 37.0f && pos(e, 0) <= 40.0f, "stops a radius short of the wall");
    m = msg(s, 0x0f, &c);
    ok(m != NULL && bits(m->p[0]) == 0x4000u, "0x0f carries the flags dword unconverted");
    ok(m != NULL && fabsf(fabsf(m->p[1]) - PI) < 1e-3f && fabsf(m->p[2]) < 1e-3f &&
           m->p[3] == -1.0f, "0x0f = flags, angle of the wall, nz, -1");
    near_(vel(e, 0), 300.0f, 1e-3f, "the wall does not take the velocity: scripts do");

    World_ResetMessages(&T.world);
    Entity_SetVelocity(e, 60, 60, 0);
    Entity_SetOrigin(e, -200, 0, 0.25f);
    step(3);
    ok(msg(s, 0x12, NULL) == NULL, "walking on does not land again");
    e = actor(NULL, 0, -200, 0.25f, WC_F_SOLID | WC_F_GRAVITY);
    p = actor(NULL, 0, 200, 0.25f, WC_F_SOLID | WC_F_NO_SLIDE);
    Entity_SetVelocity(e, 300, 300, 0);
    Entity_SetVelocity(p, 300, 300, 0);
    step(15);
    ok(pos(e, 1) > -200 + 100 && pos(e, 0) <= 40.0f, "slides along the wall");
    ok(pos(p, 1) < 200 + 60, "0x100 does not slide");

    /* The same wall wound against its plane: its edge planes face inwards, and nothing is
     * inside all of them (0x46d6a0 goes by the winding). */
    {
        MapVertex *t0 = T.ptr[w * 4], *t1 = T.ptr[w * 4 + 1];
        T.ptr[w * 4] = T.ptr[w * 4 + 3];
        T.ptr[w * 4 + 1] = T.ptr[w * 4 + 2];
        T.ptr[w * 4 + 2] = t1;
        T.ptr[w * 4 + 3] = t0;
    }
    e = actor(NULL, 0, 0, 100, WC_F_SOLID);
    Entity_SetVelocity(e, 300, 0, 0);
    step(30);
    ok(pos(e, 0) > 100.0f, "a wall wound the wrong way is none");

    /* A 45 degree wall straight ahead: retail measures the step against the unscaled
     * direction (1, 1), so the sideways part comes out sqrt(2) too long. */
    {
        const float a[3] = { -200, -300, 500 }, u[3] = { 0, 0, 100 }, v[3] = { 400, 400, 0 };
        float       hit;
        reset();
        (void)quad(a, u, v, 0);
        start();
        /* the wall is y = x - 100, seen from x < y + 100 */
        e = actor(NULL, 0, 0, 530, WC_F_SOLID);
        Entity_SetVelocity(e, 3000, 0, 0);
        step(1);
        hit = 100.0f - 10.0f * sqrtf(2.0f);
        /* left over after the hit, times ph_friction, along (1,1)/sqrt(2); plus the unit
         * push off the wall; times the 0.99 of a free sweep */
        near_(pos(e, 1), ((100.0f - hit) * 0.9f + 1.0f) * sqrtf(0.5f) * 0.99f, 1e-2f,
              "slides along a slanted wall by retail's measure");
    }

    /* Above the wall's top there is nothing to hit. */
    reset();
    (void)wall_at(50, -400, 400, 0, 200, 0);
    start();
    e = actor(NULL, 0, 0, 230, WC_F_SOLID);
    Entity_SetVelocity(e, 300, 0, 0);
    step(30);
    ok(pos(e, 0) > 200.0f, "passes over the top edge");
}

static void gates(void)
{
    Entity *a, *b, *c, *d;

    printf("face gates\n");
    reset();
    (void)wall_at(50, -400, 400, -200, 200, MAP_FF_SKIP_UNLESS);
    (void)wall_at(150, -400, 400, -200, 200, MAP_FF_NOCLIP);
    start();
    a = actor(NULL, 0, 0, 0, WC_F_SOLID);
    b = actor(NULL, 0, 100, 0, WC_F_SOLID);
    c = actor(NULL, 0, -100, 0, WC_F_SOLID | 0x01000000u);
    d = actor(NULL, 0, 200, 0, WC_F_GHOST);
    Entity_SetRaw(b, ENTITY_O_PCSAV_FLAG / 4u, WC_F1_FACE10000);
    Entity_SetVelocity(a, 300, 0, 0);
    Entity_SetVelocity(b, 300, 0, 0);
    Entity_SetVelocity(c, 300, 0, 0);
    Entity_SetVelocity(d, 300, 0, 0);
    step(30);
    ok(pos(a, 0) > 200.0f, "0x10000 and 0x800 faces are open");
    ok(pos(b, 0) < 41.0f, "0x10000 is solid to +0x120 0x1000000");
    ok(pos(c, 0) > 200.0f, "the same bit in +0x11c means nothing here");
    near_(pos(d, 0), 300.0f, 0.1f, "a ghost moves without collision (no 0.99)");
}

static void steps(void)
{
    static const float height[2] = { 16.0f, 40.0f };
    int                i;

    printf("steps\n");
    for (i = 0; i < 2; i++) {
        Entity *e, *n;
        reset();
        (void)floor_at(-400, -400, 50, 400, 0, 0);
        (void)wall_at(50, -400, 400, 0, height[i], 0);
        (void)floor_at(50, -400, 400, 400, height[i], 0);
        start();
        e = actor(NULL, 0, 0, 0.25f, WC_F_SOLID | WC_F_GRAVITY | WC_F_STEPS);
        n = actor(NULL, 0, 100, 0.25f, WC_F_SOLID | WC_F_GRAVITY);
        Entity_SetFloat(e, WC_O_STEP / 4u, 24.0f);
        Entity_SetFloat(n, WC_O_STEP / 4u, 24.0f);
        Entity_SetVelocity(e, 150, 0, 0);
        Entity_SetVelocity(n, 150, 0, 0);
        step(30);
        if (i == 0) {
            ok(pos(e, 0) > 100.0f, "climbs a 16 unit step with a step height of 24");
            near_(pos(e, 2), 16.25f, 1e-2f, "and stands on it");
            ok(pos(n, 0) < 41.0f, "not without +0x11c 0x400");
        } else {
            ok(pos(e, 0) < 41.0f, "a 40 unit step is a wall");
            near_(pos(e, 2), 0.25f, 1e-2f, "and leaves the actor on the floor");
        }
    }
}

static void slopes(void)
{
    static const uint32_t flags[2] = { 0u, 0x00100000u };
    int                   i;

    printf("slopes\n");
    for (i = 0; i < 2; i++) {
        /* rises 2 per unit of x: nz = 0.447 */
        const float a[3] = { -200, -400, -400 }, u[3] = { 400, 0, 800 }, v[3] = { 0, 800, 0 };
        Entity     *e;
        reset();
        (void)quad(a, u, v, flags[i]);
        start();
        e = actor(NULL, 0, 0, 60, MOVER);
        step(15);
        if (i == 0) {
            ok(pos(e, 0) < -20.0f && !Entity_HasFlag(e, WC_F_GROUNDED),
               "too steep to stand on: slides down, not grounded");
            near_(vel(e, 0), vel(e, 1), 1e-3f, "shipped quirk: y speed repeats x speed");
        } else {
            near_(pos(e, 0), 0.0f, 0.5f, "face flag 0x100000 makes any slope level ground");
            ok(Entity_HasFlag(e, WC_F_GROUNDED), "and grounds the actor");
        }
    }
}

static void actors(void)
{
    Entity         *a, *t, *e;
    const WorldMsg *m;
    int             as, ts, i;

    printf("actors\n");
    reset();
    (void)floor_at(-900, -900, 900, 900, -500, 0);
    start();
    a = actor(&as, 0, 0, 0, WC_F_SOLID | WC_F_NO_SLIDE);
    t = actor(&ts, 100, 0, 0, WC_F_SOLID);
    Entity_SetVelocity(a, 300, 0, 0);
    step(12);
    ok(pos(a, 0) > 77.0f && pos(a, 0) <= 80.0f, "stops at the sum of the radii");
    m = msg(as, 0x11, NULL);
    ok(m != NULL && m->p[0] == 0.0f && m->p[1] == (float)ts &&
           fabsf(fabsf(m->p[2]) - PI) < 1e-3f && m->p[3] == 1.0f,
       "the mover gets 0x11 nz, other, angle, 1");
    ok(is_msg(msg(ts, 0x11, NULL), 0.0f, (float)as, 0.0f, 0.0f),
       "the other gets 0x11 nz, mover, opposite angle, 0");
    near_(pos(t, 0), 100.0f, 0.0f, "the other is not pushed");

    for (i = 0; i < 6; i++) {
        static const char *const name[6] = {
            "a shot passes its shooter", "a shooter passes its own shot",
            "shots of one shooter pass each other", "a non-solid actor is no obstacle",
            "an unlinked actor is no obstacle", "0x2000000 collides with the world only"
        };
        reset();
        (void)floor_at(-900, -900, 900, 900, -500, 0);
        start();
        a = actor(&as, 0, 0, 0, WC_F_SOLID | (i == 5 ? WC_F_WORLD_ONLY : 0u));
        t = actor(&ts, 100, 0, 0, WC_F_SOLID);
        if (i == 0) Entity_SetInt(a, ENTITY_O_SPAWNER / 4u, ts);
        if (i == 1) Entity_SetInt(t, ENTITY_O_SPAWNER / 4u, as);
        if (i == 2) { Entity_SetInt(a, ENTITY_O_SPAWNER / 4u, 77); Entity_SetInt(t, ENTITY_O_SPAWNER / 4u, 77); }
        if (i == 3) Entity_AndFlags(t, ~WC_F_SOLID);
        if (i == 4) Entity_AndFlags(t, ~ENTITY_FLAG_GRID_LINKED);
        Entity_SetVelocity(a, 300, 0, 0);
        step(30);
        ok(pos(a, 0) > 250.0f && msg(ts, 0x11, NULL) == NULL, name[i]);
    }

    /* Standing on one: 0.25 above it, both told, and a tall one is no ground. */
    reset();
    (void)floor_at(-900, -900, 900, 900, 0, 0);
    start();
    t = actor(&ts, 0, 0, 0, WC_F_SOLID);
    a = actor(&as, 0, 0, 50, MOVER);
    Entity_SetFloat(t, ENTITY_O_HEIGHT / 4u, 20.0f);
    step(20);
    near_(pos(a, 2), 20.5f, 1e-2f, "stands 0.5 above a low actor");   /* 0x45f9c0 counts 0.25 too */
    ok(Entity_HasFlag(a, WC_F_GROUNDED) && !(f1(a) & WC_F1_RESTING), "grounded but awake");
    m = msg(as, 0x13, NULL);
    ok(m != NULL && m->p[0] == (float)ts && m->p[1] == 0.0f && m->p[2] == 1.0f && m->p[3] < -100.0f,
       "the lander gets 0x13 other, 0, nz, fall speed");
    ok(is_msg(msg(ts, 0x11, NULL), 1.0f, (float)as, 0.0f, 1.0f), "the other gets 0x11 nz, lander, 0, 1");
    ok(is_msg(msg(ts, 0x15, &i), 0.0f, (float)as, -1.0f, -1.0f) && i > 3, "and 0x15 every frame");
    e = actor(NULL, 200, 0, 0, WC_F_SOLID);
    a = actor(NULL, 200, 0, 50, MOVER);
    (void)e;
    step(10);
    ok(!Entity_HasFlag(a, WC_F_GROUNDED) && (f1(a) & WC_F1_ON_ACTOR), "an actor over 32 tall is no ground");
}

static void brushes(void)
{
    const float     lo[3] = { 50, -100, -50 }, hi[3] = { 60, 100, 50 };
    Entity         *a, *b;
    const WorldMsg *m;
    int             as, bs, c, i;

    printf("polyobjs\n");
    reset();
    (void)floor_at(-900, -900, 900, 900, -500, 0);
    brush(0, lo, hi, 0);
    start();
    a = actor(&as, 0, 0, 0, WC_F_SOLID);
    b = brush_actor(&bs, 0, 0);
    Entity_SetVelocity(a, 300, 0, 0);
    step(30);
    ok(pos(a, 0) > 37.0f && pos(a, 0) <= 40.0f, "a door stops the actor");
    m = msg(bs, 0x11, NULL);
    ok(is_msg(m, 0.0f, (float)as, 0.0f, 0.0f), "and is told who touched it");
    brush_shift(0, 0, 0, 150);
    step(30);
    ok(pos(a, 0) > 200.0f, "once its faces have moved the way is free");
    Entity_SetOrigin(a, 0, 0, 150);
    step(30);
    ok(pos(a, 0) <= 40.0f, "and it blocks where it went");

    for (i = 0; i < 2; i++) {
        reset();
        (void)floor_at(-900, -900, 900, 900, -500, 0);
        brush(0, lo, hi, i == 0 ? 0u : MAP_FF_NOCLIP);
        start();
        a = actor(&as, 0, 0, 0, WC_F_SOLID);
        b = brush_actor(&bs, 0, i == 0 ? WC_F_GHOST : 0u);
        Entity_SetVelocity(a, 300, 0, 0);
        step(20);
        m = msg(bs, 0x11, &c);
        ok(pos(a, 0) > 150.0f, i == 0 ? "a ghost brush lets the actor through"
                                      : "so does one with no-clip faces");
        ok(c >= 1 && is_msg(m, 0.0f, (float)as, 0.0f, 0.0f), "but is told: 0x11 nz, actor, angle, 0");
        ok(msg(as, 0x11, NULL) == NULL, "the actor is not");
    }

    /* A trigger laid over a solid brush, as on DOME's exit gate: 3 units in front of it and
     * linked after it. Retail sweeps the brush linked last first (0x4022f0 puts it at the
     * head of its cells), so an actor already pressed against the gate keeps setting it off. */
    {
        const float front[3] = { 47, -100, -50 }, back[3] = { 55, 100, 50 };
        int         gate;

        reset();
        (void)floor_at(-900, -900, 900, 900, -500, 0);
        brush(0, lo, hi, 0);
        brush(1, front, back, MAP_FF_NOCLIP);
        start();
        a = actor(&as, 39.7f, 0, 0, WC_F_SOLID);
        b = brush_actor(&gate, 0, 0);
        b = brush_actor(&bs, 1, 0);
        for (i = 0; i < 10; i++) {
            Entity_SetVelocity(a, 300, 0, 0);
            step(1);
        }
        (void)msg(bs, 0x11, &c);
        ok(pos(a, 0) <= 40.0f && msg(gate, 0x11, NULL) != NULL, "pressed against a gate");
        ok(c >= 5, "the trigger lying on it goes off");
    }
    (void)b;
}

static void riding(void)
{
    const float lo[3] = { -50, -50, -10 }, hi[3] = { 50, 50, 0 };
    Entity     *a, *b;
    int         as, bs;
    float       x;

    printf("riding\n");
    reset();
    (void)floor_at(-900, -900, 900, 900, -500, 0);
    brush(0, lo, hi, 0);
    start();
    a = actor(&as, 20, 0, 10, MOVER);
    b = brush_actor(&bs, 0, 0);
    step(8);
    near_(pos(a, 2), 1.0f, 1e-2f, "stands 1.0 above a polyobj");
    ok(Entity_GetInt(a, WC_O_RIDING / 4u) == bs, "and rides it");
    x = pos(a, 0);
    Entity_SetFloat(b, WC_O_CARRY / 4u, 60.0f);
    step(1);
    near_(pos(a, 0), x + 60.0f * DT * 0.99f, 1e-2f, "the brush's velocity carries it");
    near_(vel(a, 0), 0.0f, 1e-4f, "without becoming its own");
    Entity_SetFloat(b, WC_O_CARRY / 4u, 0.0f);
    step(1);
    Entity_SetOrigin(a, 20, 0, 1);
    Entity_SetFloat(b, ENTITY_O_YAW / 4u, 0.1f);            /* turned from 0 to 0.1 */
    Entity_SetFloat(b, WC_O_TURN_DELTA / 4u + 2u, -0.1f);
    step(1);
    near_(pos(a, 1), 20.0f * sinf(0.1f) * 0.99f, 2e-2f, "a turning brush carries it round");
    near_(Entity_GetFloat(a, ENTITY_O_YAW / 4u), 0.1f, 1e-4f, "and turns it");
    Entity_SetFloat(b, WC_O_TURN_DELTA / 4u + 2u, 0.0f);
    Entity_SetRaw(b, ENTITY_O_PCSAV_FLAG / 4u, WC_F1_NO_RIDERS);
    step(2);
    ok(Entity_GetInt(a, WC_O_RIDING / 4u) == -1, "+0x120 0x20: not a ride");
}

static void ledge(void)
{
    Entity         *w, *f;
    const WorldMsg *m;
    int             ws;

    printf("ledges\n");
    reset();
    (void)floor_at(-400, -400, 50, 400, 0, 0);
    (void)floor_at(-400, -400, 400, 400, -300, 0);
    start();
    w = actor(&ws, 0, 0, 0.25f, MOVER | WC_F_LEDGE_STOP);
    f = actor(NULL, 0, 100, 0.25f, MOVER);
    Entity_SetFloat(w, WC_O_STEP / 4u, 16.0f);
    Entity_SetFlags(w, Entity_Flags(w) & ~WC_F_FRICTION);
    Entity_SetFlags(f, Entity_Flags(f) & ~WC_F_FRICTION);
    Entity_SetVelocity(w, 150, 0, 0);
    Entity_SetVelocity(f, 150, 0, 0);
    step(30);
    ok(pos(f, 2) < -200.0f, "an ordinary actor walks off");
    ok(pos(w, 2) > 0.0f && pos(w, 0) < 52.0f && pos(w, 0) > 40.0f, "0x2000 stops at the edge");
    m = msg(ws, 0x10, NULL);
    ok(m != NULL && fabsf(m->p[0] - pos(w, 0)) < 1e-3f && fabsf(fabsf(m->p[3]) - PI) < 1e-3f,
       "0x10 = where it stands and the way back");
}

/* 0x4615e0 measures to the edges as pushed out by the probe's hull (radius 1 here). Ahead
 * are edge A, 10 away and square on, and edge B, 1.9 away but at a slant: bare distances
 * along the walk are 10 and 1.9 / 0.2 = 9.5, pushed-out ones 11 and 14.5. */
static void ledge_edges(void)
{
    const float     nx = 0.2f, ny = sqrtf(1.0f - 0.04f);
    const float     tx = nx * 1.9f - ny * 100.0f, ty = ny * 1.9f + nx * 100.0f;
    const float     len = (10.0f - tx) / ny;
    const float     a[3] = { tx, ty - 200.0f, 0 }, v[3] = { 0, 200, 0 };
    const float     u[3] = { ny * len, -nx * len, 0 };
    Entity         *w;
    const WorldMsg *m;
    int             ws;

    reset();
    (void)quad(a, u, v, 0);
    (void)floor_at(-400, -400, 400, 400, -300, 0);
    start();
    w = actor(&ws, 0, 0, 0.25f, WC_F_SOLID | WC_F_GRAVITY | WC_F_LEDGE_STOP);
    Entity_SetVelocity(w, 400, 0, 0);
    step(1);
    m = msg(ws, 0x10, NULL);
    ok(m != NULL && fabsf(fabsf(m->p[3]) - PI) < 1e-3f, "0x10 picks the edge the hull crosses first");
}

static int keeps(const float (*c)[2], int n, const char *want)
{
    uint8_t  out[16];
    uint32_t k, kept;
    int      i;

    reset();
    i = polygon(c, n, 0, 0);
    kept = Map_ConvexOutline(&T.face[i], out, sizeof out);
    if (kept != (uint32_t)strlen(want))
        return 0;
    for (k = 0; k < kept; k++)              /* corner numbers in the order of c[] */
        if (n - 1 - (int)out[k] != want[k] - '0')
            return 0;
    return 1;
}

/* Loader 0x494aec: which corners collision keeps, and what that does to a floor. */
static void outlines(void)
{
    static const float notch[5][2] = { { -100, -100 }, { 100, -100 }, { 0, 0 }, { 100, 100 }, { -100, 100 } };
    static const float square[4][2] = { { 0, 0 }, { 10, 0 }, { 10, 10 }, { 0, 10 } };
    /* corner 3 is convex until corner 4 is gone: only starting over finds it */
    static const float twice[6][2] = { { 0, 0 }, { 10, 0 }, { 10, 10 }, { 7, 9.5f }, { 5, 5 }, { 0, 10 } };
    /* a dent of d in a 10 long side measures 10 d */
    static const float shallow[5][2] = { { 0, 0 }, { 10, 0 }, { 10, 10 }, { 5, 9.9995f }, { 0, 10 } };
    static const float deeper[5][2] = { { 0, 0 }, { 10, 0 }, { 10, 10 }, { 5, 9.998f }, { 0, 10 } };
    Entity *e[4];
    int     i;

    printf("face outlines\n");
    ok(keeps(square, 4, "0123"), "a convex face keeps its corners, in retail's order");
    ok(keeps(notch, 5, "0134"), "an inward corner is dropped");
    ok(keeps(twice, 6, "0125"), "and one that turns inward because of that");
    ok(keeps(shallow, 5, "01234"), "a turn of -0.005 stays");
    ok(keeps(deeper, 5, "0124"), "one of -0.02 goes");
    reset();
    i = polygon(notch, 5, 0, 0);
    T.plane[i].normal[2] = -1.0f;
    T.face[i].flags = MAP_FF_DISAGREE;
    ok(Map_ConvexOutline(&T.face[i], g_kept, sizeof g_kept) == 4u, "measured against the visible side");
    ok(Map_ConvexOutline(&T.face[i], g_kept, 4u) == 0u, "no room: every corner counts");

    reset();
    i = polygon(notch, 5, 0, 1);
    start();
    e[0] = actor(NULL, -50, -80, 10, MOVER);
    e[1] = actor(NULL, 60, 0, 10, MOVER);
    e[2] = actor(NULL, -50, 60, 10, MOVER | WC_F_PLAYER);
    e[3] = actor(NULL, 60, 30, 10, MOVER | WC_F_PLAYER);
    for (i = 0; i < 4; i++)
        Entity_AndFlags(e[i], ~WC_F_SOLID);
    step(15);
    near_(pos(e[0], 2), 0.25f, 1e-3f, "the floor carries beside the notch");
    near_(pos(e[1], 2), 0.25f, 1e-3f, "and, to all but players, across it");
    near_(pos(e[2], 2), 0.25f, 1e-3f, "a player stands on the floor too");
    ok(pos(e[3], 2) < -100.0f, "but falls through the notch: his rounding uses every corner");
}

static void ceilings(void)
{
    const float     a[3] = { -400, -400, 100 }, u[3] = { 0, 800, 0 }, v[3] = { 800, 0, 0 };
    Entity         *e;
    const WorldMsg *m;
    int             s;

    printf("ceilings\n");
    reset();
    (void)floor_at(-400, -400, 400, 400, 0, 0);
    (void)quad(a, u, v, 0x40u);
    start();
    e = actor(&s, 0, 0, 0.25f, WC_F_SOLID);
    Entity_SetVelocity(e, 0, 0, 300);
    step(20);
    near_(pos(e, 2), 100.0f - 40.0f - 1.0f, 1e-2f, "head stops one unit under the ceiling");
    m = msg(s, 0x0f, NULL);
    ok(m != NULL && bits(m->p[0]) == 0x40u && m->p[2] == -1.0f, "and reports it: 0x0f, nz -1");
}

static void turning(void)
{
    Entity *e;
    int     s;

    printf("turning, limits\n");
    reset();
    (void)floor_at(-400, -400, 400, 400, 0, 0);
    start();
    e = actor(&s, 0, 0, 100, WC_F_SOLID);
    Entity_SetFloat(e, 0xccu / 4u, 3.0f);
    Entity_SetFloat(e, 0xd8u / 4u, -0.25f);
    step(1);
    near_(Entity_GetFloat(e, ENTITY_O_YAW / 4u), -0.1f, 1e-5f, "turns toward the target at its speed");
    step(3);
    near_(Entity_GetFloat(e, ENTITY_O_YAW / 4u), -0.25f, 1e-6f, "lands exactly on it");
    near_(Entity_GetFloat(e, 0xccu / 4u), 0.0f, 0.0f, "and stops");
    ok(msg(s, 0x38, NULL) == NULL, "silently, unless +0x120 0x10 is set");
    Entity_SetRaw(e, ENTITY_O_PCSAV_FLAG / 4u, WC_F1_TURN_MSG);
    Entity_SetFloat(e, 0xc4u / 4u, 3.0f);
    Entity_SetFloat(e, 0xd0u / 4u, 0.05f);
    step(2);
    ok(is_msg(msg(s, 0x39, NULL), 0, 0, -1, -1) && msg(s, 0x38, NULL) == NULL, "pitch arrival is 0x39");
    /* 0x46f1b0 lands every axis that is within 0.01 before it turns any: roll (0x3a) is
     * there already, pitch (0x39) gets there by turning, so roll reports first. */
    World_ResetMessages(&T.world);
    e = actor(&s, 0, 0, 100, WC_F_SOLID);
    Entity_SetRaw(e, ENTITY_O_PCSAV_FLAG / 4u, WC_F1_TURN_MSG);
    Entity_SetFloat(e, 0xc4u / 4u, 3.0f);
    Entity_SetFloat(e, 0xd0u / 4u, 0.05f);
    Entity_SetFloat(e, 0xc8u / 4u, 3.0f);
    Entity_SetFloat(e, 0xd4u / 4u, 0.005f);
    step(1);
    ok(msg_place(s, 0x3a) == 0 && msg_place(s, 0x39) == 1, "axes already on target report first");
    near_(Entity_GetFloat(e, 0xa8u / 4u), 0.05f, 1e-6f, "both arrive in that frame");
    /* A speed of the wrong sign makes no difference within 0.01 of the target. */
    e = actor(&s, 0, 0, 100, WC_F_SOLID);
    Entity_SetRaw(e, ENTITY_O_PCSAV_FLAG / 4u, WC_F1_TURN_MSG);
    Entity_SetFloat(e, 0xc4u / 4u, -1.0f);
    Entity_SetFloat(e, 0xd0u / 4u, 0.005f);
    step(1);
    ok(Entity_GetFloat(e, 0xa8u / 4u) == 0.005f && Entity_GetFloat(e, 0xc4u / 4u) == 0.0f &&
           msg_place(s, 0x39) == 0, "within 0.01 it snaps even with a negative speed");
    e = actor(&s, 0, 0, 100, WC_F_SOLID);
    Entity_SetVelocity(e, 20000, 5, 5);
    step(1);
    ok(vel(e, 0) == 0.0f && vel(e, 1) == 0.0f && vel(e, 2) == 0.0f, "over 10000 is stopped");
    Entity_SetVelocity(e, NAN, 0, 0);
    step(1);
    ok(vel(e, 0) == 0.0f && pos(e, 0) == 0.0f, "so is a NaN");
}

static int hook_calls;

static void kill_actor(World *w, Entity *e, int slot)
{
    (void)e;
    hook_calls++;
    Entity_Destroy(w->pool, slot);
    /* what a port hook could leave in the freed slot */
    Entity_SetVelocity(Entity_At(w->pool, slot), 300, 0, 0);
}

static void hooks(void)
{
    WorldMove m;
    Entity   *e;
    int       s;
    float     x;

    printf("port seams\n");
    reset();
    (void)floor_at(-400, -400, 400, 400, 0, 0);
    start();
    e = actor(&s, 5, 0, 100, WC_F_SOLID);
    x = pos(e, 0);
    hook_calls = 0;
    World_SetPreMotion(&T.world, kill_actor);
    T.world.motionFn(&T.world, e, s, DT);
    World_SetPreMotion(&T.world, NULL);
    ok(hook_calls == 1 && !Entity_IsLive(&T.pool, s), "the pre-motion hook may destroy the actor");
    ok(pos(e, 0) != x + 300.0f * DT * 0.99f && !Entity_HasFlag(e, ENTITY_FLAG_GRID_LINKED),
       "whose slot is then not moved");

    e = actor(&s, 0, 0, 100, WC_F_SOLID);
    WorldCollide_Begin(&T.world, s, 0.0f, &m);
    m.origin[0] = 5.0f;
    WorldCollide_Finish(&T.world, &m, 0.0f);
    near_(Entity_GetFloat(e, WC_O_SPEED / 4u), 0.0f, 0.0f, "no time, no speed (not inf)");
}

static void pushing(void)
{
    const float     lo[3] = { -100, -50, 0 }, hi[3] = { -20, 50, 60 };
    const float     by[3] = { 6, 0, 0 };
    const float     up[3] = { 0, 0, 5 }, turn[3] = { 0, 0, 0.2f };
    Entity         *a, *b;
    int             as, bs;
    float           f;

    printf("pushing\n");
    reset();
    (void)floor_at(-400, -400, 400, 400, -0.25f, 0);
    (void)wall_at(20, -400, 400, -1, 100, 0);
    brush(0, lo, hi, 0);
    start();
    a = actor(&as, -9, 0, 0, WC_F_SOLID);
    b = brush_actor(&bs, 0, 0);
    f = WorldCollide_PushLinear(&T.world, bs, by, DT);
    near_(f, 1.0f, 0.0f, "the brush moves its whole step");
    /* 1 unit of air, so 6 + 1 - 1 to go, and the free sweep takes 0.99 of it */
    near_(pos(a, 0), -9.0f + 6.0f * 0.99f, 1e-2f, "and shoves the actor ahead of it");
    ok(is_msg(msg(bs, 0x11, NULL), 0.0f, (float)as, -1.0f, -1.0f), "0x11 = 0, actor");

    Entity_SetOrigin(a, -6, 0, 0);
    (void)WorldCollide_PushLinear(&T.world, bs, by, DT);
    near_(pos(a, 0), -6.0f + 3.0f * 0.99f, 1e-2f, "across a gap of 4 only the rest of it");

    Entity_SetOrigin(a, 9.8f, 0, 0);
    brush_shift(0, 18.8f, 0, 0);
    f = WorldCollide_PushLinear(&T.world, bs, by, DT);
    ok(f < 0.2f, "an actor against a wall holds it up");
    ok(is_msg(msg(bs, 0x14, NULL), (float)as, 0.0f, -1.0f, -1.0f), "0x14 = actor, 0");
    Entity_SetRaw(b, ENTITY_O_PCSAV_FLAG / 4u, WC_F1_CRUSH);
    near_(WorldCollide_PushLinear(&T.world, bs, by, DT), 1.0f, 0.0f, "+0x120 0x40000 crushes on");
    Entity_SetRaw(b, ENTITY_O_PCSAV_FLAG / 4u, WC_F1_NO_PUSH);
    Entity_SetOrigin(a, 9, 0, 0);
    f = pos(a, 0);
    near_(WorldCollide_PushLinear(&T.world, bs, by, DT), 0.0f, 0.0f, "0x800000 just stops");
    near_(pos(a, 0), f, 0.0f, "and moves nobody");

    reset();
    (void)floor_at(-900, -900, 900, 900, -500, 0);
    {
        const float l2[3] = { -50, -50, -10 }, h2[3] = { 50, 50, 0 };
        brush(0, l2, h2, 0);
    }
    start();
    a = actor(&as, 0, 0, 10, MOVER);
    b = brush_actor(&bs, 0, 0);
    step(8);
    near_(WorldCollide_PushLinear(&T.world, bs, up, DT), 1.0f, 0.0f, "a lift rises under a rider");
    brush_shift(0, 0, 0, 5);
    step(1);
    near_(pos(a, 2), 6.0f, 1e-2f, "who goes up with it");
    ok(Entity_GetInt(a, WC_O_RIDING / 4u) == bs, "and stays on");

    /* The same lift with 3 units of headroom. The rider moves up 2 of 8 and is held; the
     * room formula takes its movement along the push from the rider's own move block,
     * whose z the mover has cleared, so those 2 units do not count:
     * (1 - 1.5 + 0) * 0.95 < 0. Counting them would give 1.425 / 8. */
    {
        const float c[3] = { -400, -400, 44 }, cu[3] = { 0, 800, 0 }, cv[3] = { 800, 0, 0 };
        const float l4[3] = { -50, -50, -10 }, h4[3] = { 50, 50, 0 }, up8[3] = { 0, 0, 8 };
        reset();
        (void)quad(c, cu, cv, 0);
        brush(0, l4, h4, 0);
        start();
        a = actor(&as, 0, 0, 1, MOVER);
        b = brush_actor(&bs, 0, 0);
        near_(WorldCollide_PushLinear(&T.world, bs, up8, DT), 0.0f, 0.0f,
              "a rider under a ceiling stops the lift outright");
        near_(pos(a, 2), 3.0f, 1e-2f, "after taking up the headroom");
        ok(is_msg(msg(bs, 0x14, NULL), (float)as, 0.0f, -1.0f, -1.0f), "and 0x14 says so");
    }

    reset();
    (void)floor_at(-900, -900, 900, 900, -500, 0);
    {
        const float l3[3] = { 0, -5, 0 }, h3[3] = { 100, 5, 60 };
        brush(0, l3, h3, 0);
    }
    start();
    a = actor(&as, 60, 16, 0, WC_F_SOLID);
    b = brush_actor(&bs, 0, 0);
    Entity_SetFloat(b, ENTITY_O_RADIUS / 4u, 110.0f);
    near_(WorldCollide_PushTurn(&T.world, bs, turn, DT), 1.0f, 0.0f, "a swinging door is not held up");
    ok(pos(a, 1) > 24.0f, "and sweeps the actor along");
    ok(is_msg(msg(bs, 0x11, NULL), 0.0f, (float)as, -1.0f, -1.0f), "0x11 again");
}

/* ---- who can be in the way ----------------------------------------------- */

static int RND(int m)
{
    static uint32_t r = 1u;

    r = r * 1664525u + 1013904223u;
    return (int)(r >> 8) % m;
}

/* The interval test against the floor it replaces: random points and rectangles, points on
 * and right beside cell borders, denormals, signed zeros, infinities and NaN. */
static void cell_test(void)
{
    static const float odd[] = { 0.0f, -0.0f, 1e-45f, -1e-45f, 1e-38f, -1e-38f, 1e30f, -1e30f,
                                 INFINITY, -INFINITY, NAN };
    PhysGrid g;
    long     n = 0, wrong = 0, yes = 0;
    int      i, k;

    memset(&g, 0, sizeof g);
    for (i = 0; i < 400000; i++) {
        float v[2];
        int   c[4];

        if (i % 1000 == 0) {
            g.cols = 1u + (uint32_t)RND(40);
            g.rows = 1u + (uint32_t)RND(40);
            g.originX = (float)(RND(16000) - 8000) + ((i % 3000) ? 0.0f : 0.37f);
            g.originY = (float)(RND(16000) - 8000);
        }
        for (k = 0; k < 2; k++) {
            const float    o = k ? g.originY : g.originX;
            const uint32_t cells = k ? g.rows : g.cols;
            const int      a = RND((int)cells), b = RND((int)cells);

            c[k * 2] = a < b ? a : b;
            c[k * 2 + 1] = a < b ? b : a;
            switch (RND(4)) {
            case 0:  v[k] = o + (float)RND(1000000) * 0.0137f - 1000.0f;                 break;
            case 1:  v[k] = o + 256.0f * (float)(RND((int)cells + 6) - 3);               break;
            case 2:  v[k] = nextafterf(o + 256.0f * (float)(RND((int)cells + 6) - 3),
                                       RND(2) ? 1e9f : -1e9f);                           break;
            default: v[k] = o + odd[RND((int)(sizeof odd / sizeof odd[0]))];             break;
            }
        }
        k = WorldCollide_CellTest(v, c, &g, 1);
        yes += k;
        wrong += k != WorldCollide_CellTest(v, c, &g, 0);
        n++;
    }
    printf("  %ld points, %ld in reach\n", n, yes);
    ok(wrong == 0 && yes > n / 100 && yes < n, "the interval test agrees with the floor");
}

static int late_slot, late_at;

static void make_solid(World *w, Entity *e, int slot)
{
    (void)e;
    if (slot == late_at)
        Entity_OrFlags(Entity_At(w->pool, late_slot), WC_F_SOLID);
}

/* `first` moves before the obstacle at x = 40 is solid and so makes the pass look at the
 * pool; `second` moves after. */
static void lists(void)
{
    const float lo[3] = { -100, 150, 0 }, hi[3] = { -20, 250, 60 }, by[3] = { 6, 0, 0 };
    Entity     *first, *second, *late, *rider;
    int         fs, ss, ls, bs, rs;

    printf("who can be in the way\n");
    cell_test();
    reset();
    (void)floor_at(-400, -400, 400, 400, -0.25f, 0);
    brush(0, lo, hi, 0);
    start();
    late = actor(&ls, 40, 0, 0, 0);
    first = actor(&fs, 0, -100, 0, WC_F_SOLID);
    second = actor(&ss, 0, 0, 0, WC_F_SOLID);
    (void)brush_actor(&bs, 0, 0);
    late_slot = ls;
    late_at = ss;
    Entity_SetVelocity(first, 900, 0, 0);
    Entity_SetVelocity(second, 900, 0, 0);
    World_SetPreMotion(&T.world, make_solid);
    step(1);
    World_SetPreMotion(&T.world, NULL);
    ok(pos(first, 0) > 25.0f, "the first mover has the way free");
    ok(pos(second, 0) < 20.0f, "an actor that turns solid in mid-pass stops the next one");

    /* Same pass conditions, no hook: a spawn between two movers. */
    Entity_SetOrigin(first, 0, -100, 0);
    Entity_SetOrigin(second, 0, 0, 0);
    Entity_SetOrigin(late, 40, 0, 300);
    Entity_SetVelocity(first, 900, 0, 0);
    Entity_SetVelocity(second, 900, 0, 0);
    T.world.motionFn(&T.world, first, fs, DT);
    (void)actor(NULL, 40, 0, 0, WC_F_SOLID);
    T.world.motionFn(&T.world, second, ss, DT);
    ok(pos(second, 0) < 20.0f, "so does one spawned between two movers");

    /* A brush pushes outside the pass; meanwhile the pool was
     * edited behind the mover's back: one actor became solid, another was put elsewhere. */
    step(1);
    rider = actor(&rs, -9, 200, 0, 0);
    step(1);
    Entity_OrFlags(rider, WC_F_SOLID);
    Entity_SetOrigin(late, -9, 160, 0);
    near_(WorldCollide_PushLinear(&T.world, bs, by, DT), 1.0f, 0.0f, "a push outside the pass");
    near_(pos(rider, 0), -9.0f + 6.0f * 0.99f, 1e-2f, "shoves the actor that has just turned solid");
    near_(pos(late, 0), -9.0f + 6.0f * 0.99f, 1e-2f, "and the one that was just put there");

    /* Two movers in one pass, the first coming from three cells away: the second must meet
     * it where it is now. */
    Entity_SetOrigin(late, 0, -300, 0);
    Entity_SetVelocity(late, 0, 9900, 0);
    Entity_SetOrigin(second, -40, 40, 0);
    Entity_SetVelocity(second, 900, 0, 0);
    Entity_SetOrigin(first, 300, 300, 0);
    step(1);
    ok(pos(late, 1) > 20.0f && pos(second, 0) < -14.0f, "a mover is met at its new place");
}

/* `change` happens between two movers of one pass, unannounced; 1 = the second mover ran into
 * the obstacle that made. */
static int met_after(void (*change)(Entity *late, int slot), float x, float z, float tall,
                     uint32_t flags)
{
    Entity *first, *second, *late;
    int     fs, ss, ls;

    reset();
    (void)floor_at(-400, -400, 400, 400, -0.25f, 0);
    start();
    late = actor(&ls, x, 0, z, flags);
    Entity_SetFloat(late, ENTITY_O_HEIGHT / 4u, tall);
    first = actor(&fs, 0, -100, 0, 0);
    second = actor(&ss, 0, 0, 0, 0);
    Entity_SetVelocity(first, 900, 0, 0);
    Entity_SetVelocity(second, 900, 0, 0);
    T.pool.cursor = (uint32_t)ls + 1u;
    T.world.motionFn(&T.world, first, fs, DT);
    if (change != NULL)
        change(late, ls);
    T.world.motionFn(&T.world, second, ss, DT);
    return pos(second, 0) < 20.0f;
}

static void turn_solid(Entity *late, int slot) { (void)slot; Entity_OrFlags(late, WC_F_SOLID); }
static void grow(Entity *late, int slot)
{
    (void)slot;
    Entity_SetFloat(late, ENTITY_O_HEIGHT / 4u, 100.0f);
}
/* The new actor gets the slot, and the pool the cursor and the live count, of the old one. */
static void replace(Entity *late, int slot)
{
    const uint32_t cursor = T.pool.cursor, live = T.pool.liveCount;
    int            now;

    (void)late;
    Entity_Destroy(&T.pool, slot);
    T.pool.cursor = (uint32_t)slot;
    (void)actor(&now, 40, 0, 0, WC_F_SOLID);
    ok(now == slot && T.pool.cursor == cursor && T.pool.liveCount == live, "same slot, cursor and count");
}

static void lists_unannounced(void)
{
    printf("changes between two movers that nobody announced\n");
    ok(!met_after(NULL, 40, 0, 40, 0) && met_after(NULL, 40, 0, 40, WC_F_SOLID), "(the obstacle works)");
    ok(met_after(turn_solid, 40, 0, 40, 0), "an actor turned solid");
    ok(!met_after(NULL, -3000, 0, 40, WC_F_SOLID) && met_after(replace, -3000, 0, 40, WC_F_SOLID),
       "a slot was reused");
    ok(!met_after(NULL, 40, -80, 10, WC_F_SOLID) && met_after(grow, 40, -80, 10, WC_F_SOLID),
       "an actor grew taller");
}

static uint32_t g_roll;
static uint32_t roll(void *user) { (void)user; return g_roll; }

/* 0x460d80: how often a floor that hurts says so. For every value the random byte can take,
 * one tick of an actor standing on it. */
static void hurting(void)
{
    static const struct { float dt; int ticks; } rate[] = {     /* nearest(0.2 / dt) */
        { 1.0f / 60.0f, 12 }, { 1.0f / 35.0f, 7 }, { 1.0f / 30.0f, 6 }, { 0.045f, 4 },
        { 0.08f, 3 }, { 0.0571f, 4 }, { 0.2f, 1 } };
    unsigned i;
    int      k, s, n;
    Entity  *e;

    printf("a floor that hurts\n");
    for (i = 0; i < sizeof rate / sizeof rate[0]; i++) {
        int told = 0, wrong = 0, asleep = 0;

        reset();
        (void)floor_at(-400, -400, 400, 400, 0, 0x02000000u);
        start();
        PcodePrims_SetRandProvider(roll, NULL);
        g_roll = 32767u;                                        /* the byte is 255 */
        e = actor(&s, 0, 0, 0.25f, MOVER);
        for (k = 0; k < 256; k++) {
            int before;

            (void)msg(s, 0x16, &before);
            g_roll = (uint32_t)((double)k / 0.007782219909131527 + 0.5);
            T.world.motionFn(&T.world, e, s, rate[i].dt);
            (void)msg(s, 0x16, &n);
            told += n - before;
            wrong += (n - before) != (k % rate[i].ticks == 0);
            asleep += (f1(e) & WC_F1_RESTING) != 0u;
            if (n > 20) World_ClearMessages(&T.world, s);
        }
        ok(wrong == 0 && asleep == 0 && told == (256 + rate[i].ticks - 1) / rate[i].ticks,
           "tells him on every multiple of the ticks in 0.2 s");
    }
    PcodePrims_SetRandProvider(NULL, NULL);
}

/* The kept face heights belong to one split of the faces into world and polyobj. */
static void split_changes(void)
{
    const float lo[3] = { -100, -100, 0 }, hi[3] = { 100, 100, 60 };
    Entity     *e;

    printf("the polyobj table changes without a reset\n");
    reset();
    (void)floor_at(-400, -400, 400, 400, -0.25f, 0);
    brush(0, lo, hi, 0);
    start();
    e = actor(NULL, 0, 0, 80, MOVER);
    step(1);                                /* makes the heights; the box belongs to nobody */
    Entity_SetOrigin(e, 0, 0, 80);
    Entity_SetVelocity(e, 0, 0, 0);
    T.map.polyobjCount = 0;                 /* now it is part of the world */
    step(30);
    near_(pos(e, 2), 60.25f, 0.3f, "an actor lands on what has become a world face");
}

/* An actor that moved a little and was put back: linked last, but otherwise as it was. */
static void nudge(Entity *e, int slot)
{
    float at[3];

    Entity_GetOrigin(e, at);
    Entity_SetVelocity(e, 0, 0, 120);
    T.world.motionFn(&T.world, e, slot, DT);
    Entity_SetOrigin(e, at[0], at[1], at[2]);
    Entity_SetVelocity(e, 0, 0, 0);
}

/* Who is stood on: 0x15 goes to the actor underfoot. x1, x2: two crates, the first spawned
 * first; `moved`: which of them has moved since (3: the first, then the second). */
static int underfoot(float x1, float x2, int moved)
{
    Entity *a, *b;
    int     as, bs;

    reset();
    (void)floor_at(-400, -400, 400, 400, 0, 0);
    start();
    a = actor(&as, x1, 0, 0, WC_F_SOLID);
    b = actor(&bs, x2, 0, 0, WC_F_SOLID);
    Entity_SetFloat(a, ENTITY_O_HEIGHT / 4u, 20.0f);
    Entity_SetFloat(b, ENTITY_O_HEIGHT / 4u, 20.0f);
    if ((moved & 1) != 0) nudge(a, as);
    if ((moved & 2) != 0) nudge(b, bs);
    (void)actor(NULL, 0.5f * (x1 + x2), 0, 25, MOVER);
    step(8);
    if ((msg(as, 0x15, NULL) != NULL) == (msg(bs, 0x15, NULL) != NULL))
        return 0;
    return msg(as, 0x15, NULL) != NULL ? 1 : 2;
}

/* Who is run into: 0x11 goes to the actor or brush that was hit. */
static int run_into(int moved)
{
    Entity *a, *b, *m;
    int     as, bs;

    reset();
    (void)floor_at(-900, -900, 900, 900, -500, 0);
    start();
    a = actor(&as, 100, 0, 0, WC_F_SOLID);
    b = actor(&bs, 100, 0, 0, WC_F_SOLID);
    if ((moved & 1) != 0) nudge(a, as);
    if ((moved & 2) != 0) nudge(b, bs);
    m = actor(NULL, 60, 0, 0, WC_F_SOLID | WC_F_NO_SLIDE);
    Entity_SetVelocity(m, 900, 0, 0);
    step(3);
    if ((msg(as, 0x11, NULL) != NULL) == (msg(bs, 0x11, NULL) != NULL))
        return 0;
    return msg(as, 0x11, NULL) != NULL ? 1 : 2;
}

/* Retail's cells are lists with the last linked at the head, and a move links again. */
static void order(void)
{
    const float     lo[3] = { -50, -50, -10 }, hi[3] = { 50, 50, 0 };
    const float     glo[3] = { 50, -100, -50 }, ghi[3] = { 60, 100, 50 };
    const float     push[3] = { 12, 0, 0 };
    Entity         *a, *b;
    const WorldMsg *m;
    uint32_t       *cell, n, c, t;
    int             as, bs, i, k;

    printf("order of visiting\n");
    /* The floor is whoever is met last: linked first, or in a later cell (one starts at 24). */
    ok(underfoot(-8, 8, 0) == 1, "on two crates: the one spawned first is the floor");
    ok(underfoot(-8, 8, 1) == 2, "once that has moved, the other is");
    ok(underfoot(-8, 8, 3) == 1, "once both have, the one that moved first");
    ok(underfoot(16, 32, 0) == 2, "in two cells: the one in the second cell");
    ok(underfoot(32, 16, 0) == 1, "whichever of them that is");
    ok(underfoot(16, 32, 2) == 2, "and whoever moved");
    /* The first of equal hits counts. */
    ok(run_into(0) == 2, "running into two at once: the one spawned last is hit");
    ok(run_into(1) == 1, "or the one that has moved since");
    ok(run_into(3) == 2, "or the one that moved last");

    /* Two brushes with one top: the rider goes by the head of the cell, the array's end. */
    for (k = 0; k < 2; k++) {
        reset();
        (void)floor_at(-900, -900, 900, 900, -500, 0);
        brush(0, lo, hi, 0);
        brush(1, lo, hi, 0);
        start();
        (void)brush_actor(&as, 0, 0);
        (void)brush_actor(&bs, 1, 0);
        for (c = 0; k == 1 && c < T.world.grids->polyobjs.cols * T.world.grids->polyobjs.rows; c++) {
            cell = T.world.grids->polyobjs.cells[c];
            n = T.world.grids->polyobjs.counts[c];
            if (n == 2u) { t = cell[0]; cell[0] = cell[1]; cell[1] = t; }
        }
        ok(!WorldCollide_BrushFirst(&T.world.grids->polyobjs, &T.map, 0, 0, 1, 1) &&
           WorldCollide_BrushFirst(&T.world.grids->polyobjs, &T.map, 0, 0, 1 - k, k),
           "a brush is not before itself");
        a = actor(NULL, 0, 0, 10, MOVER);
        step(8);
        ok(Entity_GetInt(a, WC_O_RIDING / 4u) == (k == 0 ? bs : as),
           k == 0 ? "of two level brushes the one filed last is ridden" : "refiled: the other one");
    }

    /* A gate reaching over two cells (one starts at y 24) with a trigger lying on it, linked
     * later: the gate is met first when it is alone in the first of the cells. */
    for (k = 0; k < 2; k++) {
        const float front[3] = { 47, k == 0 ? -100.0f : 25.0f, -50 }, back[3] = { 55, 100, 50 };

        reset();
        (void)floor_at(-900, -900, 900, 900, -500, 0);
        brush(0, glo, ghi, 0);
        brush(1, front, back, MAP_FF_NOCLIP);
        start();
        a = actor(NULL, 39.7f, 24, 0, WC_F_SOLID);
        (void)brush_actor(&as, 0, 0);
        (void)brush_actor(&bs, 1, 0);
        for (i = 0; i < 10; i++) {
            Entity_SetVelocity(a, 300, 0, 0);
            step(1);
        }
        (void)msg(bs, 0x11, &i);
        ok(k == 0 ? i >= 5 : i <= 1, k == 0 ? "a trigger in both cells of the gate goes off"
                                            : "one in the second cell only does not");
    }

    /* A push goes the other way: whoever was met last is moved and reported first. */
    for (k = 0; k < 4; k++) {
        static const char *const name[4] = {
            "pushed: the one spawned first is reported first", "once it has moved, the other is",
            "of two cells the second goes first", "a pushed actor counts as moved"
        };
        reset();
        (void)floor_at(-900, -900, 900, 900, -500, 0);
        brush(0, glo, ghi, 0);
        start();
        a = actor(&as, 71, -40, 0, WC_F_SOLID);
        b = actor(&bs, 71, k == 2 ? 40.0f : 0.0f, 0, WC_F_SOLID);
        (void)brush_actor(&i, 0, 0);
        if (k == 1) nudge(a, as);
        if (k == 3) {
            Entity_SetOrigin(b, 300, 0, 0);
            (void)WorldCollide_PushLinear(&T.world, i, push, DT);
            Entity_SetOrigin(a, 71, -40, 0);
            Entity_SetOrigin(b, 71, 0, 0);
            World_ClearMessages(&T.world, i);
        }
        (void)WorldCollide_PushLinear(&T.world, i, push, DT);
        m = msg(i, 0x11, NULL);
        ok(m != NULL && m->p[1] == (float)(k == 0 ? as : bs), name[k]);
    }
}

/* What rises above everything is moved without a trace. Everything can change. */
static void rising(void)
{
    Entity *item, *mover;
    int     k;

    printf("rising above everything\n");
    for (k = 0; k < 5; k++) {
        static const char *const name[5] = {
            "an item rises freely", "until a new actor is over it", "or one that has turned solid",
            "or one that moved there in the same pass", "or a brush that was put there"
        };
        const float lo[3] = { -50, -50, -200 }, hi[3] = { 50, 50, -100 };

        reset();
        (void)floor_at(-900, -900, 900, 900, -500, 0);
        brush(0, lo, hi, 0);
        start();
        (void)brush_actor(NULL, 0, 0);
        mover = actor(NULL, 0, 0, 450, k == 2 ? 0 : WC_F_SOLID);        /* moves before the item */
        item = actor(NULL, 0, 0, 560, 0);
        Entity_SetVelocity(item, 0, 0, 500);
        if (k == 2) Entity_SetOrigin(mover, 0, 0, 612);
        step(1);
        near_(pos(item, 2), 560.0f + 500.0f * DT, 1e-3f, "free at first");
        Entity_SetOrigin(item, 0, 0, 560);
        if (k == 1) (void)actor(NULL, 0, 0, 601, WC_F_SOLID);
        if (k == 2) { Entity_OrFlags(mover, WC_F_SOLID); Entity_SetOrigin(mover, 0, 0, 601); }
        if (k == 3) { Entity_SetOrigin(mover, 0, 0, 450); Entity_SetVelocity(mover, 0, 0, 151.0f / DT); }
        if (k == 4) brush_shift(0, 0, 0, 801);
        step(1);
        near_(pos(item, 2), k == 0 ? 560.0f + 500.0f * DT : 560.0f, 1e-3f, name[k]);
    }
    {   /* A brush at a NaN hides nothing: the one over the item still counts, whatever moves after. */
        const float      lo[3] = { -50, -50, 601 }, hi[3] = { 50, 50, 700 };
        static WorldMove m;                 /* large */
        int              slot, i;

        reset();
        (void)floor_at(-900, -900, 900, 900, -500, 0);
        brush(0, lo, hi, 0);
        brush(1, lo, hi, 0);
        start();
        (void)brush_actor(NULL, 0, 0);
        (void)brush_actor(NULL, 1, 0);
        T.pmax[5] = NAN;
        item = actor(&slot, 0, 0, 560, 0);
        Entity_SetVelocity(item, 0, 0, 500);
        WorldCollide_ListsDrop();
        WorldCollide_ListsKeep(1);
        for (i = 0; i < 2; i++) {
            WorldCollide_Begin(&T.world, slot, DT, &m);
            m.delta[2] = 500.0f * DT;
            (void)WorldCollide_Move(&T.world, &m, DT);
            near_(m.origin[2], 560.0f, 1e-3f, i ? "the same after another brush has moved" : "a brush in the way");
            WorldCollide_ListsBrushTop(50.0f);
        }
        WorldCollide_ListsKeep(0);
        WorldCollide_ListsDrop();
    }
}

/* An arm that swings up about its roll axis while it points 0.5 round, as MISSION's catapult
 * does at 0.066. The numbers are the products retail forms (0x43edb0, 0x43f3c0), worked out
 * apart from the port; in brackets what a rigid turn would give. */
static void swinging_arm(void)
{
    const float lo[3] = { -150, -50, -10 }, hi[3] = { -50, 50, 0 };
    const float before[3] = { 0, 0, 0.5f }, after[3] = { 0, -0.2f, 0.5f }, turn[3] = { 0, -0.2f, 0 };
    const float pivot[3] = { 0, 0, 0 }, at[3] = { -100, 10, 1 };
    Entity     *a, *b;
    float       by[3];
    int         as, bs, i;

    printf("an arm that swings up\n");
    WorldCollide_TurnOffset(pivot, before, after, at, by);
    near_(by[0], 2.19201f, 1e-3f, "a rider is carried about the world's axis (1.63)");
    near_(by[1], 0.0f, 1e-3f, "and not sideways (0.89)");
    near_(by[2], 19.84700f, 1e-3f, "and up (16.46)");

    reset();
    (void)floor_at(-400, -400, 400, 400, -200, 0);
    brush(0, lo, hi, 0);
    start();
    a = actor(&as, at[0], at[1], at[2], WC_F_SOLID);
    b = brush_actor(&bs, 0, 0);
    Entity_SetFloat(b, ENTITY_O_YAW / 4u, 0.5f);
    Entity_SetFloat(b, ENTITY_O_RADIUS / 4u, 200.0f);
    near_(WorldCollide_PushTurn(&T.world, bs, turn, DT), 1.0f, 0.0f, "the arm swings");
    near_(pos(a, 0), -100.0f + 2.09334f, 1e-3f, "who lies on it is thrown along it (1.77)");
    near_(pos(a, 1), 10.0f + 1.14360f, 1e-3f, "to the side (0.97)");
    near_(pos(a, 2), 22.81571f, 1e-3f, "and up (19.09)");

    /* The same with a pitch that has a speed but is at its goal, so that its step is 0: it
     * counts as turning (line 92640) and stays out of the sum, which leaves the direction as above. */
    Entity_SetOrigin(a, at[0], at[1], at[2]);
    Entity_SetFloat(b, ENTITY_O_PITCH / 4u, 0.05f);
    Entity_SetFloat(b, WC_O_TURN_SPEED / 4u, 1.0f);
    (void)WorldCollide_PushTurn(&T.world, bs, turn, DT);
    ok(pos(a, 0) > -99.0f, "a pitch at its goal: he is thrown");
    near_((pos(a, 1) - at[1]) / (pos(a, 0) - at[0]), 0.54630f, 1e-3f, "in the same direction");
    Entity_SetFloat(b, ENTITY_O_PITCH / 4u, 0.0f);
    Entity_SetFloat(b, WC_O_TURN_SPEED / 4u, 0.0f);

    /* A step in which his place moves by 1 or less touches nobody (line 92809): from a certain
     * step rate on NUCLEAR's revolving door goes through people, in retail as here. */
    for (i = 0; i < 2; i++) {
        const float small[3] = { 0, i == 0 ? -0.0085f : -0.0095f, 0 };

        Entity_SetOrigin(a, at[0], at[1], at[2]);
        World_ClearMessages(&T.world, bs);
        (void)WorldCollide_PushTurn(&T.world, bs, small, DT);
        ok((msg(bs, 0x11, NULL) != NULL) == (i == 1), i == 0 ? "by 0.94 it does not touch him" : "by 1.04 it does");
    }
}

/* The frame of a shot, in the order of a tick: the script has set the bit and the speed, the arm
 * swings and pushes, then the man on it moves. */
enum { SHOT_ROLL = 1, SHOT_YAW = 2, SHOT_NO_RIDERS = 4, SHOT_UP = 8, SHOT_RIDES = 16 };

static void shot(float dt, int how, float at[3], float v[3])
{
    const float lo[3] = { -150, -50, -10 }, hi[3] = { -50, 50, 0 };
    const float by = 3.14159f * dt, turn[3] = { 0, (how & SHOT_ROLL) != 0 ? -by : 0.0f,
                                                (how & SHOT_YAW) != 0 ? -by : 0.0f };
    Entity     *a, *b;
    int         as, bs, i;

    reset();
    (void)floor_at(-900, -900, 900, 900, -200, 0);
    brush(0, lo, hi, 0);
    start();
    a = actor(&as, -100, 0, 1, MOVER);
    b = brush_actor(&bs, 0, 0);
    Entity_SetFloat(b, ENTITY_O_RADIUS / 4u, 200.0f);
    Entity_SetInt(a, WC_O_RIDING / 4u, (how & SHOT_RIDES) != 0 ? bs : -1);
    if ((how & SHOT_NO_RIDERS) != 0)
        Entity_SetRaw(b, ENTITY_O_PCSAV_FLAG / 4u, WC_F1_NO_RIDERS);
    Entity_SetVelocity(a, 600, 0, (how & SHOT_UP) != 0 ? 1300.0f : 0.0f);
    (void)WorldCollide_PushTurn(&T.world, bs, turn, dt);
    Entity_SetFloat(b, ENTITY_O_ROLL / 4u, turn[1]);
    Entity_SetFloat(b, ENTITY_O_YAW / 4u, turn[2]);
    for (i = 0; i < 3; i++)                                 /* before less after */
        Entity_SetFloat(b, WC_O_TURN_DELTA / 4u + (unsigned)i, -turn[i]);
    T.world.motionFn(&T.world, a, as, dt);
    Entity_GetOrigin(a, at);
    Entity_GetVelocity(a, v);
}

/* PD-WM4: how far the arm throws him does not depend on the frame time, from 20 frames a second
 * on (to 3 units: the arm's arc is made up in one piece). A longer frame, and every other brush,
 * actor and speed, keep the time they had. */
static void throwing(void)
{
    static const int   rate[] = { 25, 30, 45, 50, 60, 72, 144 };
    static const struct { int how; const char *what; } other[] = {
        { SHOT_ROLL | SHOT_NO_RIDERS | SHOT_UP, "not off an arm he did not stand on" },
        { SHOT_ROLL | SHOT_UP | SHOT_RIDES, "not off an arm that lets him ride" },
        { SHOT_YAW | SHOT_NO_RIDERS | SHOT_UP | SHOT_RIDES, "not off a brush that turns level" },
        { SHOT_NO_RIDERS | SHOT_UP | SHOT_RIDES, "not off a brush that stands still" } };
    const int   all = SHOT_ROLL | SHOT_NO_RIDERS | SHOT_UP | SHOT_RIDES;
    const float g = T.world.params.a_gravity;
    float       ref[3], at[3], v[3], refv[3];
    unsigned    i;

    printf("an arm that throws\n");
    shot(1.0f / 15.0f, all, at, v);
    near_(v[2], 1300.0f - g / 15.0f, 1e-2f, "at 15 frames a second: that frame's time");
    shot(0.05f, all, ref, refv);
    near_(refv[2], 1300.0f - g / 20.0f, 1e-2f, "at 20 also");
    ok(ref[2] > 1.0f + 0.05f * (1300.0f - g / 20.0f) + 20.0f, "the arm adds to his height");
    for (i = 0; i < sizeof rate / sizeof rate[0]; i++) {
        char what[64];

        shot(1.0f / (float)rate[i], all, at, v);
        (void)snprintf(what, sizeof what, "at %d as far as at 20", rate[i]);
        near_(at[0], ref[0], 3.0f, what);
        near_(at[2], ref[2], 1.5f, "and as high");
        near_(v[2], refv[2], 1e-2f, "and as fast");
    }
    for (i = 0; i < sizeof other / sizeof other[0]; i++) {
        shot(1.0f / 60.0f, other[i].how, at, v);
        near_(v[2], 1300.0f - g / 60.0f, 1e-2f, other[i].what);
    }
    shot(1.0f / 60.0f, all & ~SHOT_UP, at, v);
    ok(at[0] < -100.0f + 600.0f / 60.0f + 5.0f, "nor one who does not go up");
}

int main(void)
{
    Zone *zone;

    if (PAL_Init() != PAL_OK || (zone = Zone_Create("collide", 32u << 20)) == NULL)
        return 1;
    Zone_SetCurrent(zone);
    T.map.zone = zone;
    falling();
    friction();
    walls();
    gates();
    steps();
    slopes();
    actors();
    brushes();
    riding();
    ledge();
    ledge_edges();
    outlines();
    ceilings();
    turning();
    hooks();
    pushing();
    lists();
    lists_unannounced();
    split_changes();
    hurting();
    order();
    rising();
    swinging_arm();
    throwing();
    Phys_FreeGrids(&T.world.embeddedGrids);
    printf("\n%s (%d failures)\n", failures == 0 ? "PASS" : "FAIL", failures);
    Zone_Destroy(zone);
    PAL_Shutdown();
    return failures != 0;
}
