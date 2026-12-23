/*
 * actor_fx.h - what an actor trails behind it: smoke, flames, a beam, flying pieces.
 *
 * An actor with flag 0x40000 has an effect, a number in +0x18c with five parameters in +0x178,
 * which its renderer runs in every frame it is on the screen (0x4907a0, table 0x4efc08). Most of
 * them put a few sprites into the world that live for a moment (0x421a10, 128 at most); some
 * throw particles. Nothing of it touches the simulation.
 *
 * Of the 61 numbers the shipped scripts use 26, and those are here: 6, 8, 10, 16-25, 28, 30-34,
 * 36, 37, 51, 53, 54, 56 and 58. (The list is that of the values SCRIPTS.RPC writes to +0x18c.)
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_ACTOR_FX_H
#define TNP_ACTOR_FX_H

#include <stdint.h>

struct Ren_ParticlePool;

#define SCENE_FX_FLAG    0x00040000u
#define SCENE_FX_PUFFS   128
#define SCENE_FX_ACTORS  512

/* The actor, as the network message leaves it with the renderer. */
typedef struct Scene_FxActor {
    int      slot;
    int      effect;                      /* +0x18c */
    float    at[3], vel[3], yaw, pitch;
    float    radius, height, centre;      /* +0xdc, +0xe0, +0xe4 */
    float    hscale, vscale;
    float    p[5];                        /* +0x178 */
    int      frame, type, tint;           /* ANIMS.SEQ frame, spritetype, remap */
    uint32_t flags;
} Scene_FxActor;

/* A sprite of an effect. */
typedef struct Scene_FxPuff {
    float    at[3], vel[3], yaw, pitch, hscale, vscale;
    float    life;                        /* seconds; < 0: until its animation ends */
    float    next, clock;                 /* when the next frame is due; for `think` */
    int      frame, type, tint;
    uint32_t flags;                       /* as an actor's */
    uint8_t  think, used, done;
} Scene_FxPuff;

/* A line from a to b, solid or through the translucency table as `flags` say. */
typedef void (*Scene_FxLineFn)(void *user, const float a[3], const float b[3], int color,
                               uint32_t flags);

void Scene_FxReset(void);

/* PORT DECISION for a slow machine: 1 = the flame thrower, dearest of all because its sprites lie
 * on top of each other, goes without half of its glow and half of its smoke. */
void Scene_FxThrift(int on);

/* A frame `dt` seconds after the last one begins. 0: nothing moves, the last sprites stay. */
void Scene_FxBegin(float dt, struct Ren_ParticlePool *particles, Scene_FxLineFn line, void *user);

/* Run an actor's effect; it has one, and is on the screen. */
void Scene_FxRun(const Scene_FxActor *a);

/* Where an actor is, on the screen or not, after its effect ran: the trails start there. */
void Scene_FxSeen(int slot, const float at[3]);

/* Move the sprites on. After it they are to be drawn: those with `used` set. */
void Scene_FxStep(void);
const Scene_FxPuff *Scene_FxPuffAt(int i);
int  Scene_FxCount(void);                 /* how many there are; 0 saves looking */

#endif /* TNP_ACTOR_FX_H */
