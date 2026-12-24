/*
 * bot.c — plays a level the way a player does and writes down the keys it pressed.
 *
 *   playbot --plan FILE [--plan FILE...] --record KEYS [engine options]
 *
 * It runs the ordinary engine (Engine_Main) at the fixed step of `--script` and is called
 * once per frame through EngineScript_SetDriver. It READS the game state freely (actors,
 * brushes, polygons) and ACTS through Engine_HandleKey alone: it writes no entity, no cvar
 * and no console command. Every key goes to the record, which is an ordinary --script file
 * holding nothing but `down` and `up` lines: the proof of a playthrough is the unmodified
 * engine replaying that file, without this program.
 *
 * The plan is the walkthrough (README.md): where to go and what to press. Finding the way,
 * opening the doors on it, fighting and dodging is done here.
 *
 * Provenance: original. Test tool, no counterpart in the game.
 */
#define _GNU_SOURCE
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "engine.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_script.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "map/map.h"
#include "nav.h"
#include "menu/menu.h"
#include "engine_flic.h"
#include "pcode/object.h"
#include "world/world.h"
#include "world/world_players.h"
#include "world/world_collide.h"

int Engine_Main(int argc, char **argv);

#define PI 3.14159265f
#define TURN (160.0f / 30.0f * PI / 180.0f)      /* what an arrow key turns in a frame */

typedef struct Step { char op[16]; float v[6]; int nv; char s[64]; int line; } Step;

static Step  g_step[1024];
static int   g_steps, g_at, g_since;             /* current step, frames spent on it     */
static FILE *g_rec;
static Nav   g_nav;
static int   g_frame, g_self, g_verbose, g_failed, g_shots;
static float g_me[3], g_yaw;
static char  g_level[32];
static char  g_shotdir[200], g_note[80];
static float g_probe_from[4];
static int   g_fight = 1, g_level_start, g_seed = 10;      /* the seed varies how it dodges */

/* ---- keys --------------------------------------------------------------- */

enum { K_W, K_S, K_A, K_D, K_LEFT, K_RIGHT, K_SHIFT, K_CTRL, K_SPACE, K_E, K_ENTER, K_TAB,
       K_1, K_2, K_3, K_4, K_5, K_6, K_7, K_8, K_9, K_0, K_ITEM, K_NEXTITEM, K_CROUCH, K_STAND, K_N };
static const struct { const char *name; pal_key key; } g_keys[K_N] = {
    { "w", PAL_KEY_W }, { "s", PAL_KEY_S }, { "a", PAL_KEY_A }, { "d", PAL_KEY_D },
    { "left", PAL_KEY_LEFT }, { "right", PAL_KEY_RIGHT }, { "shift", PAL_KEY_LSHIFT },
    { "ctrl", PAL_KEY_LCTRL }, { "space", PAL_KEY_SPACE }, { "e", PAL_KEY_E },
    { "enter", PAL_KEY_ENTER }, { "tab", PAL_KEY_TAB }, { "1", PAL_KEY_1 }, { "2", PAL_KEY_2 },
    { "3", PAL_KEY_3 }, { "4", PAL_KEY_4 }, { "5", PAL_KEY_5 }, { "6", PAL_KEY_6 },
    { "7", PAL_KEY_7 }, { "8", PAL_KEY_8 }, { "9", PAL_KEY_9 }, { "0", PAL_KEY_0 },
    { "f", PAL_KEY_F }, { "]", PAL_KEY_RBRACKET }, { "c", PAL_KEY_C }, { "x", PAL_KEY_X },
};
static int g_down[K_N], g_want[K_N], g_tap[K_N];

static void tap(int k) { if (g_tap[k] == 0) g_tap[k] = 4; }     /* 2 frames down, 2 up */

static void keys_send(void)
{
    int k;
    for (k = 0; k < K_N; k++) {
        int w = g_want[k];
        if (g_tap[k] > 0) w |= g_tap[k]-- > 2;
        if (w == g_down[k]) continue;
        g_down[k] = w;
        Engine_HandleKey(g_keys[k].key, w);
        fprintf(g_rec, "%d %s %s\n", g_frame, w ? "down" : "up", g_keys[k].name);
    }
    fflush(g_rec);                               /* whatever happens later, no line is cut */
}

/* ---- the world ---------------------------------------------------------- */

static const Entity *ent(int s) { return Entity_ConstAt(g_nav.pool, s); }
static float mf(int s, unsigned off) { return Entity_GetFloat(ent(s), off / 4u); }
static uint32_t mu(int s, unsigned off) { return Entity_GetRaw(ent(s), off / 4u); }
static void at(int s, float o[3]) { Entity_GetOrigin(ent(s), o); }

static const char *kv(int s, const char *key)
{
    const Map *m = g_nav.map;
    int        k = Entity_KVIndex(ent(s)), i;
    if (k < 0 || k >= (int)m->worldActorCount) return "";
    for (i = 0; i < m->worldActors[k].kvCount; i++) {
        const MapKeyValuePair *p = &m->kvpairs[m->worldActors[k].kvIndices[i]];
        if (strncasecmp(p->key, key, MAP_KV_LEN) == 0) return p->value;
    }
    return "";
}

static const char *name_of(int s)
{
    const char *n = g_nav.world->object ? Object_String(g_nav.world->object, (int32_t)mu(s, ENTITY_O_STRING_INDEX)) : NULL;
    return n ? n : "?";
}

static int find(const char *name)
{
    int i;
    for (i = 0; i < ENTITY_MAX_SLOTS; i++)
        if (Entity_IsLive(g_nav.pool, i) && (strcasecmp(kv(i, "name"), name) == 0 || strcasecmp(name_of(i), name) == 0)) return i;
    return -1;
}

static int solid(int s) { return (mu(s, ENTITY_O_FLAGS) & WC_F_SOLID) != 0u; }

/* An enemy that is alive: the class bits PlayerAim looks for, less the props. */
#define T_MONSTER 0x007fffffu                    /* security men (0x01000000) may be neutral: only when named */
#define T_NAMED   0x07000000u
static int g_must = -1;                          /* the plan wants this one dead */
static int hostile(int s)
{
    const char *t = kv(s, "actortype");
    if (s == g_self || !Entity_IsLive(g_nav.pool, s) || Entity_Health(ent(s)) <= 0 || !solid(s)) return 0;
    if (mu(s, ENTITY_O_FLAGS) & (ENTITY_FLAG_POLYOBJ | 0x20u)) return 0;
    if (strncasecmp(t, "def_", 4) == 0 || strncasecmp(t, "i_", 2) == 0 || strcasecmp(t, "dummy") == 0) return 0;
    if (strcasecmp(t, "health_station") == 0) return 0;
    /* The company's own guards (0x01000000) are passed by, unless they stand in the way. */
    if ((mu(s, ENTITY_O_TYPEMASK_A) & 0x01000000u) != 0u && hypotf(mf(s, ENTITY_O_ORIGIN_X) - g_me[0], mf(s, ENTITY_O_ORIGIN_Y) - g_me[1]) < 130.0f) return 1;
    return (mu(s, ENTITY_O_TYPEMASK_A) & (T_MONSTER | (s == g_must ? T_NAMED : 0u))) != 0u;
}

static int is_door(int s)
{
    const char *t = kv(s, "actortype");
    return (mu(s, ENTITY_O_FLAGS) & ENTITY_FLAG_POLYOBJ) && (strcasestr(t, "door") != NULL || strcasecmp(t, "verticalplat") == 0) && kv(s, "stuck")[0] == '\0' &&
           (kv(s, "use")[0] == '1' || kv(s, "touch")[0] == '1');
}

static int breakable(int s)
{
    if (mu(s, ENTITY_O_FLAGS) & ENTITY_FLAG_POLYOBJ) return kv(s, "health")[0] != '\0' && atoi(kv(s, "health")) < 1000;
    return Entity_Health(ent(s)) > 0 && Entity_Health(ent(s)) < 200;
}

static int is_teleport(int s) { return strcasecmp(kv(s, "actortype"), "teleport") == 0; }
/* Brushes the plan says will open by themselves when one comes near (`opens NAME`). */
static char g_opens[16][32];
static int  g_openn;
static int opens(int s)
{
    int i;
    for (i = 0; i < g_openn; i++) if (strcasecmp(kv(s, "name"), g_opens[i]) == 0) return 1;
    return 0;
}

static int passable(int s) { return is_teleport(s) || opens(s) || is_door(s) || breakable(s) || hostile(s); }

static float ang(float a) { while (a > PI) a -= 2 * PI; while (a < -PI) a += 2 * PI; return a; }

/* ---- acting ------------------------------------------------------------- */

static float face(float dir)                     /* turn towards; returns the error left */
{
    float d = ang(dir - g_yaw);
    if (d > TURN * 0.5f) g_want[K_LEFT] = 1;
    else if (d < -TURN * 0.5f) g_want[K_RIGHT] = 1;
    return fabsf(d);
}

static int g_yield;                              /* step back until then: a door squeezes us */

static void go(float dir, int run)               /* move that way, whatever the facing */
{
    float d = ang((g_frame < g_yield ? dir + PI : dir) - g_yaw);
    int   o = (int)lrintf(d / (PI / 4.0f));
    if (o == 0 || o == 1 || o == -1) g_want[K_W] = 1;
    if (o >= 3 || o <= -3) g_want[K_S] = 1;
    if (o >= 1 && o <= 3) g_want[K_A] = 1;
    if (o <= -1 && o >= -3) g_want[K_D] = 1;
    g_want[K_SHIFT] = run;
}

static void say(const char *what)
{
    float o[3];
    if (g_self < 0) { printf("BOT f%d %s: %s\n", g_frame, g_level, what); return; }
    at(g_self, o);
    printf("BOT f%d %s step %d (line %d %s) hp=%d pos=%.0f,%.0f,%.0f yaw=%.2f: %s\n", g_frame, g_level, g_at,
           g_at < g_steps ? g_step[g_at].line : 0, g_at < g_steps ? g_step[g_at].op : "end",
           (int)Entity_Health(ent(g_self)), (double)o[0], (double)o[1], (double)o[2], (double)g_yaw, what);
}

