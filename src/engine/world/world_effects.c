/*
 * world_effects.c — see world_effects.h. Spec-derived (GPL v2 posture); retail
 * functions are cited by address with the line in the decompiled listing.
 *
 * PORT DECISIONS
 *   PD-WE1  One geometry. Retail keeps two transformed copies per polyobj (client at
 *           +0x1c, server at +0x74); the port has one, so WorldEffects_Tick re-links a
 *           brush whenever its actor's origin/angles changed, not only on linkPoly.
 *   PD-WE2  (retired) Pushing actors and being held up by them is world_collide.c.
 *   PD-WE3  Retail ORs FF_COLORZERO (0x80000) into polyobj faces. It is not set here: the
 *           scene treats texel 0 of any brush face as a hole anyway, and can draw a texture
 *           that has none as an opaque face.
 *   PD-WE4  The actor grid is a flag and a time of linking per actor, no lists.
 *   PD-WE5  SEQ calls on a polyobj are a Sys_Error in retail; here they are ignored
 *           (+0x08 holds the polyobj index, a frame number would corrupt it).
 *
 * Provenance: spec-derived (GPL v2 posture), see world_effects.h.
 */
#include "world_effects.h"

#include <math.h>
#include <string.h>

/* render/world/world.h has a type World_Stats, world/world.h a function World_Stats. */
#define World_Stats Ren_World_Stats
#include "render/world/world.h"
#undef World_Stats
#include "world.h"
#include "world_collide.h"
#include "world_msg.h"

#include "engine_prof.h"
#include "entity/entity.h"
#include "map/map.h"
#include "pal.h"
#include "pcode/object.h"
#include "pcode/prims.h"
#include "pcode/prims_motion.h"
#include "physics/physics.h"
#include "render/particle.h"
#include "seq/seq.h"
#include "zone/zone.h"

/* Entity members this file needs that entity.h does not name. */
#define O_SPEED2D     0x14u     /* measured speed   (0x46d470)                      */
#define O_HEADING     0x18u     /* measured heading (0x46d470)                      */
#define O_CARRY_VEL   0x80u     /* velocity a polyobj imparts to its riders         */
#define O_TURN_DELTA  0x8cu     /* pitch/roll/yaw change of the last polyobj step   */
#define O_MOVE_DEST   0x98u     /* xyz the polyobj is moving to                     */
#define O_TURN_SPEED  0xc4u     /* pitch/roll/yaw speeds, radians per second        */
#define O_TURN_DEST   0xd0u     /* pitch/roll/yaw targets                           */
#define O_SUB_NEXT    0x148u    /* subactor chain                                   */
#define O_SUB_OFFSET  0x190u    /* forward, side, up offset from the parent         */
#define O_SUB_YAW     0x19cu

#define F_GRID_BLOCK  0x00010000u  /* Actor_GridLink guard: 0x14000 = this | linked  */
#define F_SUBACTOR    0x20000000u
#define F_HIDDEN      0x00000020u  /* 0x47b370: not sent to clients ...              */
#define F_HIDDEN_BUT  0x40060000u  /* ... unless one of these is set                 */
#define F1_ON_GROUND  0x00020000u
#define F1_TURN_MSG   0x00000010u  /* post a message when a turn completes           */

#define FACE_RETAIL_CLEAR 0x00004301u /* InitializePolyobjData: & 0xffffbcfe         */
#define FACE_RETIRED      (MAP_FF_NOCLIP | WORLD_FF_NODRAW)

#define SEQ_JITTER    (0.127f * 3.0518509475997192e-05f) /* 0x4e4e18 * 0x4e4e20      */
#define ANIM_GUARD    4096
#define TWO_PI        6.2831855f
#define PI_F          3.1415927f

/* ---- state -------------------------------------------------------------- */

typedef struct FaceSave {       /* what the loader had put in one polyobj face */
    MapPlane  *plane;
    MapTexSys *texSys;
    float      uv[4], f50, mins[3], maxs[3];
    uint32_t   flags;
    uint16_t   textureId;
} FaceSave;

typedef struct FaceLocal {      /* actor-local, un-rotated source data */
    float normal[3], s[3], t[3], surf[3];
} FaceLocal;

typedef struct Poly {
    void       *block;          /* one allocation holding the arrays below */
    float      *local;          /* vertexCount * 3 */
    MapVertex  *verts;          /* world space, what MapFace.vertices now points at */
    MapVertex **savedPtrs;
    MapPlane   *planes;
    MapTexSys  *texSys;
    FaceSave   *save;
    FaceLocal  *face;
    float       mins0[3], maxs0[3];
    float       org[3], ang[3]; /* transform currently applied; ang = pitch,roll,yaw */
    uint32_t    extra;          /* face flags from the `nodraw` / `noclip` keys */
    int         vertexCount;
    int         owner;          /* actor slot, -1 when retired */
    int         texture;        /* string id last applied, -1 none */
    int         filed;          /* cells[] says where the physics grid has it */
    int         outside;        /* filed, but in no cell */
    PhysCellRange cells;
    float       leafAt[3];      /* box centre the leaf below was found for */
    int         leaf;           /* BSP node * 2 + back, -1 = not looked up */
} Poly;

static struct {
    World            *world;
    Map              *map;
    EntityPool       *pool;
    Ren_ParticlePool *particles;
    Poly             *polys;            /* map->polyobjCount */
    WorldFace        *faceScratch;      /* map->faceCount    */
    int32_t          *nodeParent;       /* bspCount: -1 at the root */
    int32_t          *faceNode;         /* faceCount: BSP node that lists the face, or -1 */
    int8_t           *nodeSide;         /* bspCount, see merge_path */
    float             lastPos[ENTITY_MAX_SLOTS][2];
    uint8_t           wasLive[ENTITY_MAX_SLOTS];
    uint32_t          linkClock;        /* the pool's at the last upkeep */
    WorldEffectsStats stats;
    int               brushesDone;  /* they moved in this frame's World_Tick       */
} S;
static WorldEffectsTap g_tap;       /* outlives the level */

/* ---- entity access ------------------------------------------------------ */

static float getf(const Entity *e, unsigned off)
{ float v; memcpy(&v, e->bytes + off, sizeof v); return v; }
static void setf(Entity *e, unsigned off, float v)
{ memcpy(e->bytes + off, &v, sizeof v); }
static int32_t geti(const Entity *e, unsigned off)
{ int32_t v; memcpy(&v, e->bytes + off, sizeof v); return v; }
static void seti(Entity *e, unsigned off, int32_t v)
{ memcpy(e->bytes + off, &v, sizeof v); }

static Entity *live(int slot)
{
    return (S.pool != NULL && Entity_IsLive(S.pool, slot)) ? Entity_At(S.pool, slot)
                                                           : NULL;
}

static Poly *poly_of(const Entity *e, int *outIndex)
{
    int32_t pi;

    if (S.polys == NULL || !Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ))
        return NULL;
    pi = geti(e, ENTITY_O_UNION_08);
    if (pi < 0 || (uint32_t)pi >= S.map->polyobjCount || S.polys[pi].block == NULL)
        return NULL;
    if (outIndex != NULL)
        *outIndex = pi;
    return &S.polys[pi];
}

static int name_eq(const char *a, const char *b, size_t cap)
{
    size_t i;

    for (i = 0; i < cap; i++) {
        int x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
        if (x == 0) return 1;
    }
    return 1;
}

static float dist2(const float a[3], const float b[3])
{
    float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return x * x + y * y + z * z;
}

/* ---- actor grid (0x402980 / 0x402a60) ----------------------------------- */

/* The port keeps no lists, only the flag that retail sets on a linked actor and the time of
 * linking (EntityPool.linkedAt). An actor outside the grid cannot be linked. */
static const PhysGrid *actor_grid(void)
{
    const PhysGrids *g = (S.world != NULL && S.pool != NULL) ? S.world->grids : NULL;

    return g != NULL && g->built && g->faces.cols != 0u && g->faces.rows != 0u ? &g->faces : NULL;
}

static void grid_flag(const PhysGrid *g, Entity *e, int link)
{
    if (link && !Entity_HasFlag(e, ENTITY_FLAG_BLOCK_GRID) &&
        Phys_CellIndex(g, getf(e, ENTITY_O_ORIGIN_X), getf(e, ENTITY_O_ORIGIN_Y)) >= 0)
        Entity_OrFlags(e, ENTITY_FLAG_GRID_LINKED);
    else
        Entity_AndFlags(e, ~ENTITY_FLAG_GRID_LINKED);
}

static void grid_note(int slot, const Entity *e)
{
    S.wasLive[slot] = 1u;
    S.lastPos[slot][0] = getf(e, ENTITY_O_ORIGIN_X);
    S.lastPos[slot][1] = getf(e, ENTITY_O_ORIGIN_Y);
}

static void grid_set(int slot, int link)
{
    const PhysGrid *g = actor_grid();
    Entity         *e = live(slot);

    if (e == NULL || g == NULL)
        return;
    if (!link)
        Entity_AndFlags(e, ~ENTITY_FLAG_GRID_LINKED);
    else if (!Entity_HasFlag(e, ENTITY_FLAG_GRID_LINKED | ENTITY_FLAG_BLOCK_GRID)) {
        Entity_Linked(S.pool, slot);
        grid_flag(g, e, 1);
    }
    grid_note(slot, e);
}

