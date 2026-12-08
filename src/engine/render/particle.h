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
 * PER-FRAME THINKER — FX_DrawParticleThinkers @ 0x48bd30 (decomp 118897, called
 *   from the demo/frame shim at decomp 112260 / 112454; exact loop attribution is
 *   ACTIVE particle list (head DAT_00691578, threaded through +0x24) and, per
 *   record, applies a movement step keyed on the effect byte (+0x28), then ages the
 *   record and frees it back to the free list when it expires:
 *     lifetime = scalar5(+0x1c) - dt;  scalar5 := lifetime;
 *     if (lifetime <= 0) { unlink from active; push onto free list; count--; }
 *   where dt is the retail frame delta DAT_006bc684 (exposed as the `dt` argument).
 *   The movement step is DETERMINISTIC for the default branch and cases 0x29/0x2a/
 *   0x30 (no RNG):
 *     default:   pos += vel*dt;  vel.z -= scalar6(+0x20)*dt;
 *     0x29/0x2a: a fixed steering step toward the record's own velocity target;
 *     0x30:      a fixed swirl step (pos.z -= dt*200).
 *   Ren_ParticleThink reproduces all of this. The movement for effect bytes
 *   0x16/0x21/0x22 is RNG-driven (FUN_004aed40) and is NOT reproduced: those records
 *   keep their position frozen for the frame but still age and free faithfully.
 *
 * THINKER ARRAY — FX_SpawnParticleThinker @ 0x48bc20 (decomp 118839). A separate
 *   64-record array (MM_Malloc(0xb00,"ptclethink") = 0xb00/0x2c = 64) of "spawner"
 *   records with a DIFFERENT layout (lifetime at +0x00, position at +0x08, velocity
 *   at +0x14, sprite +0x20, scalar +0x24, effect byte +0x28). A spawn scans the array
 *   linearly for the first slot whose lifetime <= 0 and fills it; the lifetime is a
 *   fixed constant per effect id (0xa->3.0, 0xb/0x29/0x2a->FLT_MAX, 0xc->param_5,
 *   0xe/0x23->7.0, 0x20->5.0). The spawn is fully deterministic and is ported as
 *   Ren_ParticleSpawnThinker. The array's per-frame AGING (the thinker branch of
 *   FX_DrawParticleThinkers) ages by -=dt; its effect BODIES are RNG-driven, and the
 *   thinker record is a faithful but inert spawner record. The array lives inside the
 *   port pool struct (a port detail — retail keeps it as a separate allocation).
 *
 * RENDER CONSUMER — R_DrawSprites @ 0x48ca50 (decomp 123606, called from the
 *   render frame at decomp 116442, the "sprite / beam pass" of renderer.md §6).
 *   It walks the active list and, per record, projects the world position to a
 *   CENTRED screen space, picks a size/blend class keyed on the effect byte,
 *   clamps a screen-aligned box, and rasterises a flat quad/triangle. The
 *   projection, size/blend class, half-size, reject/clamp and quad-vs-triangle
 *   decision are DETERMINISTIC and are pinned as Ren_ParticleProject (see the
 *   "draw projection" block below). The two parts that are NOT reproduced:
 *     * the colour pick FUN_0048cfc0 (RNG + the DAT_0051a9c0 palette table) and
 *       the palette->RGB lookup FUN_00482920 — RNG/palette visuals, not ported;
 *       the consumer hands the effect byte + sprite to the rasterise seam and
 *       the colour lane owns the index. No palette is invented.
 *     * the rasteriser FUN_004044c0 (the renderer-vtable polygon fill) and, when
 *       the renderer flag DAT_00692720 == 0, the software fill path
 *       FUN_0048d230 — both out of this lane. Ren_ParticleDrawView walks the
 *       list, projects each record and invokes a caller-supplied rasterise
 *       callback for the visible ones (the draw seam); the span/sprite/colour
 *       lane owns the fill. The world-space walk seam Ren_ParticleRender (which
 *       hands raw world position + sprite + effect) is retained unchanged.
 *
 * DRAW PROJECTION (pinned, R_DrawSprites @ 0x48ca50 decomp 123606-123833 +
 *   projection.md §1). The retail uses the same view basis as R_TransformPoly
 *   (R_LoadTexVec FUN_00485610: rows = right/up/forward) and the same focal
 *   (fx = width/vp_fov, fy = fx*aspect, projection.md §1.2), but a CENTRED
 *   screen space (origin = screen centre) rather than absolute pixels:
 *     d   = pos - eye                       (eye = DAT_006b8090, the view origin)
 *     rx  = dot(d, right); ry = dot(d, up); w = dot(d, forward)
 *     gate: draw only when w > 20           (decomp 119286)
 *     invw = 1/w
 *     sx  = rx*invw*fx + 0.5                (decomp 119289, centred + half-pixel)
 *     sy  = 0.5 - ry*invw*fy                (decomp 119290)
 *     size/blend class from the effect byte (Ren_ParticleRenderClass)
 *     base = 480 | 320 | (renderWidth*0.25) (DAT_006b8320*0.25 for the screen class)
 *     half = clamp((base*1.5)*invw, 0.5, 4) (decomp 123660-123690)
 *     box  = [sx-half, sx+half] x [sy-half, sy+half]
 *     reject if the box is entirely outside the centred bounds
 *            (|x| < centreX-0.5, |y| < centreY-0.5)   (decomp 123700-123720)
 *     clamp to +/-centreX, +/-centreY (max side -1)    (decomp 123720-123800)
 *     draw only when top < bottom after clamp          (decomp 123806)
 *     vertexCount = (half >= 2) ? 6 (quad) : 3 (tri)   (decomp 119357)
 *   The z-buffer value local_800[2] = invw*_DAT_0051aa84 + _DAT_0051aa80 uses two
 *   unpinned globals and is left to the rasterise lane; the seam exposes invDepth.
 *
 * WHAT IS UNPINNED / NOT REPRODUCED (the honest gap — no invented visuals):
 *   - The dispatcher has 49 case labels / 43 groups (decomp 117121-118273) with 140
 *     LCG (FUN_004aed40) call sites. Thirteen labels are RNG-free: case 0 plus the
 *     twelve non-zero labels below. The other 36 non-zero labels are RNG-driven
 *     (jitter positions/velocities and pick sprite indices with the MSVC LCG mixed
 *     with magic float constants, feeding the x87 24-bit/chop FPU mode of
 *     renderer.md §13.8) and are reported CASE_UNPINNED. The deterministic labels:
 *       * pool emits (FX_EmitParticle): 0 (scalar6 0), 0x1c (scalar6 0),
 *         0x1d (scalar6 0.3f = 0x3e99999a) — reproduced by Ren_ParticleSpawn.
 *       * thinker spawns (FX_SpawnParticleThinker): 0xa,0xb,0xc,0xe,0x20,0x23,0x29,
 *         0x2a — reproduced by Ren_ParticleSpawnThinker (inert: aging is RNG-driven).
 *       * sprite draws (FX_DrawEffectSprite @ 0x48b820): 0x12, 0x1f — the dispatcher
 *         body is RNG-free but the callee (a SEQ-model grid emitter) uses RNG internally
 *         directly (not a pool record), so these stay CASE_UNPINNED.
 *   - The RNG movement cases (0x16/0x21/0x22) of the particle thinker are not
 *     reproduced; aging is a plain -=dt and IS reproduced (see above).
 *   - The particle DRAW colour (FUN_0048cfc0 RNG palette pick + FUN_00482920
 *     palette->RGB) and the rasteriser (FUN_004044c0 vtable fill, or the software
 *     beam drawer FUN_0048d230 when DAT_00692720 == 0) are out of this lane; the
 *     deterministic projection / size / blend / reject / clamp / vertex-count are
 *     pinned (Ren_ParticleProject) and the walk + rasterise seam is provided.
 *   - The default-case scalar6 scale is the runtime global _DAT_006e974c, whose
 *     value is not pinned. It is exposed as Ren_ParticlePool.emitScale (caller-set);
 *     the reproduced case-0 / 0x1c paths pass scalar6 == 0, so the scale never affects
 *     them; 0x1d passes 0.3f and so is subject to the disclosed emitScale.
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

