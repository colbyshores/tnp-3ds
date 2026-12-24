/*
 * world_collide.c — see world_collide.h. Spec-derived (GPL v2 posture); retail functions
 * are cited by address, line numbers are those of the decompiled listing.
 *
 * SHAPE OF A MOVE (0x461700, line 88718): lift the actor by its step height and by any
 * upward motion, slide it horizontally, then drop it back. Whatever the drop lands on is
 * the floor; landing leaves the actor 0.25 above world floor and 1.0 above a polyobj, so
 * "standing" actors are never in contact and the horizontal sweep does not catch.
 *
 * HULL. Against a face the mover is an ellipsoid (radius, radius, height/2) round its
 * middle, clipped against the face's front, back and edge planes pushed out by the
 * ellipsoid's reach (0x465080, 0x4656d0). Players (+0x11c 0x4000000) also clip against a
 * plane facing the nearest point of the face, which rounds edges off (0x466cd0). Actors
 * are upright cylinders to each other (0x45f7b0, 0x4658a0).
 *
 * PORT DECISIONS
 *   PD-WC1 Candidates. Actors come from a scan of the entity pool instead of the
 *          intrusive cell lists: the grid-linked flag, and the actor's cell lying within
 *          one of the sweep's cells, stand in for list membership. The scan is in slot
 *          order; where retail's order shows, it is restored from the time of linking and
 *          the order of the brush cells (world_collide.h, WorldCollide_ActorKey): which
 *          triggers a sweep touches before a solid brush cuts it short, who gets a tie, and
 *          which of several actors underfoot is the floor (the last one met).
 *   PD-WC2 The port keeps vertices in disk order and retail reverses them on loading (line
 *          124178), so corners are visited last to first. The winding decides which side of
 *          an edge is the face, as in retail (0x46d6a0): 355 of 207000 faces in the shipped
 *          maps, nearly all slivers, are wound against their plane. Their edge planes face
 *          inwards, which leaves them solid only near their narrow end, there and here.
 *   PD-WC3 Fixed-size lists: a move keeps up to WC_MAX_TOUCH touched triggers and
 *          WC_MAX_EVENT events. Retail shares a pool of 256 touches between all moves and
 *          dies on event overflow; the port drops the excess.
 *   PD-WC4 An actor whose origin is the pivot of a turning brush is not pushed. Retail never
 *          gets past him (0x467c20, line 92813: its loop goes on with the same actor).
 *
 * Provenance: spec-derived (GPL v2 posture), see world_collide.h.
 */
#include "world_collide.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#include "world_msg.h"

#include "../entity/entity.h"
#include "../map/map.h"
#include "pal.h"
#include "../pcode/prims.h"
#include "../physics/physics.h"

#define M_FACES      0x001u
#define M_ACTORS     0x002u
#define M_POLYOBJS   0x004u
#define M_SLIDE      0x008u
#define M_STEP       0x010u
#define M_GRAVITY    WC_MASK_GRAVITY
#define M_GROUNDED   0x080u
#define M_NO_ASLIDE  0x200u
#define M_RESTING    0x400u
#define M_QUIET      0x800u

#define FF_LIQUID    0x00000008u
#define FF_80        0x00000080u
#define FF_WALKABLE  0x00100000u   /* counts as level ground however steep */
#define FF_SURFACE   0x0e000000u   /* periodic message 0x16                */

#define WALK_NZ      0.707
#define PI_F         3.1415927f
#define TWO_PI       6.2831855f

/* ---- small helpers ------------------------------------------------------ */

static float   getf(const Entity *e, unsigned off) { return Entity_GetFloat(e, off / 4u); }
static void    setf(Entity *e, unsigned off, float v) { Entity_SetFloat(e, off / 4u, v); }
static int32_t geti(const Entity *e, unsigned off) { return Entity_GetInt(e, off / 4u); }
static uint32_t flags1_of(const Entity *e) { return Entity_GetRaw(e, ENTITY_O_PCSAV_FLAG / 4u); }

