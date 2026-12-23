/*
 * engine_flic_selftest.c — the queue of movies and commands, what a movie does to the
 * screen, the keys and the music, and which of MIDI and CD plays. The movies are made
 * here; the sound devices are replaced by a record of the calls.
 *
 * Link with -Wl,--wrap=PAL_Video_SetPalette.
 * Usage: engine_flic_selftest TNP.VPK MAPS.VPK (absolute paths), in an empty directory.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config/config.h"
#include "console/console.h"
#include "engine_flic.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "menu/menu.h"
#include "pcode/prims.h"
#include "pcode/prims_player.h"
#include "world/world.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

/* ---- the sound devices ------------------------------------------------------ */

static struct { int playing, paused, plays, last; float volume; } M;
static struct { int up, playing, paused, plays, last, tracks; float volume; char dir[256]; } C;

pal_result PAL_MIDI_Init(void) { return PAL_OK; }
void       PAL_MIDI_Shutdown(void) { M.playing = 0; }
pal_result PAL_MIDI_Play(const uint8_t *d, size_t n) { (void)d; M.last = (int)n; M.playing = 1; M.paused = 0; M.plays++; return PAL_OK; }
void       PAL_MIDI_Stop(void) { M.playing = 0; }
void       PAL_MIDI_Pause(int on) { M.paused = on; }
void       PAL_MIDI_SetVolume(float v) { M.volume = v; }
int        PAL_MIDI_IsPlaying(void) { return M.playing && !M.paused; }

void       PAL_CD_SetSource(const char *d) { snprintf(C.dir, sizeof C.dir, "%s", d); }
pal_result PAL_CD_Init(void)
{
    char p[300];
    snprintf(p, sizeof p, "%s/Track02.ogg", C.dir);
    C.up = PAL_FS_Exists(p);
    return C.up ? PAL_OK : PAL_NOTAVAILABLE;
}
void       PAL_CD_Shutdown(void) { C.up = C.playing = 0; }
int        PAL_CD_TrackCount(void) { return C.up ? 20 : 0; }
int        PAL_CD_Track(void) { return C.last; }
pal_result PAL_CD_Play(int t) { C.plays++; C.last = t = t < 2 || t > 20 ? 2 : t; C.paused = 0; C.playing = t != 13; return C.playing ? PAL_OK : PAL_NOTFOUND; }
void       PAL_CD_Stop(void) { C.playing = 0; }
void       PAL_CD_Pause(int on) { C.paused = on; }
void       PAL_CD_Next(void) {}
void       PAL_CD_SetVolume(float v) { C.volume = v; }
int        PAL_CD_IsPlaying(void) { return C.playing && !C.paused; }

/* ---- movies ----------------------------------------------------------------- */

static void w32(FILE *f, uint32_t v) { fputc((int)(v & 255), f); fputc((int)(v >> 8 & 255), f); fputc((int)(v >> 16 & 255), f); fputc((int)(v >> 24), f); }
static void w16(FILE *f, unsigned v) { fputc((int)(v & 255), f); fputc((int)(v >> 8), f); }

/* `n` silent pictures; picture i is filled with `base + i`, but its top row with 9 and its
 * left column with 8. Colour c is (c, 0, 0), and 77 is the only black. */
static void movie(const char *path, int w, int h, int n, int base)
{
    const int stride = (w + 3) & ~3;
    FILE     *f = fopen(path, "wb");
    int       i, x, y;

    if (f == NULL) { CHECK(!"cannot write the movie"); return; }
    fwrite("RIFF", 1, 4, f); w32(f, 0xffffff); fwrite("AVI LIST", 1, 8, f); w32(f, 4 + 12 + 56 + 8 + 1064 + 8);
    fwrite("hdrlLIST", 1, 8, f); w32(f, 4 + 56 + 8 + 1064 + 8); fwrite("strlstrh", 1, 8, f); w32(f, 56);
    fwrite("vidsDIB ", 1, 8, f); w32(f, 0); w32(f, 0); w32(f, 0); w32(f, 1); w32(f, 15); w32(f, 0); w32(f, (uint32_t)n);
    for (i = 0; i < 5; i++) w32(f, 0);
    fwrite("strf", 1, 4, f); w32(f, 1064); w32(f, 40); w32(f, (uint32_t)w); w32(f, (uint32_t)h); w16(f, 1); w16(f, 8);
    for (i = 0; i < 6; i++) w32(f, 0);
    for (i = 0; i < 256; i++) w32(f, i == 77 ? 0 : (uint32_t)(i ? i : 1) << 16);
    fwrite("LIST", 1, 4, f); w32(f, (uint32_t)(4 + n * (8 + stride * h))); fwrite("movi", 1, 4, f);
    for (i = 0; i < n; i++) {
        fwrite("00db", 1, 4, f); w32(f, (uint32_t)(stride * h));
        for (y = h - 1; y >= 0; y--)
            for (x = 0; x < stride; x++)
                fputc(y == 0 ? 9 : x == 0 ? 8 : base + i, f);
    }
    fclose(f);
}