/* Shared render-lane types (Ren_View / Ren_Vec3) for the pinned draw projection.
 * r3d.h pulls only <stdint.h>, so this adds no PAL / libc to the FX test link. */
#include "r3d.h"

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

/* ---- Pinned thinker-array geometry (FX_SpawnParticleThinker @ 0x48bc20) -----
 * A separate 64-record "ptclethink" array (0xb00 / 0x2c = 64). Same 0x2c stride as
 * the particle pool but a DIFFERENT field layout (lifetime first). The port keeps it
 * inside Ren_ParticlePool (a disclosed port detail; retail allocates it separately). */
#define REN_PARTICLE_THINKER_RECORDS 64
#define REN_PARTICLE_THINKER_BYTES   0xb00u   /* 64 * 0x2c */

/* Thinker-record field offsets (byte offsets from the thinker-record base). */
#define REN_PARTICLE_T_LIFETIME 0x00u   /* float: <= 0 means the slot is free      */
#define REN_PARTICLE_T_POS_X   0x08u
#define REN_PARTICLE_T_POS_Y   0x0cu
#define REN_PARTICLE_T_POS_Z   0x10u
#define REN_PARTICLE_T_VEL_X   0x14u
#define REN_PARTICLE_T_VEL_Y   0x18u
#define REN_PARTICLE_T_VEL_Z   0x1cu
#define REN_PARTICLE_T_SPRITE  0x20u   /* param_4 (sprite byte)                     */
#define REN_PARTICLE_T_SCALAR  0x24u   /* param_5 (the wire angle float)            */
#define REN_PARTICLE_T_EFFECT  0x28u   /* effect id byte                            */

