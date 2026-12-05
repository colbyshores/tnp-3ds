/*
 * world_motion.c — the mover-motion half of the runtime tick driver: Phase 3,
 * C11. This is the ONLY world-lane translation unit that calls into the physics
 * core, so it is the only one that pulls in physics.c (and, transitively, the
 * zone/map layers Phys_BuildGrids needs). world.c keeps its link surface free of
 * `Phys_*` symbols by driving this through the World.motionFn hook (see world.h).
 *
 * WHAT IT DOES (per live mover entity, after the per-frame script step):
 *   read velocity -> gravity -> friction -> build PhysMoveBlock -> Phys_SlideMove
 *   -> write origin + velocity back, killing the velocity along the blocked
 *   normal. The field sources and the gate are documented in world.h's motion
 *   section (PD-W7..PD-W10); this file implements exactly that.
 *
 * FIELD SOURCES (PINNED, cited):
 *   origin   entity +0x68/+0x6c/+0x70  (entity.h ENTITY_O_ORIGIN_*; audit §3 row
 *            "+0x04..+0x0c origin xyz from entity +0x68/6c/70")
 *   velocity entity +0x74/+0x78/+0x7c  (entity.h ENTITY_O_VELOCITY_*; audit row
 *            31: move-block +0x10 velocity is copied FROM entity +0x74..7c, so the
 *            entity field is +0x74..7c and the block's +0x10 is the copy)
 *   delta    velocity * dt             (audit row 32 / §11.2: delta is
 *            velocity*frametime, NOT entity +0x80)
 *   radius/height entity +0xdc/+0xe0   (entity.h ENTITY_O_RADIUS/HEIGHT; audit §3
 *            "+0x34/+0x38 radius/height from entity +0xdc/+0xe0")
 *   flags0/flags1   entity +0x11c/+0x120 (audit §3 "+0x44/+0x48 entity flags")
 *   spawner  entity +0x24              (audit row 35 / §3 "+0x40 is the spawner
 *            index from entity +0x24")
 *   sweepMask faces|actors|polyobjs = 7 (audit #37: the entity move-block builder
 *            defaults the mask to 7)
 *
 * PORT DECISIONS recorded in world.h: PD-W7 (gate = live + non-zero velocity, no
 * pinned mover flag), PD-W8 (gravity folded into the persisted velocity so free
 * fall accumulates and delta.z carries the pinned g·dt²; airborne/grounded split
 * unpinned), PD-W9 (Phys_SlideMove does not touch block->velocity — physics.h
 * PD-P9 defers the write-back to a later slice — so the world lane derives the
 * post-collision velocity by removing the component along the hit normal, the
 * slide model's horizontal-contour result).
 *
 * Platform surface: <string.h> (memset) and <math.h> (fabsf) only, plus the
 * physics/zone/map entry points reached through physics.h. Licensing posture:
 * GPL v2 derivative; decompiled bodies are cited by address as specification
 * only, nothing here is copied from the binary.
 */
#include "world.h"

#include "../physics/physics.h"

#include <math.h>     /* fabsf */
#include <string.h>   /* memset */

/* Member indices (byte offset / 4) for the typed getters that take a dword index. */
#define WORLD_MEMBER_RADIUS   (ENTITY_O_RADIUS / 4u)        /* +0xdc */
#define WORLD_MEMBER_HEIGHT   (ENTITY_O_HEIGHT / 4u)        /* +0xe0 */
#define WORLD_MEMBER_SPAWNER  (ENTITY_O_SPAWNER / 4u)       /* +0x24 */
#define WORLD_MEMBER_FLAGS1   (ENTITY_O_PCSAV_FLAG / 4u)    /* +0x120 */

/*
 * The motion hook. Installed into World.motionFn by World_SetMotion and called by
 * World_Tick once per live entity after its script step. `world->motionOn`,
 * `world->map` and `world->grids` are guaranteed set when this runs (World_Tick
 * only calls a non-NULL hook, and World_SetMotion only installs it once the grids
 * exist).
 */
