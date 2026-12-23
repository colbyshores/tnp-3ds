/*
 * physics.c — Take No Prisoners (Vampire engine) collision cell grids and the
 * swept-hull trace core. See physics.h for the evidence map and the PINNED /
 * PORT DECISION split; every offset and constant used here is documented there.
 *
 * This object is PAL-free and libc-light: it includes only physics.h (which
 * pulls <stddef.h>/<stdint.h>) and <math.h>, and uses just the whitelisted math
 * intrinsics (fabsf, sqrtf) plus the zone allocator (Zone_*) and the map record
 * layout (Map_*). It calls no Map_ function — it reads the loaded Map struct
 * directly — so it adds no link dependency beyond the zone. `make -C src/engine
 * boundary` therefore still sees only Zone_/sqrtf/fabsf in this object.
 *
 * Provenance: spec-derived (GPL v2 posture), see physics.h.
 */
#include "physics.h"

#include <math.h>

/* ------------------------------------------------------------------ */
/* Result text                                                         */
/* ------------------------------------------------------------------ */

const char *Phys_StatusText(phys_result r)
{
    switch (r) {
    case PHYS_OK:         return "ok";
    case PHYS_ERR_ARG:    return "bad argument";
    case PHYS_ERR_MEMORY: return "zone allocation refused";
    case PHYS_ERR_NOZONE: return "map carries no zone";
    case PHYS_ERR_DIMS:   return "derived cell grid is implausible";
    default:              return "unknown physics status";
    }
}

/* ------------------------------------------------------------------ */
/* Local helpers (no libc beyond the math intrinsics)                  */
/* ------------------------------------------------------------------ */

/* Scale-aware resting test: a hit at t~0 is a resting contact when the move is
 * parallel to or away from the surface. The tolerance scales with |delta| so a
 * very slow genuine approach is not silently skipped. */
static int phys_resting_hit(const float d[3], const float n[3])
{
    float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    float dot = d[0] * n[0] + d[1] * n[1] + d[2] * n[2];

    return dot >= -1.0e-5f * (dl + 1.0f);
}

static void phys_zero(void *p, size_t n)
{
    unsigned char *q = (unsigned char *) p;

    while (n-- != 0u) {
        *q++ = 0;
    }
}

/*
 * floor()/ceil() to long, matching map.c's floor_to_long/ceil_to_long exactly so
 * the physics grids tile identically to the map grids (map-geometry.md §5.2).
 */
static long phys_floor_long(double v)
{
    long n = (long) v;

    if ((double) n > v) {
        n -= 1L;
    }
    return n;
}

static long phys_ceil_long(double v)
{
    long n = (long) v;

    if ((double) n < v) {
        n += 1L;
    }
    return n;
}

static void phys_cell_span(float lo, float hi, float origin, long *outLo, long *outHi)
{
    double a = (double) (lo - origin) * (double) PHYS_CELL_SCALE;
    double b = (double) (hi - origin) * (double) PHYS_CELL_SCALE;
    long loIdx = phys_floor_long(a);
    long hiIdx = phys_ceil_long(b) - 1L;

    if (hiIdx < loIdx) {
        hiIdx = loIdx;
    }
    *outLo = loIdx;
    *outHi = hiIdx;
}

static int phys_cell_rect(float lo, float hi, uint32_t n, float origin,
                          uint32_t *outLo, uint32_t *outHi)
{
    long a;
    long b;

    if (n == 0u) {
        return 0;
    }
    phys_cell_span(lo, hi, origin, &a, &b);
    if (b < 0L || a >= (long) n) {
        return 0;
    }
    if (a < 0L) {
        a = 0L;
    }
    if (b >= (long) n) {
        b = (long) n - 1L;
    }
    if (b < a) {
        b = a;
    }
    *outLo = (uint32_t) a;
    *outHi = (uint32_t) b;
    return 1;
}

