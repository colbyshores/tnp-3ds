/*
 * engine_level_selftest.c — level exits, saves, reload and the player provider, driven
 * against the real packs with the whole engine linked except engine_main.c.
 *
 * Usage: engine_level_selftest TNP.VPK MAPS.VPK [tour]
 * `tour` also visits every level once and ticks it. Skips (exit 0) without packs.
 *
 * Provenance: original.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "config/config.h"
#include "console/console.h"
#include "engine_level.h"
#include "engine_players.h"
#include "../pal/common/mds_synth.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "hud/hud_effects.h"
#include "input/input.h"
#include "map/map.h"
#include "menu/menu.h"
#include "pcode/prims.h"
#include "resource/resource.h"
#include "world/world.h"
#include "world/world_effects.h"
#include "world/world_level.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static World      *W;
static EntityPool *P;

static int32_t gi(int slot, unsigned off)
{ int32_t v; memcpy(&v, (uint8_t *)Entity_At(P, slot) + off, 4); return v; }
static void si(int slot, unsigned off, int32_t v)
{ memcpy((uint8_t *)Entity_At(P, slot) + off, &v, 4); }
static float gf(int slot, unsigned off)
{ float v; memcpy(&v, (uint8_t *)Entity_At(P, slot) + off, 4); return v; }

/* The per-frame order the engine must use. */
static void frames(int n)
{
    while (n-- > 0) {
        EngineLevel_Frame();
        if (!EngineLevel_IsFrozen()) {
            Engine_RunPlayerThink(1.0f / 60.0f);
            World_Tick(W, 1.0f / 60.0f);
            WorldEffects_Tick(1.0f / 60.0f);
        }
    }
}

static int players_live(void)
{
    int i, n = 0;
    for (i = 0; i < ENTITY_MAX_SLOTS; i++)
        n += Entity_IsLive(P, i) && ((uint32_t)gi(i, 0x11c) & 0x04000000u) != 0u;
    return n;
}

static int chain(int player, unsigned next, int *bad)
{
    int n = 0, at = gi(player, next);

    for (; at >= 0 && at < ENTITY_MAX_SLOTS && n < 64; n++, at = gi(at, next))
        *bad += !Entity_IsLive(P, at) || gi(at, 0x24) != player;
    return n;
}

/* Run an exit routine as if the player had touched it. */
static void run_exit(const char *routine)
{
    const ObjectEntry *r = Object_FindRoutine(W->object, routine);
    int rc;

    CHECK(r != NULL);
    if (r == NULL)
        return;
    (void)World_SetNatural(W, "AMsgParm2", (float)Engine_FindPlayerSlot());
    (void)World_SetNatural(W, "rule_netgame", 0.0f);
    W->vm.sp = 0; W->vm.fault = 0; W->vm.localsBase = 0;
    PcodeVm_SetSelf(&W->vm, Entity_VMSelf(P, 0), 1);
    rc = PcodeVm_Execute(&W->vm, W->object->code, W->object->codeSize,
                         (size_t)r->codeAddr - OBJECT_HEADER_SIZE + 2u);
    CHECK(rc == 0);
}

/* The player stands on a start spot of this map keyed to `from`. */
static int on_spot_from(const char *from)
{
    const Map *m = Engine_Map();
    int        p = Engine_FindPlayerSlot();
    uint32_t   i;
    int        k;

    for (i = 0; p >= 0 && i < m->worldActorCount; i++) {
        const MapWorldActor *a = &m->worldActors[i];
        int spot = 0, match = 0;

        for (k = 0; k < a->kvCount; k++) {
            const MapKeyValuePair *kv = &m->kvpairs[a->kvIndices[k]];
            char key[33] = "", val[33] = "";
            memcpy(key, kv->key, 32); memcpy(val, kv->value, 32);
            spot  |= EngineLevel_SameName(key, "actortype") && EngineLevel_SameName(val, "startspot");
            match |= EngineLevel_SameName(key, "fromlevel") && EngineLevel_SameName(val, from);
        }
        if (spot && match && gf(p, 0x68) == a->origin[0] && gf(p, 0x6c) == a->origin[1])
            return 1;
    }
    return 0;
}

static int plain_face(const Map *m)          /* a face no brush owns */
{
    uint32_t f, i;
    for (f = 0; f < m->faceCount; f++) {
        for (i = 0; i < m->polyobjCount; i++)
            if ((int)f >= m->polyobjs[i].startFace &&
                (int)f < m->polyobjs[i].startFace + m->polyobjs[i].faceCount)
                break;
        if (i == m->polyobjCount)
            return (int)f;
    }
    return -1;
}

