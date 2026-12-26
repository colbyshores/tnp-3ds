/*
 * engine_flic.c — see engine_flic.h.
 *
 * Provenance: spec-derived (GPL v2 posture), addresses cited where used.
 */
#include "gpu/gpu_scene.h"
#include "engine_flic.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "config/config.h"
#include "audio/engine_audio.h"
#include "console/console.h"
#include "console/ui.h"
#include "engine_demo.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_script.h"
#include "engine_second.h"
#include "engine_subsystems.h"
#include "input/input.h"
#include "menu/menu.h"
#include "render/sprite/sprite.h"

#define QUEUE_MAX 35                    /* 0x415a70 */
#define TEXT_MAX_ 260                   /* a path, for --playdemo */
#define PATH_CAP  600
#define FADE      10                    /* pictures, 0x414b60 */
#define SCREEN_W  320                   /* what R_Init asks for; a row in memory may be longer */
#define SCREEN_H  200

typedef enum Kind { CMD, FLIC, PIC, DEMO, SOUND } Kind;
typedef struct Item { Kind kind; float seconds; char text[TEXT_MAX_]; } Item;

static struct {
    Item     item[QUEUE_MAX];
    int      count, cur;                /* cur: next to do */
    int      running;
    int      shown;                     /* the screen, palette and sound are the movie's */
    int      open;
    int      skip;                      /* 1 this movie, 2 all up to the next command */
    Kind     behind;                    /* PIC or DEMO: on screen under the menu */
    float    left;                      /* PIC: seconds */
    Sprite  *picture;
    int      loop, something;           /* goes round; and showed something this time round */
    int      wantLoop;                  /* asked for: for this and the next frame */
    int      padHeld;                   /* buttons down at the last look */
    double   clock;                     /* --script runs */
    int      black;                     /* palette index of the border */
    int      frames, drawn;
    double   work, worst;               /* seconds to read, decode and show pictures */
    pal_avi_info info;
    char     name[TEXT_MAX_];
    uint8_t  palette[768];              /* the movie's, as last sent to the screen */
} Q;

static struct { int flics, noIntro, introDone; char media[CONFIG_PATH_CAP]; } O;

static void say(const char *what, const char *name)
{
    char line[160];
    snprintf(line, sizeof line, "FLIC: %s%s", what, name);
    PAL_Log(line);
}

/* ---- files ------------------------------------------------------------------ */

int Engine_MediaRoot(int n, char *out, size_t cap)
{
    const TnpConfig *c = Config_Get();
    const char      *slash, *p;

    if (O.media[0] != '\0' && n-- == 0)
        return (size_t)snprintf(out, cap, "%s", O.media) < cap;
    if (n < 0 || n / 3 >= c->vpk_count)
        return 0;
    p = c->vpk_paths[n / 3];
    slash = strrchr(p, '/');
    snprintf(out, cap, "%.*s%s", slash != NULL ? (int)(slash - p) : 1, slash != NULL ? p : ".",
             n % 3 == 0 ? "" : n % 3 == 1 ? "/TNP" : "/tnp");      /* the CD, and Steam */
    return 1;
}

static void recase(char *s, int up);

/* "demo1" -> DEMO1.DEM beside the packs. A path to an existing file is taken as it is. */
static int find_demo(const char *name, char *out, size_t cap)
{
    char root[PATH_CAP], file[TEXT_MAX_ + 8];
    int  n, up;

    snprintf(file, sizeof file, "%s%s", name, strchr(name, '.') == NULL ? ".dem" : "");
    if ((size_t)snprintf(out, cap, "%s", file) < cap && PAL_FS_Exists(out))
        return 1;
    for (n = 0; Engine_MediaRoot(n, root, sizeof root); n++)
        for (up = 1; up >= 0; up--) {
            recase(file, up);
            if ((size_t)snprintf(out, cap, "%s/%s", root, file) < cap && PAL_FS_Exists(out))
                return 1;
        }
    return 0;
}

static void recase(char *s, int up)
{
    for (; *s != '\0'; s++)
        if (up ? *s >= 'a' && *s <= 'z' : *s >= 'A' && *s <= 'Z')
            *s = (char)(*s ^ 0x20);
}

/* The movie `base`, with this end to its name, in one of the directories. Names come in capitals from the CD and small from
 * some copies. */