static float phys_length(const float v[3])
{
    return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

/* ------------------------------------------------------------------ */
/* Tuning parameters                                                   */
/* ------------------------------------------------------------------ */

void Phys_DefaultParams(PhysParams *out)
{
    if (out == NULL) {
        return;
    }
    out->ph_friction   = PHYS_PH_FRICTION_DEFAULT;
    out->ph_slopeslide = PHYS_PH_SLOPESLIDE_DEFAULT;
    out->frametime     = 1.0f / 60.0f;   /* PD-P11: no pinned default          */
    out->a_gravity     = PHYS_A_GRAVITY_DEFAULT;
    out->a_lowgravity  = PHYS_A_LOWGRAVITY_DEFAULT;
    out->a_friction    = PHYS_A_FRICTION_DEFAULT;
    out->a_momentummin = PHYS_A_MOMENTUMMIN_DEFAULT;
    out->lowGravity    = 0;
}

static PhysParams phys_params(const PhysParams *params)
{
    PhysParams p;

    if (params != NULL) {
        p = *params;
    } else {
        Phys_DefaultParams(&p);
    }
    return p;
}

/* ------------------------------------------------------------------ */
/* Grid queries                                                        */
/* ------------------------------------------------------------------ */

int Phys_CellIndex(const PhysGrid *grid, float x, float y)
{
    long ix;
    long iy;

    if (grid == NULL || grid->cols == 0u || grid->rows == 0u) {
        return -1;
    }
    ix = phys_floor_long((double) (x - grid->originX) * (double) PHYS_CELL_SCALE);
    iy = phys_floor_long((double) (y - grid->originY) * (double) PHYS_CELL_SCALE);
    if (ix < 0L || iy < 0L) {
        return -1;
    }
    if (ix >= (long) grid->cols || iy >= (long) grid->rows) {
        return -1;
    }
    return (int) (iy * (long) grid->cols + ix);
}

int Phys_CellRangeForAABB(const PhysGrid *grid, float minx, float miny,
                          float maxx, float maxy, PhysCellRange *out)
{
    if (grid == NULL || out == NULL) {
        return 0;
    }
    if (!phys_cell_rect(minx, maxx, grid->cols, grid->originX, &out->col0, &out->col1)) {
        return 0;
    }
    if (!phys_cell_rect(miny, maxy, grid->rows, grid->originY, &out->row0, &out->row1)) {
        return 0;
    }
    return 1;
}

const uint32_t *Phys_CellEntries(const PhysGrid *grid, uint32_t cell, uint32_t *outCount)
{
    if (outCount != NULL) {
        *outCount = 0u;
    }
    if (grid == NULL || grid->cells == NULL || cell >= grid->cols * grid->rows) {
        return NULL;
    }
    if (outCount != NULL) {
        *outCount = grid->counts[cell];
    }
    return grid->cells[cell];
}

/* ------------------------------------------------------------------ */
/* Grid construction                                                   */
/* ------------------------------------------------------------------ */

static int phys_grid_dims(const Map *map, uint32_t *outCols, uint32_t *outRows)
{
    double spanX = (double) map->worldMaxs[0] - (double) map->worldMins[0];
    double spanY = (double) map->worldMaxs[1] - (double) map->worldMins[1];
    long cols = phys_floor_long(spanX * (double) PHYS_CELL_SCALE) + 1L;
    long rows = phys_floor_long(spanY * (double) PHYS_CELL_SCALE) + 1L;

    if (cols < 1L) {
        cols = 1L;
    }
    if (rows < 1L) {
        rows = 1L;
    }
    if (cols > 8192L || rows > 8192L || cols * rows > (1L << 22)) {
        return 0;
    }
    *outCols = (uint32_t) cols;
    *outRows = (uint32_t) rows;
    return 1;
}

/*
 * The membership key for one item, mirroring the engine's three insert paths:
 * faces key on the face 2-D AABB (Grid_InsertFace), actors on the origin point
 * (Actor_GridLink), polyobjs on the face-derived AABB (Grid_InsertFace shape).
 */
#define PHYS_KIND_FACES    0
#define PHYS_KIND_ACTORS   1
#define PHYS_KIND_POLYOBJS 2

typedef struct PhysSpanCtx {
    const Map *map;
    int        kind;
} PhysSpanCtx;

static int phys_span_of(const PhysSpanCtx *c, const PhysGrid *g, uint32_t i,
                        PhysCellRange *out)
{
    if (c->kind == PHYS_KIND_FACES) {
        const MapFace *f = &c->map->faces[i];

        if (!phys_cell_rect(f->mins[0], f->maxs[0], g->cols, g->originX,
                            &out->col0, &out->col1)) {
            return 0;
        }
        if (!phys_cell_rect(f->mins[1], f->maxs[1], g->rows, g->originY,
                            &out->row0, &out->row1)) {
            return 0;
        }
        return 1;
    }
    if (c->kind == PHYS_KIND_ACTORS) {
        const MapWorldActor *a = &c->map->worldActors[i];
        int cell = Phys_CellIndex(g, a->origin[0], a->origin[1]);

        if (cell < 0) {
            return 0;
        }
        out->col0 = out->col1 = (uint32_t) (cell % (int) g->cols);
        out->row0 = out->row1 = (uint32_t) (cell / (int) g->cols);
        return 1;
    }
    /* polyobjs: face-derived AABB in the parallel derived arrays (PD-9). */
    if (c->map->polyobjMins == NULL || c->map->polyobjMaxs == NULL) {
        return 0;
    }
    if (!phys_cell_rect(c->map->polyobjMins[i * 3u], c->map->polyobjMaxs[i * 3u],
                        g->cols, g->originX, &out->col0, &out->col1)) {
        return 0;
    }
    if (!phys_cell_rect(c->map->polyobjMins[i * 3u + 1u], c->map->polyobjMaxs[i * 3u + 1u],
                        g->rows, g->originY, &out->row0, &out->row1)) {
        return 0;
    }
    return 1;
}

/*
 * Three-pass build (count / per-cell alloc / fill), the same shape as map.c's
 * build_index_grid. The per-cell arrays and the two per-cell tables are level
 * bytes (tag 5); the fill cursor is a transient released before returning.
 */
static phys_result phys_build_grid(Zone *zone, PhysGrid *g, const PhysSpanCtx *c,
                                   uint32_t count, const char *tag)
{
    uint32_t cells = g->cols * g->rows;
    uint32_t i;
    uint32_t *cursor;
    phys_result rc = PHYS_OK;

    g->totalEntries = 0u;
    if (count == 0u || cells == 0u) {
        g->counts = NULL;
        g->cells = NULL;
        return PHYS_OK;
    }
    g->counts = (uint32_t *) Zone_TagAlloc(zone, (size_t) cells * sizeof (uint32_t),
                                           ZONE_TAG_LEVEL, NULL, tag);
    g->cells = (uint32_t **) Zone_TagAlloc(zone, (size_t) cells * sizeof (uint32_t *),
                                           ZONE_TAG_LEVEL, NULL, tag);
    if (g->counts == NULL || g->cells == NULL) {
        return PHYS_ERR_MEMORY;
    }
    phys_zero(g->counts, (size_t) cells * sizeof (uint32_t));
    phys_zero(g->cells, (size_t) cells * sizeof (uint32_t *));

    /* pass 1 — membership counts */
    for (i = 0; i < count; i++) {
        PhysCellRange s;
        uint32_t y;

        if (!phys_span_of(c, g, i, &s)) {
            continue;
        }
        for (y = s.row0; y <= s.row1; y++) {
            uint32_t x;

            for (x = s.col0; x <= s.col1; x++) {
                g->counts[y * g->cols + x]++;
            }
        }
    }
    /* pass 2 — one array per non-empty cell */
    for (i = 0; i < cells; i++) {
        if (g->counts[i] == 0u) {
            g->cells[i] = NULL;
            continue;
        }
        g->cells[i] = (uint32_t *) Zone_TagAlloc(zone,
                                                 (size_t) g->counts[i] * sizeof (uint32_t),
                                                 ZONE_TAG_LEVEL, NULL, tag);
        if (g->cells[i] == NULL) {
            return PHYS_ERR_MEMORY;
        }
    }
    /* pass 3 — fill through a transient cursor */
    cursor = (uint32_t *) Zone_TagAlloc(zone, (size_t) cells * sizeof (uint32_t),
                                        ZONE_TAG_LEVEL, NULL, tag);
    if (cursor == NULL) {
        return PHYS_ERR_MEMORY;
    }
    phys_zero(cursor, (size_t) cells * sizeof (uint32_t));
    for (i = 0; i < count; i++) {
        PhysCellRange s;
        uint32_t y;

        if (!phys_span_of(c, g, i, &s)) {
            continue;
        }
        for (y = s.row0; y <= s.row1; y++) {
            uint32_t x;

            for (x = s.col0; x <= s.col1; x++) {
                uint32_t cell = y * g->cols + x;

                g->cells[cell][cursor[cell]++] = i;
                g->totalEntries++;
            }
        }
    }
    Zone_Free(zone, cursor);
    return rc;
}

phys_result Phys_BuildGrids(const Map *map, PhysGrids *out)
{
    Zone *zone;
    uint32_t cols = 1u;
    uint32_t rows = 1u;
    PhysSpanCtx ctx;
    phys_result rc;

    if (map == NULL || out == NULL) {
        return PHYS_ERR_ARG;
    }
    phys_zero(out, sizeof *out);
    zone = map->zone;
    if (zone == NULL) {
        return PHYS_ERR_NOZONE;
    }
    if (!phys_grid_dims(map, &cols, &rows)) {
        return PHYS_ERR_DIMS;
    }

    out->zone = zone;
    ctx.map = map;

    /* faces grid */
    ctx.kind = PHYS_KIND_FACES;
    out->faces.cols = cols;
    out->faces.rows = rows;
    out->faces.originX = map->worldMins[0];
    out->faces.originY = map->worldMins[1];
    rc = phys_build_grid(zone, &out->faces, &ctx, map->faceCount, "ph_facegrid");
    if (rc != PHYS_OK) {
        return rc;
    }

    /* actor grid */
    ctx.kind = PHYS_KIND_ACTORS;
    out->actors.cols = cols;
    out->actors.rows = rows;
    out->actors.originX = map->worldMins[0];
    out->actors.originY = map->worldMins[1];
    rc = phys_build_grid(zone, &out->actors, &ctx, map->worldActorCount, "ph_actorgrid");
    if (rc != PHYS_OK) {
        return rc;
    }

    /* polyobj grid */
    ctx.kind = PHYS_KIND_POLYOBJS;
    out->polyobjs.cols = cols;
    out->polyobjs.rows = rows;
    out->polyobjs.originX = map->worldMins[0];
    out->polyobjs.originY = map->worldMins[1];
    rc = phys_build_grid(zone, &out->polyobjs, &ctx, map->polyobjCount, "ph_polygrid");
    if (rc != PHYS_OK) {
        return rc;
    }

    /* per-face epoch stamps for the trace dedup (PD-P4) */
    if (map->faceCount != 0u) {
        out->faceEpoch = (uint32_t *) Zone_TagAlloc(zone,
                                                    (size_t) map->faceCount * sizeof (uint32_t),
                                                    ZONE_TAG_LEVEL, NULL, "ph_faceepoch");
        if (out->faceEpoch == NULL) {
            return PHYS_ERR_MEMORY;
        }
        phys_zero(out->faceEpoch, (size_t) map->faceCount * sizeof (uint32_t));
    }
    /* per-polyobj epoch stamps: the combined sweep clips a brush's own faces, and
     * the same brush can be reached from both the polyobj grid and an actor, so
     * polyobjs need their own stamp array (the engine stamps the polyobj, note
     * §5.2). */
    if (map->polyobjCount != 0u) {
        out->polyobjEpoch = (uint32_t *) Zone_TagAlloc(zone,
                                                       (size_t) map->polyobjCount * sizeof (uint32_t),
                                                       ZONE_TAG_LEVEL, NULL, "ph_polyepoch");
        if (out->polyobjEpoch == NULL) {
            return PHYS_ERR_MEMORY;
        }
        phys_zero(out->polyobjEpoch, (size_t) map->polyobjCount * sizeof (uint32_t));
    }
    out->epoch = 0u;
    out->built = 1;
    return PHYS_OK;
}

void Phys_FreeGrids(PhysGrids *grids)
{
    if (grids != NULL) {
        /* The bytes live in the zone (tag 5) and are reclaimed with the level;
         * reset the view only (PD-P3). */
        phys_zero(grids, sizeof *grids);
    }
}

/* ------------------------------------------------------------------ */
/* Swept AABB                                                          */
/* ------------------------------------------------------------------ */

/*
 * The mover hull is the AABB of the cylinder (PD-P1): centre (ox, oy, oz + h/2),
 * half-extents (r, r, h/2). Fills block->sweptMins/sweptMaxs with the union of
 * the start and end hull boxes (PH_CellBoxFromBlock 0x460c40, §5.1).
 */
phys_result Phys_CellBoxFromBlock(PhysMoveBlock *block)
{
    float ox;
    float oy;
    float oz;
    float r;
    float h;
    float sminx, sminy, sminz;
    float smaxx, smaxy, smaxz;
    float emin, emax;

    if (block == NULL) {
        return PHYS_ERR_ARG;
    }
    ox = block->origin[0];
    oy = block->origin[1];
    oz = block->origin[2];
    r = block->radius;
    h = block->height;

    sminx = ox - r;
    sminy = oy - r;
    sminz = oz;
    smaxx = ox + r;
    smaxy = oy + r;
    smaxz = oz + h;

    /* End hull must be expanded by the radius on X/Y (Z uses base..base+h).
     * Omitting +/-r missed end-of-move contacts (physics-trace-audit). */
    emin = ox + block->delta[0] - r;
    emax = ox + block->delta[0] + r;
    if (emin < sminx) { sminx = emin; }
    if (emax > smaxx) { smaxx = emax; }
    emin = oy + block->delta[1] - r;
    emax = oy + block->delta[1] + r;
    if (emin < sminy) { sminy = emin; }
    if (emax > smaxy) { smaxy = emax; }
    emin = oz + block->delta[2];
    emax = emin + h;
    if (emin < sminz) { sminz = emin; }
    if (emax > smaxz) { smaxz = emax; }

    block->sweptMins[0] = sminx;
    block->sweptMins[1] = sminy;
    block->sweptMins[2] = sminz;
    block->sweptMaxs[0] = smaxx;
    block->sweptMaxs[1] = smaxy;
    block->sweptMaxs[2] = smaxz;
    return PHYS_OK;
}

/* ------------------------------------------------------------------ */
/* Swept-AABB vs convex-face clip                                      */
/* ------------------------------------------------------------------ */

/*
 * Effective plane of a face: the stored plane normal/distance, negated when
 * MAP_FF_DISAGREE is set (the same bit map.c's Map_FacePlaneZ and the engine's
 * PH_PushFace use to flip the plane). Convention (PORT DECISION PD-P6): the
 * plane is `normal . x = dist`, the normal points OUT of the solid, and the solid
 * occupies the half-space `normal . x <= dist`. The synthetic test sets `dist`
 * to match; the real-map test does not depend on the sign (see the test notes).
 */
static void phys_face_plane(const MapFace *face, float n[3], float *dist)
{
    const MapPlane *p = face->plane;
    int flip = (face->flags & PHYS_FF_DISAGREE) ? 1 : 0;

    n[0] = flip ? -p->normal[0] : p->normal[0];
    n[1] = flip ? -p->normal[1] : p->normal[1];
    n[2] = flip ? -p->normal[2] : p->normal[2];
    *dist = flip ? -p->dist : p->dist;
}

/*
 * Hull support in direction n (PD-P1). The retail trace inflates every face and
 * edge plane by the hull's extent along that plane's normal, and the extent it
 * uses is the length of the componentwise product of the normal with the hull
 * semi-axes: sqrt((n.x*r)^2 + (n.y*r)^2 + (n.z*h/2)^2). That is the support of
 * the ellipsoid with semi-axes (r, r, h/2) — a circular horizontal cross-section
 * (radius r in any horizontal direction), not the AABB corner r*|n.x| + r*|n.y|
 * that over-inflates diagonal normals. Pinned by PH_FaceTraceSetup (FUN_00465080)
 * at 0x465080: local_c/local_8/local_4 = (n.x*r, n.y*r, n.z*h*0.5) then
 * FUN_0043e6e0 = sqrt(sum of squares), applied to the face plane and, in the
 * loop at 0x465080, to every edge plane. The same routine is called by both the
 * point-hull and moved-hull traces (0x466cd0 line 91802), so it is the live
 * support for the swept hull.
 */
static float phys_support(const float n[3], const float e[3])
{
    float sx = e[0] * n[0];
    float sy = e[1] * n[1];
    float sz = e[2] * n[2];

    return sqrtf(sx * sx + sy * sy + sz * sz);
}

/*
 * The mover hull box (PD-P1): the AABB of the cylinder, centre (ox, oy, oz + h/2),
 * half-extents (r, r, h/2). Shared by the trace and the movement sweeps so both
 * agree on what the mover is.
 */
static void phys_hull_box(const PhysMoveBlock *block, float c[3], float e[3])
{
    c[0] = block->origin[0];
    c[1] = block->origin[1];
    c[2] = block->origin[2] + 0.5f * block->height;
    e[0] = block->radius;
    e[1] = block->radius;
    e[2] = 0.5f * block->height;
}

/*
 * Face gates shared by every sweep stage (physics-collision.md §6.2): flag
 * 0x800 is non-solid, flag 0x10000 is solid only for movers carrying entity flag
 * 0x1000000. The facing test lives in phys_clip_face's plane-approach entry.
 */
static int phys_face_solid(const MapFace *face, uint32_t moverFlags0)
{
    if ((face->flags & PHYS_FF_NOCLIP) != 0u) {
        return 0;
    }
    if ((face->flags & PHYS_FF_SKIP_UNLESS) != 0u
        && (moverFlags0 & PHYS_MOVER_FLAG_1000000) == 0u) {
        return 0;
    }
    return 1;
}

/*
 * Earliest time the swept box (centre c, half-extents e, velocity d) enters the
 * half-space {x : n . x <= dplane}. Returns 0 when already overlapping, -1 when
 * it never enters. The scaling of (n, dplane) cancels in the ratio, so the plane
 * need not be normalised.
 */
static float phys_swept_entry(const float c[3], const float e[3], const float d[3],
                              const float n[3], float dplane)
{
    float r = phys_support(n, e);
    float g0 = n[0] * c[0] + n[1] * c[1] + n[2] * c[2] - dplane - r;
    float denom = n[0] * d[0] + n[1] * d[1] + n[2] * d[2];

    if (g0 < 0.0f) {
        return 0.0f;               /* already overlapping */
    }
    if (denom >= 0.0f) {
        return -1.0f;              /* touching/parallel/away: not entering */
    }
    if (g0 == 0.0f) {
        return 0.0f;               /* on the plane and moving into it */
    }
    return g0 / (-denom);
}

/*
 * Clip the swept box against one face's convex prism (face plane + inward edge
 * planes). On a hit returns 1 and writes the hit time (in [0,1]) to *out_t; the
 * hit is the FACE plane specifically, not an edge. The edge planes are the
 * engine's PH_BuildFaceEdgePlanes construction (normalize(edge x faceNormal),
 * §6.3) oriented outward by the centroid test; the normalisation is omitted
 * because the entry-time ratio is scale-invariant.
 */
static int phys_clip_face(const MapFace *face, const float c[3], const float e[3],
                          const float d[3], float *out_t)
{
    float n[3];
    float dplane;
    float tf;
    uint32_t nv;
    float cx = 0.0f;
    float cy = 0.0f;
    float cz = 0.0f;
    uint32_t i;

    if (face->plane == NULL || face->vertexCount < 3u || face->vertices == NULL) {
        return 0;
    }
    phys_face_plane(face, n, &dplane);

    tf = phys_swept_entry(c, e, d, n, dplane);
    if (tf < 0.0f || tf > 1.0f) {
        return 0;
    }

    nv = face->vertexCount;
    for (i = 0; i < nv; i++) {
        cx += face->vertices[i]->x;
        cy += face->vertices[i]->y;
        cz += face->vertices[i]->z;
    }
    cx /= (float) nv;
    cy /= (float) nv;
    cz /= (float) nv;

    for (i = 0; i < nv; i++) {
        const MapVertex *v0 = face->vertices[i];
        const MapVertex *v1 = face->vertices[(i + 1u) % nv];
        float ev[3];
        float m[3];
        float dedge;
        float te;
        float dotc;

        ev[0] = v1->x - v0->x;
        ev[1] = v1->y - v0->y;
        ev[2] = v1->z - v0->z;
        /* m = n x ev (perpendicular to the face plane, in-plane edge normal) */
        m[0] = n[1] * ev[2] - n[2] * ev[1];
        m[1] = n[2] * ev[0] - n[0] * ev[2];
        m[2] = n[0] * ev[1] - n[1] * ev[0];
        if (fabsf(m[0]) < 1e-12f && fabsf(m[1]) < 1e-12f && fabsf(m[2]) < 1e-12f) {
            continue; /* degenerate edge: no footprint constraint */
        }
        /* orient outward (away from the centroid) so inside is m . x <= m . v0 */
        dotc = m[0] * (cx - v0->x) + m[1] * (cy - v0->y) + m[2] * (cz - v0->z);
        if (dotc > 0.0f) {
            m[0] = -m[0];
            m[1] = -m[1];
            m[2] = -m[2];
        }
        dedge = m[0] * v0->x + m[1] * v0->y + m[2] * v0->z;
        te = phys_swept_entry(c, e, d, m, dedge);
        if (te < 0.0f || te > tf) {
            return 0; /* never inside the footprint, or crossed the plane beside it */
        }
    }
    *out_t = tf;
    return 1;
}

static void phys_clear_trace(PhysTrace *t)
{
    phys_zero(t, sizeof *t);
    t->type = PHYS_HIT_NONE;
}

/*
 * Bump the per-query epoch (the original's DAT_006cea60, physics-collision.md
 * §5.2) and clear the stamp arrays on wrap: a wrap would make every candidate
 * look already-seen, the hazard §11.4 names.
 */
static uint32_t phys_next_epoch(PhysGrids *grids, const Map *map)
{
    uint32_t epoch = grids->epoch + 1u;

    if (epoch == 0u) {
        if (grids->faceEpoch != NULL) {
            phys_zero(grids->faceEpoch, (size_t) map->faceCount * sizeof (uint32_t));
        }
        if (grids->polyobjEpoch != NULL) {
            phys_zero(grids->polyobjEpoch, (size_t) map->polyobjCount * sizeof (uint32_t));
        }
        epoch = 1u;
    }
    grids->epoch = epoch;
    return epoch;
}

float Phys_TraceHull(const Map *map, PhysGrids *grids, PhysMoveBlock *block)
{
    PhysTrace *slot;
    float c[3];
    float e[3];
    float d[3];
    float dlen;
    PhysCellRange range;
    uint32_t row;
    uint32_t col;
    const MapFace *bestFace;
    float bestT;
    float bestN[3];
    float bestD;
    uint32_t epoch;

    if (map == NULL || grids == NULL || block == NULL || !grids->built) {
        return 1.0f;
    }
    slot = &block->traceA;
    phys_clear_trace(slot);

    if ((block->sweepMask & PHYS_MASK_FACES) == 0u) {
        return 1.0f;
    }
    d[0] = block->delta[0];
    d[1] = block->delta[1];
    d[2] = block->delta[2];
    dlen = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(dlen > 0.0f)) {
        return 1.0f; /* zero-length delta: no sweep */
    }

    /* mover hull box (PD-P1) */
    phys_hull_box(block, c, e);

    /* swept AABB for the 2-D grid query */
    (void) Phys_CellBoxFromBlock(block);

    if (!Phys_CellRangeForAABB(&grids->faces, block->sweptMins[0], block->sweptMins[1],
                               block->sweptMaxs[0], block->sweptMaxs[1], &range)) {
        return 1.0f;
    }

    /* bump the epoch (guard the wrap: a wrap would make every face look seen) */
    epoch = phys_next_epoch(grids, map);

    bestFace = NULL;
    bestT = 2.0f;
    bestN[0] = bestN[1] = bestN[2] = 0.0f;
    bestD = 0.0f;

    for (row = range.row0; row <= range.row1; row++) {
        for (col = range.col0; col <= range.col1; col++) {
            uint32_t cell = row * grids->faces.cols + col;
            uint32_t count = 0u;
            const uint32_t *entries = Phys_CellEntries(&grids->faces, cell, &count);
            uint32_t k;

            for (k = 0; k < count; k++) {
                uint32_t fi = entries[k];
                const MapFace *face;
                float t;

                if (grids->faceEpoch != NULL) {
                    if (grids->faceEpoch[fi] == epoch) {
                        continue;
                    }
                    grids->faceEpoch[fi] = epoch;
                }
                face = &map->faces[fi];
                if (!phys_face_solid(face, block->flags0)) {
                    continue;
                }
                if (phys_clip_face(face, c, e, d, &t)) {
                    /* A coplanar resting contact at t=0 (the mover is standing
                     * on this face) must not block a move parallel to it. Only
                     * a hit the mover is actually moving into counts. */
                    if (t <= PHYS_REST_T) {
                        float fn[3], fd;
                        phys_face_plane(face, fn, &fd);
                        if (phys_resting_hit(d, fn))
                            continue;
                    }
                    if (t < bestT) {
                        bestT = t;
                        bestFace = face;
                        phys_face_plane(face, bestN, &bestD);
                    }
                }
            }
        }
    }

    if (bestFace == NULL) {
        return 1.0f;
    }

    slot->hit = 1u;
    slot->type = PHYS_HIT_FACE;
    slot->distance = bestT * dlen;   /* hit DISTANCE along the move (audit #41/#53) */
    slot->face = bestFace;
    slot->normal[0] = bestN[0];
    slot->normal[1] = bestN[1];
    slot->normal[2] = bestN[2];
    slot->planeDist = bestD;
    slot->owner = NULL;
    return bestT;
}

