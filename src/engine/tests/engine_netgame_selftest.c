/*
 * engine_netgame_selftest.c — several players in one simulation, without a network: joining, commands, cameras,
 * shooting, scores, death and return, leaving, level changes, the limits, and one player alone again afterwards.
 * The whole engine is linked except engine_main.c.
 *
 * Usage: engine_netgame_selftest TNP.VPK MAPS.VPK. Skips (exit 0) without packs.
 *
 * Provenance: original.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "config/config.h"
#include "console/console.h"
#include "engine_bots.h"
#include "engine_camera.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "hud/hud_effects.h"
#include "hud/hud_scores.h"
#include "input/input.h"
#include "input/inventory.h"
#include "menu/menu.h"
#include "pcode/prims.h"
#include "pcode/prims_player.h"
#include "pcode/prims_query.h"
#include "world/world.h"
#include "world/world_effects.h"
#include "world/world_level.h"
#include "world/world_query.h"
#include "world/world_script.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static World      *W;
static EntityPool *P;

static int32_t gi(int slot, unsigned off)
{ int32_t v; memcpy(&v, (uint8_t *)Entity_At(P, slot) + off, 4); return v; }
static float gf(int slot, unsigned off)
{ float v; memcpy(&v, (uint8_t *)Entity_At(P, slot) + off, 4); return v; }
static const WorldPlayer *pl(int i) { return &EnginePlayers_Table()->p[i]; }
static int   ent(int i) { return pl(i)->entity; }
static float px(int i) { return gf(ent(i), 0x68); }
static float py(int i) { return gf(ent(i), 0x6c); }
static int   hp(int i) { return (int)Entity_Health(Entity_ConstAt(P, ent(i))); }
static void  frames(int n) { while (n-- > 0) Engine_Frame(); }

/* What went to the other machines. */
static struct { int text[ENGINE_PLAYERS_MAX + 1], welcome[ENGINE_PLAYERS_MAX + 1], score, scorePlayer, pdd, over, offers, music; } R;
static void on_text(void *u, int player, float time, int flags, int channel, const char *text)
{
    (void)u; (void)time; (void)flags; (void)channel;
    CHECK(player >= PRIMS_PLAYER_ALL && player < ENGINE_PLAYERS_MAX && player != EnginePlayers_Local());
    R.text[player + 1]++;
    R.welcome[player + 1] += strstr(text, "Kill at Will") != NULL;
}
static void on_score(void *u, int player, int score) { (void)u; R.score = score; R.scorePlayer = player; }
static void on_pdd(void *u, int player, int section) { (void)u; (void)section; R.pdd = player; }
static void on_over(void *u) { (void)u; R.over++; }
static void on_offer(void *u, int player, const int *levels, int n) { (void)u; (void)levels; R.offers += player * 10 + n; }
static void on_music(void *u, int song) { (void)u; (void)song; R.music++; }

static void host(const char *map, float score, float minutes)
{
    EngineNetRules r;

    EngineLevel_NetDefaults(&r, 1);
    r.scoreLimit = score;
    r.timeLimit = minutes;
    CHECK(EngineLevel_HostGame(map, &r));
    frames(1);
    CHECK(EngineLevel_NetGame() == 1 && Console_GetInt("rule_netgame", 0) == 1 && EngineLevel_InGame());
}

static float g_angle;
static void command(int i, float forward, float turn, unsigned flags)
{
    EngineCommand c;

    memset(&c, 0, sizeof c);
    c.forward = forward;
    c.turn = turn;
    c.flags = flags;
    c.angle = g_angle;
    EnginePlayers_SetCommand(i, &c);
}

static int prim(const char *name, int entity, int arg)
{
    PcodePrim *p = PcodePrims_FindByName(name);
    PcodeValue a[2], ret;

    memset(a, 0, sizeof a);
    a[0].tag = (uint8_t)PCV_ENTITY; a[0].v.i = entity;
    a[1].tag = (uint8_t)PCV_INT;    a[1].v.i = arg;
    return p != NULL && PcodePrim_Call(p, &W->vm, a, 2, &ret) == PCODE_PRIM_OK;
}