/* ---- the screen ------------------------------------------------------------- */

static uint8_t g_pal[768];
pal_result __real_PAL_Video_SetPalette(const uint8_t *rgb);
pal_result __wrap_PAL_Video_SetPalette(const uint8_t *rgb);
pal_result __wrap_PAL_Video_SetPalette(const uint8_t *rgb)
{
    memcpy(g_pal, rgb, sizeof g_pal);
    return __real_PAL_Video_SetPalette(rgb);
}

static uint8_t *g_fb;
static int      g_w, g_h;
static uint8_t  px(int x, int y) { return g_fb[y * g_w + x]; }
static uint8_t  mid(void) { return px(g_w / 2, g_h / 2); }

static int g_ends;
static void cmd_mark(int argc, char **argv) { (void)argc; (void)argv; g_ends++; }

static void cmd(const char *c) { Console_StuffCmd(c, 0); }
static int  frames_until(int busy, int most)
{
    int n = 0;
    while (Engine_FlicBusy() != busy && n < most) { Engine_Frame(); n++; }
    return n;
}
static void tap(pal_key k) { Engine_HandleKey(k, 1); Engine_HandleKey(k, 0); }

static void test_one(void)
{
    uint8_t game[768];
    int     n, seen = 0, last = -1, steps = 0;

    g_ends = 0;
    Engine_Frame();
    CHECK(M.playing && M.plays == 1 && !C.up);          /* no tracks: the score plays */
    memcpy(game, g_pal, sizeof game);
    cmd("queueclear"); cmd("queueflic AVIS\\one"); cmd("queuecommand midiunpause");
    cmd("queuecommand mark"); cmd("queuestart");
    CHECK(Engine_FlicBusy());
    Engine_Frame();
    CHECK(Engine_FlicBusy() && M.paused);
    CHECK(px(0, 0) == 77 && px(319, 15) == 77 && px(160, 16) == 9 && px(0, 17) == 8 && px(1, 17) == 100);
    CHECK(px(319, 183) == 100 && px(160, 184) == 77 && px(0, 199) == 77);
    for (n = 0; Engine_FlicBusy() && n < 200; n++, steps++) {
        if (mid() != last) {
            const int i = mid() - 100, k = i < 10 ? i : 29 - i < 10 ? 29 - i : 10;
            seen++;
            last = mid();
            CHECK(g_pal[3 * 200] == 20 * k && g_pal[3 * 200 + 1] == 0);     /* the fades */
        }
        CHECK(g_ends == 0);
        Engine_Frame();
    }
    CHECK(seen == 30 && last == 129);                   /* every picture, */
    CHECK(steps >= 59 && steps <= 61);                  /* for two seconds of 30 steps */
    CHECK(g_ends == 1 && !M.paused && M.plays == 1);    /* the same song goes on */
    CHECK(memcmp(game, g_pal, sizeof game) == 0);       /* the game's colours are back */
    Engine_Frame();
    CHECK(px(0, 0) != 77 || px(319, 199) != 77);        /* the game draws again */
}

static void test_world_stands_still(void)
{
    double before;
    World *w = Engine_World();

    cmd("queueclear"); cmd("queueflic AVIS\\one"); cmd("queuestart");
    Engine_Frame();
    before = (double)World_Time(w);
    (void)frames_until(0, 20);
    CHECK((double)World_Time(w) == before && Engine_FlicBusy());
    tap(PAL_KEY_SPACE);
    Engine_Frame();
    CHECK(!Engine_FlicBusy() && !M.paused);             /* no midiunpause was needed */
    Engine_Frame(); Engine_Frame(); Engine_Frame();
    CHECK((double)World_Time(w) > before);
}

