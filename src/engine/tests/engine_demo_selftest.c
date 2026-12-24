/*
 * engine_demo_selftest.c — the demo loop, a recording that changes level, and that nothing
 * of a recording is left in the game started after it (demo-parity.md F9, F10).
 *
 * Usage: engine_demo_selftest TNP.VPK MAPS.VPK DIR (absolute paths), in an empty directory;
 * DIR holds DEMO1.DEM and DEMO2.DEM.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "clactors/clactors_entity.h"
#include "config/config.h"
#include "console/console.h"
#include "engine_demo.h"
#include "engine_flic.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "menu/menu.h"
#include "net/stat.h"
#include "scene/scene.h"
#include "world/world.h"
#include "world/world_script.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

/* ---- recordings made of the real ones ---------------------------------------- */

typedef struct Rec { uint8_t *d; size_t n; } Rec;
#define HEAD 0x44u

static float    f32(const uint8_t *p) { float v; memcpy(&v, p, 4); return v; }
static uint32_t u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

static Rec load(const char *dir, const char *name)
{
    char   path[600];
    Rec    r = { NULL, 0 };
    void  *b = NULL;

    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (PAL_FS_LoadFile(path, &b, &r.n) == PAL_OK) r.d = b;
    return r;
}
/* The records of `r` up to `until`, moved by `later`, behind what `out` has. */
static void add(Rec *out, const Rec *r, float until, float later)
{
    size_t p = HEAD;

    if (out->n == 0) { out->d = malloc(4u << 20); memcpy(out->d, r->d, HEAD); out->n = HEAD; }
    while (p + 8 <= r->n && f32(r->d + p) <= until) {
        const size_t n = 8u + u32(r->d + p + 4);
        const float  t = f32(r->d + p) + later;
        memcpy(out->d + out->n, r->d + p, n);
        memcpy(out->d + out->n, &t, 4);
        out->n += n;
        p += n;
    }
}
static void message(Rec *out, float t, const void *bytes, uint32_t n)
{
    const uint32_t len = n + 1;
    memcpy(out->d + out->n, &t, 4); memcpy(out->d + out->n + 4, &len, 4);
    out->d[out->n + 8] = 0;
    memcpy(out->d + out->n + 9, bytes, n);
    out->n += 8u + len;
}
static void save(const Rec *r, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (f == NULL || fwrite(r->d, 1, r->n, f) != r->n) CHECK(!"cannot write the recording");
    if (f != NULL) fclose(f);
}

/* ---- what the game looks like ------------------------------------------------- */

static uint8_t *g_fb;
static int      colours(void)
{
    uint8_t seen[256] = { 0 };
    int     i, n = 0;
    for (i = 0; i < 64000; i++) { n += !seen[g_fb[i]]; seen[g_fb[i]] = 1; }
    return n;
}

static uint32_t mix(uint32_t h, const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n-- > 0) h = (h ^ *b++) * 16777619u;
    return h;
}

/* Every actor, the scripts' globals and the clock. */
static uint32_t game_hash(void)
{
    World      *w = Engine_World();
    EntityPool *p = Engine_EntityPool();
    float       t = World_Time(w);
    uint32_t    h = mix(2166136261u, &t, sizeof t);
    int         i;

    for (i = 0; i < ENTITY_MAX_SLOTS; i++)
        if (Entity_IsLive(p, i))
            h = mix(mix(h, &i, sizeof i), Entity_At(p, i)->bytes, sizeof(Entity));
    for (i = 0; i < PC_GLOBALS_MAX; i++)
        h = mix(h, &w->vm.globals[i].v.i, 4);
    return h;
}

/* A new game, two seconds of it. */
static uint32_t new_game(void)
{
    int i;

    PAL_Srand(1);
    World_SeedRand(1);
    Engine_World()->time = 0.0f;        /* `map` lets the clock run on; the scripts see it */
    (void)World_SetNatural(Engine_World(), "CurrentTime", 0.0f);
    EngineLevel_NewGame();
    Engine_Frame();
    CHECK(EngineLevel_InGame() && !Menu_IsOpen() && !Engine_FlicLooping());
    CHECK(EngineLevel_SameName(Engine_LevelName(), "COMPANY") && Engine_FindPlayerSlot() >= 0);
    Scene_SetAnimTime(0.0f);
    for (i = 0; i < 60; i++)
        Engine_Frame();
    return game_hash();
}

static void frames(int n) { while (n-- > 0) Engine_Frame(); }
static void tap(pal_key k) { Engine_HandleKey(k, 1); Engine_HandleKey(k, 0); }

