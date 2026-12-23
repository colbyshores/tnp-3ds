/*
 * world_query.c — map-side implementation of PcodeQueryProvider (see world_query.h).
 *
 * WHY THIS DOES NOT CALL Phys_TraceHull / Phys_SweepActorsAndPolyobjs. Retail's
 * sight prims run move mode 0 (0x464310 -> 0x464420 -> 0x463bd0 -> 0x4640b0), which
 * is not the mover sweep those functions port:
 *   - it is a zero-radius ray that WALKS the 256-unit cells along its length and
 *     stops early, instead of testing every cell under the segment's bounding box;
 *   - it sees live entities as vertical cylinders and polyobjs through the entity
 *     that owns them, whereas the mover sweep only knows the map's static records;
 *   - a floor blocks a ray that comes up from underneath.
 * It also has to be cheap: scripts call it from every AI think.
 *
 * Cost per trace: one flags-word pass over the 512 slots, then three cells per
 * 256 units travelled, each face behind a bounding-box reject and an epoch stamp.
 *
 * PORT DECISIONS
 *   PD-WQ1 Actor cells are derived from current origins on each call. Retail keeps
 *          intrusive cell lists that a move relinks; the port has no live actor
 *          grid. Consequence: a script's unlinkActor has no effect on these queries.
 *          Slots carrying +0x11c bit 0x10000, which 0x402980 refuses to link, are
 *          left out.
 *   PD-WQ2 Within a cell actors and brushes count in retail's order, most recently
 *          linked first (world_collide.h, WorldCollide_Linked). The port scans the slots
 *          and looks at the order only where it shows: between hits at the same distance,
 *          and in the list a gather returns.
 *   PD-WQ3 A polyobj is read from the map's own face, plane and bounds records. They
 *          are WORLD space: world_effects.c re-poses them from the owning entity at
 *          every relink, which is the pose retail's trace reads too (0x485160 caches
 *          it, 0x463bd0 tests the world ray against it, decomp 90321). Without
 *          WorldEffects installed a brush stays where the loader put it.
 *   PD-WQ4 checkPosition's bounding-box reject ignores the entity's velocity, which
 *          retail folds in (0x460c40). The box only pre-filters; the overlap test
 *          that decides is static in retail too.
 *   PD-WQ5 clearLineOfMotion runs the lift and the horizontal sweep of the mode-1
 *          mover (0x461700), which is what decides its answer, but not the floor
 *          probe that follows. Retail lets that probe start a slope slide when the
 *          mover ends over a steep floor, and the slide's own sweep then replaces the
 *          result being tested. A polyobj mover (mode 2) is treated as a plain hull.
 *
 * Provenance: spec-derived (GPL v2 posture), see world_query.h.
 */
#include "world_query.h"

#include "world_collide.h"

#include "../engine_prof.h"
#include "../pcode/prims.h"
#include "../physics/physics.h"

#include <math.h>
#include <string.h>

#define WQ_CELL           PHYS_CELL_SIZE
#define WQ_NOT_SOLID_FACE (PHYS_FF_NOCLIP | PHYS_FF_SKIP_UNLESS)   /* 0x10800 */
#define WQ_F_SOLID        0x00000004u  /* +0x11c bit 2: traces see the entity        */
#define WQ_F_NO_HULL_TEST 0x00000040u  /* +0x11c bit 6: 0x45fb00 returns "free"      */
#define WQ_F_NO_GRID      0x00010000u  /* +0x11c bit 16: 0x402980 will not link it   */
#define WQ_F_FACES_ONLY   0x02000000u  /* +0x11c bit 25: 0x46d150 narrows mask to 1  */

#define WQ_M(off)         ((off) / 4u)

static struct {
    World      *world;
    const Map  *map;
    EntityPool *pool;
    uint32_t    worldFaces;                 /* faces [0, worldFaces) are static world */
    double      edgeSign;                   /* +1/-1: turns edge x normal outward      */
} g_wq;

/* ------------------------------------------------------------------ */
/* Shared pieces                                                       */
/* ------------------------------------------------------------------ */

static PhysGrids *wq_grids(void)
{
    PhysGrids *g;

    if (g_wq.world == NULL || g_wq.map == NULL || g_wq.pool == NULL)
        return NULL;
    g = g_wq.world->grids;
    return (g != NULL && g->built && g->faces.cols != 0u && g->faces.rows != 0u) ? g
                                                                                 : NULL;
}

static float wq_f(const Entity *e, unsigned off) { return Entity_GetFloat(e, WQ_M(off)); }
static int   wq_i(const Entity *e, unsigned off) { return Entity_GetInt(e, WQ_M(off)); }

/* floor(v / 256), clamped so that no input can overflow the int conversion. */
static int wq_cell(float v)
{
    float c = floorf(v * PHYS_CELL_SCALE);

    if (!(c > -1.0e6f))
        return -1000000;
    return (c < 1.0e6f) ? (int)c : 1000000;
}

typedef struct WqRange { int c0, c1, r0, r1; } WqRange;

/* FUN_0046dc00 (decomp 96670) for a box: the clamped cell rectangle, or 0 with an
 * empty rectangle when it lies wholly outside the grid. */
static int wq_range(const PhysGrid *g, float x0, float y0, float x1, float y1,
                    WqRange *r)
{
    int cols = (int)g->cols, rows = (int)g->rows;

    r->c0 = wq_cell(x0 - g->originX);
    r->c1 = wq_cell(x1 - g->originX);
    r->r0 = wq_cell(y0 - g->originY);
    r->r1 = wq_cell(y1 - g->originY);
    if (r->c1 < 0 || r->c0 >= cols || r->r1 < 0 || r->r0 >= rows) {
        r->c0 = r->r0 = 1;
        r->c1 = r->r1 = 0;
        return 0;
    }
    if (r->c0 < 0)     r->c0 = 0;
    if (r->r0 < 0)     r->r0 = 0;
    if (r->c1 >= cols) r->c1 = cols - 1;
    if (r->r1 >= rows) r->r1 = rows - 1;
    return 1;
}

/* Same epoch the mover sweep uses to visit a face once per query. */
static uint32_t wq_epoch(PhysGrids *g)
{
    if (++g->epoch == 0u) {
        if (g->faceEpoch != NULL)
            memset(g->faceEpoch, 0, (size_t)g_wq.map->faceCount * sizeof (uint32_t));
        if (g->polyobjEpoch != NULL)
            memset(g->polyobjEpoch, 0,
                   (size_t)g_wq.map->polyobjCount * sizeof (uint32_t));
        g->epoch = 1u;
    }
    return g->epoch;
}

static int wq_box_overlap(const float amin[3], const float amax[3],
                          const float bmin[3], const float bmax[3], float slop)
{
    return amin[0] <= bmax[0] + slop && bmin[0] - slop <= amax[0] &&
           amin[1] <= bmax[1] + slop && bmin[1] - slop <= amax[1] &&
           amin[2] <= bmax[2] + slop && bmin[2] - slop <= amax[2];
}