static void three(void)
{
    cmd("queueclear"); cmd("queueflic AVIS\\one"); cmd("queueflic AVIS\\missing"); cmd("queueflic avis/two.avi");
    cmd("queuecommand mark"); cmd("queueflic AVIS\\two"); cmd("queuecommand queueclear"); cmd("queuestart");
    g_ends = 0;
    Engine_Frame(); Engine_Frame();
}

static void test_skip(void)
{
    three();
    CHECK(mid() == 100);
    Engine_HandleKey(PAL_KEY_A, 0);                     /* let go of: not a key press */
    Engine_Frame();
    CHECK(mid() == 100 || mid() == 101);
    tap(PAL_KEY_A);                                     /* any key: the next one that exists */
    Engine_Frame();
    CHECK(mid() == 50 && g_ends == 0);
    tap(PAL_KEY_MOUSE1);
    Engine_Frame();
    CHECK(mid() == 50 && g_ends == 1);
    tap(PAL_KEY_SPACE);
    Engine_Frame();
    CHECK(!Engine_FlicBusy());

    three();
    tap(PAL_KEY_ENTER);                                 /* all up to the command */
    Engine_Frame();
    CHECK(g_ends == 1 && mid() == 50 && Engine_FlicBusy());
    tap(PAL_KEY_ESCAPE);
    CHECK(!Menu_IsOpen());                              /* the movie took it */
    Engine_Frame();
    CHECK(!Engine_FlicBusy() && !Menu_IsOpen());

    three();                                            /* cleared from outside */
    cmd("queueclear");
    Engine_Frame();
    CHECK(!Engine_FlicBusy() && g_ends == 0 && !M.paused);
}

static void test_song_waits(void)
{
    PcodePrim *p = PcodePrims_FindByName("playMusic");
    PcodeValue a, r;
    int        plays = M.plays;

    CHECK(p != NULL);
    memset(&a, 0, sizeof a);
    a.tag = (uint8_t)PCV_INT;
    a.v.i = 2;
    cmd("queueclear"); cmd("queueflic AVIS\\one"); cmd("queuecommand midiunpause"); cmd("queuestart");
    (void)PcodePrim_Call(p, &Engine_World()->vm, &a, 1, &r);    /* as `prison_post` does */
    CHECK(M.plays == plays && EnginePlayers_Song() == 2);
    Engine_Frame(); Engine_Frame();
    CHECK(M.plays == plays && M.paused);
    tap(PAL_KEY_SPACE);
    Engine_Frame();
    CHECK(M.plays == plays + 1 && !M.paused);
}

static void test_level_opens_with_one(void)
{
    /* A command that starts a movie from inside the update: the level behind is not drawn. */
    memset(g_fb, 123, (size_t)g_w * (size_t)g_h);
    cmd("WARPTO PRISON");
    Engine_Frame();                                     /* its script plays sequence 2 */
    CHECK(EngineLevel_SameName(Engine_LevelName(), "PRISON"));
    CHECK(Engine_FlicBusy() && px(5, 5) == 123);
    Engine_Frame();
    CHECK(mid() == 160 && px(5, 5) == 77);              /* intro3_2, the only one there */
    tap(PAL_KEY_SPACE);
    Engine_Frame();
    CHECK(!Engine_FlicBusy() && !M.paused && !Menu_IsOpen());
}

static void test_sizes_and_bad_files(void)
{
    cmd("queueclear"); cmd("queueflic half"); cmd("queueflic broken"); cmd("queueflic tall"); cmd("queuestart");
    Engine_Frame();
    CHECK(px(0, 15) == 77 && px(0, 16) == 9 && px(1, 17) == 9 && px(0, 18) == 8 && px(1, 18) == 8 && px(2, 18) == 30);
    CHECK(px(319, 183) == 30 && px(0, 184) == 77);
    tap(PAL_KEY_SPACE);
    Engine_Frame();
    CHECK(px(0, 0) == 9 && px(319, 199) == 40);         /* `broken` is passed over */
    tap(PAL_KEY_SPACE);
    Engine_Frame();
    CHECK(!Engine_FlicBusy());
}

