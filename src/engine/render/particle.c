/*
 * particle.c — the particle pool, its movement, the effects that throw particles, and their
 * picture; see particle.h. Pure computation over caller-owned memory, byte-wise little-endian.
 *
 * PORT DECISIONS: the random numbers come from the pool's own generator, the C library's that
 * retail uses for everything (0x4aed40), so that a picture cannot change a fight. Within the
 * particles it is as in retail: drawing takes numbers too, for flickering colours, and so what is on
 * the screen changes how the others fly. A colour index outside the table, which retail reads from what lies next to it, is bounded.
 *
 * Provenance: spec-derived (GPL v2 posture), see particle.h.
 */
#include "particle.h"

#include <math.h>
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
    memset(pool->thinkers, 0, sizeof pool->thinkers);
    pool->activeHead  = -1;
    pool->activeCount = 0;
    pool->emitScale   = REN_PARTICLE_GRAVITY;
    pool->seed        = 1u;
    memset(pool->thinkerNext, 0, sizeof pool->thinkerNext);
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

/* 0x4aed40: the C library's generator, 0..0x7fff */
int Ren_ParticleRand(Ren_ParticlePool *pool)
{
    pool->seed = pool->seed * 214013u + 2531011u;
    return (int) (pool->seed >> 16 & 0x7fffu);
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

int Ren_ParticleSpawnThinker(Ren_ParticlePool *pool, int effectId,
                             const float pos[3], const float vel[3],
                             int sprite, float scalar)
{
    int slot;
    int lo;
    uint8_t *rec;
    float lifetime;

    if (pool == NULL || pos == NULL)
        return REN_PARTICLE_ERR_ARG;

    /* Linear scan for the first free slot (lifetime <= 0), as retail does. */
    for (slot = 0; slot < REN_PARTICLE_THINKER_RECORDS; slot++) {
        if (p_bits_float(p_rd32(pool->thinkers[slot] + REN_PARTICLE_T_LIFETIME)) <= 0.0f)
            break;
    }
    if (slot >= REN_PARTICLE_THINKER_RECORDS)
        return REN_PARTICLE_ERR_EXHAUSTED; /* retail: "Too many thinkers!" */

    rec = pool->thinkers[slot];
    lo  = effectId & 0xff;

    rec[REN_PARTICLE_T_EFFECT] = (uint8_t)lo;
    p_wr32(rec + REN_PARTICLE_T_POS_X, p_float_bits(pos[0]));
    p_wr32(rec + REN_PARTICLE_T_POS_Y, p_float_bits(pos[1]));
    p_wr32(rec + REN_PARTICLE_T_POS_Z, p_float_bits(pos[2]));
    /* Retail writes velocity only when param_3 != NULL (leaves stale bytes otherwise). */
    if (vel != NULL) {
        p_wr32(rec + REN_PARTICLE_T_VEL_X, p_float_bits(vel[0]));
        p_wr32(rec + REN_PARTICLE_T_VEL_Y, p_float_bits(vel[1]));
        p_wr32(rec + REN_PARTICLE_T_VEL_Z, p_float_bits(vel[2]));
    }
    p_wr32(rec + REN_PARTICLE_T_SPRITE, (uint32_t)(int32_t)sprite);
    p_wr32(rec + REN_PARTICLE_T_SCALAR, p_float_bits(scalar));

    /* Fixed lifetime per effect id (FX_SpawnParticleThinker switch). The default
     * branch leaves the lifetime unchanged (the slot stays free). */
    switch (lo) {
    case 0x0a:        lifetime = 3.0f; break;
    case 0x0b:
    case 0x29:
    case 0x2a:        lifetime = 3.4028235e+38f; break; /* FLT_MAX */
    case 0x0c:        lifetime = scalar; break;
    case 0x0e:
    case 0x23:        lifetime = 7.0f; break;
    case 0x20:        lifetime = 5.0f; break;
    default:          return slot; /* fields filled, lifetime untouched (still free) */
    }
    p_wr32(rec + REN_PARTICLE_T_LIFETIME, p_float_bits(lifetime));
    return slot;
}

/* -0.5..0.5 */
static float p_rand_half(Ren_ParticlePool *pool)
{
    return (float) Ren_ParticleRand(pool) * (1.0f / 32767.0f) - 0.5f;
}

int Ren_ParticleThink(Ren_ParticlePool *pool, float dt)
{
    int prev = -2;   /* -2 = "the previous pointer is the active head" */
    int idx;
    int freed = 0;

    if (pool == NULL)
        return REN_PARTICLE_ERR_ARG;

    idx = pool->activeHead;
    while (idx >= 0) {
        uint8_t *rec = pool->records[idx];
        int next = (int)p_link(pool, idx);
        int eff  = rec[REN_PARTICLE_O_EFFECT];

        float px = p_bits_float(p_rd32(rec + REN_PARTICLE_O_POS_X));
        float py = p_bits_float(p_rd32(rec + REN_PARTICLE_O_POS_Y));
        float pz = p_bits_float(p_rd32(rec + REN_PARTICLE_O_POS_Z));
        float vx = p_bits_float(p_rd32(rec + REN_PARTICLE_O_VEL_X));
        float vy = p_bits_float(p_rd32(rec + REN_PARTICLE_O_VEL_Y));
        float vz = p_bits_float(p_rd32(rec + REN_PARTICLE_O_VEL_Z));
        float s6 = p_bits_float(p_rd32(rec + REN_PARTICLE_O_SCALAR6));
        float life = p_bits_float(p_rd32(rec + REN_PARTICLE_O_SCALAR5));

        switch (eff) {
        case 0x16:
        case 0x21: {
            /* Drawn to the place in the velocity, arriving as the life ends; 0x16 wavers. */
            const float shake = eff == 0x16 ? 5.0f : 0.0f;
            int         n = dt > 0.0f && life / dt < 1.0e6f ? (int) (life / dt) : 1000000;
            float       f, nx, ny;

            if (n < 3)
                n += 5;
            f = (float) n;
            nx = px + ((vx - px) + (vy - py) * s6 + p_rand_half(pool) * f * shake) / f;
            ny = py + ((vy - py) - (vx - nx) * s6 + p_rand_half(pool) * f * shake) / f;
            p_wr32(rec + REN_PARTICLE_O_POS_X, p_float_bits(nx));
            p_wr32(rec + REN_PARTICLE_O_POS_Y, p_float_bits(ny));
            p_wr32(rec + REN_PARTICLE_O_POS_Z, p_float_bits(vz));
            break;
        }
        case 0x22: {
            /* Up to 12.8 units a frame anywhere, and 20 back when it gets further than s6. */
            const float home[3] = { vx, vy, vz };
            float       at[3] = { px, py, pz };
            int         k;

            for (k = 0; k < 3; k++) {
                at[k] += (float) (Ren_ParticleRand(pool) * 255 / 32767 - 128) * 0.1f;
                if (at[k] > home[k] + s6)
                    at[k] -= 20.0f;
                else if (at[k] < home[k] - s6)
                    at[k] += 20.0f;
                p_wr32(rec + REN_PARTICLE_O_POS_X + 4u * (unsigned) k, p_float_bits(at[k]));
            }
            break;
        }
        case 0x29:
        case 0x2a: {
            /* Fixed steering step (FX_DrawParticleThinkers case 0x29/0x2a). */
            float f1 = (vz - pz) * s6;
            float nx = px - ((vy - py) + f1) * -0.1f;
            float ny = py - (-(vx - nx) - f1) * -0.1f;
            float nz = pz - ((vy - ny) - (vx - nx)) * s6 * -0.1f;
            p_wr32(rec + REN_PARTICLE_O_POS_X, p_float_bits(nx));
            p_wr32(rec + REN_PARTICLE_O_POS_Y, p_float_bits(ny));
            p_wr32(rec + REN_PARTICLE_O_POS_Z, p_float_bits(nz));
            break;
        }
        case 0x30: {
            /* Fixed swirl step (FX_DrawParticleThinkers case 0x30). */
            float nx = (vy - py) + px;
            float ny = py - (vx - nx);
            float nz = pz - dt * 200.0f;
            p_wr32(rec + REN_PARTICLE_O_POS_X, p_float_bits(nx));
            p_wr32(rec + REN_PARTICLE_O_POS_Y, p_float_bits(ny));
            p_wr32(rec + REN_PARTICLE_O_POS_Z, p_float_bits(nz));
            break;
        }
        default:
            /* Linear motion + gravity on the z velocity (FX_DrawParticleThinkers
             * default branch). */
            p_wr32(rec + REN_PARTICLE_O_POS_X, p_float_bits(vx * dt + px));
            p_wr32(rec + REN_PARTICLE_O_POS_Y, p_float_bits(vy * dt + py));
            p_wr32(rec + REN_PARTICLE_O_POS_Z, p_float_bits(vz * dt + pz));
            p_wr32(rec + REN_PARTICLE_O_VEL_Z, p_float_bits(vz - s6 * dt));
            break;
        }

        /* Age the record and free it when expired (retail: scalar5 -= dt). */
        {
            life -= dt;
            p_wr32(rec + REN_PARTICLE_O_SCALAR5, p_float_bits(life));
            if (life <= 0.0f) {
                if (prev == -2)
                    pool->activeHead = next;
                else
                    p_set_link(pool, prev, next);
                p_set_link(pool, idx, pool->freeHead);
                pool->freeHead = idx;
                pool->activeCount--;
                freed++;
                /* prev unchanged: the freed slot's predecessor now points to next. */
            } else {
                prev = idx;
            }
        }

        idx = next;
    }

    Ren_ParticleRunEmitters(pool, dt);
    return freed;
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

static int t_idx_ok(const Ren_ParticlePool *pool, int idx)
{
    return pool != NULL && idx >= 0 && idx < REN_PARTICLE_THINKER_RECORDS;
}

int Ren_ParticleThinkerActiveCount(const Ren_ParticlePool *pool)
{
    int i, n = 0;
    if (pool == NULL)
        return 0;
    for (i = 0; i < REN_PARTICLE_THINKER_RECORDS; i++)
        if (p_bits_float(p_rd32(pool->thinkers[i] + REN_PARTICLE_T_LIFETIME)) > 0.0f)
            n++;
    return n;
}

float Ren_ParticleGetThinkerLifetime(const Ren_ParticlePool *pool, int idx)
{
    if (!t_idx_ok(pool, idx))
        return 0.0f;
    return p_bits_float(p_rd32(pool->thinkers[idx] + REN_PARTICLE_T_LIFETIME));
}

void Ren_ParticleSetThinkerLifetime(Ren_ParticlePool *pool, int idx, float life)
{
    if (t_idx_ok(pool, idx))
        p_wr32(pool->thinkers[idx] + REN_PARTICLE_T_LIFETIME, p_float_bits(life));
}

int Ren_ParticleGetThinkerEffect(const Ren_ParticlePool *pool, int idx)
{
    if (!t_idx_ok(pool, idx))
        return 0;
    return pool->thinkers[idx][REN_PARTICLE_T_EFFECT];
}

int Ren_ParticleGetThinkerSprite(const Ren_ParticlePool *pool, int idx)
{
    if (!t_idx_ok(pool, idx))
        return 0;
    return (int)(int32_t)p_rd32(pool->thinkers[idx] + REN_PARTICLE_T_SPRITE);
}

void Ren_ParticleGetThinkerPos(const Ren_ParticlePool *pool, int idx, float out[3])
{
    if (out == NULL)
        return;
    if (!t_idx_ok(pool, idx)) {
        out[0] = out[1] = out[2] = 0.0f;
        return;
    }
    out[0] = p_bits_float(p_rd32(pool->thinkers[idx] + REN_PARTICLE_T_POS_X));
    out[1] = p_bits_float(p_rd32(pool->thinkers[idx] + REN_PARTICLE_T_POS_Y));
    out[2] = p_bits_float(p_rd32(pool->thinkers[idx] + REN_PARTICLE_T_POS_Z));
}

void Ren_ParticleGetThinkerVel(const Ren_ParticlePool *pool, int idx, float out[3])
{
    if (out == NULL)
        return;
    if (!t_idx_ok(pool, idx)) {
        out[0] = out[1] = out[2] = 0.0f;
        return;
    }
    out[0] = p_bits_float(p_rd32(pool->thinkers[idx] + REN_PARTICLE_T_VEL_X));
    out[1] = p_bits_float(p_rd32(pool->thinkers[idx] + REN_PARTICLE_T_VEL_Y));
    out[2] = p_bits_float(p_rd32(pool->thinkers[idx] + REN_PARTICLE_T_VEL_Z));
}

float Ren_ParticleGetThinkerScalar(const Ren_ParticlePool *pool, int idx)
{
    if (!t_idx_ok(pool, idx))
        return 0.0f;
    return p_bits_float(p_rd32(pool->thinkers[idx] + REN_PARTICLE_T_SCALAR));
}

/* ------------------------------------------------------------------ */
/* The effects (0x4878f0, 0x48bd30) and the picture (0x48d230)         */
/* ------------------------------------------------------------------ */

#define PI_2 1.5707964f

/* Twelve ramps of sixteen palette indices, bright to dark (0x51a9c0). */
#define RAMPS 12
static const uint8_t g_ramp[RAMPS * 16] = {
    0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x10, 0x0f, 0x0e, 0x0d, 0x0c, 0x0b, 0x0a, 0x09,
    0xa6, 0xa6, 0xa7, 0xa7, 0xa8, 0xa8, 0xa9, 0xa9, 0xaa, 0xaa, 0xab, 0xab, 0xac, 0xad, 0xae, 0xaf,
    0x86, 0x87, 0x88, 0x88, 0x89, 0x89, 0x8a, 0x8a, 0x8b, 0x8b, 0x8c, 0x8c, 0x8d, 0x8d, 0x8e, 0x8e,
    0xf7, 0xf7, 0xf7, 0xf7, 0xf8, 0xf8, 0xf8, 0xf8, 0xf9, 0xf9, 0xf9, 0xf9, 0xfa, 0xfa, 0xfa, 0xfa,
    0xb2, 0xb2, 0xb3, 0xb3, 0xb4, 0xb4, 0xb5, 0xb5, 0xda, 0xda, 0xd9, 0xd9, 0x91, 0x92, 0x92, 0x93,
    0xb2, 0xb2, 0xb3, 0xb3, 0xb4, 0xb4, 0xb5, 0xb5, 0xda, 0xda, 0xd9, 0xd9, 0x91, 0x92, 0x92, 0x93,
    0xe8, 0xe8, 0xe9, 0xe9, 0xea, 0xea, 0xeb, 0xeb, 0xec, 0xec, 0xec, 0xed, 0xed, 0xed, 0xee, 0xee,
    0x5f, 0x5f, 0x5e, 0x5e, 0x5d, 0x5c, 0x5b, 0x59, 0x57, 0xbb, 0xbb, 0xba, 0xba, 0xb9, 0xb9, 0xb8,
    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
    0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f,
    0xf3, 0xf3, 0xf3, 0xf4, 0xf4, 0xf4, 0xf5, 0xf0, 0xf5, 0xf0, 0xf5, 0xf0, 0xf1, 0xf1, 0xf2, 0xf2,
    0x9a, 0x9a, 0x9a, 0x9a, 0x9a, 0x9a, 0x9a, 0x9a, 0x9b, 0x9b, 0x9b, 0x9b, 0x9c, 0x9d, 0x9e, 0x9e
};

static uint8_t ramp(int row, int at)
{
    const int i = (row & 0xff) * 16 + at;

    return g_ramp[i < 0 ? 0 : i < RAMPS * 16 ? i : RAMPS * 16 - 1];
}

/* ---- random numbers ------------------------------------------------------- */

/* 0..1 */
static float unit(Ren_ParticlePool *p) { return (float) Ren_ParticleRand(p) * (1.0f / 32767.0f); }
/* 0..255 */
static int byte(Ren_ParticlePool *p) { return Ren_ParticleRand(p) * 255 / 32767; }
/* -128..127 */
static float swing(Ren_ParticlePool *p) { return (float) (byte(p) - 128); }
/* the same in whole parts: retail divides the integer */
static float part(Ren_ParticlePool *p, int less, int by) { return (float) ((byte(p) - less) / by); }

/* ---- the effects ------------------------------------------------------------ */

static Ren_ParticleImageFn g_image;
void Ren_ParticleSetImages(Ren_ParticleImageFn fn) { g_image = fn; }

typedef struct { float x, y, z; } V;
static V v3(float x, float y, float z) { V r; r.x = x; r.y = y; r.z = z; return r; }
static V add(V a, V b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static V scale(V a, float f) { return v3(a.x * f, a.y * f, a.z * f); }
static float len(V a) { return sqrtf(a.x * a.x + a.y * a.y + a.z * a.z); }
static V norm(V a)
{
    const float l = len(a);

    return l > 0.0f ? scale(a, 1.0f / l) : a;
}

/* A place around `at`, out by up to 128 / by. */
static V around(Ren_ParticlePool *p, V at, int byXY, int byZ)
{
    V r;

    r.x = at.x + part(p, 128, byXY);
    r.y = at.y + part(p, 128, byXY);
    r.z = at.z + part(p, 128, byZ);
    return r;
}

/* `v`, disturbed by up to 128 * f each way. */
static V shaken(Ren_ParticlePool *p, V v, float f)
{
    V r;

    r.x = v.x + swing(p) * f;
    r.y = v.y + swing(p) * f;
    r.z = v.z + swing(p) * f;
    return r;
}

static void emit(Ren_ParticlePool *p, int type, V at, V vel, int color, float life, float fall)
{
    const float a[3] = { at.x, at.y, at.z }, v[3] = { vel.x, vel.y, vel.z };

    (void) Ren_ParticleEmit(p, type, a, v, color, life, fall);
}

/* How many, from a number out of a script. */
static int count(float f) { return f >= 1.0f ? (f < 4096.0f ? (int) f : 4096) : 0; }

/*
 * The effects that take a sprite apart, or put it together: a particle for each of its pixels,
 * in its colour. The sprite lies flat, turned by `angle`; `f` is the number of its frame.
 */
static void from_image(Ren_ParticlePool *p, int type, V at, int sub, V v, float f)
{
    Ren_ParticleImage im;
    const uint8_t    *px;
    float             angle, c, s, life = fabsf(v.y);
    int               i, j;
    V                 row, home;

    if (g_image == NULL || !(f >= 0.0f && f < 65536.0f) || !g_image((int) f, &im))
        return;
    angle = (type == 0x15 ? (float) sub * 0.024546094f : type == 0x16 ? v.z : v.x) - PI_2;
    c = cosf(angle);
    s = sinf(angle);
    home = v3(-(float) im.originY * s - (float) im.originX * c,
              (float) im.originY * c - (float) im.originX * s, 0.0f);
    row = add(at, home);
    for (px = im.pixels, j = 0; j < im.height; j++, row.x += s, row.y -= c)
        for (i = 0; i < im.width; i++, px++) {
            const V here = v3(row.x + c * (float) i, row.y + s * (float) i, row.z);
            V       far, way;
            float   t;

            if (*px == 0)
                continue;
            switch (type) {
            case 0x12: case 0x1f:         /* 0x48b820: to a cloud above or a trail below, or from it */
                if (type == 0x12)
                    far = v3(here.x + (unit(p) - 0.5f) * 300.0f, here.y + (unit(p) - 0.5f) * 300.0f,
                             here.z + unit(p) * 25.0f + 450.0f);
                else
                    far = v3(here.x, here.y, here.z - 25.0f - unit(p) * 75.0f);
                if (!(life > 0.0f))
                    return;
                way = scale(add(far, scale(here, -1.0f)), 1.0f / life);
                if (v.y >= 0.0f)
                    emit(p, 0, far, scale(way, -1.0f), *px, life, 0.0f);
                else
                    emit(p, 0, here, way, *px, life, type == 0x12 ? -0.5f : 0.0f);
                break;
            case 0x13:                    /* blown away */
                t = unit(p) * 500.0f;
                emit(p, 0, here, v3(-cosf(v.x) * t, -sinf(v.x) * t, 0.0f), *px + 1, unit(p) * life,
                     0.0f);
                break;
            case 0x14:                    /* streaming in */
                t = unit(p) * 800.0f;
                far = v3(cosf(v.x) * t, sinf(v.x) * t, 0.0f);
                emit(p, 0, add(here, far), scale(far, -1.6666666f), *px + 1, 0.6f, 0.0f);
                break;
            case 0x15:                    /* to a place, each at its own speed */
                t = unit(p) * 0.5f;
                if (t > 0.0f)
                    emit(p, 0, here, scale(add(v, scale(here, -1.0f)), 1.0f / t), *px + 1, t, 0.0f);
                break;
            case 0x16:                    /* wavering to a place; the velocity is that place */
                emit(p, 0x16, here, v3(here.x - at.x + v.x, here.y - at.y + v.y, at.z), *px + 1, 1.5f,
                     swing(p) * 5e-06f);
                break;
            default:                      /* 0x27: staying where it is */
                emit(p, 0x27, here, v3(0.0f, 0.0f, 0.0f), *px + 1, life, 0.0f);
                break;
            }
        }
}

/* 0x2c: a cone of sparks around the line from `at` to `to`, `wide` in the middle. */
static void spindle(Ren_ParticlePool *p, V at, int sub, V to, float wide)
{
    const V     line = add(to, scale(at, -1.0f)), d = norm(line);
    const float l = len(line);
    const V     side = v3(d.y, -d.x, d.z);
    const V     over = v3(d.z * d.y + d.x * d.z, d.z * d.y - d.z * d.x, -d.x * d.x - d.y * d.y);
    const int   n = count(l);
    float       from = (float) (int) (l * -0.5f);
    int         i, k;

    for (i = 0; i < n; i++, from += 1.0f, at = add(at, scale(d, l / (float) n))) {
        const float r = wide - wide * 4.0f / (l * l) * from * from;

        for (k = 0; k < 5; k++) {
            const float t = unit(p) * 6.28f;
            const V     out = add(scale(side, cosf(t) * r), scale(over, sinf(t) * r));

            emit(p, 0x2c, add(at, out),
                 add(scale(out, -4.0f), scale(d, (1.0f - (float) i / l) * 100.0f)), sub,
                 (float) i * 0.2f / l, 0.03f);
        }
    }
}

/* 0x2f: a ring that spreads, and debris thrown up from its middle. */
static void burst(Ren_ParticlePool *p, V at, int sub, V v, float life)
{
    int i, n = (byte(p) >> 3) + 64;

    for (i = 0; i < n; i++) {
        const float a = ((float) i + (float) byte(p) / 255.0f) * 6.2831855f / (float) n;
        const float r = swing(p) / 30.0f, c = cosf(a), s = sinf(a);

        emit(p, 0x2f, v3(at.x + c * r, at.y + s * r, at.z + swing(p) * 0.05f),
             v3(v.x + c * 500.0f, v.y + s * 500.0f, v.z), sub, life, 0.0f);
    }
    for (n = byte(p) / 20 + 30; n > 0; n--) {
        const V from = v3(at.x + swing(p) / 30.0f, at.y + swing(p) / 30.0f, at.z + swing(p) * 0.05f);
        const float x = swing(p) / 6.0f, y = swing(p) / 6.0f, z = (float) byte(p) * 0.5f;

        emit(p, 0x2f, from, v3(v.x + x, v.y + y, v.z + z + 200.0f), sub, life, 0.0f);
    }
}

/* PINNED, 0x4878f0: `sub` is a colour or a ramp of them, `v` and `f` mean something else each time. */
int Ren_ParticleSpawn(Ren_ParticlePool *p, int type, int sub, const float pos[3], float f,
                      int extraKind, const float extra[3])
{
    V     at, v, w;
    float a, b;
    int   n, k;

    (void) extraKind;                     /* told the reader how long the message is */
    if (p == NULL || pos == NULL)
        return REN_PARTICLE_ERR_ARG;
    type &= 0xff;
    sub &= 0xff;
    at = v3(pos[0], pos[1], pos[2]);
    v = extra != NULL ? v3(extra[0], extra[1], extra[2]) : v3(0.0f, 0.0f, 0.0f);
    switch (type) {
    case 0x00:
    case 0x1c:
        emit(p, type, at, v, sub, f, 0.0f);
        break;
    case 0x1d:
        emit(p, type, at, v, sub, f, 0.3f);
        break;
    case 0x01: case 0x02: case 0x04:
        at = around(p, at, 20, 40);
        w.x = swing(p) * cosf(f) * 0.25f;
        w.y = swing(p) * sinf(f) * 0.25f;
        w.z = (float) (byte(p) - 64) * 0.5f;
        emit(p, type == 2 ? 0 : type, at, w, sub, 0.75f, 0.3f);
        break;
    case 0x03:
        for (n = (byte(p) & 7) + 4; n > 0; n--) {
            const V from = around(p, at, 20, 40);

            w.x = v.x + swing(p) * cosf(f) * 0.25f;
            w.y = v.y + swing(p) * sinf(f) * 0.25f;
            w.z = v.z + part(p, 64, 2);
            emit(p, type, from, w, ramp(sub, byte(p) >> 4), 0.75f, 0.3f);
        }
        break;
    case 0x05:
        for (n = (byte(p) & 7) + 20; n > 0; n--) {
            const V from = around(p, at, 20, 25);

            emit(p, type, from, v, ramp(sub, byte(p) >> 4), 0.5f, 0.3f);
        }
        break;
    case 0x06:                            /* smoke, drifting */
        v = f == -9999.0f ? v3(0.0f, 0.0f, 0.0f) : v3(cosf(f) * 50.0f, sinf(f) * 50.0f, 0.0f);
        for (n = (byte(p) & 3) + 2; n > 0; n--)
            emit(p, type, around(p, at, 30, 40), v, sub, 1.5f, -0.04f);
        break;
    case 0x07:
        for (n = (byte(p) & 3) + 1; n > 0; n--)
            emit(p, type, around(p, at, 30, 40), v, sub, 0.5f, -0.04f);
        break;
    case 0x08:                            /* flying apart */
        f = f > 1.0f ? 1.0f : f >= 0.0f ? f : 0.0f;
        for (n = (byte(p) & 15) + 45; n > 0; n--) {
            const V from = around(p, at, 20, 40);

            w.x = swing(p) * 2.5f;
            w.y = swing(p) * 2.5f;
            w.z = (float) (byte(p) - 64) * 2.5f;
            emit(p, type, from, w, sub, f, 0.08f);
        }
        break;
    case 0x09:
        for (n = (byte(p) & 31) + 60; n > 0; n--) {
            const V from = around(p, at, 20, 40);

            w.x = swing(p) * 0.25f;
            w.y = swing(p) * 0.25f;
            w.z = (float) (byte(p) - 64) * 0.5f;
            emit(p, type, from, w, sub, 1.0f, 0.08f);
        }
        break;
    case 0x0a: case 0x0b: case 0x0c: case 0x0e: case 0x20: case 0x23: case 0x29: case 0x2a:
        n = Ren_ParticleSpawnThinker(p, type, pos, extra, sub, f);
        return n < 0 ? n : REN_PARTICLE_SPAWNED;
    case 0x0d: case 0x19:
        for (n = (byte(p) & 3) + 2; n > 0; n--)
            emit(p, type, around(p, at, 30, 40), v, sub, 1.5f, -0.04f);
        break;
    case 0x0f:                            /* blood */
        for (n = count(f); n > 0; n--)
            emit(p, type, at, shaken(p, v, 0.5f), sub, 0.5f, 0.2f);
        break;
    case 0x11:
        for (n = count(f); n > 0; n--) {
            const V from = around(p, at, 20, 40);

            w.x = v.x + part(p, 128, 2);
            w.y = v.y + part(p, 128, 2);
            w.z = v.z + part(p, 64, 2);
            emit(p, type, from, w, sub, 5.0f, 0.08f);
        }
        break;
    case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x1f: case 0x27:
        from_image(p, type, at, sub, v, f);
        break;
    case 0x17:                            /* a rising ring */
        a = swing(p) / 256.0f;
        for (n = 0; n < 32; n++, a += 0.19625f)
            emit(p, type, v3(at.x - cosf(a) * f, at.y + sinf(a) * f, at.z), v3(0.0f, 0.0f, 150.0f),
                 sub, 2.5f, 0.03f);
        break;
    case 0x18:                            /* sparks along a line */
        w = add(v, scale(at, -1.0f));
        b = len(w) * 0.1f;
        w = scale(norm(w), 10.0f);
        for (n = 0; (float) n < b && n < 4096; n++, at = add(at, w))
            for (k = 0; (float) k < f && k < 4096; k++)
                emit(p, 0x10, at, shaken(p, w, 0.5f), sub, 0.5f, -0.1f);
        break;
    case 0x1a:                            /* back blast */
        for (k = 2; k < 64; k *= 2) {
            const V   mid = add(at, scale(v, (float) k));
            const int m = k < 8 ? 2 : 1;

            for (n = (byte(p) & 15) + 15; n > 0; n--) {
                w.x = mid.x + (float) ((byte(p) - 128) * m / 20);
                w.y = mid.y + (float) ((byte(p) - 128) * m / 20);
                w.z = mid.z + (float) ((byte(p) - 128) * m / 30);
                emit(p, 6, w, v3(cosf(f) * 20.0f, sinf(f) * 20.0f, 0.0f), sub, 1.5f, -0.04f);
            }
        }
        break;
    case 0x1b:
        for (n = count(f); n > 0; n--)
            emit(p, type, at, shaken(p, v, 0.02f), sub, 0.75f, 1.0f);
        break;
    case 0x1e:                            /* drips */
        for (n = count(f); n > 0; n--)
            emit(p, type, at, shaken(p, v, 0.01f), sub, 1.5f, 0.0f);
        break;
    case 0x21:                            /* drawn in; the velocity is the place */
        for (n = 0; n < 50; n++) {
            b = (float) byte(p) * f / 255.0f;
            a = (float) byte(p);
            w = v3(at.x + cosf(a) * b, at.y + sinf(a) * b, at.z);
            emit(p, type, w, v, sub, 1.0f, swing(p) / 150.0f);
        }
        break;
    case 0x22:                            /* a swarm that keeps within v.x of here */
        for (n = count(v.y); n > 0; n--)
            emit(p, type, at, v, sub, f, v.x);
        break;
    case 0x24: case 0x25: {
        const int   lines = type == 0x24 ? 3 : 25;
        float       x = (float) (int) (at.x - 10.0f);
        float       y = (float) (int) (at.y - (type == 0x24 ? 10.0f : 25.0f));

        for (k = 0; k < lines; k++, x += 3.0f, y += 3.0f)
            for (n = (byte(p) & 15) + 20; n > 0; n--) {
                V from;

                from.x = type == 0x24 ? x + swing(p) * 0.1f : at.x + part(p, 128, 10);
                from.y = y + swing(p) * 0.1f;
                from.z = at.z + part(p, 128, 20);
                w.x = swing(p) * 0.25f;
                w.y = swing(p) * 0.25f;
                w.z = (float) (byte(p) - 64);
                emit(p, type, from, w, sub, type == 0x24 ? 3.0f : 1.0f, 0.08f);
            }
        break;
    }
    case 0x26:
        for (n = 0; n < 90; n++) {
            V from;

            from.x = at.x + part(p, 8, 40);
            from.y = at.y + part(p, 8, 40);
            from.z = at.z + part(p, 128, 10);
            w.x = part(p, 32, 10);
            w.y = part(p, 32, 10);
            w.z = (float) (byte(p) - 64);
            emit(p, type, from, w, sub, 1.0f, 0.08f);
        }
        break;
    case 0x28:
        for (n = 0; n < 5; n++) {
            const V from = around(p, at, 10, 20);

            w.x = swing(p) * 0.25f;
            w.y = swing(p) * 0.25f;
            w.z = (float) (byte(p) - 64);
            emit(p, type, from, w, sub, 1.0f, 0.08f);
        }
        break;
    case 0x2b:                            /* retail hands over a place as the velocity */
        a = (unit(p) - 0.5f) * 2.0f * v.x;
        b = (unit(p) - 0.5f) * 2.0f * v.y;
        w = v3(at.x + b * cosf(f - PI_2) + a * cosf(f), at.y + b * sinf(f - PI_2) + a * sinf(f), at.z);
        emit(p, 6, at, w, sub, v.z / (150.0f + (unit(p) - 0.5f) * 50.0f), 0.0f);
        break;
    case 0x2c:
        spindle(p, at, sub, v, f);
        break;
    case 0x2d:                            /* a jet */
        for (n = 0; n < 10; n++) {
            b = (float) (byte(p) + 100);
            a = f + swing(p) * 0.00125f;
            emit(p, type, at, v3(v.x + cosf(a) * b, v.y + sinf(a) * b, v.z + swing(p) * 0.5f), sub, 0.5f,
                 0.2f);
        }
        break;
    case 0x2e:                            /* a ball that falls in on itself */
        for (n = count(f); n > 0; n--) {
            do {
                w.x = swing(p);
                w.y = swing(p);
                w.z = swing(p);
            } while (len(w) > 128.0f);
            emit(p, type, add(at, w), scale(w, -4.0f), sub, 0.2f, 0.0f);
        }
        break;
    case 0x2f:
        burst(p, at, sub, v, f);
        break;
    case 0x30:                            /* two turning strands; the velocity is the middle */
        for (n = 0; n < 50; n++) {
            a = (float) n * 0.1256f;
            for (k = 40; k >= -40; k -= 80)
                emit(p, type, v3(at.x + cosf(a) * (float) k, at.y + sinf(a) * (float) k,
                                 at.z - (130.0f - a * 5.0f)), at, ramp(sub, byte(p) >> 4), 1.2f, 0.3f);
        }
        break;
    case 0x31:                            /* a ring across the direction f */
        b = swing(p) / 256.0f;
        for (n = 0; n < 16; n++, b += 0.3925f) {
            w = v3(cosf(b) * v.x * sinf(f), -cosf(b) * v.x * cosf(f), sinf(b) * v.x);
            emit(p, type, add(at, w), scale(w, 20.0f), sub, 0.4f, 0.0f);
        }
        break;
    default:
        return REN_PARTICLE_CASE_UNPINNED;
    }
    return REN_PARTICLE_SPAWNED;
}

/* One throw of an emitter (0x48bd30); the time to the next. */
static float think(Ren_ParticlePool *p, int slot)
{
    const int   type = Ren_ParticleGetThinkerEffect(p, slot);
    const int   sub = Ren_ParticleGetThinkerSprite(p, slot);
    const float f = Ren_ParticleGetThinkerScalar(p, slot);
    float       pos[3], vel[3], v[3], a, step;
    V           at, w;
    int         n, i;

    Ren_ParticleGetThinkerPos(p, slot, pos);
    Ren_ParticleGetThinkerVel(p, slot, vel);
    at = v3(pos[0], pos[1], pos[2]);
    switch (type) {
    case 0x0a:                            /* a fountain */
        for (n = 0; (float) n < f * 0.025f && n < 4096; n++) {
            w.x = (unit(p) - 0.5f) * f * 0.5f;
            w.y = (unit(p) - 0.5f) * f * 0.5f;
            w.z = unit(p) * f * 0.25f + f;
            emit(p, type, at, w, ramp(sub, byte(p) >> 4), f * 0.02f, 0.08f);
        }
        return 0.05f;
    case 0x0b:
        for (n = 0; n < 90; n++) {
            w.x = part(p, 32, 10);
            w.y = part(p, 32, 10);
            w.z = (float) (byte(p) - 64);
            emit(p, type, at, w, ramp(sub, byte(p) >> 4), f * 0.02f, 0.08f);
        }
        return 0.1f;
    case 0x0c: case 0x0e:                 /* smoke */
        for (n = 0; (float) n < f && n < 4096; n++) {
            for (i = 0; i < 3; i++)
                v[i] = vel[i] + part(p, 128, 5);
            (void) Ren_ParticleSpawn(p, type == 0x0c ? 0x0d : 0x19, sub, pos, 0.0f, 0, v);
        }
        return 0.05f;
    case 0x20:                            /* a square of rising sparks */
        n = count(f / 6.0f);
        step = sqrtf(f * f * 2.0f);
        for (a = vel[0], i = 0; i < 4; i++) {
            const V corner = v3(at.x + cosf(a + 0.7853982f) * f, at.y + sinf(a + 0.7853982f) * f, 0.0f);
            int     k;

            a -= PI_2;
            for (k = 0; k < n; k++) {
                const float d = (float) k * step / (float) n;

                emit(p, 4, v3(corner.x + cosf(a) * d, corner.y + sinf(a) * d, at.z + unit(p) * 16.0f),
                     v3(0.0f, 0.0f, 27.0f), sub, 1.5f, -0.08f);
            }
        }
        return 0.3f;
    case 0x23:                            /* blood in spurts */
        for (i = 0; i < 3; i++)
            v[i] = vel[i] + part(p, 128, 5);
        (void) Ren_ParticleSpawn(p, 0x0f, sub, pos, f, 1, v);
        return (float) byte(p) * 0.01f + 0.5f;
    default:                              /* 0x29, 0x2a: a whirl; the velocity is its middle */
        for (n = 0; n < 5; n++) {
            a = unit(p) * 6.2831855f;
            w = v3(at.x + cosf(a) * vel[0], at.y + sinf(a) * vel[0], at.z);
            emit(p, type, w, at, sub, 5.0f, unit(p) * 2.0f - 1.0f);
        }
        return f > 0.001f ? f : 0.001f;   /* PORT DECISION: 0 would never end */
    }
}

void Ren_ParticleRunEmitters(Ren_ParticlePool *p, float dt)
{
    int i;

    for (i = 0; p != NULL && i < REN_PARTICLE_THINKER_RECORDS; i++) {
        const float life = Ren_ParticleGetThinkerLifetime(p, i);

        if (!(life > 0.0f))
            continue;
        Ren_ParticleSetThinkerLifetime(p, i, life - dt);
        for (p->thinkerNext[i] -= dt; p->thinkerNext[i] <= 0.0f; )
            p->thinkerNext[i] += think(p, i);
    }
}

/* ---- the picture ------------------------------------------------------------- */

/* PINNED, 0x48cfc0: it is asked for again on every line. A ramp goes by the life that is left of
 * `full` seconds, or at random. */
static uint8_t color(Ren_ParticlePool *p, int type, int sub, float life)
{
    float full;

    switch (type) {
    case 0x24:                                             full = 3.0f;  break;
    case 0x04: case 0x06: case 0x19:                       full = 1.5f;  break;
    case 0x08: case 0x09: case 0x25: case 0x26: case 0x28: full = 1.0f;  break;
    case 0x01:                                             full = 0.75f; break;
    case 0x07: case 0x10:                                  full = 0.5f;  break;
    case 0x2e:                                             full = 0.25f; break;
    case 0x31: return ramp(sub, (int) (15.0f - (0.4f - life) * 40.0f));
    case 0x17: return ramp(sub, (int) (life * 16.0f / 2.5f * 0.5f + 7.0f));
    case 0x0d: case 0x0f: case 0x11: case 0x1b: case 0x1e:
    case 0x21: case 0x29: case 0x2a: case 0x2c:
        return ramp(sub, byte(p) >> 4);
    case 0x27:                                             /* flickers out */
        return (uint8_t) (unit(p) > life ? (byte(p) >> 5) + 0x12 : sub);
    default:
        return (uint8_t) sub;
    }
    return ramp(sub, (int) ((full - life) * 16.0f / full));
}

/* PINNED, 0x48ca50, for a screen of 640 x 480 (the last case is a quarter of its width). */
float Ren_ParticleSize(int effect, float depth)
{
    float s = 160.0f;

    switch (effect) {
    case 0x06: case 0x07: case 0x0d: case 0x19: case 0x1c: case 0x1d: case 0x2d: case 0x2f: case 0x30: case 0x31:
        s = 480.0f;
        break;
    case 0x04:
        s = 320.0f;
        break;
    default:
        break;
    }
    s = 1.5f * s / depth;
    return s < 0.5f ? 0.5f : s > 4.0f ? 4.0f : s;
}

/* PINNED, 0x48d230: a box of half a pixel to four each way, without the corners when it is large
 * enough to have thirds; behind what is nearer, and like it in the Z buffer afterwards. */
static int box(Ren_ParticlePool *p, int i, const Ren_View *view, Ren_DrawState *ds,
               Ren_ParticleBox *out)
{
    const int   type = Ren_ParticleGetEffect(p, i), sub = Ren_ParticleGetSprite(p, i);
    const float life = Ren_ParticleGetScalar5(p, i);
    const float wide = (float) view->width, high = (float) view->height;
    float       pos[3], w, x, y, size, half[2], x0, x1, y0, y1;
    int         blend = 0, k;
    Ren_Vec3    d;

    Ren_ParticleGetPos(p, i, pos);
    d = Ren_V3(pos[0] - view->origin.x, pos[1] - view->origin.y, pos[2] - view->origin.z);
    w = Ren_V3Dot(d, view->forward);
    if (!(w > 20.0f) || !(view->vpFov > 0.0f))
        return 0;
    x = view->centreX - 0.5f + Ren_V3Dot(d, view->right) / w * wide / view->vpFov;
    y = view->centreY - 0.5f - Ren_V3Dot(d, view->up) / w * wide / view->vpFov * view->aspect;
    size = wide * 0.25f;
    switch (type) {
    case 0x06: case 0x07: case 0x19: case 0x1c: case 0x1d: case 0x2d: case 0x2f: case 0x30:
        blend = 1;
        size = wide * 1.5f;
        break;
    case 0x04:
        blend = 1;
        size = wide;
        break;
    case 0x0a: case 0x11:
        blend = 1;
        break;
    case 0x0d: case 0x31:
        size = wide * 1.5f;
        break;
    default:
        break;
    }
    for (k = 0; k < 2; k++) {             /* in pixels of a 320 by 200 screen */
        const float px = k == 0 ? (float) ds->fb->width / 320.0f : (float) ds->fb->height / 200.0f;

        half[k] = size / w < 0.5f * px ? 0.5f * px : size / w > 4.0f * px ? 4.0f * px : size / w;
    }
    x0 = x - half[0];
    x1 = x + half[0];
    y0 = y - half[1];
    y1 = y + half[1];
    if (!(y0 < high && y1 > 0.0f && x0 < wide && x1 > 0.0f))
        return 0;
    x0 = x0 < 0.0f ? 0.0f : x0;
    x1 = x1 < wide ? x1 : wide - 1.0f;
    y0 = y0 < 0.0f ? 0.0f : y0;
    y1 = y1 < high ? y1 : high - 1.0f;
    if (!(y1 > y0))
        return 0;
    if (ds->zbuf != NULL && ds->zNeed != NULL &&
        !ds->zNeed(ds, (int) x0, (int) y0, (int) x1, (int) y1, 1.0f / w, 1.0f / w))
        return 0;
    out->near = 1.0f / w;
    out->middle[0] = x + 0.5f;            /* the 3D mode's corners lie on pixels' edges */
    out->middle[1] = y + 0.5f;
    out->size = Ren_ParticleSize(type, w);
    out->z    = Ren_Z16(out->near);
    out->blend = blend;
    out->x[0] = (int) x0;                 /* columns and rows, the last ones not drawn */
    out->x[1] = (int) x1;
    out->y[0] = (int) y0;
    out->y[1] = (int) y1;
    k = (int) ((x1 - x0) / 3.0f);
    out->midX[0] = (int) (x0 + (float) k);
    out->midX[1] = (int) (x1 - (float) k);
    k = (int) ((y1 - y0) / 3.0f);
    out->midY[0] = (int) (y0 + (float) k);
    out->midY[1] = (int) (y1 - (float) k);
    if (out->y[1] - out->y[0] > REN_PARTICLE_LINES)
        out->y[1] = out->y[0] + REN_PARTICLE_LINES;
    for (k = 0; k < out->y[1] - out->y[0]; k++)
        out->ink[k] = color(p, type, sub, life);
    return 1;
}

void Ren_ParticleDrawBox(Ren_DrawState *ds, const Ren_ParticleBox *b, const uint8_t *trans)
{
    const int first = b->y[0] > ds->clipY0 ? b->y[0] : ds->clipY0;
    const int last = b->y[1] - 1 < ds->clipY1 ? b->y[1] - 1 : ds->clipY1;
    int       line, k;

    if (first > last || b->x[0] >= b->x[1])
        return;
    if (ds->zbuf != NULL && ds->zNeed != NULL &&
        !ds->zNeed(ds, b->x[0], first, b->x[1], last, b->near, b->near))
        return;
    for (line = first; line <= last; line++) {
        const int     full = line >= b->midY[0] && line < b->midY[1];
        const int     from = full ? b->x[0] : b->midX[0], to = full ? b->x[1] : b->midX[1];
        const uint8_t ink = b->ink[line - b->y[0]];
        uint8_t      *out = ds->fb->pixels + (size_t) line * (size_t) ds->fb->stride;
        uint16_t     *zs = ds->zbuf != NULL ? ds->zbuf + (size_t) line * (size_t) ds->zstride : NULL;

        for (k = from; k < to; k++) {
            if (zs != NULL) {
                if (b->z >= zs[k])
                    continue;
                zs[k] = b->z;
            }
            out[k] = b->blend && trans != NULL ? trans[ink << 8 | out[k]] : ink;
        }
    }
}

int Ren_ParticleBoxes(Ren_ParticlePool *p, const Ren_View *view, Ren_DrawState *ds,
                      void (*fn)(void *user, const Ren_ParticleBox *box), void *user)
{
    Ren_ParticleBox b;
    int             i, n = 0;

    if (p == NULL || view == NULL || ds == NULL || ds->fb == NULL || fn == NULL ||
        view->width > ds->fb->width || view->height > ds->fb->height)
        return 0;
    for (i = Ren_ParticleActiveHead(p); i >= 0; i = Ren_ParticleActiveNext(p, i))
        if (box(p, i, view, ds, &b)) {
            fn(user, &b);
            n++;
        }
    return n;
}

typedef struct { Ren_DrawState *ds; const uint8_t *trans; } BoxPen;

static void draw_box(void *user, const Ren_ParticleBox *b)
{
    const BoxPen *pen = (const BoxPen *) user;

    Ren_ParticleDrawBox(pen->ds, b, pen->trans);
}

int Ren_ParticleDrawAll(Ren_ParticlePool *p, const Ren_View *view, Ren_DrawState *ds,
                        const uint8_t *trans)
{
    BoxPen pen = { ds, trans };

    return Ren_ParticleBoxes(p, view, ds, draw_box, &pen);
}