/* 0x401370 ends with linking the new actor: the brushes and actors that move later in the same
 * frame meet it, unless its script has taken it out by then. */
void WorldEffects_OnSpawn(int slot)
{
    const PhysGrid *g = actor_grid();
    Entity         *e = live(slot);

    if (e == NULL || g == NULL)
        return;
    grid_flag(g, e, 1);
    grid_note(slot, e);
}

/* 0x473b00 and 0x474b10: a copied actor that was linked is linked where it stands now, if it can
 * be; one that was not stays out. */
void WorldEffects_Relink(int slot)
{
    Entity *e = live(slot);

    if (e == NULL || actor_grid() == NULL)
        return;
    if (Entity_HasFlag(e, ENTITY_FLAG_GRID_LINKED)) {
        Entity_AndFlags(e, ~ENTITY_FLAG_GRID_LINKED);
        grid_set(slot, 1);
    }
    grid_note(slot, e);
}

/* As in retail the flag is a state: set when an actor is created, linked or has moved, cleared by
 * unlinkActor and while it moves, and by nothing else, so ENTITY_FLAG_BLOCK_GRID counts from the
 * next move on. Here only what retail does each frame, or what it has no counterpart for:
 * subactors are taken out; the actors of a loaded game or a recording are linked, in slot order
 * as in 0x473b00; and so are linked ones that the port itself has put elsewhere. */
static void grid_upkeep(void)
{
    const PhysGrid *g = actor_grid();
    int             slot;

    if (g == NULL)
        return;
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        Entity *e = live(slot);

        if (e == NULL) {
            S.wasLive[slot] = 0u;
            continue;
        }
        if (Entity_HasFlag(e, F_SUBACTOR))
            Entity_AndFlags(e, ~ENTITY_FLAG_GRID_LINKED);
        else if (!S.wasLive[slot] ||
                 (Entity_HasFlag(e, ENTITY_FLAG_GRID_LINKED) &&
                  !Entity_HasFlag(e, ENTITY_FLAG_BLOCK_GRID) &&
                  (getf(e, ENTITY_O_ORIGIN_X) != S.lastPos[slot][0] ||
                   getf(e, ENTITY_O_ORIGIN_Y) != S.lastPos[slot][1]))) {
            if (S.pool->linkedAt[slot] <= S.linkClock)
                Entity_Linked(S.pool, slot);
            grid_flag(g, e, 1);
        }
        grid_note(slot, e);
    }
    S.linkClock = S.pool->linkClock;
}

/* ---- polyobj transform -------------------------------------------------- */

/* Rows of R = Rz(yaw) * Rx(pitch) * Ry(-roll), as VP angle setup 0x43eb10 (decomp
 * 52923) builds it. `inverse` negates the three angles WITHOUT reversing the product:
 * that is what InitializePolyobjData does to pre-rotate a brush, so a brush authored
 * with two or more non-zero angles does not come back to its authored pose. */