/* ---- tests --------------------------------------------------------------------- */

/* Recording 1 for three seconds, then recording 2: from then on it must be as if 2 were
 * played alone. */
static void test_changes_level(const Rec *one, const Rec *two)
{
    static uint8_t    fb[64000], fb2[64000];
    static Entity     want[ENTITY_MAX_SLOTS];
    static const char kick[] = "\x21" "bye";
    Rec               both = { NULL, 0 };
    int               i, same = 0, n = 0;

    save(two, "two.dem");
    CHECK(EngineDemo_Play("two.dem"));
    for (i = 0; i < 90; i++)
        CHECK(EngineDemo_Draw(fb, 1.0f / 30.0f));
    CHECK(EngineLevel_SameName(Engine_LevelName(), "BAMC") && EnginePlayers_Song() == 7);
    CHECK(EngineDemo_Stat() != NULL && EngineDemo_Stat()->health > 0);
    memcpy(want, Engine_EntityPool()->slots, sizeof want);
    memcpy(fb2, fb, sizeof fb);
    EngineDemo_Stop();
    CHECK(EnginePlayers_Song() == 0 && EngineDemo_Stat() == NULL);

    add(&both, one, 3.0f, 0.0f);
    add(&both, two, 20.0f, 3.0f);
    message(&both, 26.0f, kick, sizeof kick);
    message(&both, 40.0f, kick, sizeof kick);
    save(&both, "both.dem");
    CHECK(EngineDemo_Play("both.dem"));
    for (i = 0; i < 89; i++)
        CHECK(EngineDemo_Draw(fb, 1.0f / 30.0f));
    CHECK(EngineLevel_SameName(Engine_LevelName(), "MISSION") && EnginePlayers_Song() == 5);
    EngineDemo_Skip(0.0333f);
    for (i = 0; i < 90; i++)
        CHECK(EngineDemo_Draw(fb, 1.0f / 30.0f));
    CHECK(EngineLevel_SameName(Engine_LevelName(), "BAMC") && EnginePlayers_Song() == 7);
    for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
        const Entity *a = &want[i], *b = &Engine_EntityPool()->slots[i];
        n += Entity_IsPresent(a) != 0;
        same += Entity_IsPresent(a) && Entity_IsPresent(b) && memcmp(a->bytes + ENTITY_O_ORIGIN_X, b->bytes + ENTITY_O_ORIGIN_X, 12) == 0 &&
                Entity_GetRaw(a, ENTITY_O_FLAGS / 4u) == Entity_GetRaw(b, ENTITY_O_FLAGS / 4u);
        CHECK(!Entity_IsPresent(b) == !Entity_IsPresent(a));
    }
    printf("  %d actors in the second level, %d as when it is played alone\n", n, same);
    CHECK(n >= 5 && same == n);
    for (i = 0; i < 2000 && EngineDemo_Draw(fb, 0.1f); i++) ;
    CHECK(i > 180 && i < 220);                          /* the kick at 26 s ends it */
    EngineDemo_Stop();
    CHECK(!EngineDemo_Draw(fb, 0.1f));
    CHECK(!EngineDemo_Play("two.vpk") && !EngineDemo_Play("TNP.VPK"));
    free(both.d);
}

