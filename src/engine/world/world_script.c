/*
 * world_script.c — see world_script.h.
 *
 * Provenance: spec-derived (GPL v2 posture), see world_script.h.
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

/* ---- shared random stream ----------------------------------------------- *
 * PINNED: CRT rand at 0x4aed40 — state = state*0x343fd + 0x269ec3, result bits
 * 16..30. The initial state is the MSVC CRT's 1 (0x51c150 in .data). */
static uint32_t g_rand_state = 1u;

void World_SeedRand(uint32_t seed) { g_rand_state = seed; }

static uint32_t script_rand(void *user)
{
    (void)user;
    g_rand_state = g_rand_state * 0x343fdu + 0x269ec3u;
    return (g_rand_state >> 16) & 0x7fffu;
}

/* ---- map key-values (KV_* family, 0x497130..0x497330) -------------------- */

/* atof for map text: optional sign, digits, fraction, exponent. *end (optional)
 * receives the first unread character. No locale, no libc dependency. */
static float kv_parse(const char *s, const char **end)
{
    double v = 0.0, scale = 1.0;
    int    neg = 0;

    while (*s == ' ' || (*s >= '\t' && *s <= '\r')) s++;
    if (*s == '-' || *s == '+') neg = (*s++ == '-');
    while (*s >= '0' && *s <= '9') v = v * 10.0 + (*s++ - '0');
    if (*s == '.')
        for (s++; *s >= '0' && *s <= '9'; s++) { scale *= 0.1; v += (*s - '0') * scale; }
    if ((*s == 'e' || *s == 'E') &&
        ((s[1] >= '0' && s[1] <= '9') ||
         ((s[1] == '-' || s[1] == '+') && s[2] >= '0' && s[2] <= '9'))) {
        int en = 0, x = 0;
        s++;
        if (*s == '-' || *s == '+') en = (*s++ == '-');
        while (*s >= '0' && *s <= '9' && x < 99) x = x * 10 + (*s++ - '0');
        while (x-- > 0) v = en ? v * 0.1 : v * 10.0;
    }
    if (end != NULL) *end = s;
    return (float)(neg ? -v : v);
}

static int ci_same(const char *a, const char *b, size_t cap)
{
    size_t i;
    for (i = 0; i < cap; i++) {
        int x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
        if (x == '\0') return 1;
    }
    return 1;
}

/* nth (0-based) pair of the world actor whose key matches, in map order. */
static const MapKeyValuePair *kv_nth(int kvIndex, const char *key, int n)
{
    const MapWorldActor *wa;
    int i;

    if (g_map == NULL || key == NULL || kvIndex < 0 ||
        (uint32_t)kvIndex >= g_map->worldActorCount)
        return NULL;
    wa = &g_map->worldActors[kvIndex];
    for (i = 0; i < (int)wa->kvCount; i++) {
        int32_t x = wa->kvIndices[i];
        if (x >= 0 && (uint32_t)x < g_map->kvCount &&
            ci_same(g_map->kvpairs[x].key, key, MAP_KV_LEN) && n-- == 0)
            return &g_map->kvpairs[x];
    }
    return NULL;
}

static int kv_float(void *user, int kvIndex, const char *key, float *out)
{
    const MapKeyValuePair *p = kv_nth(kvIndex, key, 0);
    (void)user;
    if (p == NULL) return 0;
    *out = kv_parse(p->value, NULL);
    return 1;
}

static int kv_find(void *user, int kvIndex, const char *key, float *out, int cap, int *count)
{
    const MapKeyValuePair *p;
    int n = 0;
    (void)user;
    while (n < cap && (p = kv_nth(kvIndex, key, n)) != NULL)
        out[n++] = kv_parse(p->value, NULL);
    *count = n;
    return 0;
}

static int kv_normal(void *user, int kvIndex, const char *key, float out[3])
{
    const MapKeyValuePair *p = kv_nth(kvIndex, key, 0);
    const char *s;
    int i;
    (void)user;
    if (p == NULL) return 0;
    for (i = 0, s = p->value; i < 3; i++) out[i] = kv_parse(s, &s);
    return 1;
}

/* KV_StringIdForKey: intern the VALUE text in the bound object's string table. */
static int kv_string_id(void *user, int kvIndex, const char *key, int *out)
{
    const MapKeyValuePair *p = kv_nth(kvIndex, key, 0);
    (void)user;
    if (p == NULL) return 0;
    *out = (g_world != NULL && g_world->object != NULL)
           ? (int)Object_StringIndex(g_world->object, p->value) : 0;
    return 1;
}