static void basis(const float ang[3], int inverse, float r[3][3])
{
    float k  = inverse ? -1.0f : 1.0f;
    float sp = sinf(k * ang[0]), cp = cosf(ang[0]);
    float sr = sinf(k * ang[1]), cr = cosf(ang[1]);
    float sy = sinf(k * ang[2]), cy = cosf(ang[2]);
    /* Rx(pitch) * Ry(-roll) */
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

static inline void rotate(float r[3][3], const float v[3], float out[3])
{
    const float x = v[0], y = v[1], z = v[2];

    out[0] = r[0][0] * x + r[0][1] * y + r[0][2] * z;
    out[1] = r[1][0] * x + r[1][1] * y + r[1][2] * z;
    out[2] = r[2][0] * x + r[2][1] * y + r[2][2] * z;
}

static float dot3(const float a[3], const float b[3])
{ return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

/* ---- polyobj collision grid (0x4022f0) ---------------------------------- */

/* A cell's array is retail's list back to front: the head, where a brush goes that enters
 * the cell, is the last entry. A brush that stays in a cell keeps its place. The order
 * counts, see WorldCollide_BrushFirst. */

static void cell_remove(PhysGrid *g, uint32_t cell, uint32_t pi)
{
    uint32_t *a = g->cells[cell];
    uint32_t  i, n = g->counts[cell];

    for (i = 0; i < n; i++) {
        if (a[i] == pi) {
            for (; i + 1u < n; i++)
                a[i] = a[i + 1u];
            g->counts[cell] = n - 1u;
            g->totalEntries--;
            return;
        }
    }
}

static void cell_add(Zone *zone, PhysGrid *g, uint32_t cell, uint32_t pi)
{
    uint32_t  n = g->counts[cell];
    uint32_t *a = (uint32_t *)Zone_TagAlloc(zone, (size_t)(n + 1u) * sizeof *a,
                                            ZONE_TAG_LEVEL, NULL, "ph_polygrid");
    if (a == NULL)
        return;
    if (n != 0u)
        memcpy(a, g->cells[cell], (size_t)n * sizeof *a);
    a[n] = pi;
    if (g->cells[cell] != NULL)
        Zone_Free(zone, g->cells[cell]);
    g->cells[cell] = a;
    g->counts[cell] = n + 1u;
    g->totalEntries++;
}

static PhysGrids *poly_grids(void)
{
    PhysGrids *g = (S.world != NULL) ? S.world->grids : NULL;

    return g != NULL && g->built && g->zone != NULL && g->polyobjs.cells != NULL &&
           g->polyobjs.counts != NULL ? g : NULL;
}

/* Out of every cell. Until it is filed for the first time that is a look everywhere. */
static void poly_unfile(uint32_t pi)
{
    PhysGrids *grids = poly_grids();
    Poly      *p = &S.polys[pi];
    uint32_t   x, y;

    if (grids == NULL)
        return;
    if (!p->filed) {
        for (x = 0; x < grids->polyobjs.cols * grids->polyobjs.rows; x++)
            cell_remove(&grids->polyobjs, x, pi);
    } else if (!p->outside) {
        for (y = p->cells.row0; y <= p->cells.row1; y++)
            for (x = p->cells.col0; x <= p->cells.col1; x++)
                cell_remove(&grids->polyobjs, y * grids->polyobjs.cols + x, pi);
    }
    p->filed = p->outside = 1;
}

static int in_range(const PhysCellRange *r, uint32_t x, uint32_t y)
{ return x >= r->col0 && x <= r->col1 && y >= r->row0 && y <= r->row1; }

static void poly_refile(uint32_t pi)
{
    PhysGrids    *grids = poly_grids();
    PhysGrid     *g;
    Poly         *p = &S.polys[pi];
    const float  *lo = &S.map->polyobjMins[pi * 3u], *hi = &S.map->polyobjMaxs[pi * 3u];
    PhysCellRange now;
    uint32_t      x, y;
    int           inside;

    if (grids == NULL)
        return;
    g = &grids->polyobjs;
    memset(&now, 0, sizeof now);
    inside = Phys_CellRangeForAABB(g, lo[0], lo[1], hi[0], hi[1], &now);
    if (p->filed && p->outside == !inside &&
        (!inside || (now.col0 == p->cells.col0 && now.col1 == p->cells.col1 &&
                     now.row0 == p->cells.row0 && now.row1 == p->cells.row1)))
        return;
    if (!p->filed || !inside)
        poly_unfile(pi);
    if (!p->outside)
        for (y = p->cells.row0; y <= p->cells.row1; y++)
            for (x = p->cells.col0; x <= p->cells.col1; x++)
                if (!in_range(&now, x, y))
                    cell_remove(g, y * g->cols + x, pi);
    if (inside)
        for (y = now.row0; y <= now.row1; y++)
            for (x = now.col0; x <= now.col1; x++)
                if (p->outside || !in_range(&p->cells, x, y))
                    cell_add(grids->zone, g, y * g->cols + x, pi);
    p->outside = !inside;
    p->cells   = now;
}

/* 0x484c00 (decomp 115296): world = R * local + origin for vertices; planes keep their
 * rotated normal and take dist from the first vertex; face and brush boxes follow. The
 * texture vectors turn and the surface origin (uv[2], uv[3], f50) moves with the brush, so
 * the texture stays glued to it (retail gets that by transforming the eye into brush space).
 * uv[0] and uv[1] are the texture's offset AT the surface origin, a fraction of its size:
 * a move does not change them, here or in retail, and a surface baked before it stays good. */
static void poly_transform(uint32_t pi, const float org[3], const float ang[3])
{
    Poly       *p  = &S.polys[pi];
    MapFace    *f  = &S.map->faces[S.map->polyobjs[pi].startFace];
    int         n  = S.map->polyobjs[pi].faceCount;
    float      *lo = &S.map->polyobjMins[pi * 3u], *hi = &S.map->polyobjMaxs[pi * 3u];
    const float *src = p->local;
    MapVertex  *dst = p->verts;
    float       r[3][3];
    int         i, v, c;

    basis(ang, 0, r);
    for (i = 0; i < n; i++, f++) {
        const FaceLocal *l = &p->face[i];
        MapPlane        *pl = &p->planes[i];
        MapTexSys       *ts = &p->texSys[i];
        const int        corners = (int)f->vertexCount;
        float            w[3], first[3], fl[3], fh[3];

        rotate(r, l->normal, pl->normal);
        for (v = 0; v < corners; v++, src += 3, dst++) {
            rotate(r, src, w);
            w[0] += org[0];
            w[1] += org[1];
            w[2] += org[2];
            if (v == 0) {
                memcpy(first, w, sizeof first);
                memcpy(fl, w, sizeof fl);
                memcpy(fh, w, sizeof fh);
            } else {
                for (c = 0; c < 3; c++) {
                    if (w[c] < fl[c]) fl[c] = w[c];
                    if (w[c] > fh[c]) fh[c] = w[c];
                }
            }
            dst->x = w[0]; dst->y = w[1]; dst->z = w[2];
        }
        if (corners > 0) {
            memcpy(f->mins, fl, sizeof fl);
            memcpy(f->maxs, fh, sizeof fh);
            pl->dist = dot3(pl->normal, first);
        }
        rotate(r, l->s, &ts->uv[0]);
        rotate(r, l->t, &ts->uv[3]);
        rotate(r, l->surf, w);
        f->uv[2] = w[0] + org[0];
        f->uv[3] = w[1] + org[1];
        f->f50   = w[2] + org[2];
        for (c = 0; c < 3; c++) {
            if (i == 0 || f->mins[c] < lo[c]) lo[c] = f->mins[c];
            if (i == 0 || f->maxs[c] > hi[c]) hi[c] = f->maxs[c];
        }
    }
    memcpy(p->org, org, sizeof p->org);
    memcpy(p->ang, ang, sizeof p->ang);
    S.stats.polyLinks++;
    WorldCollide_ListsBrushTop(hi[2]);
    poly_refile(pi);
}

/* VP_ResolveActorPolyobj 0x485160: transform when origin or angles moved by more than
 * 1e-3 (squared 1e-6), then refile. */
static void poly_link(const Entity *e, int force)
{
    int         pi;
    Poly       *p = poly_of(e, &pi);
    float       org[3];
    const float ang[3] = { getf(e, ENTITY_O_PITCH), getf(e, ENTITY_O_ROLL),
                           getf(e, ENTITY_O_YAW) };

    if (p == NULL)
        return;
    Entity_GetOrigin(e, org);
    if (force || dist2(org, p->org) > 1e-6f || dist2(ang, p->ang) > 1e-6f)
        poly_transform((uint32_t)pi, org, ang);
}

static void poly_retire(uint32_t pi, int retire)
{
    MapFace *f = &S.map->faces[S.map->polyobjs[pi].startFace];
    int      i;

    for (i = 0; i < S.map->polyobjs[pi].faceCount; i++) {
        if (retire)
            f[i].flags |= FACE_RETIRED;
        else
            f[i].flags = (f[i].flags & ~(uint32_t)FACE_RETIRED) |
                         ((S.polys[pi].save[i].flags | S.polys[pi].extra) & FACE_RETIRED);
    }
}

/* InitializePolyobjData 0x498200 (decomp 126622): private, actor-local copies.
 * The brush starts retired. Retail sets no such face bit (126788 adds only the nodraw /
 * noclip keys), because there a brush without an owner cannot be reached at all: the
 * collision cells are filled by 0x4022f0, called only from the two actor-driven links
 * (0x485160, 0x498e00), and drawing goes from a net entity's +0x24 to the brush (0x4850e0,
 * 115465). The port's grid lists every brush from the map load on, so "no owner" has to
 * be marked on the faces; poly_claim takes the mark off again. */
static int poly_prepare(uint32_t pi, uint32_t wa)
{
    Poly             *p  = &S.polys[pi];
    const MapPolyobj *po = &S.map->polyobjs[pi];
    const float      *o  = S.map->worldActors[wa].origin;
    MapFace          *f;
    Entity            keys;         /* scratch: reuses the spawn-key parser for angles */
    float             ang[3], r[3][3], d[3];
    uint32_t          extra = 0u;
    size_t            nf, nv = 0u, off;
    uint8_t          *b;
    int               i, k, c, at = 0;

    if (p->block != NULL || po->startFace < 0 || po->faceCount <= 0 ||
        (uint32_t)po->startFace + (uint32_t)po->faceCount > S.map->faceCount)
        return 0;
    f = &S.map->faces[po->startFace];
    for (i = 0; i < po->faceCount; i++) {
        if (f[i].plane == NULL || f[i].texSys == NULL || f[i].vertices == NULL)
            return 0;
        nv += f[i].vertexCount;
    }
    nf  = (size_t)po->faceCount;
    b   = (uint8_t *)PAL_Mem_Alloc(nv * (sizeof(MapVertex *) + sizeof(MapVertex) +
                                         3u * sizeof(float)) +
                                   nf * (sizeof(FaceSave) + sizeof(MapPlane) +
                                         sizeof(MapTexSys) + sizeof(FaceLocal)));
    if (b == NULL)
        return -1;
    /* Pointer-bearing arrays first keeps every array aligned. */
    p->block = b;                    off  = 0u;
    p->savedPtrs = (MapVertex **)(void *)(b + off); off += nv * sizeof(MapVertex *);
    p->save   = (FaceSave *)(void *)(b + off);   off += nf * sizeof(FaceSave);
    p->verts  = (MapVertex *)(void *)(b + off);  off += nv * sizeof(MapVertex);
    p->local  = (float *)(void *)(b + off);      off += nv * 3u * sizeof(float);
    p->planes = (MapPlane *)(void *)(b + off);   off += nf * sizeof(MapPlane);
    p->texSys = (MapTexSys *)(void *)(b + off);  off += nf * sizeof(MapTexSys);
    p->face   = (FaceLocal *)(void *)(b + off);
    p->vertexCount = (int)nv;
    p->owner = -1;
    p->texture = -1;
    p->leaf = -1;
    memcpy(p->mins0, &S.map->polyobjMins[pi * 3u], sizeof p->mins0);
    memcpy(p->maxs0, &S.map->polyobjMaxs[pi * 3u], sizeof p->maxs0);

    Entity_Init(&keys);
    for (k = 0; k < S.map->worldActors[wa].kvCount; k++) {
        int32_t                idx = S.map->worldActors[wa].kvIndices[k];
        const MapKeyValuePair *kv;
        if (idx < 0 || (uint32_t)idx >= S.map->kvCount)
            continue;
        kv = &S.map->kvpairs[idx];
        (void)Entity_ApplySpawnKey(&keys, kv->key, kv->value);
        if (name_eq(kv->key, "nodraw", MAP_KV_LEN)) extra |= WORLD_FF_NODRAW;
        if (name_eq(kv->key, "noclip", MAP_KV_LEN)) extra |= MAP_FF_NOCLIP;
    }
    ang[0] = getf(&keys, ENTITY_O_PITCH);
    ang[1] = getf(&keys, ENTITY_O_ROLL);
    ang[2] = getf(&keys, ENTITY_O_YAW);
    basis(ang, 1, r);

    for (i = 0; i < po->faceCount; i++, f++) {
        FaceSave  *s = &p->save[i];
        FaceLocal *l = &p->face[i];

        s->plane = f->plane;  s->texSys = f->texSys;
        memcpy(s->uv, f->uv, sizeof s->uv);
        s->f50 = f->f50;
        memcpy(s->mins, f->mins, sizeof s->mins);
        memcpy(s->maxs, f->maxs, sizeof s->maxs);
        s->flags = f->flags;  s->textureId = f->textureId;

        for (k = 0; k < (int)f->vertexCount; k++, at++) {
            MapVertex *mv = f->vertices[k];
            p->savedPtrs[at] = mv;
            d[0] = mv->x - o[0]; d[1] = mv->y - o[1]; d[2] = mv->z - o[2];
            rotate(r, d, &p->local[at * 3]);
            p->verts[at] = *mv;
            f->vertices[k] = &p->verts[at];
        }
        p->planes[i] = *f->plane;
        p->texSys[i] = *f->texSys;
        rotate(r, f->plane->normal, l->normal);
        rotate(r, &f->texSys->uv[0], l->s);
        rotate(r, &f->texSys->uv[3], l->t);
        d[0] = f->uv[2] - o[0]; d[1] = f->uv[3] - o[1]; d[2] = f->f50 - o[2];
        rotate(r, d, l->surf);
        f->plane  = &p->planes[i];
        f->texSys = &p->texSys[i];
        /* Retail also flips a FF_DISAGREE plane here and clears the bit; every port
         * reader applies the bit itself, so plane and bit are kept as a pair. */
        f->flags = (s->flags & ~FACE_RETAIL_CLEAR) | MAP_FF_POLYOBJ | FACE_RETIRED;
        for (c = 0; c < 3; c++) {                /* leave a valid box for 0 vertices */
            if (f->vertexCount == 0u) f->mins[c] = f->maxs[c] = o[c];
        }
    }
    p->extra = extra;
    memcpy(p->org, o, sizeof p->org);
    memcpy(p->ang, ang, sizeof p->ang);
    S.stats.polyobjs++;
    return 0;
}

static void poly_restore(uint32_t pi)
{
    Poly    *p = &S.polys[pi];
    MapFace *f;
    int      i, k, at = 0;

    if (p->block == NULL)
        return;
    f = &S.map->faces[S.map->polyobjs[pi].startFace];
    for (i = 0; i < S.map->polyobjs[pi].faceCount; i++, f++) {
        const FaceSave *s = &p->save[i];
        for (k = 0; k < (int)f->vertexCount; k++, at++)
            f->vertices[k] = p->savedPtrs[at];
        f->plane = s->plane;  f->texSys = s->texSys;
        memcpy(f->uv, s->uv, sizeof f->uv);
        f->f50 = s->f50;
        memcpy(f->mins, s->mins, sizeof f->mins);
        memcpy(f->maxs, s->maxs, sizeof f->maxs);
        f->flags = s->flags;  f->textureId = s->textureId;
    }
    memcpy(&S.map->polyobjMins[pi * 3u], p->mins0, sizeof p->mins0);
    memcpy(&S.map->polyobjMaxs[pi * 3u], p->maxs0, sizeof p->maxs0);
    poly_refile(pi);
    PAL_Mem_Free(p->block);
    memset(p, 0, sizeof *p);
}

/* InitializeServerPolyobjData 0x498e00 (decomp 127023): the actor becomes the brush's
 * owner and takes its collider from the authored box, then the brush is transformed to
 * the actor. Runs after the spawn services, so it overrides what they put there. */
static int poly_claim(int slot, Entity *e)
{
    int    pi, i;
    Poly  *p = poly_of(e, &pi);
    float  radius = 0.0f;

    if (p == NULL)
        return 0;
    if (p->owner < 0)
        poly_retire((uint32_t)pi, 0);
    p->owner = slot;
    for (i = 0; i < p->vertexCount; i++) {
        float l = sqrtf(dot3(&p->local[i * 3], &p->local[i * 3]));
        if (l > radius) radius = l;
    }
    setf(e, ENTITY_O_RADIUS, radius);
    setf(e, ENTITY_O_HEIGHT, p->maxs0[2] - p->mins0[2]);
    setf(e, ENTITY_O_E4, p->maxs0[2] - getf(e, ENTITY_O_ORIGIN_Z));
    poly_unfile((uint32_t)pi);      /* 0x498e00 links it afresh, on a spawn and on a load */
    poly_link(e, 1);
    return 1;
}

int WorldEffects_InitPolyobj(int slot)
{
    Entity *e = live(slot);
    return (e != NULL) ? poly_claim(slot, e) : 0;
}

static int map_texture(const char *name)
{
    uint32_t i;

    for (i = 0; i < S.map->textureCount; i++)
        if (name_eq(&S.map->textureNames[(size_t)i * MAP_TEXTURENAME_LEN], name,
                    MAP_TEXTURENAME_LEN))
            return (int)i;
    return -1;
}

/* VP_SetPolyobjTexture 0x486480 (decomp 116169): string id -> "textures\<name>.tex" ->
 * index in the map's texture list, applied to every face. A name the map does not load
 * leaves the faces with no texture (-1), as in retail. */
static void poly_texture(const Entity *e)
{
    int         pi, i, id, found;
    int16_t     raw;
    Poly       *p = poly_of(e, &pi);
    const char *name;

    if (p == NULL)
        return;
    memcpy(&raw, e->bytes + ENTITY_O_1B8_I16, sizeof raw);
    id = raw;
    if (id < 0 || id == p->texture)
        return;
    p->texture = id;
    name = (S.world != NULL && S.world->object != NULL)
               ? Object_String(S.world->object, id) : NULL;
    if (name == NULL)
        return;
    found = map_texture(name);
    if (found < 0) {
        found = (int)WORLD_NO_TEXTURE;
        S.stats.textureMissing++;
    }
    for (i = 0; i < S.map->polyobjs[pi].faceCount; i++)
        S.map->faces[S.map->polyobjs[pi].startFace + i].textureId = (uint16_t)found;
    S.stats.textureSwaps++;
}

/* ---- polyobj motion ----------------------------------------------------- */

static float wrap_pi(float a)                               /* 0x43fc10 */
{
    if (fabsf(a) > 94.2477822303772f)
        a = atan2f(sinf(a), cosf(a));
    while (a < -PI_F) a += TWO_PI;
    while (a >= PI_F) a -= TWO_PI;
    return a;
}

/*
 * PH_PhysicsStep 0x462920 restricted to polyobjs, with PH_MovePolyobj
 * 0x467c20 (decomp 92353), whose pushing half is WorldCollide_Push*, and the write-back 0x46d470.
 *   - Linear: each axis moves by velocity*dt but not past the destination +0x98; an
 *     axis that would overshoot lands on it and loses its velocity. A step shorter
 *     than 0.1 unit is not taken at all (retail's threshold on the squared step).
 *   - Angular: each of pitch/roll/yaw turns toward +0xd0 at +0xc4 radians/s, snaps when
 *     it arrives and, with +0x120 bit 0x10, posts message 0x39/0x3a/0x38.
 *   - +0x80 and +0x8c record what the step did, for riders.
 */
static void poly_move(int slot, Entity *e, float dt)
{
    static const unsigned angOff[3] = { ENTITY_O_PITCH, ENTITY_O_ROLL, ENTITY_O_YAW };
    static const int      angMsg[3] = { 0x39, 0x3a, 0x38 };
    float    vel[3], step[3], org[3], old[3], turn[3], moved[3];
    float    turn2 = 0.0f, turned;
    uint32_t flags = Entity_Flags(e), flags1 = (uint32_t)geti(e, ENTITY_O_PCSAV_FLAG);
    int      i, slow;

    setf(e, O_HEADING, wrap_pi(getf(e, ENTITY_O_YAW)));
    setf(e, O_SPEED2D, 0.0f);
    Entity_GetVelocity(e, vel);
    slow = fabsf(vel[0]) <= 1.0f && fabsf(vel[1]) <= 1.0f;
    if (slow) {
        vel[0] = vel[1] = 0.0f;
        if ((flags1 & F1_ON_GROUND) != 0u && vel[2] < 1.0f && (flags & 0x40u) == 0u) {
            Entity_SetVelocity(e, 0.0f, 0.0f, 0.0f);
            return;
        }
        Entity_SetVelocity(e, 0.0f, 0.0f, vel[2]);
    }
    for (i = 0; i < 3; i++) {
        turn[i] = getf(e, O_TURN_SPEED + 4u * (unsigned)i);
        turn2 += turn[i] * turn[i];
        setf(e, O_CARRY_VEL + 4u * (unsigned)i, 0.0f);
        setf(e, O_TURN_DELTA + 4u * (unsigned)i, 0.0f);
    }
    if (slow && fabsf(vel[2]) <= 1.0f && turn2 < 0.01f)
        return;
    seti(e, ENTITY_O_PCSAV_FLAG, (int32_t)(flags1 & 0xdffdffffu));

    Entity_GetOrigin(e, org);
    memcpy(old, org, sizeof old);
    for (i = 0; i < 3; i++)
        step[i] = vel[i] * dt;
    if (dot3(step, step) >= 0.01f) {
        int   last[3];
        float free;
        for (i = 0; i < 3; i++) {
            float dest = getf(e, O_MOVE_DEST + 4u * (unsigned)i), to = org[i] + step[i];
            last[i] = (step[i] < 0.0f && to < dest - 0.001f) ||
                      (step[i] > 0.0f && to > dest + 0.001f);
            if (last[i])
                step[i] = dest - org[i];
        }
        free = WorldCollide_PushLinear(S.world, slot, step, dt);
        for (i = 0; i < 3; i++) {
            org[i] += step[i] * free;
            if (last[i] && free > 0.99f) {
                org[i] = getf(e, O_MOVE_DEST + 4u * (unsigned)i);
                vel[i] = 0.0f;
            }
            setf(e, O_CARRY_VEL + 4u * (unsigned)i, (org[i] - old[i]) / dt);
        }
        Entity_SetOrigin(e, org[0], org[1], org[2]);
        Entity_SetVelocity(e, vel[0], vel[1], vel[2]);
    }
    for (i = 0; i < 3; i++) {
        float before = getf(e, angOff[i]), dest = getf(e, O_TURN_DEST + 4u * (unsigned)i);
        float dir = (before <= dest) ? 1.0f : -1.0f;
        step[i] = (fabsf(turn[i]) > 0.001f) ? dir * turn[i] * dt : 0.0f;
        /* pitch and roll stop at the target; retail lets the yaw sweep run past it */
        if (i < 2 && ((before + step[i] <= dest) ? 1.0f : -1.0f) * dir < 0.0f)
            step[i] = dest - before;
    }
    turned = WorldCollide_PushTurn(S.world, slot, step, dt);
    for (i = 0; i < 3; i++) {
        float before, now, dest, dir;
        if (!(fabsf(turn[i]) > 0.001f))
            continue;
        before = getf(e, angOff[i]);
        dest   = getf(e, O_TURN_DEST + 4u * (unsigned)i);
        dir    = (before <= dest) ? 1.0f : -1.0f;
        now    = before + dir * turned * turn[i] * dt;
        if (((now <= dest) ? 1.0f : -1.0f) * dir < 0.0f || fabsf(dest - now) < 0.01f) {
            now = dest;
            setf(e, O_TURN_SPEED + 4u * (unsigned)i, 0.0f);
            if ((flags1 & F1_TURN_MSG) != 0u)
                (void)World_PostMessage(S.world, slot, angMsg[i], 0.0f, 0.0f, -1.0f,
                                        -1.0f);
        }
        setf(e, angOff[i], now);
        setf(e, O_TURN_DELTA + 4u * (unsigned)i, before - now);
    }
    for (i = 0; i < 3; i++)
        moved[i] = org[i] - old[i];
    if (fabsf(moved[0]) > 1e-6f || fabsf(moved[1]) > 1e-6f) {
        setf(e, O_HEADING, atan2f(moved[1], moved[0]));
        setf(e, O_SPEED2D, sqrtf(dot3(moved, moved)) / dt);
    } else {
        setf(e, O_HEADING, wrap_pi(getf(e, ENTITY_O_YAW)));
    }
    Entity_AndFlags(e, ~ENTITY_FLAG_GRID_LINKED);
    grid_set(slot, 1);                          /* 0x462920 links every mover again */
}

/* ---- subactors ---------------------------------------------------------- */

/* Last pass of Actor_TickEntities 0x402b80 (decomp 1433-1460): a subactor sits at its
 * offset in the parent's yaw frame and shares its velocity. A dead parent leaves the
 * child where it is (retail prints "Inactive subactor parent"). */
static void subactor_follow(Entity *e)
{
    const Entity *p = live(geti(e, ENTITY_O_SPAWNER));
    float         c, s, fwd, side, vel[3];

    if (p == NULL)
        return;
    c    = cosf(getf(p, ENTITY_O_YAW));
    s    = sinf(getf(p, ENTITY_O_YAW));
    fwd  = getf(e, O_SUB_OFFSET);
    side = getf(e, O_SUB_OFFSET + 4u);
    Entity_SetOrigin(e, getf(p, ENTITY_O_ORIGIN_X) + fwd * c + side * s,
                     getf(p, ENTITY_O_ORIGIN_Y) + fwd * s - side * c,
                     getf(p, ENTITY_O_ORIGIN_Z) + getf(e, O_SUB_OFFSET + 8u));
    setf(e, ENTITY_O_YAW, getf(e, O_SUB_YAW) + getf(p, ENTITY_O_YAW));
    Entity_GetVelocity(p, vel);
    Entity_SetVelocity(e, vel[0], vel[1], vel[2]);
}

/* 0x402f10 (decomp 1477): push the child on the parent's chain. A child that is already
 * someone's subactor is first taken out of that chain (PORT GUARD: retail would leave
 * the two chains sharing a tail). */
static void subactor_unchain(int slot)
{
    Entity *e = live(slot), *p;
    int     guard;

    if (e == NULL)
        return;
    p = live(geti(e, ENTITY_O_SPAWNER));
    for (guard = 0; p != NULL && guard < ENTITY_MAX_SLOTS; guard++) {
        int next = geti(p, O_SUB_NEXT);
        if (next == slot) {
            seti(p, O_SUB_NEXT, geti(e, O_SUB_NEXT));
            break;
        }
        p = (next >= 0) ? live(next) : NULL;
    }
    seti(e, O_SUB_NEXT, -1);
    Entity_AndFlags(e, ~F_SUBACTOR);
}

static void subactor_link(int parent, int child)
{
    Entity *p = live(parent), *c = live(child);

    if (p == NULL || c == NULL || p == c)
        return;
    if (Entity_HasFlag(c, F_SUBACTOR))
        subactor_unchain(child);
    seti(c, ENTITY_O_SPAWNER, parent);
    Entity_OrFlags(c, F_SUBACTOR);
    seti(c, O_SUB_NEXT, geti(p, O_SUB_NEXT));
    seti(p, O_SUB_NEXT, child);
}

/* ---- animation ---------------------------------------------------------- */

static int state_start(int state)
{
    int start = -1;

    (void)Seq_StartFrameForState(state, &start);
    return start;
}

/* `start` of the new state plus its deadline: duration * speed + now + up to 0.127 s of
 * jitter, so identical props do not animate in step. */
static void state_enter(Entity *e, int start)
{
    SeqFrame f;

    seti(e, ENTITY_O_UNION_08, start);
    if (Seq_FrameAt(start, &f))
        setf(e, ENTITY_O_ANIM_END,
             f.duration * getf(e, ENTITY_O_ANIM_SPEED) + World_Time(S.world) +
                 (float)(int)PcodePrims_Rand() * SEQ_JITTER);
}

/* mode -1: SEQ_SetNextState (decomp 103544), nothing when the state is unchanged.
 * PCODE_SEQ_FORCE: SEQ_SetState (103514), restarts regardless.
 * PCODE_SEQ_MATCH: SEQ_SetStateAtEquivFrame (103574), same offset, same deadline. */
static void anim_set(int slot, int state, int mode)
{
    Entity *e = live(slot);
    int     cur, start;

    if (e == NULL || S.world == NULL || Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ))
        return;                                                      /* PD-WE5 */
    start = state_start(state);
    if (start < 0)
        return;
    cur = geti(e, ENTITY_O_STATE);
    if (state == cur && mode != PCODE_SEQ_FORCE)
        return;
    if (mode == PCODE_SEQ_MATCH) {
        int      steps = geti(e, ENTITY_O_UNION_08) - state_start(cur), frame = start;
        SeqFrame f;
        if (steps > Seq_FrameCount())
            steps = Seq_FrameCount();
        for (; steps > 0; steps--) {
            frame = Seq_FrameAt(frame, &f) ? f.next : -1;
            if (frame < 0)
                frame = start;
        }
        seti(e, ENTITY_O_UNION_08, frame);
    }
    if (state != cur) {
        seti(e, ENTITY_O_STATE_PREV, cur);
        seti(e, ENTITY_O_STATE, state);
    }
    if (mode != PCODE_SEQ_MATCH)
        state_enter(e, start);
    S.stats.animStates++;
}

/* The loader's sprtype -> message table, DAT_00517fd0; anything past it is no event. */
static int event_message(int sprType)
{
    static const uint8_t map[15] = { 0, 72, 73, 74, 75, 76, 77, 78,
                                     8, 9, 10, 11, 12, 13, 14 };
    return (sprType >= 0 && sprType < 15) ? map[sprType] : 0;
}

static int animation_due(const Entity *e, float now)
{
    return e != NULL && S.world != NULL && !Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ) &&
           geti(e, ENTITY_O_ANGLE_DIRTY) < 5 && getf(e, ENTITY_O_ANIM_END) > 0.0f &&
           !(getf(e, ENTITY_O_ANIM_END) > now) && Seq_IsLoaded();
}

