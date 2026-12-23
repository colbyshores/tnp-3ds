/*
 * render_fx_selftest.c — unit tests for the pinned particle pool / emit primitive
 * / §7 request->spawn entry (particle.h) and the §7 ACTIVEPULSE render-record
 * reset (activepulse.h).
 *
 * Pure unit test: links particle.c + activepulse.c against the test only (no PAL,
 * no resource, no pack). activepulse.h pulls clactors.h for the render-record
 * mirror type; activepulse.c manipulates the record bytes directly, so no
 * clactors.o is linked.
 *
 *   make fxcheck   build and run (no arguments, no assets, headless)
 *
 * Every assertion is pinned to the decomp cited in the two headers; nothing here
 * asserts an invented visual.
 *
 * Provenance: original.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "particle.h"
#include "view/view.h"
#include "activepulse.h"

static int failures;
static int checks;

#define CHECK(cond, name) \
    do { \
        checks++; \
        if (!(cond)) { failures++; printf("FAIL: %s\n", (name)); } \
    } while (0)

static int nearly(float a, float b)
{
    float d = a - b;
    if (d < 0.0f) d = -d;
    return d < 1e-5f;
}

static uint32_t fbits(float f)
{
    uint32_t b;
    memcpy(&b, &f, sizeof b);
    return b;
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Caller-owned storage (large): never on the stack. */
static Ren_ParticlePool g_pool;
static ClactorsArray    g_clactors;

/* ------------------------------------------------------------------ */
/* Particle pool + emit primitive                                      */
/* ------------------------------------------------------------------ */
static void test_pool_init(void)
{
    Ren_ParticleInit(&g_pool);
    CHECK(Ren_ParticleActiveCount(&g_pool) == 0, "init: active count 0");
    CHECK(Ren_ParticleFreeCount(&g_pool) == REN_PARTICLE_POOL_RECORDS, "init: free count 2048");
    CHECK(Ren_ParticleActiveHead(&g_pool) == -1, "init: active head -1");
    CHECK(g_pool.freeHead == 0, "init: free head 0");
    /* NULL pool is a no-op (must not crash). */
    Ren_ParticleInit(NULL);
    CHECK(Ren_ParticleActiveCount(NULL) == 0, "init: NULL accessors safe");
}

static void test_emit_fields(void)
{
    float pos[3] = {1.0f, 2.0f, 3.0f};
    float vel[3] = {4.0f, 5.0f, 6.0f};
    float out[3];
    int idx;

    Ren_ParticleInit(&g_pool);
    idx = Ren_ParticleEmit(&g_pool, 0, pos, vel, 0x2a, 0.75f, 0.0f);
    CHECK(idx >= 0, "emit: returns a record index");
    CHECK(Ren_ParticleActiveCount(&g_pool) == 1, "emit: active count 1");
    CHECK(Ren_ParticleFreeCount(&g_pool) == REN_PARTICLE_POOL_RECORDS - 1, "emit: free count 2047");
    CHECK(Ren_ParticleActiveHead(&g_pool) == idx, "emit: active head is the new record");

    Ren_ParticleGetPos(&g_pool, idx, out);
    CHECK(nearly(out[0], 1.0f) && nearly(out[1], 2.0f) && nearly(out[2], 3.0f), "emit: position stored");
    Ren_ParticleGetVel(&g_pool, idx, out);
    CHECK(nearly(out[0], 4.0f) && nearly(out[1], 5.0f) && nearly(out[2], 6.0f), "emit: velocity stored");
    CHECK(nearly(Ren_ParticleGetScalar5(&g_pool, idx), 0.75f), "emit: scalar5 stored");
    CHECK(nearly(Ren_ParticleGetScalar6(&g_pool, idx), 0.0f), "emit: scalar6 stored");
    CHECK(Ren_ParticleGetSprite(&g_pool, idx) == 0x2a, "emit: sprite stored");
    CHECK(Ren_ParticleGetEffect(&g_pool, idx) == 0, "emit: effect byte stored");
}

static void test_emit_null_vel(void)
{
    float pos[3] = {7.0f, 8.0f, 9.0f};
    float out[3];
    int idx;

    Ren_ParticleInit(&g_pool);
    idx = Ren_ParticleEmit(&g_pool, 0, pos, NULL, 1, 0.5f, 0.0f);
    Ren_ParticleGetVel(&g_pool, idx, out);
    CHECK(out[0] == 0.0f && out[1] == 0.0f && out[2] == 0.0f, "emit: NULL velocity zeroed");
}

static void test_emit_switch(void)
{
    float pos[3] = {1.0f, 1.0f, 1.0f};
    float vel[3] = {9.0f, 9.0f, 9.0f};
    float out[3];
    int idx;

    /* case 0x22: velocity := position (copy), scalar6 raw. */
    Ren_ParticleInit(&g_pool);
    Ren_ParticleSetEmitScale(&g_pool, 2.0f);
    idx = Ren_ParticleEmit(&g_pool, 0x22, pos, vel, 0, 0.0f, 3.0f);
    CHECK(nearly(Ren_ParticleGetScalar6(&g_pool, idx), 3.0f),
          "emit 0x22 ignores the emit scale");
    Ren_ParticleGetVel(&g_pool, idx, out);
    CHECK(nearly(out[0], 1.0f) && nearly(out[1], 1.0f) && nearly(out[2], 1.0f),
          "emit 0x22: velocity copied from position");
    CHECK(nearly(Ren_ParticleGetScalar6(&g_pool, idx), 3.0f), "emit 0x22: scalar6 raw");

    /* case 0x21: scalar6 raw even when emitScale != 1. */
    Ren_ParticleInit(&g_pool);
    Ren_ParticleSetEmitScale(&g_pool, 5.0f);
    idx = Ren_ParticleEmit(&g_pool, 0x21, pos, vel, 0, 0.0f, 4.0f);
    CHECK(nearly(Ren_ParticleGetScalar6(&g_pool, idx), 4.0f), "emit 0x21: scalar6 raw (scale ignored)");

    /* default case: scalar6 * emitScale. */
    Ren_ParticleInit(&g_pool);
    Ren_ParticleSetEmitScale(&g_pool, 2.0f);
    idx = Ren_ParticleEmit(&g_pool, 0x05, pos, vel, 0, 0.0f, 4.0f);
    CHECK(nearly(Ren_ParticleGetScalar6(&g_pool, idx), 8.0f), "emit default: scalar6 scaled");
    Ren_ParticleSetEmitScale(&g_pool, 1.0f);
}

