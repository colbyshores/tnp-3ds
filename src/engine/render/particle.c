/*
 * particle.c — bounded particle pool + pinned emit primitive + §7 request->spawn
 * entry. See particle.h for the pinned/unpinned split and the decomp citations.
 *
 * Pure computation over caller-owned memory: byte-wise little-endian access only,
 * no PAL, no zone, no libc beyond <string.h> (memset/memcpy).
 *
 * Provenance: spec-derived (GPL v2 posture), see particle.h.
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
    memset(pool->thinkers, 0, sizeof pool->thinkers);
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

int Ren_ParticleCaseKind(int effectId)
{
    if ((effectId & 0xff) > REN_PARTICLE_CASE_MAX)
        return REN_PARTICLE_KIND_UNPINNED;
    switch (effectId & 0xff) {
    /* Deterministic FX_EmitParticle emits (FX_DispatchEffect cases 0 / 0x1c / 0x1d). */
    case 0x00:
    case 0x1c:
    case 0x1d:
        return REN_PARTICLE_KIND_EMIT;
    /* Deterministic FX_SpawnParticleThinker spawns (FX_DispatchEffect cases
     * 0xa/0xb/0xc/0xe/0x20/0x23/0x29/0x2a). */
    case 0x0a:
    case 0x0b:
    case 0x0c:
    case 0x0e:
    case 0x20:
    case 0x23:
    case 0x29:
    case 0x2a:
        return REN_PARTICLE_KIND_THINKER;
    /* 0x12 / 0x1f route to FX_DrawEffectSprite (RNG in the callee, draws a sprite
     * directly); every other label calls the LCG in the dispatcher body. Both are
     * unpinned here. */
    default:
        return REN_PARTICLE_KIND_UNPINNED;
    }
}

