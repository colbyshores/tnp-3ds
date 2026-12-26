/*
 * net_state_selftest.c — the stream of states (net_state.h) and the other messages
 * (net_message.h) without a network: a channel in memory that loses, delays and overtakes.
 *
 * What the client draws is held against what the host had at that very moment, between its two
 * frames: with the actors of the shipped recordings, and with whole levels of the game itself,
 * the player running and shooting. Then actors made for it: slots used again, jumps, more changes
 * than fit; and rubbish.
 *
 * Usage: net_state_selftest [TNP.VPK MAPS.VPK [DEMO.DEM...]] (absolute paths); without: only what is made for it.
 *
 * Provenance: original.
 */
#define _DEFAULT_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "config/config.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "net/demo.h"
#include "net/dispatch.h"
#include "net/entity_delta.h"
#include "net/net_message.h"
#include "net/net_state.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static unsigned g_seed = 1u;
static unsigned rnd(unsigned n) { g_seed = g_seed * 1103515245u + 12345u; return (g_seed >> 8) % n; }
static double   us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e6 + (double)t.tv_nsec * 1e-3; }

/* ---- the channel ----------------------------------------------------------------------- */

#define FLYING 256
typedef struct { int size; uint32_t due; uint8_t data[NET_STATE_BYTES]; } Gram;
typedef struct { Gram g[FLYING]; int loss, delay, vary; long sent, bytes; int overtaken; } Way;      /* loss in %, ms */

static void way_send(Way *w, const uint8_t *data, int size, uint32_t ms)
{
    int i;

    w->sent++;
    w->bytes += size + 28 + 8;                          /* with IP, UDP and what ENet puts around it, about */
    if ((int)rnd(100) < w->loss)
        return;
    for (i = 0; i < FLYING && w->g[i].size != 0; i++) ;
    if (i == FLYING) { CHECK(!"room in the channel"); return; }
    memcpy(w->g[i].data, data, (size_t)size);
    w->g[i].size = size;
    w->g[i].due = ms + (uint32_t)w->delay + (w->vary > 0 ? rnd((unsigned)w->vary) : 0u);
}
static Gram *way_next(Way *w, uint32_t ms)              /* what has arrived, the earliest first */
{
    Gram *best = NULL;
    int   i;

    for (i = 0; i < FLYING; i++)
        if (w->g[i].size != 0 && w->g[i].due <= ms && (best == NULL || w->g[i].due < best->due))
            best = &w->g[i];
    return best;
}

/* ---- a host, its clients, and the truth -------------------------------------------------- */

#define CLIENTS 3
#define PAST    64
typedef struct { uint32_t time; uint8_t there[ENTITY_MAX_SLOTS], serial[ENTITY_MAX_SLOTS]; NetActor a[ENTITY_MAX_SLOTS]; } Truth;

static struct {
    NetStateHost   host;
    int            clients;
    uint32_t       ms, own;             /* the host's clock; the clients' own ones are elsewhere */
    Truth          past[PAST];
    int            frames;
    NetStateClient client[CLIENTS];
    EntityPool     pool[CLIENTS];
    Way            there[CLIENTS], back[CLIENTS];
    int            most;                /* datagrams for one client in one frame */
    int            sum[4096];           /* how often a moving actor was so many 16ths of a unit away */
    long           moving, still, wrong, absent;
    float          worst;
    int            standing;            /* only those near the player count when 0: all */
    double         hostFrame, hostClient, clientRead, clientShow;
    long           delay;
    uint32_t       before[CLIENTS];
} G;

static void game_begin(int clients, int loss, int delay, int vary)
{
    int i, s;

    memset(&G, 0, sizeof G);
    G.clients = clients;
    G.own = 4000000000u;                /* wraps round on the way */
    NetStateHost_Level(&G.host, 7);
    for (i = 0; i < clients; i++) {
        NetStateHost_Join(&G.host, i);
        NetStateClient_Level(&G.client[i], 7);
        for (s = 0; s < ENTITY_MAX_SLOTS; s++) NetEntityDelta_Defaults(&G.pool[i].slots[s]);
        G.there[i].loss = G.back[i].loss = loss;
        G.there[i].delay = G.back[i].delay = delay;
        G.there[i].vary = G.back[i].vary = vary;
    }
}

static const Truth *truth_at(uint32_t t, const Truth **after)
{
    int i;

    for (i = 0; i + 1 < PAST && i + 1 < G.frames; i++) {
        const Truth *b = &G.past[(G.frames - 1 - i) % PAST], *a = &G.past[(G.frames - 2 - i) % PAST];

        if (a->time <= t && t < b->time) { *after = b; return a; }
    }
    return NULL;
}

/* Has it been like this in all of the last `n` frames up to `b`? */
static int same_since(const Truth *b, int s, int n)
{
    int i, k = (int)(b - G.past);

    for (i = 0; i < n; i++, k = (k + PAST - 1) % PAST)
        if (G.past[k].time == 0u || G.past[k].there[s] != b->there[s] || G.past[k].serial[s] != b->serial[s] || memcmp(&G.past[k].a[s], &b->a[s], sizeof(NetActor)) != 0)
            return 0;
    return 1;
}