static void test_join(void)
{
    const char *why = "";
    int         i, k;

    CHECK(EnginePlayers_Join("Early", 0, 0, &why) == -1 && strcmp(why, "Can't join single play") == 0);
    host("KAW1", 0.0f, 0.0f);
    CHECK(ent(0) == Engine_FindPlayerSlot() && !EnginePlayers_Others() && W->playersThink == NULL);
    for (i = 1; i < 4; i++) {
        static const char *const n[4] = { "", "Ann", "Ben", "Cid" };

        CHECK(EnginePlayers_Join(n[i], 0, i == 3 ? 2 : 0, &why) == i && strcmp(pl(i)->name, n[i]) == 0 && pl(i)->netId == i + 1);
        CHECK(R.welcome[i + 1] == 1 && EnginePlayers_Handicap(i) == (i == 3 ? 2 : 0));
    }
    CHECK(R.welcome[0] == 0);                           /* each his own, nobody everybody's */
    frames(2);
    CHECK(EnginePlayers_Others() && W->playersThink == EnginePlayers_Think);
    for (i = 0; i < 4; i++) {
        CHECK(Entity_IsLive(P, ent(i)) && hp(i) > 0 && gi(ent(i), ENTITY_O_SPAWNER) == -1 - i);
        CHECK(EngineCamera_SlotOf(i) >= 0 && pl(i)->cameraEntity == EngineCamera_SlotOf(i));
        CHECK(gi(EngineCamera_SlotOf(i), 0x20) == ent(i));
        for (k = 0; k < i; k++) {
            CHECK(ent(i) != ent(k) && EngineCamera_SlotOf(i) != EngineCamera_SlotOf(k));
            CHECK(hypotf(px(i) - px(k), py(i) - py(k)) > 64.0f);
        }
    }
    CHECK(Engine_FindPlayerSlot() == ent(0) && EngineCamera_Slot() == EngineCamera_SlotOf(0));
}

/* Everybody does what he is told and nobody else does; the view follows. */
static void test_commands(void)
{
    float x[4], y[4], a[4], o[3], yaw, pitch, roll;
    int   i, k, weapon[4];

    frames(60);                                         /* everybody has landed */
    for (k = 1; k < 4; k++) {
        float most = 0.0f, d;

        for (i = 0; i < 4; i++) { x[i] = px(i); y[i] = py(i); a[i] = gf(ent(i), 0xa4); }
        for (i = 0; i < 24; i++) {                      /* there and back, whatever is in the way */
            command(k, i < 12 ? 1.0f : -1.0f, 0.0f, 0u);
            frames(1);
            d = hypotf(px(k) - x[k], py(k) - y[k]);
            most = d > most ? d : most;
        }
        CHECK(most > 12.0f);
        command(k, 0.0f, 0.25f, 0u);
        command(k, 0.0f, 0.25f, 0u);                    /* two before one frame add up */
        frames(3);
        d = remainderf(gf(ent(k), 0xa4) - a[k], 6.2831853f);
        CHECK(d > 0.1f && d <= 0.5f);                   /* a turn begins slowly: 0.22 of it */
        for (i = 0; i < 4; i++)
            CHECK(i == k || (hypotf(px(i) - x[i], py(i) - y[i]) < 1.0f && gf(ent(i), 0xa4) == a[i]));
        frames(20);
    }
    for (i = 0; i < 4; i++) {
        CHECK(EngineCamera_ViewOf(i, o, &yaw, &pitch, &roll) && hypotf(o[0] - px(i), o[1] - py(i)) < 400.0f && o[2] > gf(ent(i), 0x70));
        weapon[i] = gi(ent(i), 0x144);
    }
    CHECK(Inventory_Key(W, ent(2), INVENTORY_NEXT_WEAPON) >= 0);
    for (i = 0; i < 4; i++)
        CHECK(gi(ent(i), 0x144) == weapon[i] || i == 2);

    {   /* rubbish does no harm */
        EngineCommand c;

        memset(&c, 0xff, sizeof c);                     /* every float is not a number */
        c.impulse = 0;
        EnginePlayers_SetCommand(1, &c);
        frames(2);
        memset(&c, 0, sizeof c);
        c.forward = 1e30f; c.side = -INFINITY; c.turn = INFINITY; c.vertical = NAN;
        EnginePlayers_SetCommand(1, &c);
        frames(3);
        command(1, 0.0f, 0.0f, 0u);
        CHECK(isfinite(px(1)) && isfinite(gf(ent(1), 0xa4)) && fabsf(px(1)) < 8192.0f && W->stats.faults == 0u);
        EnginePlayers_SetCommand(99, &c);
        EnginePlayers_SetCommand(-1, &c);
        EnginePlayers_SetCommand(7, &c);
    }
    CHECK(prim("openPDD", ent(2), 1) && R.pdd == 2 && EnginePlayers_Pdd()->openSection == -1);
    CHECK(prim("openPDD", ent(0), 1) && R.pdd == 2 && EnginePlayers_Pdd()->openSection == 1);
    EnginePlayers_Pdd()->openSection = -1;
}