/* A polyobj reached through its owning entity (PD-WQ3). */
typedef struct WqBrush {
    int            slot, index;         /* its actor, its polyobj */
    const MapFace *faces;
    uint32_t       count;
    const float   *mins, *maxs;         /* world bounds */
} WqBrush;

static const MapPolyobj *wq_polyobj(const Entity *e, int *outIndex)
{
    const Map        *map = g_wq.map;
    const MapPolyobj *po;
    int               pi = wq_i(e, ENTITY_O_UNION_08);

    if (pi < 0 || (uint32_t)pi >= map->polyobjCount)
        return NULL;
    po = &map->polyobjs[pi];
    if (po->startFace < 0 || po->faceCount <= 0 ||
        (uint32_t)po->startFace + (uint32_t)po->faceCount > map->faceCount)
        return NULL;
    *outIndex = pi;
    return po;
}

static int wq_brush(const Entity *e, int slot, WqBrush *b)
{
    const Map        *map = g_wq.map;
    int               pi = -1;
    const MapPolyobj *po = wq_polyobj(e, &pi);

    if (po == NULL)
        return 0;
    b->slot = slot;
    b->index = pi;
    b->faces = &map->faces[po->startFace];
    b->count = (uint32_t)po->faceCount;
    b->mins = &map->polyobjMins[pi * 3];
    b->maxs = &map->polyobjMaxs[pi * 3];
    return 1;
}

/* Effective face plane: n.x = d on the plane, n pointing out of the solid. */
static double wq_plane(const MapFace *f, double n[3])
{
    double s = (f->flags & PHYS_FF_DISAGREE) != 0u ? -1.0 : 1.0;

    n[0] = s * (double)f->plane->normal[0];
    n[1] = s * (double)f->plane->normal[1];
    n[2] = s * (double)f->plane->normal[2];
    return s * (double)f->plane->dist;
}

