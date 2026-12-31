/*
 * engine_level.c — see engine_level.h.
 *
 * Retail counterparts: WARPTO 0x473fb0 -> 0x474090, `map` 0x4815e0, `reload` 0x473db0,
 * `disconnect` 0x4819f0, `endingflics` 0x42d850, level restore 0x472500, post-restore
 * fix-ups 0x473b00, re-creating a carried actor 0x474b10, P_SpawnPlayer 0x44d790, the
 * answer to an exit 0x419c20 / server case 0x49.
 *
 * PORT DECISIONS
 *   PD-EL1 The running game keeps its visited levels and the respawn snapshot in memory
 *          (retail: files in the directory of slot 0). A saved game is all of them at
 *          once in one file (save/save.h).
 *   PD-EL2 A level's save also keeps the flags and textures of its world faces. Retail
 *          does not save them. Faces of moving brushes are left to WorldEffects, which
 *          derives them from the actor.
 *   PD-EL3 The first respawn snapshot of a game is taken with the player already
 *          spawned; retail takes it just before and spawns a new player on reload.
 *          Score: a level load zeroes it (0x479460, also on the way through `reload`,
 *          0x4727c0), and retail writes it to respinfo but never reads it. Powers, flags
 *          and team stay what they are. A disk load does bring the score back.
 *   PD-EL4 A suspended script process travels with its actor. Its saved `self` is
 *          re-pointed at the actor's new slot; retail keeps the old index.
 *   PD-EL5 Choice keys step through the offered list. Retail picks by direction on the
 *          area map (0x41f230). As in retail, the last level offered starts selected.
 *   PD-EL6 Leaving the menu while nothing is being played starts a game, unless the demo
 *          loop (engine_flic) runs behind it: then that is seen, as in retail.
 *   PD-EL7 The rule_* values stored in a retail save are not restored: nothing in a
 *          single-player game changes them between levels.
 *   PD-EL8 Arriving where no start spot names the level we came from: retail puts the
 *          player at the origin, inside solid space. The port takes a spot whose
 *          `fromlevel` begins with that name, else the map's `start` spot, else any.
 *          The first case is real: RIVER and TRANSIT say "cathedral", the map is
 *          CATHEDRA.
 *
 *   PD-EL9 A network game: everybody's things are carried to the next level, as in retail. The limits are
 *          retail's (0x47d750), and "use" ends the game that reached one (0x43d520). `reload` starts the
 *          level over: retail's scripts never ask for it in such a game.
 *
 * Provenance: spec-derived (GPL v2 posture), see engine_level.h.
 */
#include "gpu/gpu_scene.h"
#include "scene/scene.h"
#include "engine_level.h"
#include "engine_bots.h"
#include "engine_camera.h"
#include "engine_flic.h"
#include "engine_net.h"

#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "console/console.h"
#include "console/ui.h"
#include "engine_frame.h"
#include "engine_players.h"
#include "engine_rules.h"
#include "engine_subsystems.h"
#include "engine_update.h"
#include "entity/entity.h"
#include "hud/hud_effects.h"
#include "hud/hud_pdd.h"
#include "input/input.h"
#include "map/map.h"
#include "menu/menu.h"
#include "pal.h"
#include "pcode/prims_player.h"
#include "physics/physics.h"
#include "pcode/prims.h"
#include "save/save.h"
#include "world/world.h"
#include "world/world_effects.h"
#include "world/world_level.h"
#include "world/world_script.h"
#include "zone/zone.h"

#define NAME_CAP      WORLD_LEVEL_NAME
#define FIRST_LEVEL   "COMPANY"
#define CARRY_ITEMS   32            /* PINNED per list */
#define CARRY_LISTS   3
#define CHOICES_MAX   5
#define NO_ACTOR      (-1)

/* Entity members (byte offsets). */
#define O_TIMER       0x0cu
#define O_OWNER       0x24u         /* a player's actor holds -1 - player slot */
#define O_TYPE        0x58u
#define O_NEXT_THINK  0x64u
#define O_ORIGIN      0x68u
#define O_YAW         0xa4u
#define O_RADIUS      0xdcu
#define O_HEIGHT      0xe0u
#define O_E4          0xe4u
#define O_FLAGS       0x11cu
#define O_FLAGS2      0x120u
#define O_ITEMS       0x138u
#define O_WEAPONS     0x140u
#define O_SUBACTORS   0x148u
#define O_MSGS        0x1acu        /* int16 head, int16 tail */
#define O_PCSAV       0x1b0u
#define O_1B4         0x1b4u

#define FL_PLAYER     0x04000000u
#define FL_CAMERA     0x40000000u
#define FL_SUBACTOR   0x20000000u
#define FL2_PROCESS   0x00000001u

typedef struct CarriedActor {
    Entity          e;
    WorldCoroutine *process;        /* owned, NULL when not suspended */
    int             oldSlot;
} CarriedActor;

typedef struct Carried {
    int          present;
    CarriedActor player;
    CarriedActor item[CARRY_LISTS][CARRY_ITEMS];
    int          count[CARRY_LISTS];
    int          selected[2];       /* index into item[0] / item[1], -1 none */
    PcodeValue   globals[PC_GLOBALS_MAX];
} Carried;

typedef enum { REQ_NONE, REQ_WARP, REQ_MAP, REQ_RELOAD, REQ_LOAD } Request;

static const unsigned k_list[CARRY_LISTS]  = { O_ITEMS, O_WEAPONS, O_SUBACTORS };
static const unsigned k_selected[2]        = { O_ITEMS + 4u, O_WEAPONS + 4u };

static struct {
    EngineLevelState state;
    Request          request;
    char             target[NAME_CAP];
    int              choice[CHOICES_MAX], choices, selected;
    int              chooser;           /* the player who was asked */
    EngineNetRules   net, next;         /* .type 0 = the game for one; next: of the `map` that was asked for */
    float            scoreTold, timeTold;       /* the limits the players know of */
    double           endedAt;
    double           askedAt, stayedAt;         /* an exit was offered; he let the time for it pass */
    int              askedLeft, stayed;         /* the seconds that are shown; that player */
    int              disconnected;
    int              client;            /* the game runs at another machine (engine_net.c) */
    int              slot;              /* REQ_LOAD */
    int              saving, saveSlot;  /* waits beside any request, and goes first */
    char             description[SAVE_DESC_MAX];
    SaveLevel       *saves[SAVE_LEVELS_MAX];
    SaveRespawn      respawn;
} L;

static void request(Request req, const char *name);
static void tell(const char *text);

/* ---- small helpers --------------------------------------------------------- */

static int32_t geti(const Entity *e, unsigned off)
{ int32_t v; memcpy(&v, (const uint8_t *)e + off, sizeof v); return v; }
static void seti(Entity *e, unsigned off, int32_t v)
{ memcpy((uint8_t *)e + off, &v, sizeof v); }
static float getf(const Entity *e, unsigned off)
{ float v; memcpy(&v, (const uint8_t *)e + off, sizeof v); return v; }
static void setf(Entity *e, unsigned off, float v)
{ memcpy((uint8_t *)e + off, &v, sizeof v); }

static int upper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }

int EngineLevel_SameName(const char *a, const char *b)
{
    while (*a != '\0' && upper((unsigned char)*a) == upper((unsigned char)*b)) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void copy_name(char out[NAME_CAP], const char *in)
{
    int n = 0;

    for (; in != NULL && in[n] != '\0' && n < NAME_CAP - 1; n++)
        out[n] = (char)upper((unsigned char)in[n]);
    out[n] = '\0';
}

static void note(const char *a, const char *b)
{
    char line[128] = "LEVEL: ";

    strncat(line, a, sizeof line - strlen(line) - 1u);
    strncat(line, b, sizeof line - strlen(line) - 1u);
    PAL_Log(line);
}

static Entity *live(EntityPool *pool, int slot)
{
    return Entity_IsLive(pool, slot) ? Entity_At(pool, slot) : NULL;
}

static int is_player(const Entity *e)
{
    return ((uint32_t)geti(e, O_FLAGS) & FL_PLAYER) != 0u;
}

/* Waiting at an exit for the player's answer. */
static int chooses(void) { return L.chooser == EnginePlayers_Local(); }

static int at_exit(void)
{
    return L.state == ENGINE_LEVEL_GOTO || L.state == ENGINE_LEVEL_CHOICE;
}

/* ---- presentation ---------------------------------------------------------- */

/* Empty the centreprint ring. One pass moves every line up one slot once its time is
 * gone, so as many passes as slots clear it (0x4211f0's compaction). */
static void text_clear(void)
{
    int i;

    Hud_Effects_TickCenterprint(2.0e9f);
    for (i = 0; i < HUD_CENTERPRINT_SLOTS; i++)
        Hud_Effects_TickCenterprint(0.0f);
}

static void text_line(const char *prefix, const char *text, int flags)
{
    char line[64];

    line[0] = '\0';
    strncat(line, prefix, sizeof line - 1u);
    strncat(line, text, sizeof line - strlen(line) - 1u);
    Hud_Effects_PushCenterprint(line, 1.0e9f, flags);
}

/* PORT DECISION: at an exit all players wait for the one who chooses, but not for ever. */
#define CHOICE_MOST 30.0                /* s; then he stays */
#define CHOICE_REST 10.0                /* s until he is asked again */

static int others_wait(void) { return L.net.type != 0 && (L.client || EnginePlayers_Others()); }

int EngineLevel_ChoiceLeft(void)
{
    const double left = L.askedAt + CHOICE_MOST - Engine_TotalTime();

    return !at_exit() || !others_wait() ? 0 : left > 1.0 ? (int)left : 1;
}

static void text_show(void)
{
    char left[24] = "";
    int  i;

    if (EngineLevel_ChoiceLeft() > 0)
        snprintf(left, sizeof left, " (%d)", EngineLevel_ChoiceLeft());
    text_clear();
    if (L.state == ENGINE_LEVEL_GOTO) {
        int         n = World_LevelForName(L.target);
        text_line("Leave for:", left, 0xfe);
        text_line("> ", n > 0 ? World_LevelTitle(n) : L.target, 0xff);
    } else if (L.state == ENGINE_LEVEL_CHOICE && !chooses()) {
        text_line("Waiting for", left, 0xfe);
        text_line("", EnginePlayers_Table()->p[L.chooser].name, 0xff);
    } else if (L.state == ENGINE_LEVEL_CHOICE) {
        if (L.choices < HUD_CENTERPRINT_SLOTS)
            text_line("Leave for:", left, 0xfe);
        for (i = 0; i < L.choices; i++)
            text_line(i == L.selected ? "> " : "  ", World_LevelTitle(L.choice[i]),
                      i == L.selected ? 0xff : 0xfe);
    }
}

/* ---- saving ---------------------------------------------------------------- */

/* Mark the faces that belong to moving brushes. */
static int brush_face(const Map *map, uint32_t face)
{
    uint32_t i;

    for (i = 0; i < map->polyobjCount; i++)
        if ((int32_t)face >= map->polyobjs[i].startFace &&
            (int32_t)face < map->polyobjs[i].startFace + map->polyobjs[i].faceCount)
            return 1;
    return 0;
}

/* The world as it stands, under the current level's name. NULL when out of memory. */
static SaveLevel *save_take(World *w, EntityPool *pool)
{
    SaveLevel *s = (SaveLevel *)PAL_Mem_Alloc(sizeof *s);
    const Map *map = Engine_Map();
    uint32_t   i;

    if (s == NULL) {
        PAL_Log("LEVEL: out of memory, level not saved");
        return NULL;
    }
    /* Subactors follow their parents and are out of the grid, as at the end of a frame. */
    WorldEffects_Tick(0.0f);
    copy_name(s->name, Engine_LevelName());
    s->time = w->time;
    memcpy(s->slots, pool->slots, sizeof s->slots);
    s->cursor    = pool->cursor;
    s->liveCount = pool->liveCount;
    memcpy(s->msgs, w->msg.pool, sizeof s->msgs);
    memcpy(s->procs, w->msg.co, sizeof s->procs);
    if (map != NULL && map->faceCount != 0u) {
        s->faceFlags   = (uint32_t *)PAL_Mem_Alloc(map->faceCount * sizeof(uint32_t));
        s->faceTexture = (uint16_t *)PAL_Mem_Alloc(map->faceCount * sizeof(uint16_t));
        if (s->faceFlags != NULL && s->faceTexture != NULL) {
            s->faceCount = map->faceCount;
            for (i = 0; i < map->faceCount; i++) {
                s->faceFlags[i]   = map->faces[i].flags;
                s->faceTexture[i] = map->faces[i].textureId;
            }
        }
    }
    return s;
}

/* Retail links an actor again after a load only when it was linked (0x4000, 0x473b00).
 * WorldEffects links every actor it meets for the first time, so what a script had taken
 * out of the grid is taken out once more. */
static void unlinked_restore(EntityPool *pool)
{
    uint8_t    out[ENTITY_MAX_SLOTS] = { 0 };
    PcodePrim *unlink = PcodePrims_FindByName("unlinkActor");
    int        slot;

    if (unlink == NULL)
        return;
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++)
        out[slot] = live(pool, slot) != NULL &&
                    ((uint32_t)geti(live(pool, slot), O_FLAGS) &
                     (ENTITY_FLAG_GRID_LINKED | FL_SUBACTOR)) == 0u;
    WorldEffects_Tick(0.0f);
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        PcodeValue a, ret;

        if (!out[slot])
            continue;
        memset(&a, 0, sizeof a);
        a.tag = (uint8_t)PCV_ENTITY;
        a.v.i = slot;
        (void)PcodePrim_Call(unlink, &Engine_World()->vm, &a, 1, &ret);
    }
}

/* Put a save over the freshly spawned level: 0x472500 after the map load, then the
 * per-actor fix-ups of 0x473b00. */
static void save_apply(const SaveLevel *s, World *w, EntityPool *pool)
{
    Map     *map = Engine_Map();
    uint32_t i;
    int      slot;

    memcpy(pool->slots, s->slots, sizeof s->slots);
    pool->cursor    = s->cursor;
    pool->liveCount = s->liveCount;
    if (pool->highWater < pool->liveCount)
        pool->highWater = pool->liveCount;
    memcpy(w->msg.pool, s->msgs, sizeof s->msgs);
    memcpy(w->msg.co, s->procs, sizeof s->procs);

    if (map != NULL && s->faceCount == map->faceCount) {
        for (i = 0; i < s->faceCount; i++) {
            MapFace *f = &map->faces[i];

            if ((f->flags == s->faceFlags[i] && f->textureId == s->faceTexture[i]) ||
                brush_face(map, i))
                continue;
            f->flags = (s->faceFlags[i] & ~MAP_FF_LIGHT_DIRTY) |
                       (f->flags & MAP_FF_LIGHT_DIRTY);
            f->textureId = s->faceTexture[i];
        }
        Gpu_FacesChanged();
        Scene_FacesChanged();
    }
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        Entity  *e = live(pool, slot);
        uint32_t flags = e != NULL ? (uint32_t)geti(e, O_FLAGS) : 0u;

        if (e == NULL)
            continue;
        if ((flags & ENTITY_FLAG_POLYOBJ) != 0u) {
            float radius = getf(e, O_RADIUS), height = getf(e, O_HEIGHT);
            float top = getf(e, O_E4);

            (void)WorldEffects_InitPolyobj(slot);
            setf(e, O_RADIUS, radius);
            setf(e, O_HEIGHT, height);
            setf(e, O_E4, top);
        } else if ((flags & FL_CAMERA) != 0u) {
            World_DestroyActor(w, pool, slot);      /* the view creates its own again */
        }
    }
    unlinked_restore(pool);
    Engine_SyncClactors();
}

/* ---- carrying the player --------------------------------------------------- */

/* Copy one actor, with its suspended process, minus its queued messages. */
static void carry_take(World *w, EntityPool *pool, int slot, CarriedActor *out)
{
    const Entity *e = Entity_ConstAt(pool, slot);
    int32_t       c = geti(e, O_PCSAV);

    out->e = *e;
    out->oldSlot = slot;
    out->process = NULL;
    if (((uint32_t)geti(e, O_FLAGS2) & FL2_PROCESS) != 0u && c > 0 &&
        c <= WORLD_COROUTINE_MAX && w->msg.co[c - 1].owner == slot + 1) {
        out->process = (WorldCoroutine *)PAL_Mem_Alloc(sizeof *out->process);
        if (out->process != NULL)
            *out->process = w->msg.co[c - 1];
    }
}

static void carry_free(Carried *c)
{
    int l, i;

    if (c == NULL)
        return;
    PAL_Mem_Free(c->player.process);
    for (l = 0; l < CARRY_LISTS; l++)
        for (i = 0; i < c->count[l]; i++)
            PAL_Mem_Free(c->item[l][i].process);
    PAL_Mem_Free(c);
}