static void put(int i, float x, float y, float z)
{
    Entity_SetOrigin(Entity_At(P, ent(i)), x, y, z);
    WorldEffects_Relink(ent(i));                        /* bullets find him there */
}

/* Nothing is between the two places, and somebody fits there. */
static int room(int victim, float x, float y, float z, float a)
{
    const float     from[3] = { x, y, z + 28.0f }, to[3] = { x + 140.0f * cosf(a), y + 140.0f * sinf(a), z + 28.0f };
    const float     at[3] = { x + 110.0f * cosf(a), y + 110.0f * sinf(a), z + 1.0f };
    PcodeQueryTrace t;

    return WorldQuery_Trace(from, to, PCQ_MASK_FACES | PCQ_MASK_POLYOBJS, victim, &t) == 0 && WorldQuery_Blocked(victim, at) == 0;
}

/* One shoots another: at one of the start spots, in the first direction where both stand on the same floor. */
static void kill(int by, int victim)
{
    WorldStartSpot at;
    float          a;
    int            i, k, tries;

    for (tries = 0; tries < 8 && hp(victim) > 0; tries++) {
        (void)World_PickStartSpot(&at);
        for (i = 0; i < 16 && hp(victim) > 0; i++) {
            a = (float)i * 0.3926991f;
            if (!room(ent(victim), at.x, at.y, at.z, a))
                continue;
            put(by, at.x, at.y, at.z);
            put(victim, at.x + 110.0f * cosf(a), at.y + 110.0f * sinf(a), at.z + 1.0f);
            g_angle = a > 0.0f ? a : 6.2831853f;        /* he looks there at once */
            command(by, 0.0f, 0.0f, 0u);
            frames(8);
            CHECK(fabsf(remainderf(gf(ent(by), 0xa4) - a, 6.2831853f)) < 0.01f);
            if (fabsf(gf(ent(victim), 0x70) - gf(ent(by), 0x70)) > 8.0f || hypotf(px(by) - px(victim), py(by) - py(victim)) < 90.0f)
                continue;
            Entity_SetHealth(Entity_At(P, ent(victim)), 10);
            for (k = 0; k < 40 && hp(victim) > 0; k++) {
                command(by, 0.0f, 0.0f, k % 16 < 15 ? INPUT_CMD_ATTACK : INPUT_CMD_ATTACKUP);
                frames(1);
            }
        }
    }
    g_angle = 0.0f;
    command(by, 0.0f, 0.0f, 0u);
    CHECK(hp(victim) <= 0);
}

static void test_score_and_return(void)
{
    const int before = ent(2);
    float     x, y;
    int       i, alive[4];

    for (i = 0; i < 4; i++) alive[i] = hp(i);
    R.score = R.scorePlayer = -9;
    kill(1, 2);
    frames(5);
    CHECK(pl(1)->score == 1 && pl(0)->score == 0 && pl(2)->score == 0 && pl(3)->score == 0);
    CHECK(R.scorePlayer == 1 && R.score == 1);
    CHECK(hp(3) == alive[3] && hp(1) > 0);
    x = px(2); y = py(2);
    frames(90);
    CHECK(hp(2) <= 0);                                  /* he stays down until he says so */
    for (i = 0; i < 40 && hp(2) <= 0; i++) {
        command(2, 0.0f, 0.0f, i % 4 == 0 ? INPUT_CMD_USE : 0u);
        frames(1);
    }
    command(2, 0.0f, 0.0f, 0u);
    CHECK(hp(2) > 100 && ent(2) == before && hypotf(px(2) - x, py(2) - y) > 64.0f);
    frames(10);
    CHECK(gi(EngineCamera_SlotOf(2), 0x20) == ent(2) && EngineLevel_State() == ENGINE_LEVEL_RUNNING);
    x = px(2);
    command(2, 1.0f, 0.0f, 0u); frames(6); command(2, -1.0f, 0.0f, 0u); frames(3); command(2, 0.0f, 0.0f, 0u);
    CHECK(px(2) != x);                                  /* and he moves again */
}

