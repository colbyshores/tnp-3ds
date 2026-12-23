/* engine_script.c — see engine_script.h.
 * Provenance: original. */
#include "engine_script.h"

#include <stdio.h>
#include <string.h>

#include "console/console.h"
#include "engine_camera.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "input/input.h"
#include "map/map.h"
#include "pal.h"
#include "tex/tex.h"
#include "world/world.h"

typedef struct Line { int frame; char op[8]; char arg[96]; } Line;
static Line *g_line;                        /* as many as the file has */
static int   g_count, g_active;
static void (*g_driver)(int frame);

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

int EngineScript_Load(const char *path)
{
    void       *buf = NULL;
    size_t      len = 0, i = 0, lines;
    const char *p;

    g_count = 0;
    if (PAL_FS_LoadFile(path, &buf, &len) != PAL_OK) return 0;
    p = (const char *)buf;
    g_active = 1;
    PAL_Mem_Free(g_line);
    for (lines = 1; i < len; i++) lines += p[i] == '\n';
    g_line = PAL_Mem_Alloc(lines * sizeof *g_line);
    if (g_line == NULL) len = 0;
    i = 0;
    while (i < len) {
        char        line[128];
        size_t      n = 0;
        const char *q = line;
        for (; i < len && p[i] != '\n'; i++)
            if (n + 1 < sizeof line && p[i] != '\r') line[n++] = p[i];
        line[n] = '\0';
        i++;
        if (line[0] < '0' || line[0] > '9') continue;
        g_line[g_count].frame = parse_int(&q);
        while (*q == ' ') q++;
        for (n = 0; *q != '\0' && *q != ' ' && n + 1 < sizeof g_line[0].op; q++) g_line[g_count].op[n++] = *q;
        g_line[g_count].op[n] = '\0';
        while (*q == ' ') q++;
        strncpy(g_line[g_count].arg, q, sizeof g_line[0].arg - 1);
        g_line[g_count].arg[sizeof g_line[0].arg - 1] = '\0';
        g_count++;
    }
    PAL_FS_FreeFile(buf);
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

void EngineScript_Input(int frame)
{
    int i;
    if (g_driver != NULL) g_driver(frame);
    for (i = 0; i < g_count; i++) {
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
    for (i = 0; i < g_count; i++) {
        if (g_line[i].frame != frame) continue;
        if (strcmp(g_line[i].op, "state") == 0) log_state(frame);
        else if (strcmp(g_line[i].op, "list") == 0) log_actors(g_line[i].arg);
        else if (strcmp(g_line[i].op, "shot") == 0) {
            uint8_t *px; int stride, h, x, y; pal_file f; char hdr[32];
            static uint8_t pal[768];
            static uint8_t row[3 * 1024];
            if (!Tex_PresentPalette(Console_GetFloat("GAMMA", 0.8f), Console_GetFloat("BRIGHTNESS", 0.5f), Console_GetFloat("CONTRAST", 0.5f), pal) || PAL_Video_GetFramebuffer(&px, &stride, &h) != PAL_OK || stride > 1024 ||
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
