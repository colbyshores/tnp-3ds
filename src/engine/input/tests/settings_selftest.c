/*
 * settings_selftest.c — options, bindings and userdef.cfg with the whole engine linked
 * (except engine_main.c), against the real packs. Writes userdef.cfg into the current
 * directory; a TNP.CFG of its own stands in for the shipped one.
 *
 * Provenance: original.
 *
 * Usage: settings_selftest TNP.VPK MAPS.VPK
 */
#define _DEFAULT_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "audio/audio.h"
#include "config/config.h"
#include "config/userdef.h"
#include "console/console.h"
#include "engine_flic.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "gpu/gpu_scene.h"
#include "input/bind.h"
#include "input/input.h"
#include "menu/menu.h"
#include "render/video_sink.h"
#include "scene/scene.h"
#include "world/world.h"
#include "world/world_effects.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static char *g_pack[2];
static char  g_long[CON_STRING_MAX];
static const char *g_look;                /* --look, or NULL */

static void boot(int window)
{
    char *args[] = { "t", "--vpk", g_pack[0], "--vpk", g_pack[1], "--map", "MAPS\\COMPANY.VBM",
                     window ? "--menu" : "x", "--look", (char *)g_look, NULL };

    if (Config_Load(g_look != NULL ? 10 : 8, args) != CONFIG_OK || Engine_InitSubsystems() != ENGINE_OK)
        exit(2);
    EngineLevel_Init();
    EnginePlayers_Init();
    (void)Engine_SpawnWorldEntities();
    EnginePlayers_OnPlayerSpawned(Engine_FindPlayerSlot());
}

static void quit(void)
{
    EnginePlayers_Shutdown();
    EngineLevel_Shutdown();
    Engine_ShutdownSubsystems();
}

static void tap(pal_key k) { Engine_HandleKey(k, 1); Engine_HandleKey(k, 0); }

static int gi(int slot, unsigned off)
{ return Entity_GetInt(Entity_At(Engine_EntityPool(), slot), off / 4u); }

static void frames(int n)
{
    while (n-- > 0) {
        EngineLevel_Frame();
        Input_Frame(Engine_EntityPool(), Engine_FindPlayerSlot(), 1.0f / 30.0f);
        Engine_RunPlayerThink(1.0f / 30.0f);
        World_Tick(Engine_World(), 1.0f / 30.0f);
        WorldEffects_Tick(1.0f / 30.0f);
    }
}

static int has(const char *line)
{
    char   text[16384];
    FILE  *f = fopen(USERDEF_FILE, "r");
    size_t n = f != NULL ? fread(text, 1, sizeof text - 1u, f) : 0u;

    if (f != NULL) fclose(f);
    text[n] = '\0';
    return strstr(text, line) != NULL;
}