/* SEQ_AdvanceAnimation 0x475c70 (decomp 103761). While the deadline has passed: post the
 * EXPIRING frame's event and sound, step to the next frame, apply that frame's flag
 * bits and extend the deadline. A chain end posts 7 and parks the actor (deadline -1). */
static int advance_animation(int slot, float now)
{
    Entity *e = live(slot);
    int     entered = 0;

    /* PORT GUARD: a ring of zero-duration frames would never leave this loop. */
    while (entered < ANIM_GUARD) {
        SeqFrame f;
        int      next;
        int      state  = geti(e, ENTITY_O_STATE);
        int      frame  = geti(e, ENTITY_O_UNION_08);
        int      start  = state_start(state);
        float    offset = (float)(frame - (start < 0 ? 0 : start));
        int      msg;

        if (!Seq_FrameAt(frame, &f)) {      /* PORT GUARD: cursor outside the table */
            setf(e, ENTITY_O_ANIM_END, -1.0f);
            return entered;
        }
        msg = event_message(f.sprType);
        if (msg != 0)
            (void)World_PostMessage(S.world, slot, msg, (float)state, offset, -1.0f, -1.0f);
        if (f.soundIndex >= 0)
            (void)World_PostMessage(S.world, slot, 1, (float)f.soundIndex, offset, -1.0f,
                                    -1.0f);
        next = f.next;
        if (next < 1 || !Seq_FrameAt(next, &f)) {
            (void)World_PostMessage(S.world, slot, 7, (float)state, offset, -1.0f, -1.0f);
            setf(e, ENTITY_O_ANIM_END, -1.0f);
            return entered;
        }
        seti(e, ENTITY_O_UNION_08, next);                /* f = the frame entered */
        if (f.flags & 0x01u) Entity_OrFlags(e, 0x200u);
        if (f.flags & 0x08u) Entity_AndFlags(e, ~0x200u);
        if (f.flags & 0x02u) Entity_OrFlags(e, 0x400000u);
        if (f.flags & 0x10u) Entity_AndFlags(e, ~0x400000u);
        if (f.flags & 0x04u) Entity_OrFlags(e, 0x200u);
        if (f.flags & 0x20u) Entity_AndFlags(e, ~0x200u);
        entered++;
        if (f.duration != 0.0f)
            setf(e, ENTITY_O_ANIM_END, getf(e, ENTITY_O_ANIM_END) +
                                           getf(e, ENTITY_O_ANIM_SPEED) * f.duration);
        if (now < getf(e, ENTITY_O_ANIM_END))
            return entered;
    }
    return entered;
}