/* ------------------------------------------------------------------ */
/* Mover sweep over all three grids (PH_SweepActorsAndPolyobjs role)   */
/* ------------------------------------------------------------------ */

/* Nearest-hit accumulator: the mover sweep keeps the nearest candidate across
 * all three grids (physics-collision.md §5.2: "collects all hits and keeps the
 * nearest"), unlike PH_TraceAny's early-out. */
typedef struct PhysBestHit {
    float          t;          /* parametric fraction in [0,1]                  */
    const MapFace *face;
    float          normal[3];
    float          planeDist;
    uint8_t        type;
    void          *owner;
} PhysBestHit;

static void phys_best_init(PhysBestHit *best)
{
    best->t = 2.0f;
    best->face = NULL;
    best->normal[0] = 0.0f;
    best->normal[1] = 0.0f;
    best->normal[2] = 0.0f;
    best->planeDist = 0.0f;
    best->type = PHYS_HIT_NONE;
    best->owner = NULL;
}

static void phys_best_record(PhysBestHit *best, float t, const MapFace *face,
                             uint8_t type, void *owner)
{
    if (face == NULL || !(t < best->t)) {
        return;   /* strict `<`: ties keep the earlier candidate (audit §8 item 4) */
    }
    best->t = t;
    best->face = face;
    best->type = type;
    best->owner = owner;
    phys_face_plane(face, best->normal, &best->planeDist);
}