static void carry_capture(World *w, EntityPool *pool, int player, Carried *c)
{
    int l, i, at;

    c->present = 1;
    carry_take(w, pool, player, &c->player);
    for (l = 0; l < CARRY_LISTS; l++) {
        int selected = l < 2 ? geti(&c->player.e, k_selected[l]) : NO_ACTOR;

        if (l < 2)
            c->selected[l] = -1;
        at = geti(&c->player.e, k_list[l]);
        for (i = 0; i < CARRY_ITEMS && live(pool, at) != NULL; i++) {
            carry_take(w, pool, at, &c->item[l][i]);
            c->count[l] = i + 1;
            /* Retail finds the selected item again by its type word (+0x58), and the
             * last match wins. */
            if (l < 2 && live(pool, selected) != NULL &&
                geti(&c->item[l][i].e, O_TYPE) == geti(live(pool, selected), O_TYPE))
                c->selected[l] = i;
            at = geti(&c->item[l][i].e, k_list[l]);
        }
    }
}

/* Actor_Destroy 0x402660: an actor takes its item lists and subactors with it. */
static void destroy_tree(World *w, EntityPool *pool, int slot)
{
    Entity *e = live(pool, slot);
    int     l, at, next, guard;

    if (e == NULL)
        return;
    for (l = 0; l < CARRY_LISTS; l++) {
        at = geti(e, k_list[l]);
        seti(e, k_list[l], NO_ACTOR);
        for (guard = 0; at != slot && live(pool, at) != NULL && guard < ENTITY_MAX_SLOTS;
             guard++) {
            next = geti(live(pool, at), k_list[l]);
            seti(live(pool, at), k_list[l], NO_ACTOR);
            destroy_tree(w, pool, at);      /* every link is cut before it is followed */
            at = next;
        }
    }
    World_DestroyActor(w, pool, slot);
}

static void destroy_players(World *w, EntityPool *pool)
{
    int slot;

    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++)
        if (live(pool, slot) != NULL && is_player(live(pool, slot)))
            destroy_tree(w, pool, slot);
}

void EngineLevel_DestroyTree(int slot)
{ destroy_tree(Engine_World(), Engine_EntityPool(), slot); }

/* Give a carried process a home in the new level. */
static void process_attach(World *w, Entity *e, int slot, const CarriedActor *a)
{
    int i, f;

    seti(e, O_PCSAV, 0);
    if (a->process != NULL) {
        for (i = 0; i < WORLD_COROUTINE_MAX && w->msg.co[i].owner != 0; i++)
            ;
        if (i < WORLD_COROUTINE_MAX) {
            WorldCoroutine *c = &w->msg.co[i];

            *c = *a->process;
            c->owner = slot + 1;
            for (f = 0; f < PC_FRAME_MAX; f++) {
                if (c->frames[f].selfIndex == a->oldSlot) {
                    c->frames[f].selfIndex  = slot;
                    c->frames[f].selfEntity = e;
                }
            }
            seti(e, O_PCSAV, i + 1);
            return;
        }
        PAL_Log("LEVEL: no room for a carried script process");
    }
    seti(e, O_FLAGS2, (int32_t)((uint32_t)geti(e, O_FLAGS2) & ~FL2_PROCESS));
}

/* 0x474b10: a new actor that is a copy of a carried one, at the given place. */
static int actor_recreate(World *w, EntityPool *pool, const CarriedActor *a,
                          const float at[3], float yaw)
{
    int     slot = Entity_Spawn(pool, at[0], at[1], at[2], yaw, 0.0f, 0.0f), i;
    Entity *e = slot >= 0 ? Entity_At(pool, slot) : NULL;

    if (e == NULL) {
        PAL_Log("LEVEL: no free actor for something the player carried");
        return NO_ACTOR;
    }
    *e = a->e;
    for (i = 0; i < 3; i++)
        setf(e, O_ORIGIN + 4u * (unsigned)i, at[i]);
    setf(e, O_YAW, yaw);
    if (getf(e, O_NEXT_THINK) > 0.0f)
        setf(e, O_NEXT_THINK, w->time);
    if (getf(e, O_TIMER) > 0.0f)
        setf(e, O_TIMER, w->time);
    seti(e, O_MSGS, 0);
    seti(e, O_1B4, NO_ACTOR);
    WorldEffects_Relink(slot);
    process_attach(w, e, slot, a);
    return slot;
}

/* The flags and links P_SpawnPlayer 0x44d790 puts on the actor of player record `player`. */
static void adopt(EntityPool *pool, int slot, int player)
{
    Entity  *e = Entity_At(pool, slot);
    uint32_t flags = (uint32_t)geti(e, O_FLAGS);

    /* 0x44d790 spawns the actor undrawn and frozen (&~4, |0xa0, +0x120 |= 0x4000);
     * 0x47d390 releases it once the client is in. Local play does both at once. */
    seti(e, O_FLAGS, (int32_t)(((flags | FL_PLAYER) & ~0xa0u) | 4u));
    seti(e, O_FLAGS2, (int32_t)((uint32_t)geti(e, O_FLAGS2) & ~0x4000u));
    seti(e, O_OWNER, -1 - player);
    if (player == EnginePlayers_Local()) {
        Engine_SetPlayerSlot(slot);
        EnginePlayers_OnPlayerSpawned(slot);
    } else {
        EnginePlayers_OnSpawned(player, slot);
    }
    EngineCamera_Spawn(slot);          /* CAM_Init: last step of P_SpawnPlayer */
}
static void player_adopt(EntityPool *pool, int slot) { adopt(pool, slot, EnginePlayers_Local()); }

/* Give a loaded game its player and camera back exactly as they were: player_adopt marks
 * the actor as if it had just arrived, which would raise a dead player. */
static void player_restore(EntityPool *pool, const SaveGame *g)
{
    const Entity *was = g->current->slots;

    if (g->camera >= 0)
        pool->cursor = (uint32_t)g->camera;         /* the new camera takes this slot */
    player_adopt(pool, g->player);
    seti(Entity_At(pool, g->player), O_FLAGS, geti(&was[g->player], O_FLAGS));
    seti(Entity_At(pool, g->player), O_FLAGS2, geti(&was[g->player], O_FLAGS2));
    WorldEffects_Relink(g->player);
    if (g->camera >= 0 && EngineCamera_Slot() == g->camera) {
        *Entity_At(pool, g->camera) = was[g->camera];
        WorldEffects_Relink(g->camera);
    }
    pool->cursor = g->current->cursor;
}

static int carry_recreate(World *w, EntityPool *pool, const Carried *c,
                          const WorldStartSpot *spot, int who)
{
    float at[3] = { spot->x, spot->y, spot->z };
    int   player = actor_recreate(w, pool, &c->player, at, spot->yaw);
    int   l, i;

    if (player < 0)
        return NO_ACTOR;
    adopt(pool, player, who);
    for (l = 0; l < CARRY_LISTS; l++) {
        int prev = player;

        seti(Entity_At(pool, player), k_list[l], NO_ACTOR);
        if (l < 2)
            seti(Entity_At(pool, player), k_selected[l], NO_ACTOR);
        for (i = 0; i < c->count[l]; i++) {
            const CarriedActor *a = &c->item[l][i];
            int                 k, slot;

            for (k = 0; k < 3; k++)
                at[k] = getf(&a->e, O_ORIGIN + 4u * (unsigned)k);
            slot = actor_recreate(w, pool, a, at, getf(&a->e, O_YAW));
            if (slot < 0)
                break;
            seti(Entity_At(pool, slot), k_list[l], NO_ACTOR);
            seti(Entity_At(pool, slot), O_OWNER, player);
            seti(Entity_At(pool, prev), k_list[l], slot);
            if (l < 2 && c->selected[l] == i)
                seti(Entity_At(pool, player), k_selected[l], slot);
            prev = slot;
        }
    }
    return player;
}

/* P_SpawnPlayer for a player with nothing to carry. */
static int player_create(World *w, EntityPool *pool, const WorldStartSpot *spot)
{
    int     slot = Entity_Spawn(pool, spot->x, spot->y, spot->z, spot->yaw, 0.0f, 0.0f);
    Entity *e = slot >= 0 ? Entity_At(pool, slot) : NULL;

    if (e == NULL) {
        PAL_Log("P_SpawnPlayer:  No free actors");
        return NO_ACTOR;
    }
    seti(e, O_FLAGS, (int32_t)((uint32_t)geti(e, O_FLAGS) | FL_PLAYER));
    seti(e, O_OWNER, -1);
    Engine_SetPlayerSlot(slot);
    EnginePlayers_OnPlayerSpawned(slot);
    (void)World_RunService(w, slot, "player_spawn");
    player_adopt(pool, slot);
    return slot;
}

