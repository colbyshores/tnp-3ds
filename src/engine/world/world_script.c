/*
 * world_script.c — see world_script.h.
 */
#include "world_script.h"

#include "world.h"
#include "entity/entity.h"
#include "map/map.h"
#include "pcode/prims.h"
#include "pcode/vm.h"
#include "pcode/object.h"
#include "engine_frame.h"
#include "pal.h"
#include <string.h>

static struct World      *g_world;
static struct Map        *g_map;
static struct EntityPool *g_pool;
static unsigned long      g_spawns;
static int                g_service_depth;

void World_InstallScriptSpawn(struct World *world, struct Map *map,
                              struct EntityPool *pool)
{
    g_world = world;
    g_map = map;
    g_pool = pool;
    if (world != NULL || map != NULL || pool != NULL) {
        PcodePrims_SetSpawnProvider(World_ScriptSpawn, NULL);
        PcodePrims_SetLevelClockProvider(World_ScriptClock, NULL);
        PcodePrims_SetServiceProvider(World_ScriptRunService, NULL);
    } else {
        PcodePrims_SetSpawnProvider(NULL, NULL);
        PcodePrims_SetLevelClockProvider(NULL, NULL);
        PcodePrims_SetServiceProvider(NULL, NULL);
    }
}

/* runService host: re-enter the named service on a nested VM with self =
 * selfIndex. The caller's stack/frames are untouched; globals/naturals are
 * shared (copied in and back), matching PC_Prim_runService's save/restore of the
 * value/exec stacks only. Bounded recursion. */
int World_ScriptRunService(void *user, PcodeVm *vm, int selfIndex,
                           const char *serviceName)
{
    const ObjectEntry *svc;
    PcodeVm            nested;
    int                rc;

    (void)user;
    if (vm == NULL || vm->object == NULL || serviceName == NULL ||
        serviceName[0] == '\0')
        return 0;
    svc = Object_FindService(vm->object, serviceName);
    if (svc == NULL || svc->codeAddr == OBJECT_CODEADDR_NONE)
        return 0;
    if (g_service_depth >= 8)
        return 0;

    g_service_depth++;
    PcodeVm_Init(&nested);
    PcodeVm_BindObject(&nested, vm->object);
    PcodeVm_SetSelf(&nested, vm->entityPoolBase, selfIndex);
    memcpy(nested.globals, vm->globals, sizeof nested.globals);
    memcpy(nested.nats, vm->nats, sizeof nested.nats);
    nested.globalCount = vm->globalCount;
    nested.natCount = vm->natCount;

    rc = PcodeVm_Execute(&nested, vm->object->code, vm->object->codeSize,
                         (size_t)svc->codeAddr + 1u);

    memcpy(vm->globals, nested.globals, sizeof vm->globals);
    memcpy(vm->nats, nested.nats, sizeof vm->nats);
    g_service_depth--;
    return rc;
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
