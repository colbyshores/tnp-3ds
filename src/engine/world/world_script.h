/*
 * world_script.h — host providers for the pcode `spawn` prim and the level clock.
 *
 * The prim lane deliberately owns no EntityPool or clock (prims.h PD-P18): it
 * calls a host spawn provider and a host clock provider. This module is the
 * engine side of both seams:
 *
 *   spawn(spawnerIndex):
 *     Actor_Create(spawner.origin, spawner.yaw) -> Entity_Spawn,
 *     new+0x24 = spawner index, new+0x64 = level clock (decomp 0x44e320).
 *     The pinned prim does not copy key-values; the port additionally copies
 *     the spawner's world-actor KV index and binds the spawner's `actortype`
 *     script, so a spawned actor runs the same class as its spawner (port
 *     convention; documented, not a pinned retail claim).
 *
 *   level clock: DAT_006bc64c, exposed here from Engine_TotalTime().
 */
#ifndef TNP_WORLD_SCRIPT_H
#define TNP_WORLD_SCRIPT_H

#include "pcode/vm.h"

struct World;
struct Map;
struct EntityPool;

/* Install both providers. Any of the pointers may be NULL: the spawn still
 * creates/stamps an entity, but actortype binding and map KV inheritance are
 * skipped when the map/world is absent. Calling with all NULL clears both. */
void  World_InstallScriptSpawn(struct World *world, struct Map *map,
                               struct EntityPool *pool);

/* Provider entry points (also callable by tests). Returns the new pool index
 * or a negative code; the prim converts a negative result to -1. */
int   World_ScriptSpawn(void *user, int spawnerIndex, float levelClock);
float World_ScriptClock(void *user);
int   World_ScriptRunService(void *user, PcodeVm *vm, int selfIndex,
                             const char *serviceName);

/* Number of successful script spawns since install (diagnostics). */
unsigned long World_ScriptSpawnCount(void);

#endif /* TNP_WORLD_SCRIPT_H */