/* Dispatcher-case kinds (FX_DispatchEffect @ 0x4878f0). */
typedef enum ren_particle_case_kind {
    REN_PARTICLE_KIND_UNPINNED = 0,   /* RNG-driven, not reproduced                 */
    REN_PARTICLE_KIND_EMIT     = 1,   /* deterministic FX_EmitParticle emit         */
    REN_PARTICLE_KIND_THINKER  = 2    /* deterministic FX_SpawnParticleThinker spawn */
} ren_particle_case_kind;

/* Render-consumer size classes (R_DrawSprites @ 0x48ca50, effect-byte keyed).
 * The absolute pixel size for CLASS_SCREEN depends on the screen width (out of this
 * lane); the class + blend flag are the screen-independent, pinned part. */
typedef enum ren_particle_render_size {
    REN_PARTICLE_SIZE_SCREEN = 0,   /* DAT_006b8320 * 0.25 (screen-relative)        */
    REN_PARTICLE_SIZE_320    = 1,   /* fixed 320                                     */
    REN_PARTICLE_SIZE_480    = 2    /* fixed 480                                     */
} ren_particle_render_size;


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
    /* The 64-record "ptclethink" spawner array (FX_SpawnParticleThinker). Retail
     * keeps it as a separate MM_Malloc block; the port folds it into the pool struct
     * so one caller-owned buffer owns the whole particle system. */
    uint8_t thinkers[REN_PARTICLE_THINKER_RECORDS][REN_PARTICLE_RECORD_BYTES];
} Ren_ParticlePool;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(REN_PARTICLE_POOL_RECORDS * REN_PARTICLE_RECORD_BYTES == REN_PARTICLE_POOL_BYTES,
               "2048 records x 0x2c must equal the retail 0x16000 particle block");
_Static_assert(REN_PARTICLE_THINKER_RECORDS * REN_PARTICLE_RECORD_BYTES == REN_PARTICLE_THINKER_BYTES,
               "64 thinker records x 0x2c must equal the retail 0xb00 ptclethink block");
#endif

/*
 * Initialise the pool: zero every record AND every thinker-array slot, thread the
 * free list through +0x24 (record k -> k+1, last -> -1), set activeHead = -1,
 * activeCount = 0, and set emitScale to 1.0 (disclosed default — see the file
 * header; the case-0 path is scale-independent). NULL is a no-op. Reproduces
 * FX_InitParticleThinkers.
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

/* 1 when the dispatcher case for `effectId` is deterministic AND reproduced by this
 * module (a pool emit or a thinker spawn), else 0 (RNG-driven, not reproduced).
 * Out-of-range ids return 0. The reproduced set is {0,0x1c,0x1d} (emits) and
 * {0xa,0xb,0xc,0xe,0x20,0x23,0x29,0x2a} (thinker spawns). */
int Ren_ParticleCaseIsPinned(int effectId);

/* The reproduction target for `effectId`: REN_PARTICLE_KIND_EMIT,
 * REN_PARTICLE_KIND_THINKER, or REN_PARTICLE_KIND_UNPINNED (RNG-driven or the
 * sprite-draw cases 0x12/0x1f, whose callee is RNG-driven). Out-of-range -> UNPINNED. */