static void test_restart(void)
{
    static const struct { const char *name; float v; } set[] = {
        { "SND_VOLUME", 0.25f }, { "MIDI_VOLUME", 0.75f }, { "MOUSE", 0.0f }, { "JOYSTICK", 1.0f },
        { "MouseSensitivityX", 0.9f }, { "MouseSensitivityY", 0.1f }, { "JoySensitivityX", 0.8f },
        { "JoySensitivityY", 0.3f }, { "GAMMA", 0.65f }, { "RULE_SKILL", 3.0f }
    };
    struct stat a, b;
    size_t      i;
    char        cmd[64];
    FILE       *f;

    boot(1);
    CHECK(strcmp(Bind_Get(PAL_KEY_K), "echo hello") == 0);      /* from TNP.CFG */
    CHECK(strcmp(Bind_Get(PAL_KEY_F6), "echo six") == 0);       /* and it wins over ours */
    CHECK(strcmp(Bind_Get(PAL_KEY_W), "+forward") == 0);        /* the rest is filled in */
    CHECK(Bind_Get(PAL_KEY_P)[0] != '\0');                      /* not bound by "PRINTSCREEN" */
    CHECK(strcmp(Bind_Get(PAL_KEY_P), "sb_togglepdd") == 0);
    for (i = 0; i < sizeof set / sizeof set[0]; i++) {
        snprintf(cmd, sizeof cmd, "%s %g", set[i].name, (double)set[i].v);
        Console_StuffCmd(cmd, 0);
    }
    Console_StuffCmd("bind j +attack;unbind w;bind u \"impulse 4\";joy7 dropitem;mouse2 +use", 0);
    CHECK(access(USERDEF_FILE, F_OK) != 0);
    Engine_UpdateSubsystems();
    Menu_Close();
    Engine_UpdateSubsystems();              /* the menu was open, and is not any more */
    CHECK(has("SND_VOLUME 0.25\n") || has("SND_VOLUME 0.25"));
    CHECK(has("bind j +attack\n") && has("bind u \"impulse 4\"\n") && has("joy7 dropitem\n"));
    CHECK(!has("bind w") && has("mouse2 +use\n"));
    CHECK(access("userdef.tmp", F_OK) != 0);
    quit();

    f = fopen("tnp.cfg", "a");                  /* before the player's settings are known: no */
    fputs("writeconfig\n", f);
    fclose(f);
    boot(1);
    for (i = 0; i < sizeof set / sizeof set[0]; i++)
        CHECK(fabsf(Console_GetFloat(set[i].name, -9.0f) - set[i].v) < 1e-5f);
    CHECK(strcmp(Bind_Get(PAL_KEY_J), "+attack") == 0 && Bind_Get(PAL_KEY_W)[0] == '\0');
    CHECK(strcmp(Bind_Get(PAL_KEY_U), "impulse 4") == 0 && strcmp(Bind_Get(BIND_PAD(6)), "dropitem") == 0);
    CHECK(strcmp(Bind_Get(PAL_KEY_K), "echo hello") == 0);
    Console_StuffCmd("SND_VOLUME 0.375;writeconfig", 0);
    CHECK(has("SND_VOLUME 0.375\n") && stat(USERDEF_FILE, &a) == 0);
    quit();
    CHECK(stat(USERDEF_FILE, &b) == 0 && a.st_ino == b.st_ino);     /* nothing new, not written */

    /* A run nobody plays neither reads nor writes it, not even when told to. */
    boot(0);
    Console_StuffCmd("SND_VOLUME 0.5;writeconfig", 0);
    CHECK(stat(USERDEF_FILE, &b) == 0 && a.st_ino == b.st_ino && a.st_size == b.st_size);
    CHECK(Console_GetFloat("SND_VOLUME", 0.0f) == 0.5f && strcmp(Bind_Get(PAL_KEY_W), "+forward") == 0);
    Console_StuffCmd("SND_VOLUME 1", 0);
    quit();
    CHECK(stat(USERDEF_FILE, &b) == 0 && a.st_ino == b.st_ino && a.st_size == b.st_size);

    /* A damaged file leaves a playable game, and one that cannot be replaced stays. */
    {
        FILE *f = fopen(USERDEF_FILE, "w");
        int   k;
        for (k = 0; k < 9000; k++) fputc(k * 7919 % 255 + 1, f);
        fputs("\nbind\nbind x\nmouse1\njoy99 z\nbind \"\" q\nSND_VOLUME nan\nGAMMA 99\n", f);
        fclose(f);
    }
    boot(1);
    CHECK(Console_GetFloat("GAMMA", 0.0f) == 1.0f && Console_GetFloat("SND_VOLUME", 0.0f) == 0.5f);
    CHECK(mkdir("userdef.tmp", 0755) == 0 && Userdef_Save() == 0 && has("joy99 z"));
    rmdir("userdef.tmp");
    CHECK(Userdef_Save() == 1 && has("GAMMA 1\n"));
    quit();
    (void)remove(USERDEF_FILE);
}

