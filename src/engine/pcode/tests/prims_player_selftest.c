/*
 * prims_player_selftest.c — the PLAYER prim family against a recording provider,
 * then (when SCRIPTS.RPC is readable) the shipped exit scripts run through the VM.
 *
 * Usage: prims_player_selftest [path/to/SCRIPTS.RPC]
 * Links prims_player.c world_players.c prims.c vm.c values.c opcodes.c object.c;
 * PAL and world_msg.c are stubbed here.
 *
 * Provenance: original.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "object.h"
#include "pal.h"
#include "prims_internal.h"
#include "prims_player.h"
#include "../../world/world_msg.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

/* ---- recording host ------------------------------------------------------ */

static char g_rec[8192];
static char g_log[4096];

static void rec(const char *fmt, ...)
{
    va_list ap;
    size_t  n = strlen(g_rec);

    va_start(ap, fmt);
    vsnprintf(g_rec + n, sizeof g_rec - n, fmt, ap);
    va_end(ap);
}

static int took(const char *want)            /* compare and clear */
{
    int ok = strcmp(g_rec, want) == 0;

    if (!ok)
        printf("  got  [%s]\n  want [%s]\n", g_rec, want);
    g_rec[0] = '\0';
    return ok;
}

static int g_rand;
int   PAL_Rand(void) { return g_rand; }
void  PAL_Log(const char *m) { strncat(g_log, m, sizeof g_log - strlen(g_log) - 1u); }
void *PAL_Mem_Alloc(size_t n) { return calloc(1u, n ? n : 1u); }
void  PAL_Mem_Free(void *p) { free(p); }

static struct World *const WORLD = (struct World *)&g_rand;   /* opaque to the prims */

int World_PostMessage(struct World *w, int slot, int type, float p1, float p2,
                      float p3, float p4)
{
    CHECK(w == WORLD);
    rec("post %d %d %g %g %g %g;", slot, type, p1, p2, p3, p4);
    return 1;
}
void World_DropQueue(struct World *w, int slot)
{
    CHECK(w == WORLD);
    rec("clear %d;", slot);
}

static float g_clock;
static float h_clock(void *u) { (void)u; return g_clock; }
static void h_text(void *u, int s, float t, int f, int c, const char *x)
{ (void)u; rec("text %d %g %d %d [%s];", s, t, f, c, x); }
static void h_stuff(void *u, const char *c) { (void)u; rec("stuff [%s];", c); }
static void h_lit(void *u, const char *c) { (void)u; rec("lit [%s];", c); }
static void h_var(void *u, const char *n, const char *v) { (void)u; rec("%s=%s;", n, v); }
static void h_score(void *u, int s, int id, int v) { (void)u; rec("score %d %d %d;", s, id, v); }
static void h_dl(void *u, int a, int b) { (void)u; rec("download %d %d;", a, b); }
static void h_pdd(void *u, int s, int f) { (void)u; rec("pdd %d %d;", s, f); }
static void h_music(void *u, int n) { (void)u; rec("music %d;", n); }
static int  g_has_spot = 1;
static int  h_spot(void *u, float o[4])
{ (void)u; o[0] = 10; o[1] = 20; o[2] = 30; o[3] = 1.5f; return g_has_spot; }
static void *g_pool_for_link;
static void h_link(void *u, int e, int on)
{   /* the unlink must see the old position, the link the new one */
    float x;
    (void)u;
    memcpy(&x, (uint8_t *)g_pool_for_link + (size_t)e * 444u + 0x68u, 4u);
    rec("link %d %d @%g;", e, on, x);
}
static void h_cam(void *u, int s, int t) { (void)u; rec("cam %d %d;", s, t); }
static const char *g_missing = "";
static int  h_avail(void *u, const char *m) { (void)u; return strcmp(m, g_missing) != 0; }
static void h_offer(void *u, int s, const int *l, int n)
{ int i; (void)u; rec("offer %d:", s); for (i = 0; i < n; i++) rec(" %d", l[i]); rec(";"); }
static void h_goto(void *u, const char *m) { (void)u; rec("goto %s;", m); }

/* ---- calling ------------------------------------------------------------- */