static void compare(int c)
{
    const Truth *b, *a = truth_at(G.client[c].shown, &b);
    int          s, i;

    if (a == NULL || G.frames < 60 || !G.host.peer[c].active)
        return;
    for (s = 0; s < ENTITY_MAX_SLOTS; s++) {
        const Entity *e = &G.pool[c].slots[s];
        const float   t = (float)(G.client[c].shown - a->time) / (float)(b->time - a->time);
        NetActor      is;
        float         off = 0.0f;

        NetActor_FromEntity(&is, e);
        if (same_since(b, s, 45)) {     /* stands: everything is right, to the last bit */
            G.still += b->there[s];
            if (b->there[s] ? memcmp(&is, &b->a[s], sizeof is) != 0 : Entity_IsPresent(e)) G.wrong++;
            continue;
        }
        if (!a->there[s] || !b->there[s] || a->serial[s] != b->serial[s])
            continue;
        if (!Entity_IsPresent(e)) { G.absent++; continue; }
        if (memcmp(a->a[s].at, b->a[s].at, sizeof is.at) == 0 && memcmp(is.at, a->a[s].at, sizeof is.at) == 0)
            continue;
        for (i = 0; i < 3; i++) {
            const float d = (float)is.at[i] - ((float)a->a[s].at[i] + (float)(b->a[s].at[i] - a->a[s].at[i]) * t);
            off += d * d;
        }
        off = sqrtf(off);
        if (off > G.worst) G.worst = off;
        G.sum[off < 4095.0f ? (int)off : 4095]++;
        G.moving++;
    }
}

/* One frame of the host, `step` ms after the last one, and one of every client. */
static void game_frame(EntityPool *pool, uint32_t step, const float near[3])
{
    static NetMsgInput in;
    uint8_t  out[NET_STATE_BYTES];
    Truth   *t;
    Gram    *g;
    double   at;
    int      c, n, k, s;

    G.ms += step;
    G.own += step;
    for (c = 0; c < G.clients; c++)
        while ((g = way_next(&G.back[c], G.ms)) != NULL) {
            if (!NetMsg_ReadInput(g->data, g->size, &in)) CHECK(!"the input is read");
            else if (in.heard) NetStateHost_Confirm(&G.host, c, in.epoch, in.have, in.bits, G.ms);
            g->size = 0;
        }
    at = us();
    NetStateHost_Frame(&G.host, pool, G.ms);
    G.hostFrame += us() - at;
    t = &G.past[G.frames++ % PAST];
    t->time = G.host.time;
    for (s = 0; s < ENTITY_MAX_SLOTS; s++) { t->there[s] = G.host.there[s]; t->serial[s] = G.host.serial[s]; t->a[s] = G.host.actor[s]; }
    for (c = 0; c < G.clients; c++) {
        float mine[3] = { near[0] + 700.0f * (float)c, near[1], near[2] };

        at = us();
        NetStateHost_Begin(&G.host, c, mine, 1u);
        for (k = 0; (n = NetStateHost_Write(&G.host, c, out)) > 0; k++) {
            if (n > NET_STATE_BYTES || k >= NET_STATE_DATAGRAMS) CHECK(!"the size of a frame");
            G.hostClient += us() - at;
            way_send(&G.there[c], out, n, G.ms);
            at = us();
        }
        G.hostClient += us() - at;
        if (k > G.most) G.most = k;
    }
    for (c = 0; c < G.clients; c++) {   /* the client's frame falls in between */
        uint32_t shown;

        while ((g = way_next(&G.there[c], G.ms + step / 3u)) != NULL) {
            at = us();
            (void)NetStateClient_Read(&G.client[c], g->data, g->size, G.own + step / 3u);
            G.clientRead += us() - at;
            g->size = 0;
        }
        at = us();
        shown = NetStateClient_Clock(&G.client[c], G.own + step / 3u);
        (void)NetStateClient_Show(&G.client[c], &G.pool[c]);
        G.clientShow += us() - at;
        if (shown < G.before[c]) CHECK(!"time goes forward");
        G.before[c] = shown;
        if (shown != 0u) G.delay += (long)(G.ms + step / 3u) - (long)shown;
        compare(c);
        memset(&in, 0, sizeof in);
        in.epoch = G.client[c].epoch; in.heard = G.client[c].heard != 0; in.have = G.client[c].newest; in.bits = G.client[c].bits;
        in.number = (uint32_t)G.frames + 3u; in.commands = 3;
        for (k = 0; k < 3; k++) { in.command[k].ms = 33; in.command[k].axis[NETCMD_FORWARD] = 300.0f; in.command[k].axis[NETCMD_ANGLE_DELTA] = 0.01f; in.command[k].flags = 1u; }
        n = NetMsg_WriteInput(out, &in);
        way_send(&G.back[c], out, n, G.ms + step / 3u);
    }
}

/* Everything holds still: soon every client has it all, to the last bit. */
static void game_end(EntityPool *pool, const float near[3])
{
    int c, s, i, wrong = 0;

    for (i = 0; i < 90; i++) game_frame(pool, 33, near);
    for (c = 0; c < G.clients; c++) {
        CHECK(NetStateHost_Behind(&G.host, c) == 0);
        CHECK(G.client[c].refused == 0u);
        for (s = 0; s < ENTITY_MAX_SLOTS; s++) {
            NetActor is;

            NetActor_FromEntity(&is, &G.pool[c].slots[s]);
            wrong += G.host.there[s] != Entity_IsPresent(&G.pool[c].slots[s]) || memcmp(&is, &G.host.actor[s], sizeof is) != 0;
        }
    }
    CHECK(wrong == 0);
}

static float percent(float p)           /* units */
{
    long n = 0;
    int  i;

    for (i = 0; i < 4095 && (float)(n += G.sum[i]) < (float)G.moving * p; i++) ;
    return (float)(i + 1) / 16.0f;
}

