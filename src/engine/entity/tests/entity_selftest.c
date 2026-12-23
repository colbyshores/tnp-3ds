/*
 * entity_selftest.c — validation harness for the ENT lane (src/engine/entity).
 *
 *   entity_selftest [pack.vpk] [--map NAME] [--all] [--zone MiB] [--quiet]
 *
 * The pack path is an argument, never compiled in (PROJECT-SPEC §0.3). With no
 * pack the harness runs the synthetic half only; with one it also spawns from
 * real `.VBM` world actors through the engine's own Resource/Zone/MAP layers.
 *
 * What is asserted, and why each check is falsifiable:
 *
 *   Layout        sizeof(Entity) == 444, 512 * 444 == 0x37800 (the engine's
 *                 a_actors allocation size), and this lane's 444 agrees with
 *                 PC_ENTITY_SIZE_BYTES in pcode/vm.h — the two lanes disagree
 *                 loudly at compile time if either changes.
 *   Member range  every member 0..110 maps to 4*m with 4*m+4 <= 444; 111..255
 *                 are rejected (the original let them spill into the next
 *                 entity, entity-members.md §0).
 *   Init values   the pinned initial state of FUN_00401370 field by field, plus
 *                 "every byte the initialiser does not write is zero" — which is
 *                 what catches an accessor aimed at the wrong offset.
 *   Synthetic map a hand-built Map with world actors + kvpairs exercises every
 *                 spawn-key handler and asserts the entity BYTES at the pinned
 *                 offsets: origin +0x68/6c/70, yaw +0xa4, pitch +0xa8, roll
 *                 +0xac, radius +0xdc, height +0xe0, centroid +0x110/+0x3c/+0x38,
 *                 the +0x134 world-actor index, the +0x08 polyobj arm with flag
 *                 bit 15, and the in-use bit at +0x11c bit 31.
 *   Pool          512 distinct slots in order, the 513th fails, a destroyed slot
 *                 is reused, a pending-destruction slot is taken over, and the
 *                 VM base is the slot's own 444 bytes with no neighbour spill.
 *   Real maps     every live entity is re-derived from the map it came from
 *                 (origin == the world-actor origin, each angle == the deg->rad
 *                 of its KV, +0x134 == the actor index, polyobj arm + flag for
 *                 polyIndex >= 0). --all runs it over every .VBM in the pack.
 *
 * This is a test harness, not engine code: it uses stdio and libc strtof, and it
 * links the zone/resource/map subsystems to build real maps. The module under
 * test does none of that.
 *
 * Provenance: original.
 */
#include "entity.h"

#include "../pcode/vm.h"   /* PC_ENTITY_SIZE_BYTES / PC_ENTITY_MEMBER_COUNT */

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The lane's own dword-index macro is internal to entity.c; the harness needs
 * the same arithmetic to poke raw members. */
#define MBYTE(byteOff) ((unsigned)((byteOff) / 4u))

static int failures;
static int checks;
static int quiet;

