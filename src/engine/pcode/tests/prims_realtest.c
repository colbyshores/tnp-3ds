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
#include "opcodes.h"
#include "vm.h"
#include "pal.h"

extern const char *PcodeVm_FaultText(int fault);

#define MAX_ACTORS ENTITY_MAX_SLOTS

/*
 * Fault classification through vm.c's PcodeVm_FaultProbe seam.
 *
 * The per-actor histogram only reports the LAST fault of each spawn service, so
 * 156 type-errors could be one opcode or forty. The probe fires at each fault
 * SITE — opcode byte, fault code, and the two tags in play — so tallying it gives
 * the classification tables this pass needs. Tally is installed only around the
 * "with prims" pass (the canonical configuration: all 27 built-ins registered),
 * so the numbers describe the shipped registry, not the 0-prim baseline.
 */
#define PROBE_MAX_ROWS 512

typedef struct {
    unsigned opcode;
    int      fault;
    int      fromTag;
    int      toTag;
    int      count;
} FaultRow;

static FaultRow g_probeRows[PROBE_MAX_ROWS];
static size_t   g_probeRows_n;
static int      g_probeDropped;

static void fault_probe(unsigned opcode, int fault, int fromTag, int toTag)
{
    size_t i;

    for (i = 0; i < g_probeRows_n; i++) {
        if (g_probeRows[i].opcode == opcode && g_probeRows[i].fault == fault &&
            g_probeRows[i].fromTag == fromTag && g_probeRows[i].toTag == toTag) {
            g_probeRows[i].count++;
            return;
        }
    }
    if (g_probeRows_n < PROBE_MAX_ROWS) {
        g_probeRows[g_probeRows_n].opcode  = opcode;
        g_probeRows[g_probeRows_n].fault   = fault;
        g_probeRows[g_probeRows_n].fromTag = fromTag;
        g_probeRows[g_probeRows_n].toTag   = toTag;
        g_probeRows[g_probeRows_n].count   = 1;
        g_probeRows_n++;
        return;
    }
    g_probeDropped++;
}

/* PcodeValueType tag -> short name (vm.h). -1 is the probe's "no tag in play". */
static const char *tag_name(int tag)
{
    switch (tag) {
    case -1:                 return "-";
    case PCV_VOID:           return "void";
    case PCV_INT:            return "int";
    case PCV_FLOAT:          return "float";
    case PCV_STRING:         return "string";
    case PCV_CODE:           return "code";
    case PCV_ENTITY:         return "entity";
    case PCV_STRING_INDEX:   return "stridx";
    default:                 return "?";
    }
}

static int probe_row_cmp(const void *a, const void *b)
{
    const FaultRow *x = (const FaultRow *)a;
    const FaultRow *y = (const FaultRow *)b;

    if (x->count != y->count) return (y->count > x->count) - (y->count < x->count);
    if (x->opcode != y->opcode) return (int)x->opcode - (int)y->opcode;
    if (x->fromTag != y->fromTag) return x->fromTag - y->fromTag;
    return x->toTag - y->toTag;
}

static void probe_report(void)
{
    static FaultRow sorted[PROBE_MAX_ROWS];
    size_t n = g_probeRows_n;
    size_t i;
    int    unimpl_total = 0, type_total = 0, other_total = 0;

    if (n == 0) {
        printf("\n(no fault-probe samples)\n");
        return;
    }
    memcpy(sorted, g_probeRows, n * sizeof sorted[0]);
    qsort(sorted, n, sizeof sorted[0], probe_row_cmp);

    printf("\n=== (a) unimplemented-opcode classification (probe) ===\n");
    printf("    %-5s %-12s %s\n", "op", "count", "opcode");
    for (i = 0; i < n; i++) {
        if (sorted[i].fault == 7) {
            printf("    0x%02x %-12d %s\n", sorted[i].opcode, sorted[i].count,
                   Pcode_OpcodeName(sorted[i].opcode));
            unimpl_total += sorted[i].count;
        }
    }
    printf("    %-5s %-12d (subtotal)\n", "", unimpl_total);

    printf("\n=== (b) type-error classification by (opcode, fromTag, toTag) (probe) ===\n");
    printf("    %-5s %-12s %-22s %s -> %s\n", "op", "count", "opcode", "from", "to");
    for (i = 0; i < n; i++) {
        if (sorted[i].fault == 6) {
            printf("    0x%02x %-12d %-22s %s -> %s\n", sorted[i].opcode, sorted[i].count,
                   Pcode_OpcodeName(sorted[i].opcode),
                   tag_name(sorted[i].fromTag), tag_name(sorted[i].toTag));
            type_total += sorted[i].count;
        }
    }
    printf("    %-5s %-12d (subtotal)\n", "", type_total);

    for (i = 0; i < n; i++) {
        if (sorted[i].fault != 6 && sorted[i].fault != 7) other_total += sorted[i].count;
    }
    if (other_total != 0) {
        printf("\n    other probe faults: %d\n", other_total);
        for (i = 0; i < n; i++) {
            if (sorted[i].fault != 6 && sorted[i].fault != 7) {
                printf("    0x%02x %-12d %s %s\n", sorted[i].opcode, sorted[i].count,
                       PcodeVm_FaultText(sorted[i].fault), Pcode_OpcodeName(sorted[i].opcode));
            }
        }
    }
    if (g_probeDropped != 0) {
        printf("\n    (probe rows dropped: %d)\n", g_probeDropped);
    }
}