#define NENT 16
static uint8_t      g_pool[NENT * 444];
static WorldPlayers g_wp;
static PcodeVm      g_vm;

static PcodeValue I(int v)   { PcodeValue x; memset(&x, 0, sizeof x); x.tag = PCV_INT; x.v.i = v; return x; }
static PcodeValue E(int v)   { PcodeValue x = I(v); x.tag = PCV_ENTITY; return x; }
static PcodeValue F(float v) { PcodeValue x = I(0); x.tag = PCV_FLOAT; x.v.f = v; return x; }
static PcodeValue T(const char *s) { PcodeValue x = I(0); x.tag = PCV_STRING; x.v.s = s; return x; }

static PcodeValue g_ret;
static int call(const char *name, int argc, ...)
{
    PcodeValue a[8];
    PcodePrim *p = PcodePrims_FindByName(name);
    va_list    ap;
    int        i, rc;

    va_start(ap, argc);
    for (i = 0; i < argc; i++)
        a[i] = va_arg(ap, PcodeValue);
    va_end(ap);
    CHECK(p != NULL);
    if (p == NULL)
        return -1;
    CHECK(p->arity == argc);
    memset(&g_ret, 0xee, sizeof g_ret);
    g_vm.sp = 0;
    rc = p->multifn ? PcodePrim_MultiCall(p, &g_vm, a, argc)
                    : PcodePrim_Call(p, &g_vm, a, argc, &g_ret);
    CHECK(rc == PCODE_PRIM_OK);
    return rc;
}
#define RET_INT(x)  (g_ret.tag == PCV_INT && g_ret.v.i == (x))
#define RET_VOID    (g_ret.tag == PCV_VOID)
#define STK(n, x)   (g_vm.stack[n].tag == PCV_INT && g_vm.stack[n].v.i == (x))

static uint8_t *ent(int i) { return g_pool + (size_t)i * 444u; }
static void place(int i, float x, float y, float z, int health)
{
    primi_setf(ent(i), 0x68, x); primi_setf(ent(i), 0x6c, y); primi_setf(ent(i), 0x70, z);
    primi_seti(ent(i), 0xec, health);
    primi_seti(ent(i), 0x11c, (int)0x80000000u);
}

static PcodePlayerProvider full_provider(void)
{
    PcodePlayerProvider p;
    memset(&p, 0, sizeof p);
    p.world = WORLD; p.players = &g_wp; p.clock = h_clock; p.text = h_text;
    p.stuffCmd = h_stuff; p.sendLiteral = h_lit; p.setStringVar = h_var;
    p.score = h_score; p.download = h_dl; p.openPdd = h_pdd; p.music = h_music;
    p.startspot = h_spot; p.gridLink = h_link; p.cameraTarget = h_cam;
    p.levelAvailable = h_avail; p.offerLevels = h_offer; p.gotoLevel = h_goto;
    return p;
}

/* Slots: 0 inactive, 1 "Slade" ent 5 team 2, 2 state 1 ent 6, 3 dead ent 7,
 * 4 ent 8 far, 5 no entity. */
static void setup(void)
{
    PcodePlayerProvider pv = full_provider();
    static const char *names[6] = { "gone", "Slade", "joining", "dead", "far", "bodiless" };
    int i;

    memset(g_pool, 0, sizeof g_pool);
    World_PlayersInit(&g_wp);
    for (i = 0; i < 6; i++)
        CHECK(World_PlayerJoin(&g_wp, 100 + i, names[i], 2) == i);
    place(2, 0, 0, 0, 1);                       /* the asking monster */
    place(4, 1, 0, 0, 50);                      /* slot 0's entity: closest, inactive */
    place(5, 0, 3, 40, 50); place(6, 2, 0, 0, 50);
    place(7, 3, 0, 0, 0);   place(8, 0, 50, 0, 50);
    primi_seti(ent(5), 0x11c, (int)0x84000000u);
    for (i = 0; i < 5; i++)
        CHECK(World_PlayerSpawned(&g_wp, i, 4 + i, 1.0f) == 0);
    g_wp.p[0].active = 0;
    g_wp.p[2].state = 1;
    PcodeVm_Init(&g_vm);
    PcodeVm_SetSelf(&g_vm, g_pool, 2);
    g_vm.selfPoolCount = NENT;
    g_pool_for_link = g_pool;
    PcodePrimsPlayer_SetProvider(&pv);
    g_rec[0] = g_log[0] = '\0';
    g_clock = 10.0f;
}