static float len3(const float v[3]) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
static double dot(const double a[3], const double b[3])
{ return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

static float bits_as_float(uint32_t u) { float f; memcpy(&f, &u, sizeof f); return f; }

/* Out of the plane's stored form: n.x + w = 0, n on the visible side (0x46dab0). */
static double face_plane(const MapFace *f, double n[3])
{
    double s = (f->flags & MAP_FF_DISAGREE) != 0u ? -1.0 : 1.0;
    int    i;

    for (i = 0; i < 3; i++)
        n[i] = s * (double)f->plane->normal[i];
    return -s * (double)f->plane->dist;
}

static float face_nz(const MapFace *f)
{
    return (f->flags & MAP_FF_DISAGREE) != 0u ? -f->plane->normal[2] : f->plane->normal[2];
}

/* i < 2 * vertexCount. (No remainder: the 3DS has no instruction to divide with.) */
static void vertex(const MapFace *f, uint32_t i, double v[3])
{
    const MapVertex *a = f->vertices[i < f->vertexCount ? i : i - f->vertexCount];
    v[0] = (double)a->x; v[1] = (double)a->y; v[2] = (double)a->z;
}

/* The corners a face is clipped by: its convex outline (Map_ConvexOutline) where the
 * loader dropped some, else all of them, in retail's order: anticlockwise seen from the
 * visible side. Only the clip planes use it, as in 0x46d6a0. */
static uint32_t corner_count(const MapFace *f)
{ return (f->expandedCount > 2u) ? f->expandedCount - 2u : f->vertexCount; }

static void corner(const MapFace *f, uint32_t i, double v[3])
{
    const uint32_t n = corner_count(f);

    if (i >= n)                                 /* the first one again */
        i -= n;
    vertex(f, (f->expandedCount > 2u) ? f->expandedIndices[i] : n - 1u - i, v);
}

/* Unit normal in the face plane of the edge from a to b, pointing away from the face. 0 for an
 * edge under 0.001 long: retail then repeats the front plane. */
static int edge_plane(const double a[3], const double b[3], const double n[3], double m[3])
{
    double e[3], l;
    int    k;

    for (k = 0; k < 3; k++)
        e[k] = b[k] - a[k];
    m[0] = e[1] * n[2] - e[2] * n[1];
    m[1] = e[2] * n[0] - e[0] * n[2];
    m[2] = e[0] * n[1] - e[1] * n[0];
    l = (double)sqrtf((float)dot(m, m));
    if (l < 0.001)
        return 0;
    for (k = 0; k < 3; k++)
        m[k] /= l;
    return 1;
}

/* ---- hull against one face --------------------------------------------- */

typedef struct Clip {
    double c[3], d[3];          /* middle of the hull, unit direction */
    double r, half;             /* semi-axes                          */
    double limit;               /* exit distance so far               */
    double t, n[3], w;          /* entry distance and its plane       */
} Clip;

static double reach(const Clip *k, const double n[3])
{
    double x = n[0] * k->r, y = n[1] * k->r, z = n[2] * k->half;
    return (double)sqrtf((float)(x * x + y * y + z * z));
}

static void clip_take(Clip *k, const double n[3], double w, double t)
{
    memcpy(k->n, n, sizeof k->n);
    k->w = w;
    k->t = t;
}

/* One plane of the loop in 0x4656d0 / 0x466cd0. 0 = the hull misses the face. */
static int clip_plane(Clip *k, const double n[3], double w)
{
    double vd = dot(n, k->d), in = dot(n, k->c) + w, t;

    if (fabs(vd) < 0.001) {
        if (in > -0.001)
            return 0;
    } else {
        t = -(in / vd);
        if (vd <= 0.0) {
            if (t > k->t)
                clip_take(k, n, w, t);
        } else {
            if (t < 0.001)
                return 0;
            if (t < k->limit)
                k->limit = t;
        }
    }
    return !(k->limit < k->t);
}

/* 0x467430: is point p of the face's plane inside the face? Signed crossings, seen along
 * the normal's largest axis, over ALL corners: right for non-convex faces too. */
static int inside_face(const MapFace *f, const double nf[3], const double p[3])
{
    uint32_t i, n = f->vertexCount;
    int      k = 0, u, v, sum = 0;
    double   a[3], b[3];

    if (fabs(nf[0]) <= fabs(nf[2]))
        k = (fabs(nf[1]) <= fabs(nf[2])) ? 2 : 1;
    else if (fabs(nf[0]) <= fabs(nf[1]))
        k = 1;
    u = (nf[k] >= 0.0) ? (k + 1) % 3 : (k + 2) % 3;
    v = (nf[k] >= 0.0) ? (k + 2) % 3 : (k + 1) % 3;
    for (i = 0; i < n; i++) {
        int d;
        vertex(f, 2u * n - 1u - i, a);              /* retail's order, see PD-WC2 */
        vertex(f, 2u * n - 2u - i, b);
        d = (p[u] < b[u]) - (p[u] < a[u]);
        if (d == 0)
            continue;
        if ((p[v] < b[v]) == (p[v] < a[v])
                ? a[v] <= p[v]
                : (b[v] - a[v]) * (p[u] - a[u]) * d <= (b[u] - a[u]) * (p[v] - a[v]) * d)
            sum += d;
    }
    return sum != 0;
}

/* The point of the face's outline that 0x465f40 takes as nearest to c. It walks all
 * corners in order and stops at the first one c lies beyond in both directions; otherwise
 * it is the nearest of the edges c lies alongside. 0 = neither, there is no such point.
 * On a convex face that is simply the nearest point. */
static int outline_point(const MapFace *f, const double c[3], double q[3])
{
    uint32_t i, n = f->vertexCount;
    double   a[3] = { 0.0 }, b[3], first[3], d[3] = { 0.0 }, t = 0.0, l = 0.0, t0 = 0.0, best = 1e30;
    int      k, found = 0;

    vertex(f, 2u * n - 1u, first);
    /* Step i looks at corner i, then at the edge leading to it; step n is corner 0. */
    for (i = 0; i <= n; i++) {
        double foot[3], far = 0.0, tPrev = t, lPrev = l, prev[3];
        memcpy(prev, d, sizeof prev);
        if (i < n) {
            memcpy(b, a, sizeof b);
            vertex(f, 2u * n - 1u - i, a);
            vertex(f, 2u * n - 2u - i, d);
            for (l = 0.0, k = 0; k < 3; k++) {
                d[k] -= a[k];
                l += d[k] * d[k];
            }
            l = (double)sqrtf((float)l);
            for (t = 0.0, k = 0; k < 3; k++) {
                d[k] = (l > 1e-6) ? d[k] / l : 0.0;
                t += d[k] * (c[k] - a[k]);
            }
            if (i == 0) {
                t0 = t;
                continue;
            }
        } else {
            memcpy(b, a, sizeof b);
            memcpy(a, first, sizeof a);
            t = t0;
        }
        if (tPrev > lPrev && t < 0.0) {
            memcpy(q, a, sizeof a);
            return 1;
        }
        if (!(tPrev > 0.0 && tPrev < lPrev))
            continue;
        for (k = 0; k < 3; k++) {
            foot[k] = b[k] + prev[k] * tPrev;
            far += (c[k] - foot[k]) * (c[k] - foot[k]);
        }
        if (far < best) {
            best = far;
            found = 1;
            memcpy(q, foot, sizeof foot);
        }
    }
    return found;
}

/* 0x465f40: the plane through the hull's surface that faces the point of the face
 * nearest to the hull's middle. `wf` is the face plane's own w. 0 = there is none. */
static int nearest_plane(const Clip *k, const MapFace *f, const double nf[3], double wf,
                         double n[3], double *w)
{
    double p[3], q[3], s = 1.0, above = dot(nf, k->c) + wf, l;
    int    c;

    for (c = 0; c < 3; c++)
        p[c] = k->c[c] - nf[c] * above;
    if (inside_face(f, nf, p)) {
        memcpy(n, nf, 3u * sizeof *n);
        memcpy(q, p, sizeof q);
        if (above < -0.0001)
            s = -1.0;
    } else {
        if (!outline_point(f, k->c, q))
            return 0;
        for (c = 0; c < 3; c++)
            n[c] = k->c[c] - q[c];
        l = (double)sqrtf((float)dot(n, n));
        for (c = 0; c < 3; c++)
            n[c] = (l > 1e-10) ? n[c] / l : 0.0;
    }
    *w = -(n[0] * (q[0] + s * n[0] * k->r) + n[1] * (q[1] + s * n[1] * k->r) +
           n[2] * (q[2] + s * n[2] * k->half));
    return 1;
}

int WorldCollide_FaceTouches(const MapFace *f, const double c[3], double r, double half)
{
    Clip   k = { .r = r, .half = half };
    double nf[3], n[3], w, wf = face_plane(f, nf);

    memcpy(k.c, c, sizeof k.c);
    return nearest_plane(&k, f, nf, wf, n, &w) && dot(n, c) + w <= -1.0e-6;
}

/*
 * 0x4656d0 (round = 0) / 0x466cd0 (round = 1). `strict` rejects a hit that lies further
 * behind the hull than the limit lies ahead of it; only the polyobj mover's test of a
 * rounded hull goes without (0x467860).
 */
static int clip_face(Clip *k, const MapFace *f, const double nf[3], double wf, int round,
                     int strict)
{
    double   back[3] = { -nf[0], -nf[1], -nf[2] }, m[3], a[3], b[3], n[3], w, vd, t;
    double   s = reach(k, nf), v0[3];
    uint32_t i, corners;

    vertex(f, 0u, v0);
    k->t = -3.4e38;
    if (!clip_plane(k, nf, -(dot(nf, v0) + s)) || !clip_plane(k, back, dot(nf, v0) - s))
        return 0;
    corners = corner_count(f);
    corner(f, 0u, a);
    for (i = 0; i < corners; i++) {
        corner(f, i + 1u, b);
        if (edge_plane(a, b, nf, m) && !clip_plane(k, m, -(dot(m, a) + reach(k, m))))
            return 0;
        memcpy(a, b, sizeof a);
    }
    if (round && nearest_plane(k, f, nf, wf, n, &w)) {
        vd = dot(n, k->d);
        t  = dot(n, k->c) + w;
        if (fabs(vd) < 1e-6) {
            if (t > -1e-6)
                return 0;
        } else {
            t = -(t / vd);
            if (vd <= 0.0) {
                if (t > k->t - 0.001)
                    clip_take(k, n, w, t);
            } else {
                if (t < 0.001)
                    return 0;
                if (t < k->limit)
                    k->limit = t;
            }
        }
        if (k->limit < k->t)
            return 0;
    } else {
        strict = 1;                             /* no nearest point: 0x466cd0, line 91839 */
    }
    return !strict || !(fabs(k->limit) < fabs(k->t));
}

static void clip_begin(Clip *k, const float feet[3], float radius, float height,
                       const float dir[3], double limit)
{
    double l;
    int    i;

    memset(k, 0, sizeof *k);
    for (i = 0; i < 3; i++) {
        k->c[i] = (double)feet[i];
        k->d[i] = (double)dir[i];
    }
    k->c[2] += 0.5 * (double)height;
    k->r = (double)radius;
    k->half = 0.5 * (double)height;
    k->limit = limit;
    l = (double)sqrtf((float)dot(k->d, k->d));
    for (i = 0; i < 3 && l > 0.0; i++)
        k->d[i] /= l;
}

static void clip_result(const Clip *k, const MapFace *f, int type, int owner, WorldHit *h)
{
    int i;

    h->hit = 1;
    h->type = type;
    h->dist = (float)k->t;
    h->face = f;
    h->owner = owner;
    h->w = (float)k->w;
    for (i = 0; i < 3; i++)
        h->n[i] = (float)k->n[i];
}

/* A face the mover ignores: no-clip, or see-through to everyone but the few actors with
 * +0x120 0x1000000 (the test reads the block's copy of +0x120, 0x45eee0). */
static int face_open(const WorldMove *m, const MapFace *f)
{
    return (f->flags & MAP_FF_NOCLIP) != 0u ||
           ((f->flags & MAP_FF_SKIP_UNLESS) != 0u && (m->flags1 & WC_F1_FACE10000) == 0u);
}

static int face_usable(const MapFace *f)
{ return f->plane != NULL && f->vertices != NULL && f->vertexCount >= 3u; }

static inline int face_in_box(const WorldMove *m, const MapFace *f)
{
    /* z first: the cells are columns through every storey */
    return f->mins[2] <= m->maxs[2] && m->mins[2] <= f->maxs[2] &&
           f->mins[0] <= m->maxs[0] && m->mins[0] <= f->maxs[0] &&
           f->mins[1] <= m->maxs[1] && m->mins[1] <= f->maxs[1];
}

/* Which trace a face test belongs to. */
enum { SWEEP, DOWN, UP };

/* The hull of one trace, the same for every face it is tested against. Made at the first
 * test: most traces have none. */
typedef struct Hull { int ready; Clip k; } Hull;

/* 0x45ec80 / 0x45eee0 / 0x45f130: does the hull hit this face within `limit`? The face is
 * usable and in the trace's box, see test_face. */
static int test_near_face(const WorldMove *m, int kind, Hull *hull, const MapFace *f, int type,
                     int owner, float limit, WorldHit *h)
{
    static const float dirs[3][3] = { { 0 }, { 0.0f, 0.0f, -1.0f }, { 0.0f, 0.0f, 1.0f } };
    const float *dir = (kind == SWEEP) ? m->delta : dirs[kind];
    double       n[3], w;
    Clip         k;

    if (kind != SWEEP) {
        /* the vertical traces bound z by the hull itself, not by the padded box */
        float lo = m->origin[2] - (kind == DOWN ? limit : 0.0f);
        float hi = m->origin[2] + m->height + (kind == UP ? limit : 0.0f);
        if (f->mins[2] > hi || f->maxs[2] < lo || face_open(m, f))
            return 0;
    }
    w = face_plane(f, n);
    if (kind == SWEEP) {
        if (n[0] * (double)dir[0] + n[1] * (double)dir[1] + n[2] * (double)dir[2] > 0.0)
            return 0;
    } else if (kind == DOWN ? n[2] < 0.001 : n[2] > -0.001) {
        return 0;
    }
    if (!hull->ready) {
        clip_begin(&hull->k, m->origin, m->radius, m->height, dir, 0.0);
        hull->ready = 1;
    }
    if (kind == SWEEP && dot(n, hull->k.c) + w < -0.0001)
        return 0;
    k = hull->k;
    k.limit = (double)limit;
    if (!clip_face(&k, f, n, w, (m->flags0 & WC_F_PLAYER) != 0u, 1))
        return 0;
    clip_result(&k, f, type, owner, h);
    return 1;
}

/* Most faces of a brush end here. */
static inline int test_face(const WorldMove *m, int kind, Hull *hull, const MapFace *f, int type,
                            int owner, float limit, WorldHit *h)
{
    return face_in_box(m, f) && face_usable(f) &&
           test_near_face(m, kind, hull, f, type, owner, limit, h);
}

/* ---- candidates --------------------------------------------------------- */

typedef struct Cells { int c0, c1, r0, r1; } Cells;

static int cell_of(float v, float origin, uint32_t n, int clamp)
{
    float c = (v - origin) * PHYS_CELL_SCALE;       /* no floor: only c >= 0 is converted */

    if (!(c >= 0.0f))
        return clamp ? 0 : -2;
    if (c >= (float)n)
        return clamp ? (int)n - 1 : (int)n + 1;
    return (int)c;
}

/* 0x46dd60: cells under the hull along `d`, clamped to the grid. */
static Cells cells_under(const PhysGrid *g, const WorldMove *m, float dx, float dy)
{
    Cells c;

    c.c0 = cell_of(m->origin[0] - m->radius + (dx < 0.0f ? dx : 0.0f), g->originX, g->cols, 1);
    c.c1 = cell_of(m->origin[0] + m->radius + (dx > 0.0f ? dx : 0.0f), g->originX, g->cols, 1);
    c.r0 = cell_of(m->origin[1] - m->radius + (dy < 0.0f ? dy : 0.0f), g->originY, g->rows, 1);
    c.r1 = cell_of(m->origin[1] + m->radius + (dy > 0.0f ? dy : 0.0f), g->originY, g->rows, 1);
    return c;
}

static uint32_t next_epoch(PhysGrids *g, const Map *map)
{
    if (++g->epoch == 0u) {
        if (g->faceEpoch != NULL)
            memset(g->faceEpoch, 0, (size_t)map->faceCount * sizeof *g->faceEpoch);
        if (g->polyobjEpoch != NULL)
            memset(g->polyobjEpoch, 0, (size_t)map->polyobjCount * sizeof *g->polyobjEpoch);
        g->epoch = 1u;
    }
    return g->epoch;
}

/* The port's face grid also lists polyobj faces; they lie behind the world's own and are
 * reached through their owner instead. The answer is kept for the map. The key holds
 * the arrays and counts, not what the descriptors say: whoever edits a polyobj's face range in
 * place, or loads a level, must call WorldCollide_Reset. (The engine does on every level
 * change, and nothing edits one in between.) */
static struct {
    const Map        *map;
    const MapPolyobj *polyobjs;
    uint32_t          faces, polys, count;
} g_worldFaces;

static uint32_t world_face_count(const Map *map)
{
    uint32_t i, end = map->faceCount;

    if (g_worldFaces.map == map && g_worldFaces.polyobjs == map->polyobjs &&
        g_worldFaces.faces == map->faceCount && g_worldFaces.polys == map->polyobjCount)
        return g_worldFaces.count;
    for (i = 0; i < map->polyobjCount; i++)
        if (map->polyobjs[i].faceCount > 0 && map->polyobjs[i].startFace >= 0 &&
            (uint32_t)map->polyobjs[i].startFace < end)
            end = (uint32_t)map->polyobjs[i].startFace;
    g_worldFaces.map = map;
    g_worldFaces.polyobjs = map->polyobjs;
    g_worldFaces.faces = map->faceCount;
    g_worldFaces.polys = map->polyobjCount;
    g_worldFaces.count = end;
    return end;
}

/* The brush of a live polyobj actor: face range and box, as currently posed. */
static const MapFace *brush_of(const Map *map, const Entity *e, int *count,
                               const float **mins, const float **maxs)
{
    int               pi = geti(e, ENTITY_O_UNION_08);
    const MapPolyobj *po;

    if (pi < 0 || (uint32_t)pi >= map->polyobjCount || map->polyobjMins == NULL ||
        map->polyobjMaxs == NULL)
        return NULL;
    po = &map->polyobjs[pi];
    if (po->startFace < 0 || po->faceCount <= 0 ||
        (uint32_t)po->startFace + (uint32_t)po->faceCount > map->faceCount)
        return NULL;
    *count = po->faceCount;
    *mins = &map->polyobjMins[pi * 3];
    *maxs = &map->polyobjMaxs[pi * 3];
    return &map->faces[po->startFace];
}

/* The filter in front of every actor test (e.g. 0x45fec0, line 87930): solid, not a
 * brush, not the mover, and neither of the two is or shares the other's owner. That the
 * actor stands in one of the sweep's cells is checked by the caller (near_cells). */
static int actor_in_way(const WorldMove *m, int slot, const Entity *e)
{
    const uint32_t need = ENTITY_FLAG_IN_USE | WC_F_SOLID | ENTITY_FLAG_GRID_LINKED;
    int            spawner;

    if ((Entity_Flags(e) & (need | ENTITY_FLAG_POLYOBJ)) != need || slot == m->self)
        return 0;
    spawner = geti(e, ENTITY_O_SPAWNER);
    return !(spawner == m->self || m->spawner == slot ||
             (m->spawner == spawner && spawner != -1));
}

static uint64_t actor_key(const EntityPool *pool, uint32_t cell, int slot)
{
    return ((uint64_t)cell << 41) | ((uint64_t)(UINT32_MAX - pool->linkedAt[slot]) << 9) |
           (uint64_t)(ENTITY_MAX_SLOTS - 1 - slot);
}

uint64_t WorldCollide_ActorKey(const PhysGrid *g, const EntityPool *pool, int slot)
{
    const Entity *e = &pool->slots[slot];
    const int     col = cell_of(getf(e, ENTITY_O_ORIGIN_X), g->originX, g->cols, 1);
    const int     row = cell_of(getf(e, ENTITY_O_ORIGIN_Y), g->originY, g->rows, 1);

    return actor_key(pool, (uint32_t)row * g->cols + (uint32_t)col, slot);
}

int WorldCollide_BrushFirst(const PhysGrid *g, const Map *map, int col, int row, int a, int b)
{
    const int       pi[2] = { a, b };       /* the same one is not before itself */
    int             at[2][2], i;
    uint32_t        n = 0u;
    const uint32_t *list;

    for (i = 0; i < 2; i++) {                   /* the first cell of the trace it lies in */
        const float *lo = &map->polyobjMins[pi[i] * 3];
        const int    c = cell_of(lo[0], g->originX, g->cols, 1);
        const int    r = cell_of(lo[1], g->originY, g->rows, 1);

        at[i][0] = r > row ? r : row;
        at[i][1] = c > col ? c : col;
    }
    if (at[0][0] != at[1][0])
        return at[0][0] < at[1][0];
    if (at[0][1] != at[1][1])
        return at[0][1] < at[1][1];
    list = Phys_CellEntries(g, (uint32_t)at[0][0] * g->cols + (uint32_t)at[0][1], &n);
    while (list != NULL && n-- > 0u) {
        if (list[n] == (uint32_t)a)
            return a != b;
        if (list[n] == (uint32_t)b)
            return 0;
    }
    return a > b;
}

/*
 * Who can be in the way at all: the solid actors and the brushes, in ascending slot order,
 * found by one scan of the pool instead of one per trace. Flags and owners are read again at
 * every use, so a list only has to contain too many, never too few: as soon as an actor comes,
 * goes, turns solid, becomes a brush or gets another height it is made anew
 * (Entity_roleChanges). Where the actors stand is kept too, and stays good as long as nobody
 * else gets to move them:
 *   - within one WorldCollide_Move or _Push* call, or
 *   - from one brush to the next of a frame (world_effects.c), and then
 *   - from one mover to the next of the same motion pass (world_motion.c). Both open and close
 *     the pass with WorldCollide_Lists*, and no script runs in it. The port's preMotion hook
 *     ends it.
 * Positions are kept as grid coordinates. Whoever moves an actor while the lists are up
 * calls lists_moved. -DWC_CHECK_LISTS compares every use with a full scan.
 */
typedef struct ListBrush { const float *lo, *hi; int slot, poly; } ListBrush;
static struct {
    const World *world;
    int          kept;                          /* a motion pass holds them open */
    int          valid;
    int          actors, brushes;
    float        roof, crest;                   /* no brush reaches higher; no actor does */
    uint32_t     changes;                       /* Entity_roleChanges when built */
    float        x[ENTITY_MAX_SLOTS], y[ENTITY_MAX_SLOTS];
    int16_t      actor[ENTITY_MAX_SLOTS];
    int16_t      at[ENTITY_MAX_SLOTS];          /* slot -> index in actor[], -1 */
    ListBrush    brush[ENTITY_MAX_SLOTS];
} L;

/* A height that is only ever raised. Something at a NaN: nothing is above that, for good. */
static void raise_to(float *top, float z)
{
    if (z != z)
        *top = HUGE_VALF;
    else if (z > *top)
        *top = z;
}

static void lists_place(const World *w, int i)
{
    const PhysGrid *g = &w->grids->faces;
    const Entity   *e = &w->pool->slots[L.actor[i]];
    float           top;

    L.x[i] = (getf(e, ENTITY_O_ORIGIN_X) - g->originX) * PHYS_CELL_SCALE;
    L.y[i] = (getf(e, ENTITY_O_ORIGIN_Y) - g->originY) * PHYS_CELL_SCALE;
    top = getf(e, ENTITY_O_ORIGIN_Z) + fabsf(getf(e, ENTITY_O_HEIGHT));
    raise_to(&L.crest, top);
}

static void lists_build(const World *w)
{
    int slot;

    L.world = w;
    L.actors = L.brushes = 0;
    L.roof = L.crest = -3.4028235e+38f;
    L.changes = Entity_roleChanges;
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        const Entity  *e = &w->pool->slots[slot];
        const uint32_t fl = Entity_Flags(e);

        L.at[slot] = -1;
        if ((fl & ENTITY_FLAG_IN_USE) == 0u)
            continue;
        if ((fl & ENTITY_FLAG_POLYOBJ) != 0u) {
            ListBrush *b = &L.brush[L.brushes];
            int        n;

            if (brush_of(w->map, e, &n, &b->lo, &b->hi) != NULL) {
                b->slot = slot;
                b->poly = geti(e, ENTITY_O_UNION_08);
                raise_to(&L.roof, b->hi[2]);
                L.brushes++;
            }
        } else if ((fl & WC_F_SOLID) != 0u) {
            L.at[slot] = (int16_t)L.actors;
            L.actor[L.actors] = (int16_t)slot;
            lists_place(w, L.actors++);
        }
    }
    L.valid = 1;
}