static void test_classifier(void)
{
    /* {0,0xf,0x11,0x31} -> 1 (three shorts) */
    CHECK(Ren_ParticleClassify(0x00) == 1, "classify 0x00 -> 1");
    CHECK(Ren_ParticleClassify(0x0f) == 1, "classify 0x0f -> 1");
    CHECK(Ren_ParticleClassify(0x11) == 1, "classify 0x11 -> 1");
    CHECK(Ren_ParticleClassify(0x31) == 1, "classify 0x31 -> 1");
    /* {1,2,4,6,8,9,0x2e} -> 0 (none) */
    CHECK(Ren_ParticleClassify(0x01) == 0, "classify 0x01 -> 0");
    CHECK(Ren_ParticleClassify(0x02) == 0, "classify 0x02 -> 0");
    CHECK(Ren_ParticleClassify(0x04) == 0, "classify 0x04 -> 0");
    CHECK(Ren_ParticleClassify(0x06) == 0, "classify 0x06 -> 0");
    CHECK(Ren_ParticleClassify(0x08) == 0, "classify 0x08 -> 0");
    CHECK(Ren_ParticleClassify(0x09) == 0, "classify 0x09 -> 0");
    CHECK(Ren_ParticleClassify(0x2e) == 0, "classify 0x2e -> 0");
    /* else -> 2 (three floats) */
    CHECK(Ren_ParticleClassify(0x03) == 2, "classify 0x03 -> 2");
    CHECK(Ren_ParticleClassify(0x05) == 2, "classify 0x05 -> 2");
    CHECK(Ren_ParticleClassify(0x30) == 2, "classify 0x30 -> 2");
}

static void test_spawn(void)
{
    float pos[3] = {10.0f, 20.0f, 30.0f};
    float extra[3] = {0.5f, 0.25f, 0.125f};
    float out[3];
    int r, head;

    /* case 0 -> emits one particle with the case-0 mapping. */
    Ren_ParticleInit(&g_pool);
    r = Ren_ParticleSpawn(&g_pool, 0, 0x77, pos, 1.234f, 1, extra);
    CHECK(r == REN_PARTICLE_SPAWNED, "spawn case 0 -> SPAWNED");
    CHECK(Ren_ParticleActiveCount(&g_pool) == 1, "spawn case 0: one active");
    head = Ren_ParticleActiveHead(&g_pool);
    Ren_ParticleGetPos(&g_pool, head, out);
    CHECK(nearly(out[0], 10.0f) && nearly(out[1], 20.0f) && nearly(out[2], 30.0f),
          "spawn case 0: position from request");
    Ren_ParticleGetVel(&g_pool, head, out);
    CHECK(nearly(out[0], 0.5f) && nearly(out[1], 0.25f) && nearly(out[2], 0.125f),
          "spawn case 0: velocity from extra");
    CHECK(nearly(Ren_ParticleGetScalar5(&g_pool, head), 1.234f), "spawn case 0: scalar5 = wire angle f");
    CHECK(nearly(Ren_ParticleGetScalar6(&g_pool, head), 0.0f), "spawn case 0: scalar6 = 0");
    CHECK(Ren_ParticleGetSprite(&g_pool, head) == 0x77, "spawn case 0: sprite = type1");
    CHECK(Ren_ParticleGetEffect(&g_pool, head) == 0, "spawn case 0: effect byte = 0");

    /* 0x10 is what 0x18 throws, no effect of its own */
    CHECK(Ren_ParticleSpawn(&g_pool, 0x10, 1, pos, 0.0f, 2, extra) == REN_PARTICLE_CASE_UNPINNED &&
          Ren_ParticleSpawn(&g_pool, 0x32, 1, pos, 0.0f, 2, extra) == REN_PARTICLE_CASE_UNPINNED &&
          Ren_ParticleActiveCount(&g_pool) == 1, "no effect of that number");

    /* NULL position -> error. */
    CHECK(Ren_ParticleSpawn(&g_pool, 0, 0, NULL, 0.0f, 1, extra) == REN_PARTICLE_ERR_ARG,
          "spawn NULL pos -> ERR_ARG");
    CHECK(Ren_ParticleSpawn(NULL, 0, 0, pos, 0.0f, 1, extra) == REN_PARTICLE_ERR_ARG,
          "spawn NULL pool -> ERR_ARG");
}

static void test_exhaustion(void)
{
    float pos[3] = {0.0f, 0.0f, 0.0f};
    int i, head, walked;

    Ren_ParticleInit(&g_pool);
    for (i = 0; i < REN_PARTICLE_POOL_RECORDS; i++) {
        int idx = Ren_ParticleEmit(&g_pool, 0, pos, NULL, i & 0xff, 0.0f, 0.0f);
        if (idx < 0) { failures++; printf("FAIL: emit %d before exhaustion\n", i); }
        checks++;
    }
    CHECK(Ren_ParticleActiveCount(&g_pool) == REN_PARTICLE_POOL_RECORDS, "exhaustion: 2048 active");
    CHECK(Ren_ParticleFreeCount(&g_pool) == 0, "exhaustion: free 0");

    /* One more emit reuses the active head (faithful) and does not grow the count. */
    head = Ren_ParticleActiveHead(&g_pool);
    i = Ren_ParticleEmit(&g_pool, 0, pos, NULL, 0, 0.0f, 0.0f);
    CHECK(i == head, "exhaustion: extra emit reuses active head");
    CHECK(Ren_ParticleActiveCount(&g_pool) == REN_PARTICLE_POOL_RECORDS, "exhaustion: count stays 2048");

    /* Walk the active list from the head; it must cover exactly activeCount records. */
    walked = 0;
    for (i = Ren_ParticleActiveHead(&g_pool); i >= 0; i = Ren_ParticleActiveNext(&g_pool, i)) {
        walked++;
        if (walked > REN_PARTICLE_POOL_RECORDS + 1) break; /* guard against a bad link */
    }
    CHECK(walked == Ren_ParticleActiveCount(&g_pool), "active-list walk covers activeCount");
}

