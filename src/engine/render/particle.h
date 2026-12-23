/*
 * particle.h - the particles: pool, movement, effects and picture. Render lane (Ren_*).
 *
 * All of it follows the binary; addresses are cited where the code is.
 *
 *   POOL                   0x487450: 2048 records of 0x2c bytes on an active and a free list,
 *                          and 64 emitters ("ptclethink") that throw particles for a while.
 *                          0x48bb00 puts one in; with none free it takes the newest again.
 *   MOVEMENT               0x48bd30, once per frame: a step that depends on the effect, then the
 *                          life goes down and the record is freed at 0.
 *   EFFECTS                0x4878f0: what a script's particle(type, sub, pos, vec, f) throws.
 *                          The arguments come through net message 0x26, whose length 0x487860
 *                          tells (Ren_ParticleClassify).
 *   PICTURE                0x48d230, the software renderer's: Ren_ParticleDrawAll.
 *
 * RECORD: +0x00 position, +0x0c velocity (or a place, for some effects), +0x18 colour or colour
 * ramp, +0x1c life in seconds, +0x20 fall, +0x24 link, +0x28 effect. Except for effects 0x21,
 * 0x22, 0x29 and 0x2a the fall is given as a share of a_gravity (2400).
 *
 * The D3D renderer draws them another way (0x48ca50, DAT_00692720 set); the port has none.
 *
 * PORT DECISIONS: links are indices, -1 at the end, not pointers. The random numbers are the
 * pool's own, see particle.c. The pool is the caller's storage, about 90 KB; nothing is
 * allocated here.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_RENDER_PARTICLE_H
#define TNP_RENDER_PARTICLE_H

#include <stddef.h>
#include <stdint.h>

#include "r3d.h"
#include "span.h"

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

/* a_gravity's default: the falls the effects give are shares of it */
#define REN_PARTICLE_GRAVITY 2400.0f

/* Result codes. */
typedef enum ren_particle_result {
    REN_PARTICLE_OK            =  0,
    REN_PARTICLE_SPAWNED       =  1,   /* a record was emitted into the pool   */
    REN_PARTICLE_CASE_UNPINNED =  0,   /* there is no such effect              */
    REN_PARTICLE_ERR_ARG       = -1,   /* NULL pool / NULL position            */
    REN_PARTICLE_ERR_EXHAUSTED = -2    /* free list empty AND active list empty */
} ren_particle_result;

/* freeHead / activeHead are record indices, -1 = empty; emitScale is a_gravity. */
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
    float   thinkerNext[REN_PARTICLE_THINKER_RECORDS];   /* +0x04: seconds to the next throw */
    uint32_t seed;                                       /* Ren_ParticleRand                 */
} Ren_ParticlePool;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(REN_PARTICLE_POOL_RECORDS * REN_PARTICLE_RECORD_BYTES == REN_PARTICLE_POOL_BYTES,
               "2048 records x 0x2c must equal the retail 0x16000 particle block");
_Static_assert(REN_PARTICLE_THINKER_RECORDS * REN_PARTICLE_RECORD_BYTES == REN_PARTICLE_THINKER_BYTES,
               "64 thinker records x 0x2c must equal the retail 0xb00 ptclethink block");
#endif

/* Everything empty (0x487450). */
void Ren_ParticleInit(Ren_ParticlePool *pool);

/* a_gravity, REN_PARTICLE_GRAVITY after Ren_ParticleInit. */
void Ren_ParticleSetEmitScale(Ren_ParticlePool *pool, float scale);

/* The next random number of the pool, 0..32767. */
int Ren_ParticleRand(Ren_ParticlePool *pool);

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

/* ---- the effects ------------------------------------------------------------ */
/*
 * Start an effect: the arguments of a script's particle(), as they come out of the net message.
 * `extra` may be NULL. Returns REN_PARTICLE_SPAWNED, REN_PARTICLE_CASE_UNPINNED when there is no
 * effect of that number, or a negative error code.
 */
int Ren_ParticleSpawn(Ren_ParticlePool *pool, int type0, int type1,
                      const float pos[3], float f, int extraKind,
                      const float extra[3]);

/* Some effects take a sprite apart into its pixels. This finds the picture of a frame: 1 and
 * `out`, whose pixels must stay for the call, or 0. Without it those effects do nothing. */
typedef struct Ren_ParticleImage {
    int            width, height, originX, originY;
    const uint8_t *pixels;                /* width * height palette indices, 0 = nothing */
} Ren_ParticleImage;
typedef int (*Ren_ParticleImageFn)(int frame, Ren_ParticleImage *out);
void Ren_ParticleSetImages(Ren_ParticleImageFn fn);

/* Let the emitters throw what is due. Ren_ParticleThink does it. */
void Ren_ParticleRunEmitters(Ren_ParticlePool *pool, float dt);

/*
 * Draw them all, tested against ds's Z buffer and written to it, as retail does between the solid
 * and the blended actors. `trans` is TRANSTBL.LMP; without it the blended ones are drawn solid.
 * The view fills the framebuffer from its corner. Returns how many were on the screen.
 */
int Ren_ParticleDrawAll(Ren_ParticlePool *pool, const Ren_View *view, Ren_DrawState *ds,
                        const uint8_t *trans);

/* The same in two steps, so that the filling can be done later, by another processor and in
 * parts. Ren_ParticleBoxes hands out every particle on the screen that ds->zNeed does not know
 * to be hidden, with the colour of each of its rows, which can be a random one.
 * Ren_ParticleDrawBox draws the rows ds->clipY0..clipY1 of it. */
#define REN_PARTICLE_LINES 256            /* 8 for each 200 of the frame's height */
typedef struct {
    float    near;                        /* 1/depth */
    int      x[2], y[2];                  /* past the last column and row */
    int      midX[2], midY[2];            /* only the rows of midY are drawn in full */
    int      blend;
    uint16_t z;
    float    middle[2], size;             /* for a chip: its middle; half its size, see Ren_ParticleSize */
    uint8_t  ink[REN_PARTICLE_LINES];     /* last: only y[1] - y[0] of them count */
} Ren_ParticleBox;
/* Half a particle's size in the 3D mode, in pixels of a 640 x 480 screen, at a depth. */
float Ren_ParticleSize(int effect, float depth);
int  Ren_ParticleBoxes(Ren_ParticlePool *pool, const Ren_View *view, Ren_DrawState *ds,
                       void (*fn)(void *user, const Ren_ParticleBox *box), void *user);
void Ren_ParticleDrawBox(Ren_DrawState *ds, const Ren_ParticleBox *box, const uint8_t *trans);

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
/* Move all particles on by `dt` seconds, free those whose life is over, and let the emitters
 * throw. Returns the number freed, or REN_PARTICLE_ERR_ARG. */
int Ren_ParticleThink(Ren_ParticlePool *pool, float dt);

/* ---- State accessors ------------------------------------------------------- */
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
void  Ren_ParticleSetThinkerLifetime(Ren_ParticlePool *pool, int idx, float life);
int   Ren_ParticleGetThinkerEffect(const Ren_ParticlePool *pool, int idx);
int   Ren_ParticleGetThinkerSprite(const Ren_ParticlePool *pool, int idx);
void  Ren_ParticleGetThinkerPos  (const Ren_ParticlePool *pool, int idx, float out[3]);
void  Ren_ParticleGetThinkerVel  (const Ren_ParticlePool *pool, int idx, float out[3]);
float Ren_ParticleGetThinkerScalar(const Ren_ParticlePool *pool, int idx);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_PARTICLE_H */