static inline void lists_need(const World *w)
{
    if (!L.valid || L.world != w || L.changes != Entity_roleChanges)
        lists_build(w);
}

static void lists_moved(const World *w, int slot)
{
    if (L.valid && L.world == w && slot >= 0 && slot < ENTITY_MAX_SLOTS && L.at[slot] >= 0)
        lists_place(w, L.at[slot]);
}

/* For a public entry point: outside a pass nothing is known about the time before it. */
static void lists_enter(void) { if (!L.kept) L.valid = 0; }

void WorldCollide_ListsKeep(int keep) { L.kept = keep; }
void WorldCollide_ListsDrop(void) { L.valid = 0; }
void WorldCollide_ListsMoved(const World *w, int slot) { lists_moved(w, slot); }
void WorldCollide_ListsBrushTop(float z)
{
    raise_to(&L.roof, z);
}

static void heights_free(void);

void WorldCollide_Reset(void)
{
    heights_free();
    memset(&L, 0, sizeof L);
    memset(&g_worldFaces, 0, sizeof g_worldFaces);
}

/* The cells next to the sweep's as an interval of grid coordinates: col >= c0 - 1 and
 * col <= c1 + 1 for the column cell_of(x, ..., clamp 0) gives, which is out of reach for
 * everything outside the grid. For an integer k, floor(x) >= k is x >= k and floor(x) < k
 * is x < k, so no floor is needed; every comparison with a NaN fails, as it should. */
typedef struct Near { float x0, x1, y0, y1; } Near;

static Near near_cells(const PhysGrid *g, const Cells *c)
{
    Near n;

    n.x0 = (float)(c->c0 > 1 ? c->c0 - 1 : 0);
    n.y0 = (float)(c->r0 > 1 ? c->r0 - 1 : 0);
    n.x1 = (float)(c->c1 + 2 < (int)g->cols ? c->c1 + 2 : (int)g->cols);
    n.y1 = (float)(c->r1 + 2 < (int)g->rows ? c->r1 + 2 : (int)g->rows);
    return n;
}

static uint64_t near_key(const PhysGrid *g, int i)      /* as WorldCollide_ActorKey, of L.actor[i] */
{
    return actor_key(L.world->pool, (uint32_t)(int)L.y[i] * g->cols + (uint32_t)(int)L.x[i],
                     L.actor[i]);
}

static inline int is_near(const Near *n, float x, float y)
{ return x >= n->x0 && x < n->x1 && y >= n->y0 && y < n->y1; }

int WorldCollide_CellTest(const float v[2], const int cells[4], const PhysGrid *g, int byFloor)
{
    const Cells c = { cells[0], cells[1], cells[2], cells[3] };
    const Near  n = near_cells(g, &c);
    float       col, row;

    if (!byFloor)
        return is_near(&n, (v[0] - g->originX) * PHYS_CELL_SCALE,
                       (v[1] - g->originY) * PHYS_CELL_SCALE);
    col = floorf((v[0] - g->originX) * PHYS_CELL_SCALE);
    row = floorf((v[1] - g->originY) * PHYS_CELL_SCALE);
    return col >= 0.0f && col < (float)g->cols && row >= 0.0f && row < (float)g->rows &&
           (int)col >= c.c0 - 1 && (int)col <= c.c1 + 1 &&
           (int)row >= c.r0 - 1 && (int)row <= c.r1 + 1;
}

#ifdef WC_CHECK_LISTS
#include <stdio.h>
#include <stdlib.h>
/* Everything a full scan would test must be in the lists, at the right place. */
static void lists_check(const World *w, const WorldMove *m, const Cells *c)
{
    int slot, i, last = -1;

    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        const Entity *e = &w->pool->slots[slot];
        const float  *lo, *hi;
        int           n;

        if (actor_in_way(m, slot, e)) {
            const float v[2] = { getf(e, ENTITY_O_ORIGIN_X), getf(e, ENTITY_O_ORIGIN_Y) };
            const int   cells[4] = { c->c0, c->c1, c->r0, c->r1 };
            const Near  near = near_cells(&w->grids->faces, c);

            i = L.at[slot];
            if (i < 0 || L.actor[i] != slot ||
                is_near(&near, L.x[i], L.y[i]) !=
                    WorldCollide_CellTest(v, cells, &w->grids->faces, 1)) {
                fprintf(stderr, "WC_CHECK_LISTS: actor %d\n", slot);
                abort();
            }
        }
        if ((Entity_Flags(e) & (ENTITY_FLAG_IN_USE | ENTITY_FLAG_POLYOBJ)) ==
                (ENTITY_FLAG_IN_USE | ENTITY_FLAG_POLYOBJ) &&
            brush_of(w->map, e, &n, &lo, &hi) != NULL) {
            for (i = 0; i < L.brushes && L.brush[i].slot != slot; i++)
                ;
            if (i == L.brushes || L.brush[i].lo != lo || L.brush[i].hi != hi || i <= last ||
                hi[2] > L.roof) {
                fprintf(stderr, "WC_CHECK_LISTS: brush %d\n", slot);
                abort();
            }
            last = i;
        }
    }
    for (i = 1; i < L.actors; i++)
        if (L.actor[i] <= L.actor[i - 1])
            abort();
}
#else
#define lists_check(w, m, c) ((void)0)
#endif

/* ---- actor against actor ------------------------------------------------ */

/* 0x4658a0: a ray against an upright cylinder standing at `base`. A start inside has a
 * negative entry distance and misses, so overlapping actors can walk apart. */
static int ray_cylinder(const float from[3], const float d[3], const float base[3],
                        float r, float h, float *t, float n[3])
{
    float  rx = from[0] - base[0], ry = from[1] - base[1];
    float  hl = sqrtf(d[0] * d[0] + d[1] * d[1]), in, out;
    int    cap = 0, k;

    if (hl >= 1e-10f) {
        float off = fabsf((d[1] * rx - d[0] * ry) / hl), mid, half;
        if (!(off <= r))
            return 0;
        mid = -(rx * d[0] + ry * d[1]) / (hl * hl);
        half = sqrtf(r * r - off * off) / hl;
        in = mid - half;
        out = mid + half;
    } else {
        if (r < sqrtf(rx * rx + ry * ry))
            return 0;
        in = -3.4028235e+38f;
        out = 3.4028235e+38f;
    }
    if (fabsf(d[2]) < 1e-10f) {
        if (from[2] <= base[2] || from[2] >= base[2] + h)
            return 0;
    } else {
        for (k = 0; k < 2; k++) {                       /* underside, then top */
            float at = (base[2] + (k == 0 ? 0.0f : h) - from[2]) / d[2];
            if (k == 0 ? d[2] > 0.0f : d[2] < 0.0f) {
                if (out < at)
                    return 0;
                if (in < at) {
                    in = at;
                    cap = (k == 0) ? -1 : 1;
                }
            } else {
                if (at < in)
                    return 0;
                if (at < out)
                    out = at;
            }
        }
    }
    if (!(in < out && in >= -0.001f))
        return 0;
    *t = in;
    n[0] = n[1] = 0.0f;
    n[2] = (float)cap;
    if (cap == 0) {
        float x = rx + in * d[0], y = ry + in * d[1], l = sqrtf(x * x + y * y);
        n[0] = (l > 0.0f) ? x / l : 0.0f;
        n[1] = (l > 0.0f) ? y / l : 0.0f;
    }
    return 1;
}

