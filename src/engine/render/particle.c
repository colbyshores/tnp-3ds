/*
 * particle.c — bounded particle pool + pinned emit primitive + §7 request->spawn
 * entry. See particle.h for the pinned/unpinned split and the decomp citations.
 *
 * Pure computation over caller-owned memory: byte-wise little-endian access only,
 * no PAL, no zone, no libc beyond <string.h> (memset/memcpy).
 */
#include "particle.h"

#include <string.h>

/* Little-endian dword read/write (the retail pool lives in x86 memory). */
static uint32_t p_rd32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static void p_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint32_t p_float_bits(float f)
{
    uint32_t bits;
    memcpy(&bits, &f, sizeof bits);
    return bits;
}

static float p_bits_float(uint32_t bits)
{
    float f;
    memcpy(&f, &bits, sizeof f);
    return f;
}

/* The +0x24 list link: retail stores a pointer, the port stores the next index. */
static int32_t p_link(const Ren_ParticlePool *pool, int idx)
{
    return (int32_t)p_rd32(pool->records[idx] + REN_PARTICLE_O_LINK);
}

static void p_set_link(Ren_ParticlePool *pool, int idx, int32_t next)
{
    p_wr32(pool->records[idx] + REN_PARTICLE_O_LINK, (uint32_t)next);
}

static int p_idx_ok(const Ren_ParticlePool *pool, int idx)
{
    return pool != NULL && idx >= 0 && idx < REN_PARTICLE_POOL_RECORDS;
}

void Ren_ParticleInit(Ren_ParticlePool *pool)
{
    int k;
    if (pool == NULL)
        return;
    memset(pool->records, 0, sizeof pool->records);
    pool->activeHead  = -1;
    pool->activeCount = 0;
    pool->emitScale   = 1.0f;
    pool->freeHead    = 0;
    /* Thread the free list through +0x24: record k -> k+1, last -> -1. Retail
     * leaves the last record's link 0 from the zeroing; the port uses -1 as the
     * end-of-list sentinel. */
    for (k = 0; k < REN_PARTICLE_POOL_RECORDS - 1; k++)
        p_set_link(pool, k, k + 1);
    p_set_link(pool, REN_PARTICLE_POOL_RECORDS - 1, -1);
}

void Ren_ParticleSetEmitScale(Ren_ParticlePool *pool, float scale)
{
    if (pool != NULL)
        pool->emitScale = scale;
}

int Ren_ParticleEmit(Ren_ParticlePool *pool, int effectId,
                     const float pos[3], const float vel[3],
                     int sprite, float scalar5, float scalar6)
{
    uint8_t *rec;
    int idx;
    int lo;

    if (pool == NULL || pos == NULL)
        return REN_PARTICLE_ERR_ARG;

    idx = pool->freeHead;
    if (idx != -1) {
        /* Pop the free list, push onto the active list (both via +0x24). */
        pool->freeHead = p_link(pool, idx);
        p_set_link(pool, idx, pool->activeHead);
        pool->activeCount++;
        pool->activeHead = idx;
    } else if (pool->activeHead != -1) {
        /* Free list empty: retail reuses the active head without growing the
         * count. Reproduced faithfully. */
        idx = pool->activeHead;
    } else {
        /* Both lists empty: retail would write through a NULL active head. */
        return REN_PARTICLE_ERR_EXHAUSTED;
    }

    rec = pool->records[idx];

    /* position (+0x00/+0x04/+0x08) */
    p_wr32(rec + REN_PARTICLE_O_POS_X, p_float_bits(pos[0]));
    p_wr32(rec + REN_PARTICLE_O_POS_Y, p_float_bits(pos[1]));
    p_wr32(rec + REN_PARTICLE_O_POS_Z, p_float_bits(pos[2]));

    /* velocity (+0x0c/+0x10/+0x14), zero when absent (retail param_3 == NULL) */
    if (vel != NULL) {
        p_wr32(rec + REN_PARTICLE_O_VEL_X, p_float_bits(vel[0]));
        p_wr32(rec + REN_PARTICLE_O_VEL_Y, p_float_bits(vel[1]));
        p_wr32(rec + REN_PARTICLE_O_VEL_Z, p_float_bits(vel[2]));
    } else {
        p_wr32(rec + REN_PARTICLE_O_VEL_X, 0u);
        p_wr32(rec + REN_PARTICLE_O_VEL_Y, 0u);
        p_wr32(rec + REN_PARTICLE_O_VEL_Z, 0u);
    }

    /* scalar5 (+0x1c) */
    p_wr32(rec + REN_PARTICLE_O_SCALAR5, p_float_bits(scalar5));

    /* 3-way switch on the effect id's low byte (FX_EmitParticle). */
    lo = effectId & 0xff;
    switch (lo) {
    case 0x21:
    case 0x29:
    case 0x2a:
        p_wr32(rec + REN_PARTICLE_O_SCALAR6, p_float_bits(scalar6));
        break;
    case 0x22:
        p_wr32(rec + REN_PARTICLE_O_SCALAR6, p_float_bits(scalar6));
        /* velocity := position (retail copies the just-written position) */
        p_wr32(rec + REN_PARTICLE_O_VEL_X, p_float_bits(pos[0]));
        p_wr32(rec + REN_PARTICLE_O_VEL_Y, p_float_bits(pos[1]));
        p_wr32(rec + REN_PARTICLE_O_VEL_Z, p_float_bits(pos[2]));
        break;
    default:
        /* retail: scalar6 * _DAT_006e974c (unpinned global -> pool.emitScale) */
        p_wr32(rec + REN_PARTICLE_O_SCALAR6, p_float_bits(scalar6 * pool->emitScale));
        break;
    }
    p_wr32(rec + REN_PARTICLE_O_SPRITE, (uint32_t)(int32_t)sprite);
    rec[REN_PARTICLE_O_EFFECT] = (uint8_t)lo;

    return idx;
}

