/*
 * engine_second_selftest.c — a machine with a second, touched screen and a pad that arrives
 * as keys (the 3DS), played on the desktop: the tabs and the mouse look, when the page is
 * drawn again, what a movie leaves behind, the first picture, the joystick, and a settings
 * file that does not fit.
 *
 * Link with -Wl,--wrap= PAL_Video_SecondScreen, PAL_Video_PresentSecond, PAL_Input_Touch,
 * PAL_Input_Gamepad, PAL_Input_SetMouseHandler, PAL_Time_Seconds, PAL_FS_Flush,
 * Engine_FlicFrame.
 * Usage: engine_second_selftest TNP.VPK MAPS.VPK (absolute paths), in an empty directory.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "config/config.h"
#include "config/userdef.h"
#include "console/console.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "hud/hud_effects.h"
#include "hud/hud_pdd.h"
#include "input/input.h"
#include "menu/menu.h"
#include "render/video_sink.h"
#include "scene/scene.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

#define W 320
#define H 240
static uint8_t g_picture[W * H];
static int     g_presents, g_touch, g_x, g_y, g_asked, g_full, g_height = H;
static double  g_now = 100.0;

pal_result __real_PAL_FS_Flush(pal_file f);
int        __wrap_PAL_Video_SecondScreen(int *w, int *h) { g_asked++; *w = W; *h = g_height; return 1; }
pal_result __wrap_PAL_Video_PresentSecond(const uint8_t *p, int w, int h)
{ CHECK(w == W && h == H); memcpy(g_picture, p, sizeof g_picture); g_presents++; return PAL_OK; }
int        __wrap_PAL_Input_Touch(int *x, int *y) { if (g_touch) { *x = g_x; *y = g_y; } return g_touch; }
int        __wrap_PAL_Input_Gamepad(int i, float a[6], unsigned *b)
{ if (i != 0) return 0; if (a != NULL) { memset(a, 0, 6 * sizeof *a); a[0] = 1.0f; } if (b != NULL) *b = 0; return 2; }
double     __wrap_PAL_Time_Seconds(void) { return g_now; }
pal_result __wrap_PAL_FS_Flush(pal_file f) { return g_full ? PAL_ERROR : __real_PAL_FS_Flush(f); }

static int g_movie;
int __real_Engine_FlicFrame(double step);
int __wrap_Engine_FlicFrame(double step) { return g_movie ? 1 : __real_Engine_FlicFrame(step); }

static pal_mouse_fn g_mouse;
void __real_PAL_Input_SetMouseHandler(pal_mouse_fn fn);
void __wrap_PAL_Input_SetMouseHandler(pal_mouse_fn fn) { g_mouse = fn; __real_PAL_Input_SetMouseHandler(fn); }

/* One frame, as the console does it: the pump reports a drag, then the frame draws. */
static void frame(void) { g_now += 0.05; Engine_Frame(); }
static void press(int x, int y) { g_touch = 1; g_x = x; g_y = y; frame(); }
static void drag(int dx) { g_x += dx; g_mouse(dx, 0, 0); frame(); }
static void lift(void) { g_touch = 0; frame(); }
static float yaw(void)
{ return Entity_GetFloat(Entity_At(Engine_EntityPool(), Engine_FindPlayerSlot()), ENTITY_O_YAW / 4u); }
static uint32_t picture(void)
{
    uint32_t h = 2166136261u;
    size_t   i;
    for (i = 0; i < sizeof g_picture; i++) h = (h ^ g_picture[i]) * 16777619u;
    return h;
}

