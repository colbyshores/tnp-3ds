/*
 * world.c — BSP world-face collection. See world.h for the evidence chain; the
 * comments here mark each line against the routine it reproduces.
 *
 * Routines ported:
 *   R_RenderWorld          0x483230   entry: reset state, walk node 0
 *   R_RecursiveWorldNode   0x483000   side test, child order, list emission, stop
 *   R_SetFaceTexScale      0x482990   the side test itself (computed here from
 *                                     camPos instead of cached in plane scratch)
 *   R_EmitFace             0x48d740   flags & 0x11000, translucent defer
 *   R_DrawFace head        0x48d890   vertexCount / textureId rejects, face cap
 *
 * NOT ported (each is a cull owned elsewhere or unpinned — world/README.md):
 *   R_PVSCheck             0x482ee0   PVS/portal reject (visible-set lane)
 *   R_DrawFaceZRange       0x482b30   node Z-range cull
 *   R_DrawFaceZRangeSmall  0x482d50   node Z-range cull, small-subtree variant
 *   plane scratch bits 0x02/0x04      child-skip cull (PD-W4)
 *   R_FrustumRejectFace    0x48f460   per-face frustum reject (projection lane)
 *
 * No libc beyond sqrtf/fabsf, which are single instructions on the target FPUs.
 *
 * Provenance: spec-derived (GPL v2 posture), see world.h.
 */
#include "world.h"

#include <math.h>
#include <stddef.h>

/* The culling reads a box as six consecutive floats. */
_Static_assert(offsetof(MapFace, maxs) == offsetof(MapFace, mins) + 3 * sizeof(float) &&
               offsetof(MapBspNode, maxs) == offsetof(MapBspNode, mins) + 3 * sizeof(float),
               "mins and maxs must be adjacent");

/* ------------------------------------------------------------------ */
/* State                                                               */
/* ------------------------------------------------------------------ */

/* Counters for the last call (the original's DAT_006b61cc / DAT_006b61d4 /
 * DAT_006b61d8 equivalents). File-static and zeroed field by field: a struct
 * assignment or memset would put a libc call in an engine object. */
static World_Stats g_stats;

static void stats_reset(void)
{
    g_stats.nodesVisited       = 0;
    g_stats.nodesWithoutPlane  = 0;
    g_stats.leafChildren       = 0;
    g_stats.badChildren        = 0;
    g_stats.facesExamined      = 0;
    g_stats.facesEmitted       = 0;
    g_stats.opaqueEmitted      = 0;
    g_stats.translucentEmitted = 0;
    g_stats.skipMask           = 0;
    g_stats.noTexture          = 0;
    g_stats.tooManyVerts       = 0;
    g_stats.tooFewVerts        = 0;
    g_stats.badFaceIndex       = 0;
    g_stats.droppedTransFull   = 0;
    g_stats.truncatedByCap     = 0;
    g_stats.truncatedByOutput  = 0;
    g_stats.stoppedByNodeCap   = 0;
    g_stats.stoppedByDepth     = 0;
    g_stats.maxDepth           = 0;
}

typedef struct {
    const Map      *map;
    const Ren_Vec3 *cam;
    WorldFace      *out;
    int             max;      /* capacity of out                            */
    int             faceCap;  /* caller's cap, < 0 when unlimited           */
    int             limit;    /* min(max, faceCap) — the stop threshold     */
    int             nodeCap;  /* visits allowed before the cycle guard fires */
    int             depth;    /* current recursion depth                    */
    int             count;    /* entries written so far                     */
    int             stopped;
} World_Ctx;

/* The screen-edge planes of the last collection. A plane is tested at the corner of a box
 * that lies furthest inside it: `far` says, per axis, whether that is maxs (3) or mins (0),
 * as an offset into {mins[3], maxs[3]}. `size` is |n.x| + |n.y| + |n.z|, i.e. how far the
 * plane moves when a box grows by one unit. */
typedef struct {
    int      count;         /* 0 = no culling */
    Ren_Vec3 eye;
    float    n[6][4];
    float    size[6];
    int      far[6][3];
} World_Cull;
static World_Cull g_cull;
static float      g_farLimit;       /* 0 = none */