static int kv_string_find(void *user, int kvIndex, const char *key, int *out, int cap)
{
    const MapKeyValuePair *p;
    int n = 0;
    (void)user;
    while (n < cap && (p = kv_nth(kvIndex, key, n)) != NULL)
        out[n++] = (g_world != NULL && g_world->object != NULL)
                   ? (int)Object_StringIndex(g_world->object, p->value) : 0;
    return n;
}

/* spawnXYZ 0x44e410: spawn at a script-given point with the spawner's yaw. */
static int script_spawn_xyz(void *user, int spawnerIndex, float x, float y, float z,
                            float levelClock)
{
    Entity *spawner, *created;
    float   angles[3];
    int     slot;

    (void)user;
    if (g_pool == NULL || (spawner = Entity_At(g_pool, spawnerIndex)) == NULL)
        return -1;
    Entity_GetAngles(spawner, angles);
    slot = Entity_Spawn(g_pool, x, y, z, angles[0], 0.0f, 0.0f);
    if (slot < 0 || (created = Entity_At(g_pool, slot)) == NULL)
        return -1;
    (void)script_rand(NULL);        /* PINNED: both spawn prims draw and discard one */
    Entity_SetInt(created, ENTITY_O_SPAWNER / 4u, spawnerIndex);
    Entity_SetFloat(created, ENTITY_O_NEXT_THINK / 4u, levelClock);
    g_spawns++;
    return slot;
}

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
        PcodePrims_SetSpawnXYZProvider(script_spawn_xyz, NULL);
        PcodePrims_SetRandProvider(script_rand, NULL);
        PcodePrims_SetKvFloatProvider(kv_float, NULL);
        PcodePrims_SetKvFindProvider(kv_find, NULL);
        PcodePrims_SetKvNormalProvider(kv_normal, NULL);
        PcodePrims_SetKvStringIdProvider(kv_string_id, NULL);
        PcodePrims_SetKvStringFindProvider(kv_string_find, NULL);
    } else {
        PcodePrims_SetSpawnProvider(NULL, NULL);
        PcodePrims_SetLevelClockProvider(NULL, NULL);
        PcodePrims_SetServiceProvider(NULL, NULL);
        PcodePrims_SetSpawnXYZProvider(NULL, NULL);
        PcodePrims_SetRandProvider(NULL, NULL);
        PcodePrims_SetKvFloatProvider(NULL, NULL);
        PcodePrims_SetKvFindProvider(NULL, NULL);
        PcodePrims_SetKvNormalProvider(NULL, NULL);
        PcodePrims_SetKvStringIdProvider(NULL, NULL);
        PcodePrims_SetKvStringFindProvider(NULL, NULL);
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
    nested.clock = vm->clock;
    memcpy(nested.globals, vm->globals, sizeof nested.globals);
    memcpy(nested.nats, vm->nats, sizeof nested.nats);
    nested.globalCount = vm->globalCount;
    nested.natCount = vm->natCount;

    /* codeAddr is OBJECT-relative (it counts the 0x14-byte header); code[] is not.
     * Entering at code[codeAddr + 1] ran every scripted runService 20 bytes late. */
    if (svc->codeAddr < OBJECT_HEADER_SIZE) {
        g_service_depth--;
        return 0;
    }
    rc = PcodeVm_Execute(&nested, vm->object->code, vm->object->codeSize,
                         (size_t)svc->codeAddr - OBJECT_HEADER_SIZE + 1u);

    memcpy(vm->globals, nested.globals, sizeof vm->globals);
    memcpy(vm->nats, nested.nats, sizeof vm->nats);
    g_service_depth--;
    return rc;
}

float World_ScriptClock(void *user)
{
    (void)user;
    return (g_world != NULL) ? World_Time(g_world) : (float)Engine_TotalTime();
}

int World_ScriptSpawn(void *user, int spawnerIndex, float levelClock)
{
    Entity *spawner;
    Entity *created;
    float   origin[3];
    float   angles[3];
    int     slot;

    (void)user;
    /* PINNED: 0x44e320 takes the spawner's record by index and does not ask whether it is in
     * use. The level services run as slot 0, which is normally free: their spawn(0) must work
     * (proving_post 0x46be6 starts PROVING's blades through such a helper). */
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

    (void)script_rand(NULL);        /* PINNED: 0x44e320 draws one and discards it */
    Entity_SetInt(created, ENTITY_O_SPAWNER / 4u, spawnerIndex);
    Entity_SetFloat(created, ENTITY_O_NEXT_THINK / 4u, levelClock);

    /* Retail stops here: Actor_Init (0x401370) leaves the key-value index at -1 and
     * +0x60 at 0. The CALLING SCRIPT gives the child its routine by member store.
     * (An earlier port convention re-bound the spawner's actortype and key-values,
     * which made every projectile re-run its spawner's class.) */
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