static void check(int ok, const char *what, const char *detail)
{
    checks++;
    if (ok) {
        if (!quiet) {
            printf("  ok    %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
        }
        return;
    }
    failures++;
    printf("  FAIL  %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
}

static void note(const char *fmt, ...)
{
    va_list ap;

    if (quiet) {
        return;
    }
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ */
/* Byte-level helpers                                                  */
/* ------------------------------------------------------------------ */

static uint32_t bits_of_float(float f)
{
    uint32_t bits;
    memcpy(&bits, &f, sizeof bits);
    return bits;
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static int float_eq(float a, float b)
{
    return bits_of_float(a) == bits_of_float(b);
}

/* Assert the raw little-endian bytes at a byte offset equal a float's bits: this
 * checks the offset AND the encoding, which a typed getter would hide. */
static void check_f32_at(const Entity *e, unsigned byteOff, float expect, const char *what)
{
    uint32_t got = rd32(e->bytes + byteOff);
    char detail[112];

    snprintf(detail, sizeof detail, "+0x%03x got 0x%08x want 0x%08x (%g)",
             byteOff, got, bits_of_float(expect), (double) expect);
    check(got == bits_of_float(expect), what, detail);
}

static void check_u32_at(const Entity *e, unsigned byteOff, uint32_t expect, const char *what)
{
    uint32_t got = rd32(e->bytes + byteOff);
    char detail[112];

    snprintf(detail, sizeof detail, "+0x%03x got 0x%08x want 0x%08x", byteOff, got, expect);
    check(got == expect, what, detail);
}

/* ------------------------------------------------------------------ */
/* 1. Layout and member range                                          */
/* ------------------------------------------------------------------ */

_Static_assert(sizeof(Entity) == 444, "Entity is 444 bytes");
_Static_assert(ENTITY_MAX_SLOTS * ENTITY_STRIDE_BYTES == 0x37800u, "512 x 444 == a_actors");
/* The two lanes must agree: the VM addresses members against its own constant,
 * this lane sizes the buffer against ENTITY_SIZE_BYTES. */
_Static_assert(ENTITY_SIZE_BYTES == PC_ENTITY_SIZE_BYTES,
               "entity.h and pcode/vm.h disagree on the entity size");
_Static_assert(ENTITY_MEMBER_COUNT == PC_ENTITY_MEMBER_COUNT,
               "entity.h and pcode/vm.h disagree on the member count");

static void test_layout(void)
{
    note("layout\n");
    check(sizeof(Entity) == ENTITY_SIZE_BYTES, "sizeof(Entity) == 444", NULL);
    check(ENTITY_MAX_SLOTS == 512, "512 slots", NULL);
    check(Entity_VMSelfSize() == 444, "Entity_VMSelfSize() == 444", NULL);
    check(ENTITY_SIZE_BYTES == PC_ENTITY_SIZE_BYTES, "matches PC_ENTITY_SIZE_BYTES", NULL);
    check(ENTITY_MEMBER_COUNT == PC_ENTITY_MEMBER_COUNT, "matches PC_ENTITY_MEMBER_COUNT", NULL);
}

static void test_member_range(void)
{
    unsigned m;
    int allInside = 1;
    int allRejected = 1;
    int exact = 1;
    size_t off = 0;

    note("member index range\n");
    for (m = 0; m <= 110u; m++) {
        if (Entity_MemberOffset(m, &off) != ENTITY_OK) {
            allInside = 0;
            continue;
        }
        if (off + 4u > (size_t)ENTITY_SIZE_BYTES) {
            allInside = 0;
        }
        if (off != (size_t)m * 4u) {
            exact = 0;
        }
    }
    for (m = 111u; m <= 255u; m++) {
        if (Entity_MemberOffset(m, &off) != ENTITY_ERR_RANGE) {
            allRejected = 0;
        }
    }
    check(allInside, "members 0..110 all lie inside the 444 bytes", NULL);
    check(exact, "member m maps to byte 4*m exactly", NULL);
    check(allRejected, "members 111..255 are rejected (the original let them spill)", NULL);
    check(Entity_MemberOffset(110u, &off) == ENTITY_OK && off == 440u
          && off + 4u == (size_t)ENTITY_SIZE_BYTES,
          "member 110 is the last whole dword (440..443)", NULL);
    check(Entity_MemberOffset(111u, NULL) == ENTITY_ERR_ARG, "NULL out-param is an arg error", NULL);
}

/* ------------------------------------------------------------------ */
/* 2. Pinned initial state (FUN_00401370)                              */
/* ------------------------------------------------------------------ */

static void test_init_values(void)
{
    static Entity e;
    static const unsigned initialised[] = {
        0x20u, 0x24u, 0x64u, 0xdcu, 0xe0u, 0xe4u, 0xe8u, 0x11cu, 0x124u, 0x128u,
        0x130u, 0x134u, 0x138u, 0x13cu, 0x140u, 0x144u, 0x148u, 0x174u, 0x1b4u,
        0x1b8u
    };
    int allZero = 1;
    size_t i;

    note("pinned initial state\n");
    Entity_Init(&e);

    check_u32_at(&e, ENTITY_O_FLAGS, 0x88000000u, "flags +0x11c = 0x88000000");
    check(Entity_IsPresent(&e), "in-use bit (+0x11c bit 31) set by the initialiser", NULL);
    check_f32_at(&e, ENTITY_O_RADIUS, 2.0f, "collider radius +0xdc = 2.0");
    check_f32_at(&e, ENTITY_O_HEIGHT, 2.0f, "collider height +0xe0 = 2.0");
    check_f32_at(&e, ENTITY_O_E4, 0.5f, "+0xe4 = 0.5 (value pinned, meaning unknown)");
    check_f32_at(&e, ENTITY_O_MASS, 1.0f, "mass +0xe8 = 1.0");
    check_f32_at(&e, ENTITY_O_HSCALE, 1.0f, "hscale +0x124 = 1.0");
    check_f32_at(&e, ENTITY_O_VSCALE, 1.0f, "vscale +0x128 = 1.0");
    check_f32_at(&e, ENTITY_O_ANIM_SPEED, 1.0f, "anim speed +0x174 = 1.0");
    check_u32_at(&e, ENTITY_O_ANGLE_DIRTY, 2u, "+0x130 = 2");
    check_u32_at(&e, ENTITY_O_FLOORREF, 0xffffffffu, "+0x20 = -1");
    check_u32_at(&e, ENTITY_O_SPAWNER, 0xffffffffu, "spawner +0x24 = -1");
    check_u32_at(&e, ENTITY_O_KV_INDEX, 0xffffffffu, "kv index +0x134 = -1");
    check_u32_at(&e, ENTITY_O_ITEM_CHAIN, 0xffffffffu, "item chain +0x138 = -1");
    check_u32_at(&e, ENTITY_O_13C, 0xffffffffu, "+0x13c = -1");
    check_u32_at(&e, ENTITY_O_WEAPON_CHAIN, 0xffffffffu, "weapon chain +0x140 = -1");
    check_u32_at(&e, ENTITY_O_144, 0xffffffffu, "+0x144 = -1");
    check_u32_at(&e, ENTITY_O_148, 0xffffffffu, "+0x148 = -1");
    check_u32_at(&e, ENTITY_O_1B4, 0xffffffffu, "+0x1b4 = -1");
    check(e.bytes[0x1b8] == 0xffu && e.bytes[0x1b9] == 0xffu
          && e.bytes[0x1ba] == 0u && e.bytes[0x1bb] == 0u,
          "+0x1b8 is an int16 -1, not a dword -1", NULL);
    check_f32_at(&e, ENTITY_O_NEXT_THINK, 0.0f, "next-think +0x64 = 0 via Entity_Init");
    Entity_InitTimed(&e, 12.5f);
    check_f32_at(&e, ENTITY_O_NEXT_THINK, 12.5f, "Entity_InitTimed writes +0x64");

    /* Everything the initialiser does not write must be zero. */
    Entity_Init(&e);
    for (i = 0; i < ENTITY_SIZE_BYTES && allZero; i++) {
        size_t k;
        int written = 0;

        for (k = 0; k < sizeof initialised / sizeof initialised[0]; k++) {
            if (i >= initialised[k] && i < initialised[k] + 4u) {
                written = 1;
                break;
            }
        }
        if (!written && e.bytes[i] != 0u) {
            allZero = 0;
        }
    }
    check(allZero, "every byte the initialiser does not write is zero", NULL);

    /* Accessor/offset agreement: the typed getters must read the same bytes the
     * raw member path does. */
    Entity_Init(&e);
    Entity_SetFloat(&e, MBYTE(ENTITY_O_ORIGIN_Y), -3.5f);
    check_f32_at(&e, ENTITY_O_ORIGIN_Y, -3.5f, "Entity_SetFloat writes the pinned offset");
    check(float_eq(Entity_GetFloat(&e, MBYTE(ENTITY_O_ORIGIN_Y)), -3.5f),
          "Entity_GetFloat reads the pinned offset", NULL);
    Entity_Init(&e);
    check(Entity_SetFloat(&e, 111u, 1.0f) == ENTITY_ERR_RANGE,
          "a typed write to member 111 is refused", NULL);
    check(Entity_GetRaw(&e, 999u) == 0u, "an out-of-range read returns 0", NULL);
}

/* ------------------------------------------------------------------ */
/* 3. Synthetic map-ish actor list                                     */
/* ------------------------------------------------------------------ */

#define SYN_KV_MAX 32

static MapKeyValuePair synKvs[SYN_KV_MAX];
static int synKvCount;

static void syn_kv(int slot, const char *key, const char *value)
{
    size_t n;

    memset(&synKvs[slot], 0, sizeof synKvs[slot]);
    n = strlen(key);
    if (n > MAP_KV_LEN - 1u) {
        n = MAP_KV_LEN - 1u;
    }
    memcpy(synKvs[slot].key, key, n);
    n = strlen(value);
    if (n > MAP_KV_LEN - 1u) {
        n = MAP_KV_LEN - 1u;
    }
    memcpy(synKvs[slot].value, value, n);
    if (slot >= synKvCount) {
        synKvCount = slot + 1;
    }
}

static int32_t synIdx0[] = { 0, 1, 2, 3 };
static int32_t synIdx1[] = { 4, 5, 6, 7 };
static int32_t synIdx2[] = { 8, 9 };
static int32_t synIdx3[] = { 10 };
static int32_t synIdx4[] = { 11, 12 };
static int32_t synIdx5[] = { 13, 14 };
static int32_t synIdx6[] = { 15, 16 };

static MapWorldActor synActors[] = {
    /* polyIndex, origin,            kvCount, kvIndices, _ */
    { -1, {  10.0f,  20.0f,  30.0f }, 4, synIdx0, 0 },  /* sprite prop      */
    { -1, { -100.5f,  0.0f,  12.25f }, 4, synIdx1, 0 }, /* rat: pitch + yaw */
    { -1, {   1.0f,   2.0f,   3.0f }, 2, synIdx2, 0 },  /* startspot: not an entity */
    { -1, {   5.0f,   6.0f,   7.0f }, 1, synIdx3, 0 },  /* no actortype: none     */
    {  2, {  40.0f,  50.0f,  60.0f }, 2, synIdx4, 0 },  /* polyobj door     */
    { -1, {   7.0f,   8.0f,   9.0f }, 2, synIdx5, 0 },  /* centroid         */
    { -1, {  11.0f,  12.0f,  13.0f }, 2, synIdx6, 0 }   /* normal: no-op    */
};

static Map synMap;

static void build_synthetic_map(void)
{
    syn_kv(0,  "actortype", "def_sprite");
    syn_kv(1,  "angle",     "90");
    syn_kv(2,  "name",      "pillow");
    syn_kv(3,  "radius",    "5.5");
    syn_kv(4,  "actortype", "rat");
    syn_kv(5,  "pitch",     "30");
    syn_kv(6,  "yaw",       "45");
    syn_kv(7,  "height",    "8");
    syn_kv(8,  "actortype", "startspot");
    syn_kv(9,  "roll",      "270");
    syn_kv(10, "classname", "light");
    syn_kv(11, "actortype", "slidingdoor");
    syn_kv(12, "angle",     "180");
    syn_kv(13, "actortype", "rat");
    syn_kv(14, "centroid",  "1.5 -2.25 3.5");
    syn_kv(15, "actortype", "def_sprite");
    syn_kv(16, "normal",    "0 0 1");

    memset(&synMap, 0, sizeof synMap);
    synMap.worldActorCount = (uint32_t)(sizeof synActors / sizeof synActors[0]);
    synMap.worldActors     = synActors;
    synMap.kvCount         = (uint32_t)synKvCount;
    synMap.kvpairs         = synKvs;
}

static int find_slot_by_kvindex(const EntityPool *pool, int32_t want)
{
    int slot;

    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        const Entity *e = Entity_ConstAt(pool, slot);

        if (e != NULL && Entity_IsPresent(e) && Entity_KVIndex(e) == want) {
            return slot;
        }
    }
    return -1;
}

static void test_synthetic_spawn(void)
{
    static EntityPool pool;
    EntityWorldSpawn stats;
    int spawned;
    int slot;

    note("synthetic world-actor spawn\n");
    build_synthetic_map();
    EntityPool_Init(&pool);
    memset(&stats, 0, sizeof stats);
    spawned = Entity_World_Spawn(&pool, &synMap, &stats);

    check(spawned == 5, "5 entities spawned from 7 world actors", NULL);
    check(stats.worldActors == 7u, "worldActors = 7", NULL);
    check(stats.polyobjActors == 1u, "polyobjActors = 1", NULL);
    check(stats.spawnPointActors == 6u, "spawnPointActors = 6", NULL);
    check(stats.startSpots == 1u, "startspot actor recorded, not spawned", NULL);
    check(stats.noActorType == 1u, "actor without actortype not spawned", NULL);
    check(stats.spawnFailed == 0u, "no spawn failures", NULL);
    check(EntityPool_LiveCount(&pool) == 5u, "pool live count = 5", NULL);

    /* actor 0: origin, heading from `angle`, radius */
    slot = find_slot_by_kvindex(&pool, 0);
    check(slot >= 0, "actor 0 has an entity (+0x134 = 0)", NULL);
    if (slot >= 0) {
        const Entity *e = Entity_ConstAt(&pool, slot);

        check_f32_at(e, ENTITY_O_ORIGIN_X, 10.0f, "origin x at +0x68");
        check_f32_at(e, ENTITY_O_ORIGIN_Y, 20.0f, "origin y at +0x6c");
        check_f32_at(e, ENTITY_O_ORIGIN_Z, 30.0f, "origin z at +0x70");
        check_f32_at(e, ENTITY_O_YAW, Entity_DegToRad(90.0f), "heading `angle` -> yaw +0xa4");
        check_f32_at(e, ENTITY_O_PITCH, 0.0f, "pitch +0xa8 untouched by `angle`");
        check_f32_at(e, ENTITY_O_ROLL, 0.0f, "roll +0xac untouched by `angle`");
        check_f32_at(e, ENTITY_O_RADIUS, 5.5f, "`radius` -> collider radius +0xdc");
        check_u32_at(e, ENTITY_O_STRING_INDEX, 0u, "`name` deferred: +0x1c stays 0");
        check(Entity_IsPresent(e), "present bit (+0x11c bit 31) set", NULL);
        check(!Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ), "no polyobj flag on a spawn point", NULL);
        check_u32_at(e, ENTITY_O_UNION_08, 0u, "+0x08 union untouched on a spawn point");
        check_u32_at(e, ENTITY_O_ANGLE_DIRTY, 2u, "+0x130 keeps its init value here");
    }

    /* actor 1: pitch, and the `yaw` key — which writes the roll slot */
    slot = find_slot_by_kvindex(&pool, 1);
    check(slot >= 0, "actor 1 has an entity", NULL);
    if (slot >= 0) {
        const Entity *e = Entity_ConstAt(&pool, slot);

        check_f32_at(e, ENTITY_O_ORIGIN_X, -100.5f, "negative origin x round-trips");
        check_f32_at(e, ENTITY_O_ORIGIN_Z, 12.25f, "fractional origin z round-trips");
        check_f32_at(e, ENTITY_O_PITCH, Entity_DegToRad(30.0f), "`pitch` -> +0xa8");
        check_f32_at(e, ENTITY_O_ROLL, Entity_DegToRad(45.0f), "`yaw` key -> +0xac (roll slot)");
        check_f32_at(e, ENTITY_O_YAW, 0.0f, "`yaw` key does NOT write the yaw slot");
        check_u32_at(e, ENTITY_O_ANGLE_DIRTY, 0u, "pitch/yaw handlers clear +0x130");
        check_f32_at(e, ENTITY_O_HEIGHT, 8.0f, "`height` -> collider height +0xe0");
    }

    /* actors 2 and 3 must not exist */
    check(find_slot_by_kvindex(&pool, 2) < 0, "startspot actor produced no entity", NULL);
    check(find_slot_by_kvindex(&pool, 3) < 0, "actortype-less actor produced no entity", NULL);

    /* actor 4: polyobj arm */
    slot = find_slot_by_kvindex(&pool, 4);
    check(slot >= 0, "polyobj actor has an entity", NULL);
    if (slot >= 0) {
        const Entity *e = Entity_ConstAt(&pool, slot);

        check_f32_at(e, ENTITY_O_ORIGIN_X, 40.0f, "polyobj origin x");
        check_f32_at(e, ENTITY_O_ORIGIN_Y, 50.0f, "polyobj origin y");
        check_f32_at(e, ENTITY_O_ORIGIN_Z, 60.0f, "polyobj origin z");
        check_u32_at(e, ENTITY_O_UNION_08, 2u, "polyobj index at +0x08");
        check(Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ), "polyobj flag bit 15 set", NULL);
        check_f32_at(e, ENTITY_O_YAW, Entity_DegToRad(180.0f), "polyobj `angle` -> yaw");
    }

    /* actor 5: centroid; actor 6: normal (empty handler) */
    slot = find_slot_by_kvindex(&pool, 5);
    check(slot >= 0, "centroid actor has an entity", NULL);
    if (slot >= 0) {
        const Entity *e = Entity_ConstAt(&pool, slot);

        check_f32_at(e, ENTITY_O_CENTROID_X, 1.5f, "`centroid` 1st float -> +0x110");
        check_f32_at(e, ENTITY_O_CENTROID_Y, -2.25f, "`centroid` 2nd float -> +0x3c");
        check_f32_at(e, ENTITY_O_CENTROID_Z, 3.5f, "`centroid` 3rd float -> +0x38");
    }
    slot = find_slot_by_kvindex(&pool, 6);
    check(slot >= 0, "normal actor has an entity", NULL);
    if (slot >= 0) {
        const Entity *e = Entity_ConstAt(&pool, slot);

        check_f32_at(e, ENTITY_O_YAW, 0.0f, "`normal` handler writes nothing (+0xa4)");
        check_f32_at(e, ENTITY_O_PITCH, 0.0f, "`normal` handler writes nothing (+0xa8)");
        check_f32_at(e, ENTITY_O_ROLL, 0.0f, "`normal` handler writes nothing (+0xac)");
    }
    check(stats.keysNoop == 1u, "the one `normal` KV counted as a pinned no-op", NULL);
    check(stats.keysApplied == 7u, "7 KV hits wrote entity bytes", NULL);
    check(stats.keysDeferred == 6u, "6 KV hits deferred to the string interner", NULL);
    check(stats.keysBadValue == 0u, "no synthetic value failed to parse", NULL);
    check(stats.keysUnrecognised == 0u, "every synthetic KV name is in the table", NULL);
    check(stats.keysApplied + stats.keysDeferred + stats.keysNoop
              + stats.keysBadValue + stats.keysUnrecognised
          == (uint32_t)(synMap.kvCount) - 3u,
          "every KV of every spawned actor is tallied exactly once "
          "(3 KVs belong to the two actors that spawn nothing)", NULL);

    /* The deg->rad literal: 90 degrees is pi/2 to float precision. */
    check(fabs((double)Entity_DegToRad(90.0f) - 1.5707963267948966) < 1e-6,
          "deg->rad matches pi/2", NULL);
    check(float_eq(Entity_DegToRad(0.0f), 0.0f), "0 deg -> 0 rad", NULL);

    /* The dispatch table on its own, without a map. */
    {
        Entity one;

        Entity_Init(&one);
        check(Entity_ApplySpawnKey(&one, "ANGLE", "45") == ENTITY_KEY_APPLIED,
              "key match is case-insensitive", NULL);
        check(Entity_ApplySpawnKey(&one, "startspot", "1") == ENTITY_KEY_NOT_IN_TABLE,
              "unknown key is not in the table", NULL);
        check(Entity_ApplySpawnKey(&one, "radius", "not-a-number") == ENTITY_KEY_BAD_VALUE,
              "a non-numeric value writes nothing and says why", NULL);
        check(float_eq(Entity_GetFloat(&one, MBYTE(ENTITY_O_RADIUS)), 2.0f),
              "a rejected `radius` leaves the pinned 2.0 in place", NULL);
        check(Entity_ApplySpawnKey(&one, "normal", "0 0 1") == ENTITY_KEY_NOOP,
              "`normal` is in the table and its handler is empty", NULL);
        check(Entity_ApplySpawnKey(&one, "name", "x") == ENTITY_KEY_DEFERRED,
              "`name` reports the interner deferral (PD-E4)", NULL);
        check(Entity_ApplySpawnKey(&one, "pitch", "-12.5") == ENTITY_KEY_APPLIED,
              "negative degrees parse", NULL);
        check(float_eq(Entity_GetFloat(&one, MBYTE(ENTITY_O_PITCH)), Entity_DegToRad(-12.5f)),
              "negative degrees land at +0xa8", NULL);
    }
}

/* ------------------------------------------------------------------ */
/* 4. Pool behaviour                                                   */
/* ------------------------------------------------------------------ */

static void test_pool(void)
{
    static EntityPool pool;
    int i;
    int first;

    note("pool\n");
    EntityPool_Init(&pool);
    check(EntityPool_LiveCount(&pool) == 0u, "fresh pool is empty", NULL);
    check(!Entity_IsPresent(&pool.slots[0]), "a fresh slot is not present", NULL);

    first = Entity_Spawn(&pool, 1.0f, 2.0f, 3.0f, 0.0f, 0.0f, 0.0f);
    check(first == 0, "first spawn takes slot 0", NULL);

    for (i = 1; i < ENTITY_MAX_SLOTS; i++) {
        if (Entity_Spawn(&pool, (float)i, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f) != i) {
            check(0, "round-robin hands out every slot in order", NULL);
            return;
        }
    }
    check(1, "512 slots all handed out, in order", NULL);
    check(EntityPool_LiveCount(&pool) == (uint32_t)ENTITY_MAX_SLOTS, "live count = 512", NULL);
    check(Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f) == ENTITY_ERR_FULL,
          "the 513th spawn reports full (PD-E2)", NULL);

    Entity_Destroy(&pool, 7);
    check(!Entity_IsLive(&pool, 7), "destroyed slot is no longer live", NULL);
    check(Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f) == 7,
          "a destroyed slot is reused by the round-robin scan", NULL);
    Entity_Destroy(&pool, 7);
    Entity_Destroy(&pool, 7);
    check(EntityPool_LiveCount(&pool) == (uint32_t)ENTITY_MAX_SLOTS - 1u,
          "destroying twice does not underflow the live count", NULL);

    /* Pending-destruction takeover (FUN_00401460 LAB_004014fa): with the pool
     * full, the only slot the scan can take is one flagged 0x02000000 — it is
     * destroyed and reused on the spot. */
    EntityPool_Init(&pool);
    for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
        (void)Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    check(Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f) == ENTITY_ERR_FULL,
          "a full pool with nothing pending stays full", NULL);
    Entity_OrFlags(Entity_At(&pool, 1), ENTITY_FLAG_PENDING_DESTROY);
    check(Entity_Spawn(&pool, 9.0f, 9.0f, 9.0f, 0.0f, 0.0f, 0.0f) == 1,
          "a pending-destruction slot is taken over while the pool is full", NULL);
    check(EntityPool_LiveCount(&pool) == (uint32_t)ENTITY_MAX_SLOTS,
          "takeover destroys then reallocates: the live count stays at 512", NULL);
    check(Entity_IsLive(&pool, 1)
          && float_eq(Entity_GetFloat(Entity_ConstAt(&pool, 1), MBYTE(ENTITY_O_ORIGIN_X)), 9.0f),
          "the taken-over slot carries the new origin and the pinned reset", NULL);
    check(!Entity_HasFlag(Entity_ConstAt(&pool, 1), ENTITY_FLAG_PENDING_DESTROY),
          "the taken-over slot lost the pending-destruction flag", NULL);
    check(float_eq(Entity_GetFloat(Entity_ConstAt(&pool, 1), MBYTE(ENTITY_O_RADIUS)), 2.0f),
          "the taken-over slot was re-initialised (radius back to 2.0)", NULL);

    /* Bounds and NULL robustness. */
    check(Entity_At(&pool, -1) == NULL && Entity_At(&pool, 512) == NULL,
          "slot bounds are enforced", NULL);
    check(Entity_VMSelf(&pool, -1) == NULL && Entity_VMSelf(&pool, 512) == NULL,
          "Entity_VMSelf bounds are enforced", NULL);
    check(Entity_Spawn(NULL, 0, 0, 0, 0, 0, 0) == ENTITY_ERR_ARG, "NULL pool is an arg error", NULL);
    check(Entity_World_Spawn(&pool, NULL, NULL) == ENTITY_ERR_ARG, "NULL map is an arg error", NULL);
    check(Entity_World_Spawn(NULL, &synMap, NULL) == ENTITY_ERR_ARG,
          "NULL pool with a map is an arg error", NULL);
    Entity_Init(NULL);
    EntityPool_Init(NULL);
    Entity_Destroy(NULL, 0);
    check(1, "NULL arguments do not crash", NULL);
    check(strcmp(Entity_StatusText(ENTITY_ERR_FULL), "entity pool full") == 0,
          "Entity_StatusText is stable", NULL);
}

