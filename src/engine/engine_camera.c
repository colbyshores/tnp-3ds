/*
 * engine_camera.c — see engine_camera.h. Spec-derived.
 *
 * CAM_Init spawns an actor 512 above the player and runs the `Camera` service on it,
 * which installs CameraThink as its routine (run by the message pump like any actor).
 * Every frame 0x415330 calls `CameraUpdatePosition` on that actor with, in
 * AMsgParm1..4: the player's flag word and the raw command bits as BIT PATTERNS (the
 * script unpacks them with copyFloatToInt and returns the flags with copyIntToFloat),
 * the look bit as a number, and the camera height. It hands back the new flags
 * (Parm1) and height (Parm4). The script moves the actor: ceilings, camera spots,
 * look-ahead and death views all live there.
 *
 * Provenance: spec-derived (GPL v2 posture), see engine_camera.h.
 */
#include "engine_camera.h"

#include <string.h>

#include "engine_net.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "pal.h"
#include "world/world_level.h"
#include "world/world.h"
#include "world/world_players.h"

#define CAMERA_HEIGHT0 384.0f            /* player +0x98 at CAM_Init (0x43c00000) */
#define M_TARGET       (0x20u / 4u)      /* the actor the camera follows */
#define DEG            57.29577951308232f

/* By place in the table of players. */
static struct { int slot, player; float height; } g_cam[ENGINE_PLAYERS_MAX] = {
    { -1, -1, CAMERA_HEIGHT0 }, { -1, -1, CAMERA_HEIGHT0 }, { -1, -1, CAMERA_HEIGHT0 }, { -1, -1, CAMERA_HEIGHT0 },
    { -1, -1, CAMERA_HEIGHT0 }, { -1, -1, CAMERA_HEIGHT0 }, { -1, -1, CAMERA_HEIGHT0 }, { -1, -1, CAMERA_HEIGHT0 }
};
_Static_assert(ENGINE_PLAYERS_MAX == 8, "one camera for each");

static float bits_to_float(uint32_t v) { float f; memcpy(&f, &v, sizeof f); return f; }
static uint32_t float_to_bits(float f) { uint32_t v; memcpy(&v, &f, sizeof v); return v; }

/* The actor in this slot goes: nobody looks through whatever gets the slot next. */
void EngineCamera_ActorGone(int slot)
{
    int i;

    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        if (g_cam[i].slot == slot) {
            g_cam[i].slot = -1;
            if (EnginePlayers_Table()->p[i].cameraEntity == slot)
                EnginePlayers_Table()->p[i].cameraEntity = -1;
        }
}

void EngineCamera_Reset(void)
{
    int i;

    for (i = 0; i < ENGINE_PLAYERS_MAX; i++) {
        g_cam[i].slot = g_cam[i].player = -1;
        g_cam[i].height = CAMERA_HEIGHT0;
    }
}

int EngineCamera_SlotOf(int player)
{
    EntityPool *pool = Engine_EntityPool();

    if (pool == NULL || player < 0 || player >= ENGINE_PLAYERS_MAX || g_cam[player].slot < 0 ||
        !Entity_IsLive(pool, g_cam[player].slot))
        return -1;
    return g_cam[player].slot;
}

int EngineCamera_Slot(void) { return EngineCamera_SlotOf(EnginePlayers_Local()); }

/* The record of player `i`, when the actor his camera was made for is still his. */
static WorldPlayer *record(int i)
{
    WorldPlayers *wp = EnginePlayers_Table();

    return World_PlayerForEntity(wp, g_cam[i].player) == i ? &wp->p[i] : NULL;
}

/* 1 = somebody else than player `but` looks through it. */
static int in_use(int slot, int but)
{
    int i;

    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        if (i != but && EngineCamera_SlotOf(i) == slot && record(i) != NULL)
            return 1;
    return 0;
}

/* Remove every actor running a camera routine but the other players'. By routine, not by remembered slot: a
 * restored level brings its saved camera back under some other index. */
static void drop_cameras(EntityPool *pool, World *w, int but)
{
    static const char *const names[] = { "CameraThink", "CameraLookThink" };
    int slot;
    size_t i;

    if (pool == NULL || w == NULL || w->object == NULL)
        return;
    for (i = 0; i < sizeof names / sizeof names[0]; i++) {
        const ObjectEntry *r = Object_FindRoutine(w->object, names[i]);
        for (slot = 0; r != NULL && slot < ENTITY_MAX_SLOTS; slot++)
            if (Entity_IsLive(pool, slot) &&
                (uint32_t)Entity_GetInt(Entity_ConstAt(pool, slot), 0x60u / 4u) == r->codeAddr && !in_use(slot, but))
                World_DestroyActor(w, pool, slot);
    }
}