/* ------------------------------------------------------------------ */
/* Per-frame thinker (FX_DrawParticleThinkers @ 0x48bd30)               */
/* ------------------------------------------------------------------ */
static void test_thinker_linear(void)
{
    float pos[3] = {0.0f, 0.0f, 0.0f};
    float vel[3] = {1.0f, 2.0f, 3.0f};
    float out[3];
    int idx, freed;

    Ren_ParticleInit(&g_pool);
    /* effect 0 -> default movement; scalar5 = 1.0 so it survives one dt=0.5 step. */
    idx = Ren_ParticleEmit(&g_pool, 0, pos, vel, 0, 1.0f, 0.0f);
    freed = Ren_ParticleThink(&g_pool, 0.5f);
    CHECK(freed == 0, "think linear: survives (lifetime 1.0 - 0.5 > 0)");
    CHECK(Ren_ParticleActiveCount(&g_pool) == 1, "think linear: still active");
    Ren_ParticleGetPos(&g_pool, idx, out);
    CHECK(nearly(out[0], 0.5f) && nearly(out[1], 1.0f) && nearly(out[2], 1.5f),
          "think linear: pos += vel*dt");
    Ren_ParticleGetVel(&g_pool, idx, out);
    CHECK(nearly(out[2], 3.0f), "think linear: scalar6==0 -> vel.z unchanged");
    CHECK(nearly(Ren_ParticleGetScalar5(&g_pool, idx), 0.5f), "think linear: lifetime aged by dt");
}

static void test_thinker_gravity(void)
{
    float pos[3] = {0.0f, 0.0f, 0.0f};
    float vel[3] = {0.0f, 0.0f, 10.0f};
    float out[3];
    int idx;

    Ren_ParticleInit(&g_pool);
    Ren_ParticleSetEmitScale(&g_pool, 1.0f);
    /* effect 0x05 -> default movement, scalar6 = 2.0 (scaled by emitScale 1.0). */
    idx = Ren_ParticleEmit(&g_pool, 0x05, pos, vel, 0, 10.0f, 2.0f);
    Ren_ParticleThink(&g_pool, 0.5f);
    Ren_ParticleGetPos(&g_pool, idx, out);
    CHECK(nearly(out[2], 5.0f), "think gravity: pos.z += vel.z*dt");
    Ren_ParticleGetVel(&g_pool, idx, out);
    CHECK(nearly(out[2], 9.0f), "think gravity: vel.z -= scalar6*dt");
}

static void test_thinker_steering(void)
{
    float pos[3] = {0.0f, 0.0f, 0.0f};
    float vel[3] = {1.0f, 1.0f, 1.0f};
    float out[3];
    int idx;

    Ren_ParticleInit(&g_pool);
    Ren_ParticleSetEmitScale(&g_pool, 1.0f);
    /* effect 0x29 -> deterministic steering step (does not use dt). */
    idx = Ren_ParticleEmit(&g_pool, 0x29, pos, vel, 0, 10.0f, 1.0f);
    Ren_ParticleThink(&g_pool, 0.5f);
    Ren_ParticleGetPos(&g_pool, idx, out);
    CHECK(nearly(out[0], 0.2f) && nearly(out[1], -0.18f) && nearly(out[2], 0.038f),
          "think steering 0x29: exact deterministic step");
}

static void test_thinker_swirl(void)
{
    float pos[3] = {0.0f, 0.0f, 100.0f};
    float vel[3] = {1.0f, 2.0f, 0.0f};
    float out[3];
    int idx;

    Ren_ParticleInit(&g_pool);
    /* effect 0x30 -> deterministic swirl step (pos.z -= dt*200). */
    idx = Ren_ParticleEmit(&g_pool, 0x30, pos, vel, 0, 10.0f, 0.0f);
    Ren_ParticleThink(&g_pool, 0.5f);
    Ren_ParticleGetPos(&g_pool, idx, out);
    CHECK(nearly(out[0], 2.0f) && nearly(out[1], 1.0f) && nearly(out[2], 0.0f),
          "think swirl 0x30: exact deterministic step");
}

static void test_thinker_expiry(void)
{
    float pos[3] = {0.0f, 0.0f, 0.0f};
    int freed;

    Ren_ParticleInit(&g_pool);
    Ren_ParticleEmit(&g_pool, 0, pos, NULL, 0, 0.5f, 0.0f);  /* lifetime 0.5 */
    CHECK(Ren_ParticleActiveCount(&g_pool) == 1, "think expiry: one active before");
    freed = Ren_ParticleThink(&g_pool, 1.0f);                /* 0.5 - 1.0 <= 0 -> free */
    CHECK(freed == 1, "think expiry: one record freed");
    CHECK(Ren_ParticleActiveCount(&g_pool) == 0, "think expiry: active count 0");
    CHECK(Ren_ParticleActiveHead(&g_pool) == -1, "think expiry: active head -1");
    CHECK(Ren_ParticleFreeCount(&g_pool) == REN_PARTICLE_POOL_RECORDS, "think expiry: free count restored");
}

static void test_thinker_free_reuse(void)
{
    float pos[3] = {0.0f, 0.0f, 0.0f};
    int i, head, walked;

    Ren_ParticleInit(&g_pool);
    /* Fill the pool with long-lived case-0 particles. */
    for (i = 0; i < REN_PARTICLE_POOL_RECORDS; i++)
        Ren_ParticleEmit(&g_pool, 0, pos, NULL, 0, 100.0f, 0.0f);
    CHECK(Ren_ParticleActiveCount(&g_pool) == REN_PARTICLE_POOL_RECORDS, "think reuse: pool full");

    /* A big dt frees every record (lifetime 100 - 1000 <= 0). */
    Ren_ParticleThink(&g_pool, 1000.0f);
    CHECK(Ren_ParticleActiveCount(&g_pool) == 0, "think reuse: all freed");
    CHECK(Ren_ParticleFreeCount(&g_pool) == REN_PARTICLE_POOL_RECORDS, "think reuse: free list full");

    /* Emit again reuses the freed records (free list was rebuilt). */
    for (i = 0; i < 10; i++)
        Ren_ParticleEmit(&g_pool, 0, pos, NULL, 0, 5.0f, 0.0f);
    CHECK(Ren_ParticleActiveCount(&g_pool) == 10, "think reuse: emit after free");
    head = Ren_ParticleActiveHead(&g_pool);
    walked = 0;
    for (i = head; i >= 0; i = Ren_ParticleActiveNext(&g_pool, i)) {
        walked++;
        if (walked > REN_PARTICLE_POOL_RECORDS + 1) break;
    }
    CHECK(walked == 10, "think reuse: active list walk covers 10");
}