static double wq_dot(const double a[3], const double b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/* The corners 0x46d6a0 makes edge planes of: the convex outline where the loader dropped
 * inward corners (Map_ConvexOutline; those go in retail's order), else all of them. */
static uint32_t wq_corners(const MapFace *f)
{ return (f->expandedCount > 2u) ? f->expandedCount - 2u : f->vertexCount; }

static const MapVertex *wq_corner(const MapFace *f, uint32_t i)
{
    i %= wq_corners(f);
    return f->vertices[(f->expandedCount > 2u) ? f->expandedIndices[i] : i];
}

/*
 * Outward unit normal of edge i in the face plane: edge x face normal, as 0x46d6a0 builds
 * it, times the map's winding sign (wq_edge_sign) for corners in the map's own order.
 * Returns 0 for an edge too short to define one (< 0.001), which retail replaces with the
 * face plane itself, i.e. no constraint.
 */
static int wq_edge(const MapFace *f, uint32_t i, const double n[3], double m[3],
                   double v[3])
{
    const MapVertex *a = wq_corner(f, i);
    const MapVertex *b = wq_corner(f, i + 1u);
    double           e[3], l;

    v[0] = a->x;
    v[1] = a->y;
    v[2] = a->z;
    e[0] = (double)b->x - v[0];
    e[1] = (double)b->y - v[1];
    e[2] = (double)b->z - v[2];
    m[0] = e[1] * n[2] - e[2] * n[1];
    m[1] = e[2] * n[0] - e[0] * n[2];
    m[2] = e[0] * n[1] - e[1] * n[0];
    l = (double)sqrtf((float)wq_dot(m, m));
    if (l < 0.001)
        return 0;
    if (f->expandedCount <= 2u)
        l *= g_wq.edgeSign;
    m[0] /= l;
    m[1] /= l;
    m[2] /= l;
    return 1;
}

/*
 * Which way edge x normal points for this map's vertex lists. Retail's loader stores
 * each face's vertices in REVERSE disk order (decomp 124178), which makes the product
 * point outward; map.c keeps disk order, which makes it point inward. The faces looked
 * at are convex, so the centroid tells: vote over a sample rather than assume the
 * loader's order.
 */
static double wq_edge_sign(const Map *map)
{
    uint32_t f, i, step = map->faceCount / 256u + 1u;
    int      votes = 0;

    g_wq.edgeSign = 1.0;
    for (f = 0; f < map->faceCount; f += step) {
        const MapFace *face = &map->faces[f];
        double         n[3], m[3], v[3], mid[3] = { 0.0, 0.0, 0.0 };

        if (face->plane == NULL || face->vertices == NULL || face->vertexCount < 3u ||
            face->expandedCount > 2u)
            continue;
        for (i = 0; i < face->vertexCount; i++) {
            mid[0] += (double)face->vertices[i]->x / face->vertexCount;
            mid[1] += (double)face->vertices[i]->y / face->vertexCount;
            mid[2] += (double)face->vertices[i]->z / face->vertexCount;
        }
        (void)wq_plane(face, n);
        for (i = 0; i < face->vertexCount; i++) {
            if (wq_edge(face, i, n, m, v))
                votes += (wq_dot(m, mid) < wq_dot(m, v)) ? 1 : -1;
        }
    }
    return votes < 0 ? -1.0 : 1.0;
}

/* ------------------------------------------------------------------ */
/* Point trace (move mode 0)                                           */
/* ------------------------------------------------------------------ */

typedef struct WqRay {
    float    from[3];
    float    delta[3];        /* after clamping to the grid                       */
    float    dir[3];
    float    len;
    float    mins[3], maxs[3];
    float    best;            /* nearest hit distance so far, starts at len       */
    uint32_t mask;
    uint32_t epoch;
    int      kind;            /* PCQ_HIT_* of the nearest hit                     */
    int      entity;
    uint32_t faceFlags;
    /* pre-filtered candidates */
    int      actorCount, brushCount;
    struct { int slot, col, row; } actor[ENTITY_MAX_SLOTS];
    struct { WqBrush b; WqRange cells; int done; } brush[ENTITY_MAX_SLOTS];
} WqRay;

/*
 * One face against the ray — 0x4640b0 (decomp 90360) + 0x4653a0. The tolerances are
 * retail's: facing 0.001 on the unnormalised move, 0.0001 in front of the plane,
 * 0.1 on the bounding box and on each edge. An upward ray is not subject to the
 * facing tests against a walkable-slope floor, so floors also block from below.
 * `p` and `d` are the ray's start and direction; `slot` owns the brush, -1 = the world.
 */
static void wq_ray_face(WqRay *ray, const MapFace *f, int slot,
                        const double p[3], const double d[3])
{
    double   n[3], h[3], dist, front, denom, t;
    uint32_t i;
    int      k;

    if ((f->flags & WQ_NOT_SOLID_FACE) != 0u || f->plane == NULL ||
        f->vertices == NULL || f->vertexCount < 3u)
        return;
    dist = wq_plane(f, n);
    front = wq_dot(n, p) - dist;
    denom = wq_dot(n, d);
    if (!(n[2] > 0.707 && ray->delta[2] > 0.0f)) {
        if (denom * (double)ray->len > -0.001 || front < -0.0001)
            return;
    }
    t = (denom >= 0.0001 || denom <= -0.0001) ? -(front / denom) : 0.0;
    if (!(t >= 0.0 && t < (double)ray->best))
        return;
    for (k = 0; k < 3; k++) {
        h[k] = p[k] + d[k] * t;
        if (h[k] < (double)f->mins[k] - 0.1 || h[k] > (double)f->maxs[k] + 0.1)
            return;
    }
    for (i = 0; i < wq_corners(f); i++) {
        double m[3], v[3];

        if (wq_edge(f, i, n, m, v) && wq_dot(m, h) - wq_dot(m, v) > 0.1)
            return;
    }
    ray->best = (float)t;
    ray->kind = (slot >= 0) ? PCQ_HIT_ENTITY : PCQ_HIT_WORLD;
    ray->entity = slot;
    ray->faceFlags = (slot >= 0) ? 0u : f->flags;
}

/*
 * Ray against an upright cylinder (x, y, z = bottom) — 0x4658a0. Returns the entry
 * distance through *t. A ray that starts inside has a negative entry and misses.
 */
static int wq_ray_cylinder(const float from[3], const float dir[3], const float base[3],
                           float r, float h, float *t)
{
    float rx = from[0] - base[0];
    float ry = from[1] - base[1];
    float dx = dir[0], dy = dir[1], dz = dir[2];
    float hl = sqrtf(dx * dx + dy * dy);
    float in, out, end;
    int   k;

    if (hl >= 1e-10f) {
        float off = fabsf((dy * rx - dx * ry) / hl);
        float mid, half;

        if (!(off <= r))
            return 0;
        mid = -(rx * dx + ry * dy) / (hl * hl);
        half = sqrtf(r * r - off * off) / hl;
        in = mid - half;
        out = mid + half;
    } else {
        if (r < sqrtf(rx * rx + ry * ry))
            return 0;
        in = -3.0e38f;
        out = 3.0e38f;
    }
    if (fabsf(dz) < 1e-10f) {
        if (from[2] <= base[2] || from[2] >= base[2] + h)
            return 0;
    } else {
        for (k = 0; k < 2; k++) {       /* bottom cap, then top cap */
            int entering = (k == 0) ? dz > 0.0f : dz < 0.0f;

            end = (base[2] + (k == 0 ? 0.0f : h) - from[2]) / dz;
            if (entering) {
                if (out < end)
                    return 0;
                if (in < end)
                    in = end;
            } else {
                if (end < in)
                    return 0;
                if (end < out)
                    out = end;
            }
        }
    }
    if (!(in < out && in >= -0.001f))
        return 0;
    *t = in;
    return 1;
}

static uint64_t wq_actor_key(int slot)
{
    return WorldCollide_ActorKey(&g_wq.world->grids->faces, Entity_ConstAt(g_wq.pool, slot),
                                 slot);
}

/* One actor candidate — the actor branch of 0x463bd0 (decomp 90209). `*here`: the actor
 * of this cell the ray has hit, or -1; what was hit in an earlier cell keeps a tie. */
static void wq_ray_actor(WqRay *ray, int slot, int *here)
{
    const Entity *e = Entity_ConstAt(g_wq.pool, slot);
    float         o[3], r, h, t, rim, dx, dy, dz, c;

    Entity_GetOrigin(e, o);
    r = wq_f(e, ENTITY_O_RADIUS);
    h = wq_f(e, ENTITY_O_HEIGHT);
    if (!wq_ray_cylinder(ray->from, ray->dir, o, r, h, &t))
        return;
    /* Retail then pushes the hit back by how far it lies outside a sphere of radius
     * min(r, h/2) about the centre, so grazing a corner of the cylinder can lose to
     * something behind it or fall off the end of the segment. */
    rim = (r <= h * 0.5f) ? r : h * 0.5f;
    dx = ray->from[0] + ray->dir[0] * t - o[0];
    dy = ray->from[1] + ray->dir[1] * t - o[1];
    dz = ray->from[2] + ray->dir[2] * t - o[2] - h * 0.5f;
    c = sqrtf(dx * dx + dy * dy + dz * dz);
    if (rim < c)
        t += c - rim;
    if (t < ray->best || (t == ray->best && *here >= 0 &&
                          wq_actor_key(slot) < wq_actor_key(*here))) {
        *here = slot;
        ray->best = t;
        ray->kind = PCQ_HIT_ENTITY;
        ray->entity = slot;
        ray->faceFlags = 0u;
    }
}

/* FUN_00463bd0: everything in one cell — actors, polyobjs, then world faces.
 * Returns nonzero once the ray has hit something, here or in an earlier cell. */
static int wq_ray_cell(WqRay *ray, PhysGrids *g, int col, int row, uint32_t mask)
{
    const MapFace *faces = g_wq.map->faces;
    double         p[3], d[3];
    int            i;

    for (i = 0; i < 3; i++) {
        p[i] = (double)ray->from[i];
        d[i] = (double)ray->dir[i];
    }
    if (col < 0 || row < 0 || col >= (int)g->faces.cols || row >= (int)g->faces.rows)
        return 0;
    if ((mask & PCQ_MASK_ACTORS) != 0u) {
        int here = -1;

        for (i = 0; i < ray->actorCount; i++) {
            if (ray->actor[i].col == col && ray->actor[i].row == row)
                wq_ray_actor(ray, ray->actor[i].slot, &here);
        }
    }
    while ((mask & PCQ_MASK_POLYOBJS) != 0u) {          /* the first of those left */
        const WqBrush *b;
        uint32_t       k;
        int            next = -1;

        for (i = 0; i < ray->brushCount; i++) {
            const WqRange *r = &ray->brush[i].cells;

            if (!ray->brush[i].done && col >= r->c0 && col <= r->c1 && row >= r->r0 &&
                row <= r->r1 &&
                (next < 0 || WorldCollide_BrushFirst(&g->polyobjs, g_wq.map, col, row,
                                                     ray->brush[i].b.index,
                                                     ray->brush[next].b.index)))
                next = i;
        }
        if (next < 0)
            break;
        ray->brush[next].done = 1;
        b = &ray->brush[next].b;
        for (k = 0; k < b->count; k++)
            wq_ray_face(ray, &b->faces[k], b->slot, p, d);
    }
    if ((mask & PCQ_MASK_FACES) != 0u) {
        uint32_t        n = 0, k;
        const uint32_t *list = Phys_CellEntries(
            &g->faces, (uint32_t)row * g->faces.cols + (uint32_t)col, &n);

        for (k = 0; list != NULL && k < n; k++) {
            uint32_t fi = list[k];

            if (fi >= g_wq.worldFaces)
                continue;                   /* a polyobj's face: handled above */
            if (g->faceEpoch != NULL) {
                if (g->faceEpoch[fi] == ray->epoch)
                    continue;
                g->faceEpoch[fi] = ray->epoch;
            }
            if (wq_box_overlap(ray->mins, ray->maxs, faces[fi].mins, faces[fi].maxs,
                               0.1f))
                wq_ray_face(ray, &faces[fi], -1, p, d);
        }
    }
    return ray->kind != PCQ_HIT_NONE;
}

/* The solid entities whose boxes touch the segment, with the cells they occupy. */
static void wq_ray_candidates(WqRay *ray, const PhysGrids *g, int self)
{
    int slot;

    ray->actorCount = 0;
    ray->brushCount = 0;
    if ((ray->mask & (PCQ_MASK_ACTORS | PCQ_MASK_POLYOBJS)) == 0u)
        return;
    for (slot = ENTITY_MAX_SLOTS - 1; slot >= 0; slot--) {
        const Entity *e = Entity_ConstAt(g_wq.pool, slot);
        uint32_t      fl = Entity_Flags(e);

        if ((fl & (ENTITY_FLAG_IN_USE | WQ_F_SOLID)) != (ENTITY_FLAG_IN_USE | WQ_F_SOLID))
            continue;
        if ((fl & ENTITY_FLAG_POLYOBJ) != 0u) {
            WqBrush *b = &ray->brush[ray->brushCount].b;

            if ((ray->mask & PCQ_MASK_POLYOBJS) != 0u && wq_brush(e, slot, b) &&
                wq_box_overlap(ray->mins, ray->maxs, b->mins, b->maxs, 0.0f) &&
                wq_range(&g->faces, b->mins[0], b->mins[1], b->maxs[0], b->maxs[1],
                         &ray->brush[ray->brushCount].cells)) {
                ray->brush[ray->brushCount].done = 0;
                ray->brushCount++;
            }
        } else if ((ray->mask & PCQ_MASK_ACTORS) != 0u && slot != self &&
                   (fl & WQ_F_NO_GRID) == 0u) {
            float o[3], r = wq_f(e, ENTITY_O_RADIUS), lo[3], hi[3];

            Entity_GetOrigin(e, o);
            lo[0] = o[0] - r;
            lo[1] = o[1] - r;
            lo[2] = o[2];
            hi[0] = o[0] + r;
            hi[1] = o[1] + r;
            hi[2] = o[2] + wq_f(e, ENTITY_O_HEIGHT);
            if (wq_box_overlap(ray->mins, ray->maxs, lo, hi, 0.001f)) {
                ray->actor[ray->actorCount].slot = slot;
                ray->actor[ray->actorCount].col = wq_cell(o[0] - g->faces.originX);
                ray->actor[ray->actorCount].row = wq_cell(o[1] - g->faces.originY);
                ray->actorCount++;
            }
        }
    }
}

/*
 * The cell walk of 0x464420 (decomp 90493). `a` is the axis the segment covers more
 * of. For each cell along it, from one before the start to one past the end, three
 * cells across are visited around the line's crossing of that cell's centre. The
 * walk stops after the first step that has a hit on record. Because a face is listed
 * in every cell it spans, that hit can be further away than something in a later
 * cell; retail accepts this and so does the port.
 */
static void wq_ray_walk(WqRay *ray, PhysGrids *g, const float s[2], const float e[2])
{
    float dx = e[0] - s[0], dy = e[1] - s[1];
    int   a = (fabsf(dx) > fabsf(dy)) ? 0 : 1;
    int   b = 1 - a;
    int   step, side, i, end, j;
    float slope;

    if (fabsf(dx) < 1.0f && fabsf(dy) < 1.0f) {
        int c = wq_cell(s[0]), r = wq_cell(s[1]), ci, ri;

        /* Near-vertical: the cell itself, then only the actors around it. */
        if (wq_ray_cell(ray, g, c, r, ray->mask))
            return;
        for (ri = r - 1; ri <= r + 1; ri++) {
            for (ci = c - 1; ci <= c + 1; ci++) {
                if (ci != c || ri != r)
                    (void)wq_ray_cell(ray, g, ci, ri, ray->mask & PCQ_MASK_ACTORS);
            }
        }
        return;
    }
    slope = (e[b] - s[b]) / (e[a] - s[a]);
    step = (e[a] > s[a]) ? 1 : -1;
    side = (e[b] > s[b]) ? 1 : -1;
    end = wq_cell(e[a]) + step;
    for (i = wq_cell(s[a]) - step; (end - i) * step >= 0; i += step) {
        int mid = wq_cell((((float)i + 0.5f) * WQ_CELL - s[a]) * slope + s[b]);

        for (j = -1; j <= 1; j++) {
            int across = mid + j * side;

            if (wq_ray_cell(ray, g, a == 0 ? i : across, a == 0 ? across : i,
                            ray->mask))
                end = i;
        }
    }
}

/* Clip `e` (grid space x, y plus world z) to 0..limit on axis k, keeping the line. */
static void wq_clip_axis(const float s[3], float e[3], int k, float limit)
{
    float bound = (e[k] < 0.0f) ? 0.0f : limit;
    float d = e[k] - s[k];
    int   i;

    if (e[k] >= 0.0f && e[k] <= limit)
        return;
    if (fabsf(d) > 0.1f) {
        float f = (bound - s[k]) / d;

        for (i = 0; i < 3; i++) {
            if (i != k)
                e[i] = s[i] + (e[i] - s[i]) * f;
        }
    }
    e[k] = bound;
}

int WorldQuery_Trace(const float from[3], const float to[3], uint32_t mask, int self,
                     PcodeQueryTrace *out)
{
    static WqRay ray;            /* large, and traces never nest */
    PhysGrids   *g = wq_grids();
    float        s[3], e[3], w, h;
    int          k;

    if (out == NULL)
        return 0;
    memset(out, 0, sizeof *out);
    out->entity = -1;
    if (from == NULL || to == NULL)
        return 0;
    memcpy(out->pos, to, sizeof out->pos);
    if (g == NULL)
        return 0;

    s[0] = from[0] - g->faces.originX;
    s[1] = from[1] - g->faces.originY;
    s[2] = from[2];
    e[0] = to[0] - g->faces.originX;
    e[1] = to[1] - g->faces.originY;
    e[2] = to[2];
    w = (float)g->faces.cols * WQ_CELL;
    h = (float)g->faces.rows * WQ_CELL;
    /* A start outside the grid sees nothing; the negated form also rejects NaN. */
    if (!(s[0] >= 0.0f && s[0] <= w && s[1] >= 0.0f && s[1] <= h))
        return 0;
    wq_clip_axis(s, e, 0, w);
    wq_clip_axis(s, e, 1, h);

    for (k = 0; k < 3; k++) {
        ray.from[k] = from[k];
        ray.delta[k] = e[k] - s[k];
        ray.mins[k] = from[k] + (ray.delta[k] < 0.0f ? ray.delta[k] : 0.0f);
        ray.maxs[k] = from[k] + (ray.delta[k] < 0.0f ? 0.0f : ray.delta[k]);
    }
    ray.len = sqrtf(ray.delta[0] * ray.delta[0] + ray.delta[1] * ray.delta[1] +
                    ray.delta[2] * ray.delta[2]);
    if (!(ray.len >= 1.0f && ray.len < 1.0e9f))
        return 0;                          /* PINNED: under one unit never hits */
    for (k = 0; k < 3; k++)
        ray.dir[k] = ray.delta[k] / ray.len;
    ray.best = ray.len;
    ray.mask = mask;
    ray.kind = PCQ_HIT_NONE;
    ray.entity = -1;
    ray.faceFlags = 0u;
    ray.epoch = wq_epoch(g);
    wq_ray_candidates(&ray, g, self);
    wq_ray_walk(&ray, g, s, e);
    if (ray.kind == PCQ_HIT_NONE)
        return 0;
    out->kind = ray.kind;
    out->entity = ray.entity;
    out->faceFlags = ray.faceFlags;
    for (k = 0; k < 3; k++)
        out->pos[k] = from[k] + ray.dir[k] * ray.best;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Hull overlap (checkPosition)                                        */
/* ------------------------------------------------------------------ */

/* Extent of the ellipsoid (r, r, h/2) along unit m: |(m.x*r, m.y*r, m.z*h/2)|. */
static double wq_support(const double m[3], double r, double half)
{
    double z = m[2];
    double xy2 = 1.0 - z * z;

    return (double)sqrtf((float)((xy2 > 0.0 ? xy2 : 0.0) * r * r + z * z * half * half));
}

/*
 * Static hull against one face — 0x466c00 (decomp 91756) with the planes of
 * 0x465080 and the closest feature of 0x465f40. `c` is the hull centre. First the centre must lie inside the face's prism grown by the hull
 * support (both sides of the plane, and every edge); then the hull must actually
 * reach the closest point of the face, where retail measures its reach along unit n
 * as r*(nx^2+ny^2) + h/2*nz^2.
 */
static int wq_hull_face(const MapFace *f, const double c[3], double r, double half)
{
    const double eps = -1.0e-6;
    double       n[3], m[3], v[3], dist, d, l;
    uint32_t     i;

    if ((f->flags & WQ_NOT_SOLID_FACE) != 0u || f->plane == NULL ||
        f->vertices == NULL || f->vertexCount < 3u)
        return 0;
    dist = wq_plane(f, n);
    d = wq_dot(n, c) - dist;
    l = wq_support(n, r, half);
    if (d - l > eps || -d - l > eps)
        return 0;
    for (i = 0; i < wq_corners(f); i++) {
        if (!wq_edge(f, i, n, m, v))
            continue;
        if (wq_dot(m, c) - wq_dot(m, v) - wq_support(m, r, half) > eps)
            return 0;
    }
    return WorldCollide_FaceTouches(f, c, r, half);
}

/* FUN_0045f6c0: two upright cylinders, with retail's slack. Centres within half a
 * unit of each other horizontally do NOT count, so stacked actors can part. */
static int wq_hull_actor(const float pos[3], float r, float h, const Entity *o)
{
    float q[3], dx, dy, d;

    Entity_GetOrigin(o, q);
    if (!(q[2] - 5.0f <= h + pos[2] && pos[2] - 0.5f <= wq_f(o, ENTITY_O_HEIGHT) + q[2]))
        return 0;
    dx = pos[0] - q[0];
    dy = pos[1] - q[1];
    d = sqrtf(dx * dx + dy * dy);
    return d + 1.0f < wq_f(o, ENTITY_O_RADIUS) + r && d > 0.5f;
}

/* The actors a mover can bump into (0x45fb00 / 0x45fec0): solid, gridded, not the
 * mover, its owner, its own offspring, or a sibling. */
static int wq_obstacle(const Entity *e, int slot, int mover, int owner)
{
    uint32_t fl = Entity_Flags(e);
    int      other;

    if (slot == mover || slot == owner ||
        (fl & (ENTITY_FLAG_IN_USE | WQ_F_SOLID)) != (ENTITY_FLAG_IN_USE | WQ_F_SOLID) ||
        (fl & (ENTITY_FLAG_POLYOBJ | WQ_F_NO_GRID)) != 0u)
        return 0;
    other = wq_i(e, ENTITY_O_SPAWNER);
    return other != mover && (other != owner || owner == -1);
}

int WorldQuery_Blocked(int index, const float pos[3])
{
    PhysGrids         *g = wq_grids();
    const Entity      *me, *e;
    const MapFace     *faces;
    WqRange            cells;
    float              r, h, lo[3], hi[3];
    double             c[3];
    uint32_t           fl, mask, epoch;
    int                slot, owner, row, col, k;

    me = (g_wq.pool != NULL) ? Entity_ConstAt(g_wq.pool, index) : NULL;
    if (g == NULL || me == NULL || pos == NULL)
        return 0;
    fl = Entity_Flags(me);
    if ((fl & WQ_F_NO_HULL_TEST) != 0u)
        return 0;
    mask = (fl & WQ_F_FACES_ONLY) != 0u
               ? PCQ_MASK_FACES
               : PCQ_MASK_FACES | PCQ_MASK_ACTORS | PCQ_MASK_POLYOBJS;
    r = wq_f(me, ENTITY_O_RADIUS);
    h = wq_f(me, ENTITY_O_HEIGHT);
    owner = wq_i(me, ENTITY_O_SPAWNER);
    faces = g_wq.map->faces;
    for (k = 0; k < 3; k++) {               /* 0x460c40: hull box + 1 unit (PD-WQ4) */
        lo[k] = pos[k] - (k < 2 ? r : 0.0f) - 1.0f;
        hi[k] = pos[k] + (k < 2 ? r : h) + 1.0f;
        c[k] = (double)pos[k];
    }
    c[2] += (double)h * 0.5;

    if ((mask & PCQ_MASK_POLYOBJS) != 0u) {
        /* Unlike the trace, 0x45fb00 does not ask whether the owner is solid. */
        for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
            WqBrush  b;
            uint32_t i;

            e = Entity_ConstAt(g_wq.pool, slot);
            if ((Entity_Flags(e) & (ENTITY_FLAG_IN_USE | ENTITY_FLAG_POLYOBJ)) !=
                    (ENTITY_FLAG_IN_USE | ENTITY_FLAG_POLYOBJ) ||
                !wq_brush(e, slot, &b) || !wq_box_overlap(lo, hi, b.mins, b.maxs, 0.0f))
                continue;
            for (i = 0; i < b.count; i++) {
                if (wq_hull_face(&b.faces[i], c, (double)r, (double)h * 0.5))
                    return 1;
            }
        }
    }
    (void)wq_range(&g->faces, pos[0] - r, pos[1] - r, pos[0] + r, pos[1] + r, &cells);
    if ((mask & PCQ_MASK_FACES) != 0u) {
        epoch = wq_epoch(g);
        for (row = cells.r0; row <= cells.r1; row++) {
            for (col = cells.c0; col <= cells.c1; col++) {
                uint32_t        n = 0, i;
                const uint32_t *list = Phys_CellEntries(
                    &g->faces, (uint32_t)row * g->faces.cols + (uint32_t)col, &n);

                for (i = 0; list != NULL && i < n; i++) {
                    uint32_t fi = list[i];

                    if (fi >= g_wq.worldFaces)
                        continue;
                    if (g->faceEpoch != NULL) {
                        if (g->faceEpoch[fi] == epoch)
                            continue;
                        g->faceEpoch[fi] = epoch;
                    }
                    if (wq_box_overlap(lo, hi, faces[fi].mins, faces[fi].maxs, 0.0f) &&
                        wq_hull_face(&faces[fi], c, (double)r, (double)h * 0.5))
                        return 1;
                }
            }
        }
    }
    if ((mask & PCQ_MASK_ACTORS) != 0u) {
        /* Retail widens the cell rectangle by one for actors, whose cell is only
         * their origin's. */
        cells.c0--;
        cells.r0--;
        cells.c1++;
        cells.r1++;
        for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
            float o[3];

            e = Entity_ConstAt(g_wq.pool, slot);
            if (!wq_obstacle(e, slot, index, owner))
                continue;
            Entity_GetOrigin(e, o);
            col = wq_cell(o[0] - g->faces.originX);
            row = wq_cell(o[1] - g->faces.originY);
            if (col < cells.c0 || col > cells.c1 || row < cells.r0 || row > cells.r1)
                continue;
            if (wq_hull_actor(pos, r, h, e))
                return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Hull sweep (clearLineOfMotion)                                      */
/* ------------------------------------------------------------------ */

typedef struct WqSweep {
    float  origin[3];          /* feet                                            */
    float  dir[3];             /* unit                                            */
    float  len;
    double r, half;
    int    ceilingsOnly;       /* the lift (0x45f130) tests only downward faces   */
    int    skipOk;             /* mover's +0x120 bit 24: 0x10000 faces are solid   */
    double best;
    int    hit, entity;
} WqSweep;

/* Swept hull against one face — 0x45ec80 / 0x45f130 around 0x4656d0: clip the path of
 * the hull centre against the face's prism grown by the hull support. `c` and `d` are
 * the centre and direction, `slot` the brush's owner or -1. Negative entry = overlapping now. */
static void wq_sweep_face(WqSweep *w, const MapFace *f, int slot,
                          const double c[3], const double d[3])
{
    double   n[3], m[3], v[3], dist, in = -1.0e30, out = w->best;
    uint32_t i;

    if ((f->flags & PHYS_FF_NOCLIP) != 0u ||
        ((f->flags & PHYS_FF_SKIP_UNLESS) != 0u && !w->skipOk) || f->plane == NULL ||
        f->vertices == NULL || f->vertexCount < 3u)
        return;
    dist = wq_plane(f, n);
    if (w->ceilingsOnly ? n[2] > -0.001
                        : (wq_dot(n, d) > 0.0 || wq_dot(n, c) - dist < -0.0001))
        return;
    for (i = 0; i < wq_corners(f) + 2u; i++) {
        double g, speed, t;

        if (i < 2u) {                       /* front, then back of the face plane */
            int k;

            for (k = 0; k < 3; k++)
                m[k] = (i == 0u) ? n[k] : -n[k];
            g = (i == 0u) ? wq_dot(n, c) - dist : dist - wq_dot(n, c);
        } else {
            if (!wq_edge(f, i - 2u, n, m, v))
                continue;
            g = wq_dot(m, c) - wq_dot(m, v);
        }
        g -= wq_support(m, w->r, w->half);
        speed = wq_dot(m, d);
        if (speed < 0.001 && speed > -0.001) {
            if (g > -0.001)
                return;
        } else {
            t = -(g / speed);
            if (speed < 0.0) {
                if (in < t)
                    in = t;
            } else {
                if (t < 0.001)
                    return;
                if (t < out)
                    out = t;
            }
        }
        if (out < in)
            return;
    }
    if (in < -w->best)
        return;
    w->best = in;
    w->hit = 1;
    w->entity = slot;
}

/* FUN_0045fec0: nearest of polyobjs, world faces and actors along the path. */
static void wq_sweep(WqSweep *w, PhysGrids *g, int mover, int owner, uint32_t mask)
{
    const MapFace *faces = g_wq.map->faces;
    double         c[3], d[3];
    float          lo[3], hi[3];
    WqRange        cells;
    uint32_t       epoch;
    int            slot, row, col, k;

    w->best = (double)w->len;
    w->hit = 0;
    w->entity = -1;
    for (k = 0; k < 3; k++) {
        float move = w->dir[k] * w->len;
        float pad = (k < 2) ? (float)w->r : 0.0f;

        d[k] = (double)w->dir[k];
        c[k] = (double)w->origin[k];
        lo[k] = w->origin[k] - pad - 1.0f + (move < 0.0f ? move : 0.0f);
        hi[k] = w->origin[k] + (k < 2 ? pad : (float)w->half * 2.0f) + 1.0f +
                (move < 0.0f ? 0.0f : move);
    }
    c[2] += w->half;
    (void)wq_range(&g->faces, lo[0] + 1.0f, lo[1] + 1.0f, hi[0] - 1.0f, hi[1] - 1.0f, &cells);
    if ((mask & PCQ_MASK_POLYOBJS) != 0u) {
        static int16_t met[ENTITY_MAX_SLOTS];
        int            n = 0;

        for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
            const Entity *e = Entity_ConstAt(g_wq.pool, slot);
            uint32_t      fl = Entity_Flags(e);
            WqBrush       b, o;

            if ((fl & (ENTITY_FLAG_IN_USE | ENTITY_FLAG_POLYOBJ)) !=
                    (ENTITY_FLAG_IN_USE | ENTITY_FLAG_POLYOBJ) ||
                (fl & WQ_F_NO_HULL_TEST) != 0u || !wq_brush(e, slot, &b) ||
                !wq_box_overlap(lo, hi, b.mins, b.maxs, 0.0f))
                continue;
            for (k = n++; k > 0 && wq_brush(Entity_ConstAt(g_wq.pool, met[k - 1]), 0, &o) &&
                          WorldCollide_BrushFirst(&g->polyobjs, g_wq.map, cells.c0, cells.r0,
                                                  b.index, o.index); k--)
                met[k] = met[k - 1];
            met[k] = (int16_t)slot;
        }
        for (k = 0; k < n; k++) {               /* of equal hits the last one counts */
            WqBrush  b;
            uint32_t i;

            if (wq_brush(Entity_ConstAt(g_wq.pool, met[k]), met[k], &b))
                for (i = 0; i < b.count; i++)
                    wq_sweep_face(w, &b.faces[i], met[k], c, d);
        }
    }
    if ((mask & PCQ_MASK_FACES) != 0u &&
        wq_range(&g->faces, lo[0], lo[1], hi[0], hi[1], &cells)) {
        epoch = wq_epoch(g);
        for (row = cells.r0; row <= cells.r1; row++) {
            for (col = cells.c0; col <= cells.c1; col++) {
                uint32_t        n = 0, i;
                const uint32_t *list = Phys_CellEntries(
                    &g->faces, (uint32_t)row * g->faces.cols + (uint32_t)col, &n);

                for (i = 0; list != NULL && i < n; i++) {
                    uint32_t fi = list[i];

                    if (fi >= g_wq.worldFaces)
                        continue;
                    if (g->faceEpoch != NULL) {
                        if (g->faceEpoch[fi] == epoch)
                            continue;
                        g->faceEpoch[fi] = epoch;
                    }
                    if (wq_box_overlap(lo, hi, faces[fi].mins, faces[fi].maxs, 0.0f))
                        wq_sweep_face(w, &faces[fi], -1, c, d);
                }
            }
        }
    }
    if ((mask & PCQ_MASK_ACTORS) != 0u) {
        /* 0x45f7b0: the centre of the hull against the other cylinder grown by it. Of equal
         * hits the first one counts. */
        int here = -1;

        for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
            const Entity *e = Entity_ConstAt(g_wq.pool, slot);
            float         base[3], from[3], t;

            if (!wq_obstacle(e, slot, mover, owner))
                continue;
            Entity_GetOrigin(e, base);
            base[2] -= (float)w->half;
            for (k = 0; k < 3; k++)
                from[k] = (float)c[k];
            if (wq_ray_cylinder(from, w->dir, base,
                                wq_f(e, ENTITY_O_RADIUS) + (float)w->r,
                                wq_f(e, ENTITY_O_HEIGHT) + (float)w->half * 2.0f, &t) &&
                ((double)t < w->best || ((double)t == w->best && here >= 0 &&
                                         wq_actor_key(slot) < wq_actor_key(here)))) {
                here = slot;
                w->best = (double)t;
                w->hit = 1;
                w->entity = slot;
            }
        }
    }
}

/*
 * clearLineOfMotion's question (0x46e9d0, decomp 97347): could `mover` slide its hull
 * straight from where it is to `target`'s position? It is one step of the mode-1
 * mover with gravity, stepping and sliding along walls masked off:
 *   - a higher target first raises the hull by the height difference, stopping one
 *     unit short of a ceiling; a lower one does not lower it before the sweep;
 *   - then the hull is swept horizontally, and the answer is whether that single
 *     sweep hit nothing, or hit `target` itself.
 */
int WorldQuery_ClearMotion(int mover, int target)
{
    PhysGrids    *g = wq_grids();
    const Entity *a, *b;
    WqSweep       w;
    float         to[3], d[3];
    uint32_t      fl, mask;
    int           owner, k;

    a = (g_wq.pool != NULL) ? Entity_ConstAt(g_wq.pool, mover) : NULL;
    b = (g_wq.pool != NULL) ? Entity_ConstAt(g_wq.pool, target) : NULL;
    if (g == NULL || a == NULL || b == NULL)
        return 1;
    fl = Entity_Flags(a);
    if ((fl & WQ_F_NO_HULL_TEST) != 0u)
        return 1;                               /* a no-clip mover hits nothing */
    mask = (fl & WQ_F_FACES_ONLY) != 0u
               ? PCQ_MASK_FACES
               : PCQ_MASK_FACES | PCQ_MASK_ACTORS | PCQ_MASK_POLYOBJS;
    owner = wq_i(a, ENTITY_O_SPAWNER);
    memset(&w, 0, sizeof w);
    Entity_GetOrigin(a, w.origin);
    Entity_GetOrigin(b, to);
    for (k = 0; k < 3; k++)
        d[k] = to[k] - w.origin[k];
    w.r = (double)wq_f(a, ENTITY_O_RADIUS);
    w.half = (double)wq_f(a, ENTITY_O_HEIGHT) * 0.5;
    w.skipOk = ((uint32_t)wq_i(a, ENTITY_O_PCSAV_FLAG) & PHYS_MOVER_FLAG_1000000) != 0u;
    if (d[2] > 0.001f && d[2] < 1.0e9f) {
        float lift = d[2];

        w.dir[2] = 1.0f;
        w.len = d[2] + 1.0f;
        w.ceilingsOnly = 1;
        wq_sweep(&w, g, mover, owner, mask & ~PCQ_MASK_ACTORS);
        if (w.hit && (float)w.best - 1.0f < lift)
            lift = (w.best > 1.0) ? (float)w.best - 1.0f : 0.0f;
        w.origin[2] += lift;
        w.dir[2] = 0.0f;
        w.ceilingsOnly = 0;
    }
    w.len = sqrtf(d[0] * d[0] + d[1] * d[1]);
    if (!(w.len >= 0.1f && w.len < 1.0e9f))     /* |move|^2 < 0.01: no sweep at all */
        return 1;
    w.dir[0] = d[0] / w.len;
    w.dir[1] = d[1] / w.len;
    wq_sweep(&w, g, mover, owner, mask);
    return !w.hit || w.entity == target;
}

/*
 * swingDirection (0x46c290, decomp 95467): does turning the polyobj by +10 degrees of
 * yaw carry its farthest corner away from `pos`? 1 when it does, else -1. The corner is
 * the vertex furthest from the pivot, first one wins (0x498e00 keeps it at +0xc0). Yaw
 * is the outermost factor of the pose, so the extra turn is one about the world z axis
 * through the entity's origin. The slack keeps "first one wins" for corners that only
 * the rounding of the posed vertices tells apart.
 */
int WorldQuery_SwingDirection(int door, const float pos[3])
{
    static const double k_cos10 = 0.98480775301220806, k_sin10 = 0.17364817766693033;
    const Entity     *e = (g_wq.pool != NULL) ? Entity_ConstAt(g_wq.pool, door) : NULL;
    WqBrush           b;
    float             o[3];
    double            tip[3] = { 0.0, 0.0, 0.0 }, far2 = -1.0, x, y, now, then;
    uint32_t          i, j;

    if (e == NULL || pos == NULL || g_wq.map == NULL ||
        !Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ) || !wq_brush(e, door, &b))
        return -1;
    Entity_GetOrigin(e, o);
    for (i = 0; i < b.count; i++) {
        const MapFace *f = &b.faces[i];

        for (j = 0; f->vertices != NULL && j < f->vertexCount; j++) {
            double v[3], l2;

            v[0] = (double)f->vertices[j]->x - (double)o[0];
            v[1] = (double)f->vertices[j]->y - (double)o[1];
            v[2] = (double)f->vertices[j]->z - (double)o[2];
            l2 = wq_dot(v, v);
            if (l2 > far2 * 1.00001) {
                far2 = l2;
                memcpy(tip, v, sizeof tip);
            }
        }
    }
    /* The z term is the same before and after. */
    x = tip[0] + (double)o[0] - (double)pos[0];
    y = tip[1] + (double)o[1] - (double)pos[1];
    now = x * x + y * y;
    x = k_cos10 * tip[0] - k_sin10 * tip[1] + (double)o[0] - (double)pos[0];
    y = k_sin10 * tip[0] + k_cos10 * tip[1] + (double)o[1] - (double)pos[1];
    then = x * x + y * y;
    return (then > now) ? 1 : -1;
}

