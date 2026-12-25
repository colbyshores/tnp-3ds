/*
 * gpu_walk.c - see gpu_walk.h.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#include "gpu_walk.h"

#include <math.h>
#include <string.h>

#include "../render/view/view.h"
#include "../render/world/world.h"
#include "pal.h"

#define PLANES 5                          /* the view's sides and the eye's own; the far one cuts nothing */
#define DEEP   512
#define LINE   32u                        /* of the cache */

static struct {
    const Map      *map;
    const GpuNode  *node;
    const GpuLight *light;
    float           eye[3];
    float           plane[PLANES][4], size[PLANES];      /* inward; what a unit more on each side of a box adds */
    uint8_t         far[PLANES][3], near[PLANES][3];     /* of mins and maxs, 0..5: the box's corner */
    GpuSeen        *out;
    int             count, max, deep;
} W;

static void set_view(const Ren_View *v)
{
    static const uint8_t from[PLANES] = { VIEW_PLANE_LEFT, VIEW_PLANE_RIGHT, VIEW_PLANE_BOTTOM, VIEW_PLANE_TOP,
                                          VIEW_PLANE_NEAR };
    int i, k;

    for (i = 0; i < PLANES; i++) {
        for (k = 0; k < 4; k++)
            W.plane[i][k] = v->frustum[from[i]][k];
        W.size[i] = fabsf(W.plane[i][0]) + fabsf(W.plane[i][1]) + fabsf(W.plane[i][2]);
        for (k = 0; k < 3; k++) {
            const int up = W.plane[i][k] >= 0.0f;

            W.far[i][k] = (uint8_t) (k + (up ? 3 : 0));
            W.near[i][k] = (uint8_t) (k + (up ? 0 : 3));
        }
    }
    W.eye[0] = v->origin.x;
    W.eye[1] = v->origin.y;
    W.eye[2] = v->origin.z;
}

/* mins and maxs, each side moved out by `slack`. -1 = outside of a plane of `mask`, else the planes that still
 * go through it. */
static int cut(const float *box, float slack, unsigned mask)
{
    int i;

    for (i = 0; i < PLANES; i++) {
        const float *p = W.plane[i];
        const float  more = slack * W.size[i];

        if ((mask >> i & 1u) == 0u)
            continue;
        if (p[0] * box[W.far[i][0]] + p[1] * box[W.far[i][1]] + p[2] * box[W.far[i][2]] + p[3] + more < 0.0f)
            return -1;
        if (p[0] * box[W.near[i][0]] + p[1] * box[W.near[i][1]] + p[2] * box[W.near[i][2]] + p[3] - more > 0.0f)
            mask &= ~(1u << i);
    }
    return (int) mask;
}

int GpuWalk_Visible(const float mins[3], const float maxs[3])
{
    const float box[6] = { mins[0], mins[1], mins[2], maxs[0], maxs[1], maxs[2] };

    return cut(box, 1.0f, (1u << PLANES) - 1u) >= 0;
}

static unsigned reached(unsigned lights, const float mins[3], const float maxs[3])
{
    unsigned left = lights;
    int      i;

    for (i = 0; left != 0u; i++, left >>= 1)
        if ((left & 1u) != 0u && !GpuLight_Reaches(&W.light[i], mins, maxs))
            lights &= ~(1u << i);
    return lights;
}

static void list(const GpuNode *n, int side, unsigned lights)
{
    int i = n->first[side], left = n->count[side] < W.max - W.count ? n->count[side] : W.max - W.count;

    for (; left > 0; left--, i++) {
        W.out[W.count].face = (uint16_t) i;
        W.out[W.count++].lights = (uint16_t) (lights != 0u ? reached(lights, W.map->faces[i].mins,
                                                                     W.map->faces[i].maxs) : 0u);
    }
}

/* 0x483000: from the front of a node's plane its front child, the faces that agree with the plane, its back
 * child; from behind the other way round with those that disagree; in the plane no faces. */
static void visit(int node, unsigned mask, unsigned lights)
{
    const GpuNode *n;
    float          side;

    if (node < 0 || W.deep >= DEEP)
        return;
    n = &W.node[node];
    if (mask != 0u) {
        const int left = cut(n->box, WORLD_BOX_SLACK, mask);

        if (left < 0)
            return;
        mask = (unsigned) left;
    }
    if (lights != 0u) {
        float mins[3], maxs[3];
        int   k;

        for (k = 0; k < 3; k++) {
            mins[k] = n->box[k] - WORLD_BOX_SLACK;
            maxs[k] = n->box[k + 3] + WORLD_BOX_SLACK;
        }
        lights = reached(lights, mins, maxs);
    }
    W.deep++;
    side = n->normal[0] * W.eye[0] + n->normal[1] * W.eye[1] + n->normal[2] * W.eye[2] - n->dist;
    if (n->plane != 0u && side > WORLD_SIDE_EPS) {
        visit(n->front, mask, lights);
        list(n, 0, lights);
        visit(n->back, mask, lights);
    } else {
        visit(n->back, mask, lights);
        if (n->plane != 0u && side < -WORLD_SIDE_EPS)
            list(n, 1, lights);
        visit(n->front, mask, lights);
    }
    W.deep--;
}

