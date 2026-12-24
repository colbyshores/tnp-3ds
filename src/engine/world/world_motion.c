/*
 * world_motion.c — the per-actor physics driver behind World.motionFn: what retail's
 * Actor_TickEntities (0x402b80, line 1344) does to an actor after its script ran.
 * Spec-derived (GPL v2 posture); the binary is specification only.
 *
 *   turn        0x46f1b0  pitch / roll / yaw toward their targets, with messages
 *   move        0x462920  sleep tests, riding, the mover, messages, friction
 *   friction    0x46f0b0
 *
 * The mover itself (sweeps, floors, steps) is world_collide.c. Polyobjs and subactors
 * are moved by world_effects.c: brushes before the first actor, as in 0x402b80, subactors
 * last in a frame.
 *
 * WHEN AN ACTOR MOVES (0x462920). Horizontal speed of 1 unit/s or less per axis counts as
 * none. An actor that came to rest on world floor (+0x120 0x20000) then sleeps until
 * something gives it speed; one with gravity that has not come to rest keeps falling even
 * at zero speed; anything else at zero speed is left alone. +0x80 is extra velocity for
 * this frame only.
 *
 * FRICTION runs after the move, only with +0x11c bit 1 and only on the ground (0x800).
 *
 * PORT DECISIONS
 *   PD-WM2 The gravity and friction switches of world.h are test aids and have no retail
 *          counterpart; both are on in the game.
 *   PD-WM3 Gravity and friction constants come from World.params, not from the live
 *          a_* console variables, which this lane does not see.
 *   PD-WM4 A brush that swings up and lets nobody ride (+0x120 0x20) throws whoever stands
 *          on it by a step of at least THROW_STEP; retail throws him by the frame time.
 *          Only MISSION's catapult is such a brush (Mission_CatFire 0x3bd19, no other
 *          script sets the bit). In the frame of the shot retail carries the man with the
 *          arm and pushes him by the arm as well, and that lift, in proportion to the
 *          frame time, is what takes him over the rim of the bucket and as far as the
 *          mattress. Measured on the original: at 15 and 20 frames a second he lands on
 *          it unhurt, at 30 and 45 he strikes its edge (810 and 829 health), from 50 on he
 *          trips over the rim (248 to 258 health, a tenth of his speed) and falls short.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#include "world.h"

#include "world_collide.h"
#include "world_msg.h"

#include "../physics/physics.h"

#include <math.h>
#include <string.h>

#define PI_F         3.1415927f
#define TWO_PI       6.2831855f
#define MAX_SPEED    10000.0f       /* 0x402b80: anything faster is stopped instead */
#define THROW_STEP   0.05f          /* PD-WM4 */

#define O_TURN_SPEED 0xc4u          /* pitch, roll, yaw; radians per second */
#define O_TURN_DEST  0xd0u
#define O_BEAM_KIND  0x130u         /* >= 5: a beam whose collider spans two points */

static float   getf(const Entity *e, unsigned off) { return Entity_GetFloat(e, off / 4u); }
static void    setf(Entity *e, unsigned off, float v) { Entity_SetFloat(e, off / 4u, v); }
static int32_t geti(const Entity *e, unsigned off) { return Entity_GetInt(e, off / 4u); }

static void get3(const Entity *e, unsigned off, float v[3])
{ int i; for (i = 0; i < 3; i++) v[i] = getf(e, off + 4u * (unsigned)i); }
static void clear3(Entity *e, unsigned off)
{ int i; for (i = 0; i < 3; i++) setf(e, off + 4u * (unsigned)i, 0.0f); }
static float sq3(const float v[3]) { return v[0] * v[0] + v[1] * v[1] + v[2] * v[2]; }

static float wrap_pi(float a)                                               /* 0x43fc10 */
{
    if (fabsf(a) > 94.2477822303772f)
        a = atan2f(sinf(a), cosf(a));
    while (a < -PI_F) a += TWO_PI;
    while (a >= PI_F) a -= TWO_PI;
    return a;
}

/* 0x402b80, line 1370: a beam's collider is the box between its two end points. Its far
 * end is stored in the angle members; a subactor's near end is relative to its parent. */
