/* engine_script.c — see engine_script.h.
 * Provenance: original. */
#include "engine_script.h"

#include "engine_flic.h"

#include <stdio.h>
#include <string.h>

#include "console/console.h"
#include "engine_camera.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "input/bind.h"
#include "input/input.h"
#include "map/map.h"
#include "pal.h"
#include "tex/tex.h"
#include "world/world.h"

typedef struct Line { int frame; char op[8]; char arg[96]; } Line;
static Line *g_line;                        /* as many as the file has */
static int   g_count, g_active;
/* The first and the last frame of so many lines each: a long recording is not gone through for every picture.
 * (On a 3DS that took 12 ms of it.) */
#define BLOCK 256
typedef struct { int from, to; } Span;
static Span *g_span;
static int   g_other;                       /* line number of the first line that is no key, 0 = none */
static void (*g_driver)(int frame);
static float g_eye[5];                      /* the view of `eye` */
static int   g_eyeOn;

int EngineScript_Eye(float at[3], float *yaw, float *pitch)
{
    if (!g_eyeOn) return 0;
    memcpy(at, g_eye, 3 * sizeof at[0]);
    *yaw = g_eye[3];
    *pitch = g_eye[4];
    return 1;
}

void EngineScript_SetDriver(void (*driver)(int frame)) { g_driver = driver; }
int  EngineScript_Active(void) { return g_active; }

static pal_key key_named(const char *k)
{
    static const struct { const char *n; pal_key k; } t[] = {
        { "up", PAL_KEY_UP }, { "down", PAL_KEY_DOWN }, { "left", PAL_KEY_LEFT },
        { "right", PAL_KEY_RIGHT }, { "space", PAL_KEY_SPACE }, { "ctrl", PAL_KEY_LCTRL },
        { "shift", PAL_KEY_LSHIFT }, { "enter", PAL_KEY_ENTER }, { "esc", PAL_KEY_ESCAPE },
        { "tab", PAL_KEY_TAB }, { "[", PAL_KEY_LBRACKET }, { "]", PAL_KEY_RBRACKET },
        { "f6", PAL_KEY_F6 }, { "f8", PAL_KEY_F8 },
    };
    size_t i;
    if (k[0] != '\0' && k[1] == '\0') {
        if (k[0] >= 'a' && k[0] <= 'z') return (pal_key)(PAL_KEY_A + (k[0] - 'a'));
        if (k[0] >= '0' && k[0] <= '9') return (pal_key)(PAL_KEY_0 + (k[0] - '0'));
    }
    for (i = 0; i < sizeof t / sizeof t[0]; i++)
        if (strcmp(t[i].n, k) == 0) return t[i].k;
    return PAL_KEY_NONE;
}

static int parse_int(const char **s)
{
    int v = 0, neg = 0;
    while (**s == ' ') (*s)++;
    if (**s == '-') { neg = 1; (*s)++; }
    while (**s >= '0' && **s <= '9') v = v * 10 + (*(*s)++ - '0');
    return neg ? -v : v;
}

/* The next word of *s into out, all of it skipped. 1 = there was one and it fits. */
static int word(const char **s, char *out, size_t cap)
{
    size_t n = 0, len = 0;
    while (**s == ' ' || **s == '\t') (*s)++;
    for (; **s != '\0' && **s != ' ' && **s != '\t'; (*s)++, len++)
        if (n + 1 < cap) out[n++] = **s;
    out[n] = '\0';
    while (**s == ' ' || **s == '\t') (*s)++;
    return len > 0 && len < cap;
}

static int is_key_line(const Line *l)
{
    return (strcmp(l->op, "down") == 0 || strcmp(l->op, "up") == 0) && key_named(l->arg) != PAL_KEY_NONE;
}

static void warn(int number, const char *what)
{
    char line[120];
    snprintf(line, sizeof line, "SCRIPT: line %d %s", number, what);
    PAL_Log(line);
}

/* 1 = *out is a directive. Blank lines and # comments are nothing; any other line that is
 * not one is reported and left out rather than run in part. */