static int find_kind(const char *base, const char *kind, char *out, size_t cap)
{
    static const char *const dirs[] = { "AVIS", "avis", "Avis" };
    char                     root[PATH_CAP], file[TEXT_MAX_ + 8];
    size_t                   d;
    int                      n, up;

    for (n = 0; Engine_MediaRoot(n, root, sizeof root); n++)
        for (d = 0; d < sizeof dirs / sizeof dirs[0]; d++)
            for (up = 1; up >= 0; up--) {
                snprintf(file, sizeof file, "%s%s", base, kind);
                recase(file, up);
                if (strcmp(kind, ".avi") != 0)          /* what make.py writes ends in small letters */
                    memcpy(file + strlen(file) - strlen(kind), kind, strlen(kind));
                if ((size_t)snprintf(out, cap, "%s/%s/%s", root, dirs[d], file) < cap &&
                    PAL_FS_Exists(out))
                    return 1;
            }
    return 0;
}

/* "AVIS\cutscn1" -> an existing file, of the machine's own kind rather than the game's. Only the last part counts, so a
 * name cannot lead out of the directory. */
static int find_movie(const char *name, char *out, size_t cap)
{
    const char *base = name, *p, *own = PAL_AVI_Native();
    char        kind[16];

    for (p = name; *p != '\0'; p++)
        if (*p == '\\' || *p == '/' || *p == ':')
            base = p + 1;
    if (strchr(base, '.') != NULL)
        return find_kind(base, "", out, cap);
    snprintf(kind, sizeof kind, ".%s", own != NULL ? own : "");
    return (own != NULL && find_kind(base, kind, out, cap)) || find_kind(base, ".avi", out, cap);
}

/* ---- picture ---------------------------------------------------------------- */

/* The movie over the whole width, as high as its pixels are on a 320x200 screen, black
 * above and below (0x40a76f): a 320x168 movie covers rows 16 to 183 of 200. */
static void draw(const pal_avi_frame *f)
{
    const int left = Q.info.frames - 1 - f->index;
    uint8_t  *fb, *rgb = Q.palette;
    const int w = SCREEN_W;
    int       stride, h, high, top, x, y, i;
    float     bright = 1.0f;

    if (f->pixels == NULL) {            /* the machine's own kind: it has everything in it */
        PAL_AVI_Show();
        return;
    }
    if (PAL_Video_GetFramebuffer(&fb, &stride, &h) != PAL_OK || fb == NULL || stride < w)
        return;
    high = (int)lrintf((float)h * 1.6f * (float)Q.info.height / (float)Q.info.width);
    if (high > h)
        high = h;                       /* retail's movies are all wide */
    top = (h - high) >> 1;
    memset(fb, Q.black, (size_t)stride * (size_t)h);
    for (y = 0; y < high; y++) {
        const uint8_t *src = f->pixels + (ptrdiff_t)(y * Q.info.height / high) * f->stride;
        uint8_t       *dst = fb + (size_t)(top + y) * (size_t)stride;

        if (w == Q.info.width)
            memcpy(dst, src, (size_t)w);
        else
            for (x = 0; x < w; x++)
                dst[x] = src[x * Q.info.width / w];
    }
    /* 0x414b60: out of black over ten pictures, and back over the last ten */
    if (f->index < FADE)
        bright = (float)f->index * 0.1f;
    else if (left >= 0 && left <= FADE)
        bright = (float)left * 0.1f;
    for (i = 0; i < 768; i++)
        rgb[i] = (uint8_t)lrintf((float)f->palette[i] * bright);
    (void)PAL_Video_SetPalette(rgb);
    PAL_Video_Update();
}

/* ---- movies ----------------------------------------------------------------- */

static int enabled(void)
{
    return O.flics || (Config_Get()->user_settings && !EngineScript_Active());
}

static int pad_buttons(void)
{
    unsigned b = 0;
    int      x, y;

    return (PAL_Input_Gamepad(0, NULL, &b) && b != 0) || PAL_Input_Touch(&x, &y);
}

static void screen_take(void)
{
    if (Q.shown)
        return;
    Q.shown = 1;
    Q.padHeld = pad_buttons();
    EnginePlayers_MusicPause(1);        /* 0x415eb0: 0x4a7fb0(1), 0x4a25d0(1) */
    Engine_MuteEffects(1);
}

