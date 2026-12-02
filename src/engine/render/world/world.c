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
 * No libc: <stddef.h> only, and the float square root is local because the
 * engine-object boundary check whitelists no libm symbols.
 */
#include "world.h"

/* ------------------------------------------------------------------ */
/* Local float square root                                             */
/* ------------------------------------------------------------------ */

/*
 * sqrt() without libm. Initial guess from the IEEE-754 bit pattern (the
 * exponent-halving trick, magic constant chosen for a ~2 % starting error),
 * then four Newton-Raphson steps, which is more than float precision needs.
 * Negative and NaN inputs return 0 — the only callers pass a sum of squares.
 */
static float world_sqrtf(float x)
{
    union { float f; unsigned int u; } bits;
    float g;
    int i;

    if (!(x > 0.0f)) {
        return 0.0f;
    }
    bits.f = x;
    bits.u = (bits.u >> 1) + 0x1fbd1df5u;
    g = bits.f;
    for (i = 0; i < 4; i++) {
        g = 0.5f * (g + x / g);
    }
    return g;
}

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
    return world_sqrtf(dx * dx + dy * dy + dz * dz);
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

/*
 * R_EmitFace 0x48d740 + the reject head of R_DrawFace 0x48d890, in the order
 * README PD-W5 records. Returns nothing; a rejected face simply is not added.
 */
static void world_emit_face(World_Ctx *c, int faceIndex)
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
    slot->translucent = translucent;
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
static void world_emit_list(World_Ctx *c, int first, int num)
{
    int k;

    for (k = 0; k < num; k++) {
        if (c->stopped) {
            return;
        }
        world_emit_face(c, first + k);
    }
}

/* ------------------------------------------------------------------ */
/* Traversal                                                           */
/* ------------------------------------------------------------------ */

static void world_walk(World_Ctx *c, int index)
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

    if (n->planeNum < 0 || (uint32_t) n->planeNum >= map->planeCount) {
        /* PD-W7: no usable splitting plane, so no side test and no list. The
         * original would read planes[-1]; recursing both children is the safe
         * superset. */
        g_stats.nodesWithoutPlane++;
        world_walk(c, back);
        if (!c->stopped) {
            world_walk(c, front);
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
        world_walk(c, front);
        if (!c->stopped) {
            world_emit_list(c, n->countA, n->countB);
        }
        if (!c->stopped) {
            world_walk(c, back);
        }
    } else if (side < -WORLD_SIDE_EPS) {
        /* back side (bit 0x10): back child, disagree list, front child */
        world_walk(c, back);
        if (!c->stopped) {
            world_emit_list(c, n->countC, n->countD);
        }
        if (!c->stopped) {
            world_walk(c, front);
        }
    } else {
        /* |d| <= 0.25: both bits clear, so the original emits nothing here. */
        world_walk(c, back);
        if (!c->stopped) {
            world_walk(c, front);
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

    (void) v; /* reserved — see world.h: frustum rejection is the projection lane */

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

    world_walk(&c, 0);

    if (stopOut != NULL) {
        *stopOut = c.stopped ? 1 : 0;
    }
    return c.count;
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