/* The surroundings as the bot sees them: . free  # wall  D brush  o actor  blank no floor. */
static void picture(const float c[3], float s)
{
    int x, y;
    for (y = 20; y >= -20; y--) {
        char l[82];
        for (x = -36; x <= 36; x++) {
            float p[3] = { c[0] + (float)x * 8.0f * s, c[1] + (float)y * 12.0f * s, c[2] }, z;
            int   b;
            if (!Nav_Floor(&g_nav, p[0], p[1], p[2], 60.0f * s, 60.0f * s, &z, NULL)) { l[x + 36] = ' '; continue; }
            p[2] = z;
            b = Nav_Blocked(&g_nav, p, g_nav.radius);
            l[x + 36] = x == 0 && y == 0 ? '@' : b == -1 ? '.' : b < 0 ? '#' : hostile(b) ? 'M' : (mu(b, ENTITY_O_FLAGS) & ENTITY_FLAG_POLYOBJ) ? 'D' : 'o';
        }
        l[73] = 0;
        printf("MAP %s\n", l);
    }
}

static void fail(const char *why)
{
    char b[160];
    if (g_failed) return;
    g_failed = 1;
    snprintf(b, sizeof b, "FAILED: %s", why);
    say(b);
    if (g_self >= 0) { picture(g_me, 1.0f); Nav_Column(&g_nav, g_step[g_at].v[0], g_step[g_at].v[1]); }
    Engine_RequestQuit();
}

/* ---- walking ------------------------------------------------------------ */

static NavPoint g_way[NAV_MAX_PATH];
static int      g_wayn, g_wayi, g_wayage;
static float    g_last[3];
static int      g_still, g_jumps;

static int      g_retry;
static void way_drop(void) { g_wayn = 0; g_retry = 0; }

/* One frame of walking to `to`; 1 = there. */
static void arm_for(int hp, float d, int boss);

static int walk(const float to[3], float r, float zr)
{
    float d, dir;
    int   i, best, b = -1;
    char  msg[160];

    d = hypotf(to[0] - g_me[0], to[1] - g_me[1]);
    if (d <= r && fabsf(to[2] - g_me[2]) <= zr) { way_drop(); return 1; }
    if (g_wayn == 0 && g_retry > 0) {            /* nothing found a moment ago: let the world move */
        g_retry--;
        if (++g_still > 300) fail("no way");
        return 0;
    }
    if (g_wayn == 0 || (g_wayage++ > (g_wayn > 60 ? 150 : 45) && (mu(g_self, ENTITY_O_FLAGS) & WC_F_GROUNDED))) {
        int had = g_wayn;
        g_wayn = Nav_Path(&g_nav, g_me, to, r > 12.0f ? r - 4.0f : r, zr, g_way, NAV_MAX_PATH);
        g_wayi = 0; g_wayage = 0;
        if (g_wayn == 0) {
            if (g_since % 60 == 0 || had || g_since < 3) { snprintf(msg, sizeof msg, "no way to %.0f,%.0f,%.0f, closest %.0f,%.0f,%.0f", (double)to[0], (double)to[1], (double)to[2], (double)g_nearest[0], (double)g_nearest[1], (double)g_nearest[2]); say(msg); }
            g_retry = 20;
            return 0;
        }
        if (g_verbose) { snprintf(msg, sizeof msg, "way of %d points to %.0f,%.0f,%.0f", g_wayn, (double)to[0], (double)to[1], (double)to[2]); say(msg); }
    }
    /* the farthest point ahead that can be walked to straight */
    for (best = g_wayi, i = g_wayi; i < g_wayn && i < g_wayi + 15; i++) {     /* as far as the look below reaches: corners are cut */
        if (hypotf(g_way[i].p[0] - g_me[0], g_way[i].p[1] - g_me[1]) < 14.0f && fabsf(g_way[i].p[2] - g_me[2]) < 40.0f) best = i + 1;
        else if (i > g_wayi + 3 && (g_way[i].jump || g_way[i].by >= 0)) break;
    }
    g_wayi = best < g_wayn ? best : g_wayn - 1;
    for (best = g_wayi, i = g_wayi + 1; i < g_wayn && i < g_wayi + 14; i++) {
        if (g_way[i].by >= 0 || g_way[i].jump) break;
        if (Nav_Straight(&g_nav, g_me, g_way[i].p)) best = i;
    }
    dir = atan2f(g_way[best].p[1] - g_me[1], g_way[best].p[0] - g_me[0]);
    if (g_way[g_wayi].jump) {                    /* run at it and jump */
        float e = face(dir);
        int   ground = (mu(g_self, ENTITY_O_FLAGS) & WC_F_GROUNDED) != 0u;
        if (e < 0.12f || !ground) go(dir, 1);
        if (e < 0.12f && ground && g_frame % 5 == 0) tap(K_SPACE);
        if (++g_still > 200) { g_still = 0; say("cannot make this jump");
            if (g_nav.avoidCount < 64) { float *a = g_nav.avoid[g_nav.avoidCount++]; memcpy(a, g_way[g_wayi].p, 3 * sizeof *a); a[3] = 24.0f; } way_drop(); }
        return 0;
    }
    /* something to open or break just ahead? */
    for (i = g_wayi; i < g_wayn && i < g_wayi + 5 && b < 0; i++) {
        b = Nav_Blocked(&g_nav, g_way[i].p, g_nav.radius);
        if (b >= 0 && hypotf(g_way[i].p[0] - g_me[0], g_way[i].p[1] - g_me[1]) < 90.0f) {
            float a = atan2f(g_way[i].p[1] - g_me[1], g_way[i].p[0] - g_me[0]);
            float e = face(a);
            if (is_teleport(b) || opens(b)) {
                /* shut again: trigger fields notice who enters, not who stands in them */
                static int since, last;
                if (g_frame - last > 60) since = g_frame;
                last = g_frame;
                if (g_frame - since > 200) { since = g_frame; g_yield = g_frame + 45; say("steps out and in again"); }
                go(a, 1);
                return 0;
            }
            if (is_door(b)) {
                if (e < 0.6f && g_frame % 20 == 0) tap(K_E);
                if (hypotf(g_way[i].p[0] - g_me[0], g_way[i].p[1] - g_me[1]) > 40.0f || kv(b, "touch")[0] == '1') go(a, 1);
                g_still = 0;
                if (g_since % 300 == 299) { snprintf(msg, sizeof msg, "waiting at door %s", kv(b, "name")); say(msg); }
                return 0;
            }
            if (!g_fight && hostile(b)) {        /* no dodging here, but he is in the way */
                arm_for(Entity_Health(ent(b)), 60.0f, 0);
                if (face(atan2f(mf(b, ENTITY_O_ORIGIN_Y) - g_me[1], mf(b, ENTITY_O_ORIGIN_X) - g_me[0])) < 0.2f) g_want[K_CTRL] = 1;
                g_still = 0;
                return 0;
            }
            if (breakable(b)) {
                if (e < 0.25f) g_want[K_CTRL] = 1;
                go(a, 1);
                if (++g_still % 90 != 89) return 0;
                if (g_nav.avoidCount < 64) {     /* it does not break */
                    float *v = g_nav.avoid[g_nav.avoidCount++];
                    memcpy(v, g_way[i].p, 3 * sizeof *v); v[3] = 24.0f;
                }
                way_drop();
                return 0;
            }
        } else if (b == NAV_WORLD) b = -1;
    }
    face(dir);
    go(dir, 1);
    /* not getting on? */
    if (hypotf(g_me[0] - g_last[0], g_me[1] - g_last[1]) > 16.0f || fabsf(g_me[2] - g_last[2]) > 24.0f) { memcpy(g_last, g_me, sizeof g_last); g_still = 0; g_jumps = 0; }
    else if (++g_still % 40 == 39) {
        snprintf(msg, sizeof msg, "not moving towards point %d of %d, %.0f,%.0f,%.0f (blocked by %d)", best, g_wayn, (double)g_way[best].p[0], (double)g_way[best].p[1], (double)g_way[best].p[2],
                 Nav_Blocked(&g_nav, g_way[best].p, g_nav.radius));
        say(msg);
        if (g_jumps++ < 2) tap(K_SPACE);
        else if (g_nav.avoidCount < 64) {
            float *a = g_nav.avoid[g_nav.avoidCount++];
            memcpy(a, g_way[best].p, 3 * sizeof *a); a[3] = 20.0f;
            way_drop();
        }
        if (g_still > 900) fail("stuck");
    }
    return 0;
}

/* Back at a walk to where the last step led: there may be little room to wait in. */
static void stay(void)
{
    const float *v = g_at > 0 && g_step[g_at - 1].nv > 1 ? g_step[g_at - 1].v : g_me;
    if (hypotf(v[0] - g_me[0], v[1] - g_me[1]) > 4.0f) go(atan2f(v[1] - g_me[1], v[0] - g_me[0]), 0);
}

/* ---- fighting ----------------------------------------------------------- */

static int g_foe = -1, g_foe_hp, g_skip[ENTITY_MAX_SLOTS];
static int g_hp_of[ENTITY_MAX_SLOTS], g_vain[ENTITY_MAX_SLOTS];     /* frames of fire without effect */

static int sees(int s)
{
    float a[3], b[3];
    memcpy(a, g_me, sizeof a); a[2] += 34.0f;
    at(s, b); b[2] += 0.5f * mf(s, ENTITY_O_HEIGHT);
    return Nav_Sight(&g_nav, a, b, s);
}

static int pick_foe(void)
{
    int   i, best = -1;
    float bd = 700.0f;
    for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
        float o[3], d;
        if (!hostile(i) || g_skip[i] > g_frame) continue;
        at(i, o);
        d = hypotf(o[0] - g_me[0], o[1] - g_me[1]);
        if (fabsf(o[2] - g_me[2]) > 160.0f || d >= bd || !sees(i)) continue;
        bd = d; best = i;
    }
    return best;
}