/* 0x45f7b0: the sweep against one actor. Retail also turns away a hit AT the limit; that is
 * the caller's to decide, who knows which of two actors comes first. */
static int sweep_actor(const WorldMove *m, int slot, const Entity *e, float limit,
                       WorldHit *h)
{
    float o[3], from[3], d[3], n[3], t, l = len3(m->delta), half = 0.5f * m->height;
    float r = getf(e, ENTITY_O_RADIUS), tall = getf(e, ENTITY_O_HEIGHT);
    int   i;

    Entity_GetOrigin(e, o);
    if (o[2] + tall + half + 0.001f < m->mins[2] || o[2] - half - 0.001f > m->maxs[2] ||
        l <= 0.0f)
        return 0;
    for (i = 0; i < 2; i++)
        if (m->mins[i] > o[i] + r + 0.001f || o[i] - r - 0.001f > m->maxs[i])
            return 0;
    for (i = 0; i < 3; i++) {
        from[i] = m->origin[i];
        d[i] = m->delta[i] / l;
    }
    from[2] += half;
    o[2] -= half;
    if (!ray_cylinder(from, d, o, m->radius + r, tall + m->height, &t, n) || !(t <= limit))
        return 0;
    h->hit = 1;
    h->type = WC_HIT_ACTOR;
    h->dist = t;
    h->face = NULL;
    memcpy(h->n, n, sizeof h->n);
    h->w = -(n[0] * (from[0] + d[0] * t) + n[1] * (from[1] + d[1] * t) +
             n[2] * (from[2] + d[2] * t));
    h->owner = slot;
    return 1;
}

/* 0x45f9c0, the part that does not depend on the length of the drop. */
static int over_actor(const WorldMove *m, const Entity *e)
{
    float o[3], dx, dy, r = m->radius + getf(e, ENTITY_O_RADIUS);

    Entity_GetOrigin(e, o);
    dx = o[0] - m->origin[0];
    dy = o[1] - m->origin[1];
    return dx * dx + dy * dy < r * r + 1.0f &&
           o[2] + getf(e, ENTITY_O_HEIGHT) <= m->origin[2] + 1.0f;
}

/* 0x45f9c0: standing on an actor. Replaces whatever floor was found before it, unless it is
 * more than 1 below that: the last of several actors met is the floor. */
static void floor_actor(WorldMove *m, int slot, const Entity *e)
{
    float top = getf(e, ENTITY_O_ORIGIN_Z) + getf(e, ENTITY_O_HEIGHT);

    if (!(m->origin[2] - m->floor.dist <= top + 1.0f))
        return;
    m->floor.hit = 1;
    m->floor.type = WC_HIT_ACTOR;
    m->floor.dist = m->origin[2] - top - 0.25f;
    m->floor.face = NULL;
    m->floor.n[0] = m->floor.n[1] = 0.0f;
    m->floor.n[2] = 1.0f;
    m->floor.w = -top;
    m->floor.owner = slot;
}

/* 0x460820's actor branch: the underside of an actor overhead, as the downward-facing
 * square 0x463690 makes out of it. */
static int ceiling_actor(const WorldMove *m, Hull *hull, int slot, const Entity *e, float limit,
                         WorldHit *h)
{
    MapVertex  v[4], *vp[4];
    MapPlane   pl;
    MapFace    f;
    float      o[3], r = getf(e, ENTITY_O_RADIUS);
    int        i;

    Entity_GetOrigin(e, o);
    if (!(m->origin[2] + m->height <= o[2]))
        return 0;
    memset(&f, 0, sizeof f);
    memset(&pl, 0, sizeof pl);
    memset(v, 0, sizeof v);
    for (i = 0; i < 4; i++) {
        v[i].x = o[0] + ((i == 0 || i == 3) ? -r : r);          /* in disk order */
        v[i].y = o[1] + (i < 2 ? -r : r);
        v[i].z = o[2];
        vp[i] = &v[i];
    }
    pl.normal[2] = -1.0f;
    pl.dist = -o[2];
    f.plane = &pl;
    f.vertices = vp;
    f.vertexCount = 4u;
    for (i = 0; i < 2; i++) {
        f.mins[i] = o[i] - r;
        f.maxs[i] = o[i] + r;
    }
    f.mins[2] = f.maxs[2] = o[2];
    memset(h, 0, sizeof *h);
    if (!test_face(m, UP, hull, &f, WC_HIT_ACTOR, slot, limit, h))
        return 0;
    h->face = NULL;                             /* the square does not outlive the call */
    return 1;
}

/* ---- traces ------------------------------------------------------------- */

static void swept_box(WorldMove *m, const float d[3])                       /* 0x460c40 */
{
    int i;

    for (i = 0; i < 3; i++) {
        float r = (i < 2) ? m->radius : 0.0f, h = (i < 2) ? 0.0f : m->height;
        m->mins[i] = m->origin[i] - r - 1.0f + (d[i] < 0.0f ? d[i] : 0.0f);
        m->maxs[i] = m->origin[i] + r + h + 1.0f + (d[i] > 0.0f ? d[i] : 0.0f);
    }
}

/* Is the whole trace higher than `top`, with more to spare than any test's tolerance (one
 * unit, or half the hull in the sweep against actors)? Things that rise for ever, as the
 * items a monster will drop do until it dies, then cost next to nothing. */
static int above(const WorldMove *m, float top)
{
    return m->mins[2] - fabsf(m->height) - 4.0f > top;
}

/* The brushes whose box the trace meets, in the order retail visits them: indices into
 * L.brush[], good until the next call. */
static int brushes_met(const World *w, const WorldMove *m, const Cells *c, const int16_t **out)
{
    static int16_t met[ENTITY_MAX_SLOTS];
    int            i, k, n = 0;

    *out = met;
    if ((m->mask & M_POLYOBJS) == 0u || above(m, L.roof))
        return 0;
    for (i = 0; i < L.brushes; i++) {
        const ListBrush *b = &L.brush[i];

        if (!(b->lo[2] <= m->maxs[2] && m->mins[2] <= b->hi[2] &&
              b->lo[0] <= m->maxs[0] && m->mins[0] <= b->hi[0] &&
              b->lo[1] <= m->maxs[1] && m->mins[1] <= b->hi[1]) ||
            (Entity_Flags(&w->pool->slots[b->slot]) &
             (ENTITY_FLAG_IN_USE | ENTITY_FLAG_POLYOBJ)) !=
                (ENTITY_FLAG_IN_USE | ENTITY_FLAG_POLYOBJ))
            continue;
        for (k = n++; k > 0 && WorldCollide_BrushFirst(&w->grids->polyobjs, w->map, c->c0, c->r0,
                                                       b->poly, L.brush[met[k - 1]].poly); k--)
            met[k] = met[k - 1];
        met[k] = (int16_t)i;
    }
    return n;
}

static void sweep_brush(World *w, WorldMove *m, Hull *hull, int slot, const Entity *e)
{
    const float   *lo, *hi;
    int            n, i, any = 0;
    const MapFace *f = brush_of(w->map, e, &n, &lo, &hi);
    WorldHit       h, best = { 0 };
    float          limit = m->wall.dist;

    if (f == NULL)
        return;
    for (i = 0; i < 3; i++)
        if (!(lo[i] <= m->maxs[i] && m->mins[i] <= hi[i]))
            return;
    for (i = 0; i < n; i++) {
        if (test_face(m, SWEEP, hull, &f[i], WC_HIT_POLYOBJ, slot, limit, &h)) {
            best = h;
            limit = h.dist;
            any = 1;
        }
    }
    if (!any)
        return;
    if (!face_open(m, best.face) && (Entity_Flags(e) & WC_F_GHOST) == 0u) {
        m->wall = best;
    } else if ((m->mask & M_QUIET) == 0u && m->touchCount < WC_MAX_TOUCH) {
        WorldTouch *t = &m->touch[m->touchCount++];
        t->dist = best.dist;
        t->face = best.face;
        t->owner = slot;
    }
}

/*
 * The height of every face in every cell list, rounded outward to whole units: {low, high}
 * per list entry. A cell is a column through all storeys, so nearly every face in it fails on
 * height alone, and this tells without fetching the face. Entries that are not world faces
 * get an empty range. World faces never move. Made at the first trace after a reset or a change of map; when
 * there is no memory for it, traces do without.
 */
typedef struct ZSpan { int16_t lo, hi; } ZSpan;
static struct {
    const PhysGrid *grid;
    uint32_t      **cells;
    const Map      *map;
    uint32_t        worldFaces;
    int             tried;
    uint32_t       *first;          /* per cell: index into span[] */
    ZSpan          *span;
    ZSpan          *all;            /* per cell: its faces together */
    ZSpan          *eight;          /* per eight entries of span[]: together */
    int             top;            /* no face reaches higher */
} g_heights;

static int16_t height16(float v, int up)
{
    float r = up ? ceilf(v) : floorf(v);

    if (r < -32768.0f)
        return -32768;
    return (int16_t)(r > 32767.0f ? 32767 : r >= -32768.0f ? (int)r : up ? 32767 : -32768);
}

static void heights_free(void)
{
    PAL_Mem_Free(g_heights.first);
    PAL_Mem_Free(g_heights.span);
    PAL_Mem_Free(g_heights.all);
    PAL_Mem_Free(g_heights.eight);
    memset(&g_heights, 0, sizeof g_heights);
}

static int heights_need(const World *w, uint32_t worldFaces)
{
    const PhysGrid *g = &w->grids->faces;
    const uint32_t  cells = g->cols * g->rows;
    uint32_t        c, i, total = 0u;

    if (g_heights.grid == g && g_heights.cells == g->cells && g_heights.map == w->map &&
        g_heights.worldFaces == worldFaces && g_heights.tried)
        return g_heights.span != NULL;
    heights_free();
    g_heights.grid = g;
    g_heights.cells = g->cells;
    g_heights.map = w->map;
    g_heights.worldFaces = worldFaces;
    g_heights.tried = 1;
    for (c = 0; c < cells; c++)
        total += g->counts[c];
    g_heights.first = (uint32_t *)PAL_Mem_Alloc((size_t)(cells + 1u) * sizeof *g_heights.first);
    g_heights.span = (ZSpan *)PAL_Mem_Alloc((size_t)(total + 1u) * sizeof *g_heights.span);
    g_heights.all = (ZSpan *)PAL_Mem_Alloc((size_t)(cells + 1u) * sizeof *g_heights.all);
    g_heights.eight = (ZSpan *)PAL_Mem_Alloc((size_t)(total / 8u + 1u) * sizeof *g_heights.eight);
    if (g_heights.first == NULL || g_heights.span == NULL || g_heights.all == NULL ||
        g_heights.eight == NULL) {
        heights_free();
        g_heights.grid = g;
        g_heights.cells = g->cells;
        g_heights.map = w->map;
        g_heights.worldFaces = worldFaces;
        g_heights.tried = 1;
        return 0;
    }
    for (c = 0, total = 0u; c < cells; c++) {
        ZSpan *all = &g_heights.all[c];

        if (c == 0u)
            g_heights.top = -32768;
        all->lo = 32767;
        all->hi = -32768;
        g_heights.first[c] = total;
        for (i = 0; i < g->counts[c]; i++) {
            const uint32_t f = g->cells[c][i];
            ZSpan         *z = &g_heights.span[total];
            ZSpan         *eight = &g_heights.eight[total / 8u];

            z->lo = 32767;
            z->hi = -32768;
            if (total++ % 8u == 0u)
                *eight = *z;
            if (f >= worldFaces)
                continue;
            z->lo = height16(w->map->faces[f].mins[2], 0);
            z->hi = height16(w->map->faces[f].maxs[2], 1);
            if (z->lo < eight->lo) eight->lo = z->lo;
            if (z->hi > eight->hi) eight->hi = z->hi;
            if (z->lo < all->lo) all->lo = z->lo;
            if (z->hi > all->hi) all->hi = z->hi;
        }
        if (all->hi > g_heights.top)
            g_heights.top = all->hi;
    }
    return 1;
}