/* Value of the actor's nth pair with this key (a spot can carry several `fromlevel`
 * pairs). Returns 0, and "", when there are not that many. */
static int actor_key(const Map *map, const MapWorldActor *a, const char *key, int nth,
                     char out[MAP_KV_LEN + 1])
{
    char name[MAP_KV_LEN + 1];
    int  i;

    out[0] = '\0';
    for (i = 0; i < a->kvCount; i++) {
        int32_t x = a->kvIndices[i];

        if (x < 0 || (uint32_t)x >= map->kvCount)
            continue;
        memcpy(name, map->kvpairs[x].key, MAP_KV_LEN);
        name[MAP_KV_LEN] = '\0';
        if (EngineLevel_SameName(name, key) && nth-- == 0) {
            memcpy(out, map->kvpairs[x].value, MAP_KV_LEN);
            out[MAP_KV_LEN] = '\0';
            return 1;
        }
    }
    return 0;
}

/* Where the player arrives: the level's own choice, else PD-EL8. */
static void arrival_spot(const char *from, WorldStartSpot *spot)
{
    const Map *map = Engine_Map();
    char       type[MAP_KV_LEN + 1], key[MAP_KV_LEN + 1], deg[MAP_KV_LEN + 1];
    size_t     n = strlen(from);
    uint32_t   i;
    int        best = 0;

    if (World_PickStartSpot(spot) > 0)
        return;
    for (i = 0; i < map->worldActorCount; i++) {
        const MapWorldActor *a = &map->worldActors[i];
        int rank = 1, d = 0, neg, k;

        (void)actor_key(map, a, "actortype", 0, type);
        if (!EngineLevel_SameName(type, "startspot"))
            continue;
        for (k = 0; actor_key(map, a, "fromlevel", k, key); k++) {
            if (rank < 2 && EngineLevel_SameName(key, "start"))
                rank = 2;
            if (n > 0 && strlen(key) > n) {
                key[n] = '\0';
                if (EngineLevel_SameName(key, from))
                    rank = 3;
            }
        }
        if (rank <= best)
            continue;
        best = rank;
        if (!actor_key(map, a, "angle", 0, deg))
            (void)actor_key(map, a, "roll", 0, deg);
        neg = deg[0] == '-';
        for (k = neg; deg[k] >= '0' && deg[k] <= '9' && k < 6; k++)
            d = d * 10 + (deg[k] - '0');
        spot->x = a->origin[0];
        spot->y = a->origin[1];
        spot->z = a->origin[2];
        spot->yaw = Entity_DegToRad((float)(neg ? -d : d));
    }
    note(best > 0 ? "no start spot for arrivals from " : "map has no start spots, from ",
         from);
}

/* ---- respawn snapshot ------------------------------------------------------ */

static char g_from[NAME_CAP];           /* the level the player came here from */

static void respawn_take(World *w, EntityPool *pool)
{
    Save_LevelFree(L.respawn.level);
    L.respawn.level = NULL;
    if (L.net.type != 0)
        return;                                         /* nobody is reloaded there */
    L.respawn.level = save_take(w, pool);
    copy_name(L.respawn.from, g_from);
    L.respawn.player = Engine_FindPlayerSlot();
    memcpy(L.respawn.globals, w->vm.globals, sizeof L.respawn.globals);
    L.respawn.pdd = *EnginePlayers_Pdd();
}

/* ---- changing the level ---------------------------------------------------- */

static void saves_forget(void)
{
    size_t i;

    for (i = 0; i < sizeof L.saves / sizeof L.saves[0]; i++) {
        Save_LevelFree(L.saves[i]);
        L.saves[i] = NULL;
    }
    Save_LevelFree(L.respawn.level);
    L.respawn.level = NULL;
}

/* The save slot for a level; a free one when it has none. NULL when all are taken. */
static SaveLevel **save_slot(const char *name)
{
    SaveLevel **unused = NULL;
    size_t      i;

    for (i = 0; i < sizeof L.saves / sizeof L.saves[0]; i++) {
        if (L.saves[i] == NULL)
            unused = unused != NULL ? unused : &L.saves[i];
        else if (EngineLevel_SameName(L.saves[i]->name, name))
            return &L.saves[i];
    }
    return unused;
}

void EngineLevel_LeaveGame(int watch)
{
    L.disconnected = 1;
    L.request = REQ_NONE;
    L.state = ENGINE_LEVEL_RUNNING;
    text_clear();
    if (!watch && !Menu_IsOpen())
        Menu_Open();
}
static void stop_playing(void) { EngineLevel_LeaveGame(0); }

/* The collision grids sit in the zone the next map needs and outlive Map_Free (physics.h
 * PD-P3). Retail frees everything of level scope here. World_SetMotion builds new grids
 * only when told that the old ones are gone. */
static void grids_release(World *w)
{
    PhysGrids *g = &w->embeddedGrids;
    PhysGrid  *part[3];
    uint32_t   i, k;

    if (w->gridsBuilt) {
        part[0] = &g->faces; part[1] = &g->actors; part[2] = &g->polyobjs;
        for (k = 0; k < 3u; k++) {
            for (i = 0; part[k]->cells != NULL && i < part[k]->cols * part[k]->rows; i++)
                if (part[k]->cells[i] != NULL)
                    Zone_Free(g->zone, part[k]->cells[i]);
            if (part[k]->cells != NULL)
                Zone_Free(g->zone, part[k]->cells);
            if (part[k]->counts != NULL)
                Zone_Free(g->zone, part[k]->counts);
        }
        if (g->faceEpoch != NULL)
            Zone_Free(g->zone, g->faceEpoch);
        if (g->polyobjEpoch != NULL)
            Zone_Free(g->zone, g->polyobjEpoch);
        Phys_FreeGrids(g);
    }
    w->gridsBuilt = 0;
    w->grids = NULL;
}

static int replace_map(World *w, const char *name)
{
    EnginePlayers_OnLevelReset();
    /* WorldEffects files its brushes in the collision grids, so it goes first. */
    WorldEffects_Uninstall();
    grids_release(w);
    return Engine_SwapMap(name);
}

int EngineLevel_LoadForDemo(const char *name)
{
    return Engine_World() != NULL && replace_map(Engine_World(), name);
}

static int swap_map(World *w, const char *name)
{
    Engine_FlicLeaveLoop();             /* 0x444170 -> 0x4154c0 */
    if (replace_map(w, name))
        return 1;
    note("cannot load ", name);
    stop_playing();
    return 0;
}

/* Every level starts with the PDD shut: loading the map sets the HUD up anew (0x416fa0 ->
 * 0x41c1e0, which clears the open flag at line 25008). Without this the map section that an
 * exit opens would stay up in the next level and keep the turn keys to itself. */
static void pdd_shut(void) { EnginePlayers_Pdd()->openSection = -1; }

/* Load a map and populate it, from `save` when there is one (0x472500). */
static int enter_level(World *w, EntityPool *pool, const char *name, const char *from,
                       const SaveLevel *save)
{
    WorldLevelStats stats;

    copy_name(g_from, from);
    Engine_SetFromLevel(g_from);
    if (save != NULL) {
        w->time = save->time;
        (void)World_SetNatural(w, "CurrentTime", w->time);
    }
    if (!swap_map(w, name))
        return 0;
    pdd_shut();
    EngineRules_LevelStarts(w);
    (void)World_SpawnLevelEx(w, Engine_Map(), pool, Engine_LevelName(), g_from,
                             save != NULL ? WORLD_SPAWN_NO_POST | WORLD_SPAWN_NO_ACTORS : 0u,
                             &stats);
    if (save != NULL)
        save_apply(save, w, pool);
    return 1;
}

static void run_post_services(World *w)
{
    char name[NAME_CAP + 8] = "";

    (void)World_RunService(w, 0, "common_post");
    strncat(name, Engine_LevelName(), NAME_CAP);
    strncat(name, "_post", 6u);
    if (World_RunService(w, 0, name) == WORLD_ERR_NOTFOUND)
        (void)World_RunService(w, 0, "default_post");
}