int WorldEffects_AdvanceAnimation(int slot, float now)
{
    int was, n;

    if (!animation_due(live(slot), now))    /* nearly always: not worth reading the clock for */
        return 0;
    was = Prof_Enter(PROF_EFFECTS);
    n = advance_animation(slot, now);
    Prof_Leave(was);
    return n;
}

/* ---- prim callbacks ----------------------------------------------------- */

static int cb_actor_grid(void *user, int slot, int link)
{ (void)user; grid_set(slot, link); return 0; }
static void cb_grid_link(void *user, int slot, int link)
{ (void)user; grid_set(slot, link); }

static int cb_set_anim(void *user, int slot, int state)
{ (void)user; anim_set(slot, state, -1); return 0; }
static void cb_seq_state(void *user, int slot, int state, int mode)
{ (void)user; anim_set(slot, state, mode); }

/* One callback serves linkSubactor(actor, child, 0,0,0) and offsetSubactor(actor, 0, x,
 * y,z), so linkSubactor(actor, 0) is indistinguishable from a zero offset. A child of 0
 * is read as an offset: slot 0 is the last one the allocator hands out. */
static int cb_subactor(void *user, int actor, int child, float dx, float dy, float dz)
{
    (void)user;
    if (child > 0) {
        subactor_link(actor, child);
    } else if (child == 0) {                                /* 0x402fe0 */
        Entity *e = live(actor);
        if (e != NULL) {
            setf(e, O_SUB_OFFSET, dx);
            setf(e, O_SUB_OFFSET + 4u, dy);
            setf(e, O_SUB_OFFSET + 8u, dz);
        }
    }
    return 0;
}

