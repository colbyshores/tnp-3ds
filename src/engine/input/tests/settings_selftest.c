/*
 * settings_selftest.c — options, bindings and the settings file with the whole engine linked
 * (except engine_main.c), against the real packs. Writes into Save/ in the current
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
#include "save/save.h"
#include "scene/scene.h"
#include "world/world.h"
#include "world/world_effects.h"

#define BAD USERDEF_FOLDER "/settings.bad"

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

static void put_file(const char *text)
{
    FILE *f = fopen(USERDEF_FILE, "wb");
    fputs(text, f);
    fclose(f);
}

static long size_of_bad(void) { struct stat st; return stat(BAD, &st) == 0 ? (long)st.st_size : -1L; }

/* The userdef.cfg and the saved games of earlier versions: read once, and moved into the folder. */
static void test_old_version(void)
{
    char path[32], c = 0;
    FILE *f = fopen("userdef.cfg", "w");

    fputs("bind j +attack\nmouse2 +use\nGAMMA 0.625\n# end of settings\n", f);
    fclose(f);
    f = fopen("TNPSAVE1.SAV", "w"); fputc('1', f); fclose(f);
    f = fopen("TNPSAVE2.SAV", "w"); fputc('2', f); fclose(f);
    CHECK(mkdir(USERDEF_FOLDER, 0755) == 0);            /* no test before this one made it */
    Save_Path(2, path); f = fopen(path, "w"); fputc('n', f); fclose(f);      /* a newer one: it stays */
    boot(1);
    CHECK(strcmp(Bind_Get(PAL_KEY_J), "+attack") == 0 && Bind_Get(PAL_KEY_W)[0] == '\0');
    CHECK(Console_GetFloat("GAMMA", 0.0f) == 0.625f && has("\"GAMMA\": 0.625"));
    CHECK(access("userdef.cfg", F_OK) != 0 && access("TNPSAVE1.SAV", F_OK) != 0);
    CHECK((f = fopen(path, "r")) != NULL && (c = (char)fgetc(f)) == 'n');
    if (f != NULL) fclose(f);
    (void)remove(path);
    Save_Path(1, path);
    CHECK((f = fopen(path, "r")) != NULL && fgetc(f) == '1');
    if (f != NULL) fclose(f);
    CHECK(remove(path) == 0 && remove("TNPSAVE2.SAV") == 0 && access(USERDEF_FOLDER "/userdef.cfg", F_OK) == 0);
    quit();
    f = fopen("userdef.cfg", "w"); fputs("GAMMA 0.125\n", f); fclose(f);    /* another program's: it stays */
    boot(1);
    quit();
    CHECK(remove(USERDEF_FOLDER "/userdef.cfg") == 0);
    boot(1);
    quit();
    CHECK(remove("userdef.cfg") == 0 && access(USERDEF_FOLDER "/userdef.cfg", F_OK) != 0);
    f = fopen("userdef.cfg", "w"); fputs("GAMMA 0.125\n# end of settings\n", f); fclose(f);  /* ours: the power went before it was moved */
    boot(1);
    CHECK(Console_GetFloat("GAMMA", 0.0f) == 0.625f && access("userdef.cfg", F_OK) != 0);
    quit();
    (void)remove(USERDEF_FILE);
    boot(1);                                            /* gone, and not back */
    CHECK(strcmp(Bind_Get(PAL_KEY_W), "+forward") == 0 && Console_GetFloat("GAMMA", 0.0f) != 0.625f);
    quit();
    (void)remove(USERDEF_FILE);
    (void)remove(USERDEF_FOLDER "/userdef.cfg");
}