/* ------------------------------------------------------------------ */
/* Actor gather                                                        */
/* ------------------------------------------------------------------ */

/* Ascending sort of distinct keys (Shell sort; n <= 512). */
static void wq_sort(uint64_t *a, int n)
{
    static const int gaps[] = { 132, 57, 23, 10, 4, 1 };
    size_t           s;
    int              i, j;

    for (s = 0; s < sizeof gaps / sizeof gaps[0]; s++) {
        int gap = gaps[s];

        for (i = gap; i < n; i++) {
            uint64_t v = a[i];

            for (j = i; j >= gap && a[j - gap] > v; j -= gap)
                a[j] = a[j - gap];
            a[j] = v;
        }
    }
}

static int wq_gather_now(void *user, int self, const float center[3], float radius,
                         uint32_t maskA, uint32_t maskB, int *outSlots, int cap)
{
    uint64_t   key[ENTITY_MAX_SLOTS];
    PhysGrids *g = wq_grids();
    WqRange    r;
    int        slot, n = 0, i;

    (void)user;
    if (g_wq.pool == NULL)
        return 0;
    if (g != NULL && !wq_range(&g->faces, center[0] - radius, center[1] - radius,
                               center[0] + radius, center[1] + radius, &r))
        return 0;
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        const Entity *e = Entity_ConstAt(g_wq.pool, slot);
        uint32_t      fl = Entity_Flags(e);

        if ((fl & ENTITY_FLAG_IN_USE) == 0u || (fl & WQ_F_NO_GRID) != 0u ||
            slot == self || (Entity_GetRaw(e, WQ_M(ENTITY_O_TYPEMASK_A)) & maskA) == 0u ||
            (Entity_GetRaw(e, WQ_M(ENTITY_O_TYPEMASK_B)) & maskB) == 0u)
            continue;
        if (g != NULL) {
            float o[3];
            int   c, w;

            Entity_GetOrigin(e, o);
            c = wq_cell(o[0] - g->faces.originX);
            w = wq_cell(o[1] - g->faces.originY);
            if (c < r.c0 || c > r.c1 || w < r.r0 || w > r.r1)
                continue;
        }
        /* by cell, then PD-WQ2; without a grid by slot alone, last first */
        key[n++] = g != NULL ? WorldCollide_ActorKey(&g->faces, e, slot)
                             : (uint64_t)(ENTITY_MAX_SLOTS - 1 - slot);
    }
    wq_sort(key, n);
    if (n > cap)
        n = cap;
    for (i = 0; i < n; i++)
        outSlots[i] = ENTITY_MAX_SLOTS - 1 - (int)(key[i] % (uint64_t)ENTITY_MAX_SLOTS);
    return n;
}