static int parse_line(const char *text, int number, Line *out)
{
    static const char *const ops[] = { "down", "up", "tap", "cmd", "warp", "shot", "state", "list", "eye" };
    const char *q = text;
    char        frame[10];                  /* nine digits: more frames than a year has */
    const char *f = frame;
    size_t      n;

    while (*q == ' ' || *q == '\t') q++;
    if (*q == '\0' || *q == '#') return 0;
    if (g_other == 0) g_other = number;             /* taken back below for a key */
    if (!word(&q, frame, sizeof frame) || (out->frame = parse_int(&f)) < 0 || *f != '\0') {
        warn(number, "does not begin with a frame number, ignored");
        return 0;
    }
    if (!word(&q, out->op, sizeof out->op)) {
        warn(number, "has no directive this game knows, ignored");
        return 0;
    }
    if (strlen(q) >= sizeof out->arg) {
        warn(number, "is too long, ignored");
        return 0;
    }
    memcpy(out->arg, q, strlen(q) + 1u);
    for (n = strlen(out->arg); n > 0 && (out->arg[n - 1] == ' ' || out->arg[n - 1] == '\t'); n--)
        out->arg[n - 1] = '\0';
    for (n = 0; n < sizeof ops / sizeof ops[0] && strcmp(ops[n], out->op) != 0; n++) ;
    if (n == sizeof ops / sizeof ops[0]) {
        warn(number, "has no directive this game knows, ignored");
        return 0;
    }
    if (g_other == number && is_key_line(out)) g_other = 0;
    return 1;
}

int EngineScript_KeysOptions(int argc, char **argv)
{
    static const struct { const char *name; int values; } ok[] = {
        { "--keys-only", 0 }, { "--script", 1 }, { "--vpk", 1 }, { "--map", 1 }, { "--zone-mb", 1 },
        { "--media", 1 }, { "--no-intro", 0 }, { "--flics", 0 }, { "--menu", 0 }, { "--window", 0 }, { "--renderer", 1 }, { "--look", 1 }, { "--light", 1 }, { "--texel-gamma", 0 },
        { "--frames", 1 }
    };
    char   line[120];
    size_t k;
    int    i;

    for (i = 1; i < argc; i += 1 + ok[k].values) {
        for (k = 0; k < sizeof ok / sizeof ok[0] && strcmp(argv[i], ok[k].name) != 0; k++) ;
        if (k == sizeof ok / sizeof ok[0]) {
            snprintf(line, sizeof line, "KEYS: --keys-only does not allow %.60s", argv[i]);
            PAL_Log(line);
            return 0;
        }
    }
    return 1;
}

int EngineScript_KeysOnly(void)
{
    char line[160];
    int  i, saves = 0, loads = 0;

    if (!g_active) {
        PAL_Log("KEYS: --keys-only needs a --script");
        return 0;
    }
    if (g_other != 0) {
        warn(g_other, "is not \"<frame> down|up <key>\"");
        return 0;
    }
    if (g_count == 0) {
        PAL_Log("KEYS: the script holds no keys");
        return 0;
    }
    for (i = 0; i < g_count; i++) {     /* a scripted run has the default bindings */
        const char *cmd = Bind_Default((int)key_named(g_line[i].arg));

        saves += strcmp(g_line[i].op, "down") == 0 && strcmp(cmd, "quicksave") == 0;
        loads += strcmp(g_line[i].op, "down") == 0 && strcmp(cmd, "quickload") == 0;
    }
    snprintf(line, sizeof line, "KEYS: the script holds %d key events and nothing else; quicksave pressed %d times,"
             " quickload %d", g_count, saves, loads);
    PAL_Log(line);
    return 1;
}

int EngineScript_Load(const char *path)
{
    void       *buf = NULL;
    size_t      len = 0, i = 0, lines;
    const char *p;

    g_count = g_other = 0;
    if (PAL_FS_LoadFile(path, &buf, &len) != PAL_OK) return 0;
    p = (const char *)buf;
    g_active = 1;
    PAL_Mem_Free(g_line);
    PAL_Mem_Free(g_span);
    for (lines = 1; i < len; i++) lines += p[i] == '\n';
    g_line = PAL_Mem_Alloc(lines * sizeof *g_line);
    g_span = PAL_Mem_Alloc((lines / BLOCK + 1u) * sizeof *g_span);
    if (g_line == NULL || g_span == NULL) {
        PAL_Mem_Free(g_line);
        PAL_Mem_Free(g_span);
        g_line = NULL;
        g_span = NULL;
        g_active = 0;
        PAL_FS_FreeFile(buf);
        return 0;
    }
    i = 0;
    lines = 0;
    while (i < len) {
        char   line[256];
        size_t n = 0, start = i;
        for (; i < len && p[i] != '\n'; i++)
            if (n + 1 < sizeof line && p[i] != '\r') line[n++] = p[i];
        line[n] = '\0';
        lines++;
        if (i - start >= sizeof line && line[0] != '#') {
            warn((int)lines, "is too long, ignored");
            if (g_other == 0) g_other = (int)lines;
        } else {
            g_count += parse_line(line, (int)lines, &g_line[g_count]);
        }
        i++;
    }
    PAL_FS_FreeFile(buf);
    for (i = 0; i < (size_t)g_count; i++) {
        Span *b = &g_span[i / BLOCK];

        if (i % BLOCK == 0 || g_line[i].frame < b->from) b->from = g_line[i].frame;
        if (i % BLOCK == 0 || g_line[i].frame > b->to) b->to = g_line[i].frame;
    }
    return 1;
}