/*
 * Unregistered-prim name tally (the prims-lane analogue of the fault probe above).
 *
 * The 40 `prim-unregistered` faults each stop an actor at the FIRST unregistered
 * prim it reaches; the VM records no name, so the registry's observer seam (see
 * prims.h) reports the unresolved name once per miss. Installed only around the
 * canonical "with prims" pass, so the tally is exactly the names behind those 40
 * faults (one per faulting actor), not the 0-prim baseline.
 */
#define UNREG_MAX_ROWS 64

typedef struct {
    const char *name;
    int         count;
} UnregRow;

static UnregRow g_unreg[UNREG_MAX_ROWS];
static size_t   g_unreg_n;
static int      g_unreg_dropped;

static void unreg_observer(const char *name)
{
    size_t i;

    for (i = 0; i < g_unreg_n; i++) {
        if (strcmp(g_unreg[i].name, name) == 0) {
            g_unreg[i].count++;
            return;
        }
    }
    if (g_unreg_n < UNREG_MAX_ROWS) {
        g_unreg[g_unreg_n].name  = name;   /* borrowed from the object blob */
        g_unreg[g_unreg_n].count = 1;
        g_unreg_n++;
        return;
    }
    g_unreg_dropped++;
}

static int unreg_cmp(const void *a, const void *b)
{
    const UnregRow *x = (const UnregRow *)a;
    const UnregRow *y = (const UnregRow *)b;

    if (x->count != y->count) return (y->count > x->count) - (y->count < x->count);
    return strcmp(x->name, y->name);
}

static void unreg_report(void)
{
    static UnregRow sorted[UNREG_MAX_ROWS];
    size_t n = g_unreg_n;
    size_t i;
    int    total = 0;

    if (n == 0) {
        printf("\n(no unregistered-prim faults)\n");
        return;
    }
    memcpy(sorted, g_unreg, n * sizeof sorted[0]);
    qsort(sorted, n, sizeof sorted[0], unreg_cmp);
    printf("\n=== (c) prim-unregistered fault names (with prims, first-fault per actor) ===\n");
    printf("    %-26s %s\n", "prim", "faults");
    for (i = 0; i < n; i++) {
        printf("    %-26s %d\n", sorted[i].name, sorted[i].count);
        total += sorted[i].count;
    }
    printf("    %-26s %d  (%zu distinct prims)\n", "TOTAL", total, n);
    if (g_unreg_dropped != 0) {
        printf("\n    (unregistered rows dropped: %d)\n", g_unreg_dropped);
    }
}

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
    g_probeRows_n = 0;
    g_probeDropped = 0;
    PcodeVm_FaultProbe = fault_probe;
    g_unreg_n = 0;
    g_unreg_dropped = 0;
    PcodePrims_SetUnregisteredObserver(unreg_observer);
    fault_histogram(&world, &pool, map, obj, slots, types, n, "with prims");
    PcodePrims_SetUnregisteredObserver(NULL);
    PcodeVm_FaultProbe = NULL;
    probe_report();
    unreg_report();

    Object_Free(obj);
    if (rpcBuf != NULL) Resource_Free(rpcBuf);
    Zone_Destroy(zone);
    Resource_Shutdown();
    return 0;
}
