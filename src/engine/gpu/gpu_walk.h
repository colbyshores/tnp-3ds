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

/* Near to far, translucent ones and those that are never drawn included. Returns how many. */
int GpuWalk_Faces(const Map *map, const Ren_View *view, const GpuLight *light, int lights, GpuSeen *out, int max);
/* For the view of the last walk: 0 = this box is off the screen. */
int GpuWalk_Visible(const float mins[3], const float maxs[3]);

#endif /* TNP_GPU_WALK_H */