/* World faces of one trace; the nearest goes to *out, whose dist is the limit. */
static void trace_faces(World *w, WorldMove *m, int kind, Hull *hull, const Cells *c, WorldHit *out)
{
    PhysGrids *g = w->grids;
    uint32_t   worldFaces = world_face_count(w->map), epoch = next_epoch(g, w->map);
    const int  known = heights_need(w, worldFaces);
    const int  zlo = height16(m->mins[2], 0), zhi = height16(m->maxs[2], 1);
    int        x, y;

    for (y = c->r0; y <= c->r1; y++) {
        for (x = c->c0; x <= c->c1; x++) {
            const uint32_t  cell = (uint32_t)y * g->faces.cols + (uint32_t)x;
            uint32_t        n = 0u, i;
            const uint32_t *list = Phys_CellEntries(&g->faces, cell, &n);
            const uint32_t  first = known ? g_heights.first[cell] : 0u;
            const ZSpan    *z = known ? &g_heights.span[first] : NULL;

            if (known && (g_heights.all[cell].lo > zhi || g_heights.all[cell].hi < zlo))
                continue;
            for (i = 0; list != NULL && i < n; i++) {
                const MapFace *f;
                WorldHit       h;

                if (z != NULL) {
                    const uint32_t in = (first + i) % 8u;

                    if (in == 0u || i == 0u) {  /* a face's neighbours in the list are near it */
                        const ZSpan *eight = &g_heights.eight[(first + i) / 8u];

                        if (eight->lo > zhi || eight->hi < zlo) {
                            i += 7u - in;
                            continue;
                        }
                    }
                    if (z[i].lo > zhi || z[i].hi < zlo)
                        continue;
                }
                if (list[i] >= worldFaces)
                    continue;
                /* the box first: a face it turns away needs no mark, it would fail again */
                f = &w->map->faces[list[i]];
                if (!face_in_box(m, f))
                    continue;
                if (g->faceEpoch != NULL) {
                    if (g->faceEpoch[list[i]] == epoch)
                        continue;
                    g->faceEpoch[list[i]] = epoch;
                }
                if (kind == SWEEP && face_open(m, f))
                    continue;
                if (test_face(m, kind, hull, f, WC_HIT_FACE, -1, out->dist, &h) &&
                    (kind == SWEEP || !out->hit || h.dist < out->dist))
                    *out = h;
            }
        }
    }
}

#ifdef WC_CHECK_LISTS
static void above_check(const World *w, const WorldMove *m)
{
    const float  *lo, *hi;
    uint32_t      f, worldFaces = world_face_count(w->map);
    int           slot, n;

    for (f = 0; f < worldFaces; f++)
        if (w->map->faces[f].maxs[2] >= m->mins[2])
            abort();
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        const Entity *e = &w->pool->slots[slot];

        if (Entity_HasFlag(e, ENTITY_FLAG_IN_USE) &&
            (Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ)
                 ? brush_of(w->map, e, &n, &lo, &hi) != NULL && hi[2] >= m->mins[2]
                 : Entity_HasFlag(e, WC_F_SOLID) && getf(e, ENTITY_O_ORIGIN_Z) +
                       fabsf(getf(e, ENTITY_O_HEIGHT)) >= m->mins[2]))
            abort();
    }
}
#else
#define above_check(w, m) ((void)0)
#endif

/* Is there nothing at all as high as this trace? What a monster will drop rises from the
 * level's start on (see above), so on most levels that is most of the traces. */
static int above_all(const World *w, const WorldMove *m)
{
    if (!above(m, L.roof) || !above(m, L.crest) ||
        !heights_need(w, world_face_count(w->map)) || height16(m->mins[2], 0) <= g_heights.top)
        return 0;
    above_check(w, m);
    return 1;
}

/* A tie between actors: does `slot` come before the one already hit? */
static int met_before(const PhysGrid *g, int slot, const WorldHit *hit)
{
    return hit->hit && hit->type == WC_HIT_ACTOR &&
           near_key(g, L.at[slot]) < near_key(g, L.at[hit->owner]);
}

/* 0x45fec0: the sweep along m->delta; brushes, then world, then actors, nearest wins. */
static void sweep(World *w, WorldMove *m)
{
    const PhysGrid *g = &w->grids->faces;
    float           l = len3(m->delta);
    Cells           c;
    Near            near;
    Hull            hull;
    const int16_t  *met;
    int             i, n;

    memset(&m->wall, 0, sizeof m->wall);
    m->wall.owner = -1;
    if ((m->flags0 & WC_F_GHOST) != 0u)
        return;
    if (!(l >= 0.001f)) {
        m->delta[0] = m->delta[1] = m->delta[2] = 0.0f;
        return;
    }
    m->wall.dist = l;
    hull.ready = 0;
    swept_box(m, m->delta);
    lists_need(w);
    if (above_all(w, m))
        return;
    c = cells_under(g, m, m->delta[0], m->delta[1]);
    near = near_cells(g, &c);
    lists_check(w, m, &c);
    /* The order matters because a solid hit shortens what is left of the sweep: a trigger lying
     * on a solid brush, which level makers add after it, must be met before it. The other way
     * round, a player pressed against DOME's exit gate does not set it off. */
    n = brushes_met(w, m, &c, &met);
    for (i = 0; i < n; i++)
        sweep_brush(w, m, &hull, L.brush[met[i]].slot, &w->pool->slots[L.brush[met[i]].slot]);
    if ((m->mask & M_FACES) != 0u)
        trace_faces(w, m, SWEEP, &hull, &c, &m->wall);
    if ((m->mask & M_ACTORS) != 0u && !above(m, L.crest))
        for (i = 0; i < L.actors; i++) {
            const int     slot = L.actor[i];
            const Entity *e = &w->pool->slots[slot];
            WorldHit      h;
            if (is_near(&near, L.x[i], L.y[i]) && actor_in_way(m, slot, e) &&
                sweep_actor(m, slot, e, m->wall.dist, &h) &&
                (h.dist < m->wall.dist || met_before(g, slot, &m->wall)))
                m->wall = h;
        }
}

/* 0x460430 (DOWN, into m->floor) and 0x460820 (UP, into m->ceiling). */
static void trace_vertical(World *w, WorldMove *m, int kind, float dist)
{
    const PhysGrid *g = &w->grids->faces;
    WorldHit       *out = (kind == DOWN) ? &m->floor : &m->ceiling;
    static int16_t  under[ENTITY_MAX_SLOTS];
    const float     d[3] = { 0.0f, 0.0f, (kind == DOWN) ? -dist : dist };
    Cells           c;
    Near            near;
    Hull            hull;
    const int16_t  *met;
    int             j, i, k, n;

    memset(out, 0, sizeof *out);
    out->owner = -1;
    out->dist = dist;
    if ((m->flags0 & WC_F_GHOST) != 0u)
        return;
    hull.ready = 0;
    swept_box(m, d);
    lists_need(w);
    if (above_all(w, m))
        return;
    c = cells_under(g, m, 0.0f, 0.0f);
    near = near_cells(g, &c);
    lists_check(w, m, &c);
    n = brushes_met(w, m, &c, &met);
    for (j = 0; j < n; j++) {
        const int      slot = L.brush[met[j]].slot;
        const float   *lo, *hi;
        const MapFace *f = brush_of(w->map, &w->pool->slots[slot], &k, &lo, &hi);
        WorldHit       h;

        for (i = 0; f != NULL && i < k; i++)
            if (test_face(m, kind, &hull, &f[i], WC_HIT_POLYOBJ, slot, out->dist, &h) &&
                (!out->hit || h.dist < out->dist))
                *out = h;
    }
    if ((m->mask & M_FACES) != 0u)
        trace_faces(w, m, kind, &hull, &c, out);
    if ((m->mask & M_ACTORS) == 0u || above(m, L.crest))
        return;
    n = 0;
    for (i = 0; i < L.actors; i++) {
        const int     slot = L.actor[i];
        const Entity *e = &w->pool->slots[slot];
        WorldHit      h;

        if (!is_near(&near, L.x[i], L.y[i]) || !actor_in_way(m, slot, e))
            continue;
        if (kind == UP) {
            if (ceiling_actor(m, &hull, slot, e, out->dist, &h) &&
                (!out->hit || h.dist < out->dist ||
                 (h.dist == out->dist && met_before(g, slot, out))))
                *out = h;
        } else if (over_actor(m, e)) {
            for (k = n++; k > 0 && near_key(g, i) < near_key(g, under[k - 1]); k--)
                under[k] = under[k - 1];
            under[k] = (int16_t)i;
        }
    }
    for (i = 0; i < n; i++)
        floor_actor(m, L.actor[under[i]], &w->pool->slots[L.actor[under[i]]]);
}

/* ---- events ------------------------------------------------------------- */

static void add_event(WorldMove *m, int kind, const WorldHit *h)
{
    WorldEvent *ev;

    if ((m->mask & M_QUIET) != 0u || m->eventCount >= WC_MAX_EVENT)
        return;
    ev = &m->event[m->eventCount++];
    memset(ev, 0, sizeof *ev);
    ev->kind = kind;
    if (h != NULL) {
        ev->other = h->owner;
        ev->faceFlags = (h->face != NULL) ? h->face->flags : 0u;
        memcpy(ev->n, h->n, sizeof ev->n);
    }
}

/* 0x43e510: to nearest, a tie to even. x >= 0. */
static long nearest(double x)
{
    const long   n = (long)(x < 1.0e9 ? x : 1.0e9);
    const double rest = x - (double)n;

    return rest > 0.5 || (rest == 0.5 && (n & 1) != 0) ? n + 1 : n;
}

/* 0x460d80: contact with a face of a special surface; tells the actor about it at random,
 * about five times a second at any frame rate. 1 when the face is of that sort. */
static int surface_contact(World *w, const WorldMove *m, const MapFace *f, float dt)
{
    long every;

    if (f == NULL || (m->mask & M_QUIET) != 0u || (f->flags & FF_SURFACE) == 0u)
        return 0;
    /* PINNED (0x460da7-0x460de0), with its constants: a random byte is a multiple of the ticks in
     * 0.2 s, both rounded to nearest. That is asked on every tick somebody stands there,
     * because such a floor also keeps him awake (no WC_F1_RESTING, see land). */
    every = nearest(0.2 / (double)dt);
    if (every < 1)
        every = 1;                          /* PORT GUARD: retail divides by zero */
    if ((nearest((double)PcodePrims_Rand() * (double)0.007782219909131527f) & 0xff) % every == 0)
        (void)World_PostMessage(w, m->self, 0x16, (float)((f->flags >> 25) & 7u),
                                (float)f->flags, -1.0f, -1.0f);
    return 1;
}

/* Entering or leaving a kind of surface underfoot: message once per change. The second
 * parameter is the flags dword itself, not a number. */
static void surface_change(World *w, WorldMove *m, const MapFace *f, uint32_t faceBit,
                           uint32_t stateBit, int msg)
{
    int on = (f->flags & faceBit) != 0u;

    if (on == ((m->flags1 & stateBit) != 0u))
        return;
    if ((m->mask & M_QUIET) == 0u)
        (void)World_PostMessage(w, m->self, msg, on ? 0.0f : 1.0f, bits_as_float(f->flags),
                                -1.0f, -1.0f);
    m->flags1 ^= stateBit;
}