/* --look and --renderer hold for a run and leave the settings alone, until somebody chooses. (The renderer itself
 * depends on a chip, which a test may not have: only what is asked for is looked at.) */
static void test_command_line(void)
{
    g_look = "original";
    boot(1);
    CHECK(Console_GetFloat("gpu_shadows", -1.0f) == 1.0f && Engine_MenuValue("gpu_shadows", -1.0f) == 0.0f);
    CHECK(Userdef_Save() >= 0 && !has("gpu_shadows 0"));
    quit();
    g_look = NULL;
    boot(1);                              /* the next run knows nothing of it */
    CHECK(Engine_MenuValue("gpu_shadows", -1.0f) == 1.0f && Console_GetFloat("gpu_light", -1.0f) == 1.0f);
    CHECK(Console_GetFloat("gpu_renderer", -1.0f) == 1.0f);
    quit();
    g_look = "combined";
    boot(1);
    (void)Console_SetFloat(Console_FindVariable("gpu_shadows"), 0.0f);     /* as the menu does */
    CHECK(Engine_MenuValue("gpu_shadows", -1.0f) == 0.0f);
    CHECK(Userdef_Save() == 1 && has("gpu_shadows 0"));
    quit();
    boot(1);                              /* the command line first, for this run */
    CHECK(Console_GetFloat("gpu_shadows", -1.0f) == 0.0f && Engine_MenuValue("gpu_shadows", -1.0f) == 1.0f);
    (void)Console_SetFloat(Console_FindVariable("gpu_shadows"), 0.0f);     /* the same value, but chosen */
    CHECK(Engine_MenuValue("gpu_shadows", -1.0f) == 0.0f);
    quit();
    g_look = NULL;
    (void)remove(USERDEF_FILE);
}

/* Pixels where the menu says something about its item, in the game's own font. */
static int note_pixels(void)
{
    static uint8_t fb[320 * 200];
    int            i, n = 0;

    CHECK(Menu_Font() != NULL && Menu_Draw(fb, 320, 200, Menu_Font(), 15) > 0);
    for (i = 188 * 320; i < 200 * 320; i++)
        n += fb[i] != 0;
    return n;
}

/* A choice without a chip (there is none under SDL's dummy driver): the software draws, the choice stays and is
 * saved, the menu says why, and it can be taken back. What the console changes, an open menu shows. */
static void test_no_chip(void)
{
    int i;

    boot(1);
    (void)Console_SetFloat(Console_FindVariable("gpu_renderer"), 1.0f);
    Engine_FollowRenderer();
    CHECK(!Gpu_On() && Engine_MenuValue("gpu_renderer", -1.0f) == 1.0f);
    CHECK(Userdef_Save() == 1 && has("gpu_renderer 1"));
    Menu_Open();
    Menu_Move(4); Menu_Activate(); Menu_Move(2); Menu_Activate(); Menu_Activate();
    CHECK(strcmp(Menu_Title(), "VIDEO MODES") == 0 && Menu_ItemValue(0) == 1.0f && !Menu_ItemGreyed(0));
    CHECK(note_pixels() > 100);
    Console_StuffCmd("gpu_renderer 0", 0);
    Engine_FollowRenderer();
    CHECK(Menu_ItemValue(0) == 0.0f && note_pixels() == 0);
    Menu_Adjust(1);
    CHECK(strcmp(Menu_PendingCommand(), "gpu_renderer 1") == 0);
    (void)Menu_TakePendingCommand();
    Menu_Adjust(-1);
    CHECK(strcmp(Menu_PendingCommand(), "gpu_renderer 0") == 0);
    (void)Menu_TakePendingCommand();
    Menu_Close();
    for (i = 0; i < 4; i++) {                 /* any number but 0 */
        static const char *const cmd[4] = { "blackandwhite 01", "blackandwhite 00", "blackandwhite -1", "blackandwhite 0" };

        Console_StuffCmd(cmd[i], 0);
        CHECK(Engine_BlackAndWhite() == (i % 2 == 0));
    }
    quit();
    CHECK(has("gpu_renderer 0"));
    (void)remove(USERDEF_FILE);
}