static void test_thinker_null(void)
{
    CHECK(Ren_ParticleThink(NULL, 0.5f) == REN_PARTICLE_ERR_ARG, "think NULL pool -> ERR_ARG");
}

/* ------------------------------------------------------------------ */
/* Deterministic dispatcher cases (0x1c / 0x1d emits, thinker spawns)   */
static void test_spawn_emit_cases(void)
{
    float pos[3] = {1.0f, 2.0f, 3.0f};
    float extra[3] = {0.5f, 0.25f, 0.125f};
    float out[3];
    int r, head;

    /* case 0x1c: emit, effect 0x1c, scalar6 = 0. */
    Ren_ParticleInit(&g_pool);
    r = Ren_ParticleSpawn(&g_pool, 0x1c, 0x55, pos, 2.5f, 2, extra);
    CHECK(r == REN_PARTICLE_SPAWNED, "spawn 0x1c -> SPAWNED");
    head = Ren_ParticleActiveHead(&g_pool);
    CHECK(Ren_ParticleGetEffect(&g_pool, head) == 0x1c, "spawn 0x1c: effect byte 0x1c");
    CHECK(nearly(Ren_ParticleGetScalar6(&g_pool, head), 0.0f), "spawn 0x1c: scalar6 = 0");
    CHECK(nearly(Ren_ParticleGetScalar5(&g_pool, head), 2.5f), "spawn 0x1c: scalar5 = f");
    CHECK(Ren_ParticleGetSprite(&g_pool, head) == 0x55, "spawn 0x1c: sprite = type1");
    Ren_ParticleGetPos(&g_pool, head, out);
    CHECK(nearly(out[0], 1.0f) && nearly(out[1], 2.0f) && nearly(out[2], 3.0f), "spawn 0x1c: pos");

    /* case 0x1d: emit, effect 0x1d, scalar6 = 0.3 of a_gravity. */
    Ren_ParticleInit(&g_pool);
    r = Ren_ParticleSpawn(&g_pool, 0x1d, 0x01, pos, 1.0f, 2, extra);
    CHECK(r == REN_PARTICLE_SPAWNED, "spawn 0x1d -> SPAWNED");
    head = Ren_ParticleActiveHead(&g_pool);
    CHECK(Ren_ParticleGetEffect(&g_pool, head) == 0x1d, "spawn 0x1d: effect byte 0x1d");
    CHECK(nearly(Ren_ParticleGetScalar6(&g_pool, head), 0.3f * 2400.0f), "spawn 0x1d: scalar6 = 0.3 of the gravity");
}

static void test_spawn_thinker_cases(void)
{
    float pos[3] = {4.0f, 5.0f, 6.0f};
    float vel[3] = {0.1f, 0.2f, 0.3f};
    float out[3];
    int r, slot;

    /* 0xa -> lifetime 3.0. */
    Ren_ParticleInit(&g_pool);
    r = Ren_ParticleSpawn(&g_pool, 0x0a, 0x07, pos, 9.0f, 2, vel);
    CHECK(r == REN_PARTICLE_SPAWNED, "spawn 0xa -> SPAWNED");
    CHECK(Ren_ParticleActiveCount(&g_pool) == 0, "spawn 0xa: no pool record");
    CHECK(Ren_ParticleThinkerActiveCount(&g_pool) == 1, "spawn 0xa: one live thinker");
    slot = 0;
    CHECK(Ren_ParticleGetThinkerEffect(&g_pool, slot) == 0x0a, "spawn 0xa: effect byte");
    CHECK(nearly(Ren_ParticleGetThinkerLifetime(&g_pool, slot), 3.0f), "spawn 0xa: lifetime 3.0");
    CHECK(Ren_ParticleGetThinkerSprite(&g_pool, slot) == 0x07, "spawn 0xa: sprite");
    CHECK(nearly(Ren_ParticleGetThinkerScalar(&g_pool, slot), 9.0f), "spawn 0xa: scalar = f");
    Ren_ParticleThink(&g_pool, 10.0f);
    CHECK(Ren_ParticleThinkerActiveCount(&g_pool) == 0,
          "thinker aging frees the 64-slot array");
    Ren_ParticleGetThinkerPos(&g_pool, slot, out);
    CHECK(nearly(out[0], 4.0f) && nearly(out[1], 5.0f) && nearly(out[2], 6.0f), "spawn 0xa: pos");
    Ren_ParticleGetThinkerVel(&g_pool, slot, out);
    CHECK(nearly(out[0], 0.1f) && nearly(out[1], 0.2f) && nearly(out[2], 0.3f), "spawn 0xa: vel");

    /* 0xb -> FLT_MAX lifetime. */
    Ren_ParticleInit(&g_pool);
    Ren_ParticleSpawnThinker(&g_pool, 0x0b, pos, NULL, 0, 0.0f);
    CHECK(Ren_ParticleGetThinkerLifetime(&g_pool, 0) > 1e30f, "spawn 0xb: lifetime FLT_MAX");

    /* 0xc -> lifetime = scalar (param_5). */
    Ren_ParticleInit(&g_pool);
    Ren_ParticleSpawnThinker(&g_pool, 0x0c, pos, NULL, 0, 4.25f);
    CHECK(nearly(Ren_ParticleGetThinkerLifetime(&g_pool, 0), 4.25f), "spawn 0xc: lifetime = scalar");

    /* 0xe -> 7.0, 0x20 -> 5.0, 0x29 -> FLT_MAX. */
    Ren_ParticleInit(&g_pool);
    Ren_ParticleSpawnThinker(&g_pool, 0x0e, pos, NULL, 0, 0.0f);
    CHECK(nearly(Ren_ParticleGetThinkerLifetime(&g_pool, 0), 7.0f), "spawn 0xe: lifetime 7.0");
    Ren_ParticleInit(&g_pool);
    Ren_ParticleSpawnThinker(&g_pool, 0x20, pos, NULL, 0, 0.0f);
    CHECK(nearly(Ren_ParticleGetThinkerLifetime(&g_pool, 0), 5.0f), "spawn 0x20: lifetime 5.0");
    Ren_ParticleInit(&g_pool);
    Ren_ParticleSpawnThinker(&g_pool, 0x29, pos, NULL, 0, 0.0f);
    CHECK(Ren_ParticleGetThinkerLifetime(&g_pool, 0) > 1e30f, "spawn 0x29: lifetime FLT_MAX");

    /* NULL pos -> ERR_ARG. */
    CHECK(Ren_ParticleSpawnThinker(&g_pool, 0x0a, NULL, NULL, 0, 0.0f) == REN_PARTICLE_ERR_ARG,
          "spawn thinker NULL pos -> ERR_ARG");
    CHECK(Ren_ParticleSpawnThinker(NULL, 0x0a, pos, NULL, 0, 0.0f) == REN_PARTICLE_ERR_ARG,
          "spawn thinker NULL pool -> ERR_ARG");
}

