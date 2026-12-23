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
 *     Nothing else is inherited: the calling script assigns the child's routine.
 *
 *   key-values: the KV_* family over the loaded map; frand / I_RAND: CRT rand.
 *
 *   level clock: DAT_006bc64c, exposed here from World_Time().
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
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

/* Seed the shared CRT-rand stream (state starts at 1, as the MSVC CRT does). */
void World_SeedRand(uint32_t seed);

/* Number of successful script spawns since install (diagnostics). */
unsigned long World_ScriptSpawnCount(void);

#endif /* TNP_WORLD_SCRIPT_H */