static void game_report(const char *name, int frames, float seconds, float bound)
{
    int  c, actors = 0, s;
    long bytes = 0, sent = 0, back = 0;

    for (s = 0; s < ENTITY_MAX_SLOTS; s++) actors += G.host.there[s];
    for (c = 0; c < G.clients; c++) { bytes += G.there[c].bytes; sent += G.there[c].sent; back += G.back[c].bytes; }
    printf("  %-22s %d client%s, %2d %% lost, %d+%d ms: %d actors; to each %.1f kB/s, %.2f datagrams a frame (most %d); from each %.1f kB/s; drawn %ld ms late\n"
           "  %22s moving: half within %.2f units, 95 %% %.2f, 99 %% %.2f, all %.1f; %ld absent; standing: %ld of %ld wrong; us: host %.1f + %.1f a client, client %.1f + %.1f\n",
           name, G.clients, G.clients > 1 ? "s" : "", G.there[0].loss, G.there[0].delay, G.there[0].vary, actors,
           (double)bytes / G.clients / 1000.0 / seconds, (double)sent / G.clients / frames, G.most, (double)back / G.clients / 1000.0 / seconds,
           G.delay / frames / G.clients, "", (double)percent(0.5f), (double)percent(0.95f), (double)percent(0.99f), (double)G.worst / 16.0, G.absent, G.wrong, G.still,
           G.hostFrame / frames, G.hostClient / frames / G.clients, G.clientRead / frames / G.clients, G.clientShow / frames / G.clients);
    CHECK(G.wrong == 0 && G.moving > 0 && G.most <= NET_STATE_DATAGRAMS && percent(0.95f) <= bound);
}

/* ---- the recordings ------------------------------------------------------------------------ */

static void on_demo(const char *path, int clients, int loss, float bound)
{
    static uint8_t           file[1 << 20];
    static EntityPool        pool;
    static NetEntityBaseline base[ENTITY_MAX_SLOTS];
    static NetDispatch       d;
    FILE                    *f = fopen(path, "rb");
    const size_t             size = f != NULL ? fread(file, 1, sizeof file, f) : 0u;
    NetDemo                  demo;
    NetDemoMessage           m;
    NetEvent                 ev;
    float                    clock = 0.0f, near[3] = { 0, 0, 0 };
    int                      i, s, frames = 0, over = 0;

    g_seed = 7919u;                     /* the same losses whatever ran before: at 15 % the 95 % vary from 2 to 6 units by chance */
    if (f != NULL) fclose(f);
    if (!NetDemo_Open(&demo, file, size)) { CHECK(!"a recording"); return; }
    memset(&pool, 0, sizeof pool);
    for (s = 0; s < ENTITY_MAX_SLOTS; s++) { NetEntityDelta_Defaults(&pool.slots[s]); NetBaseline_FromEntity(&base[s], &pool.slots[s]); }
    NetDispatch_Init(&d, &pool, base);
    game_begin(clients, loss, 40, 25);
    while (!over && frames < 1200) {
        clock += 1.0f / 30.0f;
        while (!over && NetDemo_NextTime(&demo) >= 0.0f && NetDemo_NextTime(&demo) <= clock) {
            over = NetDemo_Next(&demo, &m) != NET_DEMO_OK || NetDemo_Dispatch(&d, &m) != NET_DISPATCH_OK;
            while (NetDispatch_TakeEvent(&d, &ev)) if (ev.type == NET_EVENT_ACTIVEPULSE) (void)NetDispatch_ApplyActivePulse(&d, ev.raw);
        }
        over |= NetDemo_NextTime(&demo) < 0.0f;
        for (i = 0; i < d.playerInfoCount; i++)
            if (d.playerInfoC[i] > 0 && d.playerInfoC[i] < ENTITY_MAX_SLOTS) Entity_GetOrigin(&pool.slots[d.playerInfoC[i]], near);
        game_frame(&pool, frames % 3 == 2 ? 34 : 33, near);
        frames++;
    }
    game_report(strrchr(path, '/') != NULL ? strrchr(path, '/') + 1 : path, frames, (float)frames / 30.0f, bound);
    game_end(&pool, near);
}

/* ---- the game itself ------------------------------------------------------------------------- */

static char *g_pack[2];

static void on_level(const char *map, int clients, int loss, float bound)
{
    static int  up;
    static const pal_key hold[4] = { PAL_KEY_W, PAL_KEY_LEFT, PAL_KEY_LCTRL, PAL_KEY_RIGHT };
    char       *args[] = { "t", "--vpk", g_pack[0], "--vpk", g_pack[1], "--map", "MAPS\\COMPANY.VBM", NULL };
    float       near[3] = { 0, 0, 0 };
    int         i, k, frames = 900;

    if (!up) {
        if (Config_Load(7, args) != CONFIG_OK || Engine_InitSubsystems() != ENGINE_OK) { CHECK(!"the engine"); return; }
        EngineLevel_Init();
        EnginePlayers_Init();
        EngineLevel_NewGame();
        for (i = 0; i < 5; i++) Engine_Frame();
        up = 1;
    }
    Engine_SetFixedStep(1.0 / 30.0);
    EngineLevel_OfferGoto(map);         /* as an exit does it */
    EngineLevel_Accept();
    for (i = 0; i < 30 && (i < 3 || strcmp(Engine_LevelName(), map) != 0 || EngineLevel_State() != ENGINE_LEVEL_RUNNING); i++) Engine_Frame();
    if (i == 30) { CHECK(!"the level"); return; }
    game_begin(clients, loss, 40, 25);
    for (i = 0; i < frames; i++) {
        const int p = Engine_FindPlayerSlot();

        for (k = 0; k < 4; k++)
            if (i % 40 == k * 9) Engine_HandleKey(hold[(i / 40 + k) % 4], 1);
            else if (i % 40 == k * 9 + 12) Engine_HandleKey(hold[(i / 40 + k) % 4], 0);
        Engine_Frame();
        if (p >= 0) {                   /* he does not die, and sees something of the place */
            Entity_SetHealth(Entity_At(Engine_EntityPool(), p), 100);
            Entity_GetOrigin(Entity_ConstAt(Engine_EntityPool(), p), near);
        }
        game_frame(Engine_EntityPool(), i % 3 == 2 ? 34 : 33, near);
    }
    for (k = 0; k < 4; k++) Engine_HandleKey(hold[k], 0);
    game_report(map, frames, (float)frames / 30.0f, bound);
    game_end(Engine_EntityPool(), near);
}