static void test_thinker_array_exhaustion(void)
{
    float pos[3] = {0.0f, 0.0f, 0.0f};
    int i, slot;

    Ren_ParticleInit(&g_pool);
    /* 0xa has lifetime 3.0 (> 0), so each spawn consumes a slot. */
    for (i = 0; i < REN_PARTICLE_THINKER_RECORDS; i++) {
        slot = Ren_ParticleSpawnThinker(&g_pool, 0x0a, pos, NULL, i & 0xff, 0.0f);
        CHECK(slot == i, "thinker array: fills slot i");
    }
    CHECK(Ren_ParticleThinkerActiveCount(&g_pool) == REN_PARTICLE_THINKER_RECORDS,
          "thinker array: all 64 live");
    slot = Ren_ParticleSpawnThinker(&g_pool, 0x0a, pos, NULL, 0, 0.0f);
    CHECK(slot == REN_PARTICLE_ERR_EXHAUSTED, "thinker array: 65th -> ERR_EXHAUSTED");
}

/* ------------------------------------------------------------------ */
/* Render consumer seam (FX_DrawParticles @ 0x48ca50)                   */
/* ------------------------------------------------------------------ */
static void test_emit_both_empty(void)
{
    float pos[3] = {0.0f, 0.0f, 0.0f};
    Ren_ParticleInit(&g_pool);
    /* Construct the both-lists-empty state retail would crash on; the port guards it. */
    g_pool.freeHead = -1;
    g_pool.activeHead = -1;
    g_pool.activeCount = 0;
    CHECK(Ren_ParticleEmit(&g_pool, 0, pos, NULL, 0, 0.0f, 0.0f) == REN_PARTICLE_ERR_EXHAUSTED,
          "emit both-lists-empty -> ERR_EXHAUSTED");
}

/* ------------------------------------------------------------------ */
/* ACTIVEPULSE reset                                                   */
/* ------------------------------------------------------------------ */
static int record_is_baseline(const uint8_t *rec)
{
    int i;
    /* bytes 0x30/0x34 = 2.0f, 0x38/0x3c = 1.0f, 0x40 = 0.5f, word 0x62 = 0xffff,
     * everything else 0. */
    if (rd32(rec + 0x30) != fbits(2.0f)) return 0;
    if (rd32(rec + 0x34) != fbits(2.0f)) return 0;
    if (rd32(rec + 0x38) != fbits(1.0f)) return 0;
    if (rd32(rec + 0x3c) != fbits(1.0f)) return 0;
    if (rd32(rec + 0x40) != fbits(0.5f)) return 0;
    if (rec[0x62] != 0xff || rec[0x63] != 0xff) return 0;
    for (i = 0; i < (int)CLACTORS_STRIDE_BYTES; i++) {
        if (i == 0x30 || i == 0x31 || i == 0x32 || i == 0x33) continue;
        if (i == 0x34 || i == 0x35 || i == 0x36 || i == 0x37) continue;
        if (i == 0x38 || i == 0x39 || i == 0x3a || i == 0x3b) continue;
        if (i == 0x3c || i == 0x3d || i == 0x3e || i == 0x3f) continue;
        if (i == 0x40 || i == 0x41 || i == 0x42 || i == 0x43) continue;
        if (i == 0x62 || i == 0x63) continue;
        if (rec[i] != 0) return 0;
    }
    return 1;
}

static void test_activepulse_bit(void)
{
    uint8_t block[REN_ACTIVEPULSE_BLOCK_BYTES];
    memset(block, 0, sizeof block);
    block[0] = 0x81;   /* bits 0 and 7 set (LSB-first) */
    block[1] = 0x01;   /* bit 8 set */
    CHECK(Ren_ActivePulseBit(block, sizeof block, 0) == 1, "bit0 set");
    CHECK(Ren_ActivePulseBit(block, sizeof block, 1) == 0, "bit1 clear");
    CHECK(Ren_ActivePulseBit(block, sizeof block, 7) == 1, "bit7 set");
    CHECK(Ren_ActivePulseBit(block, sizeof block, 8) == 1, "bit8 set");
    CHECK(Ren_ActivePulseBit(block, sizeof block, 9) == 0, "bit9 clear");
    CHECK(Ren_ActivePulseBit(block, sizeof block, 512) == -1, "bit 512 out of range");
    CHECK(Ren_ActivePulseBit(NULL, sizeof block, 0) == -1, "bit NULL block");
}