static void beam_collider(const World *w, Entity *e)
{
    float near[3], v[3], dx, dy;
    int   i;

    if (geti(e, O_BEAM_KIND) < 5)
        return;
    Entity_GetOrigin(e, near);
    if (Entity_HasFlag(e, WC_F_SUBACTOR)) {
        const Entity *p = Entity_ConstAt(w->pool, geti(e, ENTITY_O_SPAWNER));
        if (p == NULL)
            return;
        Entity_GetOrigin(p, near);
        Entity_GetVelocity(e, v);
        for (i = 0; i < 3; i++)
            near[i] += v[i];
    }
    dx = getf(e, ENTITY_O_PITCH) - near[0];
    dy = getf(e, ENTITY_O_ROLL) - near[1];
    setf(e, ENTITY_O_RADIUS, sqrtf(dx * dx + dy * dy));
    setf(e, ENTITY_O_HEIGHT, fabsf(getf(e, ENTITY_O_YAW) - near[2]));
}

static void arrive(World *w, Entity *e, int slot, unsigned angle, unsigned step, int msg)
{
    setf(e, angle, getf(e, O_TURN_DEST + step));
    setf(e, O_TURN_SPEED + step, 0.0f);
    if ((Entity_GetRaw(e, ENTITY_O_PCSAV_FLAG / 4u) & WC_F1_TURN_MSG) != 0u)
        (void)World_PostMessage(w, slot, msg, 0.0f, 0.0f, -1.0f, -1.0f);
}

/* 0x46f1b0: each axis turns at its own speed and stops on the target; with +0x120 bit
 * 0x10 the arrival is announced (0x39 pitch, 0x3a roll, 0x38 yaw). Axes already within
 * 0.01 of the target all arrive before any axis turns, which decides message order. */
static void turn(World *w, Entity *e, int slot, float dt)
{
    static const unsigned angle[3] = { ENTITY_O_PITCH, ENTITY_O_ROLL, ENTITY_O_YAW };
    static const int      msg[3]   = { 0x39, 0x3a, 0x38 };
    int                   i;

    for (i = 0; i < 3; i++) {
        unsigned step = 4u * (unsigned)i;
        if (fabsf(getf(e, O_TURN_SPEED + step)) > 0.001f &&
            fabsf(getf(e, O_TURN_DEST + step) - getf(e, angle[i])) < 0.01f)
            arrive(w, e, slot, angle[i], step, msg[i]);
    }
    for (i = 0; i < 3; i++) {
        unsigned step = 4u * (unsigned)i;
        float    speed = getf(e, O_TURN_SPEED + step), dest = getf(e, O_TURN_DEST + step);
        float    now = getf(e, angle[i]), dir = (now <= dest) ? 1.0f : -1.0f;

        if (!(fabsf(speed) > 0.001f))
            continue;
        now += dir * dt * speed;
        if (((now <= dest) ? 1.0f : -1.0f) == dir)
            setf(e, angle[i], now);
        else
            arrive(w, e, slot, angle[i], step, msg[i]);
    }
}

/* 0x46f0b0. The speed that is damped is the full 3-D one; only x and y are scaled. */
static void friction(Entity *e, const PhysParams *p, float dt)
{
    float v[3], speed, left;

    Entity_GetVelocity(e, v);
    speed = sqrtf(sq3(v));
    left = speed - (speed <= p->a_momentummin ? p->a_momentummin : speed) * p->a_friction * dt;
    left = (left > 0.0f) ? left / speed : 0.0f;
    Entity_SetVelocity(e, v[0] * left, v[1] * left, v[2]);
}

/* 0x402980: an actor is in the grid wherever it stands, unless barred from it. The lists
 * themselves are world_effects.c's and are rebuilt from this flag. */
static void relink(const World *w, Entity *e, int slot)
{
    float o[3];

    Entity_GetOrigin(e, o);
    if (!Entity_HasFlag(e, WC_F_NO_GRID) && Phys_CellIndex(&w->grids->faces, o[0], o[1]) >= 0) {
        Entity_OrFlags(e, ENTITY_FLAG_GRID_LINKED);
        Entity_Linked(w->pool, slot);
    }
}

/* PD-WM4: the step for the motion of an actor, which is `dt` but for one who is thrown: he
 * stood on a brush that now lets nobody ride and tips, and a script has given him speed
 * upwards. For no longer than this frame: he does not land on such a brush again. */
static float throw_step(const World *w, const Entity *e, float dt)
{
    const Entity *on = Entity_ConstAt(w->pool, geti(e, WC_O_RIDING));
    float         v[3], turned[3];

    if (dt >= THROW_STEP || on == NULL || !Entity_HasFlag(on, ENTITY_FLAG_POLYOBJ) ||
        (Entity_GetRaw(on, ENTITY_O_PCSAV_FLAG / 4u) & WC_F1_NO_RIDERS) == 0u)
        return dt;
    Entity_GetVelocity(e, v);
    get3(on, WC_O_TURN_DELTA, turned);
    return v[2] > 0.0f && (turned[0] != 0.0f || turned[1] != 0.0f) ? THROW_STEP : dt;
}

