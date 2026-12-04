/*
 * prims_realtest.c — measures the effect of the prims lane on the REAL COMPANY
 * spawn driver, WITHOUT editing the world lane's world_realtest.c.
 *
 * world_realtest.c never calls PcodePrims_Init(), so it runs with ZERO registered
 * prims and every prim call faults PCVM_PRIM_UNREGISTERED. That harness cannot
 * show whether newly-implemented prims help. This harness is the in-lane answer:
 * it drives the identical World_SpawnServices over the identical real map, but
 * runs the batch TWICE — once with the registry empty (baseline) and once with
 * PcodePrims_Init() registering the port's built-ins — so the delta is isolated
 * to prim registration and nothing else.
 *
 * It is a REPORTER, not an assertion harness. It exits nonzero only on a setup
 * failure. Same link set as world_realtest (world/entity/vm/.../map/resource/zone
 * + libpal/libasset).
 *
 *   make -f Makefile.prims_realtest run
 *   make -f Makefile.prims_realtest run MAP="MAPS\\COMPANY.VBM"
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../world/world.h"
#include "../entity/entity.h"
#include "../map/map.h"
#include "../resource/resource.h"
#include "../zone/zone.h"
#include "object.h"
#include "prims.h"
#include "pal.h"

extern const char *PcodeVm_FaultText(int fault);

#define MAX_ACTORS ENTITY_MAX_SLOTS

/*
 * KV provider for the entity-bound keyValue prim: resolves a world-actor key to a
 * float through the loaded map (KV_FloatForKey's equivalent). Installed only for
 * the "with prims" pass so the baseline stays provider-free.
 */
static int kv_float_provider(void *user, int kvIndex, const char *key, float *outFloat)
{
    Map                  *map = (Map *)user;
    const MapKeyValuePair *kvp;
    char                 *end;
    float                 v;

    if (map == NULL || kvIndex < 0 || key == NULL) return 0;
    kvp = Map_FindKey(map, (uint32_t)kvIndex, key);
    if (kvp == NULL || kvp->value[0] == '\0') return 0;
    v = strtof(kvp->value, &end);
    if (end == kvp->value) return 0;     /* value is not numeric -> treat as miss */
    *outFloat = v;
    return 1;
}

/*
 * Destroy provider for the entity-bound `remove` prim: destroys the pool slot the
 * prim names (Entity_Destroy's equivalent). Installed only for the "with prims"
 * pass so the baseline stays provider-free.
 */
static int destroy_provider(void *user, int entityIndex)
{
    EntityPool *pool = (EntityPool *)user;
    if (pool == NULL) return -1;
    Entity_Destroy(pool, entityIndex);
    return 0;
}

/* Run each actor's spawn service fresh and print a fault-reason histogram. */
static void fault_histogram(World *world, EntityPool *pool, Map *map,
                            const PcodeObject *obj,
                            const int *slots, const char *const *types, int n,
                            const char *label)
{
    int tally[32];
    int code, i;

    for (i = 0; i < 32; i++) tally[i] = 0;
    EntityPool_Init(pool);
    {
        EntityWorldSpawn tmp;
        Entity_World_Spawn(pool, map, &tmp);
    }
    World_Init(world, pool, obj);
    for (i = 0; i < n; i++) {
        int rc = World_RunActorType(world, slots[i], types[i]);
        if (rc >= 0 && rc < 32) tally[rc]++;
    }
    printf("\nper-actor fault reason (%s, %d actors):\n", label, n);
    for (code = 0; code < 32; code++) {
        if (tally[code] != 0) {
            printf("    %-26s %d\n", PcodeVm_FaultText(code), tally[code]);
        }
    }
}