/* The number key that takes weapon `bit` in hand (script WPN_Hotkey). */
static int weapon_key(uint32_t bit)
{
    static const uint32_t b[10] = { 0x1, 0x8, 0x2, 0x4, 0x10, 0x20, 0x40, 0x80, 0x100, 0x200 };
    int i;
    for (i = 0; i < 10; i++) if (b[i] == bit) return K_1 + i;
    return -1;
}

/* Take the weapon that suits a foe of `hp` at distance d: the heavy ones for the strong. */
static void arm_for(int hp, float d, int boss)
{
    static const uint32_t strong[] = { 0x200, 0x100, 0x80, 0x40, 0x20, 0x4, 0x2, 0x10, 0x8, 0x1 };
    static const uint32_t weak[]   = { 0x2, 0x4, 0x100, 0x20, 0x8, 0x10, 0x1 };
    static const uint32_t close[]  = { 0x10, 0x2, 0x4, 0x100, 0x20, 0x1 };   /* a flame does not miss */
    static const uint32_t far[]    = { 0x4, 0x100, 0x20, 0x2, 0x8, 0x10, 0x1 };
    const uint32_t *t = boss || hp > 400 ? strong + (d < 260.0f || hp < 700) :      /* no rockets at close quarters */
                        d > 380.0f ? far : hp < 200 && d < 230.0f ? close : weak;
    int n = boss || hp > 400 ? 9 : t == close ? 6 : 7, i, w, k, guard, held = (int)mu(g_self, 0x144u);
    static int asked;

    if (g_frame - asked < 25) return;
    for (i = 0; i < n; i++) {
        for (w = (int)mu(g_self, 0x140u), guard = 0; w >= 0 && w < ENTITY_MAX_SLOTS && guard < 32; w = (int)mu(w, 0x140u), guard++) {
            if (mu(w, ENTITY_O_TYPEMASK_B) != t[i] || (t[i] != 1u && (int)mu(w, 0x2cu) < 1)) continue;
            if (w == held) return;
            k = weapon_key(t[i]);
            if (k < 0) continue;
            asked = g_frame;
            tap(k);
            return;
        }
    }
}

/* Grenades and molotovs from the bag, at a foe who is neither too near nor too far. */
static int g_grenades;
static void throw_one(float d, float e)
{
    static int last;
    int i = (int)mu(g_self, ENTITY_O_ITEM_CHAIN), n, sel = (int)mu(g_self, ENTITY_O_13C), have = 0;
    if (!g_grenades || d < 170.0f || d > 420.0f || g_frame % 6 != 0 || Entity_Health(ent(g_self)) < 450) return;
    for (n = 0; i >= 0 && i < ENTITY_MAX_SLOTS && n < 32; i = (int)mu(i, ENTITY_O_ITEM_CHAIN), n++)
        if ((strcasestr(name_of(i), "frag") != NULL || strcasecmp(name_of(i), "Molotov") == 0) && (int)mu(i, 0x2cu) > 0) {
            have = 1;
            if (i != sel) continue;
            if (e < 0.1f && g_frame - last > 40) { last = g_frame; tap(K_ITEM); say("throws one"); }
            return;
        }
    if (have) tap(K_NEXTITEM);
}

/* One frame of fighting; 1 = busy with it. */
static int fight(void)
{
    float o[3], d, dir, e, p[3];
    int   f, i;

    if (!g_fight) return 0;
    f = pick_foe();
    if (g_must >= 0 && hostile(g_must) && sees(g_must)) {       /* near enough to hit? */
        at(g_must, o);
        if (hypotf(o[0] - g_me[0], o[1] - g_me[1]) < 700.0f) f = g_must;
        else if (f == g_must) f = -1;
    }
    if (f >= 0 && f != g_must && g_foe >= 0 && f != g_foe && hostile(g_foe) && g_skip[g_foe] <= g_frame && sees(g_foe)) {
        at(g_foe, o); at(f, p);                  /* stay with one until it is out of the way */
        if (hypotf(o[0] - g_me[0], o[1] - g_me[1]) < 1.6f * hypotf(p[0] - g_me[0], p[1] - g_me[1]) + 60.0f) f = g_foe;
    }
    if (f < 0) { g_foe = -1; return 0; }
    if (f != g_foe) {
        char m[120];
        g_foe = f; g_foe_hp = Entity_Health(ent(f));
        at(f, o);
        snprintf(m, sizeof m, "fights %d %s hp=%d at %.0f,%.0f,%.0f", f, name_of(f), g_foe_hp, (double)o[0], (double)o[1], (double)o[2]);
        say(m);
    }
    if (g_verbose && Entity_Health(ent(f)) < g_hp_of[f]) {
        int w = (int)mu(g_self, 0x144u);
        printf("HIT f%d %s %d -> %d with %s ammo=%d from %.0f\n", g_frame, kv(f, "actortype"), g_hp_of[f], (int)Entity_Health(ent(f)),
               w >= 0 && w < ENTITY_MAX_SLOTS ? name_of(w) : "nothing", w >= 0 && w < ENTITY_MAX_SLOTS ? (int)mu(w, 0x2cu) : 0, (double)hypotf(mf(f, ENTITY_O_ORIGIN_X) - g_me[0], mf(f, ENTITY_O_ORIGIN_Y) - g_me[1]));
    }
    if (Entity_Health(ent(f)) != g_hp_of[f]) { g_hp_of[f] = Entity_Health(ent(f)); g_vain[f] = 0; }
    if (++g_vain[f] > 120) { g_skip[f] = g_frame + 240; g_vain[f] = 60; say("gives up on this one"); return 0; }
    at(f, o);
    d = hypotf(o[0] - g_me[0], o[1] - g_me[1]);
    dir = atan2f(o[1] - g_me[1], o[0] - g_me[0]);
    e = face(dir);
    arm_for(Entity_Health(ent(f)), d, f == g_must);
    if (e < 0.12f || (d < 90.0f && e < 0.4f)) g_want[K_CTRL] = 1;
    throw_one(d, e);
    {   /* losing health by the frame: somebody's flame; out of its reach, facing him */
        static int was, till;
        if (g_frame % 15 == 0) { int h = Entity_Health(ent(g_self)); if (was - h > 60) till = g_frame + 45; was = h; }
        if (g_frame < till && d < 420.0f)
            for (i = 0; i < 5; i++) {
                static const float back[5] = { 3.1f, 2.6f, -2.6f, 2.0f, -2.0f };
                float a = dir + back[i];
                p[0] = g_me[0] + 56.0f * cosf(a); p[1] = g_me[1] + 56.0f * sinf(a); p[2] = g_me[2];
                if (Nav_Straight(&g_nav, g_me, p)) { go(a, 1); way_drop(); return 1; }
            }
    }
    i = (int)mu(g_self, 0x144u);                 /* flame and saber do not reach far: go there */
    if (i >= 0 && i < ENTITY_MAX_SLOTS && ((mu(i, ENTITY_O_TYPEMASK_B) == 0x10u && d > 190.0f) || (mu(i, ENTITY_O_TYPEMASK_B) == 1u && d > 60.0f)) &&
        (p[0] = g_me[0] + 48.0f * cosf(dir), p[1] = g_me[1] + 48.0f * sinf(dir), p[2] = g_me[2], Nav_Straight(&g_nav, g_me, p))) { go(dir, 1); way_drop(); return 1; }
    /* keep moving across the line of fire, changing sides; keep off when close */
    for (i = 0; i < 4; i++) {
        static const float off[4] = { 1.4f, -1.4f, 2.4f, -2.4f };
        float a = dir + off[((g_frame / (25 + g_seed % 17)) + g_seed + i) & (d < 160.0f ? 3 : 1)];
        p[0] = g_me[0] + 56.0f * cosf(a); p[1] = g_me[1] + 56.0f * sinf(a); p[2] = g_me[2];
        if (Nav_Straight(&g_nav, g_me, p)) { go(a, 1); break; }
    }
    way_drop();
    return 1;
}

/* One frame of sword fighting with someone big: stay behind him, just inside the saber's reach
 * (45 and both radii, SaberFire 0x1e7be), and slash. */
static void slash(int f)
{
    float o[3], d, in, r, back, off, dir, e;
    at(f, o);
    d = hypotf(o[0] - g_me[0], o[1] - g_me[1]);
    in = atan2f(o[1] - g_me[1], o[0] - g_me[0]);
    r = mf(f, ENTITY_O_RADIUS) + g_nav.radius + 28.0f;
    if ((int)mu(g_self, 0x144u) >= 0 && mu((int)mu(g_self, 0x144u), ENTITY_O_TYPEMASK_B) != 1u && g_frame % 20 == 0) tap(K_1);
    if (d > r + 200.0f || fabsf(o[2] - g_me[2]) > 80.0f) { (void)walk(o, r, 200.0f); return; }
    way_drop();
    back = mf(f, ENTITY_O_YAW) + PI;             /* where he does not look */
    off = ang(back - (in + PI));                 /* how far round him that is from here */
    e = face(in);
    if (e < 0.5f && d < r + 17.0f) g_want[K_CTRL] = 1;
    dir = in + PI + (off > 0.0f ? 0.5f : -0.5f) * PI;            /* round him */
    if (fabsf(off) < 0.25f) dir = d > r ? in : in + PI;
    else if (d > r + 12.0f) dir = in + (off > 0.0f ? -0.6f : 0.6f);
    else if (d < r - 8.0f) dir = in + PI + (off > 0.0f ? 0.9f : -0.9f);
    if (fabsf(off) >= 0.25f || fabsf(d - r) > 6.0f) go(dir, 1);
}

/* ---- picking things up ------------------------------------------------- */

#define T_ITEMS 0x60080000u                      /* items, weapons, data disks */
static int g_loot = -1, g_loot_since, g_left[ENTITY_MAX_SLOTS], g_range = 200;