static void test_ready_and_leave(void)
{
    const char *why = "";
    int         e, c, item, i;
    float       x, y;

    EnginePlayers_SetReady(3, 0);
    x = px(3); y = py(3);
    command(3, 1.0f, 0.0f, 0u);
    frames(20);
    CHECK((gi(ent(3), ENTITY_O_FLAGS) & 0xa4) == 0xa0 && px(3) == x && py(3) == y);
    EnginePlayers_SetReady(3, 1);
    command(3, 0.0f, 0.0f, 0u);
    frames(2);
    CHECK((gi(ent(3), ENTITY_O_FLAGS) & 0xa4) == 0x4);

    e = ent(3); c = EngineCamera_SlotOf(3); item = gi(e, 0x140);
    CHECK(item >= 0 && Entity_IsLive(P, item));
    EnginePlayers_Leave(3);
    CHECK(!Entity_IsLive(P, e) && !Entity_IsLive(P, c) && !Entity_IsLive(P, item) && !pl(3)->active && !pl(3)->allocated);
    EnginePlayers_Leave(3);
    EnginePlayers_Leave(0);                             /* the one here does not leave that way */
    frames(60);
    CHECK(pl(0)->active && hp(1) > 0 && hp(2) > 0 && EngineCamera_SlotOf(1) >= 0);
    CHECK(EnginePlayers_Join("Dora", 0, 0, &why) == 3 && pl(3)->score == 0);
    frames(5);
    for (i = 4; i < ENGINE_PLAYERS_MAX; i++)
        CHECK(EnginePlayers_Join("", 0, 0, &why) == i && strcmp(pl(i)->name, "Player") == 0);
    CHECK(EnginePlayers_Join("Nine", 0, 0, &why) == -1 && strcmp(why, "Player limit reached") == 0);
    frames(30);
    for (i = 4; i < ENGINE_PLAYERS_MAX; i++)
        EnginePlayers_Leave(i);
    frames(5);
    CHECK(pl(4)->entity == -1 && EngineCamera_SlotOf(4) == -1 && W->stats.faults == 0u);
}

/* Everybody waits for the one who chooses; if he goes, the game goes on. */
static void test_choice(void)
{
    static const int offer[2] = { 2, 3 };
    const int       *levels;
    int              selected = 0;

    EngineLevel_OfferTo(1, offer, 2);
    CHECK(EngineLevel_IsFrozen() && EngineLevel_Choices(&levels, &selected) == 0 && EngineLevel_Selected() == -1);
    CHECK(EngineLevel_MenuAction(INPUT_MENU_ACTIVATE) == 1);
    frames(2);
    CHECK(EngineLevel_IsFrozen());                      /* it is not ours to answer */
    Engine_HandleKey(PAL_KEY_ESCAPE, 1); Engine_HandleKey(PAL_KEY_ESCAPE, 0);
    CHECK(Menu_IsOpen() && EngineLevel_IsFrozen());     /* but the menu is there meanwhile */
    Menu_Close();
    EngineLevel_Answer(2, 3);
    CHECK(EngineLevel_IsFrozen());
    EngineLevel_Answer(1, -1);
    CHECK(!EngineLevel_IsFrozen());
    /* He says nothing: after 30 seconds he stays, and is not asked again at once. */
    EngineLevel_OfferTo(1, offer, 2);
    frames(1);
    CHECK(EngineLevel_ChoiceLeft() >= 29);
    frames(28 * 30);
    CHECK(EngineLevel_IsFrozen() && EngineLevel_ChoiceLeft() >= 1 && EngineLevel_ChoiceLeft() <= 2);
    frames(3 * 30);
    CHECK(!EngineLevel_IsFrozen() && EngineLevel_ChoiceLeft() == 0);
    EngineLevel_OfferTo(1, offer, 2);
    CHECK(!EngineLevel_IsFrozen());
    frames(10 * 30);
    EngineLevel_OfferTo(1, offer, 2);
    CHECK(EngineLevel_IsFrozen());
    EngineLevel_Answer(1, -1);
    EngineLevel_OfferTo(3, offer, 2);
    CHECK(EngineLevel_IsFrozen());
    EnginePlayers_Leave(3);
    CHECK(!EngineLevel_IsFrozen());
    EngineLevel_OfferChoice(offer, 2);
    CHECK(EngineLevel_Choices(&levels, &selected) == 2);
    EngineLevel_Cancel();
    CHECK(EnginePlayers_Join("Eve", 0, 0, NULL) == 3);
}

