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
#include "pcode/object.h"
#include "world/world.h"
#include "world/world_players.h"
#include "world/world_collide.h"

int Engine_Main(int argc, char **argv);

#define PI 3.14159265f
#define TURN (160.0f / 30.0f * PI / 180.0f)      /* what an arrow key turns in a frame */

typedef struct Step { char op[16]; float v[4]; int nv; char s[64]; int line; } Step;

static Step  g_step[1024];
static int   g_steps, g_at, g_since;             /* current step, frames spent on it     */
static FILE *g_rec;
static Nav   g_nav;
static int   g_frame, g_self, g_verbose, g_failed, g_shots;
static float g_me[3], g_yaw;
static char  g_level[32];
static char  g_shotdir[200], g_note[80];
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
#define T_MONSTER 0x007fffffu
static int hostile(int s)
{
    const char *t = kv(s, "actortype");
    if (s == g_self || !Entity_IsLive(g_nav.pool, s) || Entity_Health(ent(s)) <= 0 || !solid(s)) return 0;
    if (mu(s, ENTITY_O_FLAGS) & (ENTITY_FLAG_POLYOBJ | 0x20u)) return 0;
    if (strncasecmp(t, "def_", 4) == 0 || strncasecmp(t, "i_", 2) == 0 || strcasecmp(t, "dummy") == 0) return 0;
    if (strcasecmp(t, "health_station") == 0) return 0;
    return (mu(s, ENTITY_O_TYPEMASK_A) & T_MONSTER) != 0u;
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

static void go(float dir, int run)               /* move that way, whatever the facing */
{
    float d = ang(dir - g_yaw);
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
            if (is_teleport(b) || opens(b)) { go(a, 1); return 0; }
            if (is_door(b)) {
                if (e < 0.6f && g_frame % 20 == 0) tap(K_E);
                if (hypotf(g_way[i].p[0] - g_me[0], g_way[i].p[1] - g_me[1]) > 40.0f || kv(b, "touch")[0] == '1') go(a, 1);
                g_still = 0;
                if (g_since % 300 == 299) { snprintf(msg, sizeof msg, "waiting at door %s", kv(b, "name")); say(msg); }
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
    const float *v = g_at > 0 ? g_step[g_at - 1].v : g_me;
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
    static const uint32_t weak[]   = { 0x2, 0x4, 0x100, 0x20, 0x8, 0x1 };
    static const uint32_t close[]  = { 0x10, 0x2, 0x4, 0x100, 0x20, 0x1 };   /* a flame does not miss */
    static const uint32_t far[]    = { 0x4, 0x100, 0x20, 0x2, 0x8, 0x1 };
    const uint32_t *t = boss || hp > 400 ? strong + (d < 260.0f || hp < 700) :      /* no rockets at close quarters */
                        d > 380.0f ? far : hp < 100 && d < 170.0f ? close : weak;
    int n = boss || hp > 400 ? 9 : 6, i, w, k, guard, held = (int)mu(g_self, 0x144u);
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

static int g_must = -1;                          /* the plan wants this one dead */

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
    if (Entity_Health(ent(f)) != g_hp_of[f]) { g_hp_of[f] = Entity_Health(ent(f)); g_vain[f] = 0; }
    if (++g_vain[f] > 120) { g_skip[f] = g_frame + 240; g_vain[f] = 60; say("gives up on this one"); return 0; }
    at(f, o);
    d = hypotf(o[0] - g_me[0], o[1] - g_me[1]);
    dir = atan2f(o[1] - g_me[1], o[0] - g_me[0]);
    e = face(dir);
    arm_for(Entity_Health(ent(f)), d, f == g_must);
    if (e < 0.12f || (d < 90.0f && e < 0.4f)) g_want[K_CTRL] = 1;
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
            if (*q == '\0' && s->nv < 4) s->v[s->nv++] = v;
            else if (s->s[0] == '\0') snprintf(s->s, sizeof s->s, "%s", t);
        }
        g_steps++;
    }
    fclose(f);
    return 1;
}