/* One frame of fetching something lying about; 1 = busy with it. */
static int loot(void)
{
    static float want[3];
    int   i, heal;
    float best = (float)g_range, o[3], d;

    if (g_loot >= 0) {
        if (!Entity_IsLive(g_nav.pool, g_loot) || (mu(g_loot, ENTITY_O_FLAGS) & ENTITY_FLAG_GRID_LINKED) == 0u) { say("has it"); g_loot = -1; way_drop(); }
        else if (g_frame - g_loot_since > (Entity_Health(ent(g_self)) < 450 ? 400 : 150)) { say("leaves it"); g_left[g_loot] = 1; g_loot = -1; way_drop(); }
    }
    if (g_loot < 0 && g_frame % 5 == 0) {
        for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
            if (!Entity_IsLive(g_nav.pool, i) || (mu(i, ENTITY_O_TYPEMASK_A) & T_ITEMS) == 0u || g_left[i] ||
                (mu(i, ENTITY_O_FLAGS) & ENTITY_FLAG_GRID_LINKED) == 0u) continue;
            at(i, o);
            d = hypotf(o[0] - g_me[0], o[1] - g_me[1]);
            heal = Entity_Health(ent(g_self)) < 450 && strcasestr(name_of(i), "med") != NULL;
            if (heal) d *= 0.25f;                /* worth a detour when hurt */
            if (d >= best || fabsf(o[2] - g_me[2]) > 60.0f) continue;
            {
                static NavPoint way[NAV_MAX_PATH];
                int n = Nav_Path(&g_nav, g_me, o, 36.0f, 40.0f, way, NAV_MAX_PATH);
                if (n == 0 || n > (heal ? 90 : 40)) { g_left[i] = 1; continue; }
            }
            best = d; g_loot = i;
        }
        if (g_loot >= 0) {
            char m[100];
            g_loot_since = g_frame;
            snprintf(m, sizeof m, "fetches %d %s", g_loot, name_of(g_loot));
            say(m);
            way_drop();
        }
    }
    if (g_loot < 0) return 0;
    at(g_loot, want);
    if (walk(want, g_frame - g_loot_since < 60 ? 40.0f : 20.0f, 40.0f)) { say("is there"); g_left[g_loot] = 1; g_loot = -1; }
    return 1;
}

static int busy(void) { return fight() || (g_range > 0 && loot()); }

/* ---- the plan ----------------------------------------------------------- */

static void say(const char *what);
static void next(void) { g_at++; g_since = 0; g_still = 0; way_drop(); }

static int plan_load(const char *path)
{
    FILE *f = fopen(path, "r");
    char  b[256];
    int   line = 0;
    if (f == NULL) return 0;
    while (fgets(b, sizeof b, f) != NULL && g_steps < 1024) {
        Step *s = &g_step[g_steps];
        char *t = strchr(b, '#'), *q;
        line++;
        if (t) *t = '\0';
        t = strtok(b, " \t\r\n");
        if (t == NULL) continue;
        memset(s, 0, sizeof *s);
        s->line = line;
        snprintf(s->op, sizeof s->op, "%s", t);
        while ((t = strtok(NULL, " \t\r\n")) != NULL) {
            float v = strtof(t, &q);
            if (*q == '\0' && s->nv < 6) s->v[s->nv++] = v;
            else if (s->s[0] == '\0') snprintf(s->s, sizeof s->s, "%s", t);
        }
        g_steps++;
    }
    fclose(f);
    return 1;
}

/* Every stretch the player stands on a moving brush: how steadily (his height over it), how
 * often he lost the ground, what it cost him. */
static void ride_log(void)
{
    static int   on = -1, from, hp, lost, miss, moved;
    static float lo, hi, z0, last;
    int          r = (int)mu(g_self, WC_O_RIDING);
    float        gap;

    if (r >= 0 && r < ENTITY_MAX_SLOTS && Entity_IsLive(g_nav.pool, r) && r != on) {
        if (on >= 0 && moved) printf("RIDE f%d-%d slot %d gap %.2f..%.2f z %.0f->%.0f hp %d->%d lost %d\n", from, g_frame, on, (double)lo, (double)hi, (double)z0, (double)g_me[2], hp, Entity_Health(ent(g_self)), lost);
        on = r; from = g_frame; hp = Entity_Health(ent(g_self)); lost = miss = moved = 0; lo = 1e9f; hi = -1e9f; z0 = g_me[2]; last = mf(r, ENTITY_O_ORIGIN_Z);
    }
    if (on < 0) return;
    if (r != on) {
        lost++;
        if (g_verbose > 1 && Entity_IsLive(g_nav.pool, on)) printf("OFF f%d z %.2f gap %.2f vz %.1f\n", g_frame, (double)g_me[2], (double)(g_me[2] - mf(on, ENTITY_O_ORIGIN_Z)), (double)mf(g_self, ENTITY_O_VELOCITY_Z));
        if (++miss < 15 && Entity_IsLive(g_nav.pool, on)) return;
        if (moved) printf("RIDE f%d-%d %s slot %d gap %.2f..%.2f z %.0f->%.0f hp %d->%d lost %d\n", from, g_frame - miss, Entity_IsLive(g_nav.pool, on) ? name_of(on) : "gone", on, (double)lo, (double)hi, (double)z0, (double)g_me[2], hp, Entity_Health(ent(g_self)), lost - miss);
        on = -1; return;
    }
    miss = 0;
    gap = g_me[2] - mf(on, ENTITY_O_ORIGIN_Z);
    if (fabsf(mf(on, ENTITY_O_ORIGIN_Z) - last) > 0.01f) {
        moved = 1;
        if (gap < lo) lo = gap;
        if (gap > hi) hi = gap;
        if (g_verbose > 1) printf("ON f%d z %.2f gap %.2f vz %.1f\n", g_frame, (double)g_me[2], (double)gap, (double)mf(g_self, ENTITY_O_VELOCITY_Z));
    }
    last = mf(on, ENTITY_O_ORIGIN_Z);
}

/* Every brush that moved in this frame against everybody solid near it: who is inside it, and
 * how deep. Only brushes that stand square, whose box is their shape. */
static void brush_log(void)
{
    static float was[ENTITY_MAX_SLOTS][3];
    static int   since[ENTITY_MAX_SLOTS], deep[ENTITY_MAX_SLOTS];
    const Map   *map = Engine_Map();
    int          b, a, k;

    for (b = 0; b < ENTITY_MAX_SLOTS; b++) {
        float o[3], turn, moved = 0.0f;
        int   pi, before = since[b];
        if (!Entity_IsLive(g_nav.pool, b) || !(mu(b, ENTITY_O_FLAGS) & ENTITY_FLAG_POLYOBJ)) { since[b] = 0; continue; }
        at(b, o);
        for (k = 0; k < 3; k++) moved += fabsf(o[k] - was[b][k]);
        memcpy(was[b], o, sizeof o);
        pi = (int)mu(b, ENTITY_O_UNION_08);
        turn = fabsf(sinf(2.0f * mf(b, ENTITY_O_YAW))) + fabsf(mf(b, ENTITY_O_PITCH)) + fabsf(mf(b, ENTITY_O_ROLL));
        if (moved < 0.01f || moved > 200.0f || turn > 0.01f || pi < 0 || (uint32_t)pi >= map->polyobjCount) { since[b] = 0; continue; }
        since[b] = before + 1;
        if (before == 0) { deep[b] = 0; if (g_verbose > 1) printf("MOVES f%d %d %s/%s %s\n", g_frame, b, name_of(b), kv(b, "name"), kv(b, "actortype")); }
        for (a = 0; a < ENTITY_MAX_SLOTS; a++) {
            const float *lo = &map->polyobjMins[pi * 3], *hi = &map->polyobjMaxs[pi * 3];
            float p[3], in[3], r, d;
            if (!Entity_IsLive(g_nav.pool, a) || (mu(a, ENTITY_O_FLAGS) & ENTITY_FLAG_POLYOBJ) || !solid(a) || Entity_Health(ent(a)) <= 0) continue;
            if (a != g_self && (mu(a, ENTITY_O_TYPEMASK_A) & (T_MONSTER | 0x07000000u)) == 0u) continue;
            at(a, p); r = 0.7f * mf(a, ENTITY_O_RADIUS);
            in[0] = fminf(p[0] + r - lo[0], hi[0] - p[0] + r);
            in[1] = fminf(p[1] + r - lo[1], hi[1] - p[1] + r);
            in[2] = fminf(p[2] + mf(a, ENTITY_O_HEIGHT) - lo[2], hi[2] - p[2]);
            d = fminf(in[0], fminf(in[1], in[2]));
            if (d > 6.0f && (int)d > deep[b]) {         /* in the box; and in the brush, which may stand slanted? */
                float gap = Nav_BrushGap(&g_nav, pi, p, mf(a, ENTITY_O_HEIGHT));
                d = fminf(d, r - gap);
            }
            if (d > 6.0f && (int)d > deep[b]) {
                deep[b] = (int)d + 8;
                printf("INSIDE f%d %s/%s %s has %s%d %s %.0f deep (%.0f %.0f %.0f) at %.0f,%.0f,%.0f hp %d\n", g_frame, name_of(b), kv(b, "name"), kv(b, "actortype"),
                       a == g_self ? "the player " : "", a, kv(a, "actortype"), (double)d, (double)in[0], (double)in[1], (double)in[2], (double)p[0], (double)p[1], (double)p[2], Entity_Health(ent(a)));
            }
        }
    }
}

