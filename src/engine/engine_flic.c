/*
 * engine_flic.c — see engine_flic.h.
 *
 * Provenance: spec-derived (GPL v2 posture), addresses cited where used.
 */
#include "engine_flic.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "config/config.h"
#include "console/console.h"
#include "engine_players.h"
#include "engine_script.h"
#include "engine_subsystems.h"
#include "input/input.h"

#define QUEUE_MAX 35                    /* 0x415a70 */
#define TEXT_MAX_ 64                    /* room in retail's record */
#define PATH_CAP  600
#define FADE      10                    /* pictures, 0x414b60 */

typedef struct Item { int flic; char text[TEXT_MAX_]; } Item;

static struct {
    Item     item[QUEUE_MAX];
    int      count, cur;                /* cur: next to do */
    int      running;
    int      shown;                     /* the screen, palette and sound are the movie's */
    int      open;
    int      skip;                      /* 1 this movie, 2 all up to the next command */
    int      padHeld;                   /* buttons down at the last look */
    double   clock;                     /* --script runs */
    int      black;                     /* palette index of the border */
    int      frames, drawn;
    double   work, worst;               /* seconds to read, decode and show pictures */
    pal_avi_info info;
    char     name[TEXT_MAX_];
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
    if (n < 0 || n / 2 >= c->vpk_count)
        return 0;
    p = c->vpk_paths[n / 2];
    slash = strrchr(p, '/');
    snprintf(out, cap, "%.*s%s", slash != NULL ? (int)(slash - p) : 1, slash != NULL ? p : ".",
             n % 2 ? "/TNP" : "");
    return 1;
}

static void recase(char *s, int up)
{
    for (; *s != '\0'; s++)
        if (up ? *s >= 'a' && *s <= 'z' : *s >= 'A' && *s <= 'Z')
            *s = (char)(*s ^ 0x20);
}

/* "AVIS\cutscn1" -> an existing file. Only the last part counts, so a name cannot lead out
 * of the directory. Names come in capitals from the CD and small from some copies. */
static int find_movie(const char *name, char *out, size_t cap)
{
    static const char *const dirs[] = { "AVIS", "avis", "Avis" };
    char                     root[PATH_CAP], file[TEXT_MAX_ + 8];
    const char              *base = name, *p;
    size_t                   d;
    int                      n, up;

    for (p = name; *p != '\0'; p++)
        if (*p == '\\' || *p == '/' || *p == ':')
            base = p + 1;
    snprintf(file, sizeof file, "%s%s", base, strchr(base, '.') == NULL ? ".avi" : "");
    for (n = 0; Engine_MediaRoot(n, root, sizeof root); n++)
        for (d = 0; d < sizeof dirs / sizeof dirs[0]; d++)
            for (up = 1; up >= 0; up--) {
                recase(file, up);
                if ((size_t)snprintf(out, cap, "%s/%s/%s", root, dirs[d], file) < cap &&
                    PAL_FS_Exists(out))
                    return 1;
            }
    return 0;
}

/* ---- picture ---------------------------------------------------------------- */

/* The movie over the whole width, as high as its pixels are on a 320x200 screen, black
 * above and below (0x40a76f): a 320x168 movie covers rows 16 to 183 of 200. */
