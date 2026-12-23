/*
 * prims_probe.c — enumerates the ACTUAL unregistered prims hit during the REAL
 * COMPANY spawn, as a frequency table (prim name -> number of calls).
 *
 * WHY A PROBE AND NOT A vm.c HOOK
 *   The VM faults PCVM_PRIM_UNREGISTERED (vm.c vm_call_prim) but does NOT record
 *   which prim name caused the fault, and this lane may not edit vm.c. So instead
 *   of observing faults, this probe PREVENTS them: after registering the port's
 *   real built-ins (PcodePrims_Init), it registers a recording STUB for every
 *   name in the loaded object's Prims table that is still unregistered. A stub
 *   counts its own invocations and returns a benign int-0. The spawn batch then
 *   runs to completion (or its next non-prim blocker) and every call that WOULD
 *   have been a `prim-unregistered` fault is counted by name. The resulting table
 *   is the priority order: the prims the shipped spawn services actually call.
 *
 *   This is a superset of the "first fault per actor" view (a script that would
 *   have faulted on prim A may, with A stubbed, go on to call B and C), which is
 *   exactly what we want for prioritisation: it reveals the whole set of prims the
 *   services need, not just the first blocker of each actor.
 *
 *   STUB RETURN CAVEAT: a stub cannot know whether the real prim returns void or a
 *   value, so it always pushes int 0. A void prim therefore leaves a stray value
 *   and a value prim gets a plausible 0; either way the script keeps running and
 *   the call is counted. Counts reflect "calls made while every unregistered prim
 *   is a no-op stub", which is a call-frequency, not a strict fault count.
 *
 * Reporter only: exits nonzero only on a setup failure. Same link set as
 * prims_realtest.
 *
 *   make -f Makefile.prims_probe run
 *   make -f Makefile.prims_probe run MAP="MAPS\\COMPANY.VBM"
 *
 * Provenance: original.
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

#define MAX_ACTORS   ENTITY_MAX_SLOTS
#define PROBE_MAX    256   /* >= the object's Prims-table size (238) */

/* Per-stub call counters and the prim name each stub stands for. */
static uint32_t     g_stub_hits[PROBE_MAX];
static const char  *g_stub_names[PROBE_MAX];

/*
 * 256 distinct stub functions. Distinctness is what lets a call be attributed to a
 * name: stub_fn_<i> bumps g_stub_hits[i], and slot i is bound to one Prims-table
 * name at registration time. Generated (see prims_probe_stub_inv.inc).
 */
#define DEFINE_STUB(idx) \
    static int stub_fn_##idx(PcodeVm *vm, const PcodeValue *a, int c, PcodeValue *r) \
    { (void)vm; (void)a; (void)c; g_stub_hits[idx]++; \
      r->tag = (uint8_t)PCV_INT; r->v.i = 0; return 0; }

#include "prims_probe_stub_inv.inc"

static const PcodePrimFn g_stub_fns[PROBE_MAX] = {
#include "prims_probe_stub_fns.inc"
};