/* ------------------------------------------------------------------ */
/* 5. The pcode VM handoff                                             */
/* ------------------------------------------------------------------ */

static void test_vm_handoff(void)
{
    static EntityPool pool;
    int slot;
    uint8_t *base;
    unsigned m;
    int inside = 1;
    int spilled = 0;
    uint32_t beforeNeighbour = 0u;

    note("pcode VM handoff\n");
    EntityPool_Init(&pool);
    slot = Entity_Spawn(&pool, 3.5f, -1.25f, 0.0f, 0.5f, 0.0f, 0.0f);
    base = (uint8_t *)Entity_VMSelf(&pool, slot);

    check(base == pool.slots[slot].bytes, "Entity_VMSelf is the slot's own 444 bytes", NULL);
    check(Entity_VMSelfSize() == (size_t)PC_ENTITY_SIZE_BYTES,
          "size matches PC_ENTITY_SIZE_BYTES", NULL);

    for (m = 0; m < (unsigned)PC_ENTITY_MEMBER_COUNT; m++) {
        if (4u * m + 4u > (unsigned)PC_ENTITY_SIZE_BYTES) {
            inside = 0;
        }
    }
    check(inside, "every VM member 4*m stays inside the slot", NULL);

    /* Write the last legal member through the VM base and prove the neighbour
     * slot is untouched — the exact spill the original allowed. The neighbour's
     * own member 110 is the pinned int16 -1 at +0x1b8, so compare against what
     * it held before rather than against zero. */
    if (slot + 1 < ENTITY_MAX_SLOTS) {
        beforeNeighbour = rd32(pool.slots[slot + 1].bytes + 4u * 110u);
    }
    base[4u * 110u + 0u] = 0x11;
    base[4u * 110u + 1u] = 0x22;
    base[4u * 110u + 2u] = 0x33;
    base[4u * 110u + 3u] = 0x44;
    check(Entity_GetRaw(Entity_ConstAt(&pool, slot), 110u) == 0x44332211u,
          "member 110 written via the VM base reads back", NULL);
    if (slot + 1 < ENTITY_MAX_SLOTS) {
        if (rd32(pool.slots[slot + 1].bytes + 4u * 110u) != beforeNeighbour) {
            spilled = 1;
        }
    }
    check(!spilled, "the write did not spill into the next slot", NULL);
    check(beforeNeighbour == 0x0000ffffu,
          "member 110 of a fresh slot is the pinned int16 -1 at +0x1b8", NULL);

    /* And the other direction: a typed write is what the VM reads at 4*m. */
    Entity_SetFloat(Entity_At(&pool, slot), MBYTE(ENTITY_O_ORIGIN_X), 7.25f);
    {
        uint32_t bits = rd32(base + 4u * (ENTITY_O_ORIGIN_X / 4u));
        float f;

        memcpy(&f, &bits, sizeof f);
        check(float_eq(f, 7.25f), "typed writes are visible at 4*member through the VM base", NULL);
    }
    /* The origin the VM reads at member 0x68/4 is the one spawn wrote. */
    {
        uint32_t bits = rd32(base + ENTITY_O_ORIGIN_Y);
        float f;

        memcpy(&f, &bits, sizeof f);
        check(float_eq(f, -1.25f), "the VM reads spawn's origin y at +0x6c", NULL);
    }
}