static int witness(void)                     /* a live actor that is not the player */
{
    int i;
    for (i = 40; i < ENTITY_MAX_SLOTS; i++)
        if (Entity_IsLive(P, i) && gi(i, 0x60) > 0 && i != Engine_FindPlayerSlot() &&
            ((uint32_t)gi(i, 0x11c) & (0x40008000u | 0x20000000u)) == 0u &&
            gi(i, 0x24) != Engine_FindPlayerSlot())
            return i;
    return -1;
}

static void test_exit_and_return(void)
{
    int      p = Engine_FindPlayerSlot(), who, face, bad = 0, n[3], sel, i;
    uint32_t flags;
    uint16_t tex;
    float    left, t;

    CHECK(p >= 0 && players_live() == 1 && EnginePlayers_Table()->p[0].entity == p);
    frames(30);
    p = Engine_FindPlayerSlot();
    n[0] = chain(p, 0x138, &bad); n[1] = chain(p, 0x140, &bad); n[2] = chain(p, 0x148, &bad);
    printf("  player slot %d carries %d items, %d weapons, %d subactors\n", p, n[0], n[1], n[2]);
    CHECK(n[0] + n[1] > 0);
    sel = gi(p, 0x144) >= 0 ? gi(gi(p, 0x144), 0x58) : -1;

    /* Offer, refuse, offer, accept. */
    run_exit("Exit_Company_Prison");
    CHECK(EngineLevel_State() == ENGINE_LEVEL_GOTO && EngineLevel_IsFrozen());
    CHECK(Hud_Effects_CenterprintCount() == 2);
    CHECK(strstr(Hud_Effects_CenterprintLine(1)->text, "Bradley") != NULL);
    t = World_Time(W);
    frames(5);
    CHECK(World_Time(W) == t && Hud_Effects_CenterprintCount() == 2);
    {                                                     /* the way there is on the area map, and fire goes, but not at once */
        const int *to;
        int        which = -1;

        CHECK(EngineLevel_Choosing() && EngineLevel_Choices(&to, &which) == 1 && which == 0 &&
              EngineLevel_SameName(World_LevelName(to[0]), "PRISON"));
        CHECK(EngineLevel_AskedFor() < 0.5);
        Engine_HandleKey(PAL_KEY_LCTRL, 1); Engine_HandleKey(PAL_KEY_LCTRL, 0);
        Engine_HandleKey(PAL_KEY_ENTER, 1); Engine_HandleKey(PAL_KEY_ENTER, 0);
        Engine_HandleKey(PAL_KEY_SPACE, 1); Engine_HandleKey(PAL_KEY_SPACE, 0);
        Engine_HandleKey(PAL_KEY_ESCAPE, 1); Engine_HandleKey(PAL_KEY_ESCAPE, 0);
        CHECK(Input_TakeMenuAction() == INPUT_MENU_NONE && !Menu_IsOpen());
    }
    CHECK(EngineLevel_MenuAction(INPUT_MENU_BACK) == 1);
    CHECK(!EngineLevel_Choosing());
    CHECK(!EngineLevel_IsFrozen() && Hud_Effects_CenterprintCount() == 0);
    CHECK(EngineLevel_MenuAction(INPUT_MENU_ACTIVATE) == 0);
    frames(1);
    CHECK(World_Time(W) > t && EngineLevel_SameName(Engine_LevelName(), "COMPANY"));

    who = witness();
    face = plain_face(Engine_Map());
    CHECK(who >= 0 && face >= 0);
    si(who, 0x3c, 0x1234567);
    W->vm.globals[200].tag = PCV_INT; W->vm.globals[200].v.i = 77;
    si(p, 0xec, 123);
    si(p, 0x170, 5);                                      /* the leave service zeroes it */
    EnginePlayers_Pdd()->notes.count = 1; EnginePlayers_Pdd()->notes.page[0] = 1;
    Engine_Map()->faces[face].flags ^= 0x00000100u;
    Engine_Map()->faces[face].textureId ^= 1u;
    flags = Engine_Map()->faces[face].flags;
    tex = Engine_Map()->faces[face].textureId;
    CHECK(World_PostMessage(W, who, 6, 1, 2, 3, 4) == 1);
    left = World_Time(W);

    run_exit("Exit_Company_Prison");
    EnginePlayers_Pdd()->openSection = ENGINE_PDD_MAPS;           /* as `transition` does */
    (void)EngineLevel_MenuAction(INPUT_MENU_ACTIVATE);
    CHECK(EngineLevel_SameName(Engine_LevelName(), "COMPANY"));   /* not before Frame */
    EngineLevel_Frame();
    CHECK(EnginePlayers_Pdd()->openSection == -1);                /* shut in the new level */
    p = Engine_FindPlayerSlot();
    CHECK(EngineLevel_SameName(Engine_LevelName(), "PRISON") && !EngineLevel_IsFrozen());
    CHECK(p >= 0 && players_live() == 1 && EnginePlayers_Table()->p[0].entity == p);
    CHECK(gi(p, 0xec) == 123 && gi(p, 0x24) == -1 && gi(p, 0x170) == 0);
    CHECK(on_spot_from("company"));
    CHECK(W->vm.globals[200].v.i == 77);
    CHECK(World_Time(W) == left);
    bad = 0;
    for (i = 0; i < 3; i++)
        CHECK(chain(p, 0x138u + 8u * (unsigned)i, &bad) == n[i]);
    CHECK(bad == 0);
    CHECK((gi(p, 0x144) >= 0 ? gi(gi(p, 0x144), 0x58) : -1) == sel);
    frames(60);
    CHECK(World_Time(W) > left);

    /* Back again: the level is as it was left. */
    p = Engine_FindPlayerSlot();
    si(p, 0xec, 99);
    Console_StuffCmd("WARPTO company", 0);
    EngineLevel_Frame();
    p = Engine_FindPlayerSlot();
    CHECK(EngineLevel_SameName(Engine_LevelName(), "COMPANY"));
    CHECK(World_Time(W) == left);
    CHECK(Entity_IsLive(P, who) && gi(who, 0x3c) == 0x1234567);
    i = gi(who, 0x1ac) & 0xffff;                          /* its message still waits */
    CHECK(i > 0 && i < WORLD_MSG_MAX && W->msg.pool[i].type == 6 && W->msg.pool[i].p[3] == 4);
    CHECK(Engine_Map()->faces[face].flags == flags &&
          Engine_Map()->faces[face].textureId == tex);
    CHECK(players_live() == 1 && gi(p, 0xec) == 99);
    CHECK(on_spot_from("start"));                         /* COMPANY has none for PRISON */
    CHECK(EntityPool_LiveCount(P) > 0);
    for (i = 0, bad = 0; i < ENTITY_MAX_SLOTS; i++)
        bad += Entity_IsLive(P, i);
    CHECK((uint32_t)bad == EntityPool_LiveCount(P));

    /* Die here: back to the moment of arrival. */
    frames(20);
    p = Engine_FindPlayerSlot();
    si(p, 0xec, 0);
    W->vm.globals[200].v.i = 5;
    EnginePlayers_Pdd()->notes.count = 0;
    Console_StuffCmd("reload", 0);
    CHECK(EngineLevel_IsFrozen());
    EngineLevel_Frame();
    p = Engine_FindPlayerSlot();
    CHECK(p >= 0 && gi(p, 0xec) == 99 && players_live() == 1);
    CHECK(W->vm.globals[200].v.i == 77 && World_Time(W) == left);
    CHECK(EnginePlayers_Pdd()->notes.count > 0);
    CHECK(EngineLevel_SameName(Engine_LevelName(), "COMPANY"));
    CHECK(gi(who, 0x3c) == 0x1234567);
    frames(30);
    CHECK(Entity_IsLive(P, Engine_FindPlayerSlot()));

    Console_StuffCmd("WARPTO nosuch", 0);
    EngineLevel_Frame();
    CHECK(EngineLevel_SameName(Engine_LevelName(), "COMPANY") && !EngineLevel_IsFrozen());
}

