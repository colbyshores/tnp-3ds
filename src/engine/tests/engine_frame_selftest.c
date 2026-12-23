/*
 * engine_frame_selftest.c — the clocks of the frame loop, the rule variables of a new game
 * and the --script reader, with the real packs and the whole engine except engine_main.c.
 * PAL_Time_Seconds, PAL_Video_GetFramebuffer and Scene_SetAnimTime are wrapped (-Wl,--wrap=).
 *
 * Usage: engine_frame_selftest TNP.VPK MAPS.VPK      writes FRAME.TMP, FRAME.PPM here
 *
 * Provenance: original.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "config/config.h"
#include "console/console.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_script.h"
#include "engine_subsystems.h"
#include "menu/menu.h"
#include "pal.h"
#include "render/sprite/sprite.h"
#include "tex/tex.h"
#include "world/world.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static double g_now, g_anim = -1.0;
static int    g_stride;                     /* not 0: what the framebuffer claims */
double     __wrap_PAL_Time_Seconds(void) { return g_now; }
void       __real_Scene_SetAnimTime(float t);
void       __wrap_Scene_SetAnimTime(float t) { g_anim = (double)t; __real_Scene_SetAnimTime(t); }
pal_result __real_PAL_Video_GetFramebuffer(uint8_t **p, int *stride, int *h);
pal_result __wrap_PAL_Video_GetFramebuffer(uint8_t **p, int *stride, int *h)
{
    pal_result r = __real_PAL_Video_GetFramebuffer(p, stride, h);
    if (g_stride == 1) *stride = 0;
    if (g_stride == 2) *stride = -320;
    if (g_stride == 3) *h = 0;
    return r;
}

static double game(void) { return (double)World_Time(Engine_World()); }
static void run(int n, double dt) { while (n-- > 0) { g_now += dt; Engine_Frame(); } }
static int near(double a, double b) { return fabs(a - b) < 0.002; }

static void test_clocks(void)
{
    double t, real;

    /* The first two frames of a level: 0.1 s each however short they are, then the clock. */
    g_now = 40.0;                           /* the packs took this long to open */
    Engine_LevelStarted();
    t = game();
    run(1, 0.01); CHECK(near(game() - t, 0.1));
    run(1, 0.01); CHECK(near(game() - t, 0.2));
    run(1, 0.01); CHECK(near(game() - t, 0.21));
    CHECK(near(Engine_TotalTime(), 40.03));

    /* A hitch counts 0.1 s of game time, 5 s of real time; a frame without time 0.001. */
    t = game(); real = Engine_TotalTime();
    run(1, 5.0);
    CHECK(near(game() - t, 0.1) && near(Engine_TotalTime() - real, 5.0));
    t = game();
    run(10, 0.0);
    CHECK(near(game() - t, 0.01));
    CHECK(near(g_anim, game()));            /* the view draws the game's time */

    /* The menu: real time only. */
    t = game(); real = Engine_TotalTime();
    Menu_Open();
    run(600, 0.05);
    CHECK(game() == t && near(g_anim, t) && near(Engine_TotalTime() - real, 30.0));
    Menu_Close();
    run(1, 0.02);
    CHECK(near(game() - t, 0.02) && near(g_anim - t, 0.02));

    /* The same at an exit, where the marker on the map goes on blinking. */
    t = game(); real = Engine_TotalTime();
    EngineLevel_OfferGoto("PRISON");
    run(200, 0.05);
    CHECK(EngineLevel_IsFrozen() && game() == t && near(Engine_TotalTime() - real, 10.0));
    EngineLevel_Cancel();
    run(1, 0.02);
    CHECK(near(game() - t, 0.02) && near(g_anim, game()));

    /* A scripted run counts steps, not the clock. */
    Engine_SetFixedStep(1.0 / 30.0);
    t = game(); real = Engine_TotalTime();
    run(30, 7.0);
    CHECK(near(game() - t, 1.0) && near(Engine_TotalTime() - real, 1.0));
    Engine_SetFixedStep(0.0);
}

/* 0x47d4e0 registers rule_skill 2 and rule_handicap 0; names have no case. */
static void test_rules(void)
{
    ConsoleCvar *skill = Console_FindVariable("rule_skill"), *handicap = Console_FindVariable("rule_handicap");
    float        v = -1.0f;

    CHECK(skill != NULL && skill == Console_FindVariable("RULE_SKILL"));
    CHECK(handicap != NULL && handicap == Console_FindVariable("RULE_HANDICAP"));
    CHECK(Console_GetFloat("rule_skill", -1.0f) == 2.0f && Console_GetFloat("rule_handicap", -1.0f) == 0.0f);
    CHECK(World_GetNatural(Engine_World(), "rule_skill", &v) && v == 2.0f);
    Console_StuffCmd("rule_skill 1", 1);
    run(2, 0.03);
    CHECK(World_GetNatural(Engine_World(), "rule_skill", &v) && v == 1.0f);
    (void)World_SetNatural(Engine_World(), "rule_skill", 3.0f);     /* and back from a script */
    run(2, 0.03);
    CHECK(Console_GetFloat("rule_skill", -1.0f) == 3.0f);
}