/*
 * Clip a contiguous face range — a polyobj's brush, MapPolyobj.startFace ..
 * +faceCount (map.h: membership is the range, not the FF_POLYOBJ bit) — against
 * the swept hull. The range is bounds-checked because the loader only validates
 * it against the face count at load time.
 */
static void phys_sweep_face_range(const Map *map, uint32_t first, uint32_t count,
                                  const float c[3], const float e[3], const float d[3],
                                  uint32_t moverFlags0, uint8_t type, void *owner,
                                  PhysBestHit *best)
{
    uint32_t i;

    for (i = 0; i < count; i++) {
        uint32_t fi = first + i;
        const MapFace *face;
        float t;

        if (fi >= map->faceCount) {
            break;
        }
        face = &map->faces[fi];
        if (!phys_face_solid(face, moverFlags0)) {
            continue;
        }
        if (phys_clip_face(face, c, e, d, &t)) {
            if (t <= PHYS_REST_T) {
                float fn[3], fd;
                phys_face_plane(face, fn, &fd);
                if (phys_resting_hit(d, fn))
                    continue;      /* resting contact, not a blocker */
            }
            phys_best_record(best, t, face, type, owner);
        }
    }
}

/*
 * Sweep one polyobj's brush. `stamp` may be NULL when the epoch array is absent.
 * `type` distinguishes an actor's brush (PHYS_HIT_ACTOR) from a plain polyobj
 * (PHYS_HIT_FACE); the owner names the brush either way (PD-P12).
 */