/* ---- tests --------------------------------------------------------------- */

static void test_table(void)
{
    WorldPlayers w;
    int          i;

    World_PlayersInit(&w);
    CHECK(World_PlayerForEntity(&w, 0) == -1);          /* 0 is a real entity slot */
    CHECK(World_PlayerSpawned(&w, 0, 3, 0) == -1);
    for (i = 0; i < 33; i++)
        CHECK(World_PlayerJoin(&w, i, "abcdefghijklmnopqrstuvwxyz", 0) == i);
    CHECK(World_PlayerJoin(&w, 9, "x", 0) == -1);
    CHECK(strcmp(w.p[0].name, "abcdefghijklmnopqrstuvw") == 0);
    CHECK(World_PlayerSpawned(&w, 32, 0, 2.5f) == 0);
    CHECK(World_PlayerForEntity(&w, 0) == 32 && w.p[32].enterTime == 2.5f);
    CHECK(World_PlayerForEntity(&w, -1) == -1);
    w.p[32].score = 7; w.p[32].powers = 6; w.team[3].score = 4;
    World_PlayersLevelReset(&w);
    CHECK(World_PlayerForEntity(&w, 0) == -1 && w.p[32].score == 0 && w.team[3].score == 0);
    CHECK(w.p[32].powers == 6 && w.p[32].netId == 32);
    (void)World_PlayerSpawned(&w, 4, 11, 0);
    World_PlayerEntityGone(&w, 11);
    CHECK(World_PlayerForEntity(&w, 11) == -1 && w.p[4].allocated);
    World_PlayerLeave(&w, 4);
    CHECK(World_PlayerJoin(&w, 1, NULL, 0) == 4);
    CHECK(strcmp(World_LevelName(2), "PRISON") == 0 && World_LevelName(21) == NULL);
    CHECK(World_LevelName(-1) == NULL && strcmp(World_LevelTitle(19), "The Dome") == 0);
    CHECK(World_LevelForName("dome") == 19 && World_LevelForName("DOM") == -1);
    CHECK(World_LevelForName("") == -1);
}

static void test_queries(void)
{
    setup();
    (void)call("findPlayer", 1, E(2));      /* slot 1 at 40.1 beats slot 4 at 50;
                                             * z must count, or x/y alone: 3 */
    CHECK(RET_INT(5));
    place(8, 0, 30, 0, 50);                 /* 30 < 40.1 only because z counts */
    (void)call("findPlayer", 1, F(2.0f));
    CHECK(RET_INT(8));
    (void)call("findPlayer", 1, E(-1));  CHECK(RET_INT(-1));
    (void)call("findPlayer", 1, E(NENT)); CHECK(RET_INT(-1));

    (void)call("findPlayers", 0);
    CHECK(g_vm.sp == 3 && STK(0, 5) && STK(1, 8) && STK(2, 2));
    (void)call("getPlayers", 0);
    CHECK(g_vm.sp == 4 && STK(0, 5) && STK(1, 7) && STK(2, 8) && STK(3, 3));
    (void)call("countPlayers", 0);  CHECK(RET_INT(4));
    g_wp.p[3].score = 5; g_wp.p[4].score = -2;
    (void)call("getPlayersScores", 0);
    CHECK(g_vm.sp == 5 && STK(0, 0) && STK(1, 5) && STK(2, -2) && STK(3, 0) && STK(4, 4));

    g_rand = 1; (void)call("getRandomPlayer", 0); CHECK(RET_INT(7));
    g_rand = 4; (void)call("getRandomPlayer", 0); CHECK(RET_INT(5));

    (void)call("getPlayerTeam", 1, E(5)); CHECK(RET_INT(2));
    (void)call("getPlayerTeam", 1, E(6)); CHECK(RET_INT(0));   /* state 1 */
    (void)call("getPlayerTeam", 1, E(4)); CHECK(RET_INT(0));   /* inactive */
    g_wp.p[4].team = 1;
    (void)call("playersOnTeam", 1, I(2)); CHECK(RET_INT(3));
    g_wp.team[1].score = 9; g_wp.team[3].score = 8; g_wp.team[1].color = 0x1fe;
    (void)call("getTeamScore", 1, I(1)); CHECK(RET_INT(9));
    (void)call("getTeamScore", 1, I(3)); CHECK(RET_INT(0));    /* empty team */
    (void)call("getTeamScore", 1, I(4)); CHECK(RET_INT(0));
    (void)call("getTeamColor", 1, I(1)); CHECK(RET_INT(0xfe));

    /* No players at all. */
    World_PlayersInit(&g_wp);
    (void)call("getRandomPlayer", 0); CHECK(RET_INT(-1));
    (void)call("getPlayers", 0); CHECK(g_vm.sp == 1 && STK(0, 0));
    CHECK(took(""));
}