/* ------------------------------------------------------------------ */
/* 5b. Actor grid (Actor_GridLink / Actor_GridUnlink)                  */
/* ------------------------------------------------------------------ */

/* Set an entity's origin (x,y) so Entity_GridCell can map it to a cell. */
static void grid_set_origin(EntityPool *pool, int slot, float x, float y)
{
    Entity_SetFloat(Entity_At(pool, slot), MBYTE(ENTITY_O_ORIGIN_X), x);
    Entity_SetFloat(Entity_At(pool, slot), MBYTE(ENTITY_O_ORIGIN_Y), y);
}

static void test_actor_grid(void)
{
    static EntityPool pool;
    static int32_t    heads[4 * 4];
    EntityGrid        g;
    int a, b, c;

    note("actor grid\n");
    EntityPool_Init(&pool);
    EntityGrid_Init(&g, 4u, 4u, 0.0f, 0.0f, heads);

    /* Init empties every cell head to the -1 sentinel. */
    check(heads[0] == -1 && heads[15] == -1, "EntityGrid_Init empties the heads", NULL);

    /* Cell arithmetic: the floor of (coord - origin) / 256. */
    a = Entity_Spawn(&pool, 100.0f, 100.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    check(Entity_GridCell(&g, Entity_ConstAt(&pool, a)) == 0,
          "origin (100,100) maps to cell (0,0)", NULL);
    grid_set_origin(&pool, a, 300.0f, 512.0f);
    check(Entity_GridCell(&g, Entity_ConstAt(&pool, a)) == 2 * 4 + 1,
          "origin (300,512) maps to cell (1,2)", NULL);
    /* Outside the grid on +x. */
    grid_set_origin(&pool, a, 1100.0f, 0.0f);
    check(Entity_GridCell(&g, Entity_ConstAt(&pool, a)) == -1,
          "x=1100 (cx=4) is outside a 4-wide grid", NULL);
    /* floor() at 0x4ad270: just below the corner is outside, not cell 0. */
    grid_set_origin(&pool, a, -10.0f, 0.0f);
    check(Entity_GridCell(&g, Entity_ConstAt(&pool, a)) == -1,
          "x=-10 is outside the grid", NULL);
    grid_set_origin(&pool, a, 255.9f, 0.0f);
    check(Entity_GridCell(&g, Entity_ConstAt(&pool, a)) == 0,
          "x=255.9 is in cell 0, not rounded into 1", NULL);
    grid_set_origin(&pool, a, -300.0f, 0.0f);
    check(Entity_GridCell(&g, Entity_ConstAt(&pool, a)) == -1,
          "x=-300 (cx=-1) is outside the grid", NULL);

    /* Link into cell (0,0): flag set, head points at the slot, findable. */
    grid_set_origin(&pool, a, 100.0f, 100.0f);
    check(Entity_GridLink(&g, &pool, a) == ENTITY_OK, "link returns ok", NULL);
    check(Entity_HasFlag(Entity_ConstAt(&pool, a), ENTITY_FLAG_GRID_LINKED),
          "link sets the grid-linked flag", NULL);
    check(heads[0] == a, "link inserts at the cell head", NULL);
    check(Entity_GridContains(&g, &pool, a) == 1, "linked slot is findable", NULL);

    /* Idempotent: a second link does not double-insert. */
    (void)Entity_GridLink(&g, &pool, a);
    check(heads[0] == a && Entity_GridContains(&g, &pool, a) == 1,
          "re-linking is a no-op (already linked guard)", NULL);

    /* A second entity in the same cell becomes the new head, prev/next threaded. */
    b = Entity_Spawn(&pool, 200.0f, 200.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    (void)Entity_GridLink(&g, &pool, b);
    check(heads[0] == b, "second link becomes the cell head", NULL);
    check(Entity_GridContains(&g, &pool, a) == 1 && Entity_GridContains(&g, &pool, b) == 1,
          "both slots findable in the shared cell", NULL);

    /* A third in the same cell: head c -> b -> a. */
    c = Entity_Spawn(&pool, 50.0f, 50.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    (void)Entity_GridLink(&g, &pool, c);
    check(heads[0] == c, "third link becomes the cell head", NULL);

    /* Unlink the middle (b): splice out, head stays c, c->next becomes a. */
    check(Entity_GridUnlink(&g, &pool, b) == ENTITY_OK, "unlink middle returns ok", NULL);
    check(!Entity_HasFlag(Entity_ConstAt(&pool, b), ENTITY_FLAG_GRID_LINKED),
          "unlink clears the grid-linked flag", NULL);
    check(Entity_GridContains(&g, &pool, b) == 0, "unlinked slot is not findable", NULL);
    check(heads[0] == c && Entity_GridContains(&g, &pool, a) == 1
              && Entity_GridContains(&g, &pool, c) == 1,
          "splice keeps the remaining slots linked", NULL);

    /* Unlink the head (c): head advances to c->next (a). */
    (void)Entity_GridUnlink(&g, &pool, c);
    check(heads[0] == a && Entity_GridContains(&g, &pool, c) == 0,
          "unlinking the head advances the head", NULL);

    /* Unlink the last one: cell empties to the -1 sentinel. */
    (void)Entity_GridUnlink(&g, &pool, a);
    check(heads[0] == -1 && Entity_GridContains(&g, &pool, a) == 0,
          "unlinked cell empties to the sentinel", NULL);

    /* Unlink when not linked is a no-op (still ok). */
    check(Entity_GridUnlink(&g, &pool, a) == ENTITY_OK, "unlink when not linked is ok", NULL);

    /* Grid-blocked entity: link is refused, flag not set. */
    grid_set_origin(&pool, b, 100.0f, 100.0f);
    Entity_OrFlags(Entity_At(&pool, b), ENTITY_FLAG_BLOCK_GRID);
    (void)Entity_GridLink(&g, &pool, b);
    check(!Entity_HasFlag(Entity_ConstAt(&pool, b), ENTITY_FLAG_GRID_LINKED),
          "a grid-blocked entity is not linked", NULL);
    Entity_AndFlags(Entity_At(&pool, b), ~ENTITY_FLAG_BLOCK_GRID);

    /* Entity outside the grid: link is a no-op, not linked. */
    grid_set_origin(&pool, b, 5000.0f, 5000.0f);
    (void)Entity_GridLink(&g, &pool, b);
    check(!Entity_HasFlag(Entity_ConstAt(&pool, b), ENTITY_FLAG_GRID_LINKED),
          "an out-of-grid entity is not linked", NULL);

    /* NULL / bad-argument robustness. */
    check(Entity_GridLink(NULL, &pool, 0) == ENTITY_ERR_ARG, "NULL grid link is arg error", NULL);
    check(Entity_GridUnlink(&g, NULL, 0) == ENTITY_ERR_ARG, "NULL pool unlink is arg error", NULL);
    check(Entity_GridLink(&g, &pool, -1) == ENTITY_ERR_ARG, "negative slot is arg error", NULL);
    check(Entity_GridLink(&g, &pool, ENTITY_MAX_SLOTS) == ENTITY_ERR_ARG,
          "out-of-range slot is arg error", NULL);
    check(Entity_GridContains(NULL, &pool, 0) == 0, "NULL grid contains is 0", NULL);
    /* An uninitialised grid (NULL heads) is inert. */
    {
        EntityGrid inert;
        inert.cols = 0; inert.rows = 0; inert.originX = 0.0f; inert.originY = 0.0f;
        inert.heads = NULL;
        check(Entity_GridLink(&inert, &pool, a) == ENTITY_ERR_ARG,
              "a grid with no heads is inert (arg error)", NULL);
        check(Entity_GridCell(&inert, Entity_ConstAt(&pool, a)) == -1,
              "a grid with no heads maps nothing", NULL);
    }
}

/* ------------------------------------------------------------------ */
/* 6. Real maps (MAPS.VPK)                                             */
/* ------------------------------------------------------------------ */

#include "../map/map.h"
#include "../resource/resource.h"
#include "../zone/zone.h"
#include "vpk.h"

static int kv_key_is(const char *field, const char *name)
{
    size_t i;

    for (i = 0; i < MAP_KV_LEN; i++) {
        int ca = field[i];
        int cb = name[i];

        if (ca >= 'A' && ca <= 'Z') {
            ca = ca - 'A' + 'a';
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = cb - 'A' + 'a';
        }
        if (ca != cb) {
            return 0;
        }
        if (ca == 0) {
            return 1;
        }
    }
    return name[MAP_KV_LEN] == '\0';
}

static const MapKeyValuePair *real_kv(const Map *map, const MapWorldActor *wa,
                                      const char *key)
{
    uint32_t j;

    if (wa->kvIndices == NULL) {
        return NULL;
    }
    for (j = 0; j < (uint32_t) wa->kvCount; j++) {
        int32_t idx = wa->kvIndices[j];
        const MapKeyValuePair *kv;

        if (idx < 0 || (uint32_t) idx >= map->kvCount) {
            continue;
        }
        kv = &map->kvpairs[idx];
        if (kv_key_is(kv->key, key)) {
            return kv;
        }
    }
    return NULL;
}

/* Re-derive every live entity from the map it came from. */
static void verify_against_map(EntityPool *pool, const Map *map, const char *label, int report)
{
    int slot;
    int live = 0;
    int bad = 0;
    int reported = 0;

    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        const Entity *e = Entity_ConstAt(pool, slot);
        int32_t wai;
        const MapWorldActor *wa;
        struct { const char *key; unsigned off; } expect[3];
        size_t k;

        if (e == NULL || !Entity_IsPresent(e)) {
            continue;
        }
        live++;
        wai = Entity_KVIndex(e);
        if (wai < 0 || (uint32_t) wai >= map->worldActorCount) {
            bad++;
            continue;
        }
        wa = &map->worldActors[wai];

        /* Origin must be the world-actor origin, bit for bit. */
        if (!float_eq(Entity_GetFloat(e, MBYTE(ENTITY_O_ORIGIN_X)), wa->origin[0])
            || !float_eq(Entity_GetFloat(e, MBYTE(ENTITY_O_ORIGIN_Y)), wa->origin[1])
            || !float_eq(Entity_GetFloat(e, MBYTE(ENTITY_O_ORIGIN_Z)), wa->origin[2])) {
            bad++;
        }

        /* Each angle must be the deg->rad of its KV, or zero when absent. */
        expect[0].key = "angle"; expect[0].off = ENTITY_O_YAW;
        expect[1].key = "pitch"; expect[1].off = ENTITY_O_PITCH;
        expect[2].key = "yaw";   expect[2].off = ENTITY_O_ROLL;
        for (k = 0; k < 3; k++) {
            const MapKeyValuePair *kv = real_kv(map, wa, expect[k].key);
            float want = 0.0f;

            if (kv != NULL) {
                want = Entity_DegToRad(strtof(kv->value, NULL));
            }
            if (!float_eq(Entity_GetFloat(e, MBYTE(expect[k].off)), want)) {
                bad++;
            }
        }

        if (wa->polyIndex >= 0) {
            if (Entity_GetInt(e, MBYTE(ENTITY_O_UNION_08)) != wa->polyIndex
                || !Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ)) {
                bad++;
            }
        } else if (Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ)) {
            bad++;
        }

        if (report && reported < 3) {
            float ang[3];

            Entity_GetAngles(e, ang);
            printf("    slot %3d  wa %4u  origin (%9.2f, %9.2f, %9.2f)  "
                   "yaw %7.4f pitch %7.4f roll %7.4f  %s\n",
                   slot, (unsigned) wai,
                   (double) wa->origin[0], (double) wa->origin[1], (double) wa->origin[2],
                   (double) ang[0], (double) ang[1], (double) ang[2],
                   (wa->polyIndex >= 0) ? "polyobj" : "point");
            reported++;
        }
    }
    {
        char detail[160];

        snprintf(detail, sizeof detail,
                 "%s: %d live entities re-derived from the map, %d mismatches",
                 label, live, bad);
        check(bad == 0 && live > 0, "every spawned entity matches its world actor", detail);
    }
}