#define LINKED 0x4000u                       /* in the actor grid */

static int first_actor(int (*ok)(int))
{
    int i;
    for (i = 40; i < ENTITY_MAX_SLOTS; i++)
        if (Entity_IsLive(P, i) && ok(i))
            return i;
    return -1;
}

static int is_linked_plain(int i)
{ return ((uint32_t)gi(i, 0x11c) & (LINKED | 0x60008000u)) == LINKED && gi(i, 0x24) < 0; }

static int spare_plain(int i) { return is_linked_plain(i) && i != witness(); }

static int processes(int *dead)
{
    int i, n = 0;
    for (i = 0; i < WORLD_COROUTINE_MAX; i++) {
        int o = W->msg.co[i].owner;
        n += o != 0;
        *dead += o != 0 && (!Entity_IsLive(P, o - 1) || gi(o - 1, 0x1b0) != i + 1);
    }
    return n;
}

/* 0x473b00 links what was linked and leaves alone what a script had taken out. */
/* What the player carries: how many, and how many of those are in the grid. */
static int carried(int *linked)
{
    static const unsigned chain[2] = { 0x140, 0x138 };
    int                   c, n = 0, s;

    *linked = 0;
    for (c = 0; c < 2; c++)
        for (s = gi(Engine_FindPlayerSlot(), chain[c]); s >= 0 && n < 100; s = gi(s, chain[c]), n++)
            *linked += ((uint32_t)gi(s, 0x11c) & LINKED) != 0u;
    return n;
}