static long file_size(const char *name)
{
    struct stat st;
    return stat(name, &st) == 0 ? (long)st.st_size : -1L;
}

static void test_file(void)
{
    static const char *const follow[] = { "t", "--menu", "--demo-follow", "x.dem" };
    static const char *const watch[] = { "t", "--menu", "--playdemo", "x.dem" };
    char  name[16], cmd[64];
    float dt = 0.05f;
    long  whole;
    int   i, n;

    /* What --demo-follow sets for itself must not become the player's. */
    CHECK(Config_Load(4, (char **)follow) == CONFIG_OK && !Config_Get()->user_settings);
    CHECK(Config_Load(4, (char **)watch) == CONFIG_OK && Config_Get()->user_settings);

    /* Commands with the characters that end or split a line. */
    boot(1);
    Console_StuffCmd("unbind w;bind j \"echo one;echo two\";bind u \"a#b\";mouse3 \"x;y\"", 0);
    CHECK(strcmp(Bind_Get(PAL_KEY_J), "echo one;echo two") == 0);
    Scene_SetScreenSize(0);                             /* as the Video menu does */
    Scene_SetBlitOverlays(2);
    quit();
    CHECK(has("vid_screensize 0\n") && has("vid_blitoverlays 2\n"));
    Scene_SetScreenSize(6);
    Scene_SetBlitOverlays(0);
    boot(1);
    CHECK(strcmp(Bind_Get(PAL_KEY_J), "echo one;echo two") == 0 && Bind_Get(PAL_KEY_W)[0] == '\0');
    CHECK(strcmp(Bind_Get(PAL_KEY_U), "a#b") == 0 && strcmp(Bind_Get(PAL_KEY_MOUSE3), "x;y") == 0);
    CHECK(Scene_ScreenSizeIndex() == 0 && Scene_BlitOverlayIndex() == 2);
    Engine_SetFixedStep(dt);
    i = 0;
    do Engine_Frame(); while (Engine_FlicBusy() && ++i < 9000);     /* the intro, with the CD's files */
    EngineLevel_NewGame();                              /* ends the demo loop behind the menu */
    for (i = 0; i < 40; i++) Engine_Frame();
    CHECK(Ren_ScreenScale() == 0.5f);                   /* and the picture follows */
    Console_StuffCmd("sizedown;sizeup;sizedown", 0);    /* 0 is full: up does nothing */
    Console_StuffCmd("sizedown;sizedown", 0);
    for (i = 0; i < 40; i++) Engine_Frame();
    CHECK(Ren_ScreenScale() == (Scene_ScreenSizeIndex() == 3 ? 0.8f : -1.0f));
    Engine_SetFixedStep(0.0);
    Scene_SetScreenSize(6);
    quit();
    whole = file_size(USERDEF_FILE);

    /* Cut anywhere, the file leaves no key without its command; the one that was freed
     * comes back too, since nobody can tell. */
    CHECK(whole > 100 && truncate(USERDEF_FILE, whole / 3) == 0);
    boot(1);
    CHECK(strcmp(Bind_Get(PAL_KEY_W), "+forward") == 0 && strcmp(Bind_Get(PAL_KEY_LCTRL), "+attack") == 0);
    CHECK(strcmp(Bind_Get(PAL_KEY_MOUSE1), "+attack") == 0);
    quit();
    CHECK(truncate(USERDEF_FILE, 0) == 0);
    boot(1);
    CHECK(strcmp(Bind_Get(PAL_KEY_W), "+forward") == 0 && strcmp(Bind_Get(PAL_KEY_UP), "+forward") == 0);
    {
        FILE *f = fopen(USERDEF_FILE, "wb");            /* the rest is behind a zero byte */
        fputs("bind j x\n", f); fputc(0, f); fputs("bind w x\n# end of settings\n", f);
        fclose(f);
        quit();                                         /* (writes it anew) */
        f = fopen(USERDEF_FILE, "wb");
        fputs("bind j x\n", f); fputc(0, f); fputs("bind w x\n# end of settings\n", f);
        fclose(f);
    }
    boot(1);
    CHECK(strcmp(Bind_Get(PAL_KEY_J), "x") == 0 && strcmp(Bind_Get(PAL_KEY_W), "+forward") == 0);

    /* A file over 4 KB is one `exec` takes. */
    for (i = n = 0; i < BIND_SLOTS; i++) {
        snprintf(cmd, sizeof cmd, "echo %02d 0123456789012345678901234567890", i);
        n += Bind_Set(i, cmd);
    }
    CHECK(Userdef_Save() == 1 && file_size(USERDEF_FILE) > 4096);
    Bind_Clear();
    Console_StuffCmd("exec " USERDEF_FILE, 0);
    snprintf(cmd, sizeof cmd, "echo %02d 0123456789012345678901234567890", (int)PAL_KEY_Z);
    CHECK(n > 80 && strcmp(Bind_Get(PAL_KEY_Z), cmd) == 0 && Bind_Get(PAL_KEY_1)[0] != '\0');

    /* One that does not fit is not written, not even in part. */
    whole = file_size(USERDEF_FILE);
    memset(g_long, 'x', sizeof g_long - 1u);
    for (i = 0; i < 80; i++) {
        snprintf(name, sizeof name, "zz_long%d", i);
        (void)Console_AddStringVariable(name, g_long, CON_FLAG_ARCHIVE, NULL, NULL);
    }
    CHECK(Userdef_Save() == 0 && file_size(USERDEF_FILE) == whole);
    quit();
    (void)remove(USERDEF_FILE);
}