/* What was set for network games is there the next time. */
static void test_network(void)
{
    (void)remove(USERDEF_FILE);
    boot(1);
    CHECK(strcmp(Console_GetString("name", ""), "Player") == 0 && Console_GetFloat("host_game", 0.0f) == 1.0f);
    Console_StuffCmd("name \"Two Words\";net_address 10.0.0.7;host_map SEWER;host_bots 5;host_game 2", 0);
    Engine_UpdateSubsystems();
    frames(2);
    quit();
    boot(1);
    CHECK(strcmp(Console_GetString("name", ""), "Two Words") == 0 && strcmp(Console_GetString("net_address", ""), "10.0.0.7") == 0);
    CHECK(strcmp(Console_GetString("host_map", ""), "SEWER") == 0 && Console_GetFloat("host_bots", 0.0f) == 5.0f &&
          Console_GetFloat("host_game", 0.0f) == 2.0f && Console_GetFloat("host_score", 0.0f) == 20.0f);
    quit();
    (void)remove(USERDEF_FILE);
}

/* Nothing there: the folder is made. A file in its place: the game runs, and old saved games are still found. */
static void test_folder(void)
{
    struct stat st;
    SaveInfo    info;
    FILE       *f;

    CHECK(rmdir(USERDEF_FOLDER) == 0);
    boot(1);
    CHECK(stat(USERDEF_FOLDER, &st) == 0 && S_ISDIR(st.st_mode) && access(USERDEF_FILE, F_OK) == 0);
    EngineLevel_NewGame();
    frames(12);
    Console_StuffCmd("savegame 3 three", 0);
    Engine_UpdateSubsystems();
    frames(2);
    CHECK(Save_Describe(3, &info) && strcmp(info.description, "three") == 0);
    quit();
    CHECK(rename(USERDEF_FOLDER "/TNPSAVE3.SAV", "TNPSAVE3.SAV") == 0 && remove(USERDEF_FILE) == 0 && rmdir(USERDEF_FOLDER) == 0);
    f = fopen(USERDEF_FOLDER, "w"); fclose(f);
    boot(1);
    CHECK(strcmp(Bind_Get(PAL_KEY_W), "+forward") == 0 && Userdef_Save() == 0);
    CHECK(Save_Describe(3, &info) && strcmp(info.description, "three") == 0);
    quit();
    CHECK(remove(USERDEF_FOLDER) == 0 && remove("TNPSAVE3.SAV") == 0);
}

/* A file that cannot be read now, or not be put aside, is never written over. */
static void test_unreadable(void)
{
    char text[64] = "";
    FILE *f;

    (void)mkdir(USERDEF_FOLDER, 0755);
    put_file("{\"settings\": {\"GAMMA\": 0.25}}");
    CHECK(chmod(USERDEF_FILE, 0) == 0);
    if (access(USERDEF_FILE, R_OK) != 0) {              /* (root can read everything) */
        boot(1);
        CHECK(Console_GetFloat("GAMMA", 0.0f) != 0.25f && Userdef_Save() == 0);
        quit();
        CHECK(chmod(USERDEF_FILE, 0644) == 0);
        boot(1);
        CHECK(Console_GetFloat("GAMMA", 0.0f) == 0.25f && Userdef_Save() == 1);
        CHECK(chmod(USERDEF_FILE, 0) == 0);             /* and also when that begins later */
        Console_StuffCmd("GAMMA 0.5", 0);
        CHECK(Userdef_Save() == 0 && chmod(USERDEF_FILE, 0644) == 0 && has("\"GAMMA\": 0.25"));
        quit();
    }
    (void)chmod(USERDEF_FILE, 0644);
    put_file("{\"settings\": {\"GAMMA\": 0.25, oops");
    (void)remove(BAD);
    CHECK(mkdir(BAD, 0755) == 0);
    boot(1);
    CHECK(Console_GetFloat("GAMMA", 0.0f) == 0.25f && Userdef_Save() == 0);
    quit();
    f = fopen(USERDEF_FILE, "r");
    CHECK(f != NULL && fgets(text, sizeof text, f) != NULL && strstr(text, "oops") != NULL);
    if (f != NULL) fclose(f);
    CHECK(rmdir(BAD) == 0);
    (void)remove(USERDEF_FILE);
}