static void play(void)
{
    Step *s = &g_step[g_at];
    float to[3] = { s->v[0], s->v[1], s->v[2] };

    if (strcmp(s->op, "goto") != 0 && strcmp(s->op, "kill") != 0) g_must = -1;
    if (strcmp(s->op, "saber") == 0) {           /* saber NAME: kill him hand to hand */
        static int who, hp;
        if (g_since == 1) { who = find(s->s); hp = 0; }
        if (who < 0) { fail("no such actor"); return; }
        if (!Entity_IsLive(g_nav.pool, who) || Entity_Health(ent(who)) <= 0) { say("killed him"); next(); return; }
        if (g_verbose && Entity_Health(ent(who)) != hp) printf("HIT f%d %s %d -> %d saber\n", g_frame, s->s, hp, Entity_Health(ent(who)));
        hp = Entity_Health(ent(who));
        slash(who);
    } else if (strcmp(s->op, "kill") == 0) {     /* find it, kill it, walk over what it leaves */
        static float last[3];
        if (g_since == 1) {
            g_must = find(s->s);
            if (g_must < 0) {                    /* the map had him: then even his body is gone */
                uint32_t k;
                for (k = 0; k < g_nav.map->kvCount && strcasecmp(g_nav.map->kvpairs[k].value, s->s) != 0; k++) { }
                if (k == g_nav.map->kvCount) { fail("no such actor"); return; }
                say("dead and gone"); next(); return;
            }
            if (!hostile(g_must)) { say("dead already"); g_must = -1; next(); return; }
        }
        if (g_must >= 0 && hostile(g_must)) {
            at(g_must, last);
            if (!fight()) (void)walk(last, 40.0f, 500.0f);  /* he may hover */
        } else {
            if (g_must >= 0) { say("killed it"); g_must = -1; g_since = 2; }
            if (busy()) return;
            if (g_since > 150 || walk(last, 14.0f, 500.0f)) next();
        }
    } else if (strcmp(s->op, "enter") == 0) {    /* a teleporter: walk into it until it takes us */
        if (s->s[0] != '\0') {                   /* enter NAME G [N]: NAME01, NAME02, ... as the script's global G says; with N the next of these N */
            char n[80];
            int  e, k = Engine_World()->vm.globals[(int)s->v[0] & 255].v.i;
            if (s->nv > 1) k = k % (int)s->v[1] + 1;
            snprintf(n, sizeof n, "%s%02d", s->s, k);
            if ((e = find(n)) < 0) { fail("no such teleporter"); return; }
            at(e, to);
        }
        if (busy()) return;
        if (g_still % 45 < 30 && hypotf(to[0] - g_me[0], to[1] - g_me[1]) > (g_still > 0 ? 130.0f : 55.0f) && !walk(to, 45.0f, 40.0f)) return;
        {                                        /* push for a second, else a run-up from another side */
            float a = atan2f(to[1] - g_me[1], to[0] - g_me[0]);
            int   turn = g_still / 45, beat = g_still % 45;
            face(a);
            go(beat < 30 ? a + ((turn % 3) - 1) * (turn > 0 ? 0.6f : 0.0f) : a + PI, 1);
        }
        if (++g_still > 450) fail("the teleporter does not take us");
    } else if (strcmp(s->op, "hurry") == 0) {    /* goto without stopping to fight */
        if (walk(to, s->nv > 3 ? s->v[3] : 24.0f, 40.0f)) { say("arrived"); next(); }
    } else if (strcmp(s->op, "goto") == 0) {
        if (busy()) return;
        if (walk(to, s->nv > 3 ? s->v[3] : 24.0f, 40.0f)) { say("arrived"); next(); }
    } else if (strcmp(s->op, "use") == 0) {      /* stand near the point, face it, press use */
        float r = s->nv > 3 ? s->v[3] : 70.0f;
        if (busy()) return;
        if (g_since < 100000 && !walk(to, r, 80.0f)) return;
        if (face(atan2f(to[1] - g_me[1], to[0] - g_me[0])) < 0.2f) { tap(K_E); say("presses use"); next(); }
    } else if (strcmp(s->op, "press") == 0) {    /* the same without walking */
        if (face(atan2f(to[1] - g_me[1], to[0] - g_me[0])) < 0.2f && g_since > 8) { tap(K_E); say("presses use"); next(); }
    } else if (strcmp(s->op, "ride") == 0) {     /* until the named actor is at height v[0] */
        int e = find(s->s);
        float o[3];
        if (e < 0) { fail("no such actor"); return; }
        at(e, o);
        if (fabsf(o[2] - s->v[0]) < 1.0f && g_since > 5) { say("rode"); next(); }
        else if (g_since > 600) fail("the ride did not happen");
    } else if (strcmp(s->op, "wait") == 0) {
        if (s->v[1] == 0.0f && busy()) { return; }    /* wait N 1: without fighting */
        if (g_since >= (int)s->v[0]) next();
    } else if (strcmp(s->op, "shoot") == 0) {    /* shoot NAME N X Y: fire at a thing from here */
        int e = find(s->s);
        if (e < 0 || g_since > (int)s->v[0]) { say(e < 0 ? "it is gone" : "stops firing"); next(); return; }
        at(e, to);
        if (s->nv > 2) { to[0] = s->v[1]; to[1] = s->v[2]; }
        if (face(atan2f(to[1] - g_me[1], to[0] - g_me[0])) < 0.08f) g_want[K_CTRL] = 1;
    } else if (strcmp(s->op, "bounce") == 0) {   /* bounce X Y TX TY Z: on a trampoline at X Y until he is over the floor at height Z, then across to TX TY; back to the trampoline if he comes down short */
        float dx = s->v[0] - g_me[0], dy = s->v[1] - g_me[1], d2 = hypotf(dx, dy);
        int   stands = (mu(g_self, ENTITY_O_FLAGS) & WC_F_GROUNDED) != 0u;
        float tx = s->v[2] - g_me[0], ty = s->v[3] - g_me[1];
        int   up = stands && fabsf(g_me[2] - s->v[4]) < 24.0f;                          /* on that floor */
        if (up && hypotf(tx, ty) < 24.0f) { say("is up"); next(); return; }
        if (g_since > 1200) { fail("does not get up there"); return; }
        if (up || (!stands && g_me[2] > s->v[4] + (mf(g_self, ENTITY_O_VELOCITY_Z) > 0.0f ? 2.0f : -24.0f))) { go(atan2f(ty, tx), hypotf(tx, ty) > 60.0f); return; }
        if (d2 > 8.0f) go(atan2f(dy, dx), d2 > 60.0f);
        if (stands && g_me[2] > 0.0f && d2 < 24.0f && g_frame % 5 == 0) tap(K_SPACE);
    } else if (strcmp(s->op, "hold") == 0) {     /* hold KEY N: the key by itself, N frames */
        int k;
        for (k = 0; k < K_N && strcmp(g_keys[k].name, s->s) != 0; k++) { }
        if (k == K_N) { fail("no such key"); return; }
        g_want[k] = g_since <= (int)s->v[0];
        if (g_since > (int)s->v[0] + 1) next();
    } else if (strcmp(s->op, "sweep") == 0) {    /* sweep left|right N: turn a machine while firing it */
        g_want[K_CTRL] = 1;
        g_want[strcmp(s->s, "left") == 0 ? K_LEFT : K_RIGHT] = g_since <= 2;
        if (g_since > (int)s->v[0]) { g_want[K_CTRL] = 0; next(); }
    } else if (strcmp(s->op, "glide") == 0) {
        /* glide X Y [TX TY [Z]]: jump off the edge ahead towards X Y and use the selected item
         * (the Float Disk, which sinks at 210) at the top of the jump, or with Z as late as
         * still brings one to X Y at that height. Runs forward and sideways at once: a jump
         * caps the forward speed only. In the air he turns to TX TY. */
        static int phase, since;
        float dir = atan2f(s->v[1] - g_me[1], s->v[0] - g_me[0]), way = g_yaw + PI / 4.0f, z;
        float dist = hypotf(s->v[0] - g_me[0], s->v[1] - g_me[1]), off = dist * sinf(ang(dir - way));
        float v = hypotf(mf(g_self, ENTITY_O_VELOCITY_X), mf(g_self, ENTITY_O_VELOCITY_Y));
        int   ground = (mu(g_self, ENTITY_O_FLAGS) & WC_F_GROUNDED) != 0u;
        if (g_since == 1) phase = since = 0;
        since++;
        if (phase == 0) {                        /* a key turns five degrees at a time: ... */
            if (face(ang(dir - PI / 4.0f)) <= TURN * 0.5f && v < 2.0f) { phase = 1; since = 0; }
        } else if (phase == 1) {                 /* ... step sideways until the line is right */
            if (off > 5.0f) g_want[K_S] = g_want[K_A] = 1;
            else if (off < -5.0f) g_want[K_W] = g_want[K_D] = 1;
            else if (v < 2.0f) { phase = 2; since = 0; }
        } else if (phase == 2) {
            g_want[K_W] = g_want[K_A] = g_want[K_SHIFT] = 1;
            for (dist = 30.0f; dist < 80.0f; dist += 15.0f)
                if (Nav_Floor(&g_nav, g_me[0] + dist * cosf(way), g_me[1] + dist * sinf(way), g_me[2], 24.0f, 60.0f, &z, NULL)) break;
            if (mf(g_self, ENTITY_O_VELOCITY_Z) > 200.0f) { say("jumps"); phase = 3; since = 0; }
            else if (dist >= 80.0f && ground && g_frame % 3 == 0) tap(K_SPACE);
        } else if (phase == 3) {
            g_want[K_W] = g_want[K_A] = g_want[K_SHIFT] = 1;
            if (ground && since > 8) { fail("fell short"); return; }
            if (!ground && (s->nv > 4 ? mf(g_self, ENTITY_O_VELOCITY_Z) < 0.0f && (g_me[2] - s->v[4]) * v <= 210.0f * dist : mf(g_self, ENTITY_O_VELOCITY_Z) < 90.0f)) { tap(K_ITEM); say("uses the item in the air"); phase = 4; since = 0; }
        } else {
            if (s->nv > 3) (void)face(atan2f(s->v[3] - g_me[1], s->v[2] - g_me[0]));
            if (ground && since > 5) { say("landed"); next(); return; }
        }
        if (g_since > 500) fail("no flight");
    } else if (strcmp(s->op, "item") == 0 || strcmp(s->op, "select") == 0) {
        /* item NAME: select it in the inventory, then use it; select NAME: only select it */
        int sel = (int)mu(g_self, ENTITY_O_13C);
        if (g_since > 240) { fail("does not carry this"); return; }
        if (g_since % 8 != 1) return;
        if (sel >= 0 && sel < ENTITY_MAX_SLOTS && strcasestr(name_of(sel), s->s) != NULL) { if (s->op[0] == 'i') { tap(K_ITEM); say("uses the item"); } next(); }
        else tap(K_NEXTITEM);
    } else if (strcmp(s->op, "fetch") == 0) {    /* fetch NAME: do not go on without it */
        int   i, n, e = -1;
        float o[3], d2, near2 = 1e9f;
        for (i = (int)mu(g_self, ENTITY_O_ITEM_CHAIN), n = 0; i >= 0 && i < ENTITY_MAX_SLOTS && n < 32; i = (int)mu(i, ENTITY_O_ITEM_CHAIN), n++)
            if (strcasestr(name_of(i), s->s) != NULL) { say("carries it"); next(); return; }
        for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
            if (!Entity_IsLive(g_nav.pool, i) || strcasestr(name_of(i), s->s) == NULL || (mu(i, ENTITY_O_TYPEMASK_A) & 0x60000000u) == 0u) continue;
            at(i, o); d2 = hypotf(o[0] - g_me[0], o[1] - g_me[1]) + fabsf(o[2] - g_me[2]);
            if (d2 < near2) { near2 = d2; e = i; }
        }
        if (g_since > 900 || (e < 0 && g_since > 60)) { fail("cannot get this"); return; }
        if (e >= 0 && !(near2 > 90.0f && busy())) {
            float r = g_still > 40 || (g_since > 60 && g_wayn == 0) ? 28.0f : 6.0f;     /* close to a wall no way leads up to it */
            at(e, o);
            if (walk(o, r, 60.0f) && r > 6.0f) go(atan2f(o[1] - g_me[1], o[0] - g_me[0]), 0);     /* the rest straight at it, until he has it */
        }
    } else if (strcmp(s->op, "weapon") == 0) {
        int k = K_1 + (int)s->v[0] - 1;
        if (g_since == 1) tap(k);
        if (g_since > 12) next();
    } else if (strcmp(s->op, "crouch") == 0) {   /* crouch 1, crouch 0: and stay so */
        if (g_since == 1) tap(s->v[0] != 0.0f ? K_CROUCH : K_STAND);
        g_nav.low = s->v[0] != 0.0f;
        if (g_since > 15) { snprintf(g_note, sizeof g_note, "is %.0f high", (double)mf(g_self, ENTITY_O_HEIGHT)); say(g_note); next(); }
    } else if (strcmp(s->op, "gap") == 0) {      /* gap NAME X V: until the crusher that rests at X goes back there, slower than V */
        static float last, out;
        int   e = find(s->s);
        float o[3], d;
        if (e < 0) { fail("no such brush"); return; }
        stay();
        at(e, o); d = fabsf(o[0] - s->v[0]);
        if (g_since == 1) out = 0.0f;
        if (d > out) out = d;
        if (g_since > 1 && out > 100.0f && d < last - 0.5f) {
            if ((last - d) * 30.0f < s->v[1]) { say("it opens"); next(); }
            else out = 0.0f;
        }
        last = d;
    } else if (strcmp(s->op, "straight") == 0 || strcmp(s->op, "leap") == 0) {
        /* straight X Y [R]: no path, no obstacles, just there; leap X Y [R [1|2]]: the same,
         * jumping, with 1 at a walk (a running jump goes 150 far), with 2 also until he lands */
        float r = s->nv > 2 ? s->v[2] : 8.0f, d2 = hypotf(s->v[0] - g_me[0], s->v[1] - g_me[1]);
        if (d2 < r && (s->nv < 4 || s->v[3] < 2.0f || (mu(g_self, ENTITY_O_FLAGS) & WC_F_GROUNDED) != 0u)) { say("arrived"); next(); return; }
        go(atan2f(s->v[1] - g_me[1], s->v[0] - g_me[0]), d2 > 40.0f && !(s->nv > 3 && s->v[3] != 0.0f));
        if (s->op[0] == 'l' && (mu(g_self, ENTITY_O_FLAGS) & WC_F_GROUNDED) && g_frame % 5 == 0) tap(K_SPACE);
        if (g_since > 300) fail("cannot get straight there");
    } else if (strcmp(s->op, "face") == 0) {     /* face X Y: stand still, turned that way */
        if (face(atan2f(s->v[1] - g_me[1], s->v[0] - g_me[0])) <= TURN * 0.5f &&
            hypotf(mf(g_self, ENTITY_O_VELOCITY_X), mf(g_self, ENTITY_O_VELOCITY_Y)) < 2.0f) next();
        if (g_since > 120) fail("cannot stand still");
    } else if (strcmp(s->op, "mount") == 0) {    /* mount NAME: that vehicle, wherever it stands: a use step at its place */
        int e = find(s->s);
        if (e < 0) { fail("no such vehicle"); return; }
        at(e, s->v); s->v[3] = 90.0f; s->nv = 4; strcpy(s->op, "use");
    } else if (strcmp(s->op, "drive") == 0) {
        /* drive X Y Z [R [V]]: steer the vehicle one sits in, up to speed V (of 120). It turns with
         * the arrow keys, W and S change its speed, and it rolls on with neither (CartAccel). */
        static Nav      car;
        static NavPoint way[NAV_MAX_PATH];
        static int      n, i, age, still, back;
        static float    was[3];
        int             c = (int)mu(g_self, 0x4cu), k, best;
        float           o[3], d, e, v, max = s->nv > 4 ? s->v[4] : 60.0f, r = s->nv > 3 ? s->v[3] : 40.0f;
        if (g_since == 1) { n = still = back = 0; age = 1000; }
        if (c < 0 || c >= ENTITY_MAX_SLOTS) { fail("sits in no vehicle"); return; }
        at(c, o); v = mf(c, 0x104u);
        d = hypotf(s->v[0] - o[0], s->v[1] - o[1]);
        if (d < r) {
            if (fabsf(v) < 1.0f) { say("arrived"); next(); }
            else g_want[v > 0.0f ? K_S : K_W] = 1;
            return;
        }
        if (++age > 40) {
            car = g_nav; car.self = c; car.radius = mf(c, ENTITY_O_RADIUS); car.height = mf(c, ENTITY_O_HEIGHT); car.step = mf(c, WC_O_STEP); car.drop = 0.0f; car.square = 1;
            n = Nav_Path(&car, o, s->v, r > 12.0f ? r - 4.0f : r, 60.0f, way, NAV_MAX_PATH); i = 0; age = 0;
            if (n == 0 && g_since % 41 == 1) { char m[120]; snprintf(m, sizeof m, "no way for the vehicle, closest %.0f,%.0f,%.0f", (double)g_nearest[0], (double)g_nearest[1], (double)g_nearest[2]); say(m); }
        }
        if (n == 0) { if (v > 0.0f) g_want[K_S] = 1; else if (v < 0.0f) g_want[K_W] = 1; if (g_since > 600) fail("no way for the vehicle"); return; }
        car.radius -= 2.0f;              /* Nav_Straight adds that much; corridors are narrow */
        for (best = i, k = i; k < n && k < i + 16; k++) if (Nav_Straight(&car, o, way[k].p)) best = k;
        car.radius += 2.0f;
        for (i = best; i < n - 1 && hypotf(way[i].p[0] - o[0], way[i].p[1] - o[1]) < 20.0f; i++) ;
        e = ang(atan2f(way[i].p[1] - o[1], way[i].p[0] - o[0]) - mf(c, ENTITY_O_YAW));
        if (hypotf(o[0] - was[0], o[1] - was[1]) > 1.0f || fabsf(e) > 0.35f) still = 0; else still++;
        memcpy(was, o, sizeof was);
        if (g_verbose > 1 && g_since % 10 == 0) printf("DRIVE f%d at %.0f,%.0f v %.0f to %.0f,%.0f (%d of %d) off by %.2f, blocked by %d\n", g_frame, (double)o[0], (double)o[1], (double)v, (double)way[i].p[0], (double)way[i].p[1], i, n, (double)e, Nav_Blocked(&car, o, car.radius));
        if (still > 45) { back = 50; still = 0; }
        if (back > 0) { back--; g_want[K_S] = 1; g_want[e > 0.0f ? K_RIGHT : K_LEFT] = 1; return; }
        if (e > TURN * 0.4f) g_want[K_LEFT] = 1; else if (e < -TURN * 0.4f) g_want[K_RIGHT] = 1;
        if (fabsf(e) > 0.35f) {              /* it turns on the spot */
            if (v > 4.0f) g_want[K_S] = 1; else if (v < -4.0f) g_want[K_W] = 1;
            return;
        }
        if (fabsf(e) > 0.2f) max = 20.0f; else if (d < 200.0f && max > 40.0f) max = 40.0f;
        if (v < max - 8.0f) g_want[K_W] = 1; else if (v > max + 12.0f) g_want[K_S] = 1;
        if (g_since > 5000) fail("the drive takes too long");
    } else if (strcmp(s->op, "swing") == 0) {    /* swing NAME: until the hammer leaves its rest */
        static float last;
        int   e = find(s->s);
        float t;
        if (e < 0) { fail("no such brush"); return; }
        stay();
        t = fabsf(mf(e, ENTITY_O_YAW)) + fabsf(mf(e, ENTITY_O_PITCH)) + fabsf(mf(e, ENTITY_O_ROLL));
        if (g_since > 1 && t > last + 0.01f && t < 0.5f) { say("it swings"); next(); }
        last = t;
    } else if (strcmp(s->op, "fight") == 0) { g_fight = (int)s->v[0]; next(); }
    else if (strcmp(s->op, "opens") == 0) {
        if (g_openn < 16) snprintf(g_opens[g_openn++], sizeof g_opens[0], "%s", s->s);
        next();
    } else if (strcmp(s->op, "drop") == 0) { g_nav.drop = s->v[0]; next(); }
    else if (strcmp(s->op, "loot") == 0) { g_range = (int)s->v[0]; next(); }   /* how far to go for items */
    else if (strcmp(s->op, "grenades") == 0) { g_grenades = s->v[0] != 0.0f; next(); }
    else if (strcmp(s->op, "avoid") == 0) {
        if (g_nav.avoidCount < 64) memcpy(g_nav.avoid[g_nav.avoidCount++], s->v, sizeof g_nav.avoid[0]);
        next();
    } else if (strcmp(s->op, "shot") == 0) {
        fprintf(g_rec, "%d shot %s\n", g_frame, s->s);
        next();
    } else if (strcmp(s->op, "probe") == 0) {    /* is there a way, and through what */
        static NavPoint way[NAV_MAX_PATH];
        int n = Nav_Path(&g_nav, g_probe_from[3] != 0.0f ? g_probe_from : g_me, to, s->nv > 3 ? s->v[3] : 40.0f, 60.0f, way, NAV_MAX_PATH), i, last = -1;
        printf("PROBE %.0f,%.0f,%.0f: %d points", (double)to[0], (double)to[1], (double)to[2], n);
        if (n == 0) printf(", closest %.0f,%.0f,%.0f", (double)g_nearest[0], (double)g_nearest[1], (double)g_nearest[2]);
        for (i = 0; i < n; i++) {
            if (way[i].jump) printf(" jump@%.0f,%.0f,%.0f", (double)way[i].p[0], (double)way[i].p[1], (double)way[i].p[2]);
            if (way[i].by >= 0 && way[i].by != last) printf(" %s/%s(%s)@%.0f,%.0f,%.0f", name_of(way[i].by), kv(way[i].by, "name"), kv(way[i].by, "actortype"), (double)way[i].p[0], (double)way[i].p[1], (double)way[i].p[2]);
            last = way[i].by;
        }
        printf("\n");
        next();
    } else if (strcmp(s->op, "from") == 0) {     /* from X Y Z: where the next probes start; from: here again */
        memcpy(g_probe_from, to, 3 * sizeof *to); g_probe_from[3] = s->nv > 2 ? 1.0f : 0.0f;
        next();
    } else if (strcmp(s->op, "near") == 0) {     /* what is around */
        int i; float o[3];
        for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
            if (!Entity_IsLive(g_nav.pool, i)) continue;
            at(i, o);
            if (s->s[0] != '\0' ? strcasestr(name_of(i), s->s) != NULL : hypotf(o[0] - g_me[0], o[1] - g_me[1]) < s->v[0])
                printf("NEAR %d %s/%s %s pos=%.0f,%.0f,%.0f hp=%d a=%08x b=%08x f=%08x f1=%08x r=%.0f h=%.0f ang=%.2f,%.2f,%.2f carry=%.1f,%.1f,%.1f\n", i, name_of(i), kv(i, "name"), kv(i, "actortype"),
                       (double)o[0], (double)o[1], (double)o[2], (int)Entity_Health(ent(i)), mu(i, ENTITY_O_TYPEMASK_A), mu(i, ENTITY_O_TYPEMASK_B),
                       mu(i, ENTITY_O_FLAGS), mu(i, ENTITY_O_PCSAV_FLAG), (double)mf(i, ENTITY_O_RADIUS), (double)mf(i, ENTITY_O_HEIGHT),
                       (double)mf(i, ENTITY_O_YAW), (double)mf(i, ENTITY_O_PITCH), (double)mf(i, ENTITY_O_ROLL), (double)mf(i, WC_O_CARRY), (double)mf(i, WC_O_CARRY + 4), (double)mf(i, WC_O_CARRY + 8));
        }
        next();
    } else if (strcmp(s->op, "carries") == 0) {
        static const unsigned head[3] = { 0x138u, 0x140u, 0x148u };
        int c, i, n;
        for (c = 0; c < 3; c++)
            for (i = (int)mu(g_self, head[c]), n = 0; i >= 0 && i < ENTITY_MAX_SLOTS && n < 30; i = (int)mu(i, head[c]), n++)
                printf("CARRY %d slot %d %s hp=%d b=%08x ammo=%d%s\n", c, i, name_of(i), (int)Entity_Health(ent(i)), mu(i, ENTITY_O_TYPEMASK_B),
                       (int)mu(i, 0x2cu), i == (int)mu(g_self, 0x144u) ? " IN HAND" : "");
        next();
    } else if (strcmp(s->op, "global") == 0) {   /* global N: that global of the scripts */
        int n = s->v[0] >= 0.0f && s->v[0] < (float)PC_GLOBALS_MAX ? (int)s->v[0] : -1;
        const PcodeValue *g;
        if (n < 0) { fail("no such global"); return; }
        g = &Engine_World()->vm.globals[n];
        if (g->tag == PCV_FLOAT) printf("GLOBAL %d = %g\n", n, (double)g->v.f);
        else if (g->tag == PCV_STRING) printf("GLOBAL %d = \"%s\"\n", n, g->v.s != NULL ? g->v.s : "");
        else printf("GLOBAL %d = %d (tag %d)\n", n, g->v.i, g->tag);
        next();
    } else if (strcmp(s->op, "members") == 0) {  /* members NAME: the actor, word by word */
        int e = find(s->s), k;
        for (k = 0; e >= 0 && k < ENTITY_MEMBER_COUNT; k++)
            printf("%s%02x:%08x/%g%s", k % 6 == 0 ? "MEMB " : " ", k, mu(e, (unsigned)k * 4u), (double)mf(e, (unsigned)k * 4u), k % 6 == 5 || k == ENTITY_MEMBER_COUNT - 1 ? "\n" : "");
        next();
    } else if (strcmp(s->op, "touching") == 0) {      /* touching X Y Z [R [STEP HEIGHT]] */
        Nav n = g_nav;
        if (s->nv > 5) { n.step = s->v[4]; n.height = s->v[5]; }
        Nav_Touching(&n, to, s->nv > 3 ? s->v[3] : g_nav.radius); next();
    } else if (strcmp(s->op, "column") == 0) { Nav_Column(&g_nav, to[0], to[1]); next(); }
    else if (strcmp(s->op, "map") == 0) { picture(to, s->nv > 3 ? s->v[3] : 1.0f); next(); }
    else fail("unknown step");
}