/* ---- made for it ------------------------------------------------------------------------------- */

static void put(EntityPool *pool, int s, float x, float y, int model)
{
    Entity *e = &pool->slots[s];

    NetEntityDelta_Defaults(e);
    Entity_SetOrigin(e, x, y, 0.0f);
    Entity_SetRaw(e, ENTITY_O_FLAGS / 4u, ENTITY_FLAG_IN_USE | 4u);
    Entity_SetRaw(e, ENTITY_O_UNION_08 / 4u, (uint32_t)model);
}
static float x_of(int c, int s) { float o[3]; Entity_GetOrigin(&G.pool[c].slots[s], o); return o[0]; }

static void test_steps(void)
{
    static EntityPool pool;
    const float       near[3] = { 0, 0, 0 };
    Entity            e;
    int               i, between = 0, slid = 0, turned = 0, seen7 = 0, seen8 = 0;
    float             o[3], last = 0.0f;

    memset(&pool, 0, sizeof pool);
    game_begin(1, 0, 40, 10);
    put(&pool, 3, 0.0f, 0.0f, 7);
    put(&pool, 4, 100.0f, 0.0f, 9);
    put(&pool, 5, 0.0f, 0.0f, 9);
    for (i = 0; i < 40; i++) game_frame(&pool, 33, near);
    CHECK(x_of(0, 4) == 100.0f && Entity_GetInt(&G.pool[0].slots[3], 2) == 7);
    CHECK(NetStateClient_Newest(&G.client[0], 4, &e) == 1 && NetStateClient_Newest(&G.client[0], 6, &e) == 0);

    /* Stands for long, then goes on: it does not creep there from the start. */
    for (i = 0; i < 30; i++) {
        Entity_SetOrigin(&pool.slots[4], 100.0f + 6.0f * (float)(i + 1), 0.0f, 0.0f);
        game_frame(&pool, 33, near);
        if (i > 8) slid += fabsf(x_of(0, 4) - last - 6.0f) > 1.0f;
        last = x_of(0, 4);
    }
    CHECK(slid == 0);
    for (i = 0; i < 20; i++) game_frame(&pool, 33, near);
    CHECK(x_of(0, 4) == 280.0f);

    /* The slot is given to somebody else in the same frame: no way between the two. */
    put(&pool, 3, 500.0f, 0.0f, 8);
    NetStateHost_Born(&G.host, 3);
    /* And one that the scripts put elsewhere. */
    Entity_SetOrigin(&pool.slots[4], -900.0f, 0.0f, 0.0f);
    Entity_SetRaw(&pool.slots[4], ENTITY_O_FLAGS / 4u, ENTITY_FLAG_IN_USE | 0x08000000u);
    /* And one that turns over the seam: +170 degrees to -170, the short way. */
    Entity_SetFloat(&pool.slots[5], ENTITY_O_YAW / 4u, 2.96706f);
    for (i = 0; i < 40; i++) {
        if (i == 20) Entity_SetFloat(&pool.slots[5], ENTITY_O_YAW / 4u, -2.96706f);
        game_frame(&pool, 11, near);
        between += (x_of(0, 3) != 0.0f && x_of(0, 3) != 500.0f) || (x_of(0, 4) != 280.0f && x_of(0, 4) != -900.0f);
        seen7 += x_of(0, 3) == 0.0f && Entity_GetInt(&G.pool[0].slots[3], 2) == 7;
        seen8 += x_of(0, 3) == 500.0f && Entity_GetInt(&G.pool[0].slots[3], 2) == 8;
        turned += i > 25 && fabsf(Entity_GetFloat(&G.pool[0].slots[5], ENTITY_O_YAW / 4u)) < 2.9f;
    }
    CHECK(between == 0 && seen7 > 0 && seen8 > 0 && seen7 + seen8 == 40 && turned == 0);
    CHECK((Entity_GetRaw(&pool.slots[4], ENTITY_O_FLAGS / 4u) & 0x08000000u) == 0u);
    CHECK((Entity_GetRaw(&G.pool[0].slots[4], ENTITY_O_FLAGS / 4u) & 0x08000000u) == 0u);

    /* Gone, and nothing is left of it. */
    Entity_SetRaw(&pool.slots[3], ENTITY_O_FLAGS / 4u, 0u);
    for (i = 0; i < 20; i++) game_frame(&pool, 33, near);
    CHECK(!Entity_IsPresent(&G.pool[0].slots[3]) && NetStateClient_Newest(&G.client[0], 3, &e) == 0);

    /* A host whose frames are long and uneven, as an Old 3DS in a large level: still an even way. */
    for (i = 0; i < 200; i++) {
        const uint32_t step = 33u + rnd(3) * 17u;
        const float    is = x_of(0, 4), was = (float)G.client[0].shown;

        if (i == 60) { G.moving = 0; G.worst = 0.0f; }
        Entity_SetOrigin(&pool.slots[4], (float)(G.ms + step) * 0.3f, 0.0f, 0.0f);      /* 300 units a second */
        game_frame(&pool, step, near);
        slid += i > 60 && fabsf((x_of(0, 4) - is) - ((float)G.client[0].shown - was) * 0.3f) > 2.0f;
    }
    CHECK(slid == 0 && G.moving > 100 && G.worst < 16.0f);

    /* Nothing comes any more: what moves goes on for a tenth of a second and stands. */
    for (i = 0; i < 20; i++) { Entity_SetOrigin(&pool.slots[4], (float)i * 10.0f, 0.0f, 0.0f); game_frame(&pool, 33, near); }
    G.there[0].loss = 100;
    for (i = 20; i < 60; i++) { Entity_SetOrigin(&pool.slots[4], (float)i * 10.0f, 0.0f, 0.0f); game_frame(&pool, 33, near); }
    Entity_GetOrigin(&G.pool[0].slots[4], o);
    CHECK(o[0] > 200.0f && o[0] < 235.0f);
    G.there[0].loss = 0;
    game_end(&pool, near);
}

