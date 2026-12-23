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
#include <stdio.h>
#include <string.h>

#include "particle.h"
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

static void test_case_mapping(void)
{
    CHECK(Ren_ParticleCaseIsPinned(0) == 1, "case 0 pinned");
    CHECK(Ren_ParticleCaseIsPinned(1) == 0, "case 1 unpinned");
    CHECK(Ren_ParticleCaseIsPinned(0x31) == 0, "case 0x31 unpinned");
    CHECK(Ren_ParticleCaseInRange(0) == 1, "case 0 in range");
    CHECK(Ren_ParticleCaseInRange(0x31) == 1, "case 0x31 in range");
    CHECK(Ren_ParticleCaseInRange(0x32) == 0, "case 0x32 out of range");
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

    /* non-zero case -> no spawn, count unchanged. */
    r = Ren_ParticleSpawn(&g_pool, 5, 0x01, pos, 0.0f, 2, extra);
    CHECK(r == REN_PARTICLE_CASE_UNPINNED, "spawn case 5 -> UNPINNED");
    CHECK(Ren_ParticleActiveCount(&g_pool) == 1, "spawn case 5: count unchanged");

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

static void test_thinker_rng_frozen(void)
{
    float pos[3] = {0.0f, 0.0f, 0.0f};
    float vel[3] = {5.0f, 5.0f, 5.0f};
    float out[3];
    int idx;

    Ren_ParticleInit(&g_pool);
    /* effect 0x16 -> RNG movement: position frozen, but the record still ages. */
    idx = Ren_ParticleEmit(&g_pool, 0x16, pos, vel, 0, 10.0f, 0.0f);
    Ren_ParticleThink(&g_pool, 1.0f);
    Ren_ParticleGetPos(&g_pool, idx, out);
    CHECK(out[0] == 0.0f && out[1] == 0.0f && out[2] == 0.0f,
          "think RNG 0x16: position frozen (movement unpinned)");
    CHECK(nearly(Ren_ParticleGetScalar5(&g_pool, idx), 9.0f),
          "think RNG 0x16: lifetime still aged by dt");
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
/* ------------------------------------------------------------------ */
static void test_case_kind(void)
{
    CHECK(Ren_ParticleCaseKind(0) == REN_PARTICLE_KIND_EMIT, "kind 0 -> EMIT");
    CHECK(Ren_ParticleCaseKind(0x1c) == REN_PARTICLE_KIND_EMIT, "kind 0x1c -> EMIT");
    CHECK(Ren_ParticleCaseKind(0x1d) == REN_PARTICLE_KIND_EMIT, "kind 0x1d -> EMIT");
    CHECK(Ren_ParticleCaseKind(0x0a) == REN_PARTICLE_KIND_THINKER, "kind 0xa -> THINKER");
    CHECK(Ren_ParticleCaseKind(0x0b) == REN_PARTICLE_KIND_THINKER, "kind 0xb -> THINKER");
    CHECK(Ren_ParticleCaseKind(0x0c) == REN_PARTICLE_KIND_THINKER, "kind 0xc -> THINKER");
    CHECK(Ren_ParticleCaseKind(0x0e) == REN_PARTICLE_KIND_THINKER, "kind 0xe -> THINKER");
    CHECK(Ren_ParticleCaseKind(0x20) == REN_PARTICLE_KIND_THINKER, "kind 0x20 -> THINKER");
    CHECK(Ren_ParticleCaseKind(0x23) == REN_PARTICLE_KIND_THINKER, "kind 0x23 -> THINKER");
    CHECK(Ren_ParticleCaseKind(0x29) == REN_PARTICLE_KIND_THINKER, "kind 0x29 -> THINKER");
    CHECK(Ren_ParticleCaseKind(0x2a) == REN_PARTICLE_KIND_THINKER, "kind 0x2a -> THINKER");
    /* sprite-draw cases (callee RNG) and RNG cases -> UNPINNED */
    CHECK(Ren_ParticleCaseKind(0x12) == REN_PARTICLE_KIND_UNPINNED, "kind 0x12 -> UNPINNED");
    CHECK(Ren_ParticleCaseKind(0x1f) == REN_PARTICLE_KIND_UNPINNED, "kind 0x1f -> UNPINNED");
    CHECK(Ren_ParticleCaseKind(0x01) == REN_PARTICLE_KIND_UNPINNED, "kind 0x01 -> UNPINNED");
    CHECK(Ren_ParticleCaseKind(0x32) == REN_PARTICLE_KIND_UNPINNED, "kind out-of-range -> UNPINNED");

    CHECK(Ren_ParticleCaseIsPinned(0) == 1, "pinned 0");
    CHECK(Ren_ParticleCaseIsPinned(0x1c) == 1, "pinned 0x1c");
    CHECK(Ren_ParticleCaseIsPinned(0x1d) == 1, "pinned 0x1d");
    CHECK(Ren_ParticleCaseIsPinned(0x0a) == 1, "pinned 0xa");
    CHECK(Ren_ParticleCaseIsPinned(0x2a) == 1, "pinned 0x2a");
    CHECK(Ren_ParticleCaseIsPinned(0x12) == 0, "unpinned 0x12");
    CHECK(Ren_ParticleCaseIsPinned(0x1f) == 0, "unpinned 0x1f");
    CHECK(Ren_ParticleCaseIsPinned(0x01) == 0, "unpinned 0x01");
}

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

    /* case 0x1d: emit, effect 0x1d, scalar6 = 0.3 (emitScale 1.0). */
    Ren_ParticleInit(&g_pool);
    r = Ren_ParticleSpawn(&g_pool, 0x1d, 0x01, pos, 1.0f, 2, extra);
    CHECK(r == REN_PARTICLE_SPAWNED, "spawn 0x1d -> SPAWNED");
    head = Ren_ParticleActiveHead(&g_pool);
    CHECK(Ren_ParticleGetEffect(&g_pool, head) == 0x1d, "spawn 0x1d: effect byte 0x1d");
    CHECK(nearly(Ren_ParticleGetScalar6(&g_pool, head), 0.3f), "spawn 0x1d: scalar6 = 0.3");

    /* 0x12 / 0x1f (sprite-draw, callee RNG) -> UNPINNED, no record. */
    Ren_ParticleInit(&g_pool);
    CHECK(Ren_ParticleSpawn(&g_pool, 0x12, 0, pos, 0.0f, 2, extra) == REN_PARTICLE_CASE_UNPINNED,
          "spawn 0x12 -> UNPINNED");
    CHECK(Ren_ParticleSpawn(&g_pool, 0x1f, 0, pos, 0.0f, 2, extra) == REN_PARTICLE_CASE_UNPINNED,
          "spawn 0x1f -> UNPINNED");
    CHECK(Ren_ParticleActiveCount(&g_pool) == 0, "spawn 0x12/0x1f: no pool record");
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
static int g_draw_calls;
static int g_draw_sprite_sum;
static int g_draw_effect_sum;

static void draw_probe(void *user, int idx, const float pos[3], int sprite, int effect)
{
    (void)user; (void)idx; (void)pos;
    g_draw_calls++;
    g_draw_sprite_sum += sprite;
    g_draw_effect_sum += effect;
}

static void test_render_seam(void)
{
    float pos[3] = {0.0f, 0.0f, 0.0f};
    int i, n;

    Ren_ParticleInit(&g_pool);
    for (i = 0; i < 5; i++)
        Ren_ParticleEmit(&g_pool, 0, pos, NULL, i, 10.0f, 0.0f);

    g_draw_calls = 0; g_draw_sprite_sum = 0; g_draw_effect_sum = 0;
    n = Ren_ParticleRender(&g_pool, draw_probe, NULL);
    CHECK(n == 5, "render seam: visits 5 active records");
    CHECK(g_draw_calls == 5, "render seam: callback called per record");
    CHECK(g_draw_sprite_sum == 0 + 1 + 2 + 3 + 4, "render seam: sprite byte handed to callback");
    CHECK(g_draw_effect_sum == 0, "render seam: effect byte handed to callback");

    /* NULL draw -> pure count, no crash. */
    n = Ren_ParticleRender(&g_pool, NULL, NULL);
    CHECK(n == 5, "render seam: NULL draw counts active");

    /* Empty pool -> 0. */
    Ren_ParticleInit(&g_pool);
    CHECK(Ren_ParticleRender(&g_pool, draw_probe, NULL) == 0, "render seam: empty pool -> 0");

    /* NULL pool -> ERR_ARG. */
    CHECK(Ren_ParticleRender(NULL, draw_probe, NULL) == REN_PARTICLE_ERR_ARG,
          "render seam: NULL pool -> ERR_ARG");
}

static void test_render_class(void)
{
    int blend;
    CHECK(Ren_ParticleRenderClass(0x1c, &blend) == REN_PARTICLE_SIZE_480 && blend == 0x80,
          "render class 0x1c -> 480/additive");
    CHECK(Ren_ParticleRenderClass(0x1d, &blend) == REN_PARTICLE_SIZE_480 && blend == 0x80,
          "render class 0x1d -> 480/additive");
    CHECK(Ren_ParticleRenderClass(0x30, &blend) == REN_PARTICLE_SIZE_480 && blend == 0x80,
          "render class 0x30 -> 480/additive");
    CHECK(Ren_ParticleRenderClass(0x04, &blend) == REN_PARTICLE_SIZE_320 && blend == 0x80,
          "render class 0x04 -> 320/additive");
    CHECK(Ren_ParticleRenderClass(0x0a, &blend) == REN_PARTICLE_SIZE_SCREEN && blend == 0x80,
          "render class 0x0a -> screen/additive");
    CHECK(Ren_ParticleRenderClass(0x0d, &blend) == REN_PARTICLE_SIZE_480 && blend == 0xff,
          "render class 0x0d -> 480/opaque");
    CHECK(Ren_ParticleRenderClass(0x31, &blend) == REN_PARTICLE_SIZE_480 && blend == 0xff,
          "render class 0x31 -> 480/opaque");
    CHECK(Ren_ParticleRenderClass(0x00, &blend) == REN_PARTICLE_SIZE_SCREEN && blend == 0xff,
          "render class 0x00 -> screen/opaque (default)");
    /* NULL blend is safe. */
    CHECK(Ren_ParticleRenderClass(0x1c, NULL) == REN_PARTICLE_SIZE_480, "render class NULL blend safe");
}

/* ------------------------------------------------------------------ */
/* Pinned draw projection + rasterise seam (FX_DrawParticles @ 0x48ca50) */
/* ------------------------------------------------------------------ */

/* A hand-built view (the FX test links no view.c, so the basis is set directly).
 * width 640 / height 480 -> centreX 320, centreY 240; vpFov 1.5, aspect 1.0 so
 * fx = fy = 640/1.5 = 426.6667. Basis forward=+X, right=+Y, up=+Z (orthonormal;
 * the projection only uses dot products, so any orthonormal set is valid). */
static void make_view(Ren_View *v)
{
    v->width = 640; v->height = 480;
    v->centreX = 320.0f; v->centreY = 240.0f;
    v->xScale = 320.0f; v->yScale = 240.0f;
    v->aspect = 1.0f;
    v->vpFov = 1.5f;
    v->origin = Ren_V3(0.0f, 0.0f, 0.0f);
    v->forward = Ren_V3(1.0f, 0.0f, 0.0f);
    v->right   = Ren_V3(0.0f, 1.0f, 0.0f);
    v->up      = Ren_V3(0.0f, 0.0f, 1.0f);
}

static void test_project_centre(void)
{
    Ren_View v;
    Ren_ParticleDraw d;
    float pos[3] = {100.0f, 0.0f, 0.0f};   /* straight ahead, w = 100 */

    make_view(&v);
    /* effect 0 -> SIZE_SCREEN (base 640*0.25 = 160), opaque. */
    CHECK(Ren_ParticleProject(&v, pos, 0x00, &d) == 1 && d.visible == 1,
          "project centre: visible");
    CHECK(nearly(d.depth, 100.0f), "project centre: depth = w");
    CHECK(nearly(d.invDepth, 0.01f), "project centre: invDepth = 1/w");
    CHECK(nearly(d.cx, 0.5f) && nearly(d.cy, 0.5f),
          "project centre: centred (0.5,0.5)");
    /* rawHalf = 160*1.5/100 = 2.4 -> half 2.4 (>=2 -> quad). */
    CHECK(nearly(d.half, 2.4f), "project centre: half = base*1.5/w");
    CHECK(d.vertexCount == 6, "project centre: half>=2 -> 6 verts");
    CHECK(d.sizeClass == REN_PARTICLE_SIZE_SCREEN && d.blend == 0xff,
          "project centre: size/blend class");
    CHECK(nearly(d.top, 0.5f - 2.4f) && nearly(d.bottom, 0.5f + 2.4f),
          "project centre: box = centre +/- half");
}

static void test_project_offaxis(void)
{
    Ren_View v;
    Ren_ParticleDraw d;
    float pos[3] = {100.0f, 50.0f, 30.0f};  /* rx=50, ry=30, w=100 */
    /* fx = fy = 640/1.5 = 426.6667. sx = 50*0.01*fx + 0.5; sy = 0.5 - 30*0.01*fy. */
    make_view(&v);
    CHECK(Ren_ParticleProject(&v, pos, 0x00, &d) == 1, "project offaxis: visible");
    CHECK(nearly(d.cx, 50.0f * 0.01f * (640.0f / 1.5f) + 0.5f),
          "project offaxis: sx = rx*invw*fx + 0.5");
    CHECK(nearly(d.cy, 0.5f - 30.0f * 0.01f * (640.0f / 1.5f)),
          "project offaxis: sy = 0.5 - ry*invw*fy");
}

static void test_project_depth_gate(void)
{
    Ren_View v;
    Ren_ParticleDraw d;
    float near[3] = {10.0f, 0.0f, 0.0f};    /* w = 10, not > 20 */
    float edge[3] = {20.0f, 0.0f, 0.0f};    /* w = 20, not > 20 (strict) */
    float past[3] = {20.0001f, 0.0f, 0.0f}; /* w just over 20 */

    make_view(&v);
    CHECK(Ren_ParticleProject(&v, near, 0x00, &d) == 0 && d.visible == 0,
          "project gate: w=10 culled");
    CHECK(Ren_ParticleProject(&v, edge, 0x00, &d) == 0 && d.visible == 0,
          "project gate: w=20 culled (strict >)");
    CHECK(Ren_ParticleProject(&v, past, 0x00, &d) == 1 && d.visible == 1,
          "project gate: w just over 20 drawn");
    /* behind the camera (negative w) is culled too. */
    {
        float back[3] = {-50.0f, 0.0f, 0.0f};
        CHECK(Ren_ParticleProject(&v, back, 0x00, &d) == 0, "project gate: behind camera culled");
    }
}

static void test_project_half_clamp(void)
{
    Ren_View v;
    Ren_ParticleDraw d;
    float far[3]  = {100000.0f, 0.0f, 0.0f}; /* rawHalf tiny -> floor 0.5 */
    float close[3] = {20.0001f, 0.0f, 0.0f}; /* effect 0x1c base 480 -> rawHalf huge -> ceil 4 */

    make_view(&v);
    CHECK(Ren_ParticleProject(&v, far, 0x00, &d) == 1, "project clamp: far visible");
    CHECK(nearly(d.half, 0.5f), "project clamp: half floors to 0.5");
    CHECK(d.vertexCount == 3, "project clamp: half<2 -> 3 verts (triangle)");

    CHECK(Ren_ParticleProject(&v, close, 0x1c, &d) == 1, "project clamp: close visible");
    CHECK(nearly(d.half, 4.0f), "project clamp: half ceilings to 4");
    CHECK(d.vertexCount == 6, "project clamp: half>=2 -> 6 verts");
}

static void test_project_size_classes(void)
{
    Ren_View v;
    Ren_ParticleDraw d;
    float pos[3] = {100.0f, 0.0f, 0.0f};

    make_view(&v);
    Ren_ParticleProject(&v, pos, 0x04, &d);   /* SIZE_320, additive */
    CHECK(d.sizeClass == REN_PARTICLE_SIZE_320 && d.blend == 0x80,
          "project class 0x04 -> 320/additive");
    Ren_ParticleProject(&v, pos, 0x0a, &d);   /* SIZE_SCREEN, additive */
    CHECK(d.sizeClass == REN_PARTICLE_SIZE_SCREEN && d.blend == 0x80,
          "project class 0x0a -> screen/additive");
    Ren_ParticleProject(&v, pos, 0x0d, &d);   /* SIZE_480, opaque */
    CHECK(d.sizeClass == REN_PARTICLE_SIZE_480 && d.blend == 0xff,
          "project class 0x0d -> 480/opaque");
}

static void test_project_reject(void)
{
    Ren_View v;
    Ren_ParticleDraw d;
    /* Far off to the side: sx is enormous, box entirely outside the centred bounds. */
    float side[3] = {100.0f, 100000.0f, 0.0f};
    /* Far above: sy is large negative, box outside the vertical bounds. */
    float above[3] = {100.0f, 0.0f, 100000.0f};

    make_view(&v);
    CHECK(Ren_ParticleProject(&v, side, 0x00, &d) == 0 && d.visible == 0,
          "project reject: far right off-screen culled");
    CHECK(Ren_ParticleProject(&v, above, 0x00, &d) == 0 && d.visible == 0,
          "project reject: far up off-screen culled");

    /* Partially on-screen at the right edge: reject passes, clamp applies. */
    {
        float edge[3] = {100.0f, 75.0f, 0.0f};  /* sx ~= centreX, half 2.4 */
        CHECK(Ren_ParticleProject(&v, edge, 0x00, &d) == 1 && d.visible == 1,
              "project clamp: edge particle visible");
        CHECK(nearly(d.right, v.centreX - 1.0f),
              "project clamp: right clamped to centreX-1");
    }

    /* A zero focal is culled, not drawn at the centred origin. */
    v.vpFov = 0.0f;
    CHECK(Ren_ParticleProject(&v, side, 0x00, &d) == 0, "project: zero vpFov culled");
}

static void test_project_null(void)
{
    Ren_View v;
    Ren_ParticleDraw d;
    float pos[3] = {100.0f, 0.0f, 0.0f};
    make_view(&v);
    CHECK(Ren_ParticleProject(NULL, pos, 0, &d) == REN_PARTICLE_ERR_ARG, "project NULL view");
    CHECK(Ren_ParticleProject(&v, NULL, 0, &d) == REN_PARTICLE_ERR_ARG, "project NULL pos");
    CHECK(Ren_ParticleProject(&v, pos, 0, NULL) == REN_PARTICLE_ERR_ARG, "project NULL out");
}

/* Bounded rasterise sink: proves the callback count is bounded by the active count. */
#define SINK_MAX 4096
static int g_sink_idx[SINK_MAX];
static int g_sink_count;

static void raster_probe(void *user, const Ren_ParticleDraw *d)
{
    (void)user;
    if (g_sink_count < SINK_MAX)
        g_sink_idx[g_sink_count] = d->index;
    g_sink_count++;
}

static void test_drawview_empty(void)
{
    Ren_View v;
    make_view(&v);
    Ren_ParticleInit(&g_pool);
    CHECK(Ren_ParticleDrawView(&g_pool, &v, raster_probe, NULL) == 0,
          "drawview empty: 0 visible");
    CHECK(Ren_ParticleDrawView(NULL, &v, raster_probe, NULL) == REN_PARTICLE_ERR_ARG,
          "drawview NULL pool -> ERR_ARG");
    CHECK(Ren_ParticleDrawView(&g_pool, NULL, raster_probe, NULL) == REN_PARTICLE_ERR_ARG,
          "drawview NULL view -> ERR_ARG");
}

static void test_drawview_order_and_bound(void)
{
    Ren_View v;
    float pos[3] = {100.0f, 0.0f, 0.0f};
    int i, walked, head;

    make_view(&v);
    Ren_ParticleInit(&g_pool);
    for (i = 0; i < 5; i++)
        Ren_ParticleEmit(&g_pool, 0, pos, NULL, i, 10.0f, 0.0f);

    g_sink_count = 0;
    CHECK(Ren_ParticleDrawView(&g_pool, &v, raster_probe, NULL) == 5,
          "drawview: 5 visible");
    CHECK(g_sink_count == 5, "drawview: callback per visible record");
    CHECK(g_sink_count <= Ren_ParticleActiveCount(&g_pool),
          "drawview: callback count bounded by active count");

    /* The retail consumer draws in active-list order (no depth sort): the sink order
     * must equal the active-list walk order. */
    head = Ren_ParticleActiveHead(&g_pool);
    walked = 0;
    for (i = head; i >= 0; i = Ren_ParticleActiveNext(&g_pool, i)) {
        CHECK(walked < g_sink_count && g_sink_idx[walked] == i,
              "drawview: raster order == active-list order");
        walked++;
        if (walked > REN_PARTICLE_POOL_RECORDS + 1) break;
    }
    CHECK(walked == 5, "drawview: walk covers 5");

    /* NULL raster -> pure count, no callback, still bounded. */
    CHECK(Ren_ParticleDrawView(&g_pool, &v, NULL, NULL) == 5,
          "drawview: NULL raster counts visible");
}

static void test_drawview_gating(void)
{
    Ren_View v;
    float front[3] = {100.0f, 0.0f, 0.0f};
    float behind[3] = {-50.0f, 0.0f, 0.0f};
    float side[3]  = {100.0f, 100000.0f, 0.0f};

    make_view(&v);
    Ren_ParticleInit(&g_pool);
    Ren_ParticleEmit(&g_pool, 0, front, NULL, 1, 10.0f, 0.0f);   /* visible */
    Ren_ParticleEmit(&g_pool, 0, behind, NULL, 2, 10.0f, 0.0f);  /* behind -> culled */
    Ren_ParticleEmit(&g_pool, 0, side, NULL, 3, 10.0f, 0.0f);    /* off-screen -> culled */

    g_sink_count = 0;
    CHECK(Ren_ParticleDrawView(&g_pool, &v, raster_probe, NULL) == 1,
          "drawview: only the on-screen front particle drawn");
    CHECK(g_sink_count == 1, "drawview: gated records not rasterised");
}

static void test_drawview_no_overflow(void)
{
    Ren_View v;
    float pos[3] = {100.0f, 0.0f, 0.0f};
    int i;

    make_view(&v);
    Ren_ParticleInit(&g_pool);
    /* Fill the whole pool with visible particles; the sink must not be overrun. */
    for (i = 0; i < REN_PARTICLE_POOL_RECORDS; i++)
        Ren_ParticleEmit(&g_pool, 0, pos, NULL, i & 0xff, 100.0f, 0.0f);

    g_sink_count = 0;
    CHECK(Ren_ParticleDrawView(&g_pool, &v, raster_probe, NULL) == REN_PARTICLE_POOL_RECORDS,
          "drawview overflow guard: all 2048 visible");
    CHECK(g_sink_count == REN_PARTICLE_POOL_RECORDS,
          "drawview overflow guard: callback count == active count (no overrun)");
}

/* ------------------------------------------------------------------ */
/* Defensive both-lists-empty branch (F3)                               */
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

int main(void)
{
    test_pool_init();
    test_emit_fields();
    test_emit_null_vel();
    test_emit_switch();
    test_classifier();
    test_case_mapping();
    test_spawn();
    test_exhaustion();
    test_thinker_linear();
    test_thinker_gravity();
    test_thinker_steering();
    test_thinker_swirl();
    test_thinker_rng_frozen();
    test_thinker_expiry();
    test_thinker_free_reuse();
    test_thinker_null();
    test_case_kind();
    test_spawn_emit_cases();
    test_spawn_thinker_cases();
    test_thinker_array_exhaustion();
    test_render_seam();
    test_render_class();
    test_project_centre();
    test_project_offaxis();
    test_project_depth_gate();
    test_project_half_clamp();
    test_project_size_classes();
    test_project_reject();
    test_project_null();
    test_drawview_empty();
    test_drawview_order_and_bound();
    test_drawview_gating();
    test_drawview_no_overflow();
    test_emit_both_empty();
    test_activepulse_bit();
    test_activepulse_reset_all_clear();
    test_activepulse_reset_all_set();
    test_activepulse_reset_mixed();
    test_activepulse_high_bits_ignored();
    test_activepulse_errors();

    printf("\n=== render_fx_selftest: %d checks, %d failures ===\n", checks, failures);
    return failures ? 1 : 0;
}