static void range(GpuNode *n, int side, int first, int count, int faces)
{
    int last = first + count;

    first = first < 0 ? 0 : first;
    last = last > faces ? faces : last;
    n->first[side] = (uint16_t) (last > first ? first : 0);
    n->count[side] = (uint16_t) (last > first ? last - first : 0);
}

int GpuWalk_Build(GpuTree *tree, const Map *map)
{
    GpuNode *to;
    uint32_t i;

    GpuWalk_Free(tree);
    tree->memory = PAL_Mem_Alloc((size_t) map->bspCount * sizeof *to + LINE);
    if (tree->memory == NULL)
        return 0;
    to = (GpuNode *) (((uintptr_t) tree->memory + LINE - 1u) & ~(uintptr_t) (LINE - 1u));
    for (i = 0; i < map->bspCount; i++) {
        const MapBspNode *n = &map->bspNodes[i];

        memcpy(to[i].box, n->mins, sizeof n->mins);
        memcpy(to[i].box + 3, n->maxs, sizeof n->maxs);
        to[i].front = (int16_t) ((uint32_t) n->childFront < map->bspCount ? n->childFront : -1);
        to[i].back = (int16_t) ((uint32_t) n->childBack < map->bspCount ? n->childBack : -1);
        if (n->planeNum >= 0 && (uint32_t) n->planeNum < map->planeCount) {
            const MapPlane *p = &map->planes[n->planeNum];

            to[i].plane = 1u;
            memcpy(to[i].normal, p->normal, sizeof p->normal);
            to[i].dist = p->dist;
            range(&to[i], 0, n->countA, n->countB, (int) map->faceCount);
            range(&to[i], 1, n->countC, n->countD, (int) map->faceCount);
        }
    }
    tree->node = to;
    tree->count = (int) map->bspCount;
    return 1;
}

void GpuWalk_Free(GpuTree *tree)
{
    PAL_Mem_Free(tree->memory);
    memset(tree, 0, sizeof *tree);
}

int GpuWalk_Faces(const Map *map, const GpuTree *tree, const Ren_View *view, const GpuLight *light, int lights,
                  GpuSeen *out, int max)
{
    W.map = map;
    W.node = tree->node;
    W.light = light;
    W.out = out;
    W.max = max;
    W.count = W.deep = 0;
    set_view(view);
    if (tree->count > 0)
        visit(0, (1u << PLANES) - 1u, (1u << lights) - 1u);
    return W.count;
}

typedef struct { const Map *map; const GpuNode *node; const float *from, *along; int deep; } Ray;

static int on_a_face(const Ray *r, const GpuNode *n, int side, float t)
{
    const MapFace *f = &r->map->faces[n->first[side]];
    int            left, k;

    for (left = n->count[side]; left > 0; left--, f++) {
        if ((f->flags & WORLD_EMIT_SKIP_MASK) != 0u || f->textureId == WORLD_NO_TEXTURE)
            continue;
        for (k = 0; k < 3; k++) {
            const float x = r->from[k] + r->along[k] * t;

            if (x < f->mins[k] - 1.0f || x > f->maxs[k] + 1.0f)
                break;
        }
        if (k == 3)
            return 1;
    }
    return 0;
}

/* The piece from t0 to t1 of the ray, near to far; -1 = nothing is in its way. */
static float ray(Ray *r, int node, float t0, float t1)
{
    const GpuNode *n;
    float          a, slope, d0, d1, t, hit;
    int            behind;

    if (node < 0 || r->deep >= DEEP)
        return -1.0f;
    n = &r->node[node];
    a = n->normal[0] * r->from[0] + n->normal[1] * r->from[1] + n->normal[2] * r->from[2] - n->dist;
    slope = n->normal[0] * r->along[0] + n->normal[1] * r->along[1] + n->normal[2] * r->along[2];
    d0 = a + slope * t0;
    d1 = a + slope * t1;
    r->deep++;
    if (n->plane == 0u || (d0 >= 0.0f) == (d1 >= 0.0f)) {
        hit = -1.0f;
        if (n->plane == 0u || d0 >= 0.0f)
            hit = ray(r, n->front, t0, t1);
        if (n->plane == 0u || d0 < 0.0f) {
            t = ray(r, n->back, t0, t1);
            hit = hit < 0.0f || (t >= 0.0f && t < hit) ? t : hit;
        }
    } else {
        behind = d0 < 0.0f;
        t = t0 + (t1 - t0) * d0 / (d0 - d1);
        hit = ray(r, behind ? n->back : n->front, t0, t);
        if (hit < 0.0f && on_a_face(r, n, behind, t))
            hit = t;
        if (hit < 0.0f)
            hit = ray(r, behind ? n->front : n->back, t, t1);
    }
    r->deep--;
    return hit;
}

float GpuWalk_Ray(const Map *map, const GpuTree *tree, const float from[3], const float along[3], float far)
{
    Ray   r = { map, tree->node, from, along, 0 };
    float hit = tree->count > 0 ? ray(&r, 0, 0.0f, far) : -1.0f;

    return hit < 0.0f ? far : hit;
}