static void test_return_grid(void)
{
    PcodePrim *un = PcodePrims_FindByName("unlinkActor");
    PcodeValue a, ret;
    int        in = first_actor(is_linked_plain), out, dead = 0, n, was, now;

    si(in, 0x3c, 0x7777);
    out = first_actor(spare_plain) == in ? -1 : first_actor(spare_plain);
    if (out < 0) {
        int i;
        for (i = in + 1; i < ENTITY_MAX_SLOTS && !(Entity_IsLive(P, i) && is_linked_plain(i)); i++)
            ;
        out = i;
    }
    CHECK(in >= 0 && out < ENTITY_MAX_SLOTS && in != out);
    memset(&a, 0, sizeof a);
    a.tag = (uint8_t)PCV_ENTITY; a.v.i = out;
    CHECK(PcodePrim_Call(un, &W->vm, &a, 1, &ret) == 0);
    WorldEffects_Tick(0.0f);
    CHECK(((uint32_t)gi(out, 0x11c) & LINKED) == 0u);
    n = carried(&was);
    Console_StuffCmd("WARPTO zoo", 0);
    EngineLevel_Frame();
    WorldEffects_Tick(1.0f / 60.0f);
    CHECK(n > was && carried(&now) == n && now == was);     /* 0x474b10: out stays out */
    CHECK(((uint32_t)gi(Engine_FindPlayerSlot(), 0x11c) & LINKED) != 0u);

    {   /* The way back creates nothing: no spawn service runs a second time. */
        uint32_t before = W->stats.runs;
        Console_StuffCmd("WARPTO company", 0);
        EngineLevel_Frame();
        CHECK(W->stats.runs - before < 60u);
        printf("  return to a saved level: %u script runs\n", (unsigned)(W->stats.runs - before));
    }
    WorldEffects_Tick(1.0f / 60.0f);
    CHECK(((uint32_t)gi(in, 0x11c) & LINKED) != 0u);
    CHECK(((uint32_t)gi(out, 0x11c) & LINKED) == 0u);
    (void)processes(&dead);
    CHECK(dead == 0);
    frames(5);
}

/* The level flag itself: no actors, but the start spots. */
static void test_no_actors_flag(void)
{
    static World    saved;                  /* large */
    static EntityPool pool;
    WorldLevelStats full, none;

    saved = *W; pool = *P;
    EntityPool_Init(P);
    (void)World_SpawnLevelEx(W, Engine_Map(), P, "COMPANY", "", WORLD_SPAWN_NO_POST |
                             WORLD_SPAWN_NO_ACTORS, &none);
    CHECK(none.spawned == 0 && EntityPool_LiveCount(P) == 0 && none.startSpots > 0);
    CHECK(none.services <= 2);              /* the two _pre services */
    EntityPool_Init(P);
    (void)World_SpawnLevelEx(W, Engine_Map(), P, "COMPANY", "", WORLD_SPAWN_NO_POST, &full);
    CHECK(full.spawned > 200 && full.startSpots == none.startSpots);
    *P = pool; *W = saved;
}