/* The first parameter of the last message queued for an actor, -1 when it is another type. */
static int last_message(int slot, int type)
{
    int16_t tail;

    memcpy(&tail, Entity_At(Engine_EntityPool(), slot)->bytes + 0x1ae, sizeof tail);
    return tail > 0 && Engine_World()->msg.pool[tail].type == type
         ? (int)Engine_World()->msg.pool[tail].p[0] : -1;
}

/* 0x43dba0 through the bound keys. */
static void test_inventory(void)
{
    int p, first, second, n, at;

    boot(0);
    frames(10);
    p = Engine_FindPlayerSlot();
    first = gi(p, 0x144);
    for (n = 0, at = gi(p, 0x140); at >= 0; at = gi(at, 0x140)) n++;
    printf("  %d weapons, slot %d in hand\n", n, first);
    CHECK(n >= 2);
    tap(PAL_KEY_R);
    second = gi(p, 0x144);
    CHECK(second != first && second >= 0);
    tap(PAL_KEY_Q);
    CHECK(gi(p, 0x144) == first);
    for (at = 0; at < n; at++) tap(PAL_KEY_R);
    CHECK(gi(p, 0x144) == first);           /* once round */
    /* The player's own script drops and uses: it gets messages 0x29 and 0x2b. */
    tap(PAL_KEY_G);
    CHECK(last_message(p, 0x29) == first);
    tap(PAL_KEY_RBRACKET);
    at = gi(p, 0x13c);
    CHECK(at >= 0);
    tap(PAL_KEY_F);
    CHECK(last_message(p, 0x2b) == at);
    tap(PAL_KEY_H);
    CHECK(last_message(p, 0x29) == at);
    frames(30);
    CHECK(World_FaultCount(Engine_World()) == 0u);
}

