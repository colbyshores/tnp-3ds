/*
 * engine_bots.c — see engine_bots.h.
 *
 * Provenance: original.
 */
#include "engine_bots.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "engine_level.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "input/input.h"
#include "pal.h"
#include "pcode/prims_query.h"
#include "world/world.h"
#include "world/world_query.h"

#define PI        3.14159265f
#define TURN_RATE 5.0f                  /* radians a second */
#define SEES      1200.0f
#define NEAR      220.0f

static struct {
    int      want, still;
    uint32_t random;
    struct {
        char  name[24];                 /* "" = none here */
        float turnTo, until, lastTry;   /* a way to go, by the level's clock */
        float at[2];
        int   fired;
    } bot[ENGINE_PLAYERS_MAX];
} B;

/* Its own: the game's random numbers stay what they are without bots. */
static float chance(void)
{
    B.random = B.random * 1664525u + 1013904223u;
    return (float)(B.random >> 16) / 65536.0f;
}

void EngineBots_Want(int count)
{
    B.want = count < 0 ? 0 : count > ENGINE_PLAYERS_MAX - 1 ? ENGINE_PLAYERS_MAX - 1 : count;
}

void EngineBots_Move(int on) { B.still = !on; }

int EngineBots_Is(int player)
{
    const WorldPlayer *p = player >= 0 && player < ENGINE_PLAYERS_MAX ? &EnginePlayers_Table()->p[player] : NULL;

    return p != NULL && p->active && B.bot[player].name[0] != '\0';
}

void EngineBots_Gone(int player)
{
    if (player >= 0 && player < ENGINE_PLAYERS_MAX)
        B.bot[player].name[0] = '\0';
}

void EngineBots_Reset(void) { memset(&B, 0, sizeof B); }

static float away(float x, float y) { return sqrtf(x * x + y * y); }

static float turned(float a)            /* -pi..pi */
{
    a = fmodf(a, 2.0f * PI);
    return a > PI ? a - 2.0f * PI : a < -PI ? a + 2.0f * PI : a;
}

static int clear(const float from[3], const float to[3], int self)
{
    PcodeQueryTrace t;

    memset(&t, 0, sizeof t);
    return WorldQuery_Trace(from, to, PCQ_MASK_FACES | PCQ_MASK_POLYOBJS, self, &t) == 0;
}

/* The nearest living player it can see, -1 = none. */
static int target(int me, float *yaw, float *distance)
{
    const WorldPlayers *wp = EnginePlayers_Table();
    EntityPool         *pool = Engine_EntityPool();
    float               from[3], to[3], best = SEES;
    int                 i, found = -1;

    if (EngineLevel_NetGame() == 2)     /* strike force: all on one side */
        return -1;
    Entity_GetOrigin(Entity_ConstAt(pool, wp->p[me].entity), from);
    from[2] += 32.0f;
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++) {
        const int slot = wp->p[i].entity;
        float     d;

        if (i == me || !wp->p[i].active || !Entity_IsLive(pool, slot) || Entity_Health(Entity_ConstAt(pool, slot)) <= 0 ||
            (wp->teamplay && wp->p[i].team == wp->p[me].team))
            continue;
        Entity_GetOrigin(Entity_ConstAt(pool, slot), to);
        to[2] += 32.0f;
        d = away(to[0] - from[0], to[1] - from[1]);
        if (d >= best || fabsf(to[2] - from[2]) > 96.0f || !clear(from, to, wp->p[me].entity))
            continue;
        best = d;
        found = i;
        *yaw = atan2f(to[1] - from[1], to[0] - from[0]);
        *distance = d;
    }
    return found;
}