static void test_loop(uint32_t want)
{
    static uint8_t title[64000];
    int            i, busy;

    Console_StuffCmd("queuedemo demo1", 0);             /* not while a game is played (0x476e30) */
    Console_StuffCmd("queuestart", 0);
    frames(3);
    CHECK(EngineLevel_InGame() && !Engine_FlicLooping());

    Console_StuffCmd("queuedemoloop", 0);
    CHECK(Menu_IsOpen() && !EngineLevel_InGame());
    frames(3);
    CHECK(Engine_FlicLooping());
    busy = colours();
    CHECK(busy > 40);                                   /* the title with the menu over it */
    tap(PAL_KEY_ESCAPE);
    frames(2);
    CHECK(!Menu_IsOpen() && Engine_FlicLooping() && !EngineLevel_InGame());
    memcpy(title, g_fb, sizeof title);
    frames(3);
    CHECK(memcmp(title, g_fb, sizeof title) == 0);      /* a picture */
    for (i = 0; i < 400 && EngineLevel_SameName(Engine_LevelName(), "COMPANY"); i++)
        Engine_Frame();
    CHECK(i > 280 && i < 300 && EngineLevel_SameName(Engine_LevelName(), "MISSION"));    /* ten seconds */
    frames(10);
    CHECK(memcmp(title, g_fb, sizeof title) != 0 && colours() > 40);
    tap(PAL_KEY_ESCAPE);                                /* the menu over the recording */
    Engine_Frame();
    CHECK(Menu_IsOpen() && colours() > 40);
    tap(PAL_KEY_SPACE);                                 /* is the menu's then */
    tap(PAL_KEY_ESCAPE);
    frames(2);
    while (Menu_IsOpen()) { tap(PAL_KEY_ESCAPE); Engine_Frame(); }
    CHECK(EngineLevel_SameName(Engine_LevelName(), "MISSION") && Engine_FlicLooping());
    tap(PAL_KEY_SPACE);                                 /* the next one */
    frames(3);
    CHECK(EngineLevel_SameName(Engine_LevelName(), "BAMC"));
    for (i = 0; i < 400 && !Menu_IsOpen(); i++) {       /* it ends by itself: round again */
        if (i % 2) tap(PAL_KEY_RIGHT);
        Engine_Frame();
    }
    CHECK(i > 20 && i < 60 && Menu_IsOpen() && Engine_FlicLooping());   /* 4 s, moved on by 0.1 s a frame */
    CHECK(new_game() == want);

    /* From the middle of a recording into a game. */
    Console_StuffCmd("queuedemoloop", 0);
    frames(3);
    tap(PAL_KEY_ESCAPE); Engine_Frame(); tap(PAL_KEY_SPACE);
    frames(40);
    CHECK(EngineLevel_SameName(Engine_LevelName(), "MISSION") && EnginePlayers_Song() == 5);
    CHECK(new_game() == want);
    CHECK(EnginePlayers_Song() == 1);

    /* Without recordings there is the menu, and leaving it starts a game. */
    CHECK(unlink("DEMO1.DEM") == 0 && unlink("demo2.dem") == 0);
    Console_StuffCmd("queuedemoloop", 0);
    frames(3);
    CHECK(Menu_IsOpen() && !Engine_FlicLooping());
    Menu_Close();
    frames(2);
    CHECK(EngineLevel_InGame());
}

/* --demo-follow in a process of its own, for its end cannot be taken back. Returns 1 when it
 * goes on, 0 when it asks the program to end; the level he came from is in the exit code. */
static int follow(const Rec *r, const char *map, const char *from)
{
    char *args[] = { "t", "--map", (char *)map, "--demo-follow", "follow.dem", NULL };
    int   i = 3, state = 0;
    pid_t child;

    save(r, "follow.dem");
    fflush(stdout);
    if ((child = fork()) == 0) {
        if (Config_Load(5, args) != CONFIG_OK || EngineDemo_Option(5, args, &i) != 1 || EngineDemo_Begin() != 0)
            _exit(9);
        _exit(Engine_QuitRequested() ? 0 : EngineLevel_SameName(Engine_FromLevel(), from) ? 1 : 2);
    }
    CHECK(child > 0 && waitpid(child, &state, 0) == child && WIFEXITED(state));
    return WEXITSTATUS(state);
}

static void test_follow(const Rec *one)
{
    static const char kick[] = "\x21" "bye";
    Rec late = { NULL, 0 }, nobody = { NULL, 0 };

    CHECK(EngineLevel_LoadForDemo("MISSION"));
    CHECK(follow(one, "MAPS\\MISSION.VBM", "downtown") == 1);
    CHECK(follow(one, "mission", "downtown") == 1);
    CHECK(follow(one, "MAPS\\COMPANY.VBM", "") == 0);      /* another level than the recording's */
    add(&late, one, 3.0f, 0.5f);                            /* he appears half a second in */
    CHECK(follow(&late, "MAPS\\MISSION.VBM", "downtown") == 1);
    add(&nobody, one, 0.05f, 0.0f);                         /* his name, but never the actor */
    message(&nobody, 0.1f, kick, sizeof kick);
    CHECK(follow(&nobody, "MAPS\\MISSION.VBM", "") == 0);
    free(late.d);
    free(nobody.d);
}

/* The recording's player has no powers, ours has the monitor's picture: it goes while the recording is played and is
 * back afterwards, whatever ended it: EngineDemo_Stop, the recording's end under --playdemo, or --frames. */