static void test_activepulse_reset_all_clear(void)
{
    uint8_t block[REN_ACTIVEPULSE_BLOCK_BYTES];
    int r;
    memset(block, 0, sizeof block);
    Clactors_Init(&g_clactors);
    /* Pre-dirty a record so we can prove the reset overwrites it. */
    Clactors_SetFlags(&g_clactors, 3, 0xdeadbeefu);
    r = Ren_ActivePulseReset(&g_clactors, block, sizeof block);
    CHECK(r == REN_ACTIVEPULSE_RECORDS, "reset all-clear: 512 records reset");
    CHECK(record_is_baseline(g_clactors.slots[0].bytes), "reset all-clear: slot 0 baseline");
    CHECK(record_is_baseline(g_clactors.slots[3].bytes), "reset all-clear: slot 3 baseline (dirty cleared)");
    CHECK(record_is_baseline(g_clactors.slots[511].bytes), "reset all-clear: slot 511 baseline");
    /* A reset record's render flags read 0 (present bit clear). */
    CHECK(Clactors_GetFlags(&g_clactors, 3) == 0, "reset all-clear: flags zeroed");
}

static void test_activepulse_reset_all_set(void)
{
    uint8_t block[REN_ACTIVEPULSE_BLOCK_BYTES];
    int r;
    memset(block, 0xff, sizeof block);   /* all 576 bits set */
    Clactors_Init(&g_clactors);
    Clactors_SetFlags(&g_clactors, 10, 0x12345678u);
    r = Ren_ActivePulseReset(&g_clactors, block, sizeof block);
    CHECK(r == 0, "reset all-set: 0 records reset");
    CHECK(Clactors_GetFlags(&g_clactors, 10) == 0x12345678u, "reset all-set: record preserved");
}

static void test_activepulse_reset_mixed(void)
{
    uint8_t block[REN_ACTIVEPULSE_BLOCK_BYTES];
    int r;
    memset(block, 0, sizeof block);
    block[0] = 0x01;   /* only bit 0 set -> record 0 preserved, 1..511 reset */
    Clactors_Init(&g_clactors);
    Clactors_SetFlags(&g_clactors, 0, 0xabcdef01u);
    Clactors_SetFlags(&g_clactors, 1, 0x0000000fu);
    r = Ren_ActivePulseReset(&g_clactors, block, sizeof block);
    CHECK(r == REN_ACTIVEPULSE_RECORDS - 1, "reset mixed: 511 records reset");
    CHECK(Clactors_GetFlags(&g_clactors, 0) == 0xabcdef01u, "reset mixed: record 0 preserved");
    CHECK(record_is_baseline(g_clactors.slots[1].bytes), "reset mixed: record 1 baseline");
}

static void test_activepulse_high_bits_ignored(void)
{
    uint8_t block[REN_ACTIVEPULSE_BLOCK_BYTES];
    int r;
    /* bits 0..511 set (bytes 0..63 = 0xff), bits 512..575 clear (bytes 64..71 = 0).
     * Retail tests only 0..511, so nothing resets. */
    memset(block, 0xff, sizeof block);
    memset(block + 64, 0, REN_ACTIVEPULSE_BLOCK_BYTES - 64);
    Clactors_Init(&g_clactors);
    Clactors_SetFlags(&g_clactors, 5, 0x99u);
    r = Ren_ActivePulseReset(&g_clactors, block, sizeof block);
    CHECK(r == 0, "reset: bits 512..575 ignored (0 resets)");
    CHECK(Clactors_GetFlags(&g_clactors, 5) == 0x99u, "reset: high-bit block leaves records intact");
}

static void test_activepulse_errors(void)
{
    uint8_t block[REN_ACTIVEPULSE_BLOCK_BYTES];
    memset(block, 0, sizeof block);
    Clactors_Init(&g_clactors);
    CHECK(Ren_ActivePulseReset(NULL, block, sizeof block) == REN_ACTIVEPULSE_ERR_ARG, "reset NULL array");
    CHECK(Ren_ActivePulseReset(&g_clactors, NULL, sizeof block) == REN_ACTIVEPULSE_ERR_ARG, "reset NULL block");
    CHECK(Ren_ActivePulseReset(&g_clactors, block, REN_ACTIVEPULSE_BLOCK_BYTES - 1) == REN_ACTIVEPULSE_ERR_ARG,
          "reset short block");
}

/* ------------------------------------------------------------------ */
/* The effects and the picture                                         */
/* ------------------------------------------------------------------ */

/* Five pixels of a 3 by 2 sprite, held at (1, 1). */
static int two_rows(int frame, Ren_ParticleImage *out)
{
    static const uint8_t px[6] = { 7, 0, 8, 9, 10, 11 };

    out->width = 3; out->height = 2; out->originX = 1; out->originY = 1;
    out->pixels = px;
    return frame == 1238;
}

static int spawn(int type, int sub, float f, float x, float y, float z)
{
    const float pos[3] = { 100.0f, 200.0f, 300.0f }, v[3] = { x, y, z };

    Ren_ParticleInit(&g_pool);
    return Ren_ParticleSpawn(&g_pool, type, sub, pos, f, 2, v) == REN_PARTICLE_SPAWNED
         ? Ren_ParticleActiveCount(&g_pool) : -1;
}