/* Says what was around whenever the player loses health. */
static void watch_health(void)
{
    static int was;
    int hp = Entity_Health(ent(g_self)), i;
    if (g_verbose && hp < was) {
        printf("HURT f%d %d -> %d at %.0f,%.0f,%.0f by %d:", g_frame, was, hp, (double)g_me[0], (double)g_me[1], (double)g_me[2], (int)mu(g_self, 0x24u));
        for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
            float o[3];
            if (!Entity_IsLive(g_nav.pool, i) || i == g_self) continue;
            at(i, o);
            if (hypotf(o[0] - g_me[0], o[1] - g_me[1]) > 140.0f || fabsf(o[2] - g_me[2]) > 120.0f || strcmp(name_of(i), "gib") == 0 || strcmp(name_of(i), "chunk") == 0) continue;
            printf(" [%d %s %s hp%d d%.0f]", i, name_of(i), kv(i, "actortype"), (int)Entity_Health(ent(i)), (double)hypotf(o[0] - g_me[0], o[1] - g_me[1]));
        }
        printf("\n");
    }
    was = hp;
}

static void on_level(const char *name)
{
    snprintf(g_level, sizeof g_level, "%s", name);
    Nav_Load(&g_nav, Engine_Map(), Engine_EntityPool(), Engine_World());
    g_nav.passable = passable;
    g_foe = g_loot = -1; memset(g_skip, 0, sizeof g_skip); memset(g_left, 0, sizeof g_left); memset(g_vain, 0, sizeof g_vain);
    way_drop();
    g_openn = 0;
    g_level_start = g_frame;
}