/* Every setting and every key comes back as it was. */
static void test_all(void)
{
    static float v[512];
    static char  key[BIND_SLOTS][BIND_CMD_MAX];
    char  cmd[BIND_CMD_MAX];
    int   i, settings = 0, keys = 0;

    boot(1);
    for (i = 0; i < Console_CvarCount() && i < 512; i++) {
        ConsoleCvar *c = Console_CvarAt(i);

        if ((Console_CvarFlags(c) & CON_FLAG_ARCHIVE) == 0u || Console_CvarIsString(c)) continue;
        (void)Console_SetFloat(c, 1.0f / (float)(i % 7 + 3));
        settings++;
    }
    for (i = 0; i < BIND_SLOTS; i++) { snprintf(cmd, sizeof cmd, "echo %d;\\ #", i); keys += Bind_Set(i, cmd); }
    CHECK(settings > 25 && keys > 80);
    for (i = 0; i < BIND_SLOTS; i++) snprintf(key[i], sizeof key[i], "%s", Bind_Get(i));
    CHECK(Userdef_Save() == 1);
    for (i = 0; i < Console_CvarCount() && i < 512; i++) v[i] = Console_CvarValue(Console_CvarAt(i));
    for (i = 0; i < Console_CvarCount(); i++)
        if ((Console_CvarFlags(Console_CvarAt(i)) & CON_FLAG_ARCHIVE) != 0u) (void)Console_SetFloat(Console_CvarAt(i), 0.0f);
    Userdef_Load();
    for (i = 0; i < Console_CvarCount() && i < 512; i++) {
        const ConsoleCvar *c = Console_CvarAt(i);

        if ((Console_CvarFlags(c) & CON_FLAG_ARCHIVE) == 0u || Console_CvarIsString(c)) continue;
        if (Console_CvarValue(c) != v[i]) printf("  %s: %.9g, was %.9g\n", Console_CvarName(i), (double)Console_CvarValue(c), (double)v[i]);
        CHECK(Console_CvarValue(c) == v[i]);
    }
    for (i = 0; i < BIND_SLOTS; i++) CHECK(strcmp(Bind_Get(i), key[i]) == 0);
    quit();
    (void)remove(USERDEF_FILE);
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
    CHECK(access(USERDEF_FILE, F_OK) == 0 && has("\"w\": \"+forward\"") && !has("0.25"));   /* there from the first start on */
    Engine_UpdateSubsystems();
    Menu_Close();
    Engine_UpdateSubsystems();              /* the menu was open, and is not any more */
    CHECK(has("\"SND_VOLUME\": 0.25,\n"));
    CHECK(has("\"j\": \"+attack\"") && has("\"u\": \"impulse 4\"") && has("\"joy7\": \"dropitem\""));
    CHECK(!has("\"w\":") && has("\"mouse2\": \"+use\""));
    CHECK(access(USERDEF_FOLDER "/settings.tmp", F_OK) != 0);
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
    CHECK(has("\"SND_VOLUME\": 0.375") && stat(USERDEF_FILE, &a) == 0);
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
        fclose(f);
    }
    boot(1);
    CHECK(access(BAD, F_OK) == 0 && strcmp(Bind_Get(PAL_KEY_W), "+forward") == 0 && has("SND_VOLUME"));
    quit();
    put_file("{\"settings\": {\"SND_VOLUME\": 0.5, \"SND_VOLUME\": 1e999, \"GAMMA\": 99, \"MOUSE\": \"x\", \"sv_nothing\": 3, "
             "\"MIDI_VOLUME\": null, \"in_TurnSpeed\": 1e39, \"in_SideSpeed\": 0.50000000000000000000000000000000000000000000000000000000, \"CONTRAST\": [1, {\"BRIGHTNESS\": 0.1}], \"JOYSTICK\": true}, \"other\": {\"GAMMA\": 0}, "
             "\"keys\": {\"joy99\": \"z\", \"\": \"q\", \"mouse1\": 7, \"u\": \"echo \\u00e9\", \"j\": \"\\u0065cho a\\\\b\"}}");
    boot(1);
    CHECK(strcmp(Bind_Get(PAL_KEY_J), "echo a\\b") == 0 && Bind_Get(PAL_KEY_W)[0] == '\0');
    CHECK(Console_GetFloat("in_TurnSpeed", 0.0f) == 160.0f && Console_GetFloat("in_SideSpeed", 0.0f) == 100.0f);
    CHECK(strcmp(Bind_Get(PAL_KEY_U), "echo \xe9") == 0);
    CHECK(Console_GetFloat("JOYSTICK", 0.0f) == 1.0f && Console_GetFloat("BRIGHTNESS", 0.0f) == 0.5f);
    CHECK(Console_GetFloat("GAMMA", 0.0f) == 1.0f && Console_GetFloat("SND_VOLUME", 0.0f) == 0.5f);
    CHECK(mkdir(USERDEF_FOLDER "/settings.tmp", 0755) == 0);
    Console_StuffCmd("GAMMA 0.9", 0);
    CHECK(Userdef_Save() == 0 && has("\"GAMMA\": 1,"));
    rmdir(USERDEF_FOLDER "/settings.tmp");
    CHECK(Userdef_Save() == 1 && has("\"GAMMA\": 0.9,"));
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
    CHECK(Userdef_Save() >= 0 && !has("\"gpu_shadows\": 0"));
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
    CHECK(Userdef_Save() == 1 && has("\"gpu_shadows\": 0"));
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
    CHECK(Userdef_Save() == 1 && has("\"gpu_renderer\": 1"));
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
    CHECK(has("\"gpu_renderer\": 0"));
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
    CHECK(has("\"vid_screensize\": 0") && has("\"vid_blitoverlays\": 2"));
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
    quit();
    {   /* what comes before the mistake counts */
        FILE *f = fopen(USERDEF_FILE, "wb");
        fputs("{\"keys\": {\"j\": \"x\", ", f); fputc(0, f); fputs("\"w\": \"x\"}}", f);
        fclose(f);
    }
    boot(1);
    CHECK(strcmp(Bind_Get(PAL_KEY_J), "x") == 0 && strcmp(Bind_Get(PAL_KEY_W), "+forward") == 0);
    quit();
    put_file("\xef\xbb\xbf{\"settings\": {\"GAMMA\": 0.625}}\r\n");    /* without the keys: the usual ones */
    boot(1);
    CHECK(Console_GetFloat("GAMMA", 0.0f) == 0.625f && strcmp(Bind_Get(PAL_KEY_W), "+forward") == 0);
    CHECK(size_of_bad() == 31);                         /* and nothing was wrong with it */

    /* A long one. */
    for (i = n = 0; i < BIND_SLOTS; i++) {
        snprintf(cmd, sizeof cmd, "echo %02d 0123456789012345678901234567890", i);
        n += Bind_Set(i, cmd);
    }
    CHECK(Userdef_Save() == 1 && file_size(USERDEF_FILE) > 4096);
    Bind_Clear();
    Userdef_Load();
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
    EngineLevel_NewGame();                  /* as the menu does: it gives the weapons, whatever ran before */
    frames(12);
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
    (void)remove(USERDEF_FILE);                         /* of a run before this one */
    (void)remove(BAD);
    (void)remove(USERDEF_FOLDER "/userdef.cfg");
    (void)remove(USERDEF_FOLDER "/TNPSAVE3.SAV");
    (void)rmdir(USERDEF_FOLDER);
    (void)remove(USERDEF_FOLDER);
    f = fopen("tnp.cfg", "w");
    fputs("; a comment\nbind k \"echo hello\" // and another\nbind f6 \"echo six\"\nbind PRINTSCREEN screenshot\n"
          "bind \\\t\t\t\"impulse 85\"\nbind + \"impulse 12\"\n", f);
    fclose(f);
    test_old_version();
    test_network();
    test_folder();
    test_unreadable();
    test_all();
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