static int wq_gather(void *user, int self, const float center[3], float radius,
                     uint32_t maskA, uint32_t maskB, int *outSlots, int cap)
{
    int was = Prof_Enter(PROF_QUERY);
    int n = wq_gather_now(user, self, center, radius, maskA, maskB, outSlots, cap);

    Prof_Leave(was);
    return n;
}

/* ------------------------------------------------------------------ */
/* Provider                                                            */
/* ------------------------------------------------------------------ */

static int wq_trace_cb(void *user, const float from[3], const float to[3],
                       uint32_t mask, int self, PcodeQueryTrace *out)
{
    int was, r;

    (void)user;
    was = Prof_Enter(PROF_QUERY);
    r = WorldQuery_Trace(from, to, mask, self, out);
    Prof_Leave(was);
    return r;
}

static int wq_blocked_cb(void *user, int index, const float pos[3])
{
    int was, r;

    (void)user;
    was = Prof_Enter(PROF_QUERY);
    r = WorldQuery_Blocked(index, pos);
    Prof_Leave(was);
    return r;
}

/* The core table's count-only seam for findNonThinkingVisible (0x46b4d0). */
static int wq_visible_cb(void *user, int selfIndex, int maskA, int maskB, float minDist,
                         float maxDist, int maxCount, float hCone, float vCone,
                         float pitchRef)
{
    int slots[ENTITY_MAX_SLOTS];

    (void)user;
    if (g_wq.pool == NULL)
        return 0;
    return PcodePrimsQuery_FindNonThinking(Entity_VMSelf(g_wq.pool, 0), ENTITY_MAX_SLOTS,
                                      selfIndex, (uint32_t)maskA, (uint32_t)maskB,
                                      minDist, maxDist, maxCount, hCone, vCone,
                                      pitchRef, slots, ENTITY_MAX_SLOTS);
}