static void test_effects(void)
{
    /* how many, by the numbers in 0x4878f0; what depends on f is given 10 */
    static const struct { int type, least, most; } want[] = {
        { 0x00, 1, 1 }, { 0x01, 1, 1 }, { 0x02, 1, 1 }, { 0x03, 4, 11 }, { 0x04, 1, 1 },
        { 0x05, 20, 27 }, { 0x06, 2, 5 }, { 0x07, 1, 4 }, { 0x08, 45, 60 }, { 0x09, 60, 91 },
        { 0x0d, 2, 5 }, { 0x0f, 10, 10 }, { 0x11, 10, 10 }, { 0x17, 32, 32 }, { 0x19, 2, 5 },
        { 0x1a, 75, 150 }, { 0x1b, 10, 10 }, { 0x1c, 1, 1 }, { 0x1d, 1, 1 }, { 0x1e, 10, 10 },
        { 0x21, 50, 50 }, { 0x22, 10, 10 }, { 0x24, 60, 105 }, { 0x25, 500, 875 }, { 0x26, 90, 90 },
        { 0x28, 5, 5 }, { 0x2b, 1, 1 }, { 0x2d, 10, 10 }, { 0x2e, 10, 10 }, { 0x2f, 94, 137 },
        { 0x30, 100, 100 }, { 0x31, 16, 16 }
    };
    static const int apart[] = { 0x12, 0x13, 0x14, 0x15, 0x16, 0x1f, 0x27 };
    float  p[3], v[3], far = 0.0f;
    size_t i;
    int    n, k;

    Ren_ParticleInit(&g_pool);
    CHECK(Ren_ParticleRand(&g_pool) == 41 && Ren_ParticleRand(&g_pool) == 18467 &&
          Ren_ParticleRand(&g_pool) == 6334, "the generator is the C library's");
    for (i = 0; i < sizeof want / sizeof want[0]; i++) {
        n = spawn(want[i].type, 3, 10.0f, 50.0f, 10.0f, 5.0f);
        if (n < want[i].least || n > want[i].most) {
            failures++;
            printf("FAIL: effect %02x throws %d\n", want[i].type, n);
        }
        checks++;
    }

    /* blood: from one point, 64 each way about the velocity, for half a second */
    n = spawn(0x0f, 3, 200.0f, 50.0f, 60.0f, 70.0f);
    for (k = Ren_ParticleActiveHead(&g_pool); k >= 0; k = Ren_ParticleActiveNext(&g_pool, k)) {
        Ren_ParticleGetPos(&g_pool, k, p);
        Ren_ParticleGetVel(&g_pool, k, v);
        if (fabsf(v[0] - 50.0f) > far) far = fabsf(v[0] - 50.0f);
        n -= p[0] == 100.0f && p[2] == 300.0f && fabsf(v[0] - 50.0f) <= 64.0f &&
             fabsf(v[1] - 60.0f) <= 64.0f && fabsf(v[2] - 70.0f) <= 64.0f &&
             nearly(Ren_ParticleGetScalar5(&g_pool, k), 0.5f) &&
             nearly(Ren_ParticleGetScalar6(&g_pool, k), 0.2f * 2400.0f);
    }
    CHECK(n == 0 && far > 50.0f, "blood spreads as it should");

    (void) spawn(0x17, 3, 40.0f, 0.0f, 0.0f, 0.0f);
    for (n = 0, k = Ren_ParticleActiveHead(&g_pool); k >= 0; k = Ren_ParticleActiveNext(&g_pool, k)) {
        Ren_ParticleGetPos(&g_pool, k, p);
        n += fabsf(hypotf(p[0] - 100.0f, p[1] - 200.0f) - 40.0f) < 0.01f;
    }
    CHECK(n == 32, "the ring has the radius of f");

    n = spawn(0x2e, 3, 50.0f, 0.0f, 0.0f, 0.0f);           /* falls in, four times its way a second */
    for (k = Ren_ParticleActiveHead(&g_pool); k >= 0; k = Ren_ParticleActiveNext(&g_pool, k)) {
        Ren_ParticleGetPos(&g_pool, k, p);
        Ren_ParticleGetVel(&g_pool, k, v);
        n -= nearly(v[0], (100.0f - p[0]) * 4.0f) && nearly(v[1], (200.0f - p[1]) * 4.0f) &&
             nearly(v[2], (300.0f - p[2]) * 4.0f);
    }
    CHECK(n == 0, "a ball that falls in on itself");

    /* --- a sprite in pieces --- */
    Ren_ParticleSetImages(NULL);
    CHECK(spawn(0x14, 0, 1238.0f, 1.57f, 0.6f, 0.0f) == 0, "nothing without pictures");
    Ren_ParticleSetImages(two_rows);
    CHECK(spawn(0x14, 0, 5.0f, 1.57f, 0.6f, 0.0f) == 0, "nor for a frame that has none");
    for (i = 0; i < sizeof apart / sizeof apart[0]; i++)
        CHECK(spawn(apart[i], 0, 1238.0f, 1.5707964f, 0.6f, 0.0f) == 5, "one for each pixel");
    /* turned by a quarter less a quarter: columns to +x, rows to -y; all home after 0.6 s */
    (void) spawn(0x14, 0, 1238.0f, 1.5707964f, 0.0f, 0.0f);
    for (n = 0, k = Ren_ParticleActiveHead(&g_pool); k >= 0; k = Ren_ParticleActiveNext(&g_pool, k)) {
        const int c = Ren_ParticleGetSprite(&g_pool, k);      /* 1 more than the pixel */
        const int at = c <= 9 ? c - 8 : c - 10 + 3;           /* 7 . 8 / 9 10 11 */

        Ren_ParticleGetPos(&g_pool, k, p);
        Ren_ParticleGetVel(&g_pool, k, v);
        n += fabsf(p[0] + v[0] * 0.6f - (99.0f + (float)(c == 9 ? 2 : at % 3))) < 0.01f &&
             fabsf(p[1] + v[1] * 0.6f - (201.0f - (float)(c == 9 ? 0 : at / 3))) < 0.01f;
    }
    CHECK(n == 5, "they come together where the sprite is");
    Ren_ParticleSetImages(NULL);

    /* --- movement at random --- */
    (void) spawn(0x22, 3, 5.0f, 30.0f, 40.0f, 0.0f);       /* 40 of them, within 30 */
    for (k = 0; k < 60; k++) (void) Ren_ParticleThink(&g_pool, 0.05f);
    for (n = 0, far = 0.0f, k = Ren_ParticleActiveHead(&g_pool); k >= 0;
         k = Ren_ParticleActiveNext(&g_pool, k)) {
        Ren_ParticleGetPos(&g_pool, k, p);
        far = fabsf(p[0] - 100.0f) > far ? fabsf(p[0] - 100.0f) : far;
        n++;
    }
    CHECK(n == 40 && far > 10.0f && far <= 43.0f, "a swarm keeps together");
    (void) spawn(0x21, 3, 80.0f, 400.0f, 500.0f, 300.0f);  /* drawn to a place in a second */
    for (k = 0; k < 19; k++) (void) Ren_ParticleThink(&g_pool, 0.05f);
    k = Ren_ParticleActiveHead(&g_pool);
    Ren_ParticleGetPos(&g_pool, k, p);
    CHECK(k >= 0 && fabsf(p[0] - 400.0f) < 60.0f && fabsf(p[1] - 500.0f) < 60.0f, "it gets there");

    /* --- emitters: smoke for 7 s, 2 at a time, 20 times a second --- */
    Ren_ParticleInit(&g_pool);
    p[0] = p[1] = p[2] = 0.0f;
    (void) Ren_ParticleSpawn(&g_pool, 0x0e, 6, p, 2.0f, 2, p);
    CHECK(Ren_ParticleActiveCount(&g_pool) == 0, "an emitter has not thrown yet");
    for (k = 0; k < 40; k++) (void) Ren_ParticleThink(&g_pool, 0.05f);
    n = Ren_ParticleActiveCount(&g_pool);
    CHECK(n > 30 * 4 && n < 31 * 10, "30 throws of 2 times 2 to 5 live for 1.5 s");
    CHECK(Ren_ParticleGetEffect(&g_pool, Ren_ParticleActiveHead(&g_pool)) == 0x19, "of smoke");
    for (k = 0; k < 100; k++) (void) Ren_ParticleThink(&g_pool, 0.05f);
    CHECK(Ren_ParticleThinkerActiveCount(&g_pool) == 0, "it ends after 7 s");
    for (k = 0; k < 32; k++) (void) Ren_ParticleThink(&g_pool, 0.05f);
    CHECK(Ren_ParticleActiveCount(&g_pool) == 0, "and the smoke soon after");
}