static void test_ending(void)
{
    int i;

    Menu_Close();
    memset(g_fb, 123, (size_t)g_w * (size_t)g_h);
    cmd("wait;endingflics wsb 5"); cmd("wait;DISCONNECT");      /* as co_End does */
    Engine_Frame();
    CHECK(Engine_FlicBusy() && Menu_IsOpen() && px(5, 5) == 123);       /* no glimpse of the menu */
    Engine_Frame();
    CHECK(mid() == 200 && M.paused);
    for (i = 0; i < 61; i++)
        Engine_Frame();
    CHECK(mid() == 170 || mid() == 171);                        /* end1_6, the others missing */
    tap(PAL_KEY_ESCAPE);
    Engine_Frame();
    CHECK(Menu_IsOpen() && !Engine_FlicBusy() && !M.paused);
    cmd("endingflics wsb 6");                                   /* no files: straight on */
    Engine_Frame();
    CHECK(Menu_IsOpen() && !Engine_FlicBusy() && !M.paused);
    Menu_Close();
    Engine_Frame(); Engine_Frame();
    CHECK(EngineLevel_InGame());
}

static void test_cd(void)
{
    int plays;

    /* A new start, now with tracks: retail's defaults, the CD and not the score. */
    CHECK(mkdir("Music", 0755) == 0);
    fclose(fopen("Music/Track02.ogg", "wb"));
    EnginePlayers_Shutdown();
    memset(&M, 0, sizeof M);
    memset(&C, 0, sizeof C);
    CHECK(Console_GetFloat("cd_found", 9) == 0.0f && Console_GetFloat("MIDI_ACTIVE", 9) == 1.0f);
    EnginePlayers_Init();
    EnginePlayers_Resume(-1, 5);
    CHECK(C.up && EnginePlayers_CdPresent() && C.plays == 1 && C.last == 6 && C.volume > 0.19f && C.volume < 0.21f);
    CHECK(M.plays == 0 && Console_GetFloat("MIDI_ACTIVE", 9) == 0.0f && Console_GetFloat("cd_found", 0) == 1.0f);
    Engine_Frame();
    CHECK(C.plays == 1);
    C.playing = 0;                                      /* over: again */
    Engine_Frame();
    CHECK(C.plays == 2 && C.last == 6);
    cmd("cd_repeat 0");
    C.playing = 0;
    Engine_Frame();
    CHECK(C.plays == 3 && C.last == 7);
    cmd("cd_play 20");
    C.playing = 0;
    Engine_Frame();
    CHECK(C.last == 2);                                 /* after the last the first there is, */
    C.playing = 0;
    Engine_Frame();
    CHECK(C.last == 3);                                 /* and on from that one (audit F-08) */
    cmd("cd_repeat 1");
    cmd("cd_pause"); CHECK(C.paused);
    Engine_Frame(); CHECK(C.paused && C.last == 3);
    cmd("cd_pause"); CHECK(!C.paused);
    cmd("cd_stop"); plays = C.plays;
    Engine_Frame(); CHECK(!C.playing && C.plays == plays);
    cmd("cd_play 13");                                  /* it cannot be read: once is enough */
    plays = C.plays;
    Engine_Frame(); Engine_Frame();
    CHECK(C.plays == plays);
    cmd("cd_play 21"); cmd("cd_play x"); CHECK(C.plays == plays);

    /* Each has its own switch, and both may be on (0x41b010). */
    cmd("MIDI_ACTIVE 1");
    Engine_Frame();
    CHECK(M.plays == 1 && M.playing);
    cmd("CD_ACTIVE 0"); Engine_Frame();
    CHECK(!C.playing && M.playing);
    cmd("CD_ACTIVE 1"); Engine_Frame();
    CHECK(C.playing && C.last == 6 && M.playing);
    cmd("CD_VOLUME 0.7"); Engine_Frame();
    CHECK(C.volume > 0.69f);

    /* A movie holds both. */
    cmd("queueclear"); cmd("queueflic two"); cmd("queuestart");
    plays = C.plays;
    Engine_Frame();
    CHECK(C.paused && M.paused);
    tap(PAL_KEY_SPACE); Engine_Frame();
    CHECK(!C.paused && !M.paused && C.playing);
    Engine_Frame();
    CHECK(C.plays == plays && M.plays == 1);            /* the track goes on where it was (F-01) */
    cmd("cd_pause");                                    /* held by the player: a movie changes nothing */
    cmd("queueclear"); cmd("queueflic two"); cmd("queuestart");
    Engine_Frame(); tap(PAL_KEY_SPACE); Engine_Frame();
    CHECK(C.paused && C.plays == plays);
    cmd("cd_pause");

    cmd("cd_stop"); Engine_Frame();
    CHECK(!C.playing);
    EnginePlayers_Resume(-1, 5);                        /* asked for again: from the start (F-07) */
    CHECK(C.playing && C.plays == plays + 1 && M.plays == 2);

    /* The choice stands at the next start; without the tracks the score comes back. */
    EnginePlayers_Shutdown(); EnginePlayers_Init(); EnginePlayers_Resume(-1, 5);
    CHECK(Console_GetFloat("MIDI_ACTIVE", 9) == 1.0f);
    cmd("MIDI_ACTIVE 0");
    CHECK(unlink("Music/Track02.ogg") == 0);
    EnginePlayers_Shutdown(); EnginePlayers_Init(); EnginePlayers_Resume(-1, 5);
    CHECK(!EnginePlayers_CdPresent() && Console_GetFloat("MIDI_ACTIVE", 9) == 1.0f && Console_GetFloat("cd_found", 9) == 0.0f);
}