/* --prefix KEYS: play a recorded script first and take over after its last frame. The new
 * record begins with a copy of it. */
static struct { int frame, key, down; } *g_prefix;
static int g_prefixn, g_prefixi, g_prefix_end;

static int prefix_load(const char *path)
{
    FILE *f = fopen(path, "r");
    char  b[256], op[16], key[16];
    int   fr, k, room = 0;
    if (f == NULL) return 0;
    while (fgets(b, sizeof b, f) != NULL) {
        if (sscanf(b, "%d %15s %15s", &fr, op, key) != 3 || (strcmp(op, "down") != 0 && strcmp(op, "up") != 0)) continue;
        for (k = 0; k < K_N && strcmp(g_keys[k].name, key) != 0; k++) { }
        if (k == K_N) continue;
        if (g_prefixn == room) g_prefix = realloc(g_prefix, (size_t)(room = room * 2 + 256) * sizeof *g_prefix);
        g_prefix[g_prefixn].frame = fr; g_prefix[g_prefixn].key = k; g_prefix[g_prefixn++].down = op[0] == 'd';
        g_prefix_end = fr;
    }
    fclose(f);
    return 1;
}

static int g_trap;

static const void *volatile g_trap_health;               /* what a debugger would watch */
/* Does a brush touch us? */
static int by_brush(void)
{
    int pi;
    for (pi = 0; pi < (int)g_nav.map->polyobjCount && pi < 2048; pi++)
        if (g_nav.polySlot[pi] >= 0 && Nav_BrushGap(&g_nav, pi, g_me, g_nav.height) < g_nav.radius + 4.0f) return 1;
    return 0;
}