int EngineBots_Command(int i, float dt, EngineCommand *out)
{
    const WorldPlayer *p = &EnginePlayers_Table()->p[i];
    EntityPool        *pool = Engine_EntityPool();
    const float        now = World_Time(Engine_World());
    EngineCommand      c;
    float              angles[3], at[3], yaw = 0.0f, d = 0.0f, turn;
    const Entity      *e;

    memset(&c, 0, sizeof c);
    c.camera = INPUT_CAMERA_LOOK;       /* the view turns with him, as it does for a person from the start */
    *out = c;
    if (!Entity_IsLive(pool, p->entity))
        return 0;
    e = Entity_ConstAt(pool, p->entity);
    if (Entity_Health(e) <= 0) {        /* "use" is what brings a dead player back: pressed now and then */
        if (now > B.bot[i].until) {
            B.bot[i].until = now + 0.5f;
            c.flags = INPUT_CMD_USE;
        }
        *out = c;
        return 1;
    }
    if (B.still)
        return 1;
    Entity_GetAngles(e, angles);
    Entity_GetOrigin(e, at);
    if (target(i, &yaw, &d) >= 0) {
        turn = turned(yaw - angles[0]);
        c.forward = d > NEAR ? 1.0f : d < NEAR * 0.5f ? -0.5f : 0.0f;
        c.side = sinf(now * 1.7f + (float)i) > 0.0f ? 0.6f : -0.6f;
        if (fabsf(turn) < 0.12f)
            c.flags |= INPUT_CMD_ATTACK;
        B.bot[i].turnTo = yaw;
    } else {
        if (now > B.bot[i].until || now < B.bot[i].lastTry) {
            /* It has hardly come anywhere: another way. */
            if (away(at[0] - B.bot[i].at[0], at[1] - B.bot[i].at[1]) < 60.0f)
                B.bot[i].turnTo = angles[0] + PI * (0.5f + chance());
            else if (chance() < 0.3f)
                B.bot[i].turnTo += PI * (chance() - 0.5f);
            B.bot[i].until = now + 0.7f;
            B.bot[i].lastTry = now;
            B.bot[i].at[0] = at[0];
            B.bot[i].at[1] = at[1];
        }
        turn = turned(B.bot[i].turnTo - angles[0]);
        c.forward = 1.0f;
        c.flags |= INPUT_CMD_RUN;
        if (chance() < 0.02f)
            c.flags |= INPUT_CMD_USE;
    }
    c.turn = turn > TURN_RATE * dt ? TURN_RATE * dt : turn < -TURN_RATE * dt ? -TURN_RATE * dt : turn;
    if (B.bot[i].fired && (c.flags & INPUT_CMD_ATTACK) == 0u)
        c.flags |= INPUT_CMD_ATTACKUP;
    B.bot[i].fired = (c.flags & INPUT_CMD_ATTACK) != 0u;
    *out = c;
    return 1;
}

void EngineBots_TurnAway(int player)
{
    if (player >= 0 && player < ENGINE_PLAYERS_MAX) {
        B.bot[player].turnTo += PI;
        B.bot[player].lastTry = World_Time(Engine_World());
        B.bot[player].until = B.bot[player].lastTry + 0.7f;
    }
}

int EngineBots_MakeRoom(void)
{
    int i;

    for (i = ENGINE_PLAYERS_MAX - 1; i >= 0; i--)
        if (EngineBots_Is(i)) {
            B.want = B.want > 0 ? B.want - 1 : 0;
            EnginePlayers_Leave(i);
            return 1;
        }
    return 0;
}

void EngineBots_AtExit(void)
{
    int i;

    for (i = 0; i < ENGINE_PLAYERS_MAX && EngineLevel_State() == ENGINE_LEVEL_CHOICE; i++)
        if (EngineBots_Is(i)) {
            EngineLevel_Answer(i, -1);
            if (EngineLevel_State() != ENGINE_LEVEL_CHOICE)
                EngineBots_TurnAway(i);
        }
}

void EngineBots_Frame(float dt)
{
    static const char *const names[ENGINE_PLAYERS_MAX] = { "Bishop", "Mack", "Viper", "Rook", "Duke", "Tank", "Ghost", "Ace" };
    int i, n = 0, last = -1;

    if (EngineLevel_NetGame() == 0)
        return;
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        if (EngineBots_Is(i)) {
            n++;
            last = i;
        }
    if (n > B.want) {
        EnginePlayers_Leave(last);
    } else if (n < B.want) {
        const char *why = "";

        i = EnginePlayers_Join(names[n], n % 2, 0, &why);
        if (i >= 0) {
            memset(&B.bot[i], 0, sizeof B.bot[i]);
            snprintf(B.bot[i].name, sizeof B.bot[i].name, "%s", names[n]);
        } else {
            PAL_Log("BOTS: one could not join:");
            PAL_Log(why);
            B.want = n;
        }
    }
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        if (EngineBots_Is(i)) {
            EngineCommand c;

            if (EngineBots_Command(i, dt, &c))
                EnginePlayers_SetCommand(i, &c);
        }
}