static void world_motion_apply(World *world, Entity *e, int slot, float dt)
{
    float          vel[3];
    float          org[3];
    PhysMoveBlock  block;
    float          n[3];
    int            blocked = 0;
    int            grounded = 0;
    float          g;

    if (!world->motionOn || world->map == NULL || world->grids == NULL) {
        return;
    }

    /* Polyobjs are geometry, not movers (audit). */
    if (Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ)) {
        return;
    }
    /* --- velocity source: entity +0x74/78/7c (PINNED, audit row 31) --------- */
    Entity_GetVelocity(e, vel);

    /* Engine intent wins over a script-written velocity at the motion boundary
     * (the player_ai routine runs before motion and may steer the actor). The
     * hook runs before the non-finite check so it can replace a script's bad
     * X/Y with finite intent; the post-hook value is still fully validated. */
    if (world->preMotion != NULL) {
        world->preMotion(world, e, slot);
        Entity_GetVelocity(e, vel);
    }
    /* Non-finite velocity is not physics: drop it rather than feed NaN/Inf into
     * the float->long casts downstream (audit). */
    if (vel[0] != vel[0] || vel[1] != vel[1] || vel[2] != vel[2] ||
        fabsf(vel[0]) > 1e30f || fabsf(vel[1]) > 1e30f || fabsf(vel[2]) > 1e30f) {
        return;
    }

    /* GATE (PD-W7): a static prop has zero velocity and is never moved. Checked on
     * the entity's CURRENT velocity, before gravity, so a prop never starts to
     * fall and a mover whose velocity a wall killed stops being driven. */
    if (!(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2] > WORLD_MOTION_MIN_SPEED_SQ)) {
        return;
    }

    /* --- origin + ground probe ---------------------------------------------
     * A mover resting exactly on a floor sweeps INTO it at t=0 when gravity is
     * folded into delta before the sweep, and the horizontal-plane slide branch
     * then zeroes the whole move. Detect a walkable floor *before* building the
     * vertical delta and suppress downward velocity/gravity for the tick. The
     * probe reaches a little below the feet plus this tick's fall distance, so a
     * mover lands a frame early rather than tunnelling. */
    Entity_GetOrigin(e, org);
    {
        PhysMoveBlock gb;
        /* A ground *contact* probe, not a landing predictor: 1/32 unit below
         * the feet. A mover further above the floor falls normally and lands
         * through the slide; once it is within the skin it is held for the tick
         * so the all-horizontal sweep cannot collapse into the floor. */
        const float probe = 0.03125f;
        memset(&gb, 0, sizeof gb);
        gb.origin[0] = org[0];
        gb.origin[1] = org[1];
        gb.origin[2] = org[2];
        gb.delta[2] = -probe;
        gb.radius = Entity_GetFloat(e, WORLD_MEMBER_RADIUS);
        gb.height = Entity_GetFloat(e, WORLD_MEMBER_HEIGHT);
        gb.flags0 = Entity_Flags(e);
        gb.selfIndex = slot;
        gb.sweepMask = PHYS_MASK_FACES | PHYS_MASK_ACTORS | PHYS_MASK_POLYOBJS;
        /* NOTE: the physics actor sweep does not yet honour block.selfIndex, so a
         * mover whose own actor brush overlaps its origin could ground against
         * itself. COMPANY's player has no actor brush at the spawn (the probe
         * reports a FACE), so this is latent; see physics-resting-contact.md N1. */
        (void) Phys_SweepActorsAndPolyobjs(world->map, world->grids, &gb);
        if (gb.traceA.hit != 0u && Phys_GroundIsWalkable(&gb.traceA) &&
            vel[2] <= 0.0f) {
            grounded = 1;
            vel[2] = 0.0f;             /* grounded: no downward drift this tick */
        }
    }

    /* --- gravity (PD-W8): velocity.z -= g*dt, so delta.z = velocity.z*dt carries
     * the pinned g·dt² (audit §8 item 1) and free fall accumulates across ticks.
     * A grounded mover keeps vz=0, so gravity is skipped for that tick. */
    if (world->motionGravity && !grounded) {
        g = world->params.lowGravity ? world->params.a_lowgravity : world->params.a_gravity;
        vel[2] -= g * dt;
    }

    /* --- friction: the Quake PM_Friction law on velocity.xy (note §8, audit
     * #100). The ground/air split is unpinned (PD-W8); the port applies it to
     * movers and lets the floor hold a grounded mover. */
    if (world->motionFriction) {
        PhysParams fp = world->params;
        fp.frametime = dt;            /* friction on the tick dt, like gravity/delta (audit) */
        Phys_ApplyFriction(vel, &fp);
    }

    /* --- build the move block from the entity (PINNED sources above) --------- */
    memset(&block, 0, sizeof block);
    block.origin[0]   = org[0];
    block.origin[1]   = org[1];
    block.origin[2]   = org[2];
    block.velocity[0] = vel[0];
    block.velocity[1] = vel[1];
    block.velocity[2] = vel[2];
    block.delta[0]    = vel[0] * dt;   /* delta = velocity*dt (audit row 32) */
    block.delta[1]    = vel[1] * dt;
    block.delta[2]    = vel[2] * dt;
    block.radius      = Entity_GetFloat(e, WORLD_MEMBER_RADIUS);
    block.height      = Entity_GetFloat(e, WORLD_MEMBER_HEIGHT);
    block.spawnerIndex = Entity_GetInt(e, WORLD_MEMBER_SPAWNER);
    block.flags0      = Entity_Flags(e);
    block.flags1      = Entity_GetRaw(e, WORLD_MEMBER_FLAGS1);
    block.selfIndex   = slot;
    block.sweepMask   = PHYS_MASK_FACES | PHYS_MASK_ACTORS | PHYS_MASK_POLYOBJS;

    /*
     * Capture the FIRST blocking normal before the slide loop runs. Phys_SlideMove
     * re-sweeps each iteration and its last (free) iteration clears traceA.hit, so
     * the hit normal is not recoverable from the block afterwards; a single sweep
     * over the same origin/delta records it. Phys_SweepActorsAndPolyobjs is the
     * same sweep the slide loop uses (all three grids, nearest hit wins).
     */
    (void) Phys_CellBoxFromBlock(&block);
    (void) Phys_SweepActorsAndPolyobjs(world->map, world->grids, &block);
    if (block.traceA.hit != 0u) {
        blocked = 1;
        n[0] = block.traceA.normal[0];
        n[1] = block.traceA.normal[1];
        n[2] = block.traceA.normal[2];
    }

    /* --- advance the mover (the iterating slide loop, physics.h §Phys_SlideMove) */
    (void) Phys_SlideMove(world->map, world->grids, &block, &world->params);

    /* --- write origin back to +0x68/6c/70 ----------------------------------- */
    Entity_SetOrigin(e, block.origin[0], block.origin[1], block.origin[2]);

    /*
     * Velocity write-back (PD-W9). On a blocked move the surface stops the
     * component of velocity along its normal — the slide model's remainder is the
     * horizontal contour, i.e. exactly the velocity with the normal component
     * removed. Only kill it when the mover is actually moving INTO the surface
     * (dot(v, n) < 0); a stray away-facing normal must not add energy.
     */
    if (blocked) {
        float vn = vel[0] * n[0] + vel[1] * n[1] + vel[2] * n[2];
        if (vn < 0.0f) {
            vel[0] -= vn * n[0];
            vel[1] -= vn * n[1];
            vel[2] -= vn * n[2];
        }
    }

    Entity_SetVelocity(e, vel[0], vel[1], vel[2]);
}