/* WARPTO, 0x474090. */
static void do_warp(World *w, EntityPool *pool, const char *target)
{
    char           from[NAME_CAP];
    Carried       *c, *other[ENGINE_PLAYERS_MAX];
    const int      local = EnginePlayers_Local();
    int            i;
    SaveLevel    **slot;
    WorldStartSpot spot;
    int            player = Engine_FindPlayerSlot();

    copy_name(from, Engine_LevelName());
    if (!EnginePlayers_LevelAvailable(target)) {
        PAL_Log("Not a valid map");
        return;
    }
    c = (Carried *)PAL_Mem_Alloc(sizeof *c);
    if (c == NULL) {
        PAL_Log("LEVEL: out of memory, staying here");
        return;
    }
    (void)World_RunService(w, 0, "outrageLeaveLevelCallback");
    if (player >= 0 && live(pool, player) != NULL)
        carry_capture(w, pool, player, c);
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++) {          /* the others; for whom there is no memory starts afresh */
        const int slot = EnginePlayers_Table()->p[i].entity;

        other[i] = NULL;
        if (i == local || live(pool, slot) == NULL || !EnginePlayers_Table()->p[i].active)
            continue;
        if ((other[i] = (Carried *)PAL_Mem_Alloc(sizeof *other[i])) != NULL)
            carry_capture(w, pool, slot, other[i]);
        EngineCamera_Remove(i);
    }
    destroy_players(w, pool);
    memcpy(c->globals, w->vm.globals, sizeof c->globals);

    slot = save_slot(from);
    if (slot != NULL) {
        Save_LevelFree(*slot);
        *slot = save_take(w, pool);
    } else {
        note("no room to remember ", from);
    }

    slot = save_slot(target);
    if (enter_level(w, pool, target, from, slot != NULL ? *slot : NULL)) {
        destroy_players(w, pool);
        arrival_spot(from, &spot);
        if (c->present)
            (void)carry_recreate(w, pool, c, &spot, local);
        else
            (void)player_create(w, pool, &spot);
        for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
            if (other[i] != NULL) {
                arrival_spot(from, &spot);
                (void)carry_recreate(w, pool, other[i], &spot, i);
            }
        EnginePlayers_SpawnOthers();
        memcpy(w->vm.globals, c->globals, sizeof c->globals);
        /* A level seen for the first time has run these once already, before the
         * globals came back. Retail runs them again too. */
        run_post_services(w);
        respawn_take(w, pool);
        note("entered ", Engine_LevelName());
    }
    carry_free(c);
    for (i = 0; i < ENGINE_PLAYERS_MAX; i++)
        carry_free(other[i]);
}

static void set_rule(const char *name, float value)
{
    ConsoleCvar *v = Console_FindVariable(name);

    if (v == NULL)
        v = Console_AddVariable(name, value, 0.0f, 256.0f, 0, NULL, NULL);
    if (v != NULL)
        (void)Console_SetFloat(v, value);
}

/* ---- the rules of network games ---------------------------------------------- */

int EngineLevel_NetGame(void) { return L.net.type; }

void EngineLevel_NetDefaults(EngineNetRules *r, int type)
{
    memset(r, 0, sizeof *r);
    r->type = type;
    r->monsters = type == 2;
    r->respawn = 1;
    r->maxPlayers = ENGINE_PLAYERS_MAX;
    r->skill = -1;
}

/* Whole numbers a player can mean; what is no number is no limit. */
static float limit_within(float v) { return v > 0.0f ? v < 9999.0f ? floorf(v * 10.0f) / 10.0f : 9999.0f : 0.0f; }

/* What Host Options sets (0x443950); type 0: what `map` sets for one player (0x4815e0). */
static void rules_apply(World *w, const EngineNetRules *r)
{
    static const EngineNetRules one = { 0, 1, 0, 0, ENGINE_PLAYERS_MAX, -1, 0.0f, 0.0f };

    r = r->type != 0 ? r : &one;
    if (r->type == 0) {
        EnginePlayers_LeaveAll();
        EngineBots_Want(0);
    }
    L.net = *r;
    L.net.scoreLimit = limit_within(r->scoreLimit);
    L.net.timeLimit = limit_within(r->timeLimit);
    r = &L.net;
    set_rule("rule_netgame", (float)r->type);
    set_rule("rule_monsters", (float)r->monsters);
    set_rule("rule_respawn", (float)r->respawn);
    set_rule("rule_teammode", (float)r->teams);
    set_rule("rule_maxplayers", (float)r->maxPlayers);
    set_rule("rule_scorelimit", r->scoreLimit);
    set_rule("rule_timelimit", r->timeLimit);
    if (r->skill >= 0)
        set_rule("RULE_SKILL", (float)r->skill);
    L.scoreTold = L.timeTold = 0.0f;                    /* the registered defaults, as retail starts */
    EnginePlayers_Table()->teamplay = r->teams != 0;
    Hud_Effects_SetTeamplay(r->teams != 0);
    (void)w;
    Engine_ShareNaturals();                             /* the _pre services read them */
}

int EngineLevel_HostGame(const char *mapName, const EngineNetRules *r)
{
    const float was = Console_GetFloat("rule_netgame", 0.0f);
    int         fits;

    if (r->type < 1 || r->type > 6)
        return 0;
    set_rule("rule_netgame", (float)r->type);           /* what the map is asked for */
    fits = EnginePlayers_LevelAvailable(mapName);
    set_rule("rule_netgame", was);
    if (!fits)
        return 0;
    request(REQ_MAP, mapName);
    L.next = *r;
    return 1;
}

static void ended(void)
{
    L.state = ENGINE_LEVEL_ENDED;
    L.endedAt = Engine_TotalTime();
    if (Menu_IsOpen())                                  /* the scores first; and "use" there is not meant for them */
        Menu_Close();
    text_clear();                                       /* 0x421150; the table of the scores is the HUD's (hud_scores.c) */
    text_line("End of game", "", 0xfe);
    text_line(L.client ? "The next one follows" : "Hit USE to continue", "", 0xff);
}

/* Once a frame while an exit is on the screen. The one who has joined only counts along: the host decides. */
static void choice_wait(void)
{
    char line[64];

    if (!at_exit() || !others_wait() || L.request != REQ_NONE)
        return;
    if (!L.client && Engine_TotalTime() > L.askedAt + CHOICE_MOST) {
        const int player = L.state == ENGINE_LEVEL_CHOICE ? L.chooser : EnginePlayers_Local();

        L.stayed = player;
        L.stayedAt = Engine_TotalTime();
        EngineLevel_Cancel();
        snprintf(line, sizeof line, "%.15s stays here", EnginePlayers_Table()->p[player].name);
        EnginePlayers_Tell(3.0f, 0xfe, 1, line);
    } else if (EngineLevel_ChoiceLeft() != L.askedLeft) {
        L.askedLeft = EngineLevel_ChoiceLeft();
        text_show();
    }
}

static int has_stayed(int player)
{
    const double since = Engine_TotalTime() - L.stayedAt;

    return L.net.type != 0 && !L.client && player == L.stayed && since >= 0.0 && since < CHOICE_REST;
}

static void game_over(World *w)
{
    (void)World_RunService(w, 0, "netgame_end");        /* 0x478d60 */
    ended();
    note("the game is over: ", Engine_LevelName());
    EnginePlayers_TellGameOver();
}

static void limit_told(float now, float *told, const char *words, const char *off)
{
    char line[64];

    if (now == *told)
        return;
    *told = now;
    snprintf(line, sizeof line, words, (int)now);
    EnginePlayers_Tell(3.0f, 0xff, 3, now > 0.0f ? line : off);
}

void EngineLevel_Rules(void)
{
    World *w = Engine_World();
    float  mode = (float)L.net.type, time, score;
    int    over;

    if (L.net.type == 0 || w == NULL || L.state != ENGINE_LEVEL_RUNNING || L.disconnected || L.request != REQ_NONE)
        return;
    if (World_QueryService(w, "netgame_isCompetitive", mode, 0.0f, 0.0f, 0.0f) == 0)
        return;
    time = Console_GetFloat("rule_timelimit", 0.0f);
    limit_told(time, &L.timeTold, "New timelimit: %d mins\n", "Timelimit disabled\n");
    if (time > 0.0f && time * 60.0f + EnginePlayers_Table()->p[EnginePlayers_Local()].enterTime < World_Time(w)) {
        game_over(w);
        return;
    }
    over = World_QueryService(w, "net_applyScoreRules", mode, 0.0f, 0.0f, 0.0f);
    score = Console_GetFloat("rule_scorelimit", 0.0f);
    limit_told(score, &L.scoreTold, "New Score Limit:\n%d kills", "Score limit disabled");
    if (score > 0.0f && over != 0)
        game_over(w);
}