static int name_ends_vbm(const char *name)
{
    size_t n = strlen(name);

    return n > 4u && strcmp(name + n - 4u, ".VBM") == 0;
}

/* Read the pack index with the shared codec so every .VBM name can be enumerated
 * (the same approach as the MAP lane's harness). */
static int load_pack_index(const char *path, uint8_t **imageOut, vpk_archive_t *arcOut)
{
    FILE *f = fopen(path, "rb");
    long fileSize;
    uint8_t *file;
    vpk_header_t hdr;
    size_t need;

    if (f == NULL) {
        return 0;
    }
    fseek(f, 0, SEEK_END);
    fileSize = ftell(f);
    rewind(f);
    if (fileSize <= 0) {
        fclose(f);
        return 0;
    }
    file = (uint8_t *) malloc((size_t) fileSize);
    if (file == NULL || fread(file, 1, (size_t) fileSize, f) != (size_t) fileSize) {
        free(file);
        fclose(f);
        return 0;
    }
    fclose(f);
    if (vpk_parse_header(file, (size_t) fileSize, &hdr) != VPK_OK) {
        free(file);
        return 0;
    }
    need = (size_t) VPK_HEADER_SIZE + (size_t) hdr.packDirLen;
    if ((size_t) hdr.packDirPos + (size_t) hdr.packDirLen > (size_t) fileSize) {
        free(file);
        return 0;
    }
    {
        uint8_t *image = (uint8_t *) malloc(need);

        if (image == NULL) {
            free(file);
            return 0;
        }
        memcpy(image, file, VPK_HEADER_SIZE);
        memcpy(image + VPK_HEADER_SIZE, file + hdr.packDirPos, hdr.packDirLen);
        free(file);
        if (vpk_parse_index(image, need, arcOut) != VPK_OK) {
            free(image);
            return 0;
        }
        *imageOut = image;
    }
    return 1;
}