static void draw(const pal_avi_frame *f)
{
    const int left = Q.info.frames - 1 - f->index;
    uint8_t  *fb, rgb[768];
    int       w, h, high, top, x, y, i;
    float     bright = 1.0f;

    if (PAL_Video_GetFramebuffer(&fb, &w, &h) != PAL_OK || fb == NULL)
        return;
    high = (int)lrintf((float)h * 1.6f * (float)Q.info.height / (float)Q.info.width);
    if (high > h)
        high = h;                       /* retail's movies are all wide */
    top = (h - high) >> 1;
    memset(fb, Q.black, (size_t)w * (size_t)h);
    for (y = 0; y < high; y++) {
        const uint8_t *src = f->pixels + (ptrdiff_t)(y * Q.info.height / high) * f->stride;
        uint8_t       *dst = fb + (size_t)(top + y) * (size_t)w;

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
        for (Q.black = 0, i = 0; i < 256; i++) {        /* 0x4087f0: the darkest colour */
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

static void queue_clear(void)
{
    movie_close();
    screen_give_back();
    Q.count = Q.cur = Q.running = Q.skip = 0;
}

/* Everything up to the next movie that opens. 1 = one did. */
static int queue_run(void)
{
    while (Q.running && Q.cur < Q.count) {
        const Item it = Q.item[Q.cur++];        /* the command may change the queue */

        if (it.flic) {
            if (movie_open(it.text))
                return 1;
        } else {
            screen_give_back();
            Console_StuffCmd(it.text, 0);
        }
    }
    if (Q.running) {
        queue_clear();
        EnginePlayers_MusicPause(0);
    }
    return 0;
}

int Engine_FlicBusy(void)
{
    return Q.open || (Q.running && Q.cur < Q.count && Q.item[Q.cur].flic);
}

static void queue_put(int flic, const char *text)
{
    if (Q.count == QUEUE_MAX) {
        PAL_Log("Queue is full");
        return;
    }
    Q.item[Q.count].flic = flic;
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
        queue_put(1, k[i]);
    Q.running = 1;
}

int Engine_FlicFrame(double step)
{
    if (!O.introDone)
        intro();
    if (Q.open) {
        PAL_Input_Pump();
        if (movie_step(step))
            return 1;
        movie_close();
        while (Q.skip == 2 && Q.cur < Q.count && Q.item[Q.cur].flic)
            Q.cur++;
        Q.skip = 0;
    }
    return Q.running && queue_run();
}

int Engine_FlicKey(pal_key key, int repeat)
{
    const int all = key == PAL_KEY_ENTER || key == PAL_KEY_ESCAPE;

    if (!Q.open)
        return 0;
    if (!repeat && Q.skip < 1 + all)
        Q.skip = 1 + all;
    return 1;
}

/* ---- console ---------------------------------------------------------------- */

static void cmd_queueflic(int argc, char **argv)
{
    if (argc != 2)
        PAL_Log("Usage: QueueFlic <name>");
    else
        queue_put(1, argv[1]);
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
        queue_put(0, text);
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
    Q.count = Q.cur = 0;
    for (i = 0; i < n; i++) {
        if (run[i].flic)
            say("cut scene skipped: ", run[i].text);
        else
            Console_StuffCmd(run[i].text, 0);
    }
}

static void cmd_queuestop(int argc, char **argv)
{
    (void)argc; (void)argv;
    if (Q.open)
        Q.cur--;                                /* `queuestart` shows it again */
    movie_close();
    screen_give_back();
    Q.running = 0;
    EnginePlayers_MusicPause(0);
}

static void cmd_queuelist(int argc, char **argv)
{
    char line[TEXT_MAX_ + 16];
    int  i;

    (void)argc; (void)argv;
    for (i = 0; i < Q.count; i++) {             /* 0x415910 */
        snprintf(line, sizeof line, "[%02d] %s: %s", i, Q.item[i].flic ? "FLC" : "CMD", Q.item[i].text);
        PAL_Log(line);
    }
}

void Engine_FlicInit(void)
{
    static const struct { const char *name; ConsoleCmdFn fn; } cmds[] = {
        { "queueflic", cmd_queueflic },   { "queuecommand", cmd_queuecommand },
        { "queueclear", cmd_queueclear }, { "queuestart", cmd_queuestart },
        { "queuestop", cmd_queuestop },   { "queuelist", cmd_queuelist }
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
        snprintf(O.media, sizeof O.media, "%s", argv[++*i]);
    } else {
        return 0;
    }
    return 1;
}