/* All go to the next level, with their things. */
static void test_warp(void)
{
    int i, k;

    Entity_SetHealth(Entity_At(P, ent(2)), 77);
    Console_StuffCmd("WARPTO KAW2", 0);
    frames(3);
    CHECK(EngineLevel_SameName(Engine_LevelName(), "KAW2") && Engine_FindPlayerSlot() == ent(0));
    for (i = 0; i < 4; i++) {
        CHECK(pl(i)->active && Entity_IsLive(P, ent(i)) && gi(ent(i), 0x140) >= 0 && gi(ent(i), 0x24) == -1 - i);
        CHECK(gi(EngineCamera_SlotOf(i), 0x20) == ent(i) && pl(i)->score == 0);
        for (k = 0; k < i; k++) CHECK(hypotf(px(i) - px(k), py(i) - py(k)) > 32.0f);
    }
    CHECK(hp(2) <= 77 && hp(2) > 0 && hp(1) > 100);
    frames(60);
    CHECK(W->stats.faults == 0u);
    Console_StuffCmd("reload", 0);                      /* starts the level over, for all */
    frames(3);
    CHECK(EngineLevel_NetGame() == 1 && EngineLevel_SameName(Engine_LevelName(), "KAW2") && Entity_IsLive(P, ent(3)) && hp(2) > 100);
}

static void test_menu_and_saves(void)
{
    const float t = World_Time(W);
    float       x = px(1), y = py(1), most = 0.0f, d;
    int         i;

    Menu_Open();
    for (i = 0; i < 20; i++) {
        command(1, i < 10 ? 1.0f : -1.0f, 0.0f, 0u);
        frames(1);
        d = fabsf(px(1) - x) + fabsf(py(1) - y);
        most = d > most ? d : most;
    }
    command(1, 0.0f, 0.0f, 0u);
    CHECK(World_Time(W) > t + 0.5f && most > 1.0f);     /* nobody waits for whoever is in the menu */
    Menu_Close();
    EngineLevel_Save(3, "no");
    EngineLevel_Load(3);
    frames(3);
    CHECK(EngineLevel_NetGame() == 1 && !EngineLevel_IsFrozen());
}

static void test_limits(void)
{
    int i;

    Console_StuffCmd("rule_scorelimit 1", 0);
    frames(5);
    CHECK(EngineLevel_State() == ENGINE_LEVEL_RUNNING && R.text[0] > 0);    /* "New Score Limit" to everybody */
    kill(2, 1);
    frames(3);
    CHECK(EngineLevel_State() == ENGINE_LEVEL_ENDED && EngineLevel_IsFrozen() && R.over == 1 && pl(2)->score == 1);
    CHECK(EngineLevel_MenuAction(INPUT_MENU_ACTIVATE) == 1);
    frames(1);
    CHECK(EngineLevel_InGame());                        /* the scores are to be seen first */
    frames(80);
    CHECK(EngineLevel_MenuAction(INPUT_MENU_ACTIVATE) == 1 && !EngineLevel_InGame());
    frames(2);
    CHECK(EngineLevel_NetGame() == 0 && !EnginePlayers_Others() && Console_GetInt("rule_netgame", 9) == 0 &&
          Console_GetInt("rule_monsters", 9) == 1 && Console_GetInt("rule_scorelimit", 9) == 0);
    for (i = 1; i < ENGINE_PLAYERS_MAX; i++) CHECK(!pl(i)->allocated);

    host("KAW3", 0.0f, 0.1f);                           /* six seconds */
    CHECK(EnginePlayers_Join("Fay", 0, 0, NULL) == 1);
    if (Menu_IsOpen()) Menu_Close();
    frames(150);
    CHECK(EngineLevel_State() == ENGINE_LEVEL_RUNNING);
    frames(60);
    CHECK(EngineLevel_State() == ENGINE_LEVEL_ENDED && R.over == 2);
}

