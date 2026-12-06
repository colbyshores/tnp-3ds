/*
 * particle.h — the bounded particle pool + the pinned emit primitive + the §7
 * PARTICLE request->spawn entry. Render lane (Ren_*).
 *
 * WHAT IS PINNED (backed by the cited decomp addresses, read-only snapshot
 * ~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c):
 *
 *   POOL GEOMETRY — FX_InitParticleThinkers @ 0x487450 (decomp 116828):
 *     MM_Malloc(0x16000, "particle") = 2048 records of stride 0x2c
 *     (0x16000 / 0x2c = 0x800). The pool is zeroed, then a free list is threaded
 *     through each record's +0x24 slot (record k links to record k+1; the last
 *     record's link is 0 from the zeroing). A separate 64-record "ptclethink"
 *     array (MM_Malloc(0xb00,"ptclethink") = 0xb00/0x2c = 64) holds the per-frame
 *     thinkers; that array and its think step are NOT modelled here (see UNPINNED).
 *   RECORD LAYOUT — FX_EmitParticle @ 0x48bb00 (decomp 118719) writes, per record:
 *     +0x00,+0x04,+0x08  position xyz (float)
 *     +0x0c,+0x10,+0x14  velocity xyz (float)
 *     +0x18              sprite / effect payload (param_4, the wire "extra" block)
 *     +0x1c              scalar (param_5)
 *     +0x20              scalar (param_6)
 *     +0x24              list link (retail stores a pointer; the port stores the
 *                        next record INDEX — see the representation note below)
 *     +0x28 (byte)       effect id (low byte of the effect id)
 *   EMIT PRIMITIVE — FX_EmitParticle pops the free list, pushes the record onto
 *     the active list (both threaded through +0x24), bumps the active count, and
 *     fills the fields above with a 3-way switch on the effect id:
 *       {0x21,0x29,0x2a}: +0x20 = scalar6 raw
 *       0x22:             +0x20 = scalar6 raw, velocity := position (copy)
 *       default:          +0x20 = scalar6 * scale   (scale = runtime global, see below)
 *   CLASSIFIER — FUN_00487860 @ 0x487860 (decomp 117028), the §7 reader's
 *     trailing-block selector: {0,0xf,0x11,0x31} -> 1 (three shorts),
 *     {1,2,4,6,8,9,0x2e} -> 0 (none), else -> 2 (three floats).
 *   REQUEST->DISPATCHER MAPPING — the §7 PARTICLE reader (decomp 23765-23799)
 *     calls FX_DispatchEffect @ 0x4878f0 as
 *         FX_DispatchEffect(pos, type0, type1, extra, f)
 *     i.e. param_1 = position, param_2 = type0 (the effect id, switched & 0xff),
 *     param_3 = type1 (sprite byte), param_4 = extra (velocity block),
 *     param_5 = f (the angle float). This is the mapping Ren_ParticleSpawn applies.
 *   CASE 0 IS DETERMINISTIC — FX_DispatchEffect case 0 (decomp 117123) is a pure
 *     pass-through with NO RNG:
 *         FX_EmitParticle(type0, pos, extra, type1, f, 0)
 *     i.e. scalar5 = the wire angle float f, scalar6 = 0. So a type0 == 0 request
 *     reproduces exactly. (The 0.75f / 0.3f constants belong to case 1, which IS
 *     RNG-driven.)
 *
 * WHAT IS UNPINNED / NOT REPRODUCED (the honest gap — no invented visuals):
 *   - The other 48 dispatcher cases (1..0x31) are RNG-driven: each calls the MSVC
 *     LCG (FUN_004aed40, seed*0x343fd+0x269ec3, (seed>>16)&0x7fff) a variable
 *     number of times and mixes the result with magic float constants to jitter
 *     positions/velocities and pick sprite indices. Reproducing them faithfully
 *     requires the whole 15973-byte dispatcher AND the x87 24-bit/chop FPU mode the
 *     jitter feeds (renderer.md §13.8) — neither is ported. Ren_ParticleSpawn
 *     therefore emits ONLY for case 0 and reports every other case as unpinned.
 *   - The per-frame thinker (aging / motion / expiry of a pool record) is not
 *     ported: a spawned record is inert data, not an animated particle.
 *   - The particle render consumer (how a pool record becomes a drawn sprite prim)
 *     is not ported (the retail sprite/beam pass FUN_0048ca50 is unmodelled). So a
 *     spawned record is NOT drawn — this module is the pinned pool + spawn seam,
 *     not a visible effect.
 *   - The default-case scalar6 scale is the runtime global _DAT_006e974c, whose
 *     value is not pinned. It is exposed as Ren_ParticlePool.emitScale (caller-set);
 *     the reproduced case-0 path passes scalar6 == 0, so the scale never affects it.
 *
 * REPRESENTATION NOTE: retail threads both lists through +0x24 with raw heap
 * pointers. The port pool is caller-owned storage that may live anywhere, so the
 * port stores the next record INDEX (int32) in the same +0x24 slot (-1 = end of
 * list). The slot's role as "the list link" is faithful; the index-vs-pointer
 * encoding is a port detail and the pool is never byte-compared to the retail block.
 *
 * LIFETIME / OWNERSHIP: like clactors.h / entity.h, the pool is caller-owned
 * storage (static / zone / heap), never a stack temporary (~90 KB). The module
 * links nothing and allocates nothing; all record access is byte-wise little-endian
 * (no alignment / strict-aliasing / host-endian exposure), matching clactors.c.
 *
 * Platform surface: <stdint.h>/<stddef.h>/<string.h> (memset/memcpy) only.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. Decompiled
 * bodies are cited by address as specification only; nothing here is copied from
 * the binary.
 */