static void test_names(void)
{
    ObjectEntry nats[3];
    PcodeObject obj;

    setup();
    memset(nats, 0, sizeof nats);
    memset(&obj, 0, sizeof obj);
    nats[0].name = "AMsg"; nats[1].name = "gstring2"; nats[2].name = "gString1";
    obj.nats = nats; obj.natCount = 3;
    g_vm.object = &obj;
    (void)call("getPlayerName", 1, E(5));
    CHECK(RET_VOID && took("gString1=Slade;"));
    CHECK(g_vm.nats[2].value.tag == PCV_STRING && strcmp(g_vm.nats[2].value.v.s, "Slade") == 0);
    CHECK(g_vm.nats[1].value.tag == PCV_VOID);
    (void)call("getPlayerName2", 1, E(6));
    CHECK(took("gString2=unknown;"));
    CHECK(strcmp(g_vm.nats[1].value.v.s, "unknown") == 0);
    CHECK(g_vm.nats[0].value.tag == PCV_VOID);
}

static void test_state(void)
{
    setup();
    (void)call("scorePoints", 2, E(5), F(3.6f));
    CHECK(RET_VOID && g_wp.p[1].score == 4 && g_wp.team[2].score == 0);
    CHECK(took("score 1 101 4;"));
    g_wp.teamplay = 1;
    (void)call("scorePoints", 2, E(5), I(-1));
    CHECK(g_wp.p[1].score == 3 && g_wp.team[2].score == -1 && took("score 1 101 3;"));
    (void)call("scorePoints", 2, E(6), I(1));
    CHECK(g_wp.p[2].score == 0 && took(""));

    (void)call("setPlayerFlags", 2, E(5), I(0x48));
    (void)call("unSetPlayerFlags", 2, E(5), I(0x40));
    CHECK(g_wp.p[1].flags == 8 && g_wp.p[1].powers == 0);

    g_clock = 2.0f;                          /* enterTime 1: needs strictly > 2 */
    (void)call("setPower", 2, E(5), I(3));
    CHECK(g_wp.p[1].powers == 0 && strstr(g_log, "Actor not a player") != NULL);
    g_clock = 2.5f;
    g_log[0] = '\0';
    (void)call("setPower", 2, E(5), I(3));
    (void)call("unSetPower", 2, E(5), I(1));
    CHECK(g_wp.p[1].powers == 2 && g_wp.p[1].flags == 8 && g_log[0] == '\0');
    (void)call("unSetPower", 2, E(2), I(2));
    CHECK(strstr(g_log, "Actor not a player") != NULL);
}