static void screen_give_back(void)
{
    uint8_t *fb;
    int      w, h;

    if (!Q.shown)
        return;
    Q.shown = 0;
    if (PAL_Video_GetFramebuffer(&fb, &w, &h) == PAL_OK && fb != NULL)
        memset(fb, 0, (size_t)w * (size_t)h);
    Engine_ApplyPalette(1);
    Engine_MuteEffects(0);
    Input_ResetMouse();                 /* what moved during the movie turns nobody */
}

static void movie_close(void)
{
    char line[160];

    if (!Q.open)
        return;
    snprintf(line, sizeof line, "FLIC: %s over, %d of %d pictures shown, %d us each, %d us the slowest",
             Q.name, Q.drawn, Q.frames, (int)(Q.work * 1e6 / (Q.drawn > 0 ? Q.drawn : 1)), (int)(Q.worst * 1e6));
    PAL_Log(line);
    PAL_AVI_Close();
    Q.open = 0;
}

static int movie_open(const char *name)
{
    char          path[PATH_CAP];
    pal_avi_frame f;
    int           i, sum, least = 3 * 255 + 1;

    if (!find_movie(name, path, sizeof path)) {
        say("cut scene skipped, no file: ", name);
        return 0;
    }
    if (PAL_AVI_Init() != PAL_OK || PAL_AVI_Open(path) != PAL_OK ||
        PAL_AVI_Info(&Q.info) != PAL_OK) {
        say("cut scene skipped, cannot play: ", path);
        return 0;
    }
    snprintf(Q.name, sizeof Q.name, "%s", name);
    Q.open = 1;
    Q.frames = 0;
    Q.drawn = 0;
    Q.clock = Q.work = Q.worst = 0.0;
    Q.skip = 0;
    screen_take();
    (void)PAL_AVI_Start(EngineScript_Active());
    if (PAL_AVI_Frame(0.0, &f) == PAL_AVI_NEW) {
        memset(Q.palette, 0, sizeof Q.palette);
        for (Q.black = 0, i = 0; f.palette != NULL && i < 256; i++) {   /* 0x4087f0: the darkest colour */
            sum = f.palette[3 * i] + f.palette[3 * i + 1] + f.palette[3 * i + 2];
            if (sum < least) {
                least = sum;
                Q.black = i;
            }
        }
        draw(&f);
        Q.frames = Q.drawn = 1;
    }
    say("playing ", path);
    return 1;
}

/* 1 while the open movie goes on. */
static int movie_step(double step)
{
    pal_avi_frame f;
    const int     pad = pad_buttons();
    double        t;
    int           r;

    if (pad && !Q.padHeld && Q.skip == 0)
        Q.skip = 1;
    Q.padHeld = pad;
    if (Q.skip != 0)
        return 0;
    t = PAL_Time_Seconds();
    r = PAL_AVI_Frame(step > 0.0 ? (Q.clock += step) : PAL_AVI_Time(), &f);
    if (r == PAL_AVI_NEW) {
        draw(&f);
        t = PAL_Time_Seconds() - t;
        Q.work += t;
        Q.worst = t > Q.worst ? t : Q.worst;
        Q.frames = f.index + 1;
        Q.drawn++;
    }
    return r == PAL_AVI_NEW || r == PAL_AVI_SAME;
}

/* ---- queue ------------------------------------------------------------------ */

/* What is behind the menu goes away. */
static void behind_end(void)
{
    if (Q.behind == DEMO)
        EngineDemo_Stop();
    if (Q.picture != NULL)
        Sprite_Free(Q.picture);
    Q.picture = NULL;
    Q.behind = CMD;
}

static void queue_clear(void)
{
    movie_close();
    screen_give_back();
    behind_end();
    Q.count = Q.cur = Q.running = Q.skip = Q.loop = Q.something = 0;
}

static int demo_start(const char *name)
{
    char path[PATH_CAP];

    if (!EngineLevel_InGame() && find_demo(name, path, sizeof path) && EngineDemo_Play(path))
        return 1;
    say("Could not start Qd demo file ", name);         /* 0x416110 */
    return 0;
}

static void sound_play(const char *name)
{
    char path[TEXT_MAX_ + 16];

    snprintf(path, sizeof path, "SOUNDS\\%s%s", name, strchr(name, '.') == NULL ? ".WAV" : "");
    if (EngineAudio_PlayPlain(path) != 0)
        say("cannot play the sound ", name);
}