static void test_scores(void)
{
    static WorldPlayers wp;
    static uint8_t      fb[320 * 200];
    Hud_Score           s[HUD_SCORES_MOST];
    int                 i;

    World_PlayersInit(&wp);
    for (i = 0; i < 4; i++) {
        wp.p[i].active = 1;
        wp.p[i].score = i == 1 ? 7 : i == 3 ? -2 : 3;
        snprintf(wp.p[i].name, sizeof wp.p[i].name, "P%d", i);
    }
    CHECK(Hud_Scores_List(&wp, 1, 2, s) == 4 && s[0].player == 1 && s[1].player == 0 && s[2].player == 2 && s[3].player == 3);
    CHECK(s[2].here && strcmp(s[2].name, "[P2]") == 0 && !s[0].hasMore && s[3].points == -2);
    wp.p[0].score = 3 | 2 << 16;                        /* Arsenal: two numbers in one */
    wp.p[1].score = -65536;
    CHECK(Hud_Scores_List(&wp, 4, 0, s) == 4 && s[3].player == 1 && s[3].points == 0 && s[3].more == -1 && s[3].hasMore);
    CHECK(s[1].player == 0 && s[1].points == 3 && s[1].more == 2);
    CHECK(Hud_Scores_Signature(&wp, 4, 0) != Hud_Scores_Signature(&wp, 4, 1));
    CHECK(Hud_Scores_Draw(fb, 320, 200, &wp, 1, 0, "KAW3", Menu_Font()) > 200);
    CHECK(Hud_Scores_Draw(fb, 320, 200, &wp, 1, 0, "KAW3", NULL) == 0);
    /* The longest name and the longest points: the name looks the same beside short ones. */
    {
        static uint8_t with[320 * 200], without[320 * 200];
        int            x, y, other = 0, gap = 0;

        World_PlayersInit(&wp);
        wp.p[0].active = 1;
        snprintf(wp.p[0].name, sizeof wp.p[0].name, "MMMMMMMMMMMMMMMMMMMM");
        (void)Hud_Scores_Draw(without, 320, 200, &wp, 4, 0, "KAW3", Menu_Font());
        wp.p[0].score = (int)0x8000ffffu;
        (void)Hud_Scores_Draw(with, 320, 200, &wp, 4, 0, "KAW3", Menu_Font());
        for (y = 110; y < 200; y++) {                   /* below the heading */
            for (x = 0; x < 32 + 17 * 8; x++) other += with[y * 320 + x] != without[y * 320 + x];
            for (x = 32 + 17 * 8; x < 32 + 18 * 8; x++) gap += with[y * 320 + x] > 1u;
        }
        CHECK(other == 0 && gap == 0);
    }
}

static void test_bots(void)
{
    int i, scores = 0, moved = 0;
    float x[4], y[4];

    EnginePlayers_LeaveAll();
    host("KAW1", 0.0f, 0.0f);
    EngineBots_Want(3);
    frames(8);
    CHECK(EngineBots_Is(1) && EngineBots_Is(2) && EngineBots_Is(3) && !EngineBots_Is(0));
    for (i = 1; i < 4; i++) { x[i] = px(i); y[i] = py(i); }
    frames(3000);
    for (i = 1; i < 4; i++) {
        moved += hypotf(px(i) - x[i], py(i) - y[i]) > 50.0f;
        scores += pl(i)->score != 0;
    }
    printf("  computer players: %d of 3 moved, scores %d %d %d\n", moved, pl(1)->score, pl(2)->score, pl(3)->score);
    CHECK(moved >= 2 && scores >= 1 && W->stats.faults == 0u);
    {
        static const int offer[2] = { 2, 3 };

        EngineLevel_OfferTo(2, offer, 2);               /* at an exit he stays, and nobody waits for him */
        CHECK(EngineLevel_State() == ENGINE_LEVEL_CHOICE);
        frames(2);
        CHECK(EngineLevel_State() == ENGINE_LEVEL_RUNNING && EngineLevel_SameName(Engine_LevelName(), "KAW1"));
    }
    EngineBots_Want(1);
    frames(5);
    CHECK(EngineBots_Is(1) && !EngineBots_Is(2) && !pl(3)->active);
    EngineBots_Want(0);
    frames(3);
}

