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

    emin = ox + block->delta[0];
    emax = emin;
    if (emin < sminx) { sminx = emin; }
    if (emax > smaxx) { smaxx = emax; }
    emin = oy + block->delta[1];
    emax = emin;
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

/* Support radius of the box in direction n: sum |n_k| * e_k. */
static float phys_support(const float n[3], const float e[3])
{
    return fabsf(n[0]) * e[0] + fabsf(n[1]) * e[1] + fabsf(n[2]) * e[2];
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

    if (g0 <= 0.0f) {
        return 0.0f;
    }
    if (denom >= 0.0f) {
        return -1.0f;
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
    c[0] = block->origin[0];
    c[1] = block->origin[1];
    c[2] = block->origin[2] + 0.5f * block->height;
    e[0] = block->radius;
    e[1] = block->radius;
    e[2] = 0.5f * block->height;

    /* swept AABB for the 2-D grid query */
    (void) Phys_CellBoxFromBlock(block);

    if (!Phys_CellRangeForAABB(&grids->faces, block->sweptMins[0], block->sweptMins[1],
                               block->sweptMaxs[0], block->sweptMaxs[1], &range)) {
        return 1.0f;
    }

    /* bump the epoch (guard the wrap: a wrap would make every face look seen) */
    epoch = grids->epoch + 1u;
    if (epoch == 0u) {
        if (grids->faceEpoch != NULL) {
            phys_zero(grids->faceEpoch, (size_t) map->faceCount * sizeof (uint32_t));
        }
        epoch = 1u;
    }
    grids->epoch = epoch;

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
                if (face->flags & PHYS_FF_NOCLIP) {
                    continue;
                }
                if ((face->flags & PHYS_FF_SKIP_UNLESS) != 0u
                    && (block->flags0 & PHYS_MOVER_FLAG_1000000) == 0u) {
                    continue;
                }
                if (phys_clip_face(face, c, e, d, &t)) {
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