/* ---- the move ----------------------------------------------------------- */

static void advance(WorldMove *m, float k)
{
    int i;
    for (i = 0; i < 3; i++)
        m->origin[i] += m->delta[i] * k;
}

/* What a horizontal or slope hit reports (shared by 0x460eb0 and 0x4612c0). */
static void report_wall(World *w, WorldMove *m, int faceEvent, float dt)
{
    (void)surface_contact(w, m, m->wall.face, dt);
    if (m->wall.type != WC_HIT_FACE)
        add_event(m, 0, &m->wall);
    else if (faceEvent)
        add_event(m, 1, &m->wall);
}

/* 0x460eb0: up to two sweeps. A hit takes 95% of the way to it; the rest of the step
 * goes along the wall, slowed by ph_friction, and one unit away from it. */
static void slide(World *w, WorldMove *m, float dt)
{
    int pass;

    for (pass = 0; pass < 2; pass++) {
        float l = len3(m->delta), f, tx, ty, along, tl;

        if (l * l < 0.01f) {
            memset(&m->wall, 0, sizeof m->wall);
            m->wall.owner = -1;
            return;
        }
        sweep(w, m);
        if (!m->wall.hit) {
            advance(m, 0.99f);
            return;
        }
        report_wall(w, m, pass == 0, dt);
        if (m->wall.dist < 0.0f)
            return;
        f = m->wall.dist / l;
        advance(m, f * 0.95f);
        if ((m->mask & M_SLIDE) == 0u || pass > 0 ||
            (m->wall.type == WC_HIT_ACTOR && (m->mask & M_NO_ASLIDE) != 0u) ||
            (m->wall.n[0] == 0.0f && m->wall.n[1] == 0.0f))
            return;
        if (fabsf(m->wall.n[0]) <= fabsf(m->wall.n[1])) {
            tx = 1.0f;
            ty = -(m->wall.n[0] / m->wall.n[1]);
        } else {
            tx = -(m->wall.n[1] / m->wall.n[0]);
            ty = 1.0f;
        }
        along = m->delta[0] * tx + m->delta[1] * ty;
        if (along < 0.0f) {
            tx = -tx;
            ty = -ty;
            along = -along;
        }
        tl = sqrtf(tx * tx + ty * ty);
        along *= (1.0f - f) * w->params.ph_friction / tl;   /* `along` is not per unit */
        m->delta[0] = along * tx + m->wall.n[0];
        m->delta[1] = along * ty + m->wall.n[1];
        m->delta[2] = 0.0f;
    }
}

/* 0x4612c0: down the fall line of a floor too steep to stand on, at ph_slopeslide. */
static void slope_slide(World *w, WorldMove *m, const float n[3], float dt)
{
    float tx, ty, d[3], l, speed = w->params.ph_slopeslide, k = 0.0f;
    int   i;

    if (n[0] == 0.0f && n[1] == 0.0f)
        return;                             /* level: retail's 1e-6 test, before 0/0 */
    if (fabsf(n[0]) <= fabsf(n[1])) {
        ty = -(n[0] / n[1]);
        tx = 1.0f;
    } else {
        ty = 1.0f;
        tx = -(n[1] / n[0]);
    }
    d[0] = ty * n[2];
    d[1] = -(tx * n[2]);
    d[2] = tx * n[1] - n[0] * ty;
    l = len3(d);
    if (l < 1e-6f)
        return;
    l = (d[2] > 0.0f) ? -1.0f / l : 1.0f / l;
    for (i = 0; i < 3; i++)
        m->delta[i] = d[i] * l * speed * dt;
    /* As shipped: both components get the x direction (0x4613f3-0x461406). */
    m->velocity[0] = m->velocity[1] = d[0] * l * speed;
    sweep(w, m);
    if (!m->wall.hit) {
        advance(m, 0.99f);
        return;
    }
    report_wall(w, m, 1, dt);
    l = len3(m->delta);
    if (l >= 1.0f && m->wall.dist >= 0.0f)
        k = m->wall.dist / l * 0.99f;
    advance(m, k);
}

/* The direction message 0x10 gives for a ledge (0x4615e0): square to the edge of the
 * floor that the walk crosses first, or straight back when there is none. The edges are
 * the ones pushed out by the probe's hull: 0x46168b adds plane +0x0c, which 0x465080
 * (0x4652c1) writes and the probe has just set; the bare distance is +0x10 (0x46da19). */
static float ledge_angle(const WorldMove *probe, const float from[3], const float d[3])
{
    double   n[3], m[3], a[3], b[3], u[3], best = 1e30, l;
    float    angle = atan2f(d[1], d[0]) + PI_F;
    uint32_t i;
    Clip     k;

    l = (double)len3(d);
    if (l <= 0.01 || probe->floor.face == NULL)
        return angle;
    for (i = 0; i < 3u; i++)
        u[i] = (double)d[i] / l;
    clip_begin(&k, probe->origin, probe->radius, probe->height, d, 0.0);
    (void)face_plane(probe->floor.face, n);
    for (i = 0; i < corner_count(probe->floor.face); i++) {
        double vd, t, at[3] = { (double)from[0], (double)from[1], (double)from[2] };
        corner(probe->floor.face, i, a);
        corner(probe->floor.face, i + 1u, b);
        if (!edge_plane(a, b, n, m))
            continue;
        vd = dot(m, u);
        if (!(fabs(vd) > 0.0001))
            continue;
        t = -((dot(m, at) - dot(m, a) - reach(&k, m)) / vd);
        if (t > 0.0 && t < best) {
            best = t;
            angle = atan2f((float)m[1], (float)m[0]) + PI_F;
        }
    }
    return angle;
}

/* A walker that will not leave its floor: is there floor under the start but only a drop
 * under the end (line 89140)? */
static int at_ledge(World *w, WorldMove *m, const float start[3], const float delta[3])
{
    WorldMove probe = *m;
    float     landing = m->origin[2] - m->floor.dist, drop = start[2] + 2.0f - landing;

    probe.mask &= ~M_ACTORS;
    probe.eventCount = probe.touchCount = 0;
    probe.origin[0] = start[0];
    probe.origin[1] = start[1];
    probe.origin[2] = start[2] + 1.0f;
    if ((m->flags0 & WC_F_PLAYER) == 0u)
        probe.radius = 1.0f;
    trace_vertical(w, &probe, DOWN, drop);
    if (!probe.floor.hit || !(landing < start[2] + 1.0f - probe.floor.dist))
        return 0;
    if ((m->mask & M_QUIET) == 0u) {
        int had = m->eventCount;
        add_event(m, 4, NULL);
        if (m->eventCount > had) {
            memcpy(m->event[had].at, start, sizeof m->event[had].at);
            m->event[had].angle = ledge_angle(&probe, start, delta);
        }
    }
    return 1;
}

/* Landing (from line 88961). `fall` is the wanted vertical move, <= 0 plus the lift. */
static void land(World *w, WorldMove *m, float fall, float dt)
{
    const WorldHit *h = &m->floor;
    float           rest = 0.25f, nz = (h->type == WC_HIT_ACTOR) ? h->n[2] : face_nz(h->face);
    int             quiet = (m->mask & M_QUIET) != 0u, special = 0;

    if (h->type != WC_HIT_ACTOR) {
        special = surface_contact(w, m, h->face, dt);
        surface_change(w, m, h->face, FF_80, WC_F1_FACE80, 0x17);
        surface_change(w, m, h->face, FF_LIQUID, WC_F1_LIQUID, 0x43);
    }
    if ((m->mask & M_GROUNDED) == 0u && !quiet) {
        if (h->type == WC_HIT_FACE) {
            add_event(m, (double)nz <= WALK_NZ ? 1 : 2, h);
        } else {
            (void)World_PostMessage(w, m->self, 0x13, (float)h->owner, 0.0f, nz,
                                    m->velocity[2]);
            (void)World_PostMessage(w, h->owner, 0x11, nz, (float)m->self, 0.0f, 1.0f);
        }
    }
    if (h->type != WC_HIT_FACE && !quiet) {
        const Entity *o = Entity_ConstAt(w->pool, h->owner);
        WorldHit      on = *h;

        on.face = NULL;                                     /* reported flags are 0 */
        add_event(m, 3, &on);
        if ((Entity_Flags(o) & ENTITY_FLAG_POLYOBJ) != 0u &&
            (flags1_of(o) & WC_F1_NO_RIDERS) == 0u) {
            Entity_SetInt(Entity_At(w->pool, m->self), WC_O_RIDING / 4u, h->owner);
            rest = 1.0f;
        }
        if ((m->mask & M_RESTING) != 0u)
            (void)World_PostMessage(w, h->owner, 0x11, nz, (float)m->self, 0.0f, 1.0f);
    }
    m->origin[2] += rest + ((h->dist <= 1.0f - fall) ? -h->dist : fall);
    if (m->velocity[2] < 0.0f)
        m->velocity[2] *= 1.0f - fabsf(h->n[2]);
    m->flags0 |= WC_F_GROUNDED;
    if (h->type == WC_HIT_ACTOR) {
        if (getf(Entity_ConstAt(w->pool, h->owner), ENTITY_O_HEIGHT) > 32.0f) {
            m->flags1 |= WC_F1_ON_ACTOR;
            m->flags0 &= ~WC_F_GROUNDED;
        }
    } else if ((h->face->flags & FF_WALKABLE) == 0u && (double)h->n[2] <= WALK_NZ) {
        m->flags0 &= ~WC_F_GROUNDED;
    } else if (h->type == WC_HIT_FACE && !special) {
        m->flags1 |= WC_F1_RESTING;
    }
}

/* Raise the hull by `up` (wanted motion) and *lift (room to step), as far as the ceiling
 * allows. Returns the part of `up` that was possible. */
static float rise(World *w, WorldMove *m, float up, float *lift, float dt)
{
    float           reachUp = up + *lift + 1.0f;
    const WorldHit *c = &m->ceiling;

    trace_vertical(w, m, UP, reachUp);
    if (c->hit) {
        if (c->type != WC_HIT_ACTOR)
            (void)surface_contact(w, m, c->face, dt);
        if (c->dist < 0.0f) {
            *lift = 0.0f;
            return 0.0f;
        }
        if (c->dist < reachUp) {
            if (c->dist - 1.0f < up) {
                add_event(m, 1, c);
                *lift = 0.0f;
                up = (c->dist > 1.0f) ? c->dist - 1.0f : 0.0f;
            } else {
                *lift = c->dist - 1.0f - up;
            }
        }
    }
    m->origin[2] += up + *lift;
    return up;
}

/* Straight up, with nothing at that height or above: the traces up and down would find
 * nothing. Their boxes begin 1 below the feet, and 2 and a step below where the rise ends. */
static int rises_freely(const World *w, WorldMove *m)
{
    m->mins[2] = m->origin[2] - fabsf(m->step) - 4.0f;
    lists_need(w);
    return above_all(w, m);
}

