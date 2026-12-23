/*
 * prims_motion.h — host seam of the MOTION/WORLD prim family (prims_motion.c).
 *
 * Provenance: spec-derived, GPL v2 posture; retail bodies are cited by address in
 * prims_motion.c and are specification only.
 *
 * Prims that only touch 444-byte entity records work directly on the VM pool. The
 * rest (actor allocation, actor grid, polyobj geometry, SEQ registry, map key/values,
 * particle pool) go through the callbacks below; src/engine/world/world_effects.c is
 * the engine's implementation. Every callback may be NULL: the prim then keeps its
 * retail stack effect (pushes -1 where retail pushes a failure) and does nothing else.
 */
#ifndef TNP_PCODE_PRIMS_MOTION_H
#define TNP_PCODE_PRIMS_MOTION_H

#include <stdint.h>

#include "vm.h"

/* seqState modes */
enum {
    PCODE_SEQ_FORCE = 0,   /* forceAnim    -> SEQ_SetState             */
    PCODE_SEQ_MATCH = 1    /* setAnimMatch -> SEQ_SetStateAtEquivFrame                 */
};

/* One particle request, exactly the arguments of the retail router FUN_00478e40. */
typedef struct PcodeParticleRequest {
    int   type;            /* effect id (wire type0)                                  */
    int   sub;             /* sprite / count byte (wire type1)                        */
    float pos[3];
    float f;
    float vec[3];          /* {yaw,0,0} for particle, 0 for particleXYZ              */
} PcodeParticleRequest;

typedef struct PcodeMotionProvider {
    /* dupspawn: Actor_Create at the source's origin and angles. New slot or < 0. */
    int  (*createLike)(void *user, int sourceIndex);
    /* dupspawn: Actor_GridUnlink (link 0) / Actor_GridLink (link 1). */
    void (*gridLink)(void *user, int entityIndex, int link);
    /* linkPoly: re-transform the actor's polyobj to its origin/angles and relink it. */
    void (*linkPoly)(void *user, int entityIndex);
    /* polyChangeAllTextures: +0x1b8 has just been written with `textureStringId`. */
    void (*polyTexture)(void *user, int entityIndex, int textureStringId);
    /* forceAnim / setAnimMatch (PCODE_SEQ_*). */
    void (*seqState)(void *user, int entityIndex, int state, int mode);
    /* keyValueActor: the live actor whose `name` key equals the value of `key` on
     * world actor `kvIndex`. Returns its slot; -1 = the key is absent (silent in
     * retail); -2 = the key exists but names nobody (retail prints a warning). */
    int  (*actorByKey)(void *user, int kvIndex, const char *key);
    /* getAnimDuration: seconds until the actor's current sequence ends. */
    float (*animRemaining)(void *user, int entityIndex);
    /* keyValueTexture: handle of the texture named by `key` on world actor `kvIndex`,
     * -1 when the key or the texture is absent. */
    int  (*textureByKey)(void *user, int kvIndex, const char *key);
    /* particle / particleXYZ / particleXYZVector. */
    void (*particle)(void *user, const PcodeParticleRequest *request);
} PcodeMotionProvider;

/* Install (copied) or clear (NULL) the provider. */
void PcodePrimsMotion_SetProvider(const PcodeMotionProvider *provider, void *user);

/* Registers the family; names already registered are left alone. */
void PcodePrimsMotion_Init(void);

/*
 * 1 for a prim the shipped scripts CALL but the retail engine never registers
 * (setFaceFlags: the string does not occur in tnp.exe). Retail's prim-call path
 * (PC_Interpret, tail of case 0x7b) then prints
 * "PC_Parse: Primary (%s) unregistered!" and carries on with the next instruction:
 * no argument is popped, nothing is pushed, the script is NOT stopped. It cannot be
 * expressed as a registered no-op here, because the one call site (InitSwimming)
 * pushes one argument for a prim declared with two, so popping would underflow.
 */
int PcodePrimsMotion_IsRetailUnregistered(const char *name);

#endif /* TNP_PCODE_PRIMS_MOTION_H */