/* `map`, 0x4815e0: forget everything and start a game. */
static void do_map(World *w, EntityPool *pool, const char *name)
{
    if (L.next.type != L.net.type || L.next.type != 0)
        rules_apply(w, &L.next);
    if (!EnginePlayers_LevelAvailable(name)) {
        PAL_Log("Not a valid map");
        if (L.disconnected)
            stop_playing();             /* no game to go back to: the menu, not a retry */
        return;
    }
    saves_forget();
    memset(w->vm.globals, 0, sizeof w->vm.globals);
    EnginePlayers_PddReset();
    Hud_PddReset();
    copy_name(g_from, "");
    Engine_SetFromLevel("");
    if (!swap_map(w, name))
        return;
    L.disconnected = 0;
    (void)Engine_SpawnWorldEntities();
    if (Engine_FindPlayerSlot() >= 0)
        EnginePlayers_OnPlayerSpawned(Engine_FindPlayerSlot());
    if (L.net.type != 0) {
        (void)World_QueryService(w, "netgame_welcome", (float)Engine_FindPlayerSlot(), 0.0f, 0.0f, 0.0f);
        EnginePlayers_SpawnOthers();
    }
    respawn_take(w, pool);
    if (Menu_IsOpen())
        Menu_Close();
    note("started ", Engine_LevelName());
}

/* `reload`, 0x473db0 -> 0x4727c0. No post services. */
static void do_reload(World *w, EntityPool *pool)
{
    const SaveRespawn *r = &L.respawn;

    if (r->level == NULL) {                             /* always so in a network game */
        L.next = L.net;
        do_map(w, pool, Engine_LevelName());
        return;
    }
    if (!enter_level(w, pool, r->level->name, r->from, r->level))
        return;
    if (live(pool, r->player) != NULL) {
        player_adopt(pool, r->player);
    } else {
        WorldStartSpot spot;
        arrival_spot(r->from, &spot);
        (void)player_create(w, pool, &spot);
    }
    memcpy(w->vm.globals, r->globals, sizeof w->vm.globals);
    *EnginePlayers_Pdd() = r->pdd;
    pdd_shut();
    note("reloaded ", Engine_LevelName());
}

/* ---- saved games ------------------------------------------------------------ */

static void tell(const char *text)
{
    PAL_Log(text);
    Hud_Effects_PushCenterprint(text, 3.0f, 0xff);
}

/* The game as it stands. The other levels and the respawn snapshot are lent, not copied:
 * whoever is done with the result either takes them over or calls game_drop. */
static SaveGame *game_capture(World *w, EntityPool *pool)
{
    SaveGame    *g = (SaveGame *)PAL_Mem_Alloc(sizeof *g);
    WorldPlayer *p = &EnginePlayers_Table()->p[0];
    uint32_t     hi;
    int          i;

    if (g != NULL)
        g->current = save_take(w, pool);
    if (g == NULL || g->current == NULL) {
        Save_GameFree(g);
        return NULL;
    }
    copy_name(g->from, g_from);
    for (i = 0; i < SAVE_LEVELS_MAX; i++)
        if (L.saves[i] != NULL && !EngineLevel_SameName(L.saves[i]->name, g->current->name))
            g->levels[i] = L.saves[i];
    g->respawn = L.respawn;
    memcpy(g->globals, w->vm.globals, sizeof g->globals);
    g->pdd = *EnginePlayers_Pdd();
    for (i = 0; i < SAVE_RULES; i++)
        g->rule[i] = Console_GetFloat(Save_RuleName(i), 0.0f);
    g->player = Engine_FindPlayerSlot();
    g->camera = EngineCamera_Slot();
    g->cameraTarget = EnginePlayers_CameraTarget();
    g->song = EnginePlayers_Song();
    g->powers = p->powers;
    g->playerFlags = p->flags;
    g->enterTime = p->enterTime;
    g->score = p->score;
    /* The random stream starts over from a drawn number, here and in the loaded game. */
    hi = PcodePrims_Rand();
    g->randSeed = hi << 16 | PcodePrims_Rand();
    World_SeedRand(g->randSeed);
    return g;
}

static void game_drop(SaveGame *g)
{
    if (g == NULL)
        return;
    memset(g->levels, 0, sizeof g->levels);
    memset(&g->respawn, 0, sizeof g->respawn);
    Save_GameFree(g);
}

/* Go on with a captured or loaded game, whose levels and respawn snapshot become the
 * running game's (L.saves and L.respawn are empty). 0 when its map cannot be loaded. */
static int game_install(World *w, EntityPool *pool, SaveGame *g)
{
    WorldPlayer *p = &EnginePlayers_Table()->p[0];
    int          i;

    for (i = 0; i < SAVE_RULES; i++)
        set_rule(Save_RuleName(i), g->rule[i]);
    Engine_ShareNaturals();                         /* the _pre services read them */
    memcpy(L.saves, g->levels, sizeof L.saves);
    L.respawn = g->respawn;
    memset(g->levels, 0, sizeof g->levels);
    memset(&g->respawn, 0, sizeof g->respawn);
    if (!enter_level(w, pool, g->current->name, g->from, g->current))
        return 0;
    L.disconnected = 0;
    player_restore(pool, g);
    memcpy(w->vm.globals, g->globals, sizeof w->vm.globals);
    *EnginePlayers_Pdd() = g->pdd;
    pdd_shut();
    Hud_PddReset();
    p->powers = g->powers;
    p->flags = g->playerFlags;
    p->enterTime = g->enterTime;
    p->score = g->score;
    EnginePlayers_Resume(g->cameraTarget, g->song);
    World_SeedRand(g->randSeed);
    return 1;
}

/* `savegame`, 0x472c30. */
static void do_save(World *w, EntityPool *pool)
{
    SaveGame  *g;
    SaveResult r;

    (void)World_RunService(w, 0, "saving_pre");     /* leaves vehicles, drops item effects */
    if (live(pool, Engine_FindPlayerSlot()) == NULL)
        return;
    g = game_capture(w, pool);
    if (g == NULL) {
        tell("Game not saved: out of memory");
        return;
    }
    strncpy(g->description, L.description, sizeof g->description - 1u);
    r = Save_Write(L.saveSlot, g, w->object);
    game_drop(g);
    if (r == SAVE_OK) {
        char line[SAVE_DESC_MAX + 16] = "Game '";       /* 0x517d9c */

        strncat(line, L.description, SAVE_DESC_MAX);
        strncat(line, "' Saved", 8u);
        tell(line);
    } else {
        tell("Game not saved:");
        tell(Save_ResultText(r));
    }
}

static void load_failed(SaveResult r)
{
    if (r == SAVE_NOT_FOUND) {
        tell(L.slot == SAVE_SLOT_QUICK ? "'Quicksave' Not Found" : "Saved game not found");
    } else {
        tell("Couldn't load game:");
        tell(Save_ResultText(r));
    }
}

/* `loadgame`, 0x473670. The running game is kept until the loaded one stands: a map that
 * turns out to be unusable can only be found out by loading it over the current one. */
static void do_load(World *w, EntityPool *pool)
{
    SaveGame  *g = NULL, *old = NULL;
    SaveResult r = Save_Read(L.slot, w->object, pool, &g);
    int        i, menu = Menu_IsOpen();

    if (r == SAVE_OK && !EnginePlayers_LevelAvailable(g->current->name))
        r = SAVE_WRONG_VERSION;
    if (r == SAVE_OK && !L.disconnected && live(pool, Engine_FindPlayerSlot()) != NULL &&
        (old = game_capture(w, pool)) == NULL)
        r = SAVE_NO_MEMORY;
    if (r != SAVE_OK) {
        Save_GameFree(g);
        if (L.disconnected)
            stop_playing();             /* there is only the menu to go back to */
        load_failed(r);
        return;
    }
    if (old != NULL) {
        (void)World_RunService(w, 0, "loading_pre");
        for (i = 0; i < SAVE_LEVELS_MAX; i++) {
            if (old->levels[i] == NULL)
                Save_LevelFree(L.saves[i]);         /* an older state of this level */
            L.saves[i] = NULL;
        }
        memset(&L.respawn, 0, sizeof L.respawn);
    } else {
        saves_forget();
    }
    if (game_install(w, pool, g)) {
        if (Menu_IsOpen())
            Menu_Close();
        note("loaded ", Engine_LevelName());
    } else {
        saves_forget();
        if (old != NULL && game_install(w, pool, old) && !menu)
            Menu_Close();               /* swap_map had opened it */
        tell("Couldn't load saved map");            /* 0x517c40 */
    }
    Save_GameFree(old);
    Save_GameFree(g);
}