/* qsort comparator: descending by hit count, then by name for stable output. */
static int cmp_desc(const void *pa, const void *pb)
{
    uint32_t a = g_stub_hits[*(const int *)pa];
    uint32_t b = g_stub_hits[*(const int *)pb];
    if (a != b) return (a < b) ? 1 : -1;
    return strcmp(g_stub_names[*(const int *)pa], g_stub_names[*(const int *)pb]);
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
    zone = Zone_Create("prims_probe", 96u * 1024u * 1024u);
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

    /* Register the real built-ins, then a recording stub for every other name. */
    PcodePrims_Reset();
    PcodePrims_Init();
    int realCount = PcodePrims_Count();

    uint32_t primCount = 0;
    const ObjectEntry *prims = Object_Table(obj, OBJECT_TABLE_PRIMS, &primCount);
    int stubbed = 0;
    memset(g_stub_hits, 0, sizeof g_stub_hits);
    memset(g_stub_names, 0, sizeof g_stub_names);
    for (uint32_t i = 0; i < primCount && stubbed < PROBE_MAX; i++) {
        if (prims[i].name == NULL) continue;
        if (PcodePrims_FindByName(prims[i].name) != NULL) continue; /* real prim */
        g_stub_names[stubbed] = prims[i].name;
        if (PcodePrims_Register(prims[i].name, -1, (int)prims[i].aux,
                                g_stub_fns[stubbed]) != PCODE_PRIM_OK) {
            g_stub_names[stubbed] = NULL; /* dup name etc. — skip this slot */
            continue;
        }
        stubbed++;
    }

    /* Fresh spawn so member+0x60 starts clean, then run the batch with stubs. */
    EntityPool_Init(&pool);
    Entity_World_Spawn(&pool, map, &espawn);
    World_Init(&world, &pool, obj);
    World_SpawnServices(&world, slots, types, n, &sp);

    printf("=== prims_probe (COMPANY) ===\n");
    printf("map %s: %d actors, %d real prims, %d recording stubs\n",
           mapName, spawned, realCount, stubbed);
    printf("spawn batch: attempted=%u ran=%u faults=%u +0x60 set=%u\n",
           sp.attempted, sp.ran, sp.faults, sp.member24Set);

    /* Sort the stub slots by descending hit count and print the frequency table. */
    static int order[PROBE_MAX];
    int shown = 0;
    for (int i = 0; i < stubbed; i++) order[i] = i;
    qsort(order, (size_t)stubbed, sizeof order[0], cmp_desc);

    printf("\nunregistered-prim call frequency (COMPANY spawn, %d actors):\n", n);
    printf("    %-26s %s\n", "prim", "calls");
    for (int i = 0; i < stubbed; i++) {
        int s = order[i];
        if (g_stub_hits[s] == 0) break;
        printf("    %-26s %u\n", g_stub_names[s], g_stub_hits[s]);
        shown++;
    }
    uint32_t total = 0;
    for (int i = 0; i < stubbed; i++) total += g_stub_hits[i];
    printf("    %-26s %u  (%d distinct prims called)\n", "TOTAL", total, shown);

    /* What does the retail player constructor need? Run player_spawn on a fresh
     * actor with every unregistered prim stubbed and report the same tally. */
    {
        int      pslot;
        uint32_t flags;
        uint32_t pcsav;
        int      prc;

        memset(g_stub_hits, 0, sizeof g_stub_hits);
        pslot = Entity_Spawn(&pool, 960.0f, -824.0f, 48.0f, -1.5707963f, 0.0f, 0.0f);
        if (pslot >= 0) {
            Entity *pe = Entity_At(&pool, pslot);
            flags = Entity_GetRaw(pe, ENTITY_O_FLAGS / 4u);
            flags |= 0x04000000u; flags &= ~0x00000004u; flags |= 0x000000a0u;
            Entity_SetRaw(pe, ENTITY_O_FLAGS / 4u, flags);
            pcsav = Entity_GetRaw(pe, ENTITY_O_PCSAV_FLAG / 4u);
            pcsav |= 0x00004000u;
            Entity_SetRaw(pe, ENTITY_O_PCSAV_FLAG / 4u, pcsav);
            Entity_SetInt(pe, ENTITY_O_SPAWNER / 4u, -1);
            prc = World_RunActorType(&world, pslot, "player_spawn");
            printf("\nplayer_spawn: slot=%d rc=%d\n", pslot, prc);
            for (int i = 0; i < stubbed; i++) order[i] = i;
            qsort(order, (size_t)stubbed, sizeof order[0], cmp_desc);
            printf("unregistered-prim calls during player_spawn:\n");
            shown = 0;
            for (int i = 0; i < stubbed; i++) {
                int st = order[i];
                if (g_stub_hits[st] == 0) break;
                printf("    %-26s %u\n", g_stub_names[st], g_stub_hits[st]);
                shown++;
            }
            if (shown == 0)
                printf("    (none)\n");
        }
    }

    Object_Free(obj);
    if (rpcBuf != NULL) Resource_Free(rpcBuf);
    Zone_Destroy(zone);
    Resource_Shutdown();
    return 0;
}
