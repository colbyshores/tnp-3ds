/*
 * world_realtest.c — runs the REAL spawn-time service driver over a REAL map.
 *
 * Where world_selftest.c is synthetic (hand-assembled bytecode, in-memory
 * object), this harness is the empirical counterpart: it mounts the shipped
 * packs, loads a real .VBM through the engine's resource/zone/map layers,
 * spawns its world actors with Entity_World_Spawn, then runs each spawned
 * actor's actortype service through World_SpawnServices and reports the numbers
 * the task asks for:
 *
 *   - how many actors' spawn services ran,
 *   - how many faulted (and on what),
 *   - how many entities end up with entity+0x60 (member 24) set — the key number,
 *     because member 24 is the per-frame routine the spawn service deposits.
 *
 * It then ticks a few frames to show the per-frame dispatch that member 24 feeds
 * still runs and stays fault-isolated.
 *
 * This is a REPORTER, not an assertion harness: real SCRIPTS.RPC services call
 * prims the port has not registered yet and use opcodes the VM does not
 * implement, so most fault early — that is the honest state of the port, and the
 * point is to measure it, not to hide it. It exits nonzero only on a setup
 * failure (pack/map/object could not be loaded), never because a script faulted.
 *
 *   make -f Makefile.world realtest
 *   make -f Makefile.world realtest MAPS=TC/MAPS.VPK TNP=TC/TNP.VPK MAP="MAPS\COMPANY.VBM"
 *
 * Links the real libpal.a / libasset.a (like the map lane's selftest) because it
 * goes through Resource/Zone/Map, which need PAL file IO and the VPK codec.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "world.h"
#include "../entity/entity.h"
#include "../map/map.h"
#include "../resource/resource.h"
#include "../zone/zone.h"
#include "../pcode/object.h"
#include "pal.h"

#define MAX_ACTORS ENTITY_MAX_SLOTS

/* One distinct actortype seen in the batch, with its tallies. */
typedef struct {
    const char *name;
    int  attempted;
    int  member24;
    int  faults;
} TypeTally;

static TypeTally tally[MAX_ACTORS];
static int       tallyCount;

static TypeTally *tally_find(const char *name)
{
    int i;

    for (i = 0; i < tallyCount; i++) {
        if (strcmp(tally[i].name, name) == 0) {
            return &tally[i];
        }
    }
    if (tallyCount >= MAX_ACTORS) {
        return NULL;
    }
    tally[tallyCount].name      = name;
    tally[tallyCount].attempted = 0;
    tally[tallyCount].member24  = 0;
    tally[tallyCount].faults    = 0;
    return &tally[tallyCount++];
}

static int cmp_tally(const void *a, const void *b)
{
    const TypeTally *x = (const TypeTally *)a;
    const TypeTally *y = (const TypeTally *)b;

    if (y->attempted != x->attempted) {
        return y->attempted - x->attempted;   /* busiest first */
    }
    return strcmp(x->name, y->name);
}

