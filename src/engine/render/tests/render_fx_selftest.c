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
    test_activepulse_bit();
    test_activepulse_reset_all_clear();
    test_activepulse_reset_all_set();
    test_activepulse_reset_mixed();
    test_activepulse_high_bits_ignored();
    test_activepulse_errors();

    printf("\n=== render_fx_selftest: %d checks, %d failures ===\n", checks, failures);
    return failures ? 1 : 0;
}