static void phys_sweep_polyobj(const Map *map, PhysGrids *grids, uint32_t pi,
                               uint32_t epoch, const float c[3], const float e[3],
                               const float d[3], uint32_t moverFlags0, uint8_t type,
                               PhysBestHit *best)
{
    const MapPolyobj *poly;
    uint32_t *stamp;

    if (pi >= map->polyobjCount) {
        return;
    }
    /* per-candidate dedup: the original stamps the polyobj (note §5.2), so a brush
     * reached twice in one query — from the polyobj grid and from an actor — is
     * clipped once. */
    stamp = grids->polyobjEpoch;
    if (stamp != NULL) {
        if (stamp[pi] == epoch) {
            return;
        }
        stamp[pi] = epoch;
    }
    poly = &map->polyobjs[pi];
    if (poly->startFace < 0 || poly->faceCount <= 0) {
        return;
    }
    phys_sweep_face_range(map, (uint32_t) poly->startFace, (uint32_t) poly->faceCount,
                          c, e, d, moverFlags0, type, (void *) poly, best);
}

float Phys_SweepActorsAndPolyobjs(const Map *map, PhysGrids *grids, PhysMoveBlock *block)
{
    PhysTrace *slot;
    PhysBestHit best;
    float c[3];
    float e[3];
    float d[3];
    float dlen;
    uint32_t mask;
    uint32_t epoch;

    if (map == NULL || grids == NULL || block == NULL || !grids->built) {
        return 1.0f;
    }
    slot = &block->traceA;
    phys_clear_trace(slot);

    d[0] = block->delta[0];
    d[1] = block->delta[1];
    d[2] = block->delta[2];
    dlen = phys_length(d);
    if (!(dlen > 0.0f)) {
        return 1.0f;
    }
    mask = block->sweepMask;
    phys_hull_box(block, c, e);
    (void) Phys_CellBoxFromBlock(block);
    epoch = phys_next_epoch(grids, map);
    phys_best_init(&best);

    /* stage 1 — polyobjs (mask 0x4), then faces (0x1), then actors (0x2): the
     * order physics-collision.md §5.2 records for 0x45fec0. */
    if ((mask & PHYS_MASK_POLYOBJS) != 0u) {
        PhysCellRange range;

        if (Phys_CellRangeForAABB(&grids->polyobjs, block->sweptMins[0], block->sweptMins[1],
                                  block->sweptMaxs[0], block->sweptMaxs[1], &range)) {
            uint32_t row;
            uint32_t col;

            for (row = range.row0; row <= range.row1; row++) {
                for (col = range.col0; col <= range.col1; col++) {
                    uint32_t count = 0u;
                    const uint32_t *entries = Phys_CellEntries(&grids->polyobjs,
                                                               row * grids->polyobjs.cols + col,
                                                               &count);
                    uint32_t k;

                    for (k = 0; k < count; k++) {
                        phys_sweep_polyobj(map, grids, entries[k], epoch, c, e, d,
                                           block->flags0, (uint8_t) PHYS_HIT_FACE, &best);
                    }
                }
            }
        }
    }

    /* stage 2 — world faces (mask 0x1), deduped per face (PD-P4) */
    if ((mask & PHYS_MASK_FACES) != 0u) {
        PhysCellRange range;

        if (Phys_CellRangeForAABB(&grids->faces, block->sweptMins[0], block->sweptMins[1],
                                  block->sweptMaxs[0], block->sweptMaxs[1], &range)) {
            uint32_t row;
            uint32_t col;

            for (row = range.row0; row <= range.row1; row++) {
                for (col = range.col0; col <= range.col1; col++) {
                    uint32_t count = 0u;
                    const uint32_t *entries = Phys_CellEntries(&grids->faces,
                                                               row * grids->faces.cols + col,
                                                               &count);
                    uint32_t k;

                    for (k = 0; k < count; k++) {
                        uint32_t fi = entries[k];
                        const MapFace *face;
                        float t;

                        if (fi >= map->faceCount) {
                            continue;
                        }
                        if (grids->faceEpoch != NULL) {
                            if (grids->faceEpoch[fi] == epoch) {
                                continue;
                            }
                            grids->faceEpoch[fi] = epoch;
                        }
                        face = &map->faces[fi];
                        if (!phys_face_solid(face, block->flags0)) {
                            continue;
                        }
                        if (phys_clip_face(face, c, e, d, &t)) {
                            if (t <= PHYS_REST_T) {
                                float fn[3], fd;
                                phys_face_plane(face, fn, &fd);
                                if (phys_resting_hit(d, fn))
                                    continue;      /* resting contact */
                            }
                            phys_best_record(&best, t, face, (uint8_t) PHYS_HIT_FACE, NULL);
                        }
                    }
                }
            }
        }
    }

    /* stage 3 — actors (mask 0x2). A world actor is a polyobj index plus an
     * origin (map.h MapWorldActor); a negative index is a spawn point, not a
     * brush, and is skipped. The actor is swept as the faces it owns, which is the
     * shape of the original's actor branch (audit #79). */
    if ((mask & PHYS_MASK_ACTORS) != 0u) {
        PhysCellRange range;

        if (Phys_CellRangeForAABB(&grids->actors, block->sweptMins[0], block->sweptMins[1],
                                  block->sweptMaxs[0], block->sweptMaxs[1], &range)) {
            uint32_t row;
            uint32_t col;

            for (row = range.row0; row <= range.row1; row++) {
                for (col = range.col0; col <= range.col1; col++) {
                    uint32_t count = 0u;
                    const uint32_t *entries = Phys_CellEntries(&grids->actors,
                                                               row * grids->actors.cols + col,
                                                               &count);
                    uint32_t k;

                    for (k = 0; k < count; k++) {
                        uint32_t ai = entries[k];
                        int32_t polyIndex;

                        if (ai >= map->worldActorCount) {
                            continue;
                        }
                        polyIndex = map->worldActors[ai].polyIndex;
                        if (polyIndex < 0 || (uint32_t) polyIndex >= map->polyobjCount) {
                            continue;
                        }
                        phys_sweep_polyobj(map, grids, (uint32_t) polyIndex, epoch, c, e, d,
                                           block->flags0, (uint8_t) PHYS_HIT_ACTOR, &best);
                    }
                }
            }
        }
    }

    if (best.face == NULL) {
        return 1.0f;
    }
    slot->hit = 1u;
    slot->type = best.type;
    slot->distance = best.t * dlen;   /* hit DISTANCE along the move (audit #41/#53) */
    slot->face = best.face;
    slot->normal[0] = best.normal[0];
    slot->normal[1] = best.normal[1];
    slot->normal[2] = best.normal[2];
    slot->planeDist = best.planeDist;
    slot->owner = best.owner;
    return best.t;
}