int Ren_ParticleCaseKind(int effectId);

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
 * For a deterministic case it reproduces the dispatcher exactly:
 *   emit cases 0 / 0x1c / 0x1d -> FX_EmitParticle(type0, pos, extra, type1, f, s)
 *     with s = 0 (0, 0x1c) or 0.3f (0x1d);
 *   thinker cases 0xa,0xb,0xc,0xe,0x20,0x23,0x29,0x2a -> FX_SpawnParticleThinker
 *     (a 64-slot spawner record, see Ren_ParticleSpawnThinker).
 * For every RNG case (and the sprite-draw cases 0x12/0x1f) it emits NOTHING and
 * returns REN_PARTICLE_CASE_UNPINNED (the RNG visuals are not ported — see the file
 * header). `extra` may be NULL (treated as zero velocity). Returns
 * REN_PARTICLE_SPAWNED (1), REN_PARTICLE_CASE_UNPINNED (0), or a negative error code.
 */
int Ren_ParticleSpawn(Ren_ParticlePool *pool, int type0, int type1,
                      const float pos[3], float f, int extraKind,
                      const float extra[3]);

/* ---- Pinned thinker-array spawn (FX_SpawnParticleThinker @ 0x48bc20) -------- */
/*
 * Scan the 64-slot thinker array for the first slot whose lifetime <= 0 and fill it:
 * effect byte = effectId, position = pos, velocity = vel (only when vel != NULL —
 * retail leaves the slot's stale velocity otherwise), sprite = sprite, scalar =
 * scalar, and lifetime = the fixed constant for effectId (0xa->3.0, 0xb/0x29/0x2a->
 * FLT_MAX, 0xc->scalar, 0xe/0x23->7.0, 0x20->5.0; any other id fills the fields but
 * leaves lifetime unchanged, exactly as retail's default branch). Returns the slot
 * index (>= 0), REN_PARTICLE_ERR_ARG on NULL pool/pos, or REN_PARTICLE_ERR_EXHAUSTED
 * when all 64 slots are live (retail prints "Too many thinkers!").
 */
int Ren_ParticleSpawnThinker(Ren_ParticlePool *pool, int effectId,
                             const float pos[3], const float vel[3],
                             int sprite, float scalar);

/* ---- Per-frame particle thinker (FX_DrawParticleThinkers @ 0x48bd30) -------- */
/*
 * Walk the active list once: apply the deterministic movement step for the record's
 * effect byte (default linear + gravity, 0x29/0x2a steering, 0x30 swirl), then age
 * scalar5 by dt and free the record back to the free list when it reaches <= 0. For
 * the RNG movement cases (0x16/0x21/0x22) the position is left frozen (disclosed)
 * but the record still ages and frees. `dt` is the retail frame delta DAT_006bc684.
 * Returns the number of records freed, or REN_PARTICLE_ERR_ARG on NULL pool.
 */
int Ren_ParticleThink(Ren_ParticlePool *pool, float dt);

/* ---- Render consumer seam (R_DrawSprites @ 0x48ca50) --------------------- */
/*
 * A draw callback handed one active particle: its record index, world position,
 * sprite byte and effect byte. The render lane owns the view projection and the
 * sprite/quad rasterisation (both out of this lane); this seam only walks the pool.
 */
typedef void (*Ren_ParticleDrawFn)(void *user, int idx,
                                   const float pos[3], int sprite, int effect);

/*
 * Walk the active list and invoke `draw` for every active record (in list order,
 * matching the retail consumer's traversal). `draw` may be NULL, in which case the
 * walk is a pure count (the no-op seam). Returns the number of records visited, or
 * REN_PARTICLE_ERR_ARG on NULL pool.
 */
int Ren_ParticleRender(const Ren_ParticlePool *pool, Ren_ParticleDrawFn draw, void *user);

/*
 * The screen-independent part of the consumer's per-record classification: the blend
 * flag (0x80 additive vs 0xff opaque) and the size class, keyed on the effect byte
 * (R_DrawSprites @ 0x48ca50, decomp 123610-123640). Writes *blend and returns the
 * size class. The absolute pixel size for REN_PARTICLE_SIZE_SCREEN is the screen
 * width * 0.25 (out of this lane).
 */
int Ren_ParticleRenderClass(int effectId, int *blend);

