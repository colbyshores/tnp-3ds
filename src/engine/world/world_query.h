/*
 * world_query.h — the live world's answers to the QUERY prims: the point tracer
 * behind the line-of-sight prims, the hull test behind checkPosition, and the
 * actor-grid gather behind the find / count prims.
 *
 * Everything is borrowed. The collision grids are the World's own (World.grids),
 * read at call time, so WorldQuery_Install may run before or after World_SetMotion;
 * until the grids exist traces report "no hit" and nothing blocks.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_WORLD_QUERY_H
#define TNP_WORLD_QUERY_H

#include "world.h"
#include "../pcode/prims_query.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Install this module as the PcodeQuery provider and as the core table's
 * findNonThinkingVisible provider. Call after the map is loaded and `pool`
 * initialised, and again (or Uninstall) before the map is freed. Returns WORLD_OK
 * or WORLD_ERR_ARG.
 */
int  WorldQuery_Install(World *world, Map *map, EntityPool *pool);
void WorldQuery_Uninstall(void);

/*
 * The provider operations, usable directly by engine code.
 *   WorldQuery_Trace    0x464310 (move mode 0): zero-radius segment, mask of PCQ_MASK_*.
 *   WorldQuery_Blocked  0x45fb00 as checkPosition calls it: would this entity's hull
 *                       overlap anything at `pos`?
 *   WorldQuery_ClearMotion     0x46e9d0: 1 when mover's hull can slide to target's position.
 *   WorldQuery_SwingDirection  0x46c290: 1 when a +10 degree turn moves the polyobj's
 *                              tip away from `pos`, else -1.
 */
int WorldQuery_Trace(const float from[3], const float to[3], uint32_t mask, int self,
                     PcodeQueryTrace *out);
int WorldQuery_Blocked(int index, const float pos[3]);
int WorldQuery_ClearMotion(int mover, int target);
int WorldQuery_SwingDirection(int door, const float pos[3]);

#ifdef __cplusplus
}
#endif

#endif /* TNP_WORLD_QUERY_H */