int main(int argc, char **argv)
{
    const char *mapsPack = (argc > 1) ? argv[1] : "../../../../TC/MAPS.VPK";
    const char *tnpPack  = (argc > 2) ? argv[2] : "../../../../TC/TNP.VPK";
    const char *mapName  = (argc > 3) ? argv[3] : "MAPS\\COMPANY.VBM";

    static EntityPool pool;
    static World      world;
    Zone             *zone;
    PcodeObject      *obj = NULL;
    ObjectWarnings    warn;
    Map              *map;
    void             *rpcBuf = NULL;
    size_t            rpcLen = 0;
    EntityWorldSpawn  espawn;
    int               spawned;
    int               slot;
    int               n = 0;
    WorldSpawnStats   sp;

    static int         slots[MAX_ACTORS];
    static const char *types[MAX_ACTORS];
    static char        typeStore[MAX_ACTORS][33];

    if (PAL_Init() != PAL_OK) { fprintf(stderr, "PAL_Init failed\n"); return 2; }
    if (Resource_Init(mapsPack) != RESOURCE_OK) { fprintf(stderr, "Resource_Init failed\n"); return 2; }
    if (Resource_Mount(tnpPack) != RESOURCE_OK) { fprintf(stderr, "Resource_Mount failed\n"); return 2; }
    zone = Zone_Create("prims_realtest", 96u * 1024u * 1024u);
    if (zone == NULL) { fprintf(stderr, "Zone_Create failed\n"); return 2; }
    Zone_SetCurrent(zone);

    if (Resource_LoadFile("SCRIPTS.RPC", &rpcBuf, &rpcLen) != RESOURCE_OK || rpcBuf == NULL) {
        fprintf(stderr, "could not load SCRIPTS.RPC\n"); return 2;
    }
    if (Object_Load((const uint8_t *)rpcBuf, rpcLen, &obj, &warn) != OBJECT_OK || obj == NULL) {
        fprintf(stderr, "Object_Load(SCRIPTS.RPC) failed\n"); return 2;
    }
    map = Map_Load(mapName);
    if (map == NULL) { fprintf(stderr, "Map_Load failed: %s\n", Map_LastError()); return 2; }

    EntityPool_Init(&pool);
    spawned = Entity_World_Spawn(&pool, map, &espawn);

    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        int32_t kv;
        const MapKeyValuePair *kvp;
        const char *at = NULL;
        if (!Entity_IsLive(&pool, slot)) continue;
        kv = Entity_KVIndex(Entity_At(&pool, slot));
        if (kv < 0) continue;
        kvp = Map_FindKey(map, (uint32_t)kv, "actortype");
        if (kvp != NULL && kvp->value[0] != '\0') at = kvp->value;
        else if (map->worldActors[kv].polyIndex >= 0) at = "def_polyobj";
        if (at == NULL || n >= MAX_ACTORS) continue;
        strncpy(typeStore[n], at, sizeof typeStore[n] - 1u);
        typeStore[n][sizeof typeStore[n] - 1u] = '\0';
        slots[n] = slot; types[n] = typeStore[n]; n++;
    }

    printf("=== prims_realtest (COMPANY) ===\n");
    printf("map %s: %d actors, %d prims registered by Init\n",
           mapName, spawned, (PcodePrims_Reset(), PcodePrims_Init(), PcodePrims_Count()));

    /* --- PASS 1: baseline, registry empty (matches world_realtest) --------- */
    PcodePrims_Reset();
    /* Re-spawn so member+0x60 starts clean for a fair second comparison. */
    EntityPool_Init(&pool);
    Entity_World_Spawn(&pool, map, &espawn);
    World_Init(&world, &pool, obj);
    World_SpawnServices(&world, slots, types, n, &sp);
    printf("\n[baseline: 0 prims registered]\n");
    printf("  attempted=%u ran=%u faults=%u  +0x60 set=%u\n",
           sp.attempted, sp.ran, sp.faults, sp.member24Set);
    int base_faults = (int)sp.faults, base_m24 = (int)sp.member24Set;

    /* --- PASS 2: with the port's built-in prims registered ----------------- */
    PcodePrims_Reset();
    PcodePrims_Init();
    PcodePrims_SetKvFloatProvider(kv_float_provider, map);
    PcodePrims_SetDestroyProvider(destroy_provider, &pool);
    EntityPool_Init(&pool);
    Entity_World_Spawn(&pool, map, &espawn);
    World_Init(&world, &pool, obj);
    World_SpawnServices(&world, slots, types, n, &sp);
    printf("\n[with prims: %d registered]\n", PcodePrims_Count());
    printf("  attempted=%u ran=%u faults=%u  +0x60 set=%u\n",
           sp.attempted, sp.ran, sp.faults, sp.member24Set);
    printf("\nDELTA vs baseline: faults %+d, +0x60 set %+d\n",
           (int)sp.faults - base_faults, (int)sp.member24Set - base_m24);

    /* --- PASS 3: per-actor fault-reason histograms ------------------------- */
    /* Isolates WHY each spawn service stops: an unimplemented opcode, an
     * unregistered (entity) prim, or a clean return. Comparing the two shows
     * registering pure prims only moves a service from "fault on a pure prim"
     * to "fault later on the next blocker" — it does not make it complete. */
    PcodePrims_Reset();
    fault_histogram(&world, &pool, map, obj, slots, types, n, "baseline: 0 prims");
    PcodePrims_Init();
    fault_histogram(&world, &pool, map, obj, slots, types, n, "with prims");

    Object_Free(obj);
    if (rpcBuf != NULL) Resource_Free(rpcBuf);
    Zone_Destroy(zone);
    Resource_Shutdown();
    return 0;
}
