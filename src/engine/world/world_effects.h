/*
 * world_effects.h — engine side of the MOTION/WORLD prims: actor grid, animation
 * state, subactors, movable polyobjs (doors, lifts, switches) and script particles.
 *
 * Provenance: spec-derived, GPL v2 posture. Retail addresses are cited per function in
 * world_effects.c; the binary is specification only.
 *
 * WHAT MOVES. Retail gives every polyobj a private actor-local copy of its brush and
 * rebuilds the world-space vertices from the owning actor's origin/angles. This module
 * does the same IN PLACE on the loaded Map: it re-points the polyobj faces at private
 * vertex/plane/texture-system records, so everything that reads MapFace (collision,
 * projection) sees the moved brush without knowing about it, and it re-files the
 * polyobj in World.grids->polyobjs.
 *
 * CALL ORDER (coordinator)
 *   WorldEffects_Install    after the map is loaded, BEFORE any spawn service runs (they
 *                           call setAnim, linkPoly, particle, ...)
 *   WorldEffects_InitPolyobj  per polyobj actor, where retail calls
 *                           InitializeServerPolyobjData: after its services, only if it
 *                           survived them and the actor filter
 *   WorldEffects_OnSpawn    from the pool's spawn observer
 *   WorldEffects_Tick       once per frame, right after World_Tick, same dt
 *   WorldEffects_OnDestroy  from the destroy provider, before Entity_Destroy
 *   WorldEffects_Uninstall  BEFORE Map_Free: it writes the original pointers back
 */
#ifndef TNP_WORLD_EFFECTS_H
#define TNP_WORLD_EFFECTS_H

#include <stdint.h>

struct World;
struct Map;
struct EntityPool;
struct Ren_ParticlePool;

typedef struct WorldEffectsStats {
    uint32_t polyobjs;            /* brushes given private geometry                  */
    uint32_t polyLinks;           /* brush re-transforms                             */
    uint32_t polyRetired;         /* brushes whose actor is gone (now non-solid)     */
    uint32_t textureSwaps;
    uint32_t textureMissing;      /* override names the map does not carry           */
    uint32_t animStates;          /* setAnim / forceAnim / setAnimMatch applied      */
    uint32_t particleRequests;
    uint32_t particleSpawned;
    uint32_t particleUnported;    /* effect ids whose visuals Ren_Particle* lacks    */
    uint32_t particleByType[256]; /* requests per effect id                          */
} WorldEffectsStats;

/* Any pointer may be NULL; the dependent effects are then inert. 0 = ok, -1 = out of
 * memory (nothing installed). Re-installing uninstalls first. */
int  WorldEffects_Install(struct World *world, struct Map *map,
                          struct EntityPool *pool, struct Ren_ParticlePool *particles);
void WorldEffects_Uninstall(void);

/* InitializeServerPolyobjData 0x498e00: give the actor its collider from the brush, move
 * the brush to the actor and make it solid and visible. Until this is called (or the
 * first Tick finds the live actor) a brush neither collides nor draws, exactly like a
 * retail polyobj without an owner. Returns 1, or 0 when `slot` is no live polyobj. */
int  WorldEffects_InitPolyobj(int slot);

/* A new actor is in the actor grid at once (0x401370). */
void WorldEffects_OnSpawn(int slot);

/* After an actor's members were copied over a slot: its flag 0x4000 says whether it is to be in
 * the grid, and it is, if its place and flags allow it (0x473b00, 0x474b10). */
void WorldEffects_Relink(int slot);

/* Subactor follow and actor-grid upkeep. Polyobj motion and texture overrides are done by
 * World_Tick, between the scripts and the actors; here only when it did not run before this.
 * dt <= 0 moves nothing but still syncs geometry with the actors. */
void WorldEffects_Tick(float dt);
/* The same for a machine that is told where the actors are (engine_net_client.c): only these slots have been written since
 * the last call. `all`: which brushes there are, or whose they are, has changed as well; then every slot. */
void WorldEffects_Follow(const uint16_t *slot, int count, int all);

/* SEQ_AdvanceAnimation 0x475c70 for one actor, with the caller's gates included (live,
 * not a polyobj, +0x130 < 5). `now` is the clock the deadlines were written with, i.e.
 * World_Time(). Call it after that actor's messages have been pumped. Returns the
 * number of frames entered. */
int  WorldEffects_AdvanceAnimation(int slot, float now);

/* The parts of Actor_Destroy 0x402660 the entity lane leaves out: destroy the actor's
 * subactors, leave its parent's chain, make its polyobj non-solid and undrawn. */
void WorldEffects_OnDestroy(int slot);

/* Splice the visible polyobj faces into a World_CollectFaces result (near-to-far BSP
 * order), each brush at the BSP leaf holding its centre. `count` faces are valid on
 * entry; returns the new count, never above `max`. `faces` is WorldFace[] (render/world/
 * world.h); it is void here because that header and world/world.h both define a
 * `World_Stats` and cannot be included together. */
int  WorldEffects_MergePolyFaces(const struct Map *map, const float eye[3],
                                 void *faces, int count, int max);
/* Those faces alone, for a renderer that has a depth buffer: brushes with see-through faces last and in that
 * order, the others as they come. For the view of World_CullView. */
int  WorldEffects_PolyFaces(const struct Map *map, const float eye[3], void *worldFaces, int max);

/* Whoever else is to know of every particle effect the scripts start, with what Ren_ParticleSpawn gets; NULL = nobody.
 * Called while scripts run. */
typedef void (*WorldEffectsTap)(int type, int sub, const float pos[3], float f, int kind, const float vec[3]);
void WorldEffects_SetTap(WorldEffectsTap tap);

const WorldEffectsStats *WorldEffects_Stats(void);

#endif /* TNP_WORLD_EFFECTS_H */