/* Everything up to the next thing to look at. 1 = it is a movie. */
static int queue_run(void)
{
    while (Q.running && Q.behind == CMD && !Q.wantLoop) {
        Item it;

        if (Q.cur >= Q.count) {
            if (!Q.loop || !Q.something)        /* nothing to show: it would spin */
                break;
            Q.cur = Q.something = 0;
        }
        it = Q.item[Q.cur++];                   /* the command may change the queue */
        if (it.kind == FLIC && movie_open(it.text))
            return Q.something = 1;
        if (it.kind != FLIC)
            screen_give_back();
        if (it.kind == CMD) {
            Console_StuffCmd(it.text, 0);
        } else if (it.kind == SOUND) {
            sound_play(it.text);
        } else if (it.kind == PIC && (Q.picture = Sprite_LoadSFD(it.text)) != NULL) {
            Q.behind = PIC;
            Q.left = it.seconds;
        } else if (it.kind == DEMO && demo_start(it.text)) {
            Q.behind = DEMO;
        }
        Q.something |= Q.behind != CMD;
    }
    if (Q.running && Q.behind == CMD) {
        queue_clear();
        EnginePlayers_MusicPause(0);
    }
    return 0;
}

const uint8_t *Engine_FlicPalette(void) { return Q.open ? Q.palette : NULL; }

int Engine_FlicBusy(void)
{
    return Q.open || (Q.running && Q.behind == CMD && Q.cur < Q.count &&
                      Q.item[Q.cur].kind == FLIC);
}

static void queue_put(Kind kind, float seconds, const char *text)
{
    if (Q.count == QUEUE_MAX) {
        PAL_Log("Queue is full");
        return;
    }
    Q.loop |= kind == PIC || kind == DEMO;
    Q.item[Q.count].kind = kind;
    Q.item[Q.count].seconds = seconds;
    snprintf(Q.item[Q.count++].text, TEXT_MAX_, "%s", text);
}

/* The intro, once, before the menu: retail's sequence 0 (0x416290). */
static void intro(void)
{
    static const char *const k[] = { "redorb", "raven", "tnp", "intro1_1", "intro1_2",
                                     "intro1_3", "intro1_4", "intro1_5" };
    size_t i;

    O.introDone = 1;
    if (O.noIntro || !Config_Get()->start_menu || !enabled() || Q.running || Q.count != 0)
        return;
    for (i = 0; i < sizeof k / sizeof k[0]; i++)
        queue_put(FLIC, 0.0f, k[i]);
    queue_put(CMD, 0.0f, "queuedemoloop");
    Q.running = 1;
}

int Engine_FlicFrame(double step)
{
    if (!O.introDone)
        intro();
    if (Q.wantLoop > 0)
        Q.wantLoop--;                   /* 0: a frame went by and nobody showed it */
    if (Q.open) {
        PAL_Input_Pump();
        if (movie_step(step))
            return 1;
        movie_close();
        while (Q.skip == 2 && Q.cur < Q.count && Q.item[Q.cur].kind == FLIC)
            Q.cur++;
        Q.skip = 0;
    }
    return Q.running && queue_run();
}

int Engine_FlicKey(pal_key key, int repeat)
{
    const int all = key == PAL_KEY_ENTER || key == PAL_KEY_ESCAPE;

    if (!Q.open && Q.behind != CMD && !Menu_IsOpen() && !ConsoleUI_IsOpen()) {  /* 0x415c10 */
        if (Q.behind == DEMO && key == PAL_KEY_RIGHT)
            EngineDemo_Skip(0.2f);
        else if (key == PAL_KEY_SPACE || (Q.behind == PIC && key == PAL_KEY_ENTER))
            behind_end();
        else
            return 0;
        return 1;
    }
    if (!Q.open)
        return 0;
    if (!repeat && Q.skip < 1 + all)
        Q.skip = 1 + all;
    return 1;
}

/* ---- behind the menu -------------------------------------------------------- */

int Engine_FlicLooping(void) { return Q.running && Q.loop; }

void Engine_FlicLeaveLoop(void)
{
    Q.wantLoop = 0;
    if (Engine_FlicLooping())
        queue_clear();
}

/* Asked for here, started by the frame loop, and only by one that shows it. */
void Engine_FlicDemoLoop(void)
{
    Q.wantLoop = enabled() ? 2 : 0;
}

void Engine_FlicWatch(const char *demo)
{
    queue_clear();
    queue_put(DEMO, 0.0f, demo);
    queue_put(CMD, 0.0f, "queuedemoloop");
    Q.running = 1;
}