static void test_powers(const Rec *two)
{
    static uint8_t    fb[64000];
    static const char kick[] = "\x21" "bye";
    char             *args[] = { "t", "--playdemo", "short.dem", "--frames", "9000", NULL };
    WorldPlayer      *p = &EnginePlayers_Table()->p[0];
    const uint32_t    had = p->powers;
    Rec               cut = { NULL, 0 };
    int               way, i, n;

    add(&cut, two, 1.0f, 0.0f);
    message(&cut, 1.1f, kick, sizeof kick);
    save(&cut, "short.dem");
    free(cut.d);
    Menu_Close();
    p->powers = 2u;
    Engine_FollowPowers(p->powers);
    CHECK(Engine_BlackAndWhite());
    CHECK(EngineDemo_Play("short.dem") && EngineDemo_Draw(fb, 0.033f) && EngineDemo_Stat()->flags == 0u);
    Engine_FollowPowers(EngineDemo_Stat()->flags);            /* as the demo loop does */
    CHECK(!Engine_BlackAndWhite());
    EngineDemo_Stop();
    CHECK(Engine_BlackAndWhite());
    (void)Console_SetFloat(Console_FindVariable("gpu_renderer"), 1.0f);
    for (way = 0; way < 2; way++) {
        i = 1;
        CHECK(EngineDemo_Option(5, args, &i) == 1 && EngineDemo_Begin() == 1 && !EngineDemo_Watched());
        for (n = 0; n < 5; n++)
            CHECK(EngineDemo_Frame(n, 0.033f));
        CHECK(!Engine_BlackAndWhite() && !Engine_QuitRequested());
        if (way == 0) {                   /* who draws is followed here, too: there is no chip, and the menu knows */
            Menu_Open();
            Menu_Move(4); Menu_Activate(); Menu_Move(2); Menu_Activate(); Menu_Activate();
            CHECK(strcmp(Menu_Title(), "VIDEO MODES") == 0 && Menu_ItemNote(0)[0] != '\0');
            Menu_Close();
        }
        for (; way == 1 && n < 200 && !Engine_QuitRequested(); n++)
            (void)EngineDemo_Frame(n, 0.033f);
        CHECK((way == 1) == Engine_QuitRequested() && (way == 1) == Engine_BlackAndWhite());
        EngineDemo_Shutdown();
        CHECK(Engine_BlackAndWhite());
    }
    (void)Console_SetFloat(Console_FindVariable("gpu_renderer"), 0.0f);
    p->powers = had;
    Engine_FollowPowers(had);
}

int main(int argc, char **argv)
{
    char    *args[] = { "t", "--vpk", "TNP.VPK", "--vpk", "MAPS.VPK", "--map", "MAPS\\COMPANY.VBM", "--flics", NULL };
    Rec      one, two, cut = { NULL, 0 };
    uint32_t a, b;
    int      i = 7, h, stride;

    if (argc < 4) {
        printf("SKIP: no packs given\n");
        return 0;
    }
    one = load(argv[3], "DEMO1.DEM");
    two = load(argv[3], "DEMO2.DEM");
    if (one.d == NULL || two.d == NULL) {
        printf("SKIP: no recordings\n");
        return 0;
    }
    (void)unlink("TNP.VPK"); (void)unlink("MAPS.VPK");
    CHECK(symlink(argv[1], "TNP.VPK") == 0 && symlink(argv[2], "MAPS.VPK") == 0);
    add(&cut, &one, 4.0f, 0.0f); save(&cut, "DEMO1.DEM");
    cut.n = 0; free(cut.d);
    add(&cut, &two, 4.0f, 0.0f); save(&cut, "demo2.dem");
    free(cut.d);

    if (Config_Load(8, args) != CONFIG_OK || Engine_InitSubsystems() != ENGINE_OK)
        return 2;
    EngineLevel_Init();
    EnginePlayers_Init();
    CHECK(Engine_FlicOption(8, args, &i) == 1);
    (void)Engine_SpawnWorldEntities();
    EnginePlayers_OnPlayerSpawned(Engine_FindPlayerSlot());
    Engine_SetFixedStep(1.0 / 30.0);
    CHECK(PAL_Video_GetFramebuffer(&g_fb, &stride, &h) == PAL_OK && stride == 320 && h == 200);
    frames(3);
    (void)new_game();                                   /* the one booted into is a little different */
    a = new_game();
    b = new_game();
    CHECK(a == b);                                      /* or the comparison means nothing */
    test_loop(a);
    EngineLevel_LeaveGame(0);
    test_changes_level(&one, &two);
    CHECK(new_game() == a);
    EngineLevel_LeaveGame(0);
    test_follow(&one);
    test_powers(&two);
    PAL_FS_FreeFile(one.d);
    PAL_FS_FreeFile(two.d);
    EngineDemo_Shutdown();
    EnginePlayers_Shutdown();
    EngineLevel_Shutdown();
    Engine_ShutdownSubsystems();
    printf("engine_demo_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