void EngineLevel_Save(int slot, const char *description)
{
    if (Engine_Map() == NULL || L.disconnected || Engine_FindPlayerSlot() < 0) {
        PAL_Log("No game server!");             /* 0x473a80 */
        return;
    }
    if (L.net.type != 0) {
        tell("No saved games in a network game");
        return;
    }
    if (slot < SAVE_SLOT_FIRST || slot > SAVE_SLOT_QUICK) {
        PAL_Log("LEVEL: no such save slot");
        return;
    }
    L.saving = 1;
    L.saveSlot = slot;
    memset(L.description, 0, sizeof L.description);
    strncpy(L.description, description, sizeof L.description - 1u);
}

void EngineLevel_Load(int slot)
{
    if (L.request != REQ_NONE) {        /* the accepted exit, `map` or `reload` stands */
        PAL_Log("LEVEL: a level change is under way, not loading");
        return;
    }
    if (L.net.type != 0 && !L.disconnected) {
        tell("No saved games in a network game");
        return;
    }
    EngineUpdate_LevelComes();
    L.request = REQ_LOAD;
    L.slot = slot;
}

/* ---- a game at another machine (engine_net.c) -------------------------------- */

int EngineLevel_Follow(const char *mapName, int type)
{
    World *w = Engine_World();

    saves_forget();
    text_clear();
    L.request = REQ_NONE;
    L.saving = 0;
    L.state = ENGINE_LEVEL_RUNNING;
    EnginePlayers_PddReset();
    Hud_PddReset();
    if (w == NULL || !swap_map(w, mapName))
        return 0;
    memset(&L.net, 0, sizeof L.net);
    L.net.type = type;
    L.disconnected = 0;
    L.client = 1;
    if (Menu_IsOpen())
        Menu_Close();
    return 1;
}

void EngineLevel_FollowState(EngineLevelState state, int chooser, const int *levels, int count)
{
    if (!L.client)
        return;
    if (state == ENGINE_LEVEL_ENDED) {
        ended();
    } else if (state == ENGINE_LEVEL_CHOICE) {
        EngineLevel_OfferTo(chooser, levels, count);
    } else if (L.state != ENGINE_LEVEL_RUNNING) {
        L.state = ENGINE_LEVEL_RUNNING;
        text_clear();
    }
}

void EngineLevel_FollowNoMore(void)
{
    static const EngineNetRules one;

    if (!L.client)
        return;
    L.client = 0;
    L.net = one;
    L.disconnected = 1;
    L.state = ENGINE_LEVEL_RUNNING;
    text_clear();
}

int EngineLevel_Asked(const int **levels, int *count)
{
    if (L.state != ENGINE_LEVEL_CHOICE)
        return -1;
    *levels = L.choice;
    *count = L.choices;
    return L.chooser;
}

const EngineNetRules *EngineLevel_NetRules(void) { return &L.net; }
double EngineLevel_EndedAt(void) { return L.endedAt; }
int EngineLevel_Choosing(void) { return L.request == REQ_NONE && (L.state == ENGINE_LEVEL_GOTO || (L.state == ENGINE_LEVEL_CHOICE && chooses())); }
double EngineLevel_AskedFor(void) { return Engine_TotalTime() - L.askedAt; }

int EngineLevel_InGame(void) { return Engine_Map() != NULL && !L.disconnected; }

void EngineLevel_Frame(void)
{
    World      *w = Engine_World();
    EntityPool *pool = Engine_EntityPool();
    Request     req = L.request;
    char        target[NAME_CAP];

    EnginePlayers_Frame((float)Engine_FrameTime());
    if (w == NULL || pool == NULL || w->msg.running)
        return;
    choice_wait();
    if (L.net.type != 0 && !L.client && L.request == REQ_MAP && L.next.type == 0)
        EngineNet_PlayAlone();          /* those who have joined are told, not left standing */
    if (L.client) {                     /* the levels change at the host; a game of one's own ends this one */
        if (req == REQ_NONE)
            return;
        if (req == REQ_WARP || req == REQ_RELOAD) {
            L.request = REQ_NONE;
            return;
        }
        EngineNet_Stop();
    }
    if (L.disconnected && L.net.type != 0 && req != REQ_MAP) {      /* the network game is over; not while a script runs */
        static const EngineNetRules one;

        L.next = one;
        rules_apply(w, &one);
    }
    if (L.saving) {                     /* before the level is left, and with the offer of */
        L.saving = 0;                   /* an exit still on screen */
        do_save(w, pool);
    }
    /* Leaving the menu after a game ended starts the next one. */
    if (req == REQ_NONE && L.disconnected && !Menu_IsOpen() && !Engine_FlicLooping()) {
        EngineLevel_NewGame();
        req = L.request;
    }
    if (req == REQ_NONE) {
        if (L.respawn.level == NULL && L.net.type == 0 && Engine_Map() != NULL && !L.disconnected &&
            Engine_FindPlayerSlot() >= 0)
            respawn_take(w, pool);      /* PD-EL3: the level the engine booted into */
        return;
    }
    memcpy(target, L.target, sizeof target);
    L.request = REQ_NONE;
    if (req == REQ_LOAD) {
        text_clear();
        L.state = ENGINE_LEVEL_RUNNING;
        do_load(w, pool);
        return;
    }
    L.state = ENGINE_LEVEL_RUNNING;
    text_clear();
    if (req == REQ_WARP)
        do_warp(w, pool, target);
    else if (req == REQ_MAP)
        do_map(w, pool, target);
    else
        do_reload(w, pool);
}

/* ---- exits ----------------------------------------------------------------- */

EngineLevelState EngineLevel_State(void) { return L.state; }

int EngineLevel_IsFrozen(void)
{
    return at_exit() || L.state == ENGINE_LEVEL_ENDED || L.disconnected || L.request != REQ_NONE;
}

static void request(Request req, const char *name)
{
    EngineUpdate_LevelComes();
    L.request = req;
    copy_name(L.target, name);
}

void EngineLevel_OfferChoice(const int *levels, int count) { EngineLevel_OfferTo(EnginePlayers_Local(), levels, count); }

void EngineLevel_Answer(int player, int level)
{
    int i;

    if (L.state != ENGINE_LEVEL_CHOICE || player != L.chooser || player == EnginePlayers_Local() || L.request != REQ_NONE)
        return;                         /* the first answer counts */
    for (i = 0; i < L.choices; i++)
        if (L.choice[i] == level) {
            L.selected = i;
            EngineLevel_Accept();
            return;
        }
    EngineLevel_Cancel();
}

void EngineLevel_PlayerGone(int player) { EngineLevel_Answer(player, -1); }

void EngineLevel_OfferTo(int player, const int *levels, int count)
{
    int         valid[CHOICES_MAX] = { 0 }, i, n = 0;
    const char *name;

    for (i = 0; i < count && n < CHOICES_MAX; i++) {
        name = World_LevelName(levels[i]);      /* level 0 is "" */
        if (name != NULL && name[0] != '\0')
            valid[n++] = levels[i];
    }
    if (n == 0 || player < 0 || player >= ENGINE_PLAYERS_MAX || has_stayed(player))
        return;                         /* an offer already on screen stays */
    L.askedAt = Engine_TotalTime();
    L.chooser = player;
    memcpy(L.choice, valid, sizeof L.choice);
    L.choices = n;
    L.selected = L.choices - 1;
    L.state = ENGINE_LEVEL_CHOICE;
    text_show();
}

void EngineLevel_OfferGoto(const char *mapName)
{
    if (has_stayed(EnginePlayers_Local()))
        return;
    copy_name(L.target, mapName);
    L.choice[0] = World_LevelForName(L.target);
    L.choices = L.choice[0] > 0;        /* one: the area map shows the way there as well */
    L.selected = 0;
    L.askedAt = Engine_TotalTime();
    L.state = ENGINE_LEVEL_GOTO;
    text_show();
}

void EngineLevel_Accept(void)
{
    if (L.request != REQ_NONE)
        return;
    if (L.client && at_exit()) {
        const int level = L.choice[L.selected];

        L.state = ENGINE_LEVEL_RUNNING;
        text_clear();
        EngineNet_Answer(level);
        return;
    }
    if (L.state == ENGINE_LEVEL_CHOICE)
        request(REQ_WARP, World_LevelName(L.choice[L.selected]));
    else if (L.state == ENGINE_LEVEL_GOTO)
        L.request = REQ_WARP;               /* target is already set */
}