/* Four hundred actors that all move: far more than fits. The near ones are up to date, nobody is forgotten. */
static void test_crowd(void)
{
    static EntityPool pool;
    const float       near[3] = { 0, 0, 0 };
    double            a = 0.0, b = 0.0;
    int               i, s, never = 0, oldest = 0;

    memset(&pool, 0, sizeof pool);
    game_begin(1, 5, 40, 25);
    for (i = 0; i < 300; i++) {
        for (s = 0; s < 400; s++) {
            if (i == 0) put(&pool, s, 0.0f, 0.0f, s);
            Entity_SetOrigin(&pool.slots[s], (float)(s * 12) + 30.0f * sinf((float)(i + s) * 0.2f), (float)i, 0.0f);
            Entity_SetFloat(&pool.slots[s], ENTITY_O_YAW / 4u, (float)i * 0.1f);
        }
        game_frame(&pool, 33, near);
        if (i > 100)
            for (s = 0; s < 400; s++) {
                const int late = (int)(G.host.time - G.client[0].told[s]);

                if (s < 40) a += late; else if (s >= 360) b += late;
                if (late > oldest) oldest = late;
            }
    }
    for (s = 0; s < 400; s++) never += G.client[0].told[s] == 0u;
    printf("  a crowd of 400, all moving: %.1f kB/s; the 40 nearest are %.0f ms old, the 40 farthest %.0f, the oldest was %d\n",
           (double)G.there[0].bytes / 1000.0 / 9.9, a / (199.0 * 40.0), b / (199.0 * 40.0), oldest);
    CHECK(never == 0 && G.most == NET_STATE_DATAGRAMS && a < b && a / (199.0 * 40.0) < 150.0 && oldest < 4000);
    game_end(&pool, near);
}

/* Somebody joins later, the level changes, a client stops for longer than the ring. */
/* What the review of 2026-12-25 found (research/notes/verification/net-state.md, 1, 2, 3, 5). */
static void test_review(void)
{
    static EntityPool pool;
    const float       near[3] = { 0, 0, 0 };
    uint8_t           old[NET_STATE_BYTES], now[NET_STATE_BYTES];
    int               i, s, k, never = 0, oldest = 0, between = 0, size;
    uint32_t          shown, back = 0u;

    /* 140 with long records, all of them changing in every frame, and one at the other end of the world. */
    memset(&pool, 0, sizeof pool);
    game_begin(1, 0, 40, 10);
    for (i = 0; i < 300; i++) {
        for (s = 0; s < 141; s++) {
            if (i == 0) put(&pool, s, 0.0f, 0.0f, 1);
            Entity_SetOrigin(&pool.slots[s], s == 140 ? 32000.0f + (float)(i & 1) : (float)(i + s), s == 140 ? 32000.0f : 0.0f, (float)i);
            for (k = 0; k < 5; k++) Entity_SetFloat(&pool.slots[s], 0x178u / 4u + (unsigned)k, (float)(i * 5 + k + 1));
        }
        game_frame(&pool, 33, near);
        for (s = 0; i > 100 && s < 141; s++) if ((int)(G.host.time - G.client[0].told[s]) > oldest) oldest = (int)(G.host.time - G.client[0].told[s]);
    }
    for (s = 0; s < 141; s++) never += G.client[0].told[s] == 0u;
    printf("  141 with long records: the oldest was %d ms\n", oldest);
    CHECK(never == 0 && oldest < 5000);                 /* the one far away waits longest */

    /* Four times born again, and four jumps, while nothing arrives: the counters are where they were. */
    memset(&pool, 0, sizeof pool);
    game_begin(1, 0, 40, 10);
    put(&pool, 3, 0.0f, 0.0f, 7);
    put(&pool, 4, 0.0f, 0.0f, 9);
    for (i = 0; i < 40; i++) game_frame(&pool, 33, near);
    G.there[0].loss = 100;
    for (i = 0; i < 24; i++) {
        if (i % 6 == 0) {
            put(&pool, 3, 100.0f * (float)(i / 6 + 1), 0.0f, 8);
            NetStateHost_Born(&G.host, 3);
            Entity_SetOrigin(&pool.slots[4], 100.0f * (float)(i / 6 + 1), 0.0f, 0.0f);
            Entity_SetRaw(&pool.slots[4], ENTITY_O_FLAGS / 4u, ENTITY_FLAG_IN_USE | 0x08000000u);
        }
        game_frame(&pool, 33, near);
    }
    G.there[0].loss = 0;
    for (i = 0; i < 60; i++) {
        game_frame(&pool, 11, near);
        for (s = 3; s < 5; s++) between += x_of(0, s) != 0.0f && x_of(0, s) != 400.0f;
    }
    CHECK(between == 0 && x_of(0, 3) == 400.0f && x_of(0, 4) == 400.0f);

    /* A datagram of four seconds ago comes after its successor: the time that is drawn stays. */
    NetStateHost_Level(&G.host, 7);
    NetStateHost_Join(&G.host, 0);
    NetStateClient_Level(&G.client[0], 7);
    NetStateHost_Frame(&G.host, &pool, 6000u);
    NetStateHost_Begin(&G.host, 0, near, 0u);
    k = NetStateHost_Write(&G.host, 0, old);
    NetStateHost_Frame(&G.host, &pool, 10000u);
    NetStateHost_Begin(&G.host, 0, near, 0u);
    size = NetStateHost_Write(&G.host, 0, now);
    CHECK(k > 0 && size > 0 && NetStateClient_Read(&G.client[0], now, size, 1000u) == 1);
    shown = NetStateClient_Clock(&G.client[0], 1000u);
    (void)NetStateClient_Read(&G.client[0], old, k, 1010u);
    for (i = 0; i < 100; i++) {
        const uint32_t t = NetStateClient_Clock(&G.client[0], 1010u + (uint32_t)i * 10u);

        back += t < shown;
        shown = t;
    }
    CHECK(back == 0u && shown > 10500u);
}