void EngineCamera_Spawn(int playerSlot)
{
    EntityPool  *pool = Engine_EntityPool();
    World       *w = Engine_World();
    int          i = World_PlayerForEntity(EnginePlayers_Table(), playerSlot), slot;
    WorldPlayer *pl;
    float        o[3];

    if (i < 0 || i >= ENGINE_PLAYERS_MAX)
        i = EnginePlayers_Local();
    drop_cameras(pool, w, i);
    g_cam[i].slot = -1;
    g_cam[i].player = playerSlot;
    g_cam[i].height = CAMERA_HEIGHT0;
    if (pool == NULL || w == NULL || !Entity_IsLive(pool, playerSlot))
        return;
    Entity_GetOrigin(Entity_ConstAt(pool, playerSlot), o);
    slot = Entity_Spawn(pool, o[0], o[1], o[2] + 512.0f, 0.0f, 0.0f, 0.0f);
    if (slot < 0) {
        PAL_Log("CAM_Init: unable to spawn the camera actor");
        return;
    }
    g_cam[i].slot = slot;
    (void)World_RunService(w, slot, "Camera");
    Entity_SetInt(Entity_At(pool, slot), M_TARGET, playerSlot);
    if ((pl = record(i)) != NULL) {
        pl->cameraEntity = slot;
        pl->flags &= ~0x200u;
    }
}

void EngineCamera_Remove(int player)
{
    const int slot = EngineCamera_SlotOf(player);

    if (slot >= 0)
        World_DestroyActor(Engine_World(), Engine_EntityPool(), slot);
    if (player >= 0 && player < ENGINE_PLAYERS_MAX) {
        g_cam[player].slot = g_cam[player].player = -1;
        EnginePlayers_Table()->p[player].cameraEntity = -1;
    }
}

static void camera_frame(int i, unsigned cmdBits)
{
    EntityPool  *pool = Engine_EntityPool();
    World       *w = Engine_World();
    WorldPlayer *pl = record(i);
    int          slot = EngineCamera_SlotOf(i);
    float        v = 0.0f;
    int          target;

    if (slot < 0 || w == NULL || pl == NULL || !Entity_IsLive(pool, g_cam[i].player))
        return;
    (void)World_SetNatural(w, "AMsgParm1", bits_to_float(pl->flags));
    (void)World_SetNatural(w, "AMsgParm2", (float)(cmdBits >> 28 & 1u));
    (void)World_SetNatural(w, "AMsgParm3", bits_to_float(cmdBits));
    (void)World_SetNatural(w, "AMsgParm4", g_cam[i].height);
    if (World_RunService(w, slot, "CameraUpdatePosition") == 0) {
        if (World_GetNatural(w, "AMsgParm1", &v))
            pl->flags = float_to_bits(v);
        if (World_GetNatural(w, "AMsgParm4", &v))
            g_cam[i].height = v;
    }
    target = Entity_GetInt(Entity_ConstAt(pool, slot), M_TARGET);
    if (!Entity_IsLive(pool, target))
        Entity_SetInt(Entity_At(pool, slot), M_TARGET, g_cam[i].player);
}

void EngineCamera_Frame(unsigned cmdBits)
{
    int i;

    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        camera_frame(i, i == EnginePlayers_Local() ? cmdBits : EnginePlayers_TakeCameraBits(i));
}

int EngineCamera_ViewOf(int player, float origin[3], float *yawDeg, float *pitchDeg, float *rollDeg)
{
    int   slot = EngineCamera_SlotOf(player);
    float a[3];

    if (slot < 0)
        return 0;
    Entity_GetOrigin(Entity_ConstAt(Engine_EntityPool(), slot), origin);
    Entity_GetAngles(Entity_ConstAt(Engine_EntityPool(), slot), a);
    /* The actor's axes are the view's turned by a quarter: 0x415330's first-person
     * branch writes pitch = view + pi/2 and yaw = view - pi/2. */
    *yawDeg   = a[0] * DEG + 90.0f;
    *pitchDeg = a[1] * DEG - 90.0f;
    *rollDeg  = a[2] * DEG;
    return 1;
}

int EngineCamera_View(float origin[3], float *yawDeg, float *pitchDeg, float *rollDeg)
{
    if (EngineNet_Joined())             /* the actor is the host's */
        return EngineNet_View(origin, yawDeg, pitchDeg, rollDeg);
    return EngineCamera_ViewOf(EnginePlayers_Local(), origin, yawDeg, pitchDeg, rollDeg);
}