static void driver(int frame)
{
    static const Map *seen;
    Step *s = &g_step[g_at];

    g_frame = frame;
    if (frame == g_trap) {                       /* --trap N: hand over to the debugger */
        g_self = Engine_FindPlayerSlot();
        if (g_self >= 0) g_trap_health = (const char *)Entity_ConstAt(Engine_EntityPool(), g_self) + ENTITY_O_HEALTH;
        raise(SIGTRAP);
    }
    if (frame <= g_prefix_end) {
        for (; g_prefixi < g_prefixn && g_prefix[g_prefixi].frame <= frame; g_prefixi++) {
            int k = g_prefix[g_prefixi].key;
            g_down[k] = g_prefix[g_prefixi].down;
            Engine_HandleKey(g_keys[k].key, g_down[k]);
            fprintf(g_rec, "%d %s %s\n", frame, g_down[k] ? "down" : "up", g_keys[k].name);
        }
        if (g_verbose && (g_self = Engine_FindPlayerSlot()) >= 0 && Engine_Map() != NULL && !EngineLevel_IsFrozen()) {
            g_nav.pool = Engine_EntityPool();    /* watch the recording go by */
            g_nav.map = Engine_Map();
            g_nav.world = Engine_World();
            at(g_self, g_me);
            if (strcmp(Engine_LevelName(), g_level) != 0) { snprintf(g_level, sizeof g_level, "%s", Engine_LevelName()); printf("WATCHING f%d %s\n", frame, g_level); }
            ride_log();
            brush_log();
        }
        return;
    }
    memset(g_want, 0, sizeof g_want);
    {                                            /* with --flics: skip every movie but the ending */
        static int busy;
        busy = Engine_FlicBusy() ? busy + 1 : 0;
        if (busy > 3) {
            if (strcmp(s->op, "end") != 0 && busy % 8 == 4) tap(K_ENTER);
            if (strcmp(s->op, "newgame") == 0) g_since = -10;        /* the menu comes after the intro */
            keys_send();
            return;
        }
    }
    g_self = Engine_FindPlayerSlot();
    if (Engine_Map() != NULL && g_self >= 0 && (Engine_Map() != seen || strcmp(Engine_LevelName(), g_level) != 0)) {
        seen = Engine_Map();
        on_level(Engine_LevelName());
        printf("BOT f%d LEVEL %s: player step=%.1f r=%.0f h=%.0f\n", frame, g_level, (double)mf(g_self, WC_O_STEP), (double)mf(g_self, ENTITY_O_RADIUS), (double)mf(g_self, ENTITY_O_HEIGHT));
    }
    g_since++;
    if (g_at >= g_steps) {
        if (g_since == 30) { say("PLAN DONE"); }
        if (g_since == 31) Engine_RequestQuit();
        keys_send();
        return;
    }
    if (strcmp(s->op, "newgame") == 0) {         /* newgame SKILL: single player, SKILL down, enter */
        int skill = (int)s->v[0], beat = g_since / 10;
        if (g_since >= 0 && g_since % 10 == 5) {
            if (beat == 0 || beat == skill + 1) tap(K_ENTER);
            else if (beat <= skill) tap(K_S);
        }
        if (beat > skill + 1) next();
        keys_send();
        return;
    }
    if (strcmp(s->op, "end") == 0) {             /* the game ends by itself: it is back at the menu */
        if (Menu_IsOpen()) { say("THE GAME HAS ENDED, back at the menu"); next(); }
        else if (g_since > 1800) fail("the game did not end");
        keys_send();
        return;
    }
    if (g_self < 0 || Engine_Map() == NULL) { keys_send(); return; }
    Nav_Frame(&g_nav, g_self);
    {
        float was[3];
        memcpy(was, g_me, sizeof was);
        at(g_self, g_me);
        if (g_since > 1 && (hypotf(g_me[0] - was[0], g_me[1] - was[1]) > 150.0f || fabsf(g_me[2] - was[2]) > 200.0f)) {
            say("teleported");
            g_loot = -1; way_drop();                      /* the item he went for stayed behind */
            if (strcmp(s->op, "enter") == 0) { next(); s = &g_step[g_at]; }
        }
    }
    g_yaw = mf(g_self, ENTITY_O_YAW);
    if (strcmp(s->op, "exit") == 0) {            /* the exit was used: accept what it offers */
        if (strcasecmp(g_level, s->s) == 0) { say("ENTERED"); next(); }
        else if (g_since > 600) fail("the exit did not open");
        else if (!EngineLevel_IsFrozen() && g_since % 45 == 44) {   /* closer, and again */
            const Step *u = g_at > 0 ? &g_step[g_at - 1] : s;
            float a = atan2f(u->v[1] - g_me[1], u->v[0] - g_me[0]);
            if (face(a) < 0.3f) tap(K_E);
        } else if (!EngineLevel_IsFrozen() && g_since > 45 && g_at > 0) {
            const Step *u = &g_step[g_at - 1];
            face(atan2f(u->v[1] - g_me[1], u->v[0] - g_me[0]));
            if (g_since % 45 < 20) go(atan2f(u->v[1] - g_me[1], u->v[0] - g_me[0]), 0);
        }
        else if (g_since % 15 == 14 && EngineLevel_State() == ENGINE_LEVEL_CHOICE &&
                 strcasecmp(World_LevelName(EngineLevel_Selected()), s->s) != 0) tap(K_LEFT);
        else if (g_since % 15 == 14 && EngineLevel_IsFrozen()) tap(K_ENTER);
        keys_send();
        return;
    }
    watch_health();
    if (g_frame % 5 == 0 && strcmp(s->op, "item") != 0 && strcmp(s->op, "select") != 0 && strcmp(s->op, "glide") != 0 && !EngineLevel_IsFrozen() && Entity_Health(ent(g_self)) > 0 && Entity_Health(ent(g_self)) < 450) {
        int i = (int)mu(g_self, ENTITY_O_ITEM_CHAIN), n;     /* the medkit: select it, use it */
        for (n = 0; i >= 0 && i < ENTITY_MAX_SLOTS && n < 32; i = (int)mu(i, ENTITY_O_ITEM_CHAIN), n++)
            if (strcasecmp(name_of(i), "MedKit") == 0 && Entity_Health(ent(i)) > 0) { tap(i == (int)mu(g_self, ENTITY_O_13C) ? K_ITEM : K_NEXTITEM); break; }
    }
    if (Entity_Health(ent(g_self)) <= 0) { fail("the player died"); keys_send(); return; }
    {   /* a brush that cannot push us aside hurts us each frame; stand clear of it */
        static float o[3];
        static int   hp;
        if (frame % 15 == 0) {
            if (g_wayn > 0 && hypotf(o[0] - g_me[0], o[1] - g_me[1]) < 1.5f && hp - Entity_Health(ent(g_self)) >= 12 && by_brush()) { g_yield = frame + 30; say("steps back"); }
            memcpy(o, g_me, sizeof o); hp = Entity_Health(ent(g_self));
        }
    }
    if (EngineLevel_IsFrozen() && strcmp(s->op, "enter") == 0) next();   /* it was an exit */
    if (!EngineLevel_IsFrozen()) play();
    if (g_since > (strcmp(s->op, "saber") == 0 ? 10800 : 5400)) fail("step takes longer than three minutes");
    if (frame % 150 == 0) say("...");
    if (g_verbose) { ride_log(); brush_log(); }
    if (g_verbose && getenv("BOTWATCH") != NULL) {
        int w = find(getenv("BOTWATCH"));
        if (w >= 0) printf("WATCH f%d %s org %.2f,%.2f,%.2f ang %.4f,%.4f,%.4f avel %.3f,%.3f,%.3f | me %.2f,%.2f,%.2f v %.0f,%.0f,%.0f f %x\n", frame, getenv("BOTWATCH"),
            (double)mf(w, 0x68), (double)mf(w, 0x6c), (double)mf(w, 0x70), (double)mf(w, 0xa4), (double)mf(w, 0xa8), (double)mf(w, 0xac), (double)mf(w, 0x8c), (double)mf(w, 0x90), (double)mf(w, 0x94),
            (double)g_me[0], (double)g_me[1], (double)g_me[2], (double)mf(g_self, 0x74), (double)mf(g_self, 0x78), (double)mf(g_self, 0x7c), mu(g_self, 0x11c));
    }
    if (g_verbose && frame % 3 == 0) printf("AT f%d %.0f,%.0f,%.0f yaw %.2f v %.0f,%.0f,%.0f\n", frame, (double)g_me[0], (double)g_me[1], (double)g_me[2], (double)g_yaw,
        (double)mf(g_self, ENTITY_O_VELOCITY_X), (double)mf(g_self, ENTITY_O_VELOCITY_Y), (double)mf(g_self, ENTITY_O_VELOCITY_Z));
    if (g_shots > 0 && frame % g_shots == 0) fprintf(g_rec, "%d shot %s/f%06d.ppm\n", frame, g_shotdir, frame);
    keys_send();
}

int main(int argc, char **argv)
{
    char       *av[64];
    int         ac = 0, i;
    const char *plan = NULL, *rec = NULL;

    for (i = 0; i < argc && ac < 60; i++) {
        if (strcmp(argv[i], "--plan") == 0 && i + 1 < argc) { plan = argv[++i]; if (!plan_load(plan)) { fprintf(stderr, "cannot read %s\n", plan); return 2; } }
        else if (strcmp(argv[i], "--record") == 0 && i + 1 < argc) rec = argv[++i];
        else if (strcmp(argv[i], "--prefix") == 0 && i + 1 < argc) { if (!prefix_load(argv[++i])) return 2; }
        else if (strcmp(argv[i], "--verbose") == 0) g_verbose++;
        else if (strcmp(argv[i], "--trap") == 0 && i + 1 < argc) g_trap = atoi(argv[++i]);
        else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) g_seed = 10 + atoi(argv[++i]);
        else if (strcmp(argv[i], "--shots") == 0 && i + 2 < argc) { g_shots = atoi(argv[++i]); snprintf(g_shotdir, sizeof g_shotdir, "%s", argv[++i]); }
        else av[ac++] = argv[i];
    }
    if (plan == NULL || rec == NULL || (g_rec = fopen(rec, "w")) == NULL) {
        fprintf(stderr, "playbot --plan FILE [--plan FILE...] --record KEYS [--prefix KEYS] [--seed N] [--verbose] [--shots EVERY DIR] [engine options]\n");
        return 2;
    }
    av[ac++] = (char *)"--script";               /* an empty script: the fixed step      */
    av[ac++] = (char *)"/dev/null";
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (g_steps > 0) { av[ac++] = (char *)"--frames"; av[ac++] = (char *)"200000"; }
    EngineScript_SetDriver(driver);
    i = Engine_Main(ac, av);
    fclose(g_rec);
    { extern unsigned g_searches, g_expanded; extern float g_seconds;
      printf("BOT searches %u, places looked at %u, %.1f s\n", g_searches, g_expanded, (double)g_seconds); }
    return i != 0 ? i : g_failed;
}