static void log_state(int frame)
{
    char        line[200];
    int         s = Engine_FindPlayerSlot();
    EntityPool *pool = Engine_EntityPool();
    float       o[3] = { 0, 0, 0 }, a[3] = { 0, 0, 0 }, v[3] = { 0, 0, 0 };

    if (pool != NULL && s >= 0) {
        const Entity *e = Entity_ConstAt(pool, s);
        Entity_GetOrigin(e, o); Entity_GetAngles(e, a); Entity_GetVelocity(e, v);
    }
    snprintf(line, sizeof line,
             "STATE f%d %s slot=%d hp=%d pos=%.1f,%.1f,%.1f vel=%.0f,%.0f,%.0f yaw=%.2f live=%u t=%.2f",
             frame, Engine_LevelName(), s,
             (pool != NULL && s >= 0) ? (int)Entity_Health(Entity_ConstAt(pool, s)) : 0,
             (double)o[0], (double)o[1], (double)o[2], (double)v[0], (double)v[1], (double)v[2],
             (double)a[0], pool != NULL ? (unsigned)EntityPool_LiveCount(pool) : 0u,
             (double)World_Time(Engine_World()));
    PAL_Log(line);
    for (s = 0; EngineLevel_NetGame() != 0 && s < ENGINE_PLAYERS_MAX; s++) {
        const WorldPlayer *p = &EnginePlayers_Table()->p[s];

        if (!p->active || !Entity_IsLive(pool, p->entity))
            continue;
        Entity_GetOrigin(Entity_ConstAt(pool, p->entity), o);
        snprintf(line, sizeof line, "PLAYER f%d %d %s slot=%d hp=%d score=%d pos=%.0f,%.0f,%.0f", frame, s, p->name, p->entity,
                 (int)Entity_Health(Entity_ConstAt(pool, p->entity)), p->score, (double)o[0], (double)o[1], (double)o[2]);
        PAL_Log(line);
    }
    {
        float c[3], yaw, pitch, roll;
        if (EngineCamera_View(c, &yaw, &pitch, &roll)) {
            snprintf(line, sizeof line, "CAMERA f%d eye=%.1f,%.1f,%.1f yaw=%.2f pitch=%.3f roll=%.2f", frame,
                     (double)c[0], (double)c[1], (double)c[2], (double)yaw, (double)pitch, (double)roll);
            PAL_Log(line);
        }
    }
}

/* Appends " key=value ..." of world actor `kv` to line; 1 if a value contains TEXT. */
static int kv_append(const Map *m, int kv, const char *text, char *line, size_t cap)
{
    const MapWorldActor *a;
    int i, hit = 0;

    if (m == NULL || kv < 0 || (uint32_t)kv >= m->worldActorCount) return 0;
    a = &m->worldActors[kv];
    for (i = 0; i < a->kvCount; i++) {
        int32_t x = a->kvIndices[i];
        size_t  n = strlen(line);
        if (x < 0 || (uint32_t)x >= m->kvCount) continue;
        hit |= strstr(m->kvpairs[x].value, text) != NULL;
        snprintf(line + n, cap - n, " %.31s=%.31s", m->kvpairs[x].key, m->kvpairs[x].value);
    }
    return hit;
}

/* `list TEXT`: every live actor whose class name or a map key value contains TEXT
 * ("list" alone: all). */
static void log_actors(const char *text)
{
    World *w = Engine_World();
    int    i;

    for (i = 0; w != NULL && i < WORLD_MAX_SCRIPTS; i++) {
        const Entity *e;
        const char   *name;
        char          line[400];
        int           kv;
        float         o[3];

        if (!Entity_IsLive(w->pool, i)) continue;
        e = Entity_ConstAt(w->pool, i);
        name = w->object ? Object_String(w->object, (int32_t)Entity_GetRaw(e, ENTITY_O_STRING_INDEX / 4u)) : NULL;
        if (name == NULL) name = "?";
        kv = (int)Entity_GetRaw(e, ENTITY_O_KV_INDEX / 4u);
        Entity_GetOrigin(e, o);
        snprintf(line, sizeof line, "ACTOR %d %.40s pos=%.0f,%.0f,%.0f hp=%d kv=%d:", i, name,
                 (double)o[0], (double)o[1], (double)o[2], (int)Entity_Health(e), kv);
        if (!kv_append(Engine_Map(), kv, text, line, sizeof line) && strstr(name, text) == NULL) continue;
        PAL_Log(line);
    }
}

