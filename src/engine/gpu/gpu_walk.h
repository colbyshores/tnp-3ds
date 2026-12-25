/*
 * gpu_walk.h - which faces of the BSP the GPU renderer draws. World_CollectFaces for a renderer that has a
 * chip: it goes the same way in the same order, but only boxes of the tree are held against the view, no
 * face. What is too much lies off the screen and costs the chip next to nothing; looking at each face here
 * costs more than drawing it.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_GPU_WALK_H
#define TNP_GPU_WALK_H

#include <stdint.h>

#include "../map/map.h"
#include "../render/r3d.h"
#include "gpu_light.h"

typedef struct { uint16_t face, lights; } GpuSeen;       /* its number; a bit for each light that reaches it */

/* The map's tree in the form of the walk: a node in two lines of the 3DS's cache, of which one is enough for a
 * node that lies in view as a whole. (Three quarters of the walk's time went into waiting for memory.) */
typedef struct {
    float    box[6];                      /* mins, maxs */
    uint32_t unused[2];
    float    normal[3], dist;
    int16_t  front, back;                 /* children, -1 = none */
    uint16_t first[2], count[2];          /* faces that agree with the plane, and those that do not */
    uint32_t plane;                       /* 0 = it has none, and no faces */
} GpuNode;
typedef struct { void *memory; const GpuNode *node; int count; } GpuTree;

int  GpuWalk_Build(GpuTree *tree, const Map *map);       /* 0 = no memory */
void GpuWalk_Free(GpuTree *tree);

/* Near to far, translucent ones and those that are never drawn included. Returns how many. */
int GpuWalk_Faces(const Map *map, const GpuTree *tree, const Ren_View *view, const GpuLight *light, int lights,
                  GpuSeen *out, int max);
/* For the view of the last walk: 0 = this box is off the screen. */
int GpuWalk_Visible(const float mins[3], const float maxs[3]);

/* How far one sees from `from` along `along` (in its lengths) until a face that is turned this way and drawn; `far` if
 * there is none before. A face counts as its box, which is exact for upright and level rectangles. */
float GpuWalk_Ray(const Map *map, const GpuTree *tree, const float from[3], const float along[3], float far);

#endif /* TNP_GPU_WALK_H */
