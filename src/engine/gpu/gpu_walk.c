/*
 * gpu_walk.c - see gpu_walk.h.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#include "gpu_walk.h"

#include <math.h>
#include <stddef.h>

#include "../render/view/view.h"
#include "../render/world/world.h"

#define PLANES 5                          /* the view's sides and the eye's own; the far one cuts nothing */
#define DEEP   512

static struct {
    const Map      *map;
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

static void list(int first, int n, unsigned lights)
{
    for (; n > 0 && W.count < W.max; n--, first++) {
        const MapFace *f = &W.map->faces[first];

        if (first < 0 || (uint32_t) first >= W.map->faceCount)
            continue;
        W.out[W.count].face = (uint16_t) first;
        W.out[W.count++].lights = (uint16_t) (lights != 0u ? reached(lights, f->mins, f->maxs) : 0u);
    }
}

/* 0x483000: from the front of a node's plane its front child, the faces that agree with the plane, its back
 * child; from behind the other way round with those that disagree; in the plane no faces. */
static void visit(int node, unsigned mask, unsigned lights)
{
    const MapBspNode *n;
    const MapPlane   *p;
    float             side;

    if (node < 0 || (uint32_t) node >= W.map->bspCount || W.deep >= DEEP)
        return;
    n = &W.map->bspNodes[node];
    if (mask != 0u) {
        const int left = cut((const float *) ((const char *) n + offsetof(MapBspNode, mins)), WORLD_BOX_SLACK, mask);

        if (left < 0)
            return;
        mask = (unsigned) left;
    }
    if (lights != 0u) {
        float mins[3], maxs[3];
        int   k;

        for (k = 0; k < 3; k++) {
            mins[k] = n->mins[k] - WORLD_BOX_SLACK;
            maxs[k] = n->maxs[k] + WORLD_BOX_SLACK;
        }
        lights = reached(lights, mins, maxs);
    }
    W.deep++;
    if (n->planeNum < 0 || (uint32_t) n->planeNum >= W.map->planeCount) {
        visit(n->childBack, mask, lights);
        visit(n->childFront, mask, lights);
        W.deep--;
        return;
    }
    p = &W.map->planes[n->planeNum];
    side = p->normal[0] * W.eye[0] + p->normal[1] * W.eye[1] + p->normal[2] * W.eye[2] - p->dist;
    if (side > WORLD_SIDE_EPS) {
        visit(n->childFront, mask, lights);
        list(n->countA, n->countB, lights);
        visit(n->childBack, mask, lights);
    } else {
        visit(n->childBack, mask, lights);
        if (side < -WORLD_SIDE_EPS)
            list(n->countC, n->countD, lights);
        visit(n->childFront, mask, lights);
    }
    W.deep--;
}

int GpuWalk_Faces(const Map *map, const Ren_View *view, const GpuLight *light, int lights, GpuSeen *out, int max)
{
    W.map = map;
    W.light = light;
    W.out = out;
    W.max = max;
    W.count = W.deep = 0;
    set_view(view);
    if (map->bspCount > 0u)
        visit(0, (1u << PLANES) - 1u, (1u << lights) - 1u);
    return W.count;
}
