/*
 * world_script_selftest.c — script host providers + level start (no assets).
 * Drives the REAL prims through the REAL providers over a synthetic map: the
 * earlier version stubbed the prim layer, so it could not notice that the live
 * engine installed no key-value or random provider at all.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "map/map.h"
#include "pcode/prims.h"
#include "world/world.h"
#include "world/world_level.h"
#include "world/world_script.h"

void PAL_Log(const char *m) { (void)m; }
void *PAL_Mem_Alloc(size_t n) { return malloc(n); }
void  PAL_Mem_Free(void *p) { free(p); }
double Engine_TotalTime(void) { return 12.5; }
const MapKeyValuePair *Map_FindKey(const Map *m, uint32_t a, const char *k)
{ (void)m; (void)a; (void)k; return NULL; }

static int checks, failures;
#define CHECK(c, m) do { checks++; if (!(c)) { failures++; printf("  FAIL %s (line %d)\n", m, __LINE__); } } while (0)

static MapKeyValuePair kv[32];
static int32_t         idx[32];
static MapWorldActor   wa[8];
static Map             map;
static EntityPool      pool;
static World           w;
static PcodeObject     obj;
static ObjectEntry     nats[7], svcs[8];
static uint8_t         blob[256];
static int             nkv;

static void actor(int i, int poly, const char *const *pairs)
{
    wa[i].polyIndex = poly; wa[i].origin[0] = 100.0f * (float)(i + 1);
    wa[i].kvIndices = &idx[nkv]; wa[i].kvCount = 0;
    for (; pairs[0] != NULL; pairs += 2) {
        strncpy(kv[nkv].key, pairs[0], MAP_KV_LEN); strncpy(kv[nkv].value, pairs[1], MAP_KV_LEN);
        idx[nkv] = nkv; nkv++; wa[i].kvCount++;
    }
}
static PcodeValue call(const char *name, int self, int n, const PcodeValue *a)
{
    PcodeValue r; memset(&r, 0, sizeof r);
    PcodeVm_SetSelf(&w.vm, Entity_VMSelf(&pool, 0), self);
    (void)PcodePrim_Call(PcodePrims_FindByName(name), &w.vm, a, n, &r);
    return r;
}
static int reclaim(void *p, int slot) { World_DestroyActor(&w, p, slot); return 1; }
static PcodeValue vi(int i)         { PcodeValue v; v.tag = PCV_INT; v.v.i = i; return v; }
static PcodeValue ve(int i)         { PcodeValue v; v.tag = PCV_ENTITY; v.v.i = i; return v; }
static PcodeValue vf(float f)       { PcodeValue v; v.tag = PCV_FLOAT; v.v.f = f; return v; }
static PcodeValue vs(const char *s) { PcodeValue v; v.tag = PCV_STRING; v.v.s = s; return v; }

int main(void)
{
    static const char *const a0[] = { "actortype", "thing", "SKILL_health", "-12.5", "n", "1", "N", "2.5e1", "normal", "0 -1 .5", NULL };
    static const char *const a1[] = { "actortype", "startspot", "fromlevel", "start", "roll", "-90", NULL };
    static const char *const a2[] = { "actortype", "startspot", "fromlevel", "SEWER", "roll", "180", NULL };
    static const char *const a3[] = { "actortype", "thing", "netgame", "NOCTC", "netgame", "NOSINGLE", NULL };
    static const char *const a4[] = { "actortype", "thing", "NOSKILL", "2", NULL };
    static const char *const a5[] = { "name", "door", NULL };
    static const char *const nn[7] = { "AMsg", "AMsgParm1", "AMsgParm2", "AMsgParm3", "AMsgParm4", "rule_netgame", "rule_skill" };
    static const char *const sn[5] = { "thing", "GenericPolyobj", "def_polyobj", "common_pre", "netgame_NoAllowSin" };
    PcodeValue a[4], r;
    WorldLevelStats st;
    WorldStartSpot spot;
    int i, child, before;

    actor(0, -1, a0); actor(1, -1, a1); actor(2, -1, a2); actor(3, -1, a3); actor(4, -1, a4); actor(5, 3, a5);
    map.worldActors = wa; map.worldActorCount = 6; map.kvpairs = kv; map.kvCount = (uint32_t)nkv;

    /* services: every one is `routine header; I_END`, except NoAllowSin which sets
     * AMsg = 1.0; the other netgame_* queries are absent => they echo mode 0 */
    obj.blob = blob; obj.blobSize = sizeof blob; obj.code = blob + OBJECT_HEADER_SIZE;
    obj.codeSize = sizeof blob - OBJECT_HEADER_SIZE;
    for (i = 0; i < 7; i++) { nats[i].name = nn[i]; nats[i].aux = i > 4 ? OBJECT_VTYPE_INT : OBJECT_VTYPE_FLOAT; }
    obj.nats = nats; obj.natCount = 7;
    for (i = 0; i < 5; i++) { svcs[i].name = sn[i]; svcs[i].codeAddr = OBJECT_HEADER_SIZE + (uint32_t)i * 16u; }
    obj.services = svcs; obj.serviceCount = 5;
    {
        extern const char *Pcode_OpcodeName(unsigned);
        uint8_t *c = obj.blob == blob ? blob + OBJECT_HEADER_SIZE : NULL;
        float one = 1.0f; unsigned op = 0;
        for (i = 0; i < 5; i++) c[i * 16 + 1] = 0x7e;
        while (op < 139 && (Pcode_OpcodeName(op) == NULL || strncmp(Pcode_OpcodeName(op), "I_DPNF", 6) != 0)) op++;
        c[64 + 1] = 4; memcpy(c + 64 + 2, &one, 4); c[64 + 6] = (uint8_t)op; c[64 + 7] = 0; c[64 + 8] = 0x7e;
    }

    EntityPool_Init(&pool); World_Init(&w, &pool, &obj); World_EnableMessagePump(&w, 1);
    PcodePrims_Init();
    World_InstallScriptSpawn(&w, (struct Map *)&map, &pool);
    World_SeedRand(1u);

    /* single player, skill 2: NOSINGLE and NOSKILL 2 actors stay out, and of the two
     * start spots only fromlevel=start is offered */
    World_SetNatural(&w, "rule_skill", 2.0f);
    CHECK(World_SpawnLevel(&w, &map, &pool, "COMPANY", "", &st) == 2, "thing + polyobj spawned");
    CHECK(st.filtered == 3 && st.startSpots == 1, "NOSINGLE, NOSKILL 2 and the SEWER spot filtered");
    CHECK(Entity_IsLive(&pool, 1) && !Entity_IsLive(&pool, 0), "filling starts at slot 1");
    CHECK(Entity_HasFlag(Entity_At(&pool, 2), ENTITY_FLAG_POLYOBJ) && Entity_GetInt(Entity_At(&pool, 2), 2) == 3, "polyobj index and flag");
    CHECK(World_PickStartSpot(&spot) == 1 && spot.x == 200.0f && spot.yaw < -1.57f && spot.yaw > -1.58f, "start spot position and yaw");

    EntityPool_Init(&pool); World_SetNatural(&w, "rule_skill", 1.0f);
    CHECK(World_SpawnLevel(&w, &map, &pool, "COMPANY", "sewer", &st) == 3, "skill 1 keeps the NOSKILL 2 actor");
    CHECK(World_PickStartSpot(&spot) == 1 && spot.x == 300.0f, "arriving from SEWER uses its spot");
    EntityPool_Init(&pool);
    World_SpawnLevel(&w, &map, &pool, "COMPANY", "company", &st);
    CHECK(World_PickStartSpot(&spot) == 1 && spot.x == 200.0f, "arriving from itself is a fresh start");

    /* key-values through the prims; self and entity arguments arrive ENTITY-tagged */
    a[0] = vs("skill_HEALTH"); a[1] = vf(3.0f);
    CHECK(call("keyValue", 1, 2, a).v.f == -12.5f, "keyValue, case-insensitive");
    a[0] = vs("absent"); CHECK(call("keyValue", 1, 2, a).v.f == 3.0f, "keyValue default");
    a[0] = ve(1); a[1] = vs("n"); a[2] = vf(0.0f);
    CHECK(call("keyValueFor", 2, 3, a).v.f == 1.0f, "keyValueFor another actor, first match");

    /* spawn: origin + yaw + spawner + clock, and NOTHING inherited */
    Entity_SetAngles(Entity_At(&pool, 1), 1.0f, 0.5f, 0.25f);
    Entity_SetInt(Entity_At(&pool, 1), 0x60 / 4, 77);
    a[0] = ve(1); r = call("spawn", 1, 1, a); child = r.v.i;
    CHECK(r.tag == PCV_INT && child > 1, "spawn(self) with an ENTITY tag");
    CHECK(Entity_KVIndex(Entity_At(&pool, child)) == -1 && Entity_GetInt(Entity_At(&pool, child), 0x60 / 4) == 0, "no key-values or routine inherited");
    CHECK(Entity_GetInt(Entity_At(&pool, child), 9) == 1 && Entity_GetFloat(Entity_At(&pool, child), 0xa4 / 4) == 1.0f && Entity_GetFloat(Entity_At(&pool, child), 0xa8 / 4) == 0.0f, "spawner and yaw only");
    a[1] = vf(7); a[2] = vf(8); a[3] = vf(9); r = call("spawnXYZ", 1, 4, a);
    CHECK(r.v.i > 0 && Entity_GetFloat(Entity_At(&pool, r.v.i), 0x6c / 4) == 8.0f, "spawnXYZ position");
    a[0].tag = PCV_INT; a[0].v.i = 0;
    CHECK(!Entity_IsLive(&pool, 0) && (r = call("spawn", 0, 1, a)).v.i > 0 && Entity_IsLive(&pool, r.v.i), "spawn(0) by a level service: slot 0 is free");
    a[0].v.i = -1;
    CHECK(call("spawn", 0, 1, a).v.i == -1, "no such spawner");

    /* 0x402660: what an actor carries goes with it, weapons (+0x140) and items (+0x138), and
     * what those carry; an item it has lost stays. The slots are free for the next actors. */
    {
        int s[6], k;

        before = (int)EntityPool_LiveCount(&pool);
        for (k = 0; k < 6; k++) s[k] = Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0);
        Entity_SetInt(Entity_At(&pool, s[0]), 0x140 / 4, s[1]);     /* two weapons */
        Entity_SetInt(Entity_At(&pool, s[1]), 0x140 / 4, s[2]);
        Entity_SetInt(Entity_At(&pool, s[0]), 0x138 / 4, s[3]);     /* an item with an item */
        Entity_SetInt(Entity_At(&pool, s[3]), 0x140 / 4, s[4]);
        World_DestroyActor(&w, &pool, s[0]);
        for (k = 0; k < 5; k++) CHECK(!Entity_IsLive(&pool, s[k]), "carried actors go too");
        CHECK(Entity_IsLive(&pool, s[5]) && (int)EntityPool_LiveCount(&pool) == before + 1, "nobody else");
        Entity_SetInt(Entity_At(&pool, s[5]), 0x138 / 4, s[4]);     /* not in use any more */
        Entity_SetInt(Entity_At(&pool, s[5]), 0x140 / 4, s[5]);     /* itself */
        World_DestroyActor(&w, &pool, s[5]);
        CHECK((int)EntityPool_LiveCount(&pool) == before, "a broken chain ends there");
        /* 0x401460: the same when the slot of a pending actor is wanted */
        for (k = 0; k < 3; k++) s[k] = Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0);
        Entity_SetInt(Entity_At(&pool, s[0]), 0x140 / 4, s[1]);
        Entity_SetInt(Entity_At(&pool, s[1]), 0x138 / 4, s[2]);
        Entity_OrFlags(Entity_At(&pool, s[0]), ENTITY_FLAG_PENDING_DESTROY);
        pool.reclaim = reclaim;
        pool.cursor = (uint32_t)s[0];
        CHECK(Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0) == s[0] && !Entity_IsLive(&pool, s[1]) && !Entity_IsLive(&pool, s[2]) &&
              (int)EntityPool_LiveCount(&pool) == before + 1, "a pending actor takes along what it carries");
        World_DestroyActor(&w, &pool, s[0]);
    }

    /* CRT rand: the documented MSVC sequence from seed 1 is 41, 18467, 6334 */
    World_SeedRand(1u);
    CHECK(PcodePrims_Rand() == 41 && PcodePrims_Rand() == 18467 && PcodePrims_Rand() == 6334, "CRT rand sequence");
    World_SeedRand(1u); a[0] = vi(1); r = call("frand", 1, 1, a);
    CHECK(r.v.f > 41.0f / 32768.0f, "frand divides by 32767, not 32768");

    before = PcodePrims_HasRand(); World_InstallScriptSpawn(NULL, NULL, NULL);
    CHECK(before && !PcodePrims_HasRand(), "clearing uninstalls the providers");
    printf("world_script_selftest: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