/* What the review of 2026-12-25 found (research/notes/verification/net-players.md; the numbers are its). */
static void test_review(void)
{
    static const int offer[2] = { 2, 3 };
    const char      *why = "";
    ConsoleCvar     *forward = Console_FindVariable("p_CmdForward");
    EngineCommand    c;
    const int       *levels;
    int              i, cam, other, selected, n;
    float            here, x, y;

    CHECK(EnginePlayers_Join("Ann", 0, 0, &why) == 1 && EnginePlayers_Join("Ben", 0, 0, &why) == 2);
    frames(3);

    /* 2: his camera is taken away by a script, and its slot goes to something else. */
    cam = EngineCamera_SlotOf(1);
    {
        PcodePrim *r = PcodePrims_FindByName("remove");
        PcodeValue a, ret;

        memset(&a, 0, sizeof a);
        a.tag = (uint8_t)PCV_ENTITY; a.v.i = cam;
        CHECK(r != NULL && PcodePrim_Call(r, &W->vm, &a, 1, &ret) == PCODE_PRIM_OK);
    }
    CHECK(!Entity_IsLive(P, cam) && EngineCamera_SlotOf(1) == -1 && pl(1)->cameraEntity == -1);
    other = Entity_Spawn(P, px(0), py(0), 500.0f, 0.0f, 0.0f, 0.0f);
    for (n = 0; other != cam && n < ENTITY_MAX_SLOTS; n++) other = Entity_Spawn(P, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    CHECK(other == cam && EngineCamera_SlotOf(1) == -1);
    if (other == cam) Entity_SetInt(Entity_At(P, cam), 0x20u / 4u, 511);
    for (i = 0; i < ENTITY_MAX_SLOTS; i++)
        if (i != cam && Entity_IsLive(P, i) && gi(i, 0x60) == 0 && gi(i, 0x08) == 0 && gf(i, 0x68) == 0.0f && gf(i, 0x6c) == 0.0f)
            EngineLevel_DestroyTree(i);                 /* what was only made to come round to that slot */
    frames(3);
    CHECK(gi(cam, 0x20) == 511);                        /* nobody writes his target there */

    /* 3: after everybody's turn the variables are those of the player here. */
    command(1, -1.0f, 0.0f, 0u);
    command(2, -1.0f, 0.0f, 0u);
    frames(2);
    here = -99.0f;
    (void)World_GetNatural(W, "p_CmdForward", &here);
    CHECK(here == 0.0f && forward != NULL && Console_CvarValue(forward) == 0.0f);

    /* 1 of the camera again: he leaves, and what has the slot now stays. */
    EnginePlayers_Leave(1);
    CHECK(Entity_IsLive(P, cam));
    EngineLevel_DestroyTree(cam);

    /* 4: a person with a bot's name in a bot's place. */
    EngineBots_Want(1);
    frames(3);
    CHECK(EngineBots_Is(1));
    other = 1;
    EnginePlayers_Leave(other);
    EngineBots_Want(0);
    CHECK(!EngineBots_Is(1) && EnginePlayers_Join("Bishop", 0, 0, &why) == 1 && !EngineBots_Is(1));
    frames(10);
    CHECK(pl(1)->active && strcmp(pl(1)->name, "Bishop") == 0);

    /* 5: the points of whoever was there before. */
    (void)Hud_Effects_SetScore(pl(1)->netId, 7);
    EnginePlayers_Leave(1);
    CHECK(EnginePlayers_Join("Eve", 0, 0, &why) == 1 && Hud_Effects_ScoreFor(pl(1)->netId) == 0);

    /* 7: only impulses there are, and once. */
    memset(&c, 0, sizeof c);
    c.impulse = -2147483647;
    EnginePlayers_SetCommand(1, &c);
    c.impulse = 100000;
    EnginePlayers_SetCommand(1, &c);
    frames(2);
    CHECK(W->stats.faults == 0u);

    /* 6: the first answer counts. */
    EngineLevel_OfferTo(1, offer, 2);
    EngineLevel_Answer(1, 3);
    EngineLevel_Answer(1, 2);
    CHECK(EngineLevel_Choices(&levels, &selected) == 0);
    command(1, 1.0f, 0.0f, INPUT_CMD_ATTACK);           /* 10: pressed in the old level */
    frames(1);
    CHECK(EngineLevel_SameName(Engine_LevelName(), World_LevelName(3)));
    x = px(1); y = py(1);
    frames(10);
    CHECK(fabsf(px(1) - x) < 8.0f && fabsf(py(1) - y) < 8.0f);

    /* 8: a limit that is no number. */
    {
        EngineNetRules r;

        EngineLevel_NetDefaults(&r, 1);
        r.scoreLimit = NAN;
        r.timeLimit = 1e30f;
        CHECK(EngineLevel_HostGame("KAW1", &r));
        frames(3);
        CHECK(Console_GetFloat("rule_scorelimit", -1.0f) == 0.0f && Console_GetFloat("rule_timelimit", -1.0f) == 9999.0f);
        i = R.text[0];
        frames(20);
        CHECK(R.text[0] == i);                          /* said once, not in every frame */
    }

    /* 9: the scores come up over an open menu. */
    Menu_Open();
    Console_StuffCmd("rule_timelimit 0.02", 0);
    frames(60);
    CHECK(EngineLevel_State() == ENGINE_LEVEL_ENDED && !Menu_IsOpen() && Hud_Effects_CenterprintCount() == 2);

    /* 1: the player here at another place of the table. */
    EnginePlayers_LeaveAll();
    EngineLevel_LeaveGame(1);
    frames(1);
    World_PlayersInit(EnginePlayers_Table());
    EnginePlayers_SetLocal(2);
    host("KAW1", 0.0f, 0.0f);
    CHECK(pl(2)->active && ent(2) == Engine_FindPlayerSlot() && !pl(0)->active && EngineCamera_Slot() >= 0 && pl(2)->netId == 3);
    CHECK(EnginePlayers_Join("Ann", 0, 0, &why) == 0);
    x = px(0); y = py(0);
    for (i = 0; i < 30; i++) { command(0, i < 15 ? 1.0f : -1.0f, 0.1f, 0u); frames(1); }
    CHECK(hypotf(px(0) - x, py(0) - y) > 1.0f && W->stats.faults == 0u);
    EnginePlayers_LeaveAll();
    World_PlayersInit(EnginePlayers_Table());
    EnginePlayers_SetLocal(0);
}

/* Strike Force: whoever leaves is to hand on what he carries, but the script never gets past what he may not
 * drop (DistributeCoopItems). The original gives the routine up after 19999 instructions; so does the port, once. */
static void test_strike_force_leave(void)
{
    const char    *why = "";
    uint32_t       faults = W->stats.faults, limit = W->stats.stepLimitFaults;
    EngineNetRules r;
    int            e, item;

    EngineLevel_NetDefaults(&r, 2);
    CHECK(EngineLevel_HostGame("MISSION", &r));
    frames(1);
    CHECK(EngineLevel_NetGame() == 2 && EnginePlayers_Join("Ann", 0, 0, &why) == 1);
    frames(30);
    e = ent(1);
    item = gi(e, 0x140);
    CHECK(Entity_IsLive(P, e) && Entity_IsLive(P, item));
    EnginePlayers_Leave(1);
    CHECK(!Entity_IsLive(P, e) && !Entity_IsLive(P, item) && !pl(1)->active);
    CHECK(W->stats.stepLimitFaults == limit + 1u && W->stats.faults == faults + 1u);
    frames(60);
    CHECK(W->stats.faults == faults + 1u && pl(0)->active && hp(0) > 0);
    CHECK(EnginePlayers_Join("Ben", 0, 0, &why) == 1);
    frames(30);
    CHECK(hp(1) > 0 && W->stats.faults == faults + 1u);
    EnginePlayers_LeaveAll();
}

/* A new game for one, with the same random numbers and the same clock: every actor's place and health in the end. */
static uint32_t alone(void)
{
    uint32_t h = 2166136261u;
    int      i;
    size_t   k;

    EngineLevel_NewGame();
    World_SeedRand(12345u);
    W->time = 0.0f;
    frames(1);
    if (Menu_IsOpen()) Menu_Close();
    frames(200);
    for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
        uint8_t b[16];

        memset(b, 0, sizeof b);
        if (Entity_IsLive(P, i)) {
            memcpy(b, (uint8_t *)Entity_At(P, i) + 0x68, 12);
            memcpy(b + 12, (uint8_t *)Entity_At(P, i) + 0xec, 4);
        }
        for (k = 0; k < sizeof b; k++) h = (h ^ b[k]) * 16777619u;
    }
    return h;
}