/* ------------------------------------------------------------------ */
/* Slide loop (PH_SlideMove 0x460eb0, corrected arithmetic)            */
/* ------------------------------------------------------------------ */

int Phys_SlideMove(const Map *map, PhysGrids *grids, PhysMoveBlock *block,
                   const PhysParams *params)
{
    PhysParams p = phys_params(params);
    int hits = 0;
    int iter;

    if (map == NULL || grids == NULL || block == NULL) {
        return PHYS_ERR_ARG;
    }
    for (iter = 0; iter < PHYS_SLIDE_MAX_ITER; iter++) {
        float dl = phys_length(block->delta);
        float f;
        float n[3];
        float dir[3];
        float dirlen;
        float along;
        float s;
        int k;

        /* |delta|^2 < 0.01: zero the slide slot, clear the hit, stop (note §5.3) */
        if (!(dl * dl >= PHYS_MIN_DELTA_SQ)) {
            block->slideDelta[0] = 0.0f;
            block->slideDelta[1] = 0.0f;
            block->slideDelta[2] = 0.0f;
            block->traceA.hit = 0u;
            block->traceA.type = PHYS_HIT_NONE;
            return hits;
        }
        (void) Phys_CellBoxFromBlock(block);
        (void) Phys_SweepActorsAndPolyobjs(map, grids, block);

        if (block->traceA.hit == 0u) {
            /* free move: apply it with the 1% anti-jitter shrink (note §5.3) */
            for (k = 0; k < 3; k++) {
                block->origin[k] += block->delta[k] * PHYS_SHRINK_FREE;
            }
            return hits;
        }
        hits++;
        /* PD-P9: the original pushes the hit face, sends the step event and queues
         * a PHC_* record unless mask bit 0x800 suppresses messages. The event
         * pipeline is not in this lane; the hit is recorded in traceA, and hits
         * block identically either way (note §3). */

        /* +0x80 / traceA.distance is the hit DISTANCE, not a remaining fraction
         * (audit #41/#53), so f is the parametric hit fraction. */
        if (block->traceA.distance < 0.0f) {
            block->slideDelta[0] = 0.0f;
            block->slideDelta[1] = 0.0f;
            block->slideDelta[2] = 0.0f;
            return hits;
        }
        f = block->traceA.distance / dl;

        /* advance to just before the surface — the step the draft omitted
         * (audit §5.2: origin += delta * f * 0.95) */
        for (k = 0; k < 3; k++) {
            block->origin[k] += block->delta[k] * f * PHYS_SHRINK_ADVANCE;
        }

        /* Horizontal remainder: the contour direction perpendicular to the plane's
         * horizontal gradient, oriented along the move, scaled by (1 - f) and the
         * ph_friction retention (audit #65/#66). */
        n[0] = block->traceA.normal[0];
        n[1] = block->traceA.normal[1];
        n[2] = block->traceA.normal[2];
        dir[0] = -n[1];
        dir[1] = n[0];
        dir[2] = 0.0f;
        dirlen = sqrtf(dir[0] * dir[0] + dir[1] * dir[1]);
        if (dirlen > 1e-6f) {
            dir[0] /= dirlen;
            dir[1] /= dirlen;
        } else {
            /* a horizontal plane has no contour: the slide collapses to the normal
             * push-off below, and the loop stops on the next iteration */
            dir[0] = 0.0f;
            dir[1] = 0.0f;
        }
        along = block->delta[0] * dir[0] + block->delta[1] * dir[1];
        if (along < 0.0f) {
            dir[0] = -dir[0];
            dir[1] = -dir[1];
            along = -along;
        }
        s = (1.0f - f) * along * p.ph_friction;

        block->slideDelta[0] = s * dir[0] + n[0];
        block->slideDelta[1] = s * dir[1] + n[1];
        block->slideDelta[2] = 0.0f;   /* delta.z forced to 0 — the slide is horizontal */
        block->delta[0] = block->slideDelta[0];
        block->delta[1] = block->slideDelta[1];
        block->delta[2] = 0.0f;
    }
    /* iteration cap reached (audit #64: at most 2); the leftover delta stays */
    return hits;
}