void EngineLevel_Cancel(void)
{
    if (!at_exit() || L.request != REQ_NONE)
        return;
    if (L.client)
        EngineNet_Answer(-1);
    L.state = ENGINE_LEVEL_RUNNING;
    EnginePlayers_Pdd()->openSection = -1;
    text_clear();
}

void EngineLevel_Select(int delta)
{
    if (L.state != ENGINE_LEVEL_CHOICE)
        return;
    L.selected = ((L.selected + delta) % L.choices + L.choices) % L.choices;
    text_show();
}

int EngineLevel_Choices(const int **levels, int *selected)
{
    if (L.state != ENGINE_LEVEL_GOTO && (L.state != ENGINE_LEVEL_CHOICE || !chooses()))
        return 0;
    *levels = L.choice;
    *selected = L.selected;
    return L.choices;
}

int EngineLevel_Selected(void)
{
    return L.state == ENGINE_LEVEL_CHOICE && chooses() ? L.choice[L.selected] : -1;
}

int EngineLevel_MenuAction(int action)
{
    if (L.state == ENGINE_LEVEL_ENDED) {                /* the scores stay for two seconds at least */
        if ((action == INPUT_MENU_BACK || (action == INPUT_MENU_ACTIVATE && !L.client)) &&
            Engine_TotalTime() > L.endedAt + 2.0)       /* who has joined stays for the next one, unless he goes back */
            stop_playing();
        return 1;
    }
    if (!at_exit())
        return 0;
    if (L.state == ENGINE_LEVEL_CHOICE && !chooses())
        return 1;
    if (action == INPUT_MENU_UP || action == INPUT_MENU_LEFT)
        EngineLevel_Select(-1);
    else if (action == INPUT_MENU_DOWN || action == INPUT_MENU_RIGHT)
        EngineLevel_Select(1);
    else if (action == INPUT_MENU_ACTIVATE)
        EngineLevel_Accept();
    else if (action == INPUT_MENU_BACK)
        EngineLevel_Cancel();
    return 1;
}

static void next_is_for_one(void) { memset(&L.next, 0, sizeof L.next); }

void EngineLevel_NewGame(void)
{
    next_is_for_one();
    request(REQ_MAP, EnginePlayers_LevelAvailable(FIRST_LEVEL) ? FIRST_LEVEL
                                                               : Engine_LevelName());
}

/* ---- console --------------------------------------------------------------- */

static void cmd_warpto(int argc, char **argv)
{
    if (argc < 2)
        return;
    if (Engine_Map() == NULL || L.disconnected)
        PAL_Log("Must be in a level already to warp");
    else
        request(REQ_WARP, argv[1]);
}

static void cmd_map(int argc, char **argv)
{
    if (argc < 2)
        PAL_Log("usage:  MAP <mapname>");
    else {
        next_is_for_one();
        request(REQ_MAP, argv[1]);
    }
}

static void cmd_hostmap(int argc, char **argv)
{
    EngineNetRules r;

    EngineLevel_NetDefaults(&r, argc > 2 && argv[2][0] >= '1' && argv[2][0] <= '6' ? argv[2][0] - '0' : 1);
    if (argc > 3) r.scoreLimit = (float)strtod(argv[3], NULL);
    if (argc > 4) r.timeLimit = (float)strtod(argv[4], NULL);
    if (argc < 2)
        PAL_Log("usage:  HOSTMAP <mapname> [type 1..6] [score limit] [minutes]");
    else if (!EngineLevel_HostGame(argv[1], &r))
        PAL_Log("Not a map for this type of game");
}

static void cmd_reload(int argc, char **argv)
{
    (void)argc; (void)argv;
    if (Engine_Map() != NULL && !L.disconnected)
        L.request = REQ_RELOAD;
}

static void cmd_bots(int argc, char **argv)
{
    if (argc < 2)
        PAL_Log("usage:  BOTS <how many>");
    else
        EngineBots_Want(argv[1][0] >= '0' && argv[1][0] <= '9' && argv[1][1] == '\0' ? argv[1][0] - '0' : 0);
}

static int slot_arg(const char *s)
{
    return s[0] >= '0' && s[0] <= '9' && s[1] == '\0' ? s[0] - '0' : -1;
}

static void cmd_savegame(int argc, char **argv)
{
    char text[SAVE_DESC_MAX] = "";
    int  i;

    if (argc < 3) {
        PAL_Log("Usage:  savegame slot description");
        return;
    }
    for (i = 2; i < argc; i++) {
        if (i > 2)
            strncat(text, " ", sizeof text - strlen(text) - 1u);
        strncat(text, argv[i], sizeof text - strlen(text) - 1u);
    }
    EngineLevel_Save(slot_arg(argv[1]), text);
}

static void cmd_loadgame(int argc, char **argv)
{
    if (argc < 2)
        PAL_Log("Usage:  loadgame slot");
    else
        EngineLevel_Load(slot_arg(argv[1]));
}

static void cmd_quicksave(int argc, char **argv)
{
    (void)argc; (void)argv;
    EngineLevel_Save(SAVE_SLOT_QUICK, "Quicksave");
}

static void cmd_quickload(int argc, char **argv)
{
    (void)argc; (void)argv;
    EngineLevel_Load(SAVE_SLOT_QUICK);
}

static void cmd_disconnect(int argc, char **argv)
{
    (void)argc; (void)argv;
    PAL_Log("Disconnecting....");
    EngineNet_Cancel();
    stop_playing();
}

static void cmd_endingflics(int argc, char **argv)
{
    if (argc != 3 || !EngineLevel_SameName(argv[1], "wsb"))
        PAL_Log("usage:  endingflics <magicword> <flicsequence>");
    else if (argv[2][0] < '0' || argv[2][0] > '6' || argv[2][1] != '\0')
        PAL_Log("invalid flic sequence");
    else
        (void)PcodePrimsPlayer_StuffFlicSequence(argv[2][0] - '0');
}

static void cmd_queuedemoloop(int argc, char **argv)
{
    (void)argc; (void)argv;
    stop_playing();
    Engine_FlicDemoLoop();
}

static void cmd_con_off(int argc, char **argv)
{
    (void)argc; (void)argv;
    if (ConsoleUI_IsOpen()) {
        ConsoleUI_Close();
        Input_SetConsoleMode(0);
    }
}

static void cmd_midiunpause(int argc, char **argv)
{
    (void)argc; (void)argv;
    EnginePlayers_MusicPause(0);                /* 0x416590 */
}

void EngineLevel_Init(void)
{
    static const struct { const char *name; ConsoleCmdFn fn; } cmds[] = {
        { "WARPTO", cmd_warpto },             { "map", cmd_map },
        { "hostmap", cmd_hostmap },           { "bots", cmd_bots },
        { "reload", cmd_reload },             { "disconnect", cmd_disconnect },
        { "endingflics", cmd_endingflics },   { "queuedemoloop", cmd_queuedemoloop },
        { "con_off", cmd_con_off },           { "midiunpause", cmd_midiunpause },
        { "savegame", cmd_savegame },         { "loadgame", cmd_loadgame },
        { "quicksave", cmd_quicksave },       { "quickload", cmd_quickload },
        { "save", cmd_savegame },             { "load", cmd_loadgame }
    };
    size_t i;

    for (i = 0; i < sizeof cmds / sizeof cmds[0]; i++)
        if (Console_FindCommand(cmds[i].name) < 0)
            (void)Console_AddCommand(cmds[i].name, cmds[i].fn, 0);
    Engine_FlicInit();
    /* 0x4815e0 sets these for a single-player game. The registered default of
     * rule_monsters is 0, which makes every monster remove itself. */
    set_rule("rule_netgame", 0.0f);
    set_rule("rule_respawn", 0.0f);
    set_rule("rule_monsters", 1.0f);
    memset(&L.net, 0, sizeof L.net);
    next_is_for_one();
    L.chooser = 0;
    L.client = 0;
    L.stayed = -1;
    L.state = ENGINE_LEVEL_RUNNING;
    L.request = REQ_NONE;
    L.saving = 0;
    L.disconnected = 0;
}

void EngineLevel_Shutdown(void)
{
    Engine_FlicShutdown();
    saves_forget();
    L.state = ENGINE_LEVEL_RUNNING;
    L.request = REQ_NONE;
}