static void loop_start(void)
{
    static const char *const demos[] = { "demo1", "demo2", "demo3" };
    char                     path[PATH_CAP];
    size_t                   i, n = 0;

    Q.wantLoop = 0;
    queue_clear();
    queue_put(CMD, 0.0f, "startmenu");          /* 0x416200 */
    queue_put(PIC, 10.0f, "sprites\\title.sfd");
    for (i = 0; i < sizeof demos / sizeof demos[0]; i++)
        if (find_demo(demos[i], path, sizeof path)) {
            queue_put(DEMO, 0.0f, demos[i]);
            n++;
        }
    if (n == 0) {
        queue_clear();                          /* the menu alone, as without a loop */
        return;
    }
    EnginePlayers_PlaySong(0);                  /* 0x4199b0 */
    Q.running = 1;
}

void Engine_FlicTitle(void)
{
    if (!enabled())
        return;
    queue_clear();
    queue_put(PIC, 1e9f, "sprites\\title.sfd");
    Q.running = 1;
}

static void picture_draw(uint8_t *fb)
{
    SpriteFrame f;
    int         y;

    memset(fb, 0, SCREEN_W * SCREEN_H);
    if (Sprite_GetFrame(Q.picture, 0, &f) && f.width == SCREEN_W)
        for (y = 0; y < f.height && y < SCREEN_H; y++)
            memcpy(fb + y * SCREEN_W, f.pixels + y * SCREEN_W, SCREEN_W);
}

static uint8_t *g_overChip;                     /* the last picture's, when the chip has drawn it */
uint8_t *Engine_FlicOver(void) { return g_overChip; }

int Engine_FlicAttract(float dt)
{
    static uint8_t fb[SCREEN_W * SCREEN_H], over[SCREEN_W * SCREEN_H];
    uint8_t       *dst;
    int            stride, h, i;

    if (Q.wantLoop)
        loop_start();
    g_overChip = NULL;
    if (Q.behind == CMD)
        return 0;
    Engine_FollowRenderer();                    /* the menu over it may have chosen; before anything is drawn */
    if (Gpu_On())
        PAL_Gpu_Wait();                         /* the last picture may still be read from there */
    if (Q.behind == DEMO) {
        if (Gpu_On())
            g_overChip = fb;
        if (!EngineDemo_Draw(fb, dt))
            behind_end();                       /* the queue goes on in the next frame */
    } else {
        picture_draw(fb);
        if ((Q.left -= dt) <= 0.0f)
            behind_end();
    }
    if (Menu_IsOpen() && !Engine_HasSecondScreen()) {
        (void)Menu_Draw(over, SCREEN_W, SCREEN_H, Menu_Font(), 15);
        for (i = 0; i < SCREEN_W * SCREEN_H; i++)
            if (over[i] != 0)
                fb[i] = over[i];
    }
    if (ConsoleUI_IsOpen())
        (void)ConsoleUI_Draw(fb, SCREEN_W, SCREEN_H, ConsoleUI_Font(), 0, 15);
    if (g_overChip == NULL && PAL_Video_GetFramebuffer(&dst, &stride, &h) == PAL_OK && dst != NULL && stride >= SCREEN_W)
        for (i = 0; i < h && i < SCREEN_H; i++)
            memcpy(dst + (size_t)i * (size_t)stride, fb + i * SCREEN_W, SCREEN_W);
    return 1;
}

/* ---- console ---------------------------------------------------------------- */

static void cmd_startmenu(int argc, char **argv)
{
    (void)argc; (void)argv;
    if (!Menu_IsOpen())
        Menu_Open();                            /* 0x443110 */
}

static void cmd_queuedemo(int argc, char **argv)
{
    if (argc != 2)
        PAL_Log("Usage: QueueDemo <name>");
    else
        queue_put(DEMO, 0.0f, argv[1]);
}

static void cmd_queuesound(int argc, char **argv)
{
    if (argc != 2)
        PAL_Log("Usage: QueueSound <name>");
    else
        queue_put(SOUND, 0.0f, argv[1]);
}

static void cmd_queuepic(int argc, char **argv)
{
    char        name[TEXT_MAX_];
    const char *c;
    float       seconds = 0.0f;

    if (argc != 3) {
        PAL_Log("Usage: QueuePic <duration> <name>");
        return;
    }
    for (c = argv[1]; *c >= '0' && *c <= '9' && seconds < 1e6f; c++)
        seconds = seconds * 10.0f + (float)(*c - '0');
    snprintf(name, sizeof name, "%.250s%s", argv[2], strchr(argv[2], '.') == NULL ? ".sfd" : "");
    queue_put(PIC, seconds, name);
}