int WorldCollide_Move(World *w, WorldMove *m, float dt)
{
    const int falls = (m->mask & M_GRAVITY) != 0u &&
                      (m->flags0 & (WC_F_PLAYER | WC_F_GHOST)) != (WC_F_PLAYER | WC_F_GHOST);
    const int player = (m->flags0 & WC_F_PLAYER) != 0u;
    float     pull = 0.0f, dz, down, up, lift, stepUp = 0.0f, below, start[3], delta[3];
    int       across, retried = 0;

    if (w->grids == NULL || !(dt > 0.0f))
        return 0;
    lists_enter();
    if (falls) {
        pull = dt * ((m->flags0 & WC_F_LOW_GRAVITY) != 0u ? w->params.a_lowgravity
                                                          : w->params.a_gravity);
        m->delta[2] -= pull * dt;
    }
    dz = m->delta[2];
    down = (dz <= 0.0f) ? dz : 0.0f;
    up = (dz <= 0.0f) ? 0.0f : dz;
    m->delta[2] = 0.0f;
    memcpy(delta, m->delta, sizeof delta);
    memcpy(start, m->origin, sizeof start);
    across = delta[0] * delta[0] + delta[1] * delta[1] > 0.001f;
    if (across && (m->mask & M_STEP) != 0u)
        stepUp = m->step;
    if (up > 0.001f && !across && !falls && !player && rises_freely(w, m)) {
        m->flags0 &= ~WC_F_GROUNDED;
        m->origin[2] += up;
        return 1;
    }

    for (lift = stepUp;; lift = 0.0f) {
        float radius = m->radius;

        m->eventCount = 0;
        if (up + lift > 0.001f)
            up = rise(w, m, up, &lift, dt);
        if (across)
            slide(w, m, dt);
        below = player ? 0.0f : m->step;
        if (player)
            m->flags1 &= ~WC_F1_AIRBORNE;
        else if ((m->flags0 & WC_F_LEDGE_STOP) != 0u)
            m->radius = 1.0f;
        trace_vertical(w, m, DOWN, 1.0f + below + lift - down);
        m->radius = radius;
        if (!m->floor.hit || m->floor.dist >= 1.0f - (down - lift))
            break;
        if (m->floor.dist < 0.0f)
            m->floor.dist = 0.0f;
        if ((m->floor.type != WC_HIT_ACTOR && (m->floor.face->flags & FF_WALKABLE) != 0u) ||
            (double)m->floor.n[2] > WALK_NZ)
            break;
        if (retried || stepUp <= 0.001f || up >= 0.001f) {
            /* Steep: settle onto it, slide down it, look for the floor again. */
            const float n[3] = { m->floor.n[0], m->floor.n[1], m->floor.n[2] };
            float       fall = down - lift;
            if (m->floor.dist <= 1.0f - fall) {
                m->origin[2] -= m->floor.dist;
                lift = 1.0f - fall - m->floor.dist;
            } else {
                m->origin[2] += fall;
                lift = 1.0f;
            }
            down = 0.0f;
            slope_slide(w, m, n, dt);
            m->origin[2] += 1.0f;
            trace_vertical(w, m, DOWN, 1.0f + lift + below);
            break;
        }
        /* The step only led onto something steep: do it over at floor level. */
        retried = 1;
        memcpy(m->origin, start, sizeof start);
        memcpy(m->delta, delta, sizeof delta);
        m->touchCount = 0;
    }

    if (m->floor.hit && m->floor.dist < 1.0f - (down - lift)) {
        if (m->floor.dist < 0.0f)
            m->floor.dist = 0.0f;
        land(w, m, down - lift, dt);
        return 1;
    }
    if (!m->floor.hit)
        m->floor.dist = 1.0f + below + lift - down;
    if (player && (m->velocity[2] < -100000.0f || -down - lift < m->floor.dist))
        m->flags1 |= WC_F1_AIRBORNE;
    if ((m->flags0 & WC_F_LEDGE_STOP) != 0u && dz < 0.0f && below + lift < m->floor.dist &&
        at_ledge(w, m, start, delta))
        return 0;
    m->flags0 &= ~WC_F_GROUNDED;
    m->origin[2] += down - lift;
    if (falls)
        m->velocity[2] -= pull;
    return 1;
}

/* ---- entity in, entity out ---------------------------------------------- */

void WorldCollide_Begin(const World *w, int slot, float dt, WorldMove *m)   /* 0x46d150 */
{
    const Entity *e = Entity_ConstAt(w->pool, slot);
    int           i;

    memset(m, 0, offsetof(WorldMove, touch));       /* the lists behind it are counted */
    Entity_GetOrigin(e, m->origin);
    Entity_GetVelocity(e, m->velocity);
    for (i = 0; i < 3; i++)
        m->delta[i] = m->velocity[i] * dt;
    m->radius  = getf(e, ENTITY_O_RADIUS);
    m->height  = getf(e, ENTITY_O_HEIGHT);
    m->step    = getf(e, WC_O_STEP);
    m->self    = slot;
    m->spawner = geti(e, ENTITY_O_SPAWNER);
    m->flags0  = Entity_Flags(e);
    m->flags1  = flags1_of(e);
    m->wall.owner = m->floor.owner = m->ceiling.owner = -1;
    m->mask = (m->flags0 & WC_F_WORLD_ONLY) != 0u ? M_FACES
                                                  : M_FACES | M_ACTORS | M_POLYOBJS;
    if (m->flags0 & WC_F_GRAVITY)       m->mask |= M_GRAVITY;
    if (m->flags0 & WC_F_STEPS)         m->mask |= M_STEP;
    if (!(m->flags0 & WC_F_NO_SLIDE))   m->mask |= M_SLIDE;
    if (m->flags0 & WC_F_GROUNDED)      m->mask |= M_GROUNDED;
    if (m->flags1 & WC_F1_RESTING)      m->mask |= M_RESTING;
    if (m->flags1 & WC_F1_NO_ASLIDE)    m->mask |= M_NO_ASLIDE;
}

static float wrap_pi(float a)                                               /* 0x43fc10 */
{
    if (fabsf(a) > 94.2477822303772f)
        a = atan2f(sinf(a), cosf(a));
    while (a < -PI_F) a += TWO_PI;
    while (a >= PI_F) a -= TWO_PI;
    return a;
}

void WorldCollide_Finish(World *w, const WorldMove *m, float dt)            /* 0x46d470 */
{
    Entity *e = Entity_At(w->pool, m->self);
    float   old[3], moved[3];
    int     i;

    Entity_GetOrigin(e, old);
    for (i = 0; i < 3; i++)
        moved[i] = m->origin[i] - old[i];
    Entity_SetOrigin(e, m->origin[0], m->origin[1], m->origin[2]);
    Entity_SetVelocity(e, m->velocity[0], m->velocity[1], m->velocity[2]);
    Entity_SetFlags(e, m->flags0);
    Entity_SetRaw(e, ENTITY_O_PCSAV_FLAG / 4u, m->flags1);
    if ((fabsf(moved[0]) <= 1e-6f && fabsf(moved[1]) <= 1e-6f) || !(dt > 0.0f)) {
        setf(e, WC_O_HEADING, wrap_pi(getf(e, ENTITY_O_YAW)));
        setf(e, WC_O_SPEED, 0.0f);
    } else {
        setf(e, WC_O_HEADING, atan2f(moved[1], moved[0]));
        setf(e, WC_O_SPEED, len3(moved) / dt);
    }
}

static float turned_round(float a)
{
    a += PI_F;
    return (a >= PI_F) ? a - TWO_PI : a;
}

void WorldCollide_SendMessages(World *w, const WorldMove *m, const float total[3])
{
    int i;

    for (i = 0; i < m->eventCount; i++) {                                   /* 0x45e790 */
        const WorldEvent *ev = &m->event[i];
        float             angle = atan2f(ev->n[1], ev->n[0]);

        switch (ev->kind) {
        case 0:         /* ran into an actor or polyobj: both are told */
            (void)World_PostMessage(w, m->self, 0x11, ev->n[2], (float)ev->other, angle, 1.0f);
            (void)World_PostMessage(w, ev->other, 0x11, ev->n[2], (float)m->self,
                                    turned_round(angle), 0.0f);
            break;
        case 1:         /* the first parameter is the flags dword itself */
            (void)World_PostMessage(w, m->self, 0x0f, bits_as_float(ev->faceFlags), angle,
                                    ev->n[2], -1.0f);
            break;
        case 2:
            (void)World_PostMessage(w, m->self, 0x12, total[2], (float)ev->faceFlags, angle,
                                    ev->n[2]);
            break;
        case 3:
            (void)World_PostMessage(w, ev->other, 0x15, (float)ev->faceFlags, (float)m->self,
                                    -1.0f, -1.0f);
            break;
        default:
            (void)World_PostMessage(w, m->self, 0x10, ev->at[0], ev->at[1], ev->at[2],
                                    ev->angle);
            break;
        }
    }
    /* Triggers passed through, latest first, up to where the last sweep ended (tail of
     * 0x462920). */
    for (i = m->touchCount - 1; i >= 0; i--) {
        const WorldTouch *t = &m->touch[i];
        double            n[3];

        if (t->dist > m->wall.dist)
            continue;
        (void)face_plane(t->face, n);
        (void)World_PostMessage(w, t->owner, 0x11, (float)n[2], (float)m->self,
                                turned_round(atan2f((float)n[1], (float)n[0])), 0.0f);
    }
}

/* ---- brushes pushing actors (0x467c20) ---------------------------------- */

/* World = Rz(yaw) Rx(pitch) Ry(-roll) local, as brushes are posed (0x43eb10). */
static void turn_rows(const float ang[3], float r[3][3])
{
    const float sp = sinf(ang[0]), cp = cosf(ang[0]);
    const float sr = sinf(ang[1]), cr = cosf(ang[1]);
    const float sy = sinf(ang[2]), cy = cosf(ang[2]);
    const float m[3][3] = { { cr,       0.0f, -sr      },
                            { -sp * sr, cp,   -sp * cr },
                            { cp * sr,  sp,   cp * cr  } };
    int c;

    for (c = 0; c < 3; c++) {
        r[0][c] = cy * m[0][c] - sy * m[1][c];
        r[1][c] = sy * m[0][c] + cy * m[1][c];
        r[2][c] = m[2][c];
    }
}

/* 0x4627e0 with 0x43f3c0. PINNED, and not what one would write: with A the pose before and B
 * the one after, retail applies A^-1 B to the place relative to the pivot, in the world's axes,
 * where B A^-1 is the turn. The two are the same for a brush that turns about one axis and
 * stands at no angle about the others. A rider of MISSION's catapult, which swings up about its
 * roll axis at a yaw of 0.066, is carried about the world's y axis and not about the arm's. */
void WorldCollide_TurnOffset(const float pivot[3], const float from[3], const float to[3],
                             const float point[3], float out[3])
{
    const float d[3] = { point[0] - pivot[0], point[1] - pivot[1], point[2] - pivot[2] };
    float       a[3][3], b[3][3], r[3];
    int         i, k;

    turn_rows(from, a);
    turn_rows(to, b);
    for (i = 0; i < 3; i++) {
        for (k = 0; k < 3; k++)
            r[k] = a[0][i] * b[0][k] + a[1][i] * b[1][k] + a[2][i] * b[2][k];
        out[i] = r[0] * d[0] + r[1] * d[1] + r[2] * d[2] - d[i];
    }
}

/* Whom a moving brush can push at all: solid, linked, not its own, and in the box m->mins to
 * m->maxs. The slots come from the mover's list of solid actors. */
static int in_brush_way(const WorldMove *m, const Entity *e, int slot)
{
    const uint32_t need = ENTITY_FLAG_IN_USE | WC_F_SOLID | ENTITY_FLAG_GRID_LINKED;
    float          o[3], r;

    if ((Entity_Flags(e) & (need | ENTITY_FLAG_POLYOBJ | WC_F_WORLD_ONLY)) != need ||
        slot == m->self || slot == m->spawner || geti(e, ENTITY_O_SPAWNER) == m->self)
        return 0;
    r = getf(e, ENTITY_O_RADIUS);
    Entity_GetOrigin(e, o);
    return !(m->maxs[0] < o[0] - r || m->maxs[1] < o[1] - r || m->maxs[2] < o[2] ||
             o[0] + r < m->mins[0] || o[1] + r < m->mins[1] ||
             o[2] + getf(e, ENTITY_O_HEIGHT) < m->mins[2]);
}

/* 0x467860: would the brush, moving by m->delta, run into this actor? The sweep is done
 * the other way round: the actor against the brush. `limit` and h->dist shrink. */