static int keys_only(const char *text)
{
    FILE *f = fopen("FRAME.TMP", "wb");
    fputs(text, f);
    fclose(f);
    CHECK(EngineScript_Load("FRAME.TMP"));
    return EngineScript_KeysOnly();
}

static void test_script(void)
{
    char long_line[400];

    CHECK(!EngineScript_KeysOnly());                    /* nothing loaded */
    CHECK(keys_only("# a route\r\n\r\n10 down up\r\n20 up up\r\n 30 down [ \n"));
    CHECK(keys_only("1 down f6\n3 up f6\n60 down f8\n62 up f8\n"));      /* a player can, too */
    {
        static char *const run[] = { "t", "--vpk", "a", "--menu", "--keys-only", "--frames", "9", "--script", "k",
                                     "--no-intro", "--media", "+m", "--map", "x", "--window", "--zone-mb", "16" };
        static char *const no[] = { "--demo-state", "--dump-frame", "--dump-actors", "--playdemo", "--demo-follow",
                                    "--netudp", "--trace-player", "--profile", "--anim-time", "+map", "x" };
        char  *one[3] = { "t", "--keys-only", NULL };
        size_t k;

        CHECK(EngineScript_KeysOptions((int)(sizeof run / sizeof run[0]), (char **)run));
        for (k = 0; k < sizeof no / sizeof no[0]; k++) {
            one[2] = no[k];
            CHECK(!EngineScript_KeysOptions(3, one));
        }
    }
    CHECK(!keys_only("10 down up\n20 warp 0 0 0\n"));
    CHECK(!keys_only("10 down up\n20 cmd map GENERATE\n"));
    CHECK(!keys_only("10 down up\n20 shot x.ppm\n"));
    CHECK(!keys_only("10 state\n"));
    CHECK(!keys_only("10 tap e\n"));
    CHECK(!keys_only("10 down\n"));
    CHECK(!keys_only("10 down nosuchkey\n"));
    CHECK(!keys_only("10 down up warp\n"));
    CHECK(!keys_only("x 10 down up\n10 down up\n"));    /* skipped in a run, not in a proof */
    CHECK(!keys_only("1x down up\n"));
    CHECK(!keys_only("99999999999 down up\n"));
    CHECK(!keys_only("# nothing\n"));
    memset(long_line, ' ', sizeof long_line);
    memcpy(long_line, "10 down up", 10);
    memcpy(long_line + 380, "cmd quit\n", 10);
    CHECK(!keys_only(long_line));

    /* A directive longer than any is left out whole: its tail used to become the argument. */
    (void)Console_AddVariable("frame_test", 0.0f, 0.0f, 9.0f, 0, NULL, NULL);
    CHECK(!keys_only("5 cmdcmdcmd frame_test 7\n5 cmdframe_test 8\n6 cmd frame_test 5\n"));
    EngineScript_Input(5);
    run(1, 0.03);
    CHECK(Console_GetFloat("frame_test", -1.0f) == 0.0f);
    EngineScript_Input(6);
    run(1, 0.03);
    CHECK(Console_GetFloat("frame_test", -1.0f) == 5.0f);

    /* A framebuffer without a size makes no picture. */
    (void)keys_only("5 shot FRAME.PPM\n");
    for (g_stride = 1; g_stride <= 3; g_stride++) {
        (void)remove("FRAME.PPM");
        EngineScript_Present(5);
        CHECK(fopen("FRAME.PPM", "rb") == NULL);
    }
    g_stride = 0;
    EngineScript_Present(5);
    CHECK(remove("FRAME.PPM") == 0);
}

static uint8_t g_seen[5][320 * 200];
static void look(int n)
{
    uint8_t *px;
    int      stride, h, y;

    run(1, 0.0);
    if (__real_PAL_Video_GetFramebuffer(&px, &stride, &h) == PAL_OK)
        for (y = 0; y < 200; y++)
            memcpy(g_seen[n] + y * 320, px + y * stride, 320);
}

static int differ(int a, int b, int x, int y, int w, int h)
{
    int i, k, n = 0;

    for (i = y; i < y + h; i++)
        for (k = x; k < x + w; k++)
            n += g_seen[a][i * 320 + k] != g_seen[b][i * 320 + k];
    return n;
}