#ifndef TNP_RENDER_PARTICLE_H
#define TNP_RENDER_PARTICLE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Pinned pool geometry (FX_InitParticleThinkers @ 0x487450) ------------ */
#define REN_PARTICLE_RECORD_BYTES 0x2cu
#define REN_PARTICLE_POOL_RECORDS 2048
#define REN_PARTICLE_POOL_BYTES   0x16000u   /* 2048 * 0x2c */

/* Pinned record field offsets (byte offsets from the record base). */
#define REN_PARTICLE_O_POS_X   0x00u
#define REN_PARTICLE_O_POS_Y   0x04u
#define REN_PARTICLE_O_POS_Z   0x08u
#define REN_PARTICLE_O_VEL_X   0x0cu
#define REN_PARTICLE_O_VEL_Y   0x10u
#define REN_PARTICLE_O_VEL_Z   0x14u
#define REN_PARTICLE_O_SPRITE  0x18u   /* param_4 (wire "extra" payload) */
#define REN_PARTICLE_O_SCALAR5 0x1cu   /* param_5 */
#define REN_PARTICLE_O_SCALAR6 0x20u   /* param_6 */
#define REN_PARTICLE_O_LINK    0x24u   /* list link (port: next index, int32) */
#define REN_PARTICLE_O_EFFECT  0x28u   /* effect id byte */

/* The §7 dispatcher switches on the low byte of the effect id over 0..0x31. */
#define REN_PARTICLE_CASE_MAX  0x31

/* Result codes. */
typedef enum ren_particle_result {
    REN_PARTICLE_OK            =  0,
    REN_PARTICLE_SPAWNED       =  1,   /* a record was emitted into the pool   */
    REN_PARTICLE_CASE_UNPINNED =  0,   /* valid case, RNG visuals not ported   */
    REN_PARTICLE_ERR_ARG       = -1,   /* NULL pool / NULL position            */
    REN_PARTICLE_ERR_EXHAUSTED = -2    /* free list empty AND active list empty */
} ren_particle_result;

/*
 * The pool. Caller-owned (~90 KB). freeHead / activeHead are record indices
 * (-1 = empty); activeCount mirrors the retail DAT_0069156c counter. emitScale is
 * the disclosed stand-in for the unpinned _DAT_006e974c default-case multiplier.
 */
typedef struct Ren_ParticlePool {
    int32_t freeHead;
    int32_t activeHead;
    int32_t activeCount;
    float   emitScale;
    uint8_t records[REN_PARTICLE_POOL_RECORDS][REN_PARTICLE_RECORD_BYTES];
} Ren_ParticlePool;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(REN_PARTICLE_POOL_RECORDS * REN_PARTICLE_RECORD_BYTES == REN_PARTICLE_POOL_BYTES,
               "2048 records x 0x2c must equal the retail 0x16000 particle block");
#endif