static void test_destroy(void)
{
    int parent = witness(), child, dead = 0, i, h;
    PcodePrim *link = PcodePrims_FindByName("linkSubactor");
    PcodeValue a[2], ret;

    for (child = parent + 1; child < ENTITY_MAX_SLOTS && Entity_IsLive(P, child); child++)
        ;
    child = Entity_Spawn(P, gf(parent, 0x68), gf(parent, 0x6c), gf(parent, 0x70), 0, 0, 0);
    CHECK(child >= 0 && link != NULL);
    si(child, 0x60, gi(parent, 0x60));
    memset(a, 0, sizeof a);
    a[0].tag = a[1].tag = (uint8_t)PCV_ENTITY;
    a[0].v.i = parent; a[1].v.i = child;
    CHECK(PcodePrim_Call(link, &W->vm, a, 2, &ret) == 0 && gi(parent, 0x148) == child);
    CHECK(World_PostMessage(W, parent, 6, 0, 0, 0, 0) == 1);
    CHECK(World_PostMessage(W, child, 6, 0, 0, 0, 0) == 1);
    h = gi(child, 0x1ac) & 0xffff;
    for (i = 0; i < WORLD_COROUTINE_MAX && W->msg.co[i].owner != 0; i++)
        ;
    CHECK(i < WORLD_COROUTINE_MAX);
    W->msg.co[i].owner = parent + 1;
    si(parent, 0x1b0, i + 1);
    World_DestroyActor(W, P, parent);
    CHECK(!Entity_IsLive(P, parent) && !Entity_IsLive(P, child));   /* 0x402660 takes both */
    CHECK(W->msg.pool[h].next == 0 && W->msg.co[i].owner == 0);
    (void)processes(&dead);
    CHECK(dead == 0);
}

static void test_bad_offers(void)
{
    static const int good[3] = { 2, 3, 8 }, bad[2] = { 0, 99 };

    EngineLevel_OfferChoice(bad, 2);
    CHECK(EngineLevel_State() == ENGINE_LEVEL_RUNNING && !EngineLevel_IsFrozen());
    EngineLevel_OfferChoice(good, 3);
    EngineLevel_OfferChoice(bad, 2);        /* used to leave a choice of nothing */
    EngineLevel_Select(1);
    CHECK(EngineLevel_State() == ENGINE_LEVEL_CHOICE && EngineLevel_Selected() == 2);
    EngineLevel_Cancel();
}

/* With no level to start the menu comes back; the request is not repeated for ever. */
static void test_nothing_to_play(void)
{
    ConsoleCvar *mode = Console_FindVariable("rule_netgame");

    Console_StuffCmd("disconnect", 0);
    (void)Console_SetFloat(mode, 6.0f);
    Menu_Close();
    EngineLevel_Frame();
    CHECK(Menu_IsOpen());
    (void)Console_SetFloat(mode, 0.0f);
    Menu_Close();
    EngineLevel_Frame();
    CHECK(!Menu_IsOpen() && players_live() == 1);
    frames(5);
}

/* 0x7616: a dead player who presses USE gets `reload` from the scripts. */
static void test_die_and_go_on(void)
{
    PcodeValue a[4], ret;
    int        p = Engine_FindPlayerSlot(), i;
    int        hp = gi(p, 0xec);

    (void)a; (void)ret;
    si(p, 0xec, 1);
    si(p, 0x2c, 11);                        /* what KillCreature leaves behind */
    si(p, 0xec, 0);
    frames(10);
    CHECK(gi(Engine_FindPlayerSlot(), 0xec) == 0);
    Input_HandleKey(PAL_KEY_E, 1);
    for (i = 0; i < 10 && gi(Engine_FindPlayerSlot(), 0xec) == 0; i++) {
        Input_Frame(P, Engine_FindPlayerSlot(), 1.0f / 60.0f);
        (void)World_SetNatural(W, "p_CmdFlags", (float)Input_CommandFlags());
        frames(1);
    }
    Input_HandleKey(PAL_KEY_E, 0);
    CHECK(gi(Engine_FindPlayerSlot(), 0xec) == hp && players_live() == 1);
    frames(30);
    CHECK(gi(Engine_FindPlayerSlot(), 0xec) > 0);
}

static int menu_actions(void)
{
    int n = 0;
    while (Input_TakeMenuAction() != INPUT_MENU_NONE)
        n++;
    return n;
}