/* ---- Pinned draw projection (R_DrawSprites @ 0x48ca50, decomp 123606-123833) --
 *
 * The deterministic, colour-independent half of the retail draw consumer. Given a
 * caller-supplied view (camera basis + screen metrics) and one record's world
 * position + effect byte, it reproduces the retail projection, size/blend class,
 * half-size, off-screen reject and screen clamp, and the quad-vs-triangle vertex
 * count. It does NOT pick a colour (the retail FUN_0048cfc0 RNG palette pick and the
 * FUN_00482920 palette->RGB lookup are out of this lane — see the file header) and
 * it does NOT rasterise. The retail eye DAT_006b8090 is taken as view->origin and the
 * retail view matrix DAT_0051a360..388 as view->right/up/forward (structurally
 * identical, projection.md §1.1); the retail render width DAT_006b8320 is view->width.
 *
 * The screen space is CENTRED at the screen origin (x in [-centreX, centreX], y in
 * [-centreY, centreY]) with a +0.5 half-pixel offset, exactly as the retail consumer
 * (NOT the absolute-pixel space R_TransformPoly uses).
 */
#define REN_PARTICLE_DRAW_MIN_DEPTH 20.0f   /* retail: draw only when w > 20 */
#define REN_PARTICLE_HALF_MIN       0.5f    /* retail half-size clamp floor  */
#define REN_PARTICLE_HALF_MAX       4.0f    /* retail half-size clamp ceiling */

typedef struct Ren_ParticleDraw {
    int   visible;     /* 1 = passes depth gate + reject + non-degenerate clamp */
    int   index;       /* pool record index (set by Ren_ParticleDrawView)        */
    int   sprite;      /* record sprite byte (set by Ren_ParticleDrawView)       */
    int   effect;      /* effect byte (low byte of the effect id)                */
    int   sizeClass;   /* REN_PARTICLE_SIZE_*                                    */
    int   blend;       /* 0x80 additive / 0xff opaque (Ren_ParticleRenderClass)  */
    int   vertexCount; /* 6 (screen quad) when half >= 2, else 3 (triangle)      */
    float cx, cy;      /* projected screen centre (centred coords)               */
    float depth;       /* view depth w (the perspective divisor)                 */
    float invDepth;    /* 1/w (the rasterise lane derives its z from this)       */
    float half;        /* clamped half-size in [0.5, 4]                          */
    float top, bottom, left, right;  /* clamped screen box (centred coords)      */
} Ren_ParticleDraw;

/*
 * Project one particle to the deterministic screen box. Returns 1 when the record
 * is visible (out->visible == 1, box valid), 0 when culled (out is still filled with
 * the computed cx/cy/depth/half/sizeClass/blend for diagnostics, visible == 0), or
 * REN_PARTICLE_ERR_ARG on a NULL view / pos / out. `effect` is the record effect
 * byte. The view basis and screen metrics come entirely from `view`; nothing here
 * reads a global.
 */
int Ren_ParticleProject(const Ren_View *view, const float pos[3], int effect,
                        Ren_ParticleDraw *out);

/*
 * The rasterise seam: receives one projected, visible particle. The render/span/
 * colour lane owns the fill (FUN_004044c0) and the colour index (FUN_0048cfc0 +
 * palette, both unpinned) — it maps d->effect / d->sprite / d->blend to a colour and
 * fills the box. This lane never invents a palette or RNG visual.
 */
typedef void (*Ren_ParticleRasterFn)(void *user, const Ren_ParticleDraw *d);

/*
 * Walk the active list in retail traversal order, project each record through `view`,
 * and invoke `raster` for every visible one (in list order — the retail consumer does
 * NOT depth-sort, it draws in active-list order). `raster` may be NULL (pure count).
 * Returns the number of visible records handed to `raster` (>= 0), or
 * REN_PARTICLE_ERR_ARG on a NULL pool / view. The callback count is bounded by the
 * active count, so a fixed-size sink cannot overflow.
 */
int Ren_ParticleDrawView(const Ren_ParticlePool *pool, const Ren_View *view,
                         Ren_ParticleRasterFn raster, void *user);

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

/* ---- Thinker-array accessors (idx outside 0..63 -> 0 / zeros) --------------- */
int   Ren_ParticleThinkerActiveCount(const Ren_ParticlePool *pool); /* lifetime > 0 */
float Ren_ParticleGetThinkerLifetime(const Ren_ParticlePool *pool, int idx);
int   Ren_ParticleGetThinkerEffect(const Ren_ParticlePool *pool, int idx);
int   Ren_ParticleGetThinkerSprite(const Ren_ParticlePool *pool, int idx);
void  Ren_ParticleGetThinkerPos  (const Ren_ParticlePool *pool, int idx, float out[3]);
void  Ren_ParticleGetThinkerVel  (const Ren_ParticlePool *pool, int idx, float out[3]);
float Ren_ParticleGetThinkerScalar(const Ren_ParticlePool *pool, int idx);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_PARTICLE_H */