static void test_off(int argc, char **argv)
{
    /* Without --flics nothing waits: the commands run at once, the movies are only named. */
    (void)argc; (void)argv;
    g_ends = 0;
    cmd("queueclear"); cmd("queueflic AVIS\\one"); cmd("queuecommand mark"); cmd("queuestart");
    CHECK(g_ends == 1 && !Engine_FlicBusy());
}

int main(int argc, char **argv)
{
    char *args[] = { "t", "--vpk", "", "--vpk", "", "--map", "MAPS\\COMPANY.VBM", "--media", ".", "--flics", NULL };
    int   i, h, stride;

    if (argc < 3) {
        printf("SKIP: no packs given\n");
        return 0;
    }
    (void)rmdir("Music"); (void)mkdir("AVIS", 0755);
    movie("AVIS/ONE.AVI", 320, 168, 30, 100);
    movie("AVIS/two.avi", 320, 168, 30, 50);
    movie("AVIS/INTRO3_2.AVI", 320, 168, 30, 160);         /* the game has no such file */
    movie("AVIS/END1_1.AVI", 320, 168, 30, 200);
    movie("AVIS/END1_6.AVI", 320, 168, 30, 170);
    movie("AVIS/HALF.AVI", 160, 84, 5, 30);
    movie("AVIS/TALL.AVI", 160, 200, 5, 40);
    { FILE *f = fopen("AVIS/BROKEN.AVI", "wb"); fwrite("RIFFxxxxAVI LIST", 1, 16, f); fclose(f); }
    /* Linked here, so that the movies and tracks beside the real packs are out of sight. */
    (void)unlink("TNP.VPK"); (void)unlink("MAPS.VPK");
    CHECK(symlink(argv[1], "TNP.VPK") == 0 && symlink(argv[2], "MAPS.VPK") == 0);
    args[2] = "TNP.VPK"; args[4] = "MAPS.VPK";
    if (Config_Load(10, args) != CONFIG_OK || Engine_InitSubsystems() != ENGINE_OK)
        return 2;
    EngineLevel_Init();
    EnginePlayers_Init();
    (void)Console_AddCommand("mark", cmd_mark, 0);
    (void)Engine_SpawnWorldEntities();
    EnginePlayers_OnPlayerSpawned(Engine_FindPlayerSlot());
    Engine_SetFixedStep(1.0 / 30.0);
    CHECK(PAL_Video_GetFramebuffer(&g_fb, &stride, &h) == PAL_OK && stride == 320 && h == 200);
    g_w = stride; g_h = h;
    Engine_Frame();
    test_off(argc, argv);
    M.plays = M.plays > 0 ? 1 : 0;
    for (i = 7; i < 10; i++)
        CHECK(Engine_FlicOption(10, args, &i) == 1);
    i = 9; args[9] = "--media";
    CHECK(Engine_FlicOption(10, args, &i) == -1);
    i = 7; args[8] = "no/such/place";                   /* F-06 */
    CHECK(Engine_FlicOption(10, args, &i) == -1);
    args[8] = memset(calloc(1, 700), '/', 699);
    CHECK(Engine_FlicOption(10, args, &i) == -1);
    free(args[8]);
    test_one();
    test_world_stands_still();
    test_skip();
    test_song_waits();
    test_sizes_and_bad_files();
    test_level_opens_with_one();
    test_ending();
    test_cd();
    EnginePlayers_Shutdown();
    EngineLevel_Shutdown();
    Engine_ShutdownSubsystems();
    printf("engine_flic_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