static void test_keys(void)
{
    ConsoleCvar *v = Console_FindVariable("p_CmdVertical");
    EnginePdd   *pdd = EnginePlayers_Pdd();
    int          p = Engine_FindPlayerSlot(), i;

    /* Capture takes the next key, whatever it does otherwise. */
    Menu_Open();
    for (i = 0; i < 4; i++) Menu_Move(1);
    Menu_Activate(); Menu_Activate(); Menu_Activate(); Menu_Move(13);
    CHECK(strcmp(Menu_ItemName(Menu_Selected()), "Use/Action") == 0);
    Menu_Activate();
    tap(PAL_KEY_K);
    CHECK(strcmp(Bind_Get(PAL_KEY_K), "+use") == 0 && !Menu_Capturing());
    Menu_Activate();
    tap(PAL_KEY_RSHIFT);
    CHECK(Menu_Asking());
    tap(PAL_KEY_N);
    CHECK(!Menu_Capturing() && strcmp(Bind_Get(PAL_KEY_LSHIFT), "+speed") == 0);
    Menu_Activate(); tap(PAL_KEY_ESCAPE);
    CHECK(!Menu_Capturing() && Menu_IsOpen());
    Menu_Move(-13); Menu_Activate();
    CHECK(Bind_Get(PAL_KEY_K)[0] == '\0');
    Menu_Close();
    Input_ClearMenuActions();

    /* P for the PDD, Tab for the camera, and [ ] belong to the PDD only while it is open. */
    CHECK(Input_LookHeld());
    tap(PAL_KEY_TAB);
    CHECK(!Input_LookHeld() && pdd->openSection == -1);
    tap(PAL_KEY_TAB);
    tap(PAL_KEY_P);
    CHECK(Input_LookHeld() && pdd->openSection >= 0);
    i = pdd->openSection;
    tap(PAL_KEY_RBRACKET);
    CHECK(pdd->openSection != i);
    tap(PAL_KEY_P);
    CHECK(pdd->openSection == -1);

    Engine_HandleKey(PAL_KEY_C, 1);
    frames(1);
    CHECK(Console_CvarValue(v) == -80.0f);
    Engine_HandleKey(PAL_KEY_C, 0);
    frames(1);
    CHECK(Console_CvarValue(v) == 0.0f);
    tap(PAL_KEY_PAGEDOWN);                  /* pressed and let go between two frames */
    Engine_HandleKey(PAL_KEY_PAGEDOWN, 1);
    Input_Frame(Engine_EntityPool(), p, 1.0f / 30.0f);
    Engine_RunPlayerThink(1.0f / 30.0f);
    CHECK(fabsf(Entity_GetFloat(Entity_At(Engine_EntityPool(), p), 0xa8 / 4) - 0.7853982f) < 1e-6f);
    Engine_HandleKey(PAL_KEY_PAGEDOWN, 0);
    tap(PAL_KEY_END);
    Engine_RunPlayerThink(1.0f / 30.0f);
    CHECK(Entity_GetFloat(Entity_At(Engine_EntityPool(), p), 0xa8 / 4) == 0.0f);

    /* A typed digit reaches the scripts once. */
    (void)Input_TakeImpulse();
    tap(PAL_KEY_2);
    CHECK(Input_TakeImpulse() == 2 && Input_TakeImpulse() == 0);
    quit();
}

int main(int argc, char **argv)
{
    FILE *f;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) {
        printf("SKIP: no packs given\n");
        return 0;
    }
    g_pack[0] = argv[1];
    g_pack[1] = argv[2];
    (void)remove(USERDEF_FILE);
    f = fopen("tnp.cfg", "w");
    fputs("; a comment\nbind k \"echo hello\" // and another\nbind f6 \"echo six\"\nbind PRINTSCREEN screenshot\n"
          "bind \\\t\t\t\"impulse 85\"\nbind + \"impulse 12\"\n", f);
    fclose(f);
    test_restart();
    (void)remove("tnp.cfg");
    test_command_line();
    test_no_chip();
    test_file();
    test_inventory();
    test_keys();
    printf("settings_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