static void test_respawn_camera(void)
{
    setup();
    g_wp.p[1].cameraEntity = 10;
    place(10, 1, 1, 1, 0);
    primi_seti(ent(10), 0x20, 5);
    primi_seti(ent(5), 0x120, 0x30001);
    (void)call("respawnPlayer", 1, E(5));
    CHECK(RET_VOID && took("link 5 0 @0;link 5 1 @10;"));
    CHECK(primi_getf(ent(5), 0x68) == 10 && primi_getf(ent(5), 0x6c) == 20 &&
          primi_getf(ent(5), 0x70) == 30 && primi_getf(ent(5), 0xa4) == 1.5f);
    CHECK(primi_geti(ent(5), 0x11c) == (int)0x8c000000u);
    CHECK(primi_geti(ent(5), 0x120) == 0x10001 && primi_geti(ent(5), 0xec) == 50);
    CHECK(primi_getf(ent(10), 0x68) == 10 && primi_getf(ent(10), 0x70) == 286);
    CHECK((uint32_t)primi_geti(ent(10), 0x11c) == 0x88000000u);
    /* A camera looking elsewhere stays put. */
    primi_seti(ent(10), 0x20, 2); primi_setf(ent(10), 0x68, 77);
    (void)call("respawnPlayer", 1, E(5));
    CHECK(primi_getf(ent(10), 0x68) == 77);
    g_has_spot = 0;
    (void)call("respawnPlayer", 1, E(5));
    CHECK(primi_getf(ent(5), 0x68) == 0 && primi_getf(ent(5), 0xa4) == 0);
    g_has_spot = 1;
    g_rec[0] = '\0';
    (void)call("respawnPlayer", 1, E(99));
    CHECK(took(""));

    /* cameraTarget keeps the height above the previous target. */
    place(10, 0, 0, 356, 0); place(2, 5, 6, 100, 1); place(3, 7, 8, 9, 1);
    primi_seti(ent(10), 0x20, 2);
    (void)call("cameraTarget", 2, E(5), E(3));
    CHECK(primi_geti(ent(10), 0x20) == 3 && primi_getf(ent(10), 0x68) == 7 &&
          primi_getf(ent(10), 0x6c) == 8 && primi_getf(ent(10), 0x70) == 9 + 256);
    CHECK(((uint32_t)primi_geti(ent(10), 0x11c) & 0x08000000u) != 0 && took("cam 1 3;"));
    g_wp.p[1].cameraEntity = -1;
    (void)call("cameraTarget", 2, E(5), E(2));
    CHECK(took("cam 1 2;"));
    (void)call("cameraTarget", 2, E(2), E(3));
    CHECK(took(""));
}

static void test_text(void)
{
    char longtext[400];

    setup();
    (void)call("gamePrintPlayer", 4, E(5), I(4), I(0x1ee), T("Hi\n"));
    CHECK(RET_VOID && took("text 1 4 238 1 [Hi\n];"));
    (void)call("gamePrintPlayer", 4, E(7), F(4), I(1), T("x"));   /* player, no flag */
    CHECK(took(""));
    (void)call("infoPrintPlayer", 4, E(7), F(4.5f), F(254.6f), T("x"));
    CHECK(took("text 3 4.5 255 3 [x];"));
    (void)call("infoPrintPlayer", 4, E(6), F(4), I(1), T("x"));
    CHECK(took(""));
    (void)call("gamePrintPlayer3", 6, E(5), F(1), I(2), T("a"), I(-7), F(5));
    CHECK(took("text 1 1 2 1 [a-7 5. ];"));
    (void)call("infoPrintPlayer3", 6, E(5), F(1), I(2), F(0.5f), F(-0.05f), F(1e20f));
    CHECK(took("text 1 1 2 3 [0.5 -5.0000000745058e-002 1.0000000200409e+020 ];"));
    (void)call("infoPrintPlayer2", 5, E(5), F(1), I(2), F(0), F(100));
    CHECK(took("text 1 1 2 3 [0. 100. ];"));
    (void)call("gamePrint", 3, F(2), I(3), T("all"));
    CHECK(took("text -1 2 3 1 [all];"));
    (void)call("gamePrint2", 4, F(2), I(3), E(4), T("q"));
    CHECK(took("text -1 2 3 1 [4 q];"));
    memset(longtext, 'z', sizeof longtext); longtext[399] = '\0';
    (void)call("gamePrint2", 4, F(2), I(3), T(longtext), T("tail"));
    CHECK(strlen(g_rec) == strlen("text -1 2 3 1 [];") + 255);
    g_rec[0] = '\0';
}