/* From line i on: the first one whose block has something for this frame, or for two frames ago (`tap`). */
static int line_from(int i, int frame)
{
    while (i % BLOCK == 0 && i < g_count &&
           (g_span[i / BLOCK].from > frame || g_span[i / BLOCK].to + 2 < frame))
        i += BLOCK;
    return i;
}

void EngineScript_Input(int frame)
{
    int i;
    if (g_driver != NULL) g_driver(frame);
    for (i = line_from(0, frame); i < g_count; i = line_from(i + 1, frame)) {
        const char *op = g_line[i].op;
        pal_key     k;
        if (g_line[i].frame != frame && g_line[i].frame + 2 != frame) continue;
        k = key_named(g_line[i].arg);
        if (strcmp(op, "tap") == 0) {
            if (g_line[i].frame == frame) Engine_HandleKey(k, 1);
            if (g_line[i].frame + 2 == frame) Engine_HandleKey(k, 0);
        }
        if (g_line[i].frame != frame) continue;
        if (strcmp(op, "down") == 0) Engine_HandleKey(k, 1);
        else if (strcmp(op, "up") == 0) Engine_HandleKey(k, 0);
        else if (strcmp(op, "cmd") == 0) Console_StuffCmd(g_line[i].arg, 0);
        else if (strcmp(op, "eye") == 0) {
            const char *q = g_line[i].arg;
            int         n;
            g_eyeOn = *q != '\0';
            for (n = 0; n < 5; n++) g_eye[n] = (float)parse_int(&q);
        }
        else if (strcmp(op, "warp") == 0 && Engine_FindPlayerSlot() >= 0) {
            const char *q = g_line[i].arg;
            Entity *e = Entity_At(Engine_EntityPool(), Engine_FindPlayerSlot());
            float   x = (float)parse_int(&q), y = (float)parse_int(&q), z = (float)parse_int(&q);
            Entity_SetOrigin(e, x, y, z);
            while (*q == ' ') q++;
            if (*q != '\0') Entity_SetFloat(e, 0xa4u / 4u, (float)parse_int(&q) * 0.017453292f);
        }
    }
}

void EngineScript_Present(int frame)
{
    int i;
    for (i = line_from(0, frame); i < g_count; i = line_from(i + 1, frame)) {
        if (g_line[i].frame != frame) continue;
        if (strcmp(g_line[i].op, "state") == 0) log_state(frame);
        else if (strcmp(g_line[i].op, "list") == 0) log_actors(g_line[i].arg);
        else if (strcmp(g_line[i].op, "shot") == 0) {
            uint8_t *px; int stride, h, x, y; pal_file f; char hdr[32];
            static uint8_t pal[768];
            pal_gpu_info gpu;
            uint8_t *rgb;
            static uint8_t row[3 * 1024];
            if (PAL_Gpu_Info(&gpu)) {                 /* what the chip has drawn */
                rgb = PAL_Mem_Alloc((size_t)gpu.width * (size_t)gpu.height * 3u);
                if (rgb != NULL && PAL_Gpu_ReadPixels(rgb, gpu.width, gpu.height) &&
                    PAL_FS_OpenMode(g_line[i].arg, &f, NULL, PAL_FS_WRITE) == PAL_OK) {
                    snprintf(hdr, sizeof hdr, "P6\n%d %d\n255\n", gpu.width, gpu.height);
                    PAL_FS_Write(f, hdr, strlen(hdr));
                    PAL_FS_Write(f, rgb, (size_t)gpu.width * (size_t)gpu.height * 3u);
                    PAL_FS_Close(f);
                }
                PAL_Mem_Free(rgb);
                continue;
            }
            if (Engine_FlicPalette() != NULL)
                memcpy(pal, Engine_FlicPalette(), sizeof pal);
            else if (!Engine_ScreenPalette(pal))
                continue;
            if (PAL_Video_GetFramebuffer(&px, &stride, &h) != PAL_OK || px == NULL || stride <= 0 || stride > 1024 || h <= 0 ||
                PAL_FS_OpenMode(g_line[i].arg, &f, NULL, PAL_FS_WRITE) != PAL_OK) continue;
            snprintf(hdr, sizeof hdr, "P6\n%d %d\n255\n", stride, h);
            PAL_FS_Write(f, hdr, strlen(hdr));
            for (y = 0; y < h; y++) {
                for (x = 0; x < stride; x++) memcpy(row + 3 * x, pal + 3 * px[y * stride + x], 3);
                PAL_FS_Write(f, row, (size_t)stride * 3);
            }
            PAL_FS_Close(f);
        }
    }
}