/* A held key arrives as press after press (SDL repeat): it acts once. */
static void test_held_keys(void)
{
    EnginePdd *pdd = EnginePlayers_Pdd();
    int        i;

    for (i = 0; i < 4; i++) Engine_HandleKey(PAL_KEY_P, 1);
    CHECK(pdd->openSection >= 0);
    Engine_HandleKey(PAL_KEY_P, 0);
    Engine_HandleKey(PAL_KEY_P, 1);
    CHECK(pdd->openSection == -1);
    Engine_HandleKey(PAL_KEY_P, 0);

    for (i = 0; i < 4; i++) Engine_HandleKey(PAL_KEY_ESCAPE, 1);
    CHECK(Menu_IsOpen() && menu_actions() == 0);
    Engine_HandleKey(PAL_KEY_ESCAPE, 0);

    Menu_Move(2); Menu_Activate();              /* Save Game */
    for (i = 0; i < 4; i++) Engine_HandleKey(PAL_KEY_ENTER, 1);
    CHECK(menu_actions() == 1);                 /* one Enter: the row opens for typing */
    Menu_Activate();
    for (i = 0; i < 4; i++) Engine_HandleKey(PAL_KEY_ENTER, 1);
    CHECK(Menu_Typing() && menu_actions() == 0);    /* and is not committed */
    Menu_Close();
    for (i = 0; i < 4; i++) Engine_HandleKey(PAL_KEY_ENTER, 1);
    Input_Frame(P, Engine_FindPlayerSlot(), 1.0f / 60.0f);
    CHECK((Input_CommandFlags() & INPUT_CMD_USE) == 0u);    /* nor held in the game */
    Engine_HandleKey(PAL_KEY_ENTER, 0);
    Engine_HandleKey(PAL_KEY_ENTER, 1);
    Input_Frame(P, Engine_FindPlayerSlot(), 1.0f / 60.0f);
    CHECK((Input_CommandFlags() & INPUT_CMD_USE) != 0u);
    Engine_HandleKey(PAL_KEY_ENTER, 0);

    Input_ClearMenuActions();
    Menu_Open();                                /* sliders and lists do repeat */
    for (i = 0; i < 4; i++) Engine_HandleKey(PAL_KEY_RIGHT, 1);
    CHECK(menu_actions() == 4);
    Engine_HandleKey(PAL_KEY_RIGHT, 0);
    Menu_Close();
    Input_ClearMenuActions();
}

/* `reload` goes through the level load that zeroes every score (0x4727c0 -> 0x479460);
 * nothing reads the one in respinfo back. The other player fields are not touched. */
static void test_reload_player_record(void)
{
    WorldPlayer *p = &EnginePlayers_Table()->p[0];

    p->score = 7; p->powers = 5u; p->team = 2;
    Console_StuffCmd("reload", 0);
    EngineLevel_Frame();
    CHECK(p->score == 0 && p->powers == 5u && p->team == 2);
    p->powers = 0u; p->team = 0;
}

static void test_choice(void)
{
    PcodePrim *t = PcodePrims_FindByName("transition");
    PcodeValue a[6], ret;
    int        i;

    memset(a, 0, sizeof a);
    a[0].tag = PCV_ENTITY; a[0].v.i = Engine_FindPlayerSlot();
    for (i = 1; i < 6; i++) { a[i].tag = PCV_INT; a[i].v.i = (int[]){ 0, 2, 3, 8, 0, 0 }[i]; }
    CHECK(t != NULL && PcodePrim_Call(t, &W->vm, a, 6, &ret) == 0);
    CHECK(EngineLevel_State() == ENGINE_LEVEL_CHOICE && EngineLevel_Selected() == 8);
    CHECK(EnginePlayers_Pdd()->openSection == ENGINE_PDD_MAPS);
    CHECK(Hud_Effects_CenterprintCount() == 4);
    CHECK(strncmp(Hud_Effects_CenterprintLine(3)->text, "> Hord", 6) == 0);
    EngineLevel_Select(1);  CHECK(EngineLevel_Selected() == 2);
    EngineLevel_Select(-1); CHECK(EngineLevel_Selected() == 8);
    (void)EngineLevel_MenuAction(INPUT_MENU_UP); CHECK(EngineLevel_Selected() == 3);
    CHECK(strncmp(Hud_Effects_CenterprintLine(2)->text, "> Crown", 7) == 0);
    EngineLevel_Cancel();
    CHECK(EngineLevel_State() == ENGINE_LEVEL_RUNNING && EnginePlayers_Pdd()->openSection == -1);
}