static void test_come_and_go(void)
{
    static EntityPool pool;
    const float       near[3] = { 0, 0, 0 };
    int               i, s;

    memset(&pool, 0, sizeof pool);
    game_begin(2, 5, 40, 25);
    NetStateHost_Leave(&G.host, 1);
    for (s = 0; s < 300; s++) put(&pool, s, (float)s, 0.0f, s);
    for (i = 0; i < 200; i++) {
        for (s = 0; s < 30; s++) Entity_SetOrigin(&pool.slots[s], (float)(s + i), 0.0f, 0.0f);
        if (i == 60) { NetStateHost_Join(&G.host, 1); NetStateClient_Level(&G.client[1], 7); G.before[1] = 0u; }
        if (i == 100) G.back[1].loss = G.there[1].loss = 100;           /* four seconds in a tunnel */
        if (i == 199) G.back[1].loss = G.there[1].loss = 5;
        if (i == 150) Entity_SetRaw(&pool.slots[200], ENTITY_O_FLAGS / 4u, 0u);
        game_frame(&pool, 40, near);
    }
    game_end(&pool, near);
    NetStateHost_Level(&G.host, 8);
    G.ms = 0u;
    G.frames = 0;
    memset(G.past, 0, sizeof G.past);
    for (i = 0; i < 2; i++) { NetStateClient_Level(&G.client[i], 8); G.before[i] = 0u; for (s = 0; s < ENTITY_MAX_SLOTS; s++) NetEntityDelta_Defaults(&G.pool[i].slots[s]); }
    for (s = 0; s < 300; s++) Entity_SetRaw(&pool.slots[s], ENTITY_O_FLAGS / 4u, s < 20 ? ENTITY_FLAG_IN_USE : 0u);
    for (i = 0; i < 40; i++) game_frame(&pool, 33, near);
    game_end(&pool, near);                              /* what was still on its way from the old level did no harm */
}

/* ---- rubbish ------------------------------------------------------------------------------------- */

static int finite_pool(const EntityPool *p)
{
    static const unsigned at[] = { 0x68, 0x6c, 0x70, 0xa4, 0xa8, 0xac, 0xdc, 0xe0, 0xe4, 0x124, 0x128, 0x178, 0x17c, 0x180, 0x184, 0x188, 0x18c };
    size_t k;
    int    s;

    for (s = 0; s < ENTITY_MAX_SLOTS; s++)
        for (k = 0; k < sizeof at / sizeof at[0]; k++)
            if (!isfinite(Entity_GetFloat(&p->slots[s], at[k] / 4u))) return 0;
    return 1;
}

static void test_rubbish(void)
{
    static EntityPool     pool, seen;
    static NetStateClient c;
    static NetStateHost   h;
    static uint8_t        good[64][NET_STATE_BYTES];
    int                   size[64], i, k, n, taken = 0, one = 0, cuts = 0;
    const float           near[3] = { 0, 0, 0 };
    uint8_t               b[NET_STATE_BYTES + 8];
    NetMsgInput           in;
    uint32_t              own = 5000u;

    memset(&pool, 0, sizeof pool);
    game_begin(1, 0, 10, 0);
    for (i = 0; i < 64; i++) {
        for (k = 0; k < 40; k++) {
            put(&pool, k, (float)(i * k), (float)i, k);
            Entity_SetFloat(&pool.slots[k], 0x178u / 4u + (unsigned)(k % 5), (float)i + 0.5f);
        }
        if (i == 32) NetStateHost_Born(&G.host, 5);
        if (i == 40) Entity_SetRaw(&pool.slots[9], ENTITY_O_FLAGS / 4u, 0u);
        NetStateHost_Frame(&G.host, &pool, (uint32_t)(i + 1) * 33u);
        NetStateHost_Begin(&G.host, 0, near, 1u);
        size[i] = NetStateHost_Write(&G.host, 0, good[i]);
        if (i > 3) NetStateHost_Confirm(&G.host, 0, 7, (uint16_t)(i - 3), 0u, (uint32_t)(i + 1) * 33u);
    }
    /* Cut short anywhere, it is refused as a whole, unless it was cut between two actors. */
    for (n = 0; n <= size[0]; n++) {
        NetStateClient_Level(&c, 7);
        k = NetStateClient_Read(&c, good[0], n, own);
        cuts += k;
        if (!k) { int s, any = 0; for (s = 0; s < ENTITY_MAX_SLOTS; s++) any += c.count[s]; CHECK(any == 0); }
    }
    CHECK(cuts == 41);                  /* none, one, ... forty actors */
    NetStateClient_Level(&c, 7);
    CHECK(NetStateClient_Read(&c, good[0], size[0], own) == 1 && NetStateClient_Read(&c, good[0], size[0], own) == 0);
    CHECK(NetStateClient_Read(&c, good[2], size[2], own + 66u) == 1);
    NetStateClient_Level(&c, 7);        /* a difference from states this client never had */
    CHECK(NetStateClient_Read(&c, good[30], size[30], own) == 0 && c.refused == 1u);
    NetStateClient_Level(&c, 6);
    CHECK(NetStateClient_Read(&c, good[0], size[0], own) == 0 && c.refused == 0u);

    memset(&seen, 0, sizeof seen);
    NetStateClient_Level(&c, 7);
    for (i = 0; i < 300000; i++) {
        const int from = (i / 4) % 64;

        if (i % 5000 == 0) NetStateClient_Level(&c, 7);
        n = size[from];
        memcpy(b, good[from], (size_t)n);
        if (i % 4 != 0)
            for (k = 1 + (int)rnd(6); k > 0; k--) b[rnd(4) == 0 ? rnd((unsigned)n) : 12u + rnd((unsigned)n - 12u)] = (uint8_t)rnd(256);
        if (i % 7 == 0) n = (int)rnd((unsigned)n + 1u);
        if (i % 11 == 0) { for (k = 12; k < n; k++) b[k] = (uint8_t)rnd(256); }
        own += rnd(20);
        taken += NetStateClient_Read(&c, b, n, own);
        (void)NetStateClient_Clock(&c, own);
        if (i % 3 == 0) (void)NetStateClient_Show(&c, &seen);
        if (i % 1000 == 0) one += finite_pool(&seen);
    }
    printf("  300000 datagrams, most of them damaged: %d taken\n", taken);
    CHECK(one == 300 && taken > 1000 && taken < 200000);

    /* And the host with whatever a client can say. */
    NetStateHost_Level(&h, 1);
    NetStateHost_Join(&h, 2);
    for (i = 0; i < 200000; i++) {
        n = (int)rnd(120);
        for (k = 0; k < n; k++) b[k] = (uint8_t)rnd(256);
        b[0] = NETMSG_INPUT;
        if (i % 2 == 0) { b[2] &= 0x83; for (k = 13; k + 1 < n; k += 20) { b[k] &= 1; b[k + 1] = 0; } }
        if (n > 0 && NetMsg_ReadInput(b, n, &in)) {
            for (k = 0; k < in.commands * NETCMD_AXES; k++) if (!isfinite(in.command[k / NETCMD_AXES].axis[k % NETCMD_AXES])) CHECK(!"a number");
            NetStateHost_Confirm(&h, (int)rnd(12) - 2, (uint8_t)rnd(3), in.have, in.bits, rnd(100000));
        }
        if (i % 100 == 0) { NetStateHost_Frame(&h, &pool, (uint32_t)i); NetStateHost_Begin(&h, 2, near, 0u); while (NetStateHost_Write(&h, 2, b) > 0) ; }
    }
}