/*
 * Initialise the pool: zero every record, thread the free list through +0x24
 * (record k -> k+1, last -> -1), set activeHead = -1, activeCount = 0, and set
 * emitScale to 1.0 (disclosed default — see the file header; the case-0 path is
 * scale-independent). NULL is a no-op. Reproduces FX_InitParticleThinkers.
 */
void Ren_ParticleInit(Ren_ParticlePool *pool);

/* Set the default-case scalar6 scale (the unpinned _DAT_006e974c stand-in). */
void Ren_ParticleSetEmitScale(Ren_ParticlePool *pool, float scale);

/* ---- Pinned emit primitive (FX_EmitParticle @ 0x48bb00) -------------------- */
/*
 * Pop the free list and fill one record. `vel` may be NULL (velocity zeroed, as
 * retail does when its param_3 is NULL). On an empty free list retail reuses the
 * active head without growing the count; the port reproduces that, and only
 * returns REN_PARTICLE_ERR_EXHAUSTED when BOTH lists are empty (retail would
 * dereference a NULL active head — the port guards it). Returns the record index
 * (>= 0) on success or a negative result code.
 */
int Ren_ParticleEmit(Ren_ParticlePool *pool, int effectId,
                     const float pos[3], const float vel[3],
                     int sprite, float scalar5, float scalar6);

/* ---- Classifier (FUN_00487860 @ 0x487860) --------------------------------- */
/*
 * The §7 trailing-block selector on the effect id's low byte:
 *   {0,0xf,0x11,0x31} -> 1 (three shorts)
 *   {1,2,4,6,8,9,0x2e} -> 0 (none)
 *   else               -> 2 (three floats)
 */
int Ren_ParticleClassify(int effectId);

/* 1 when the dispatcher case for `effectId` is deterministic (only case 0),
 * else 0 (RNG-driven, not reproduced). Out-of-range ids return 0. */
int Ren_ParticleCaseIsPinned(int effectId);

/* 1 when (effectId & 0xff) is within the dispatcher's 0..0x31 case range. */
int Ren_ParticleCaseInRange(int effectId);

/* ---- §7 request->spawn entry (the HUD / NetEffects seam) ------------------ */
/*
 * Map one decoded PARTICLE request to the dispatcher and spawn it. This is the
 * entry the HUD / NetEffects provider calls with the NetParticleEvent fields
 * (type0, type1, pos, f, extra, extraKind) — plain arguments, so the render lane
 * does not depend on the net lane. The mapping is the pinned §7 reader mapping
 * (pos->param_1, type0->param_2, type1->param_3, extra->param_4, f->param_5).
 *
 * For case 0 (deterministic) it emits one particle exactly as FX_DispatchEffect
 * case 0 does: FX_EmitParticle(0, pos, extra, type1, f, 0). For every
 * other case it emits NOTHING and returns REN_PARTICLE_CASE_UNPINNED (the RNG
 * visuals are not ported — see the file header). `extra` may be NULL (treated as
 * zero velocity). Returns REN_PARTICLE_SPAWNED (1), REN_PARTICLE_CASE_UNPINNED (0),
 * or a negative error code.
 */
int Ren_ParticleSpawn(Ren_ParticlePool *pool, int type0, int type1,
                      const float pos[3], float f, int extraKind,
                      const float extra[3]);

/* ---- State accessors (for tests and a future thinker / render lane) -------- */
int   Ren_ParticleActiveCount(const Ren_ParticlePool *pool);
int   Ren_ParticleFreeCount  (const Ren_ParticlePool *pool); /* records - active */
int   Ren_ParticleActiveHead (const Ren_ParticlePool *pool); /* -1 if empty      */
int   Ren_ParticleActiveNext (const Ren_ParticlePool *pool, int idx); /* walk    */

/* Record field readers (idx outside 0..2047 -> 0 / zeros). */
int   Ren_ParticleGetEffect(const Ren_ParticlePool *pool, int idx);
int   Ren_ParticleGetSprite(const Ren_ParticlePool *pool, int idx);
void  Ren_ParticleGetPos  (const Ren_ParticlePool *pool, int idx, float out[3]);
void  Ren_ParticleGetVel  (const Ren_ParticlePool *pool, int idx, float out[3]);
float Ren_ParticleGetScalar5(const Ren_ParticlePool *pool, int idx);
float Ren_ParticleGetScalar6(const Ren_ParticlePool *pool, int idx);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_PARTICLE_H */
