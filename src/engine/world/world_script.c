/*
 * world_script.c — see world_script.h.
 */
#include "world_script.h"

#include "world.h"
#include "entity/entity.h"
#include "map/map.h"
#include "pcode/prims.h"
#include "engine_frame.h"
#include "pal.h"

static struct World      *g_world;
static struct Map        *g_map;
static struct EntityPool *g_pool;
static unsigned long      g_spawns;

void World_InstallScriptSpawn(struct World *world, struct Map *map,
                              struct EntityPool *pool)
{
    g_world = world;
    g_map = map;
    g_pool = pool;
    if (world != NULL || map != NULL || pool != NULL) {
        PcodePrims_SetSpawnProvider(World_ScriptSpawn, NULL);
        PcodePrims_SetLevelClockProvider(World_ScriptClock, NULL);
    } else {
        PcodePrims_SetSpawnProvider(NULL, NULL);
        PcodePrims_SetLevelClockProvider(NULL, NULL);
    }
}

float World_ScriptClock(void *user)
{
    (void)user;
    return (float)Engine_TotalTime();
}

int World_ScriptSpawn(void *user, int spawnerIndex, float levelClock)
{
    Entity *spawner;
    Entity *created;
    float   origin[3];
    float   angles[3];
    int     slot;
    int     kv;

    (void)user;
    if (g_pool == NULL || !Entity_IsLive(g_pool, spawnerIndex))
        return -1;
    spawner = Entity_At(g_pool, spawnerIndex);
    if (spawner == NULL)
        return -1;
    Entity_GetOrigin(spawner, origin);
    Entity_GetAngles(spawner, angles);

    slot = Entity_Spawn(g_pool, origin[0], origin[1], origin[2],
                        angles[0], 0.0f, 0.0f);
    if (slot < 0)
        return slot;
    created = Entity_At(g_pool, slot);
    if (created == NULL)
        return -1;

    Entity_SetInt(created, ENTITY_O_SPAWNER / 4u, spawnerIndex);
    Entity_SetFloat(created, ENTITY_O_NEXT_THINK / 4u, levelClock);

    /* Port convention: inherit the spawner's world-actor key-values and bind
     * the same actortype script. The pinned spawn prim only creates/stamps. */
    kv = (int)Entity_KVIndex(spawner);
    if (kv >= 0) {
        Entity_SetKVIndex(created, kv);
        if (g_world != NULL && g_map != NULL) {
            const MapKeyValuePair *at = Map_FindKey(g_map, (uint32_t)kv, "actortype");
            if (at != NULL && at->value[0] != '\0')
                (void)World_BindActorType(g_world, slot, at->value);
        }
    }

    g_spawns++;
    if (g_spawns <= 8u) {
        char line[96];
        int  p = 0;
        const char *pre = "WORLD: script spawn slot ";
        while (*pre && p + 1 < (int)sizeof(line)) line[p++] = *pre++;
        {
            char tmp[16];
            int  n = 0;
            unsigned v = (unsigned)slot;
            if (v == 0) tmp[n++] = '0';
            while (v > 0) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
            while (n > 0 && p + 1 < (int)sizeof(line)) line[p++] = tmp[--n];
        }
        {
            const char *mid = " from ";
            while (*mid && p + 1 < (int)sizeof(line)) line[p++] = *mid++;
        }
        {
            char tmp[16];
            int  n = 0;
            unsigned v = (unsigned)spawnerIndex;
            if (v == 0) tmp[n++] = '0';
            while (v > 0) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
            while (n > 0 && p + 1 < (int)sizeof(line)) line[p++] = tmp[--n];
        }
        line[p] = '\0';
        PAL_Log(line);
    }
    return slot;
}

unsigned long World_ScriptSpawnCount(void)
{
    return g_spawns;
}