int main(int argc, char **argv)
{
    const char *mapsPack = (argc > 1) ? argv[1] : "TC/MAPS.VPK";
    const char *tnpPack  = (argc > 2) ? argv[2] : "TC/TNP.VPK";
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
    int               slot, i, n = 0;
    int               member24Before = 0;
    int               totalTickRuns = 0;
    int               frame;
    WorldSpawnStats   sp;

    static int         slots[MAX_ACTORS];
    static const char *types[MAX_ACTORS];
    static char        typeStore[MAX_ACTORS][33];

    if (PAL_Init() != PAL_OK) {
        fprintf(stderr, "PAL_Init failed\n");
        return 2;
    }
    if (Resource_Init(mapsPack) != RESOURCE_OK) {
        fprintf(stderr, "Resource_Init('%s') failed\n", mapsPack);
        return 2;
    }
    if (Resource_Mount(tnpPack) != RESOURCE_OK) {
        fprintf(stderr, "Resource_Mount('%s') failed\n", tnpPack);
        return 2;
    }
    zone = Zone_Create("world_realtest", 96u * 1024u * 1024u);
    if (zone == NULL) {
        fprintf(stderr, "Zone_Create failed\n");
        return 2;
    }
    Zone_SetCurrent(zone);

    /* --- the real SCRIPTS.RPC object ----------------------------------- */
    if (Resource_LoadFile("SCRIPTS.RPC", &rpcBuf, &rpcLen) != RESOURCE_OK || rpcBuf == NULL) {
        fprintf(stderr, "could not load SCRIPTS.RPC from the mounted packs\n");
        return 2;
    }
    if (Object_Load((const uint8_t *)rpcBuf, rpcLen, &obj, &warn) != OBJECT_OK || obj == NULL) {
        fprintf(stderr, "Object_Load(SCRIPTS.RPC) failed\n");
        return 2;
    }
    /* Object_Load borrows the blob (object.c keeps o->blob and points names and
     * code into it; Object_Free does not release it), so rpcBuf must outlive obj.
     * It is released at the end, after Object_Free. */

    /* --- a real map ----------------------------------------------------- */
    map = Map_Load(mapName);
    if (map == NULL) {
        fprintf(stderr, "Map_Load('%s') failed: %s\n", mapName, Map_LastError());
        return 2;
    }

    /* --- spawn the world actors ---------------------------------------- */
    EntityPool_Init(&pool);
    spawned = Entity_World_Spawn(&pool, map, &espawn);

    /* member 24 before the services run: the engine sets it only via pcode, so a
     * freshly spawned entity carries +0x60 == 0. Record it to prove the delta. */
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        if (Entity_IsLive(&pool, slot)
            && Entity_GetInt(Entity_At(&pool, slot), WORLD_MEMBER_SCRIPT_ROUTINE) > 0) {
            member24Before++;
        }
    }

    /* --- build the (slot, actortype) batch the engine would run --------- */
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        int32_t kv;
        const MapKeyValuePair *kvp;
        const char *at = NULL;

        if (!Entity_IsLive(&pool, slot)) {
            continue;
        }
        kv = Entity_KVIndex(Entity_At(&pool, slot));   /* +0x134 world-actor index */
        if (kv < 0) {
            continue;
        }
        kvp = Map_FindKey(map, (uint32_t)kv, "actortype");
        if (kvp != NULL && kvp->value[0] != '\0') {
            at = kvp->value;
        } else if (map->worldActors[kv].polyIndex >= 0) {
            at = "def_polyobj";                        /* the polyobj default */
        }
        if (at == NULL || n >= MAX_ACTORS) {
            continue;
        }
        strncpy(typeStore[n], at, sizeof typeStore[n] - 1u);
        typeStore[n][sizeof typeStore[n] - 1u] = '\0';
        slots[n] = slot;
        types[n] = typeStore[n];
        n++;
    }

    /* --- run every spawn service once ---------------------------------- */
    World_Init(&world, &pool, obj);
    World_SpawnServices(&world, slots, types, n, &sp);

    /* per-type tallies (each slot faults at most once within the batch). */
    for (i = 0; i < n; i++) {
        TypeTally *t = tally_find(types[i]);
        int live24;
        if (t == NULL) {
            continue;
        }
        t->attempted++;
        live24 = Entity_IsLive(&pool, slots[i])
                 && Entity_GetInt(Entity_At(&pool, slots[i]), WORLD_MEMBER_SCRIPT_ROUTINE) > 0;
        if (live24) {
            t->member24++;
        }
        if (World_SlotFaults(&world, slots[i]) > 0u) {
            t->faults++;
        }
    }

    /* --- report --------------------------------------------------------- */
    printf("=== world_realtest ===\n");
    printf("packs:   maps=%s  tnp=%s\n", mapsPack, tnpPack);
    printf("object:  SCRIPTS.RPC  %u services, %u routines\n",
           obj->serviceCount, obj->routineCount);
    printf("map:     %s\n", mapName);
    printf("spawn:   worldActors=%u  polyobj=%u  spawnPoints=%u  noActorType=%u  "
           "startSpots=%u  entitiesSpawned=%d\n",
           espawn.worldActors, espawn.polyobjActors, espawn.spawnPointActors,
           espawn.noActorType, espawn.startSpots, spawned);
    printf("         entities with entity+0x60 set BEFORE services: %d\n", member24Before);
    printf("\n");
    printf("spawn services (World_SpawnServices over %d actors):\n", n);
    printf("  attempted        = %u\n", sp.attempted);
    printf("  servicesFound    = %u\n", sp.servicesFound);
    printf("  notFound         = %u   (actortype has no Services entry)\n", sp.notFound);
    printf("  ran              = %u\n", sp.ran);
    printf("  faults           = %u   (isolated; did not stop the batch)\n", sp.faults);
    printf("  stepLimitFaults  = %u\n", sp.stepLimitFaults);
    printf("  >>> entity+0x60 set AFTER services = %u   (the key number)\n", sp.member24Set);
    printf("  destroyedDuringRun = %u\n", sp.destroyedDuringRun);
    printf("\n");

    qsort(tally, (size_t)tallyCount, sizeof tally[0], cmp_tally);
    printf("  per-actortype (top %d by count): name  attempted  +0x60set  faulted\n",
           tallyCount < 16 ? tallyCount : 16);
    for (i = 0; i < tallyCount && i < 16; i++) {
        printf("    %-24s %5d  %5d  %5d\n",
               tally[i].name, tally[i].attempted, tally[i].member24, tally[i].faults);
    }
    printf("\n");

    /* --- per-frame dispatch still works and stays isolated -------------- */
    World_ResetStats(&world);
    for (frame = 1; frame <= 5; frame++) {
        totalTickRuns += World_Tick(&world, 1.0f / 60.0f);
    }
    printf("after 5 World_Tick frames:\n");
    printf("  total per-frame runs = %d\n", totalTickRuns);
    printf("  tick faults          = %u   (routines that faulted are isolated)\n",
           World_FaultCount(&world));
    printf("  entities with +0x60  = %u   (these are the ones World_Tick drives)\n",
           sp.member24Set);

    Object_Free(obj);
    if (rpcBuf != NULL) {
        Resource_Free(rpcBuf);   /* the object borrowed it; release only now */
    }
    Zone_Destroy(zone);
    Resource_Shutdown();
    return 0;
}