/* ------------------------------------------------------------------ */
/* Slope limit and step-up (audit #70/#71)                             */
/* ------------------------------------------------------------------ */

int Phys_GroundIsWalkable(const PhysTrace *ground)
{
    if (ground == NULL || ground->hit == 0u) {
        return 0;
    }
    if (!(ground->normal[2] > PHYS_SLOPE_LIMIT)) {
        return 0;
    }
    if (ground->face != NULL && (ground->face->flags & PHYS_FF_NO_STEP) != 0u) {
        return 0;
    }
    return 1;
}

int Phys_StepUp(const Map *map, PhysGrids *grids, PhysMoveBlock *block,
                const PhysParams *params)
{
    const PhysTrace *ground;
    const MapFace *stepped;
    float top;
    float lift;
    float save;

    (void) params;   /* the step constants are hard-coded in the original (audit #71) */
    if (map == NULL || grids == NULL || block == NULL) {
        return PHYS_ERR_ARG;
    }

    /* Slope source: block+0xd8 is slot B's normal.x (audit #44); slot C is the
     * vertical/floor pass and is the fallback when the horizontal pass found
     * nothing. */
    ground = (block->traceB.hit != 0u) ? &block->traceB : &block->traceC;
    if (ground->hit == 0u) {
        return 0;
    }
    if (Phys_GroundIsWalkable(ground) == 0) {
        /* above the 0.707 slope limit: mark the mover steep and refuse the step
         * (audit #70 — Phys_SlopeSlide is what moves a steep-floor mover) */
        block->flags0 |= PHYS_MOVER_FLAG_STEEP;
        return 0;
    }
    if (block->traceA.hit == 0u) {
        return 0;   /* nothing in the way: there is no step to take */
    }

    /* the 1.0-unit clearance test: the obstacle may not rise more than 1.0 above
     * the mover's feet (audit #71) */
    top = (block->traceA.face != NULL) ? block->traceA.face->maxs[2] : block->origin[2];
    if (top - block->origin[2] > PHYS_STEP_CLEAR) {
        return 0;
    }
    /* the lift: 0.25 normally, 1.0 when standing on an actor (audit #71) */
    lift = (block->traceC.hit != 0u && block->traceC.type == PHYS_HIT_ACTOR)
               ? PHYS_STEP_CLEAR
               : PHYS_STEP_LIFT;

    stepped = block->traceA.face;
    save = block->origin[2];
    block->origin[2] = save + lift;
    if (block->origin[2] < top) {
        block->origin[2] = top;   /* stand on the obstacle rather than against it */
    }
    (void) Phys_SweepActorsAndPolyobjs(map, grids, block);
    if (block->traceA.hit != 0u && block->traceA.face != NULL && block->traceA.face != stepped) {
        block->origin[2] = save;   /* no room above the step */
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Gravity and friction (note §8, audit #100)                          */
/* ------------------------------------------------------------------ */

void Phys_ApplyGravity(PhysMoveBlock *block, const PhysParams *params)
{
    PhysParams p = phys_params(params);
    float g = p.lowGravity != 0 ? p.a_lowgravity : p.a_gravity;

    if (block == NULL) {
        return;
    }
    /* gravity enters the frame delta as g*dt^2 (audit §8 item 1) */
    block->delta[2] -= g * p.frametime * p.frametime;
}

void Phys_ApplyFriction(float velocity[3], const PhysParams *params)
{
    PhysParams p = phys_params(params);
    float speed;
    float floorSpeed;
    float newSpeed;

    if (velocity == NULL) {
        return;
    }
    speed = sqrtf(velocity[0] * velocity[0] + velocity[1] * velocity[1]);
    floorSpeed = (speed > p.a_momentummin) ? speed : p.a_momentummin;
    newSpeed = speed - floorSpeed * p.a_friction * p.frametime;
    if (newSpeed > 0.0f) {
        if (speed > 0.0f) {
            float scale = newSpeed / speed;

            velocity[0] *= scale;
            velocity[1] *= scale;
        }
    } else {
        velocity[0] = 0.0f;
        velocity[1] = 0.0f;
    }
    /* velocity[2] is untouched: the law is XY only (note §8, audit #100) */
}

/* ------------------------------------------------------------------ */
/* Slope slide (PH_SlopeSlide 0x4612c0, note §5.4)                     */
/* ------------------------------------------------------------------ */

int Phys_SlopeSlide(const Map *map, PhysGrids *grids, PhysMoveBlock *block,
                    const PhysParams *params)
{
    PhysParams p = phys_params(params);
    const PhysTrace *ground;
    float n[3];
    float t[3];
    float fall[3];
    float v[3];
    float len;
    float scale;
    int k;

    if (map == NULL || grids == NULL || block == NULL) {
        return PHYS_ERR_ARG;
    }
    ground = &block->traceB;   /* pinned slope source: block+0xd8 (audit #44) */
    if (ground->hit == 0u) {
        return 0;
    }
    n[0] = ground->normal[0];
    n[1] = ground->normal[1];
    n[2] = ground->normal[2];

    /* Fall line (PD-P7): cross the horizontal contour (-n.y, n.x, 0) with the
     * normal, normalise, and force it downhill. No division by n.x/n.y, so no
     * divide-by-zero case to guard beyond the vertical-normal test below. */
    t[0] = -n[1];
    t[1] = n[0];
    t[2] = 0.0f;
    fall[0] = t[1] * n[2] - t[2] * n[1];
    fall[1] = t[2] * n[0] - t[0] * n[2];
    fall[2] = t[0] * n[1] - t[1] * n[0];
    len = phys_length(fall);
    if (!(len > 0.0f)) {
        return 0;   /* vertical normal (horizontal floor): nothing to slide down */
    }
    for (k = 0; k < 3; k++) {
        fall[k] /= len;
    }
    if (fall[2] > 0.0f) {
        for (k = 0; k < 3; k++) {
            fall[k] = -fall[k];
        }
    }

    /* constant speed: ph_slopeslide units/second, scaled by frametime */
    scale = p.ph_slopeslide * p.frametime;
    for (k = 0; k < 3; k++) {
        v[k] = fall[k] * scale;
        block->delta[k] = v[k];
    }
    block->velocity[0] = v[0];
    block->velocity[1] = v[1];   /* z untouched (audit #68); PD-P14: not a copy of x */

    len = phys_length(v);
    if (!(len >= PHYS_SLOPESLIDE_MIN_DELTA)) {
        return 0;   /* PD-P10: the |delta| >= 1.0 gate (audit #68) */
    }
    (void) Phys_CellBoxFromBlock(block);
    (void) Phys_SweepActorsAndPolyobjs(map, grids, block);
    if (block->traceA.hit == 0u) {
        scale = PHYS_SHRINK_FREE;                       /* free: the whole vector */
    } else {
        scale = (block->traceA.distance / len) * PHYS_SHRINK_FREE;   /* blocked */
    }
    for (k = 0; k < 3; k++) {
        block->origin[k] += v[k] * scale;
    }
    return 1;
}