int main(int argc, char **argv)
{
    static const EnginePlayersRemote remote = { NULL, on_text, NULL, on_score, NULL, on_pdd, on_music, on_offer, on_over };
    char    *args[] = { "t", "--vpk", argc > 2 ? argv[1] : "", "--vpk", argc > 2 ? argv[2] : "", "--map", "MAPS\\COMPANY.VBM", NULL };
    uint32_t before, after;

    if (argc < 3) {
        printf("SKIP: no packs given\n");
        return 0;
    }
    if (Config_Load(7, args) != CONFIG_OK || Engine_InitSubsystems() != ENGINE_OK)
        return 2;
    EngineLevel_Init();
    EnginePlayers_Init();
    (void)Engine_SpawnWorldEntities();
    EnginePlayers_OnPlayerSpawned(Engine_FindPlayerSlot());
    Engine_SetFixedStep(1.0 / 30.0);
    W = Engine_World();
    P = Engine_EntityPool();

    (void)alone();                                      /* the first one of a run finds other clocks */
    before = alone();
    EnginePlayers_SetRemote(&remote);
    test_join();
    test_commands();
    test_score_and_return();
    test_ready_and_leave();
    test_choice();
    test_warp();
    test_menu_and_saves();
    test_limits();
    test_scores();
    test_bots();
    test_review();
    EnginePlayers_SetRemote(NULL);
    (void)alone();                                      /* his record in the table is a new one, as at the start: see above */
    after = alone();
    CHECK(EngineLevel_NetGame() == 0 && !EnginePlayers_Others() && W->playersThink == NULL);
    CHECK(before == after);                             /* one alone plays as if nothing had been */
    CHECK(W->stats.faults == 0u);
    test_strike_force_leave();

    EnginePlayers_Shutdown();
    EngineLevel_Shutdown();
    Engine_ShutdownSubsystems();
    printf("engine_netgame_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