int Ren_ParticleClassify(int effectId)
{
    switch (effectId & 0xff) {
    case 0x00:
    case 0x0f:
    case 0x11:
    case 0x31:
        return 1;                       /* three shorts */
    case 0x01:
    case 0x02:
    case 0x04:
    case 0x06:
    case 0x08:
    case 0x09:
    case 0x2e:
        return 0;                       /* none */
    default:
        return 2;                       /* three floats */
    }
}

int Ren_ParticleCaseIsPinned(int effectId)
{
    /* Only case 0 is a deterministic pass-through (no RNG). */
    return (effectId & 0xff) == 0;
}

int Ren_ParticleCaseInRange(int effectId)
{
    return (effectId & 0xff) <= REN_PARTICLE_CASE_MAX;
}

int Ren_ParticleSpawn(Ren_ParticlePool *pool, int type0, int type1,
                      const float pos[3], float f, int extraKind,
                      const float extra[3])
{
    int r;

    (void)extraKind; /* the classifier already fixed the wire framing */

    if (pool == NULL || pos == NULL)
        return REN_PARTICLE_ERR_ARG;

    if ((type0 & 0xff) != 0) {
        /* Cases 1..0x31 (and out-of-range ids) are RNG-driven and not ported. */
        return REN_PARTICLE_CASE_UNPINNED;
    }

    /* Case 0 (FX_DispatchEffect @ 0x4878f0, decomp 117123):
     *   FX_EmitParticle(type0, pos, extra, (byte)type1, f, 0)
     * i.e. scalar5 = the wire angle float f, scalar6 = 0, sprite masked to a byte. */
    r = Ren_ParticleEmit(pool, 0, pos, extra, type1 & 0xff, f, 0.0f);
    if (r < 0)
        return r;
    return REN_PARTICLE_SPAWNED;
}

int Ren_ParticleActiveCount(const Ren_ParticlePool *pool)
{
    return pool ? pool->activeCount : 0;
}

int Ren_ParticleFreeCount(const Ren_ParticlePool *pool)
{
    return pool ? (REN_PARTICLE_POOL_RECORDS - pool->activeCount) : 0;
}

int Ren_ParticleActiveHead(const Ren_ParticlePool *pool)
{
    return pool ? pool->activeHead : -1;
}

int Ren_ParticleActiveNext(const Ren_ParticlePool *pool, int idx)
{
    if (!p_idx_ok(pool, idx))
        return -1;
    return (int)p_link(pool, idx);
}

int Ren_ParticleGetEffect(const Ren_ParticlePool *pool, int idx)
{
    if (!p_idx_ok(pool, idx))
        return 0;
    return pool->records[idx][REN_PARTICLE_O_EFFECT];
}

int Ren_ParticleGetSprite(const Ren_ParticlePool *pool, int idx)
{
    if (!p_idx_ok(pool, idx))
        return 0;
    return (int)(int32_t)p_rd32(pool->records[idx] + REN_PARTICLE_O_SPRITE);
}

void Ren_ParticleGetPos(const Ren_ParticlePool *pool, int idx, float out[3])
{
    if (out == NULL)
        return;
    if (!p_idx_ok(pool, idx)) {
        out[0] = out[1] = out[2] = 0.0f;
        return;
    }
    out[0] = p_bits_float(p_rd32(pool->records[idx] + REN_PARTICLE_O_POS_X));
    out[1] = p_bits_float(p_rd32(pool->records[idx] + REN_PARTICLE_O_POS_Y));
    out[2] = p_bits_float(p_rd32(pool->records[idx] + REN_PARTICLE_O_POS_Z));
}

void Ren_ParticleGetVel(const Ren_ParticlePool *pool, int idx, float out[3])
{
    if (out == NULL)
        return;
    if (!p_idx_ok(pool, idx)) {
        out[0] = out[1] = out[2] = 0.0f;
        return;
    }
    out[0] = p_bits_float(p_rd32(pool->records[idx] + REN_PARTICLE_O_VEL_X));
    out[1] = p_bits_float(p_rd32(pool->records[idx] + REN_PARTICLE_O_VEL_Y));
    out[2] = p_bits_float(p_rd32(pool->records[idx] + REN_PARTICLE_O_VEL_Z));
}

float Ren_ParticleGetScalar5(const Ren_ParticlePool *pool, int idx)
{
    if (!p_idx_ok(pool, idx))
        return 0.0f;
    return p_bits_float(p_rd32(pool->records[idx] + REN_PARTICLE_O_SCALAR5));
}

float Ren_ParticleGetScalar6(const Ren_ParticlePool *pool, int idx)
{
    if (!p_idx_ok(pool, idx))
        return 0.0f;
    return p_bits_float(p_rd32(pool->records[idx] + REN_PARTICLE_O_SCALAR6));
}