static int cb_create_like(void *user, int source)
{
    const Entity *s = live(source);
    float         o[3], a[3];

    (void)user;
    if (s == NULL)
        return -1;
    Entity_GetOrigin(s, o);
    Entity_GetAngles(s, a);
    source = Entity_Spawn(S.pool, o[0], o[1], o[2], a[0], a[1], a[2]);
    if (source >= 0) {
        /* 0x401370 stamps next-think with the clock; dupspawn then overwrites it. */
        setf(Entity_At(S.pool, source), ENTITY_O_NEXT_THINK,
             (S.world != NULL) ? World_Time(S.world) : 0.0f);
    }
    return source;
}

static void cb_link_poly(void *user, int slot)
{
    const Entity *e = live(slot);
    (void)user;
    if (e != NULL)
        poly_link(e, 0);
}

static void cb_poly_texture(void *user, int slot, int id)
{
    const Entity *e = live(slot);
    (void)user; (void)id;                       /* already stored at +0x1b8 */
    if (e != NULL)
        poly_texture(e);
}

static int cb_actor_by_key(void *user, int kvIndex, const char *key)
{
    const MapKeyValuePair *want;
    int                    slot, k;

    (void)user;
    if (S.map == NULL || S.pool == NULL || kvIndex < 0)
        return -1;
    want = Map_FindKey(S.map, (uint32_t)kvIndex, key);
    if (want == NULL)
        return -1;
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        const Entity        *e = live(slot);
        const MapWorldActor *wa;
        int32_t              kv = (e != NULL) ? Entity_KVIndex(e) : -1;

        if (kv < 0 || (uint32_t)kv >= S.map->worldActorCount)
            continue;
        wa = &S.map->worldActors[kv];
        for (k = 0; k < wa->kvCount; k++) {
            int32_t i = wa->kvIndices[k];
            if (i >= 0 && (uint32_t)i < S.map->kvCount &&
                name_eq(S.map->kvpairs[i].key, "name", MAP_KV_LEN) &&
                name_eq(S.map->kvpairs[i].value, want->value, MAP_KV_LEN))
                return slot;
        }
    }
    return -2;
}

/* 0x475ed0 (decomp 103863): rest of this frame, then every later frame until the chain
 * ends or comes back to this one. The walk is bounded (PORT GUARD: a ring that skips the
 * current frame would never end). */
static float cb_anim_remaining(void *user, int slot)
{
    const Entity *e = live(slot);
    SeqFrame      f;
    float         left;
    int           here, i, guard;

    (void)user;
    if (e == NULL || S.world == NULL || Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ))
        return 0.0f;
    left = getf(e, ENTITY_O_ANIM_END) - World_Time(S.world);
    if (left < 0.0f)
        left = 0.0f;
    here = geti(e, ENTITY_O_UNION_08);
    if (!Seq_IsLoaded() || !Seq_FrameAt(here, &f))
        return left;
    for (i = f.next, guard = Seq_FrameCount(); i >= 0 && i != here && guard > 0; guard--) {
        if (!Seq_FrameAt(i, &f))
            break;
        left += getf(e, ENTITY_O_ANIM_SPEED) * f.duration;
        i = f.next;
    }
    return left;
}

static int cb_texture_by_key(void *user, int kvIndex, const char *key)
{
    const MapKeyValuePair *kv = (S.map != NULL && kvIndex >= 0)
                                    ? Map_FindKey(S.map, (uint32_t)kvIndex, key) : NULL;
    (void)user;
    return (kv != NULL) ? map_texture(kv->value) : -1;
}

static float wire_short(float v)
{
    if (!(v >= -2147483648.0f && v < 2147483648.0f))
        return 0.0f;
    return (float)(int16_t)(uint16_t)((uint32_t)(int32_t)lrintf(v) & 0xffffu);
}

/* 0x478e40 (decomp 106129): retail sends net message 0x26 to every player who could see
 * the effect. The local client is always "near", so the request goes straight to the
 * particle pool, after the same narrowing the wire applies: ids to a byte, the position
 * (and a class-1 vector) to rounded int16. */
static void cb_particle(void *user, const PcodeParticleRequest *r)
{
    int   type = r->type & 0xff, kind = Ren_ParticleClassify(type), i, rc;
    float pos[3], vec[3];

    (void)user;
    for (i = 0; i < 3; i++) {
        pos[i] = wire_short(r->pos[i]);
        vec[i] = (kind == 0) ? 0.0f : (kind == 1) ? wire_short(r->vec[i]) : r->vec[i];
    }
    if (g_tap != NULL)
        g_tap(type, r->sub & 0xff, pos, r->f, kind, vec);
    S.stats.particleRequests++;
    S.stats.particleByType[type]++;
    if (S.particles == NULL)
        return;
    rc = Ren_ParticleSpawn(S.particles, type, r->sub & 0xff, pos, r->f, kind, vec);
    if (rc == REN_PARTICLE_SPAWNED)
        S.stats.particleSpawned++;
    else if (rc == REN_PARTICLE_CASE_UNPINNED)
        S.stats.particleUnported++;
}

/* ---- drawing ------------------------------------------------------------ */

/*
 * Where a brush goes in the collected list. The list is a subsequence of the BSP emission
 * order (world_walk, render/world/world.c): at every node the child on the eye's side, the
 * node's own faces, the other child; with the eye within WORLD_SIDE_EPS of the plane, or no
 * plane, the back child comes first. A brush is drawn when the walk reaches the leaf that
 * holds the centre of its box. That leaf's place in the list is found by bisection, since a
 * listed face can be ordered against the leaf by climbing from the node that lists it to the
 * first node on the leaf's own path.
 */
typedef struct MergePoly {
    uint32_t pi;
    int      slot, node, back;      /* the leaf: child slot `back` of `node` */
    int      at;                    /* faces of the list that come before it */
} MergePoly;

static int eye_front_first(const Map *map, int node, const float eye[3])
{
    int pn = map->bspNodes[node].planeNum;

    return pn >= 0 && (uint32_t)pn < map->planeCount &&
           dot3(map->planes[pn].normal, eye) - map->planes[pn].dist > WORLD_SIDE_EPS;
}

/* The next node on the way down to point `c`; *back says which child that is. */
static int merge_step(const Map *map, int node, const float c[3], int *back)
{
    const MapBspNode *n = &map->bspNodes[node];

    *back = n->planeNum >= 0 && (uint32_t)n->planeNum < map->planeCount &&
            dot3(map->planes[n->planeNum].normal, c) < map->planes[n->planeNum].dist;
    return *back ? n->childBack : n->childFront;
}

static void merge_centre(uint32_t pi, float c[3])
{
    const float *lo = &S.map->polyobjMins[pi * 3u], *hi = &S.map->polyobjMaxs[pi * 3u];
    int          k;

    for (k = 0; k < 3; k++)
        c[k] = 0.5f * (lo[k] + hi[k]);
}

/* The leaf that holds the centre of brush `pi`, as node * 2 + back. The tree is a hundred
 * levels deep in places and most brushes stand still, so the answer is kept. */
static int merge_leaf(const Map *map, uint32_t pi)
{
    Poly *p = &S.polys[pi];
    float c[3];
    int   depth, node = 0, back = 0;

    merge_centre(pi, c);
    if (p->leaf >= 0 && c[0] == p->leafAt[0] && c[1] == p->leafAt[1] && c[2] == p->leafAt[2])
        return p->leaf;
    for (depth = 0; depth < WORLD_MAX_DEPTH; depth++) {
        int child = merge_step(map, node, c, &back);

        if (child < 0 || (uint32_t)child >= map->bspCount)
            break;
        node = child;
    }
    memcpy(p->leafAt, c, sizeof c);
    p->leaf = node * 2 + back;
    return p->leaf;
}

