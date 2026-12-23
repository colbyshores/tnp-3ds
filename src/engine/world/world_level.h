/*
 * world_level.h — level start: pre/post services, actor filter, start spots.
 *
 * Provenance: spec-derived. Retail: SV_SpawnServer tail (decomp:106490-106512),
 * SV_SpawnWorldActors 0x497620, actor filter 0x497ae0, key test 0x497ea0,
 * SV_PickStartSpot 0x497fb0, native service query 0x47de10.
 */
#ifndef TNP_WORLD_LEVEL_H
#define TNP_WORLD_LEVEL_H

#include <stdint.h>

struct World;
struct Map;
struct EntityPool;

#define WORLD_START_SPOTS 50          /* PINNED table size (0x32) */
#define WORLD_LEVEL_NAME  32

typedef struct WorldStartSpot {
    float x, y, z, yaw;               /* yaw in radians, from `roll` or `angle` */
    int   used;
} WorldStartSpot;

typedef struct WorldLevelStats {
    int spawned, filtered, startSpots, services, missingService, spawnFailed;
} WorldLevelStats;

/*
 * Run the whole retail level start against an already loaded map:
 *   common_pre, <level>_pre | default_pre;
 *   every world actor in map order: filter, create, apply keys, run its service
 *     (polyobjs: GenericPolyobj, then their actortype or def_polyobj);
 *   common_post, <level>_post | default_post.
 * `level` is the bare map name ("COMPANY"); `fromLevel` is the level the player came
 * from, "" or NULL for a fresh game (start spots then need fromlevel=start). The
 * player is NOT created here. Returns the number of actors spawned, < 0 on bad args.
 */
int World_SpawnLevel(struct World *w, struct Map *map, struct EntityPool *pool,
                     const char *level, const char *fromLevel, WorldLevelStats *stats);

/* As World_SpawnLevel; WORLD_SPAWN_NO_POST (retail level flag 2) leaves out the two
 * _post services, which a level change runs after it has restored the player. */
#define WORLD_SPAWN_NO_POST 2u
/* Retail level flag 1: the level is about to get its saved actors back, so no actor is
 * created and none of their services run (0x497620). Start spots are still collected. */
#define WORLD_SPAWN_NO_ACTORS 1u
int World_SpawnLevelEx(struct World *w, struct Map *map, struct EntityPool *pool,
                       const char *level, const char *fromLevel, unsigned flags,
                       WorldLevelStats *stats);

/* Hook that takes ownership of a polyobj's brush once its actor survives the spawn
 * (WorldEffects_InitPolyobj); NULL leaves polyobjs inert. */
void World_SetPolyClaim(int (*fn)(int slot));

/* Actor_Destroy 0x402660, the one way for an actor to go: what the hook does while the
 * actor is still live (WorldEffects_OnDestroy: subactors, brush, riders), then its
 * messages and suspended process, then the slot. Item lists stay with the caller. */
void World_DestroyActor(struct World *w, struct EntityPool *pool, int slot);
void World_SetDestroyHook(void (*fn)(int slot));

/* Next start spot: random, then the following unused one. Returns the count of
 * spots the map offered (0 = none, *out is the origin, as retail's fallback). */
int World_PickStartSpot(WorldStartSpot *out);

/* "MAPS\\COMPANY.VBM" -> "COMPANY". */
void World_LevelNameFromPath(const char *path, char out[WORLD_LEVEL_NAME]);

/* Call a service with up to four args and read back AMsgParm1 (0x47de10). */
int World_QueryService(struct World *w, const char *service, float a1, float a2,
                       float a3, float a4);

#endif /* TNP_WORLD_LEVEL_H */