static void spawn_and_verify(EntityPool *pool, Map *map, const char *name, int report)
{
    EntityWorldSpawn st;
    int spawned;
    char detail[192];

    EntityPool_Init(pool);
    memset(&st, 0, sizeof st);
    spawned = Entity_World_Spawn(pool, map, &st);
    if (report) {
        printf("  %s: %u world actors -> %d entities "
               "(polyobj %u, spawn points %u, startspots %u, no-actortype %u)\n"
               "      kv keys: applied %u, deferred %u, noop %u, bad-value %u, "
               "not-in-table %u\n",
               name, (unsigned) map->worldActorCount, spawned,
               st.polyobjActors, st.spawnPointActors, st.startSpots,
               st.noActorType, st.keysApplied, st.keysDeferred, st.keysNoop,
               st.keysBadValue, st.keysUnrecognised);
    }
    snprintf(detail, sizeof detail,
             "%-22s actors %4u -> entities %4u (poly %4u, points %4u, startspots %3u, no-type %4u)",
             name, (unsigned) map->worldActorCount, spawned,
             st.polyobjActors, st.spawnPointActors, st.startSpots, st.noActorType);
    check(spawned >= 0 && (uint32_t) spawned == st.spawned, "spawn", detail);
    check(st.spawnFailed == 0u, "the 512-slot pool was not exhausted", name);
    verify_against_map(pool, map, name, report);
}