static int wq_motion_cb(void *user, int mover, int target)
{
    int was, r;

    (void)user;
    was = Prof_Enter(PROF_QUERY);
    r = WorldQuery_ClearMotion(mover, target);
    Prof_Leave(was);
    return r;
}

static int wq_swing_cb(void *user, int door, const float pos[3])
{
    (void)user;
    return WorldQuery_SwingDirection(door, pos);
}

static const PcodeQueryProvider k_provider = {
    NULL, wq_gather, wq_trace_cb, wq_blocked_cb, wq_motion_cb, wq_swing_cb
};

/*
 * How many leading faces are static world. Retail grids faces [0, DAT_006919a4),
 * the furthest end of any BSP node's two face runs (loader, decomp 124593-124652;
 * +0x08/+0x0a and +0x0c/+0x0e of the node); the rest belong to polyobjs. The port's
 * face grid holds every face, so the tracer needs the boundary. Without BSP nodes
 * the first polyobj's range is the boundary.
 */
static uint32_t wq_world_faces(const Map *map)
{
    uint32_t i, end = 0;

    for (i = 0; i < map->bspCount && map->bspNodes != NULL; i++) {
        const MapBspNode *b = &map->bspNodes[i];
        int               p = (int)b->countA + (int)b->countB;
        int               q = (int)b->countC + (int)b->countD;

        if (p > 0 && (uint32_t)p > end)
            end = (uint32_t)p;
        if (q > 0 && (uint32_t)q > end)
            end = (uint32_t)q;
    }
    if (end == 0u) {
        end = map->faceCount;
        for (i = 0; i < map->polyobjCount; i++) {
            if (map->polyobjs[i].faceCount > 0 && map->polyobjs[i].startFace >= 0 &&
                (uint32_t)map->polyobjs[i].startFace < end)
                end = (uint32_t)map->polyobjs[i].startFace;
        }
    }
    return end < map->faceCount ? end : map->faceCount;
}

int WorldQuery_Install(World *world, Map *map, EntityPool *pool)
{
    if (world == NULL || map == NULL || pool == NULL)
        return WORLD_ERR_ARG;
    memset(&g_wq, 0, sizeof g_wq);
    g_wq.world = world;
    g_wq.map = map;
    g_wq.pool = pool;
    g_wq.worldFaces = wq_world_faces(map);
    g_wq.edgeSign = wq_edge_sign(map);
    PcodePrimsQuery_SetProvider(&k_provider);
    PcodePrims_SetVisibleProvider(wq_visible_cb, NULL);
    return WORLD_OK;
}

void WorldQuery_Uninstall(void)
{
    PcodePrimsQuery_SetProvider(NULL);
    PcodePrims_SetVisibleProvider(NULL, NULL);
    memset(&g_wq, 0, sizeof g_wq);
}