/* Climb from the leaf to the root. With `mark`, nodeSide[] of every node passed becomes 1
 * (front) or 2 (back) for the child on the path; with `mark` 0 it is cleared again. */
static void merge_path(const Map *map, const MergePoly *m, int mark)
{
    int node = m->node, side = m->back, up;

    for (;; node = up) {
        S.nodeSide[node] = (int8_t)(mark ? 1 + side : 0);
        up = S.nodeParent[node];
        if (up < 0)
            break;
        side = map->bspNodes[up].childFront != node;
    }
}

/* Does the walk list face `f` before it reaches the leaf whose path is marked? */
static int merge_before(const Map *map, const MapFace *f, const float eye[3])
{
    ptrdiff_t fi = f - map->faces;
    int       node, from = -1, side, front;

    if (fi < 0 || (size_t)fi >= map->faceCount || (node = S.faceNode[fi]) < 0)
        return 0;
    while (S.nodeSide[node] == 0) {
        from = node;
        node = S.nodeParent[node];
        if (node < 0)
            return 0;                       /* not under the root: listed by nobody */
    }
    side  = S.nodeSide[node] - 1;           /* the leaf is under child `side` */
    front = eye_front_first(map, node, eye);
    if (from >= 0)                          /* the face is under the other child */
        return (map->bspNodes[node].childFront == from) == front;
    return side == front;                   /* the node's own list: first child < it < second */
}

/* Is leaf a reached before leaf b? In one leaf the higher slot comes first. */
static int merge_first(const Map *map, const MergePoly *a, const MergePoly *b,
                       const float eye[3])
{
    float ca[3], cb[3];
    int   node = 0, depth;

    if (a->at != b->at)
        return a->at < b->at;
    if (a->node == b->node && a->back == b->back)
        return a->slot > b->slot;
    merge_centre(a->pi, ca);
    merge_centre(b->pi, cb);
    for (depth = 0; depth < WORLD_MAX_DEPTH; depth++) {
        int ba, bb, child = merge_step(map, node, ca, &ba);

        (void)merge_step(map, node, cb, &bb);
        if (ba != bb)
            return (ba == 0) == eye_front_first(map, node, eye);
        if (child < 0 || (uint32_t)child >= map->bspCount)
            break;
        node = child;
    }
    return a->slot > b->slot;
}

/* Faces of one brush that look at the eye, nearest first (`sorted`) or as they come, written to `out` (room
 * for `max`). */
static int merge_poly(uint32_t pi, const float eye[3], WorldFace *out, int max, int sorted)
{
    const MapPolyobj *po = &S.map->polyobjs[pi];
    const Ren_Vec3    cam = { eye[0], eye[1], eye[2] };
    int               i, n = 0;

    for (i = 0; i < po->faceCount && n < max; i++) {
        const MapFace *f = &S.map->faces[po->startFace + i];
        WorldFace      w;
        float          side;
        int            k;

        if ((f->flags & WORLD_EMIT_SKIP_MASK) != 0u || f->textureId == WORLD_NO_TEXTURE ||
            f->vertexCount < 3u || (int)f->vertexCount > WORLD_MAX_FACE_VERTICES)
            continue;
        side = dot3(f->plane->normal, eye) - f->plane->dist;
        if ((f->flags & MAP_FF_DISAGREE) != 0u)
            side = -side;
        if (side <= 0.0f)
            continue;                                   /* facing away */
        memset(&w, 0, sizeof w);
        w.face = f;
        w.brush = 1u;
        w.dist = sorted ? World_FaceDistance(&cam, f) : 0.0f;
        w.translucent = (f->flags & WORLD_EMIT_TRANS_MASK) != 0u &&
                        (f->flags & WORLD_FF_FLATSHADE) == 0u;
        for (k = n++; sorted && k > 0 && out[k - 1].dist > w.dist; k--)
            out[k] = out[k - 1];
        out[k] = w;
    }
    return n;
}

/* Is the brush of this entity to be seen, and which is it? */
static int merge_shown(const Map *map, const Entity *e, int slot, const Ren_Vec3 *cam, int *pi)
{
    const uint32_t fl = Entity_Flags(e);

    return (fl & (ENTITY_FLAG_IN_USE | ENTITY_FLAG_POLYOBJ)) == (ENTITY_FLAG_IN_USE | ENTITY_FLAG_POLYOBJ) &&
           ((fl & F_HIDDEN) == 0u || (fl & F_HIDDEN_BUT) != 0u) && poly_of(e, pi) != NULL &&
           S.polys[*pi].owner == slot &&
           World_BoxVisible(cam, &map->polyobjMins[*pi * 3], &map->polyobjMaxs[*pi * 3]);
}

int WorldEffects_PolyFaces(const Map *map, const float eye[3], void *worldFaces, int max)
{
    WorldFace       *out = (WorldFace *)worldFaces;
    static MergePoly poly[ENTITY_MAX_SLOTS];
    const Ren_Vec3   cam = { eye[0], eye[1], eye[2] };
    int              slot, polys = 0, i, k, n = 0, pi;

    if (map == NULL || map != S.map || S.polys == NULL || S.pool == NULL)
        return 0;
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        MergePoly m;
        int       more, clear = 0;

        if (!merge_shown(map, Entity_ConstAt(S.pool, slot), slot, &cam, &pi))
            continue;
        more = merge_poly((uint32_t)pi, eye, out + n, max - n, 0);
        for (i = 0; i < more; i++)
            clear |= out[n + i].translucent;
        if (!clear) {
            n += more;
            continue;
        }
        memset(&m, 0, sizeof m);
        m.pi = (uint32_t)pi;
        m.slot = slot;
        m.back = merge_leaf(map, m.pi);
        m.node = m.back / 2;
        m.back &= 1;
        for (k = polys++; k > 0 && merge_first(map, &m, &poly[k - 1], eye); k--)
            poly[k] = poly[k - 1];
        poly[k] = m;
    }
    for (i = 0; i < polys; i++)
        n += merge_poly(poly[i].pi, eye, out + n, max - n, 1);
    return n;
}

int WorldEffects_MergePolyFaces(const Map *map, const float eye[3], void *worldFaces,
                                int count, int max)
{
    static MergePoly poly[ENTITY_MAX_SLOTS];
    WorldFace *faces = (WorldFace *)worldFaces;
    int        slot, polys = 0, i, k, in = 0, out;

    if (map == NULL || map != S.map || S.polys == NULL || S.nodeSide == NULL ||
        S.pool == NULL || faces == NULL || eye == NULL || count < 0)
        return count;
    if (max > (int)map->faceCount)
        max = (int)map->faceCount;
    if (count > max)
        return count;
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        const Entity  *e = Entity_ConstAt(S.pool, slot);
        const Ren_Vec3 cam = { eye[0], eye[1], eye[2] };
        MergePoly      m;
        int            pi, lo, hi;

        if (!merge_shown(map, e, slot, &cam, &pi))
            continue;
        m.pi = (uint32_t)pi;
        m.slot = slot;
        m.back = merge_leaf(map, m.pi);
        m.node = m.back / 2;
        m.back &= 1;
        merge_path(map, &m, 1);
        for (lo = 0, hi = count; lo < hi;) {
            int mid = (lo + hi) / 2;

            if (merge_before(map, faces[mid].face, eye))
                lo = mid + 1;
            else
                hi = mid;
        }
        m.at = lo;
        merge_path(map, &m, 0);
        for (k = polys++; k > 0 && merge_first(map, &m, &poly[k - 1], eye); k--)
            poly[k] = poly[k - 1];
        poly[k] = m;
    }
    if (polys == 0)
        return count;
    in = out = poly[0].at;                  /* everything before the first brush stays */
    for (i = 0; i < polys; i++) {
        for (; in < poly[i].at && out < max; in++)
            S.faceScratch[out++] = faces[in];
        out += merge_poly(poly[i].pi, eye, &S.faceScratch[out], max - out, 1);
    }
    for (; in < count && out < max; in++)
        S.faceScratch[out++] = faces[in];
    memcpy(&faces[poly[0].at], &S.faceScratch[poly[0].at],
           (size_t)(out - poly[0].at) * sizeof *faces);
    return out;
}

/* ---- lifecycle ---------------------------------------------------------- */

void WorldEffects_OnDestroy(int slot)
{
    Entity *e = live(slot);
    int     pi, guard;
    Poly   *p;

    if (e == NULL)
        return;
    if (Entity_HasFlag(e, F_SUBACTOR)) {
        subactor_unchain(slot);
    } else {
        int child = geti(e, O_SUB_NEXT);
        for (guard = 0; child >= 0 && guard < ENTITY_MAX_SLOTS; guard++) {
            Entity *c = live(child);
            int     next;
            if (c == NULL || c == e)
                break;
            next = geti(c, O_SUB_NEXT);
            World_ClearMessages(S.world, child);
            Entity_Destroy(S.pool, child);
            child = next;
        }
        seti(e, O_SUB_NEXT, -1);
    }
    p = poly_of(e, &pi);
    if (p != NULL && p->owner == slot) {
        p->owner = -1;
        poly_retire((uint32_t)pi, 1);
        S.stats.polyRetired++;
        for (guard = 0; guard < ENTITY_MAX_SLOTS; guard++)  /* riders lose their floor */
            if (geti(&S.pool->slots[guard], ENTITY_O_1B4) == slot)
                seti(&S.pool->slots[guard], ENTITY_O_1B4, -1);
    }
    Entity_AndFlags(e, ~ENTITY_FLAG_GRID_LINKED);
}