static void test_picture(void)
{
    static uint8_t  px[320 * 200], trans[65536];
    static uint16_t depth[320 * 200];
    Ren_Framebuffer fb = { px, 320, 320, 200 };
    Ren_DrawState   ds;
    Ren_View        view;
    Ren_Camera      cam;
    const float     ahead[3] = { 400.0f, 0.0f, 0.0f }, near[3] = { 100.0f, 0.0f, 0.0f };
    const float     behind[3] = { 10.0f, 0.0f, 0.0f };
    int             i, n, x0, x1, y0, y1;

    memset(&ds, 0, sizeof ds);
    ds.fb = &fb; ds.clipX1 = 319; ds.clipY1 = 199;
    ds.zbuf = depth; ds.zstride = 320; ds.zTest = ds.zWrite = 1;
    memset(&cam, 0, sizeof cam);
    View_Setup(&view, 320, 200);
    View_SetCamera(&view, &cam, 1.0f);
    for (i = 0; i < 65536; i++) trans[i] = (uint8_t)(i >> 8 ^ i ^ 0x55);

    /* far away it is one pixel, in its own colour, and leaves its depth */
    memset(px, 0x11, sizeof px); memset(depth, 0xff, sizeof depth);
    Ren_ParticleInit(&g_pool);
    (void) Ren_ParticleEmit(&g_pool, 0, ahead, NULL, 0x77, 1.0f, 0.0f);
    CHECK(Ren_ParticleDrawAll(&g_pool, &view, &ds, trans) == 1, "drawn");
    for (i = n = 0; i < 320 * 200; i++) n += px[i] == 0x77 && depth[i] == Ren_Z16(1.0f / 400.0f);
    CHECK(n == 1, "as one pixel");
    memset(px, 0x11, sizeof px);
    (void) Ren_ParticleDrawAll(&g_pool, &view, &ds, trans);
    for (i = n = 0; i < 320 * 200; i++) n += px[i] == 0x77;
    CHECK(n == 0, "not where something is as near");

    /* near and blended: 8 by 8 less the corners of 2 by 2, through the table */
    memset(depth, 0xff, sizeof depth);
    Ren_ParticleInit(&g_pool);
    (void) Ren_ParticleEmit(&g_pool, 0x06, near, NULL, 8, 1.5f, 0.0f);      /* ramp 8 starts 0x20 */
    (void) Ren_ParticleDrawAll(&g_pool, &view, &ds, trans);
    for (i = n = 0, x0 = y0 = 999, x1 = y1 = -1; i < 320 * 200; i++)
        if (px[i] != 0x11) {
            n += px[i] == (uint8_t)(0x20 ^ 0x11 ^ 0x55);
            if (i % 320 < x0) x0 = i % 320;
            if (i % 320 > x1) x1 = i % 320;
            if (i / 320 < y0) y0 = i / 320;
            if (i / 320 > y1) y1 = i / 320;
        }
    CHECK(x1 - x0 == 7 && y1 - y0 == 7 && n == 64 - 16, "a box without its corners, blended");
    CHECK(px[y0 * 320 + x0] == 0x11 && px[(y0 + 2) * 320 + x0] != 0x11, "the corners are the background");

    /* the ramp goes on with the life: at 0.75 of 1.5 s its middle */
    memset(depth, 0xff, sizeof depth); memset(px, 0, sizeof px);
    Ren_ParticleInit(&g_pool);
    (void) Ren_ParticleEmit(&g_pool, 0x06, near, NULL, 8, 0.75f, 0.0f);
    (void) Ren_ParticleDrawAll(&g_pool, &view, &ds, NULL);
    CHECK(px[100 * 320 + 160] == 0x28, "half its life, half the ramp");
    Ren_ParticleInit(&g_pool);
    (void) Ren_ParticleEmit(&g_pool, 0, behind, NULL, 1, 1.0f, 0.0f);
    CHECK(Ren_ParticleDrawAll(&g_pool, &view, &ds, NULL) == 0, "nothing within 20 units");
    CHECK(Ren_ParticleDrawAll(NULL, &view, &ds, NULL) == 0, "no pool");
}

int main(void)
{
    test_pool_init();
    test_emit_fields();
    test_emit_null_vel();
    test_emit_switch();
    test_classifier();
    test_spawn();
    test_exhaustion();
    test_thinker_linear();
    test_thinker_gravity();
    test_thinker_steering();
    test_thinker_swirl();
    test_thinker_expiry();
    test_thinker_free_reuse();
    test_thinker_null();
    test_spawn_emit_cases();
    test_spawn_thinker_cases();
    test_thinker_array_exhaustion();
    test_emit_both_empty();
    test_effects();
    test_picture();
    test_activepulse_bit();
    test_activepulse_reset_all_clear();
    test_activepulse_reset_all_set();
    test_activepulse_reset_mixed();
    test_activepulse_high_bits_ignored();
    test_activepulse_errors();

    printf("\n=== render_fx_selftest: %d checks, %d failures ===\n", checks, failures);
    return failures ? 1 : 0;
}