static int run_real_maps(const char *packPath, const char *wantMap, int all, unsigned zoneMiB)
{
    Zone *zone;
    EntityPool *pool;
    int rc = 0;

    if (Resource_Init(packPath) != RESOURCE_OK) {
        fprintf(stderr, "Resource_Init('%s') failed: %s\n", packPath,
                Resource_StatusText(Resource_Init(packPath)));
        return 1;
    }
    zone = Zone_Create("entity_selftest", (size_t) zoneMiB * 1024u * 1024u);
    if (zone == NULL) {
        fprintf(stderr, "Zone_Create(%u MiB) failed\n", zoneMiB);
        Resource_Shutdown();
        return 1;
    }
    Zone_SetCurrent(zone);

    pool = (EntityPool *) malloc(sizeof(EntityPool));
    if (pool == NULL) {
        fprintf(stderr, "cannot allocate the entity pool\n");
        Zone_Destroy(zone);
        Resource_Shutdown();
        return 1;
    }

    if (!all) {
        Map *map = Map_Load(wantMap);

        note("real map %s\n", wantMap);
        if (map == NULL) {
            fprintf(stderr, "Map_Load('%s') failed: %s\n", wantMap, Map_LastError());
            failures++;
            rc = 1;
        } else {
            spawn_and_verify(pool, map, wantMap, 1);
            Map_Free(map);
        }
    } else {
        uint8_t *image = NULL;
        vpk_archive_t arc;
        uint32_t i;
        int loaded = 0;
        int totalEntities = 0;
        char detail[96];

        note("every .VBM in %s\n", packPath);
        if (!load_pack_index(packPath, &image, &arc)) {
            fprintf(stderr, "cannot read the index of '%s'\n", packPath);
            free(pool);
            Zone_Destroy(zone);
            Resource_Shutdown();
            return 1;
        }
        for (i = 0; i < arc.count; i++) {
            vpk_entry_t e;
            Map *map;
            EntityWorldSpawn st;
            int spawned;

            vpk_index_record_parse(vpk_archive_record(&arc, i), &e);
            if (!name_ends_vbm(e.name)) {
                continue;
            }
            map = Map_Load(e.name);
            if (map == NULL) {
                check(0, "Map_Load", e.name);
                continue;
            }
            EntityPool_Init(pool);
            memset(&st, 0, sizeof st);
            spawned = Entity_World_Spawn(pool, map, &st);
            loaded++;
            totalEntities += spawned;
            {
                char line[192];

                snprintf(line, sizeof line,
                         "%-22s actors %4u -> entities %4u (poly %4u, points %4u, "
                         "startspots %3u, no-type %4u)",
                         e.name, (unsigned) map->worldActorCount, spawned,
                         st.polyobjActors, st.spawnPointActors, st.startSpots,
                         st.noActorType);
                check(spawned >= 0 && st.spawnFailed == 0u, "spawn", line);
            }
            verify_against_map(pool, map, e.name, 0);
            Map_Free(map);
        }
        free(image);
        snprintf(detail, sizeof detail, "%d maps, %d entities total", loaded, totalEntities);
        check(loaded > 0, "every .VBM in the pack was spawned", detail);
    }

    free(pool);
    Zone_Destroy(zone);
    Resource_Shutdown();
    return rc;
}