static void test_provider(void)
{
    WorldPlayers *t = EnginePlayers_Table();
    int           p = Engine_FindPlayerSlot();
    PcodePrim    *f;
    PcodeValue    a[3], ret;

    CHECK(EnginePlayers_LevelAvailable("COMPANY") && !EnginePlayers_LevelAvailable("NOPE"));
    /* The menu's table of the maps says what the maps say, and knows all of them. */
    {
        ConsoleCvar *mode = Console_FindVariable("rule_netgame");
        const float  was = Console_CvarValue(mode);
        int          game, i, n;

        for (game = 1; game <= 6; game++) {
            const char *name;
            int         have = 0;

            (void)Console_SetFloat(mode, (float)game);
            for (n = 0; (name = EnginePlayers_Arena(game, n)) != NULL; n++) CHECK(EnginePlayers_LevelAvailable(name));
            for (i = 1; i < WORLD_LEVEL_COUNT; i++) have += EnginePlayers_LevelAvailable(World_LevelName(i));
            have += EnginePlayers_LevelAvailable("KAW1") + EnginePlayers_LevelAvailable("KAW2") + EnginePlayers_LevelAvailable("KAW3");
            CHECK(n == have && n > 5);
        }
        CHECK(EnginePlayers_Arena(0, 0) == NULL && EnginePlayers_Arena(7, 0) == NULL);
        (void)Console_SetFloat(mode, was);
    }
    memset(a, 0, sizeof a);
    a[0].tag = PCV_ENTITY; a[0].v.i = p;
    a[1].tag = PCV_INT; a[1].v.i = 1;
    f = PcodePrims_FindByName("scorePoints");
    CHECK(f != NULL && PcodePrim_Call(f, &W->vm, a, 2, &ret) == 0 && t->p[0].score == 1);
    f = PcodePrims_FindByName("getPlayerName");
    CHECK(f != NULL && PcodePrim_Call(f, &W->vm, a, 1, &ret) == 0);
    CHECK(strcmp(Console_GetString("gString1", ""), t->p[0].name) == 0 && t->p[0].name[0]);
    a[1].v.i = witness(); a[1].tag = PCV_ENTITY;
    f = PcodePrims_FindByName("cameraTarget");
    CHECK(f != NULL && PcodePrim_Call(f, &W->vm, a, 2, &ret) == 0);
    CHECK(EnginePlayers_CameraTarget() == a[1].v.i);
    a[1].v.i = p;
    (void)PcodePrim_Call(f, &W->vm, a, 2, &ret);
    CHECK(EnginePlayers_CameraTarget() == -1);
}

static uint32_t be(const uint8_t *p, int n)
{ uint32_t v = 0; while (n-- > 0) v = v << 8 | *p++; return v; }

static void test_music(void)
{
    static const char *const song[] = { "COMPANY", "PRISON", "DOWNTOWN", "TRANSITM",
        "DISTRICT", "CATHEDRL", "BAMC", "MDEPOT", "MISCTRL", "SEWERS", "ZOO", "NUCLEAR",
        "CAMPUS", "RIVERWLK", "MALL", "LABS", "PROVING", "COLOSSUS", "DOME" };
    size_t         i;

    for (i = 0; i < sizeof song / sizeof song[0]; i++) {
        char     path[40];
        void    *mds = NULL;
        size_t   len = 0;

        snprintf(path, sizeof path, "MUSIC\\%s.MDS", song[i]);
        CHECK(Resource_LoadFile(path, &mds, &len) == RESOURCE_OK);
        if (mds == NULL)
            continue;
        {
            uint32_t notes = 0, bad = 1;
            CHECK(Mds_Scan(mds, len, &notes, &bad) > 60.0 && notes > 100 && bad == 0);
        }
        Resource_Free(mds);
    }
    CHECK(EnginePlayers_Song() >= 1);        /* company_pre asked for song 1 */
}

static void test_ending(void)
{
    W->vm.globals[200].tag = PCV_INT; W->vm.globals[200].v.i = 77;
    Menu_Close();
    Console_StuffCmd("wait;endingflics wsb 5", 0);
    Console_StuffCmd("wait;DISCONNECT", 0);
    CHECK(!Menu_IsOpen());
    Console_RunFrameCommands();
    CHECK(Menu_IsOpen() && EngineLevel_IsFrozen());
    EngineLevel_Frame();
    CHECK(Menu_IsOpen());                    /* waits for the player */
    Menu_Close();
    EngineLevel_Frame();
    CHECK(!Menu_IsOpen() && !EngineLevel_IsFrozen() && players_live() == 1);
    CHECK(EngineLevel_SameName(Engine_LevelName(), "COMPANY"));
    CHECK(W->vm.globals[200].v.i == 0);
    frames(10);
    Console_StuffCmd("WARPTO prison", 0);
    EngineLevel_Frame();
    CHECK(W->vm.globals[200].v.i == 0 && on_spot_from("company"));
}