/* setPower's bits: 2 = a remote monitor's picture (0x482550), 1 = the goggles (0x486ac0). */
static void test_powers(void)
{
    WorldPlayer *me = &EnginePlayers_Table()->p[0];
    Entity      *e;
    uint8_t      colour[768], grey[768];
    uint32_t     flags, was;
    int          i, wrong = 0;

    look(0);
    CHECK(!Engine_BlackAndWhite() && Engine_ScreenPalette(colour));
    me->powers |= 2u;
    look(1);
    CHECK(Engine_BlackAndWhite() && Engine_ScreenPalette(grey));
    for (i = 0; i < 256; i++) {
        const uint8_t *raw = Tex_Palette() + i * 3;

        wrong += grey[i * 3] != (raw[0] + raw[1] + raw[2]) / 3 || grey[i * 3 + 1] != grey[i * 3] ||
                 grey[i * 3 + 2] != grey[i * 3];
    }
    CHECK(wrong == 0 && memcmp(colour, grey, sizeof grey) != 0);
    CHECK(differ(0, 1, 0, 0, 60, 34) > 500 && differ(0, 1, 262, 0, 58, 34) > 500);     /* no status bar */
    CHECK(differ(0, 1, 0, 60, 320, 140) == 0);
    Menu_Open();                          /* the menu has its colours */
    CHECK(!Engine_BlackAndWhite() && Engine_ScreenPalette(grey) && memcmp(colour, grey, sizeof grey) == 0);
    Menu_Close();
    CHECK(Engine_BlackAndWhite());
    me->powers &= ~2u;
    look(1);
    CHECK(!Engine_BlackAndWhite() && differ(0, 1, 0, 0, 320, 200) == 0);
    Console_StuffCmd("blackandwhite", 1);                         /* without a number: the other way */
    run(1, 0.0);
    CHECK(Engine_BlackAndWhite());
    Console_StuffCmd("blackandwhite", 1);
    run(1, 0.0);
    CHECK(!Engine_BlackAndWhite());
    Console_StuffCmd("blackandwhite 7", 1);
    run(1, 0.0);
    CHECK(Engine_BlackAndWhite());
    Console_StuffCmd("blackandwhite 0", 1);
    run(1, 0.0);
    CHECK(!Engine_BlackAndWhite());

    /* The player himself is warm now: that shows through the goggles only. */
    e = Entity_At(Engine_EntityPool(), me->entity);
    was = Entity_Flags(e);                /* a player is warm by himself */
    flags = was & ~SPRITE_AF_WARM;
    Entity_SetRaw(e, 0x11cu / 4u, flags | SPRITE_AF_WARM);
    look(1);
    CHECK(differ(0, 1, 0, 0, 320, 200) == 0);
    me->powers |= 1u;
    look(2);
    CHECK(differ(0, 2, 0, 0, 320, 200) > 50);
    /* One that only they show */
    Entity_SetRaw(e, 0x11cu / 4u, flags | SPRITE_AF_WARM | SPRITE_AF_GOGGLES);
    look(3);
    CHECK(differ(2, 3, 0, 0, 320, 200) == 0);
    Entity_SetRaw(e, 0x11cu / 4u, flags | SPRITE_AF_GOGGLES);
    look(3);
    CHECK(differ(2, 3, 0, 0, 320, 200) > 50);
    Entity_SetRaw(e, 0x11cu / 4u, flags | SPRITE_AF_WARM | SPRITE_AF_GOGGLES);
    me->powers = 0u;
    look(4);
    CHECK(differ(3, 4, 0, 0, 320, 200) == 0);
    Entity_SetRaw(e, 0x11cu / 4u, was);
    look(4);
    CHECK(differ(0, 4, 0, 0, 320, 200) == 0);
}

int main(int argc, char **argv)
{
    char *args[] = { "t", "--vpk", "", "--vpk", "", "--map", "MAPS\\COMPANY.VBM", NULL };

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) {
        printf("SKIP: no packs given\n");
        return 0;
    }
    args[2] = argv[1]; args[4] = argv[2];
    if (Config_Load(7, args) != CONFIG_OK || PAL_Init() != PAL_OK || Engine_InitSubsystems() != ENGINE_OK)
        return 2;
    EngineLevel_Init();
    EnginePlayers_Init();
    CHECK(Engine_SpawnWorldEntities() > 0);
    test_clocks();
    test_powers();
    test_rules();
    test_script();
    (void)remove("FRAME.TMP");
    CHECK(World_FaultCount(Engine_World()) == 0u);
    EnginePlayers_Shutdown();
    EngineLevel_Shutdown();
    Engine_ShutdownSubsystems();
    printf("engine_frame_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