static void test_requests(void)
{
    PcodePlayerProvider none;

    setup();
    (void)call("postMsg", 4, E(3), I(43), I(0), E(5));
    CHECK(RET_VOID && took("post 3 43 0 5 -1 -1;"));
    (void)call("postMsg4", 6, E(3), I(6), F(1.5f), I(2), I(3), F(4));
    CHECK(took("post 3 6 1.5 2 3 4;"));
    (void)call("clearMessages", 1, E(3));  CHECK(took("clear 3;"));
    (void)call("stuffCmd", 1, T("reload")); CHECK(took("stuff [reload];"));
    (void)call("stuffCmd", 1, F(2));        CHECK(took("stuff [2.000 ];"));
    (void)call("sendLiteral", 1, T("wait;endingflics wsb 5"));
    CHECK(took("lit [wait;endingflics wsb 5];"));
    (void)call("download", 3, E(5), I(5), I(64)); CHECK(took("download 5 64;"));
    (void)call("download", 3, E(6), I(5), I(64)); CHECK(took("download 5 64;")); /* state 1 */
    (void)call("download", 3, E(2), I(5), I(64)); CHECK(took(""));
    (void)call("openPDD", 2, E(8), I(4)); CHECK(took("pdd 4 4;"));
    (void)call("openPDD", 2, E(6), I(4)); CHECK(took(""));
    (void)call("playMusic", 1, F(7)); CHECK(took("music 7;"));
    (void)call("playFlicSequence", 1, I(4));
    CHECK(took("stuff [queueclear];stuff [queueflic AVIS\\cutscn2];"
               "stuff [queuecommand midiunpause];stuff [queuecommand queueclear];"
               "stuff [queuestart];"));
    CHECK(PcodePrimsPlayer_StuffFlicSequence(5) == 12 && PcodePrimsPlayer_StuffFlicSequence(7) == 0);
    CHECK(PcodePrimsPlayer_StuffFlicSequence(0) == 11 && PcodePrimsPlayer_StuffFlicSequence(-1) == 0);
    g_rec[0] = '\0';

    g_missing = "PRISON";
    (void)call("validLevel", 1, I(2));  CHECK(RET_INT(0));
    (void)call("validLevel", 1, I(3));  CHECK(RET_INT(1));
    (void)call("validLevel", 1, I(0));  CHECK(RET_INT(0));
    (void)call("validLevel", 1, I(21)); CHECK(RET_INT(0));
    g_missing = "";
    (void)call("spawnLevel", 1, I(20)); CHECK(took("goto GENERATE;"));
    (void)call("transition", 6, E(5), I(3), I(8), I(0), I(4), I(0));
    CHECK(took("offer 1: 3 8;pdd 1 4;"));
    (void)call("transition", 6, E(5), I(1), I(2), I(3), I(4), I(5));
    CHECK(took("offer 1: 1 2 3 4 5;pdd 1 4;"));
    (void)call("transition", 6, E(2), I(1), I(2), I(3), I(4), I(5));
    CHECK(took(""));

    /* Missing consumers are reported once, not silently swallowed. */
    memset(&none, 0, sizeof none);
    none.players = &g_wp;
    PcodePrimsPlayer_SetProvider(&none);
    g_log[0] = '\0';
    (void)call("download", 3, E(5), I(5), I(1));
    CHECK(strstr(g_log, "download") != NULL);
    g_log[0] = '\0';
    (void)call("download", 3, E(5), I(5), I(1));
    CHECK(g_log[0] == '\0');
    (void)call("transition", 6, E(5), I(1), I(0), I(0), I(0), I(0));
    CHECK(strstr(g_log, "transition") != NULL);
    PcodePrimsPlayer_SetProvider(NULL);
    (void)call("getPlayers", 0); CHECK(g_vm.sp == 1 && STK(0, 0));
}

/* ---- shipped bytecode ---------------------------------------------------- */