static void test_cathedral(void)
{
    Console_StuffCmd("WARPTO cathedra", 0);
    frames(2);
    Console_StuffCmd("WARPTO transit", 0);
    EngineLevel_Frame();
    CHECK(EngineLevel_SameName(Engine_LevelName(), "TRANSIT") && on_spot_from("cathedral"));
}

static void tour(void)
{
    int n, r;

    for (r = 0; r < 2; r++) {
        for (n = 1; n < WORLD_LEVEL_COUNT; n++) {
            char cmd[48];
            uint32_t faults = World_FaultCount(W);

            if (!EnginePlayers_LevelAvailable(World_LevelName(n)))
                continue;
            snprintf(cmd, sizeof cmd, "WARPTO %s", World_LevelName(n));
            Console_StuffCmd(cmd, 0);
            frames(30);
            CHECK(EngineLevel_SameName(Engine_LevelName(), World_LevelName(n)));
            CHECK(players_live() == 1);
            printf("  tour %d %-8s live=%u faults=%u t=%.2f\n", r, Engine_LevelName(),
                   (unsigned)EntityPool_LiveCount(P), (unsigned)(World_FaultCount(W) - faults),
                   (double)World_Time(W));
        }
    }
}

/* A game started from the menu has no --map; its levels need their liquids all the same. */
static void test_liquids_without_map(char **args)
{
    Map     *m;
    uint32_t i;
    int      liquid = 0, walls = 0, wrong = 0, k;
    static char brush[1 << 16];

    CHECK(Config_Load(5, args) == CONFIG_OK && Engine_InitSubsystems() == ENGINE_OK);
    m = Map_Load("MAPS\\NUCLEAR.VBM");
    CHECK(m != NULL);
    for (i = 0; m != NULL && i < m->faceCount; i++)
        liquid += (Map_FaceAt(m, i)->flags & MAP_FF_LIQUID) != 0u;
    CHECK(liquid == 45);
    for (i = 0; m != NULL && i < m->polyobjCount; i++)
        for (k = 0; k < m->polyobjs[i].faceCount; k++)
            brush[m->polyobjs[i].startFace + k] = 1;
    for (i = 0; m != NULL && i < m->faceCount; i++) {       /* 0x496a10 and 0x498200 */
        const MapFace *f = Map_FaceAt(m, i);
        const int      wall = !brush[i] && fabsf(f->plane->normal[2]) < 0.0001f;

        walls += wall;
        wrong += wall != ((f->flags & MAP_FF_ISWALL) != 0u);
    }
    CHECK(walls > 1000 && wrong == 0);
    Map_Free(m);
    Engine_ShutdownSubsystems();
}

/* 0x401370: an actor is in the grid from its creation, at every level (0x4000). */
static void born_in_grid(void)
{
    const int p = Engine_FindPlayerSlot();
    const int s = Entity_Spawn(P, gf(p, 0x68), gf(p, 0x6c), gf(p, 0x70) + 300.0f, 0, 0, 0);

    CHECK(s >= 0 && Entity_HasFlag(Entity_At(P, s), ENTITY_FLAG_GRID_LINKED));
    if (s >= 0)
        World_DestroyActor(W, P, s);
}

int main(int argc, char **argv)
{
    char *args[] = { "t", "--vpk", "", "--vpk", "", "--map", "MAPS\\COMPANY.VBM", NULL };

    if (argc < 3) {
        printf("SKIP: no packs given\n");
        return 0;
    }
    args[2] = argv[1]; args[4] = argv[2];
    test_liquids_without_map(args);
    if (Config_Load(7, args) != CONFIG_OK || Engine_InitSubsystems() != ENGINE_OK)
        return 2;
    EngineLevel_Init();
    EnginePlayers_Init();
    W = Engine_World();
    P = Engine_EntityPool();
    CHECK(Engine_SpawnWorldEntities() > 0);
    EnginePlayers_OnPlayerSpawned(Engine_FindPlayerSlot());
    born_in_grid();
    test_music();
    test_exit_and_return();
    born_in_grid();                         /* the pool is a new one after a level change */
    test_return_grid();
    test_destroy();
    test_no_actors_flag();
    test_choice();
    test_bad_offers();
    test_provider();
    test_nothing_to_play();
    test_die_and_go_on();
    test_reload_player_record();
    test_held_keys();
    test_ending();
    test_cathedral();
    if (argc > 3)
        tour();
    EnginePlayers_Shutdown();
    EngineLevel_Shutdown();
    Engine_ShutdownSubsystems();
    printf("engine_level_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