static void test_messages(void)
{
    uint8_t       b[NET_STATE_BYTES], bytes[NETMSG_EVENT_BYTES];
    NetMsgInput   i1, i2;
    NetMsgEvents  e1, e2;
    NetMsgHello   h1 = { 3, 0x12345678u, 2, "Slade" }, h2;
    NetMsgWelcome w1 = { 3, 0x9abcdef0u, 7 }, w2;
    NetMsgLevel   l1 = { 4, 0xffffffffu, 3, { 1.0f, 20.0f, 0.0f }, "KAW3" }, l2;
    NetMsgReady   r1 = { 9, 77u }, r2;
    NetMsgSay     s1, s2;
    int           n, k, cut = 0, i;

    memset(&i1, 0, sizeof i1);
    i1.epoch = 200; i1.have = 65535; i1.bits = 0x80000001u; i1.heard = 1; i1.number = 10; i1.commands = 3;
    for (k = 0; k < 3; k++) { i1.command[k].ms = (uint8_t)(20 + k); i1.command[k].axis[k * 4] = 1.1f * (float)(k + 1); i1.command[k].flags = k == 1 ? 0x80000000u : 0u; i1.command[k].impulse = (uint8_t)(k * 100); }
    n = NetMsg_WriteInput(b, &i1);
    CHECK(n > 0 && NetMsg_ReadInput(b, n, &i2) && memcmp(&i1, &i2, sizeof i1) == 0);
    for (k = 0; k < n; k++) cut += NetMsg_ReadInput(b, k, &i2);
    CHECK(cut == 0);
    i1.command[1].axis[2] = NAN;  CHECK(NetMsg_WriteInput(b, &i1) == 0);
    i1.command[1].axis[2] = 0.0f; i1.commands = NETMSG_COMMANDS + 1; CHECK(NetMsg_WriteInput(b, &i1) == 0);
    memset(&i1, 0, sizeof i1); i1.number = i1.commands = NETMSG_COMMANDS;           /* the longest one fits */
    for (k = 0; k < NETMSG_COMMANDS; k++) { i1.command[k].ms = 1; i1.command[k].impulse = 1; i1.command[k].flags = 1; for (i = 0; i < NETCMD_AXES; i++) i1.command[k].axis[i] = 1.0f; }
    n = NetMsg_WriteInput(b, &i1);
    CHECK(n > 200 && NetMsg_ReadInput(b, n, &i2) && memcmp(&i1, &i2, sizeof i1) == 0);

    for (k = 0; k < (int)sizeof bytes; k++) bytes[k] = (uint8_t)k;
    e1 = (NetMsgEvents){ 3, 1234u, (int)sizeof bytes, bytes };
    n = NetMsg_WriteEvents(b, &e1);
    CHECK(n == NET_STATE_BYTES && NetMsg_ReadEvents(b, n, &e2) && e2.epoch == 3 && e2.time == 1234u && e2.size == e1.size && memcmp(e2.bytes, bytes, sizeof bytes) == 0);
    e1.size++; CHECK(NetMsg_WriteEvents(b, &e1) == 0 && !NetMsg_ReadEvents(b, 6, &e2));
    e1.size = 4; e1.bytes = NULL; CHECK(NetMsg_WriteEvents(b, &e1) == 0);

#define ROUND(W, R, a, c, bad) do { n = W(b, &a); CHECK(n > 0 && R(b, n, &c) && memcmp(&a, &c, sizeof a) == 0); \
        for (k = 0; k < n; k++) { if (R(b, k, &c)) bad++; } \
        b[n] = 0; if (R(b, n + 1, &c)) bad++; b[0] ^= 0x40; if (R(b, n, &c)) bad++; } while (0)
    memset(l1.rule + 3, 0, sizeof l1.rule - 3 * sizeof l1.rule[0]);
    { NetMsgHello  t = h1; memset(&h1, 0, sizeof h1); h1.protocol = t.protocol; h1.scripts = t.scripts; h1.team = t.team; strcpy(h1.name, "Slade"); }
    { NetMsgWelcome t = w1; memset(&w1, 0, sizeof w1); w1.protocol = t.protocol; w1.scripts = t.scripts; w1.client = t.client; }
    { NetMsgLevel  t = l1; memset(&l1, 0, sizeof l1); l1.epoch = t.epoch; l1.map = t.map; l1.rules = 3; memcpy(l1.rule, t.rule, sizeof l1.rule); strcpy(l1.name, "KAW3"); }
    { NetMsgReady  t = r1; memset(&r1, 0, sizeof r1); r1.epoch = t.epoch; r1.map = t.map; }
    cut = 0;
    ROUND(NetMsg_WriteHello, NetMsg_ReadHello, h1, h2, cut);
    ROUND(NetMsg_WriteWelcome, NetMsg_ReadWelcome, w1, w2, cut);
    ROUND(NetMsg_WriteLevel, NetMsg_ReadLevel, l1, l2, cut);
    ROUND(NetMsg_WriteReady, NetMsg_ReadReady, r1, r2, cut);
    memset(&s1, 0, sizeof s1); s1.team = 1; strcpy(s1.text, "a; quit \"x\" %s %n");       /* plain letters, whatever they mean elsewhere */
    ROUND(NetMsg_WriteSay, NetMsg_ReadSay, s1, s2, cut);
    memset(s1.text, 'w', NETMSG_SAID - 1);                                          /* the longest one */
    ROUND(NetMsg_WriteSay, NetMsg_ReadSay, s1, s2, cut);
    CHECK(cut == 0);
    b[0] = NETMSG_SAY; b[1] = 0; memset(b + 2, 'w', NETMSG_SAID); b[2 + NETMSG_SAID] = 0;                   /* one letter more */
    CHECK(!NetMsg_ReadSay(b, 3 + NETMSG_SAID, &s2) && !NetMsg_ReadSay(b, 2 + NETMSG_SAID, &s2));
    memset(s1.text, 'w', NETMSG_SAID); CHECK(NetMsg_WriteSay(b, &s1) == 0);
    for (k = 1; k < 256; k++) {
        memset(&s1, 0, sizeof s1); strcpy(s1.text, "a.b"); s1.text[1] = (char)k;
        n = NetMsg_WriteSay(b, &s1);
        CHECK(NetMsg_ReadSay(b, n, &s2) == (k >= ' ' && k <= '~'));
    }
    strcpy(s1.text, "   "); n = NetMsg_WriteSay(b, &s1); CHECK(!NetMsg_ReadSay(b, n, &s2));
    s1.text[0] = '\0';      n = NetMsg_WriteSay(b, &s1); CHECK(!NetMsg_ReadSay(b, n, &s2));
    strcpy(s1.text, "a"); s1.team = 2; n = NetMsg_WriteSay(b, &s1); CHECK(!NetMsg_ReadSay(b, n, &s2));
    strcpy(l1.name, "..\\X");  n = NetMsg_WriteLevel(b, &l1); CHECK(!NetMsg_ReadLevel(b, n, &l2));      /* it becomes a path */
    strcpy(h1.name, "a\nb");   n = NetMsg_WriteHello(b, &h1); CHECK(!NetMsg_ReadHello(b, n, &h2));
    for (i = 0; i < 100000; i++) {
        n = 1 + (int)rnd(80);
        for (k = 0; k < n; k++) b[k] = (uint8_t)rnd(i % 2 == 0 ? 256 : 96);
        b[0] = (uint8_t)(1 + i % 7);
        (void)NetMsg_ReadInput(b, n, &i2); (void)NetMsg_ReadEvents(b, n, &e2); (void)NetMsg_ReadHello(b, n, &h2);
        (void)NetMsg_ReadWelcome(b, n, &w2); (void)NetMsg_ReadLevel(b, n, &l2); (void)NetMsg_ReadReady(b, n, &r2);
        b[0] = NETMSG_SAY; if (i % 3 != 0) b[1] &= 1;
        if (NetMsg_ReadSay(b, n, &s2)) CHECK(s2.team < 2 && strlen(s2.text) < NETMSG_SAID);
    }
}

int main(int argc, char **argv)
{
    static const int loss[3] = { 0, 5, 15 };
    int i, k;

    setvbuf(stdout, NULL, _IONBF, 0);
    printf("  a host holds %zu kB, a client %zu\n", sizeof(NetStateHost) / 1024, sizeof(NetStateClient) / 1024);
    CHECK(sizeof(NetStateHost) < 1500000u && sizeof(NetStateClient) < 300000u);
    test_messages();
    test_steps();
    test_crowd();
    test_review();
    test_come_and_go();
    test_rubbish();
    for (i = 3; i < argc; i++)
        for (k = 0; k < 3; k++)
            on_demo(argv[i], 1, loss[k], loss[k] == 15 ? 8.0f : 4.0f);
    if (argc > 2) {
        g_pack[0] = argv[1];
        g_pack[1] = argv[2];
        for (k = 0; k < 3; k++) on_level("MISSION", 1, loss[k], loss[k] == 15 ? 8.0f : 4.0f);
        on_level("PRISON", 1, 5, 4.0f);
        on_level("TRANSIT", CLIENTS, 5, 4.0f);
        on_level("MALL", CLIENTS, 5, 4.0f);
    }
    printf("net_state_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