int Ren_ParticleCaseIsPinned(int effectId)
{
    return Ren_ParticleCaseKind(effectId) != REN_PARTICLE_KIND_UNPINNED;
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

    switch (Ren_ParticleCaseKind(type0)) {
    case REN_PARTICLE_KIND_EMIT: {
        /* FX_DispatchEffect deterministic emits. scalar5 = the wire angle float f,
         * sprite masked to a byte. scalar6: 0 for case 0 / 0x1c, 0.3f for 0x1d. */
        float scalar6 = ((type0 & 0xff) == 0x1d) ? 0.3f : 0.0f;
        r = Ren_ParticleEmit(pool, type0 & 0xff, pos, extra, type1 & 0xff, f, scalar6);
        if (r < 0)
            return r;
        return REN_PARTICLE_SPAWNED;
    }
    case REN_PARTICLE_KIND_THINKER: {
        /* FX_DispatchEffect thinker spawns: FX_SpawnParticleThinker(type0, pos,
         * extra, (byte)type1, f). */
        r = Ren_ParticleSpawnThinker(pool, type0 & 0xff, pos, extra, type1 & 0xff, f);
        if (r < 0)
            return r;
        return REN_PARTICLE_SPAWNED;
    }
    default:
        /* RNG cases (and the sprite-draw cases 0x12/0x1f) are not ported. */
        return REN_PARTICLE_CASE_UNPINNED;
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

        switch (eff) {
        case 0x16:
        case 0x21:
        case 0x22:
            /* RNG-driven movement (FUN_004aed40) — not reproduced: position frozen. */
            break;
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
            float life = p_bits_float(p_rd32(rec + REN_PARTICLE_O_SCALAR5)) - dt;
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

    /* The 64-slot thinker array ages by -=dt; otherwise every spawn occupies a
     * slot permanently. Effect-body emission remains unported (disclosed). */
    {
        int i;
        for (i = 0; i < REN_PARTICLE_THINKER_RECORDS; i++) {
            uint8_t *t = pool->thinkers[i];
            float life = p_bits_float(p_rd32(t + REN_PARTICLE_T_LIFETIME));
            if (life > 0.0f) {
                life -= dt;
                p_wr32(t + REN_PARTICLE_T_LIFETIME, p_float_bits(life));
            }
        }
    }
    return freed;
}

int Ren_ParticleRender(const Ren_ParticlePool *pool, Ren_ParticleDrawFn draw, void *user)
{
    int idx;
    int n = 0;

    if (pool == NULL)
        return REN_PARTICLE_ERR_ARG;

    for (idx = pool->activeHead; idx >= 0; idx = (int)p_link(pool, idx)) {
        const uint8_t *rec = pool->records[idx];
        if (draw != NULL) {
            float pos[3];
            pos[0] = p_bits_float(p_rd32(rec + REN_PARTICLE_O_POS_X));
            pos[1] = p_bits_float(p_rd32(rec + REN_PARTICLE_O_POS_Y));
            pos[2] = p_bits_float(p_rd32(rec + REN_PARTICLE_O_POS_Z));
            draw(user, idx, pos,
                 (int)(int32_t)p_rd32(rec + REN_PARTICLE_O_SPRITE),
                 rec[REN_PARTICLE_O_EFFECT]);
        }
        n++;
    }
    return n;
}

int Ren_ParticleRenderClass(int effectId, int *blend)
{
    int lo = effectId & 0xff;
    int size = REN_PARTICLE_SIZE_SCREEN;
    int bl = 0xff; /* opaque (retail cVar4 = -1) */

    /* R_DrawSprites @ 0x48ca50, decomp 123610-123640 (effect byte as signed char;
     * all listed ids are < 0x80 so the sign does not change the grouping). */
    if (lo == 0x06 || lo == 0x19 || lo == 0x07 || lo == 0x1c ||
        lo == 0x2d || lo == 0x2f || lo == 0x1d || lo == 0x30) {
        size = REN_PARTICLE_SIZE_480; bl = 0x80;
    } else if (lo == 0x04) {
        size = REN_PARTICLE_SIZE_320; bl = 0x80;
    } else if (lo == 0x0a || lo == 0x11) {
        size = REN_PARTICLE_SIZE_SCREEN; bl = 0x80;
    } else if (lo == 0x0d || lo == 0x31) {
        size = REN_PARTICLE_SIZE_480; bl = 0xff;
    } else {
        size = REN_PARTICLE_SIZE_SCREEN; bl = 0xff;
    }

    if (blend != NULL)
        *blend = bl;
    return size;
}

int Ren_ParticleProject(const Ren_View *view, const float pos[3], int effect,
                        Ren_ParticleDraw *out)
{
    float dx, dy, dz;
    float rx, ry, w, invw;
    float fx, fy, sx, sy;
    float baseSize, rawHalf, half;
    float top, bottom, left, right;
    float cx05, cy05;
    int   blend, sizeClass;

    if (view == NULL || pos == NULL || out == NULL)
        return REN_PARTICLE_ERR_ARG;

    memset(out, 0, sizeof *out);
    out->effect = effect & 0xff;

    /* d = pos - eye (retail FUN_0043e820; eye = DAT_006b8090 = view->origin). */
    dx = pos[0] - view->origin.x;
    dy = pos[1] - view->origin.y;
    dz = pos[2] - view->origin.z;

    /* view basis -> (rx, ry, w) (retail FUN_00485610 / R_LoadTexVec, projection.md §1.1). */
    rx = dx * view->right.x   + dy * view->right.y   + dz * view->right.z;
    ry = dx * view->up.x      + dy * view->up.y      + dz * view->up.z;
    w  = dx * view->forward.x + dy * view->forward.y + dz * view->forward.z;
    out->depth = w;

    /* Depth gate: retail draws only when 20.0 < w (decomp 119286). A non-positive or
     * NaN w fails the test and is culled. */
    if (!(w > REN_PARTICLE_DRAW_MIN_DEPTH)) {
        out->visible = 0;
        return 0;
    }
    invw = 1.0f / w;
    out->invDepth = invw;

    /* Focal (projection.md §1.2): fx = width/vpFov, fy = fx*aspect. A zero vpFov
     * (an unbuilt view) yields a zero focal rather than a divide-by-zero. */
    if (view->vpFov == 0.0f) {           /* no focal: cull rather than draw at 0.5 */
        out->visible = 0;
        return 0;
    }
    fx = (float)view->width / view->vpFov;
    fy = fx * view->aspect;

    /* Centred screen centre + half-pixel offset (retail local_82c / local_834). */
    sx = rx * invw * fx + 0.5f;
    sy = 0.5f - ry * invw * fy;
    out->cx = sx;
    out->cy = sy;

    /* Size/blend class keyed on the effect byte (pinned). */
    sizeClass = Ren_ParticleRenderClass(effect, &blend);
    out->sizeClass = sizeClass;
    out->blend = blend;
    baseSize = (sizeClass == REN_PARTICLE_SIZE_480) ? 480.0f
             : (sizeClass == REN_PARTICLE_SIZE_320) ? 320.0f
             : ((float)view->width * 0.25f);   /* DAT_006b8320 * 0.25 */

    /* Half-size = clamp((base*1.5)/w, 0.5, 4) (retail local_844 / local_848). */
    rawHalf = (baseSize * 1.5f) * invw;
    half = rawHalf;
    if (half < REN_PARTICLE_HALF_MIN) half = REN_PARTICLE_HALF_MIN;
    if (half > REN_PARTICLE_HALF_MAX) half = REN_PARTICLE_HALF_MAX;
    out->half = half;

    top    = sy - half;
    bottom = sy + half;
    left   = sx - half;
    right  = sx + half;

    /* Off-screen reject on the UNCLAMPED box (retail decomp 119338-119339). The
     * centred bounds are centreX-0.5 / centreY-0.5 (DAT_006b61e4 / DAT_006b61e0). */
    cx05 = view->centreX - 0.5f;
    cy05 = view->centreY - 0.5f;
    if (!(top < cy05 && -cy05 < bottom && left < cx05 && -cx05 < right)) {
        out->visible = 0;
        return 0;
    }

    /* Clamp to the screen (retail decomp 123720-123800). Bounds are +/-centreY for
     * the vertical pair and +/-centreX for the horizontal pair, with -1 on the max
     * side. Reproduced with the retail comparison operators, not a plain min/max. */
    if (top    < -view->centreY) top    = -view->centreY;
    if (view->centreY  <= bottom) bottom = view->centreY  - 1.0f;
    if (left   < -view->centreX) left   = -view->centreX;
    if (view->centreX  <= right) right  = view->centreX  - 1.0f;

    /* Degenerate after clamp (retail: if (local_840 < local_84c), decomp 123806). */
    if (!(top < bottom)) {
        out->top = top; out->bottom = bottom;
        out->left = left; out->right = right;
        out->visible = 0;
        return 0;
    }

    out->top = top; out->bottom = bottom;
    out->left = left; out->right = right;
    /* Quad (6 verts) when the half-size reaches 2, else a 3-vert triangle
     * (retail decomp 119357 / 119440). */
    out->vertexCount = (half >= 2.0f) ? 6 : 3;
    out->visible = 1;
    return 1;
}

int Ren_ParticleDrawView(const Ren_ParticlePool *pool, const Ren_View *view,
                         Ren_ParticleRasterFn raster, void *user)
{
    int idx;
    int drawn = 0;

    if (pool == NULL || view == NULL)
        return REN_PARTICLE_ERR_ARG;

    for (idx = pool->activeHead; idx >= 0; idx = (int)p_link(pool, idx)) {
        const uint8_t *rec = pool->records[idx];
        Ren_ParticleDraw d;
        float pos[3];

        pos[0] = p_bits_float(p_rd32(rec + REN_PARTICLE_O_POS_X));
        pos[1] = p_bits_float(p_rd32(rec + REN_PARTICLE_O_POS_Y));
        pos[2] = p_bits_float(p_rd32(rec + REN_PARTICLE_O_POS_Z));

        if (Ren_ParticleProject(view, pos, rec[REN_PARTICLE_O_EFFECT], &d) == 1) {
            d.index  = idx;
            d.sprite = (int)(int32_t)p_rd32(rec + REN_PARTICLE_O_SPRITE);
            if (raster != NULL)
                raster(user, &d);
            drawn++;
        }
    }
    return drawn;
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