static int brush_meets(const WorldMove *m, const MapFace *f, int count, const Entity *e,
                       int slot, float limit, WorldHit *h)
{
    float       o[3], r = getf(e, ENTITY_O_RADIUS), tall = getf(e, ENTITY_O_HEIGHT);
    const float dir[3] = { -m->delta[0], -m->delta[1], -m->delta[2] };
    const int   player = Entity_HasFlag(e, WC_F_PLAYER);
    int         i, any = 0;
    Clip        hull, k;

    if (dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2] < 0.001f)
        return 0;
    Entity_GetOrigin(e, o);
    clip_begin(&hull, o, r, tall, dir, 0.0);
    for (i = 0; i < count; i++) {
        double n[3], wf;

        if (!face_usable(&f[i]))
            continue;
        wf = face_plane(&f[i], n);
        if (n[0] * (double)dir[0] + n[1] * (double)dir[1] + n[2] * (double)dir[2] > -0.001 ||
            dot(n, hull.c) + wf < -0.0001)
            continue;
        k = hull;
        k.limit = (double)limit;
        if (clip_face(&k, &f[i], n, wf, player, !player) && k.t < (double)h->dist) {
            clip_result(&k, &f[i], WC_HIT_ACTOR, slot, h);
            limit = h->dist;
            any = 1;
        }
    }
    return any;
}

/* Shove one actor by `d`. Returns how far it went and tells the brush: 0x11 when it gave
 * way by at least half, else 0x14 (`*held` = 1). */
static float shove(World *w, int brush, int slot, const float d[3], float dt, WorldMove *m,
                   float went[3], int *held)
{
    Entity *e = Entity_At(w->pool, slot);
    float   old[3], far = 0.0f, want = len3(d);
    int     i;

    WorldCollide_Begin(w, slot, dt, m);
    memcpy(m->delta, d, sizeof m->delta);
    m->mask &= ~(M_ACTORS | M_SLIDE | M_GRAVITY);
    went[0] = went[1] = went[2] = 0.0f;
    if (WorldCollide_Move(w, m, dt)) {
        Entity_GetOrigin(e, old);
        for (i = 0; i < 3; i++)
            went[i] = m->origin[i] - old[i];
        Entity_SetOrigin(e, m->origin[0], m->origin[1], m->origin[2]);
        lists_moved(w, slot);
        Entity_AndFlags(e, ~ENTITY_FLAG_GRID_LINKED);                   /* lines 92568, 92577 */
        if (!Entity_HasFlag(e, WC_F_NO_GRID) &&
            Phys_CellIndex(&w->grids->faces, m->origin[0], m->origin[1]) >= 0) {
            Entity_OrFlags(e, ENTITY_FLAG_GRID_LINKED);
            Entity_Linked(w->pool, slot);
        }
        Entity_SetRaw(e, ENTITY_O_PCSAV_FLAG / 4u, flags1_of(e) & ~WC_F1_RESTING);
        far = len3(went);
    }
    *held = far < want * 0.5f;
    if (*held)
        (void)World_PostMessage(w, brush, 0x14, (float)slot, 0.0f, -1.0f, -1.0f);
    else
        (void)World_PostMessage(w, brush, 0x11, 0.0f, (float)slot, -1.0f, -1.0f);
    return far;
}

static const MapFace *push_begin(World *w, int slot, float dt, WorldMove *m, int *count,
                                 const float **lo, const float **hi)
{
    if (w == NULL || w->pool == NULL || w->map == NULL || w->grids == NULL ||
        !(dt > 0.0f) || !Entity_IsLive(w->pool, slot))
        return NULL;
    WorldCollide_Begin(w, slot, dt, m);
    if ((m->flags0 & WC_F_GHOST) != 0u)
        return NULL;
    return brush_of(w->map, Entity_ConstAt(w->pool, slot), count, lo, hi);
}

/* Retail notes everybody in the way first, each at the head of a chain, and then goes along
 * the chain: the one met last is pushed, linked again and reported first (0x467650 with
 * 0x45e640; for a turn the second half of 0x467c20, line 92785). A chain draws on a pool of
 * 256; whoever is beyond that is not pushed (PD-WC3). */
typedef struct Pushed { uint64_t key; int slot; float dist, delta[3]; } Pushed;
enum { MAX_PUSHED = 256 };
static Pushed g_pushed[MAX_PUSHED];             /* pushes do not nest */

static int push_note(const World *w, int n, int slot, float dist, const float delta[3])
{
    Pushed p;
    int    k;

    p.key = WorldCollide_ActorKey(&w->grids->faces, w->pool, slot);
    p.slot = slot;
    p.dist = dist;
    memcpy(p.delta, delta, sizeof p.delta);
    if (n >= MAX_PUSHED)
        return n;
    for (k = n; k > 0 && p.key > g_pushed[k - 1].key; k--)
        g_pushed[k] = g_pushed[k - 1];
    g_pushed[k] = p;
    return n + 1;
}

static float push_linear(World *w, int slot, const float step[3], float dt)
{
    WorldMove      m, other;
    const float   *lo, *hi;
    int            count, i, s, p, n = 0;
    float          l = len3(step), take = l;
    const MapFace *f = push_begin(w, slot, dt, &m, &count, &lo, &hi);

    if (f == NULL || l * l < 0.01f)
        return 1.0f;
    lists_need(w);
    memcpy(m.delta, step, sizeof m.delta);
    for (i = 0; i < 3; i++) {
        m.mins[i] = lo[i] + (step[i] < 0.0f ? step[i] : 0.0f);
        m.maxs[i] = hi[i] + (step[i] > 0.0f ? step[i] : 0.0f);
    }
    for (i = 0; i < L.actors; i++) {
        const Entity *e = &w->pool->slots[L.actor[i]];
        WorldHit      h;

        if (!in_brush_way(&m, e, L.actor[i]))
            continue;
        memset(&h, 0, sizeof h);
        h.dist = l + 1.0f;
        if (brush_meets(&m, f, count, e, L.actor[i], l + 1.0f, &h))
            n = push_note(w, n, L.actor[i], h.dist, step);
    }
    for (p = 0; p < n && (m.flags1 & WC_F1_NO_PUSH) == 0u; p++) {
        const float dist = g_pushed[p].dist, k = (l + 1.0f - dist) / l;
        float       d[3], went[3];
        int         held;

        s = g_pushed[p].slot;
        for (i = 0; i < 3; i++)
            d[i] = step[i] * k;
        if (len3(d) <= 0.5f)
            continue;
        (void)shove(w, slot, s, d, dt, &other, went, &held);
        Entity_SetRaw(Entity_At(w->pool, s), ENTITY_O_PCSAV_FLAG / 4u,
                      flags1_of(Entity_ConstAt(w->pool, s)) & ~WC_F1_RESTING);
        if (held) {
            /* Not d: 0x468125-0x46814c read the pushed actor's own block +0x1c..+0x24
             * (it starts at esp+0x120) after the mover ran, and that clears its z. */
            float room = (dist - 1.5f + (went[0] * other.delta[0] + went[1] * other.delta[1] +
                                           went[2] * other.delta[2]) / len3(d)) * 0.95f;
            if (room < take)
                take = room;
        }
    }
    if ((m.flags1 & WC_F1_CRUSH) != 0u || n == 0)
        return 1.0f;
    if ((m.flags1 & WC_F1_NO_PUSH) != 0u || take < 0.0f)
        return 0.0f;
    return take / l;
}

/* How far a turning brush means to carry what is in its way, as retail has it (0x43edb0 and
 * lines 92801 to 92812): M D x - M x, with D the turn of this step, M the angles of the axes
 * that do NOT turn, and x the place relative to the pivot, in the world's axes. That is the
 * true displacement as long as M is the identity. For a brush that turns about one axis while
 * it stands at an angle about another, x should have been taken back by M first; so somebody on
 * an arm that swings up while it points 90 degrees round is pushed sideways. */
static void push_offset(float after[3][3], float rest[3][3], const float x[3], float out[3])
{
    int i;

    for (i = 0; i < 3; i++)
        out[i] = after[i][0] * x[0] + after[i][1] * x[1] + after[i][2] * x[2] -
                 (rest[i][0] * x[0] + rest[i][1] * x[1] + rest[i][2] * x[2]);
}

static float push_turn(World *w, int slot, const float turn[3], float dt)
{
    WorldMove      m, other;
    const float   *lo, *hi;
    float          still[3], rest[3][3], step[3][3], after[3][3], frac = 1.0f, limit;
    const Entity  *brush;
    int            count, i, j, s, p, n = 0;
    const MapFace *f = push_begin(w, slot, dt, &m, &count, &lo, &hi);

    limit = fabsf(turn[0]) + fabsf(turn[1]) + fabsf(turn[2]);
    if (f == NULL || !(limit > 0.0f))
        return 1.0f;
    brush = Entity_ConstAt(w->pool, slot);
    still[0] = getf(brush, ENTITY_O_PITCH);
    still[1] = getf(brush, ENTITY_O_ROLL);
    still[2] = getf(brush, ENTITY_O_YAW);
    for (i = 0; i < 3; i++) {
        /* An axis turns by its speed (line 92640), also in a step that finds it at its goal. */
        if (turn[i] != 0.0f || fabsf(getf(brush, WC_O_TURN_SPEED + 4u * (unsigned)i)) > 0.001f)
            still[i] = 0.0f;
        m.mins[i] = m.origin[i] - m.radius;
        m.maxs[i] = m.origin[i] + m.radius;
    }
    limit *= m.radius + 64.0f;
    turn_rows(still, rest);
    turn_rows(turn, step);
    for (i = 0; i < 3; i++)
        for (j = 0; j < 3; j++)
            after[i][j] = rest[i][0] * step[0][j] + rest[i][1] * step[1][j] +
                          rest[i][2] * step[2][j];
    lists_need(w);
    for (j = 0; j < L.actors; j++) {
        const Entity *e = &w->pool->slots[L.actor[j]];
        WorldHit      h;
        float         at[3], d[3], k, l;

        if (!in_brush_way(&m, e, L.actor[j]))
            continue;
        /* The displacement of the actor's far side: its origin pushed out by its radius. */
        Entity_GetOrigin(e, at);
        for (i = 0; i < 3; i++)
            d[i] = at[i] - m.origin[i];
        l = len3(d);
        if (l < 1e-6f)
            continue;                                                       /* PD-WC4 */
        k = (getf(e, ENTITY_O_RADIUS) + l) / l;
        for (i = 0; i < 3; i++)
            d[i] *= k;
        push_offset(after, rest, d, m.delta);
        l = len3(m.delta);
        memset(&h, 0, sizeof h);
        h.dist = limit;
        if (l > 1.0f && brush_meets(&m, f, count, e, L.actor[j], limit, &h))
            n = push_note(w, n, L.actor[j], h.dist, m.delta);
    }
    for (p = 0; p < n && (m.flags1 & WC_F1_NO_PUSH) == 0u; p++) {
        const float dist = g_pushed[p].dist, l = len3(g_pushed[p].delta);
        const float k = (l + 1.0f - dist) / l;
        float       d[3], went[3], far;
        int         held;

        s = g_pushed[p].slot;
        if (dist > l)
            continue;
        for (i = 0; i < 3; i++)
            d[i] = g_pushed[p].delta[i] * k;
        if (len3(d) <= 0.5f)
            continue;
        far = shove(w, slot, s, d, dt, &other, went, &held);
        if (held && (far + dist) * 0.95f / l < frac)
            frac = (far + dist) * 0.95f / l;
    }
    if ((m.flags1 & WC_F1_CRUSH) != 0u || n == 0)
        return 1.0f;
    if ((m.flags1 & WC_F1_NO_PUSH) != 0u || frac < 0.0f)
        return 0.0f;
    return frac;
}

/* One set of lists serves all the shoves of a push, and all pushes of a pass that keeps it. */
float WorldCollide_PushLinear(World *w, int slot, const float step[3], float dt)
{
    const int kept = L.kept;
    float     part;

    lists_enter();
    L.kept = 1;
    part = push_linear(w, slot, step, dt);
    L.kept = kept;
    lists_enter();
    return part;
}

float WorldCollide_PushTurn(World *w, int slot, const float turn[3], float dt)
{
    const int kept = L.kept;
    float     part;

    lists_enter();
    L.kept = 1;
    part = push_turn(w, slot, turn, dt);
    L.kept = kept;
    lists_enter();
    return part;
}