int World_SetMotion(World *world, const Map *map, const PhysParams *params)
{
    if (world == NULL || map == NULL) {
        return WORLD_ERR_ARG;
    }

    world->map = map;
    if (params != NULL) {
        world->params = *params;
    } else {
        Phys_DefaultParams(&world->params);
    }

    /* Build the collision grids once, in the map's zone, if not already built. */
    if (!world->gridsBuilt) {
        if (Phys_BuildGrids(map, &world->embeddedGrids) != PHYS_OK) {
            world->map = NULL;
            return WORLD_ERR_NOGRID;
        }
        world->grids      = &world->embeddedGrids;
        world->gridsBuilt = 1;
    }

    world->motionGravity  = 1;
    world->motionFriction = 1;
    world->motionOn       = 1;
    world->motionFn       = world_motion_apply;
    return WORLD_OK;
}

void World_SetPreMotion(World *world, WorldPreMotionFn fn)
{
    if (world != NULL)
        world->preMotion = fn;
}

void World_DisableMotion(World *world)
{
    if (world == NULL) {
        return;
    }
    world->motionFn = NULL;
    world->motionOn = 0;
}

int World_MotionEnabled(const World *world)
{
    return (world != NULL && world->motionOn && world->motionFn != NULL) ? 1 : 0;
}

void World_SetMotionGravity(World *world, int enabled)
{
    if (world != NULL) {
        world->motionGravity = enabled ? 1 : 0;
    }
}

void World_SetMotionFriction(World *world, int enabled)
{
    if (world != NULL) {
        world->motionFriction = enabled ? 1 : 0;
    }
}