/* The second loop of 0x402b80 (line 1396): every brush, in slot order. World_Tick calls it
 * between the scripts and the other actors. */
static void brushes_move(float dt)
{
    uint32_t i;
    int      slot;

    for (i = 0; S.polys != NULL && i < S.map->polyobjCount; i++) {
        Poly         *p = &S.polys[i];
        const Entity *e = (p->block != NULL && p->owner >= 0) ? live(p->owner) : NULL;
        if (p->block != NULL && p->owner >= 0 && (e == NULL || poly_of(e, NULL) != p)) {
            p->owner = -1;                      /* died without WorldEffects_OnDestroy */
            poly_retire(i, 1);
            S.stats.polyRetired++;
        }
    }
    /* No script runs here and only brushes and those they push move, so the mover's list of who
     * can be pushed holds from one brush to the next. */
    WorldCollide_ListsDrop();
    WorldCollide_ListsKeep(1);
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        Entity *e = live(slot);
        Poly   *p = (e != NULL) ? poly_of(e, NULL) : NULL;
        if (p == NULL)
            continue;
        if (p->owner < 0) {                     /* never initialised, or a new owner */
            (void)poly_claim(slot, e);
            WorldCollide_ListsDrop();
        }
        if (p->owner != slot)
            continue;
        if (dt > 0.0f)
            poly_move(slot, e, dt);
        poly_link(e, 0);
        poly_texture(e);
    }
    WorldCollide_ListsKeep(0);
    WorldCollide_ListsDrop();
}

static void brushes_hook(World *world, float dt)
{
    if (S.pool == NULL || world != S.world)
        return;
    brushes_move(dt);
    if (dt > 0.0f)
        S.brushesDone = 1;
}

void WorldEffects_Tick(float dt)
{
    int slot;

    if (S.pool == NULL)
        return;
    if (!S.brushesDone)                 /* no World_Tick before this: a level start, a test */
        brushes_move(dt);
    if (dt > 0.0f)
        S.brushesDone = 0;
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        Entity *e = live(slot);
        if (e != NULL && Entity_HasFlag(e, F_SUBACTOR))
            subactor_follow(e);
    }
    grid_upkeep();
}

/* Who is in the grid is the host's to say: his flag came with the actor. Here only the order of linking is kept. */
static void grid_follow(int slot)
{
    Entity *e = live(slot);

    if (e == NULL) {
        S.wasLive[slot] = 0u;
        return;
    }
    if (Entity_HasFlag(e, F_SUBACTOR))
        Entity_AndFlags(e, ~ENTITY_FLAG_GRID_LINKED);
    else if (Entity_HasFlag(e, ENTITY_FLAG_GRID_LINKED) && S.pool->linkedAt[slot] <= S.linkClock &&
             (!S.wasLive[slot] || getf(e, ENTITY_O_ORIGIN_X) != S.lastPos[slot][0] || getf(e, ENTITY_O_ORIGIN_Y) != S.lastPos[slot][1]))
        Entity_Linked(S.pool, slot);
    grid_note(slot, e);
}

void WorldEffects_Follow(const uint16_t *slot, int count, int all)
{
    int i;

    if (S.pool == NULL)
        return;
    if (all) {
        brushes_move(0.0f);
        for (i = 0; i < ENTITY_MAX_SLOTS; i++)
            grid_follow(i);
    }
    for (i = 0; i < count && !all; i++) {
        Entity *e = live(slot[i]);
        Poly   *p = e != NULL ? poly_of(e, NULL) : NULL;

        if (p != NULL && p->owner == (int)slot[i]) {
            poly_link(e, 0);
            poly_texture(e);
        }
        grid_follow(slot[i]);
    }
    S.linkClock = S.pool->linkClock;
}

const WorldEffectsStats *WorldEffects_Stats(void) { return &S.stats; }

void WorldEffects_Uninstall(void)
{
    uint32_t i;
    int      slot;

    if (S.world != NULL && S.world->brushFn == brushes_hook)
        S.world->brushFn = NULL;
    PcodePrims_SetActorGridProvider(NULL, NULL);
    PcodePrims_SetSetAnimProvider(NULL, NULL);
    PcodePrims_SetSubactorProvider(NULL, NULL);
    PcodePrimsMotion_SetProvider(NULL, NULL);
    for (i = 0; S.polys != NULL && i < S.map->polyobjCount; i++)
        poly_restore(i);
    for (slot = 0; S.pool != NULL && slot < ENTITY_MAX_SLOTS; slot++)
        Entity_AndFlags(&S.pool->slots[slot], ~ENTITY_FLAG_GRID_LINKED);
    PAL_Mem_Free(S.polys);
    PAL_Mem_Free(S.faceScratch);
    PAL_Mem_Free(S.nodeParent);
    PAL_Mem_Free(S.faceNode);
    PAL_Mem_Free(S.nodeSide);
    memset(&S, 0, sizeof S);
}

/* Who lists each face, and who is above each node (for merge_before). */
static void merge_index(const Map *map)
{
    uint32_t i;
    int      k, run;

    memset(S.nodeParent, 0xff, (size_t)map->bspCount * sizeof *S.nodeParent);
    memset(S.faceNode, 0xff, (size_t)map->faceCount * sizeof *S.faceNode);
    for (i = 0; i < map->bspCount; i++) {
        const MapBspNode *n = &map->bspNodes[i];
        const int         first[2] = { n->countA, n->countC };
        const int         num[2]   = { n->countB, n->countD };
        const int         child[2] = { n->childFront, n->childBack };

        for (run = 0; run < 2; run++) {
            for (k = first[run]; k < first[run] + num[run]; k++)
                if (k >= 0 && (uint32_t)k < map->faceCount)
                    S.faceNode[k] = (int32_t)i;
            if (child[run] > 0 && (uint32_t)child[run] < map->bspCount)
                S.nodeParent[child[run]] = (int32_t)i;
        }
    }
}

static int install_map(Map *map)
{
    uint32_t i;

    if (map->polyobjCount == 0u || map->polyobjMins == NULL || map->polyobjMaxs == NULL)
        return 0;
    S.polys = (Poly *)PAL_Mem_Alloc((size_t)map->polyobjCount * sizeof *S.polys);
    if (S.polys == NULL)
        return -1;
    for (i = 0; i < map->worldActorCount; i++) {
        int32_t pi = map->worldActors[i].polyIndex;
        if (pi >= 0 && (uint32_t)pi < map->polyobjCount &&
            poly_prepare((uint32_t)pi, i) != 0)
            return -1;
    }
    if (map->bspCount != 0u && map->bspNodes != NULL) {
        S.nodeParent = (int32_t *)PAL_Mem_Alloc((size_t)map->bspCount * sizeof(int32_t));
        S.faceNode = (int32_t *)PAL_Mem_Alloc((size_t)map->faceCount * sizeof(int32_t));
        S.nodeSide = (int8_t *)PAL_Mem_Alloc((size_t)map->bspCount);
        S.faceScratch = (WorldFace *)PAL_Mem_Alloc((size_t)map->faceCount * sizeof(WorldFace));
        if (S.nodeParent == NULL || S.faceNode == NULL || S.nodeSide == NULL ||
            S.faceScratch == NULL)
            return -1;
        merge_index(map);
    }
    return 0;
}

void WorldEffects_SetTap(WorldEffectsTap tap) { g_tap = tap; }

int WorldEffects_Install(World *world, Map *map, EntityPool *pool,
                         Ren_ParticlePool *particles)
{
    static const PcodeMotionProvider provider = {
        cb_create_like, cb_grid_link, cb_link_poly, cb_poly_texture,
        cb_seq_state, cb_actor_by_key, cb_anim_remaining, cb_texture_by_key, cb_particle
    };
    int slot;

    WorldEffects_Uninstall();
    S.world = world;
    if (world != NULL)
        world->brushFn = brushes_hook;
    S.map = map;
    S.pool = pool;
    S.particles = particles;
    if (map != NULL && install_map(map) != 0) {
        PAL_Log("WORLD: effects provider out of memory, not installed");
        WorldEffects_Uninstall();
        return -1;
    }
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        Entity *e = live(slot);
        if (e != NULL && poly_of(e, NULL) != NULL)
            (void)poly_claim(slot, e);
    }
    grid_upkeep();
    PcodePrims_SetActorGridProvider(cb_actor_grid, NULL);
    PcodePrims_SetSetAnimProvider(cb_set_anim, NULL);
    PcodePrims_SetSubactorProvider(cb_subactor, NULL);
    PcodePrimsMotion_SetProvider(&provider, NULL);
    return 0;
}