/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    const char *pack = NULL;
    const char *wantMap = "MAPS\\COMPANY.VBM";
    int all = 0;
    unsigned zoneMiB = 64u;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--map") == 0 && i + 1 < argc) {
            wantMap = argv[++i];
        } else if (strcmp(argv[i], "--all") == 0) {
            all = 1;
        } else if (strcmp(argv[i], "--zone") == 0 && i + 1 < argc) {
            zoneMiB = (unsigned) atoi(argv[++i]);
        } else if (strcmp(argv[i], "--quiet") == 0) {
            quiet = 1;
        } else if (argv[i][0] != '-') {
            pack = argv[i];
        } else {
            fprintf(stderr,
                    "usage: %s [pack.vpk] [--map NAME] [--all] [--zone MiB] [--quiet]\n",
                    argv[0]);
            return 2;
        }
    }

    printf("entity_selftest — ENT lane (444-byte entity, 512-slot pool)\n\n");
    test_layout();
    test_member_range();
    test_init_values();
    test_synthetic_spawn();
    test_pool();
    test_vm_handoff();
    test_actor_grid();

    if (pack != NULL) {
        printf("\n");
        if (run_real_maps(pack, wantMap, all, zoneMiB) != 0) {
            return 1;
        }
    } else {
        printf("\n(no pack given: real-map checks skipped — pass a .VPK path)\n");
    }

    printf("\n%s: %d checks, %d failures\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