static void play(void)
{
    Step *s = &g_step[g_at];
    float to[3] = { s->v[0], s->v[1], s->v[2] };

    if (strcmp(s->op, "goto") != 0 && strcmp(s->op, "kill") != 0) g_must = -1;
    if (strcmp(s->op, "kill") == 0) {            /* find it, kill it, walk over what it leaves */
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
        if (s->nv < 2 && busy()) { return; }    /* wait N 1: without fighting */
        if (g_since >= (int)s->v[0]) next();
    } else if (strcmp(s->op, "shoot") == 0) {    /* shoot NAME N X Y: fire at a thing from here */
        int e = find(s->s);
        if (e < 0 || g_since > (int)s->v[0]) { say(e < 0 ? "it is gone" : "stops firing"); next(); return; }
        at(e, to);
        if (s->nv > 2) { to[0] = s->v[1]; to[1] = s->v[2]; }
        if (face(atan2f(to[1] - g_me[1], to[0] - g_me[0])) < 0.08f) g_want[K_CTRL] = 1;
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
    } else if (strcmp(s->op, "item") == 0) {     /* item NAME: select it in the inventory, then use it */
        int sel = (int)mu(g_self, ENTITY_O_13C);
        if (g_since > 240) { fail("does not carry this"); return; }
        if (g_since % 8 != 1) return;
        if (sel >= 0 && sel < ENTITY_MAX_SLOTS && strcasestr(name_of(sel), s->s) != NULL) { tap(K_ITEM); say("uses the item"); next(); }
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
        if (e >= 0 && !(near2 > 90.0f && busy())) { at(e, o); (void)walk(o, 6.0f, 60.0f); }
    } else if (strcmp(s->op, "weapon") == 0) {
        int k = K_1 + (int)s->v[0] - 1;
        if (g_since == 1) tap(k);
        if (g_since > 12) next();
    } else if (strcmp(s->op, "crouch") == 0) {   /* crouch 1, crouch 0: and stay so */
        if (g_since == 1) tap(s->v[0] != 0.0f ? K_CROUCH : K_STAND);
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
        /* straight X Y [R]: no path, no obstacles, just there; leap: the same, jumping */
        float r = s->nv > 2 ? s->v[2] : 8.0f, d2 = hypotf(s->v[0] - g_me[0], s->v[1] - g_me[1]);
        if (d2 < r) { say("arrived"); next(); return; }
        go(atan2f(s->v[1] - g_me[1], s->v[0] - g_me[0]), d2 > 40.0f);
        if (s->op[0] == 'l' && (mu(g_self, ENTITY_O_FLAGS) & WC_F_GROUNDED) && g_frame % 5 == 0) tap(K_SPACE);
        if (g_since > 300) fail("cannot get straight there");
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
    else if (strcmp(s->op, "avoid") == 0) {
        if (g_nav.avoidCount < 64) memcpy(g_nav.avoid[g_nav.avoidCount++], s->v, sizeof s->v);
        next();
    } else if (strcmp(s->op, "shot") == 0) {
        fprintf(g_rec, "%d shot %s\n", g_frame, s->s);
        next();
    } else if (strcmp(s->op, "probe") == 0) {    /* is there a way, and through what */
        static NavPoint way[NAV_MAX_PATH];
        int n = Nav_Path(&g_nav, g_me, to, s->nv > 3 ? s->v[3] : 40.0f, 60.0f, way, NAV_MAX_PATH), i, last = -1;
        printf("PROBE %.0f,%.0f,%.0f: %d points", (double)to[0], (double)to[1], (double)to[2], n);
        if (n == 0) printf(", closest %.0f,%.0f,%.0f", (double)g_nearest[0], (double)g_nearest[1], (double)g_nearest[2]);
        for (i = 0; i < n; i++) {
            if (way[i].jump) printf(" jump@%.0f,%.0f,%.0f", (double)way[i].p[0], (double)way[i].p[1], (double)way[i].p[2]);
            if (way[i].by >= 0 && way[i].by != last) printf(" %s/%s(%s)@%.0f,%.0f,%.0f", name_of(way[i].by), kv(way[i].by, "name"), kv(way[i].by, "actortype"), (double)way[i].p[0], (double)way[i].p[1], (double)way[i].p[2]);
            last = way[i].by;
        }
        printf("\n");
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
    } else if (strcmp(s->op, "members") == 0) {  /* members NAME: the actor, word by word */
        int e = find(s->s), k;
        for (k = 0; e >= 0 && k < ENTITY_MEMBER_COUNT; k++)
            printf("%s%02x:%08x/%g%s", k % 6 == 0 ? "MEMB " : " ", k, mu(e, (unsigned)k * 4u), (double)mf(e, (unsigned)k * 4u), k % 6 == 5 || k == ENTITY_MEMBER_COUNT - 1 ? "\n" : "");
        next();
    } else if (strcmp(s->op, "touching") == 0) { Nav_Touching(&g_nav, to, s->nv > 3 ? s->v[3] : g_nav.radius); next();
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
        return;
    }
    memset(g_want, 0, sizeof g_want);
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
        if (g_since % 10 == 5) {
            if (beat == 0 || beat == skill + 1) tap(K_ENTER);
            else if (beat <= skill) tap(K_S);
        }
        if (beat > skill + 1) next();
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
            way_drop();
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
    if (g_frame % 5 == 0 && strcmp(s->op, "item") != 0 && !EngineLevel_IsFrozen() && Entity_Health(ent(g_self)) > 0 && Entity_Health(ent(g_self)) < 450) {
        int i = (int)mu(g_self, ENTITY_O_ITEM_CHAIN), n;     /* the medkit: select it, use it */
        for (n = 0; i >= 0 && i < ENTITY_MAX_SLOTS && n < 32; i = (int)mu(i, ENTITY_O_ITEM_CHAIN), n++)
            if (strcasecmp(name_of(i), "MedKit") == 0 && Entity_Health(ent(i)) > 0) { tap(i == (int)mu(g_self, ENTITY_O_13C) ? K_ITEM : K_NEXTITEM); break; }
    }
    if (Entity_Health(ent(g_self)) <= 0) { fail("the player died"); keys_send(); return; }
    if (EngineLevel_IsFrozen() && strcmp(s->op, "enter") == 0) next();   /* it was an exit */
    if (!EngineLevel_IsFrozen()) play();
    if (g_since > 5400) fail("step takes longer than three minutes");
    if (frame % 150 == 0) say("...");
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
        else if (strcmp(argv[i], "--verbose") == 0) g_verbose = 1;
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