static int run_routine(const PcodeObject *o, const char *name)
{
    const ObjectEntry *r = Object_FindRoutine(o, name);
    int rc;

    CHECK(r != NULL);
    if (r == NULL)
        return -1;
    g_vm.sp = 0;
    rc = PcodeVm_Execute(&g_vm, o->code, o->codeSize, (size_t)r->codeAddr - OBJECT_HEADER_SIZE + 2u);
    if (rc != 0)
        printf("  %s: fault %d\n", name, g_vm.fault);
    return rc;
}

static int nat_index(const PcodeObject *o, const char *name)
{
    uint32_t i;
    for (i = 0; i < o->natCount; i++)
        if (strcmp(o->nats[i].name, name) == 0)
            return (int)i;
    return -1;
}

static void test_shipped(const char *path)
{
    FILE          *f = fopen(path, "rb");
    uint8_t       *blob;
    long           size;
    PcodeObject   *o = NULL;
    ObjectWarnings w;
    int            parm2, netgame;

    if (f == NULL) {
        printf("SKIP shipped-script tests: cannot open %s\n", path);
        return;
    }
    fseek(f, 0, SEEK_END); size = ftell(f); rewind(f);
    blob = malloc((size_t)size);
    CHECK(blob != NULL && fread(blob, 1, (size_t)size, f) == (size_t)size);
    fclose(f);
    CHECK(Object_Load(blob, (size_t)size, &o, &w) == OBJECT_OK);
    setup();
    PcodeVm_BindObject(&g_vm, o);
    parm2 = nat_index(o, "AMsgParm2");
    netgame = nat_index(o, "rule_netgame");
    CHECK(parm2 >= 0 && netgame >= 0);
    g_vm.nats[parm2].value = F(5);           /* the player who touched the exit */
    g_vm.nats[netgame].value = I(0);

    CHECK(run_routine(o, "Exit_Prison_Truck") == 0);
    CHECK(took("offer 1: 3 8;pdd 1 4;"));
    g_missing = "DOWNTOWN";                  /* the script closes the gap */
    CHECK(run_routine(o, "Exit_Prison_Truck") == 0);
    CHECK(took("offer 1: 8;pdd 1 4;"));
    g_missing = "SEWER";
    CHECK(run_routine(o, "Exit_Prison_Sewer") == 0);
    CHECK(took("text 1 5 255 3 [Out of Service.\n];"));
    g_missing = "";
    CHECK(run_routine(o, "Exit_Company_Prison") == 0);
    CHECK(took("goto PRISON;"));
    g_vm.nats[parm2].value = F(2);           /* a monster cannot leave */
    CHECK(run_routine(o, "Exit_Company_Prison") == 0);
    CHECK(took(""));

    g_vm.nats[parm2].value = F(5);
    g_vm.nats[netgame].value = I(1);         /* deathmatch without rule_transitions */
    CHECK(run_routine(o, "Exit_Prison_Truck") == 0);
    CHECK(took("text 1 5 255 3 [Not Allowed.\n];"));

    /* An EXNS of a natural written by getPlayerName reaches the text prim. */
    {
        static const uint8_t code[] = { 37, 0, 124, 0 };  /* I_EXNS n; I_RET 0 */
        uint8_t c[4];
        memcpy(c, code, 4);
        c[1] = (uint8_t)nat_index(o, "gString1");
        (void)call("getPlayerName", 1, E(5));
        g_vm.sp = 0;
        CHECK(PcodeVm_Execute(&g_vm, c, sizeof c, 0) == 0);
        CHECK(g_vm.sp == 1 && g_vm.stack[0].tag == PCV_STRING &&
              strcmp(g_vm.stack[0].v.s, "Slade") == 0);
    }
    g_rec[0] = '\0';
    Object_Free(o);
    free(blob);
}

int main(int argc, char **argv)
{
    int before;

    PcodePrims_Init();
    PcodePrimsPlayer_Init();
    before = PcodePrims_Count();
    PcodePrimsPlayer_Init();                 /* idempotent */
    CHECK(PcodePrims_Count() == before);
    test_table();
    test_queries();
    test_names();
    test_state();
    test_respawn_camera();
    test_text();
    test_requests();
    test_shipped(argc > 1 ? argv[1] : "../../../../unpacked/TNP/SCRIPTS.RPC");
    printf("prims_player_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