static void cmd_queueflic(int argc, char **argv)
{
    if (argc != 2)
        PAL_Log("Usage: QueueFlic <name>");
    else
        queue_put(FLIC, 0.0f, argv[1]);
}

static void cmd_queuecommand(int argc, char **argv)
{
    char   text[TEXT_MAX_] = "";
    int    i;

    for (i = 1; i < argc; i++) {
        if (i > 1)
            strncat(text, " ", sizeof text - strlen(text) - 1u);
        strncat(text, argv[i], sizeof text - strlen(text) - 1u);
    }
    if (argc > 1)
        queue_put(CMD, 0.0f, text);
}

static void cmd_queueclear(int argc, char **argv)
{
    (void)argc; (void)argv;
    queue_clear();
    EnginePlayers_MusicPause(0);
}

static void cmd_queuestart(int argc, char **argv)
{
    static Item run[QUEUE_MAX];
    int         i, n = Q.count;

    (void)argc; (void)argv;
    if (Q.running || n == 0)
        return;
    if (enabled()) {
        Q.running = 1;
        Console_StuffCmd("con_off", 0);         /* 0x415880 -> 0x42db40 */
        return;
    }
    memcpy(run, Q.item, sizeof run);            /* the commands may use the queue */
    Q.count = Q.cur = Q.loop = 0;
    for (i = 0; i < n; i++) {
        if (run[i].kind == CMD)
            Console_StuffCmd(run[i].text, 0);
        else
            say(run[i].kind == FLIC ? "cut scene skipped: " : "skipped: ", run[i].text);
    }
}

static void cmd_queuestop(int argc, char **argv)
{
    (void)argc; (void)argv;
    if (Q.open || Q.behind != CMD)
        Q.cur--;                                /* `queuestart` shows it again */
    movie_close();
    screen_give_back();
    behind_end();
    Q.running = 0;
    EnginePlayers_MusicPause(0);
}

static void cmd_queuelist(int argc, char **argv)
{
    static const char *const kind[] = { "CMD", "FLC", "PIC", "DEM", "SND" };
    char line[TEXT_MAX_ + 16];
    int  i;

    (void)argc; (void)argv;
    for (i = 0; i < Q.count; i++) {             /* 0x415910 */
        snprintf(line, sizeof line, "[%02d] %s: %s", i, kind[Q.item[i].kind], Q.item[i].text);
        PAL_Log(line);
    }
}

void Engine_FlicInit(void)
{
    static const struct { const char *name; ConsoleCmdFn fn; } cmds[] = {
        { "queueflic", cmd_queueflic },   { "queuecommand", cmd_queuecommand },
        { "queueclear", cmd_queueclear }, { "queuestart", cmd_queuestart },
        { "queuestop", cmd_queuestop },   { "queuelist", cmd_queuelist },
        { "queuedemo", cmd_queuedemo },   { "queuepic", cmd_queuepic },
        { "queuesound", cmd_queuesound }, { "startmenu", cmd_startmenu }
    };
    size_t i;

    memset(&Q, 0, sizeof Q);
    for (i = 0; i < sizeof cmds / sizeof cmds[0]; i++)
        if (Console_FindCommand(cmds[i].name) < 0)
            (void)Console_AddCommand(cmds[i].name, cmds[i].fn, 0);
}

void Engine_FlicShutdown(void)
{
    movie_close();
    behind_end();
    PAL_AVI_Shutdown();
    memset(&Q, 0, sizeof Q);
}

/* ---- command line ----------------------------------------------------------- */

int Engine_FlicOption(int argc, char **argv, int *i)
{
    if (strcmp(argv[*i], "--flics") == 0) {
        O.flics = 1;
    } else if (strcmp(argv[*i], "--no-intro") == 0) {
        O.noIntro = 1;
    } else if (strcmp(argv[*i], "--media") == 0) {
        if (*i + 1 >= argc || argv[*i + 1][0] == '\0')
            return -1;
        if (strlen(argv[*i + 1]) >= sizeof O.media || !PAL_FS_Exists(argv[*i + 1])) {
            PAL_Log("--media: no such directory");
            return -1;
        }
        snprintf(O.media, sizeof O.media, "%s", argv[++*i]);
    } else {
        return 0;
    }
    return 1;
}