/* Riding (line 89402): the brush underfoot lends its velocity, and its turn carries the
 * rider round. It lends no vertical speed; a rising brush pushes instead. `step` is longer than
 * `dt` for one who is thrown: then he is also carried, and pushed, by the turn the brush would
 * make in the rest of it, hence twice. The push, which reckons with his radius as well, is met
 * to a few units only. */
static void ride(World *w, Entity *e, float dt, float step)
{
    const Entity *on = Entity_ConstAt(w->pool, geti(e, WC_O_RIDING));
    float         extra[3], v[3], turned[3], now[3], before[3], o[3], p[3], by[3];
    int           i;

    Entity_SetInt(e, WC_O_RIDING / 4u, -1);
    if (on == NULL)
        return;
    get3(e, WC_O_CARRY, extra);
    get3(on, WC_O_CARRY, v);
    extra[0] += v[0];
    extra[1] += v[1];
    get3(on, WC_O_TURN_DELTA, turned);
    if (sq3(turned) > 1e-7f) {
        now[0] = getf(on, ENTITY_O_PITCH);
        now[1] = getf(on, ENTITY_O_ROLL);
        now[2] = getf(on, ENTITY_O_YAW);
        for (i = 0; i < 3; i++)
            before[i] = now[i] + turned[i];
        Entity_GetOrigin(on, o);
        Entity_GetOrigin(e, p);
        WorldCollide_TurnOffset(o, before, now, p, by);
        for (i = 0; i < 3; i++)
            extra[i] += by[i] / step;
        if (step > dt) {
            for (i = 0; i < 3; i++)
                before[i] = now[i] - turned[i] * (step - dt) / dt;
            WorldCollide_TurnOffset(o, now, before, p, by);
            for (i = 0; i < 3; i++)
                extra[i] += 2.0f * by[i] / step;
        }
        setf(e, ENTITY_O_YAW, getf(e, ENTITY_O_YAW) - turned[2]);
    }
    for (i = 0; i < 3; i++)
        setf(e, WC_O_CARRY + 4u * (unsigned)i, extra[i]);
}

/* The sleep tests of 0x462920 (lines 89345-89440). 0 = nothing to do this frame. On 1,
 * `total` is the velocity to move with and *carried says it includes +0x80. */
static int wants_to_move(World *w, Entity *e, float dt, float step, float total[3], int *carried)
{
    uint32_t fl = Entity_Flags(e), fl1 = Entity_GetRaw(e, ENTITY_O_PCSAV_FLAG / 4u);
    int      resting = (fl1 & WC_F1_RESTING) != 0u, still, i;
    float    extra[3];

    Entity_GetVelocity(e, total);
    still = fabsf(total[0]) <= 1.0f && fabsf(total[1]) <= 1.0f;
    if (still) {
        total[0] = total[1] = 0.0f;
        if (resting && total[2] < 1.0f && (fl & WC_F_GHOST) == 0u) {
            Entity_SetVelocity(e, 0.0f, 0.0f, 0.0f);
            return 0;
        }
        Entity_SetVelocity(e, 0.0f, 0.0f, total[2]);
    }
    get3(e, WC_O_CARRY, extra);
    *carried = geti(e, WC_O_RIDING) >= 0 || sq3(extra) >= 0.01f;
    if (!*carried)
        return !still || fabsf(total[2]) > 1.0f || ((fl & WC_F_GRAVITY) != 0u && !resting);

    if (geti(e, WC_O_RIDING) >= 0) {
        ride(w, e, dt, step);
        get3(e, WC_O_CARRY, extra);
    }
    for (i = 0; i < 3; i++)
        total[i] += extra[i];
    still = fabsf(total[0]) <= 1.0f && fabsf(total[1]) <= 1.0f;
    if (still && ((resting && total[2] < 1.0f) ||
                  (fabsf(total[2]) <= 1.0f && ((fl & WC_F_GRAVITY) == 0u || resting)))) {
        clear3(e, WC_O_CARRY);
        return 0;
    }
    return 1;
}