static void test_screen(void)
{
    uint32_t map, page, again;
    float    before;
    int      n, i;

    Engine_SetFixedStep(0.05);
    EnginePlayers_Pdd()->openSection = PDD_WEAPON;      /* a script opens a page at once */
    CHECK(g_presents == 0);
    {
        /* A4: the page is not over the very first picture: drawn there now, it changes it. */
        static uint8_t a[W * 200];
        uint8_t       *fb;
        int            stride, h;

        Engine_Frame();
        CHECK(PAL_Video_GetFramebuffer(&fb, &stride, &h) == PAL_OK && stride == W && h == 200);
        memcpy(a, fb, sizeof a);
        CHECK(g_presents == 1 && EnginePlayers_Pdd()->openSection == -1);
        EnginePlayers_Pdd()->openSection = PDD_WEAPON;
        CHECK(Engine_DrawPdd(a, W, 200, 135) > 0);
        EnginePlayers_Pdd()->openSection = -1;
        for (i = n = 0; i < W * 135; i++) n += a[i] != fb[i];
        CHECK(n > W * 135 / 4);
    }
    page = picture();
    press(20, 90); lift();                              /* back to its tab: nothing new */
    /* Tabs: left column 0..3, right column 4..7; the map is the first on the right. */
    press(300, 90);
    map = picture();
    CHECK(map != page && g_presents == 2);

    /* A2: the map is looked at every two seconds, whatever the phase, and stays lit. */
    lift();
    n = g_presents;
    for (i = 0; i < 200; i++) {
        /* The level goes on meanwhile, and what it changes on any page is one more picture. */
        const EnginePdd was = *EnginePlayers_Pdd();
        frame();
        n += memcmp(&was, EnginePlayers_Pdd(), sizeof was) != 0;
    }
    CHECK(g_presents <= n && picture() == map);
    for (i = 0; i < 7; i++) {
        press(20, 90); lift(); frame(); press(300, 90); lift();
        CHECK(picture() == map);
    }

    /* A1: a drag that began on a tab turns nobody, one from the middle does. */
    before = yaw();
    press(20, 90);
    drag(9); drag(40); drag(60);
    CHECK(yaw() == before);
    lift();
    press(160, 100);
    drag(7);
    CHECK(yaw() != before);
    drag(130);
    before = yaw();
    drag(5);                                            /* over the tabs: still looking */
    CHECK(yaw() != before);
    page = picture();
    lift();

    /* A3: a finger that ends a movie presses no tab when the game is back. */
    press(300, 90); lift();
    g_touch = 1; g_x = 20; g_y = 90;
    g_movie = 1;
    for (i = 0; i < 3; i++) frame();
    g_movie = 0;
    before = yaw();
    drag(9);                                            /* already in the first frame */
    CHECK(yaw() == before);
    frame(); drag(5);
    CHECK(picture() == map && yaw() == before);
    lift();
    press(20, 90);
    CHECK(picture() == page && picture() != map);       /* the next press does */
    lift();

    /* The message log is a page like the others: a new line shows up in two seconds. */
    press(300, 160); lift();
    again = picture();
    Hud_Effects_PushChat("a line of the log", 0);
    for (i = 0; i < 45; i++) frame();
    CHECK(picture() != again);
    CHECK(g_asked == 1);
}

/* The stick arrives as keys: JOYSTICK, even from an old settings file, adds nothing to it. */
static void test_pad(void)
{
    int   i;
    float a;

    Console_StuffCmd("JOYSTICK 1", 0);
    for (i = 0; i < 5; i++) frame();
    a = yaw();
    for (i = 0; i < 20; i++) frame();
    CHECK(Console_GetFloat("JOYSTICK", 0.0f) == 1.0f);
    CHECK(yaw() == a);
    Menu_Open();
    Menu_Move(4); Menu_Activate(); Menu_Activate();     /* Options, Controls */
    CHECK(strcmp(Menu_ItemName(1), "Joystick") == 0 && Menu_ItemGreyed(1) && Menu_ItemGreyed(2) &&
          Menu_ItemGreyed(3) && !Menu_ItemGreyed(4) && !Menu_ItemGreyed(0) && !Menu_ItemGreyed(5));
    Menu_Close();
}

static long size_of(const char *name)
{
    FILE *f = fopen(name, "rb");
    long  n = -1;
    if (f != NULL) { fseek(f, 0, SEEK_END); n = ftell(f); fclose(f); }
    return n;
}

/* The card is full, which shows only when the buffer goes out: the old settings stay. */
static void test_full(void)
{
    long n = 0;

    CHECK(Userdef_Save() == 1 && (n = size_of(USERDEF_FILE)) > 0);
    Console_StuffCmd("GAMMA 0.25", 0);
    g_full = 1;
    CHECK(Userdef_Save() == 0 && size_of(USERDEF_FILE) == n && size_of("userdef.tmp") < 0);
    g_full = 0;
    CHECK(Userdef_Save() == 1 && size_of(USERDEF_FILE) == n + 1);    /* 0.8 -> 0.25 */
}

int main(int argc, char **argv)
{
    char *args[] = { "t", "--vpk", argc > 2 ? argv[1] : "", "--vpk", argc > 2 ? argv[2] : "",
                     "--map", "MAPS\\COMPANY.VBM", NULL };

    if (argc < 3) {
        printf("SKIP: no packs given\n");
        return 0;
    }
    if (argc > 3)
        g_height = 0;                                   /* a screen without a size is none */
    if (Config_Load(7, args) != CONFIG_OK || Engine_InitSubsystems() != ENGINE_OK)
        return 2;
    EngineLevel_Init();
    EnginePlayers_Init();
    (void)Engine_SpawnWorldEntities();
    EnginePlayers_OnPlayerSpawned(Engine_FindPlayerSlot());
    if (g_height > 0) {
        test_screen();
        test_pad();
        test_full();
    } else {
        Engine_SetFixedStep(0.05);
        frame(); frame();
        CHECK(g_asked == 1 && g_presents == 0);
    }
    EnginePlayers_Shutdown();
    EngineLevel_Shutdown();
    Engine_ShutdownSubsystems();
    (void)remove(USERDEF_FILE);
    printf("engine_second_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