void World_SetFarLimit(float depth) { g_farLimit = depth; }

/* Which stretch of the last list each node's subtree filled (World_Subtrees). */
static World_Subtree g_sub[WORLD_MAX_SUBTREES];
static int           g_subCount;

/* ------------------------------------------------------------------ */
/* Emission                                                            */
/* ------------------------------------------------------------------ */

float World_FaceDistance(const Ren_Vec3 *camPos, const MapFace *face)
{
    float dx;
    float dy;
    float dz;

    if (camPos == NULL || face == NULL) {
        return 0.0f;
    }
    /* bbox centre, not a vertex centroid: mins/maxs are always present and the
     * original's own per-face culls are bbox-based (R_FrustumRejectFace). */
    dx = (face->mins[0] + face->maxs[0]) * 0.5f - camPos->x;
    dy = (face->mins[1] + face->maxs[1]) * 0.5f - camPos->y;
    dz = (face->mins[2] + face->maxs[2]) * 0.5f - camPos->z;
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

/* The stop flag: R_RenderWorld passes &uStack_4+3 down the whole recursion and
 * every level checks it, so setting it aborts the entire traversal. */
static void world_stop(World_Ctx *c, int reasonCap)
{
    c->stopped = 1;
    if (reasonCap) {
        g_stats.truncatedByCap++;
    } else {
        g_stats.truncatedByOutput++;
    }
}

/* The four planes through the eye and the exact screen edges, plus the eye plane, as
 * inward world-space normals. An unbuilt view (zero basis) culls nothing. */

static void world_cull_setup(World_Cull *c, const Ren_View *v)
{
    float fx, fy, cx, cy, e[6][3];
    int   i, k, count = 5;

    c->count = 0;
    if (v == NULL || v->width <= 0 || v->height <= 0 ||
        (v->forward.x == 0.0f && v->forward.y == 0.0f && v->forward.z == 0.0f))
        return;
    fx = (float) v->width / ((v->vpFov > 0.0f) ? v->vpFov : 1.5f);
    fy = fx * v->aspect;
    cx = v->centreX; cy = v->centreY;        /* edge at -0.5 with centre - 0.5 */
    e[0][0] =  fx; e[0][1] = 0.0f; e[0][2] = cx;
    e[1][0] = -fx; e[1][1] = 0.0f; e[1][2] = (float) v->width - cx;
    e[2][0] = 0.0f; e[2][1] = -fy; e[2][2] = cy;
    e[3][0] = 0.0f; e[3][1] =  fy; e[3][2] = (float) v->height - cy;
    e[4][0] = 0.0f; e[4][1] = 0.0f; e[4][2] = 1.0f;
    if (g_farLimit > 0.0f) {
        e[5][0] = 0.0f; e[5][1] = 0.0f; e[5][2] = -1.0f;
        count = 6;
    }
    for (i = 0; i < count; i++) {
        float *n = c->n[i];
        n[0] = e[i][0] * v->right.x + e[i][1] * v->up.x + e[i][2] * v->forward.x;
        n[1] = e[i][0] * v->right.y + e[i][1] * v->up.y + e[i][2] * v->forward.y;
        n[2] = e[i][0] * v->right.z + e[i][1] * v->up.z + e[i][2] * v->forward.z;
        c->size[i] = fabsf(n[0]) + fabsf(n[1]) + fabsf(n[2]);
        n[3] = -(n[0] * v->origin.x + n[1] * v->origin.y + n[2] * v->origin.z);
        /* rounding margin: the test must never lose a face that covers a pixel edge */
        /* (the eye plane is moved on to where faces begin to be drawn, less a unit) */
        n[3] += 0.01f * c->size[i] + (i == 5 ? g_farLimit : i == 4 ? 1.0f - REN_NEAR_W : 0.0f);
        for (k = 0; k < 3; k++)
            c->far[i][k] = n[k] >= 0.0f ? 3 : 0;
    }
    c->eye = v->origin;
    c->count = count;
}

/*
 * Is the box (mins then maxs, grown by `slack`) wholly outside one of the planes in *mask?
 * A plane with the box wholly inside it is taken out of *mask: nothing within the box needs
 * that plane again. "Inside" asks for a unit to spare, against rounding and the 0.01 the
 * face test grows by.
 */
static int world_box_outside(const World_Cull *c, const float *box, float slack,
                             unsigned *mask)
{
    int i;

    for (i = 0; i < c->count; i++) {
        const float *n = c->n[i];
        const int   *far = c->far[i];
        float        d;

        if ((*mask & (1u << i)) == 0u)
            continue;
        d = n[3] + slack * c->size[i];
        if (d + n[0] * box[far[0]] + n[1] * box[far[1] + 1] + n[2] * box[far[2] + 2] < 0.0f)
            return 1;
        d = n[3] - (slack + 1.0f) * c->size[i];
        if (d + n[0] * box[3 - far[0]] + n[1] * box[4 - far[1]] + n[2] * box[5 - far[2]] > 0.0f)
            *mask &= ~(1u << i);
    }
    return 0;
}

void World_CullView(const Ren_View *v) { world_cull_setup(&g_cull, v); }

int World_BoxVisible(const Ren_Vec3 *eye, const float mins[3], const float maxs[3])
{
    const float box[6] = { mins[0], mins[1], mins[2], maxs[0], maxs[1], maxs[2] };
    unsigned    mask = ~0u;

    if (eye == NULL || g_cull.count == 0 || eye->x != g_cull.eye.x ||
        eye->y != g_cull.eye.y || eye->z != g_cull.eye.z)
        return 1;
    return !world_box_outside(&g_cull, box, 0.01f, &mask);
}

/*
 * R_EmitFace 0x48d740 + the reject head of R_DrawFace 0x48d890, in the order
 * README PD-W5 records. Returns nothing; a rejected face simply is not added.
 */
static void world_emit_face(World_Ctx *c, int faceIndex, unsigned mask)
{
    const Map *map = c->map;
    const MapFace *f;
    WorldFace *slot;
    uint32_t flags;
    int translucent;

    if (faceIndex < 0 || (uint32_t) faceIndex >= map->faceCount) {
        g_stats.badFaceIndex++;
        return;
    }
    f = &map->faces[faceIndex];
    g_stats.facesExamined++;

    flags = f->flags;
    if (mask != 0u && world_box_outside(&g_cull, (const float *) ((const char *) f + offsetof(MapFace, mins)), 0.01f, &mask)) {
        g_stats.facesCulled++;
        return;
    }
    if ((flags & WORLD_EMIT_SKIP_MASK) != 0u) {          /* R_EmitFace */
        g_stats.skipMask++;
        return;
    }
    if (f->textureId == WORLD_NO_TEXTURE) {              /* R_DrawFace */
        g_stats.noTexture++;
        return;
    }
    if ((int) f->vertexCount > WORLD_MAX_FACE_VERTICES) {
        g_stats.tooManyVerts++;
        return;
    }
    if ((int) f->vertexCount < 3) {                      /* port, PD-W5 */
        g_stats.tooFewVerts++;
        return;
    }

    /* R_EmitFace: `if (_DAT_006b828c == 0 && !(flags & 0x10))` guards the whole
     * translucent branch, so an FF_FLATSHADE face is drawn opaque through the
     * full-screen-light rasteriser even when it carries a translucent bit.
     * _DAT_006b828c is the per-frame cshift state and is not this lane's. */
    translucent = ((flags & WORLD_EMIT_TRANS_MASK) != 0u)
               && ((flags & WORLD_FF_FLATSHADE) == 0u);
    if (translucent
        && g_stats.translucentEmitted >= WORLD_MAX_TRANSLUCENT_FACES) {
        g_stats.droppedTransFull++;
        return;
    }

    slot = &c->out[c->count];
    slot->face = f;
    slot->dist = World_FaceDistance(c->cam, f);
    slot->translucent = (uint8_t) translucent;
    slot->brush = 0u;
    c->count++;
    g_stats.facesEmitted++;
    if (translucent) {
        g_stats.translucentEmitted++;
    } else {
        g_stats.opaqueEmitted++;
    }

    /* R_DrawFace face cap: `_DAT_006b842c <= DAT_006b61d4` sets *stop and the
     * face that trips it is not drawn — matching that, the entry that reaches
     * the cap is kept and nothing after it is. */
    if (c->count >= c->limit) {
        if (c->faceCap >= 0 && c->count >= c->faceCap) {
            world_stop(c, 1);
        } else {
            world_stop(c, 0);
        }
    }
}

/* One node face list: `first`/`num` are the runtime shorts described in world.h
 * (agree for the front side, disagree for the back side). The original loops
 * `while (i < num)` from `BSPfaces + first * 0x88` and re-checks the stop flag
 * after every face. */
static void world_emit_list(World_Ctx *c, int first, int num, unsigned mask)
{
    int k;

    for (k = 0; k < num; k++) {
        if (c->stopped) {
            return;
        }
        world_emit_face(c, first + k, mask);
    }
}

/* ------------------------------------------------------------------ */
/* Traversal                                                           */
/* ------------------------------------------------------------------ */

/* `mask`: the screen-edge planes that still cut the enclosing node's box. */
static void world_walk(World_Ctx *c, int index, unsigned mask);

static void world_visit(World_Ctx *c, int index, unsigned mask)
{
    const int first = c->count, sub = g_subCount;

    /* Reserved before the descent, so that the list comes out parents first. */
    if (index >= 0 && sub < WORLD_MAX_SUBTREES)
        g_subCount++;
    world_walk(c, index, mask);
    if (g_subCount > sub) {
        if (c->count - first >= WORLD_MIN_SUBTREE) {
            g_sub[sub].first = first;
            g_sub[sub].count = c->count - first;
            g_sub[sub].box   = (const float *) ((const char *) &c->map->bspNodes[index] +
                                                offsetof(MapBspNode, mins));
        } else {
            g_subCount = sub;               /* its descendants are smaller still */
        }
    }
}

static void world_walk(World_Ctx *c, int index, unsigned mask)
{
    const Map *map = c->map;
    const MapBspNode *n;
    const MapPlane *pl;
    float side;
    int front;
    int back;

    if (c->stopped) {
        return;
    }
    if (index < 0) {
        /* Leaf sentinel. The original tests `child > -1` before every
         * recursion; shipped data uses -1 as the only negative value. */
        g_stats.leafChildren++;
        return;
    }
    if ((uint32_t) index >= map->bspCount) {
        /* Out-of-range child: the original would index past the array. Treat it
         * as a leaf and count it so a bad map is visible instead of fatal. */
        g_stats.badChildren++;
        return;
    }
    if (g_stats.nodesVisited >= c->nodeCap) {
        g_stats.stoppedByNodeCap = 1;
        c->stopped = 1;
        return;
    }
    if (c->depth >= WORLD_MAX_DEPTH) {
        g_stats.stoppedByDepth = 1;
        c->stopped = 1;
        return;
    }

    g_stats.nodesVisited++;
    c->depth++;
    if (c->depth > g_stats.maxDepth) {
        g_stats.maxDepth = c->depth;
    }

    n = &map->bspNodes[index];
    front = n->childFront;
    back = n->childBack;

    /* Subtree reject on the node box (retail R_FrustumRejectFace on +0x14/+0x20). The
     * boxes are shorts, so they are widened by the slack. */
    if (mask != 0u && world_box_outside(&g_cull, (const float *) ((const char *) n + offsetof(MapBspNode, mins)), WORLD_BOX_SLACK, &mask)) {
        g_stats.nodesCulled++;
        c->depth--;
        return;
    }

    if (n->planeNum < 0 || (uint32_t) n->planeNum >= map->planeCount) {
        /* PD-W7: no usable splitting plane, so no side test and no list. The
         * original would read planes[-1]; recursing both children is the safe
         * superset. */
        g_stats.nodesWithoutPlane++;
        world_visit(c, back, mask);
        if (!c->stopped) {
            world_visit(c, front, mask);
        }
        c->depth--;
        return;
    }

    /* R_SetFaceTexScale 0x482990: signed distance from the eye to the splitting
     * plane. The original caches the result in plane scratch (plane+0x14, bits
     * 0x08 front / 0x10 back) with a frame stamp at plane+0x10; recomputing it
     * per node visit is the same predicate without the mutable map. */
    pl = &map->planes[n->planeNum];
    side = pl->normal[0] * c->cam->x
         + pl->normal[1] * c->cam->y
         + pl->normal[2] * c->cam->z
         - pl->dist;

    if (side > WORLD_SIDE_EPS) {
        /* front side (bit 0x08): front child, agree list, back child */
        world_visit(c, front, mask);
        if (!c->stopped) {
            world_emit_list(c, n->countA, n->countB, mask);
        }
        if (!c->stopped) {
            world_visit(c, back, mask);
        }
    } else if (side < -WORLD_SIDE_EPS) {
        /* back side (bit 0x10): back child, disagree list, front child */
        world_visit(c, back, mask);
        if (!c->stopped) {
            world_emit_list(c, n->countC, n->countD, mask);
        }
        if (!c->stopped) {
            world_visit(c, front, mask);
        }
    } else {
        /* |d| <= 0.25: both bits clear, so the original emits nothing here. */
        world_visit(c, back, mask);
        if (!c->stopped) {
            world_visit(c, front, mask);
        }
    }
    c->depth--;
}

/* ------------------------------------------------------------------ */
/* Entry point                                                         */
/* ------------------------------------------------------------------ */

int World_CollectFaces(const Ren_View *v, const Ren_Vec3 *camPos, const Map *map,
                       WorldFace *out, int max, int faceCap, int *stopOut)
{
    World_Ctx c;
    int limit = max;

    if (map == NULL || camPos == NULL || out == NULL || max <= 0) {
        return -1;
    }
    stats_reset();
    if (stopOut != NULL) {
        *stopOut = 0;
    }
    if (map->bspNodes == NULL || map->bspCount == 0u || map->faces == NULL) {
        return 0;
    }

    if (faceCap >= 0 && faceCap < limit) {
        limit = faceCap;
    }
    if (limit <= 0) {
        /* A cap of zero means "collect nothing", which stops the traversal at
         * once exactly like the original's cap check on the first face. */
        if (stopOut != NULL) {
            *stopOut = 1;
        }
        g_stats.truncatedByCap = 1;
        return 0;
    }

    c.map = map;
    c.cam = camPos;
    c.out = out;
    c.max = max;
    c.faceCap = faceCap;
    c.limit = limit;
    c.nodeCap = (map->bspCount > 0x7fffffffu) ? 0x7fffffff : (int) map->bspCount;
    c.depth = 0;
    c.count = 0;
    c.stopped = 0;
    world_cull_setup(&g_cull, v);

    g_subCount = 0;
    world_visit(&c, 0, g_cull.count != 0 ? (1u << g_cull.count) - 1u : 0u);

    if (stopOut != NULL) {
        *stopOut = c.stopped ? 1 : 0;
    }
    return c.count;
}

int World_Subtrees(const World_Subtree **out)
{
    *out = g_sub;
    return g_subCount;
}

const World_Stats *World_LastStats(void)
{
    return &g_stats;
}

/* ------------------------------------------------------------------ */
/* Partition helpers                                                   */
/* ------------------------------------------------------------------ */

static int world_partition(const WorldFace *collected, int count,
                           const MapFace **out, int max, int wantTrans)
{
    int i;
    int n = 0;

    if (collected == NULL || out == NULL || max < 0 || count < 0) {
        return -1;
    }
    for (i = 0; i < count; i++) {
        if ((collected[i].translucent ? 1 : 0) != wantTrans) {
            continue;
        }
        if (n >= max) {
            break;
        }
        out[n] = collected[i].face;
        n++;
    }
    return n;
}

int World_OpaqueFaces(const WorldFace *collected, int count,
                      const MapFace **out, int max)
{
    return world_partition(collected, count, out, max, 0);
}

int World_TranslucentFaces(const WorldFace *collected, int count,
                           const MapFace **out, int max)
{
    return world_partition(collected, count, out, max, 1);
}