/* +0x11c 0x40: no collision, no gravity, and with 0x4000000 a halving of the speed. */
static void fly_through(const World *w, Entity *e, int slot, const float total[3], int carried, float dt)
{
    float o[3], speed = sqrtf(sq3(total)), v[3];

    Entity_GetOrigin(e, o);
    Entity_SetOrigin(e, o[0] + total[0] * dt, o[1] + total[1] * dt, o[2] + total[2] * dt);
    if (speed >= 1e-6f) {
        setf(e, WC_O_SPEED, speed);
        setf(e, WC_O_HEADING, atan2f(total[1], total[0]));
    }
    relink(w, e, slot);
    if (carried)
        clear3(e, WC_O_CARRY);
    if (Entity_HasFlag(e, WC_F_PLAYER)) {
        Entity_GetVelocity(e, v);
        Entity_SetVelocity(e, v[0] * 0.5f, v[1] * 0.5f, v[2] * 0.5f);
    }
}

static void motion_step(World *world, Entity *e, int slot, float dt)
{
    static WorldMove m;             /* large; moves do not nest through the driver */
    float            v[3], total[3], step;
    int              carried = 0, i;

    if (!world->motionOn || world->map == NULL || world->grids == NULL || !(dt > 0.0f) ||
        Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ))
        return;
    beam_collider(world, e);
    if (Entity_HasFlag(e, WC_F_SUBACTOR))
        return;
    if (world->preMotion != NULL) {
        world->preMotion(world, e, slot);
        WorldCollide_ListsDrop();
        /* Port hook, arbitrary code: the slot may now be empty or hold something else.
         * Everything below reads the entity afresh, so a new ordinary actor is fine. */
        if (!Entity_IsLive(world->pool, slot) ||
            Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ | WC_F_SUBACTOR))
            return;
    }
    Entity_GetVelocity(e, v);
    if (!(fabsf(v[0]) <= MAX_SPEED && fabsf(v[1]) <= MAX_SPEED && fabsf(v[2]) <= MAX_SPEED)) {
        Entity_SetVelocity(e, 0.0f, 0.0f, 0.0f);        /* also catches a NaN */
        return;
    }
    turn(world, e, slot, dt);

    setf(e, WC_O_HEADING, wrap_pi(getf(e, ENTITY_O_YAW)));
    setf(e, WC_O_SPEED, 0.0f);
    step = throw_step(world, e, dt);
    if (!wants_to_move(world, e, dt, step, total, &carried))
        return;
    dt = step;
    Entity_AndFlags(e, ~ENTITY_FLAG_GRID_LINKED);
    if (Entity_HasFlag(e, WC_F_GHOST)) {
        fly_through(world, e, slot, total, carried, dt);
        return;
    }

    WorldCollide_Begin(world, slot, dt, &m);            /* the mask still sees "resting" */
    m.flags1 &= ~(WC_F1_RESTING | WC_F1_ON_ACTOR);
    Entity_SetRaw(e, ENTITY_O_PCSAV_FLAG / 4u, m.flags1);
    for (i = 0; i < 3; i++)
        m.delta[i] = total[i] * dt;
    if (!world->motionGravity)
        m.mask &= ~WC_MASK_GRAVITY;
    if (WorldCollide_Move(world, &m, dt)) {
        if (carried)
            clear3(e, WC_O_CARRY);
        WorldCollide_Finish(world, &m, dt);
    }
    WorldCollide_SendMessages(world, &m, total);
    if (world->motionFriction && Entity_HasFlag(e, WC_F_FRICTION) &&
        Entity_HasFlag(e, WC_F_GROUNDED))
        friction(e, &world->params, dt);
    relink(world, e, slot);
}

/*
 * One slot of the motion pass. World_Tick calls this for the live slots in ascending order
 * and does nothing in between, so the mover's lists hold from one call to the next. A slot
 * that does not follow the last one, another tick, clock, world or pool: a new pass.
 */
static void world_motion_apply(World *world, Entity *e, int slot, float dt)
{
    static struct { const World *world; const EntityPool *pool; uint32_t ticks; float time; int slot; } last;

    if (last.world != world || last.pool != world->pool || last.ticks != world->stats.ticks ||
        last.time != world->time || slot <= last.slot)
        WorldCollide_ListsDrop();
    last.world = world;
    last.pool = world->pool;
    last.ticks = world->stats.ticks;
    last.time = world->time;
    last.slot = slot;
    WorldCollide_ListsKeep(1);
    motion_step(world, e, slot, dt);
    WorldCollide_ListsMoved(world, slot);
    WorldCollide_ListsKeep(0);
}

int World_SetMotion(World *world, const Map *map, const PhysParams *params)
{
    if (world == NULL || map == NULL) {
        return WORLD_ERR_ARG;
    }

    WorldCollide_Reset();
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
    WorldCollide_Reset();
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
