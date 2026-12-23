/*
 * engine_demo.c — see engine_demo.h.
 *
 * Retail plays a recording as a client without a server: the VCR driver (0x44cb00) hands
 * out the next message once its time has passed, 0x419f80 handles it, and the view is the
 * record of the actor that carries the camera flag (0x414ff0). With the shipped cvars
 * (cl_SmoothCorrection 0, cl_DeadReckon 0) an actor is drawn exactly where the last delta
 * put it, so there is nothing to interpolate (0x416600).
 *
 * Provenance: spec-derived (GPL v2 posture), see engine_demo.h.
 */
#include "engine_demo.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "audio/audio.h"
#include "audio/engine_audio.h"
#include "audio/net_effects_audio.h"
#include "clactors/clactors_entity.h"
#include "config/config.h"
#include "console/console.h"
#include "engine_flic.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_script.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "hud/hud.h"
#include "hud/hud_effects.h"
#include "hud/hud_frames.h"
#include "net/demo.h"
#include "net/net_effects.h"
#include "render/particle.h"
#include "render/particle_color.h"
#include "render/render.h"
#include "render/view/view.h"
#include "scene/scene.h"
#include "world/world_effects.h"
#include "world/world_level.h"

#include "pal.h"

#define W 320
#define H 200
#define DEG 57.29577951308232f

enum { MODE_NONE, MODE_PLAY, MODE_FOLLOW };

static struct {
    int                mode;
    void              *file;
    NetDemo            demo;
    char               map[64];
    float              clock;            /* seconds since the start of the recording */
    int                ended;
    int                errors;
    unsigned           messages;
    int                queued;           /* part of the demo loop: the frame is the queue's */
    int                watched;          /* --playdemo without an end set from outside */
    const char        *path;             /* of --playdemo */
    int                levels;           /* NEWLEVEL messages seen */
    char               nextMap[64];      /* the last one names another level to go to */

    /* the client: actors at their wire offsets, then the CLACTORS image of them */
    EntityPool         client;
    NetEntityBaseline  base[ENTITY_MAX_SLOTS];
    NetDispatch        dispatch;
    NetEffects         effects;
    NetEffectsProvider provider;
    void             (*hudParticle)(void *ctx, const NetParticleEvent *ev);
    void             (*hudNewlevel)(void *ctx, const NetNewLevelEvent *ev);

    pal_file           state;
    int                stateOpen;
    double             stateClock;
} D;

/* ---- the client ---------------------------------------------------------- */

static void on_particle(void *ctx, const NetParticleEvent *ev)
{
    if (D.hudParticle != NULL)
        D.hudParticle(ctx, ev);
    if (Engine_Particles() != NULL)
        (void)Ren_ParticleSpawn(Engine_Particles(), ev->type0, ev->type1, ev->pos, ev->f,
                                ev->extraKind, ev->extra);
}

static void on_activepulse(void *ctx, const uint8_t *raw, int len)
{
    (void)ctx;
    if (len >= ENTITY_MAX_SLOTS / 8)
        (void)NetDispatch_ApplyActivePulse(&D.dispatch, raw);
}

static void upper(char *s)
{
    for (; *s != '\0'; s++)
        if (*s >= 'a' && *s <= 'z')
            *s = (char)(*s - 'a' + 'A');
}

/* The first one names the level that is loaded already. */
static void on_newlevel(void *ctx, const NetNewLevelEvent *ev)
{
    if (D.hudNewlevel != NULL)
        D.hudNewlevel(ctx, ev);
    if (D.levels++ > 0) {
        snprintf(D.nextMap, sizeof D.nextMap, "%s", ev->map);
        upper(D.nextMap);
    }
}

static void actors_reset(void)
{
    int i;

    memset(&D.client, 0, sizeof D.client);
    for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
        NetEntityDelta_Defaults(&D.client.slots[i]);
        NetBaseline_FromEntity(&D.base[i], &D.client.slots[i]);
    }
}

static void sounds_stop(void)
{
    int v;

    for (v = 0; v <= AUDIO_MAX_VOICES; v++)
        Audio_Stop(v);
}

/* 0x416fa0: everything of the old level goes, sounds and music too, then the map. */
static void next_level(void)
{
    char line[128];

    if (D.mode == MODE_PLAY) {
        memcpy(D.map, D.nextMap, sizeof D.map);
        actors_reset();
        sounds_stop();
        EnginePlayers_PlaySong(0);
        if (!EngineLevel_LoadForDemo(D.map)) {
            D.ended = 1;                /* retail leaves the game (0x44 to the server) */
            D.errors++;
        }
    } else {
        D.ended = 1;                    /* the simulation stays on the level it is given */
    }
    snprintf(line, sizeof line, "DEMO: the recording goes on to %s%s", D.nextMap,
             D.ended ? ", playback ends" : "");
    PAL_Log(line);
    D.nextMap[0] = '\0';
}

static void client_reset(int withEffects)
{
    actors_reset();
    NetDispatch_Init(&D.dispatch, &D.client, D.base);
    memset(&D.provider, 0, sizeof D.provider);
    if (withEffects) {
        Hud_Effects_CombineProvider(&EngineAudio_NetEffectsProvider, &D.provider);
        D.hudParticle = D.provider.particle;
        D.provider.particle = on_particle;
        D.hudNewlevel = D.provider.newlevel;
    }
    D.provider.activepulse = on_activepulse;
    D.provider.newlevel = on_newlevel;
    NetEffects_Init(&D.effects, &D.provider, NULL);
    NetDemo_Rewind(&D.demo);
    D.clock = 0.0f;
    D.ended = D.errors = D.levels = 0;
    D.messages = 0;
    D.nextMap[0] = '\0';
}

/* Handle every message whose time has come. */
static void client_run(float clock)
{
    NetDemoMessage m;

    while (!D.ended) {
        float         t = NetDemo_NextTime(&D.demo);
        NetDemoStatus st;
        if (t >= 0.0f && t > clock)
            return;
        st = NetDemo_Next(&D.demo, &m);
        if (st != NET_DEMO_OK) {
            D.ended = 1;
            D.errors += st != NET_DEMO_END;
            return;
        }
        D.messages++;
        if (NetDemo_Dispatch(&D.dispatch, &m) != NET_DISPATCH_OK)
            D.errors++;
        (void)NetEffects_Drain(&D.effects, &D.dispatch);
        if (m.type == 0x2a && D.mode == MODE_PLAY)
            EnginePlayers_PlaySong(D.dispatch.music);
        if (D.nextMap[0] != '\0')
            next_level();
        if (D.dispatch.kicked)          /* 0x21: retail ends the game and plays the next demo */
            D.ended = 1;
    }
}

/* Actor index of the recorded player: fourth long of its PLAYERINFO entry (0x419f80,
 * case 0x31, stored at player +0xa4 and used as the camera's target in 0x414ff0). The other
 * entry of the shipped recordings is the server's and has none. Retail finds its own entry by
 * its network id (0x44dc30), which a recording does not hold: of several players this takes
 * the first. */
static int recorded_player(void)
{
    int i;
    for (i = 0; i < D.dispatch.playerInfoCount; i++)
        if (D.dispatch.playerInfoC[i] > 0 && D.dispatch.playerInfoC[i] < ENTITY_MAX_SLOTS)
            return D.dispatch.playerInfoC[i];
    return -1;
}

/* ---- playback ------------------------------------------------------------- */

typedef struct Dots { Ren_DrawState *ds; float cx, cy; } Dots;

/* Same fill as the live frame's particle pass: solid boxes only, see engine_frame.c. */
static void draw_dot(void *user, const Ren_ParticleDraw *p)
{
    Dots *c = (Dots *)user;
    int   ink, y;

    if (p->blend != 0xff)
        return;
    if (Ren_ParticleColorIndex(p->effect, p->sprite, &ink) != 1)
        ink = 0x7e;
    for (y = (int)(p->top + c->cy); y <= (int)(p->bottom + c->cy); y++)
        Ren_DrawSolidSpan(c->ds, (int)(p->left + c->cx), (int)(p->right + c->cx), y, (uint8_t)ink);
}

static void draw_particles(uint8_t *fb, const Scene_Camera *cam, float dt)
{
    Ren_ParticlePool *pool = Engine_Particles();
    Ren_Camera        rc;
    Ren_View          view;
    Ren_Framebuffer   target;
    Ren_DrawState     ds;
    Dots              dots;

    if (pool == NULL)
        return;
    (void)Ren_ParticleThink(pool, dt);
    rc.origin = Ren_V3(cam->origin[0], cam->origin[1], cam->origin[2]);
    rc.yaw = cam->yawDeg / DEG;
    rc.pitch = cam->pitchDeg / DEG;
    rc.roll = cam->rollDeg / DEG;
    View_Setup(&view, W, H);
    View_SetCamera(&view, &rc, 2.0f * atanf(VIEW_DEFAULT_VP_FOV / (2.0f * VIEW_PIXEL_ASPECT_FIX)));
    Ren_FramebufferBind(&target, fb, W, W, H);
    Ren_DrawStateInit(&ds, &target);
    dots.ds = &ds;
    dots.cx = view.centreX;
    dots.cy = view.centreY;
    (void)Ren_ParticleDrawView(pool, &view, draw_dot, &dots);
}

static void draw_hud(uint8_t *fb)
{
    const NetStatState *ss = &D.dispatch.stat;
    Hud_State           st;

    memset(&st, 0, sizeof st);
    st.health = ss->health;
    st.ammo = NetStat_CurrentAmmo(ss);
    st.armor = NetStat_ArmorPieces(ss);
    st.armorMask = ss->stat7;
    st.weaponIndex = ss->currentWeaponIndex >= 0 ? ss->weaponList[ss->currentWeaponIndex] : -1;
    memcpy(st.stats, ss->stats, sizeof st.stats);
    Hud_Icons_SetStat(ss);
    Hud_Draw(fb, W, H, &st);
}

static void write_state(float time);

/* `log`: a line about what is seen. */
static int play_step(uint8_t *fb, float dt, int log)
{
    static Scene_Camera cam;
    ClactorsArray *cl = Engine_Clactors();
    EntityPool    *view = Engine_EntityPool();
    Scene_EntityStats stats;
    int            slot, faces = 0;
    char           line[200];

    D.clock += dt;
    client_run(D.clock);

    view->liveCount = 0;
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        Clactors_FromWire(cl, slot, &D.client.slots[slot]);
        Clactors_ToEntity(cl, slot, &view->slots[slot]);
        view->liveCount += (uint32_t)Entity_IsPresent(&view->slots[slot]);
    }
    if (D.stateOpen)
        write_state(D.clock);
    WorldEffects_Tick(0.0f);                  /* brushes follow their actors, nothing moves */
    Scene_SetAnimTime(D.clock);

    slot = Clactors_FindCameraSlot(cl);
    if (slot >= 0) {
        float o[3], a[3];
        Entity_GetOrigin(&view->slots[slot], o);
        Entity_GetAngles(&view->slots[slot], a);
        memcpy(cam.origin, o, sizeof o);
        cam.yawDeg = a[0] * DEG + 90.0f;      /* actor axes -> view, as engine_camera.c */
        cam.pitchDeg = a[1] * DEG - 90.0f;
        cam.rollDeg = a[2] * DEG;
        EngineAudio_SetListener(o[0], o[1], o[2], a[0]);
    }
    memset(fb, 0, W * H);
    memset(&stats, 0, sizeof stats);
    if (slot >= 0) {
        PAL_FpuBeginRender();
        (void)Scene_RenderMapToIndex8Entities(Engine_Map(), W, H, fb, &faces, &cam, NULL, 0,
                                              view, &stats);
        draw_particles(fb, &cam, dt);
        PAL_FpuEndRender();
    }
    draw_hud(fb);
    if (log) {
        snprintf(line, sizeof line, "DEMO: t=%.2f live=%u drawn=%d faces=%d hp=%d "
                 "camera slot %d at %.0f,%.0f,%.0f yaw %.0f pitch %.0f",
                 (double)D.clock, (unsigned)view->liveCount, stats.drawn, faces,
                 D.dispatch.stat.health, slot, (double)cam.origin[0], (double)cam.origin[1],
                 (double)cam.origin[2], (double)cam.yawDeg, (double)cam.pitchDeg);
        PAL_Log(line);
    }
    if (D.ended) {
        snprintf(line, sizeof line, "DEMO: end of the recording at %.2f s, %u messages, %d errors",
                 (double)D.clock, D.messages, D.errors);
        PAL_Log(line);
    }
    return !D.ended;
}

static void play_frame(int frame, float dt)
{
    static uint8_t fb[W * H];
    uint8_t       *dst = NULL;
    int            stride = 0, height = 0, y;

    PAL_Input_Pump();
    EnginePlayers_Frame(dt);                  /* the centreprint countdown */
    Engine_UpdateSubsystems();
    if (!play_step(fb, dt, frame % 150 == 0))
        Engine_RequestQuit();
    if (PAL_Video_GetFramebuffer(&dst, &stride, &height) == PAL_OK && dst != NULL &&
        stride >= W && height >= H)
        for (y = 0; y < H; y++)
            memcpy(dst + (size_t)y * (size_t)stride, fb + (size_t)y * W, W);
    Engine_ApplyPalette(0);
    PAL_Video_Update();
    EngineScript_Present(frame);
}

int EngineDemo_Draw(uint8_t *fb, float dt)
{
    return D.mode == MODE_PLAY && play_step(fb, dt > 0.1f ? 0.1f : dt, 0);
}

void EngineDemo_Skip(float seconds) { D.clock += seconds; }     /* 0x416170 */

/* ---- the port's simulation, stepped and carried by the recording ---------- */

/* Time of the first message after `t`, i.e. the recording's next frame. */
static float next_frame_time(float t)
{
    NetDemo        it = D.demo;
    NetDemoMessage m;

    for (;;) {
        float n = NetDemo_NextTime(&it);
        if (n < 0.0f)
            return -1.0f;
        if (n > t)
            return n;
        if (NetDemo_Next(&it, &m) != NET_DEMO_OK)
            return -1.0f;
    }
}

static void follow_frame(int frame, float dt)
{
    EntityPool   *pool = Engine_EntityPool();
    int           from, to;
    float         next;

    if (frame == 1) {                          /* this frame already has the old step */
        D.clock = 0.0f;
        client_run(0.0f);
    } else {
        D.clock += dt;
        client_run(D.clock + 0.0005f);
    }
    from = recorded_player();
    to = Engine_FindPlayerSlot();
    if (from >= 0 && to >= 0 && Entity_IsLive(pool, to) && Entity_IsPresent(&D.client.slots[from])) {
        const Entity *r = &D.client.slots[from];
        Entity       *e = Entity_At(pool, to);
        float         o[3];
        Entity_GetOrigin(r, o);
        Entity_SetOrigin(e, o[0], o[1], o[2]);
        Entity_SetVelocity(e, 0.0f, 0.0f, 0.0f);
        Entity_SetFloat(e, ENTITY_O_YAW / 4u, Entity_GetFloat(r, ENTITY_O_YAW / 4u));
        if (D.dispatch.stat.health > 0)
            Entity_SetHealth(e, D.dispatch.stat.health);
    }
    next = next_frame_time(D.clock + 0.0005f);
    if (next < 0.0f || D.ended)
        Engine_RequestQuit();
    else
        Engine_SetFixedStep((double)(next - D.clock));
}

/*
 * State file, little endian: "TNPSTAT1", u32 record bytes, then per frame
 *   float time, u32 n, n records: u16 slot, u16 live, the dwords of FIELDS
 * holding only the actors that changed since the frame before.
 */
static const uint16_t FIELDS[] = {
    ENTITY_O_ORIGIN_X, ENTITY_O_ORIGIN_Y, ENTITY_O_ORIGIN_Z, ENTITY_O_YAW, ENTITY_O_PITCH,
    ENTITY_O_ROLL, ENTITY_O_UNION_08, ENTITY_O_FLAGS, ENTITY_O_RADIUS, ENTITY_O_HEIGHT,
    ENTITY_O_E4, ENTITY_O_HSCALE, ENTITY_O_VSCALE, ENTITY_O_ANGLE_DIRTY, 0x170, 0x14c, 0x150,
    0x178, 0x17c, 0x180, 0x184, 0x188, 0x18c, ENTITY_O_1B8_I16, ENTITY_O_STATE, ENTITY_O_HEALTH,
    ENTITY_O_KV_INDEX, 0x60 /* think routine */
};
#define FIELD_N    (sizeof FIELDS / sizeof FIELDS[0])
#define RECORD_LEN (4u + 4u * FIELD_N)

static void write_state(float time)
{
    static uint8_t prev[ENTITY_MAX_SLOTS][RECORD_LEN], out[8 + ENTITY_MAX_SLOTS * RECORD_LEN];
    EntityPool *pool = Engine_EntityPool();
    uint32_t    n = 0;
    size_t      len = 8, f;
    int         s;

    for (s = 0; s < ENTITY_MAX_SLOTS; s++) {
        const Entity *e = &pool->slots[s];
        uint16_t      head[2] = { (uint16_t)s, (uint16_t)(Entity_IsPresent(e) != 0) };
        uint8_t       rec[RECORD_LEN];
        memset(rec, 0, sizeof rec);
        memcpy(rec, head, 4);
        for (f = 0; head[1] && f < FIELD_N; f++)
            memcpy(rec + 4 + 4 * f, e->bytes + FIELDS[f], 4);
        if (memcmp(rec, prev[s], RECORD_LEN) == 0 || (!head[1] && prev[s][2] == 0))
            continue;
        memcpy(prev[s], rec, RECORD_LEN);
        memcpy(out + len, rec, RECORD_LEN);
        len += RECORD_LEN;
        n++;
    }
    memcpy(out, &time, 4);
    memcpy(out + 4, &n, 4);
    (void)PAL_FS_Write(D.state, out, len);
}

/* ---- wiring ---------------------------------------------------------------- */

static int option_is(const char *a, const char *b) { return strcmp(a, b) == 0; }

static void file_close(void)
{
    if (D.file != NULL)
        PAL_FS_FreeFile(D.file);
    D.file = NULL;
    D.mode = MODE_NONE;
}

static int file_open(const char *path, int mode)
{
    size_t len = 0;

    if (D.mode != MODE_NONE || PAL_FS_LoadFile(path, &D.file, &len) != PAL_OK)
        return 0;
    if (!NetDemo_Open(&D.demo, D.file, len)) {
        PAL_Log("DEMO: not a recording this game can play");
        file_close();
        return 0;
    }
    NetDemo_MapName(&D.demo, D.map, sizeof D.map);
    upper(D.map);
    D.mode = mode;
    return 1;
}

static int play_begin(void)
{
    char line[128];

    client_reset(1);
    if (D.map[0] == '\0' || !EngineLevel_LoadForDemo(D.map)) {
        PAL_Log("DEMO: the recording's map cannot be loaded");
        D.ended = 1;
    }
    snprintf(line, sizeof line, "DEMO: playing %s, %lu bytes, server clock %.2f", D.map,
             (unsigned long)D.demo.len, (double)D.demo.startClock);
    PAL_Log(line);
    return !D.ended;
}

int EngineDemo_Play(const char *path)
{
    if (!file_open(path, MODE_PLAY))
        return 0;
    D.queued = 1;
    if (play_begin())
        return 1;
    EngineDemo_Stop();
    return 0;
}

/* What playback wrote outside this file. The map stays; whoever starts a game replaces it
 * together with the actors, their scripts and the grids (Engine_SwapMap). */
void EngineDemo_Stop(void)
{
    if (D.mode != MODE_PLAY)
        return;
    file_close();
    D.queued = 0;
    sounds_stop();
    EnginePlayers_PlaySong(0);
    Hud_Icons_SetStat(NULL);
    client_reset(0);
    memset(&D.dispatch, 0, sizeof D.dispatch);
    if (Engine_EntityPool() != NULL) {
        EntityPool_Init(Engine_EntityPool());
        Clactors_Init(Engine_Clactors());
    }
    if (Engine_Particles() != NULL)
        Ren_ParticleInit(Engine_Particles());
    Hud_Effects_Reset();
}

int EngineDemo_Watched(void) { return D.watched; }

const NetStatState *EngineDemo_Stat(void)
{
    return D.mode == MODE_PLAY ? &D.dispatch.stat : NULL;
}

int EngineDemo_Option(int argc, char **argv, int *i)
{
    const char *flag = argv[*i], *path;
    int         k;

    if (!option_is(flag, "--playdemo") && !option_is(flag, "--demo-follow") &&
        !option_is(flag, "--demo-state"))
        return 0;
    if (*i + 1 >= argc)
        return -1;
    path = argv[++*i];
    if (option_is(flag, "--demo-state")) {
        uint32_t rec = (uint32_t)RECORD_LEN;
        if (PAL_FS_OpenMode(path, &D.state, NULL, PAL_FS_WRITE) != PAL_OK)
            return -1;
        D.stateOpen = 1;
        (void)PAL_FS_Write(D.state, "TNPSTAT1", 8);
        (void)PAL_FS_Write(D.state, &rec, 4);
        return 1;
    }
    if (!file_open(path, option_is(flag, "--playdemo") ? MODE_PLAY : MODE_FOLLOW))
        return -1;
    D.path = path;
    D.watched = D.mode == MODE_PLAY && Config_Get()->user_settings;
    for (k = 1; k < argc; k++)
        if (option_is(argv[k], "--frames") || option_is(argv[k], "--demo-state"))
            D.watched = 0;
    return 1;
}

/* The level the recording's player came from. The stream does not say, but which start
 * spots exist depends on it (0x497ae0) and he stands on one of them in the first frame.
 * 0 = the recording cannot be followed; it is rewound in either case. */
static int follow_origin(void)
{
    const Map   *map = Engine_Map();
    const Entity *p;
    float        o[3], best = 64.0f * 64.0f;
    const char  *from = "";
    char         line[96];
    char         here[WORLD_LEVEL_NAME], there[WORLD_LEVEL_NAME];
    uint32_t     i;

    World_LevelNameFromPath(Config_Get()->map_name, here);
    World_LevelNameFromPath(D.map, there);
    if (map == NULL || !EngineLevel_SameName(here, there)) {
        snprintf(line, sizeof line, "DEMO: the recording is of %s, not of the --map %s", there, here);
        PAL_Log(line);
        return 0;
    }
    /* Which actor he is and where that stands may come in different messages. */
    while (recorded_player() < 0 || !Entity_IsPresent(&D.client.slots[recorded_player()])) {
        const float next = NetDemo_NextTime(&D.demo);

        if (next < 0.0f || D.ended) {
            PAL_Log("DEMO: no player in the recording");
            client_reset(0);
            return 0;
        }
        client_run(next);
    }
    p = &D.client.slots[recorded_player()];
    Entity_GetOrigin(p, o);
    for (i = 0; i < map->worldActorCount; i++) {
        const MapWorldActor  *wa = &map->worldActors[i];
        const MapKeyValuePair *type = Map_FindKey(map, i, "actortype");
        const MapKeyValuePair *key = Map_FindKey(map, i, "fromlevel");
        float dx = wa->origin[0] - o[0], dy = wa->origin[1] - o[1], dz = wa->origin[2] - o[2];
        if (type == NULL || key == NULL || !EngineLevel_SameName(type->value, "startspot") ||
            dx * dx + dy * dy + dz * dz >= best)
            continue;
        best = dx * dx + dy * dy + dz * dz;
        from = key->value;
    }
    snprintf(line, sizeof line, "DEMO: following %s, arriving from '%.32s'", D.map, from);
    PAL_Log(line);
    Engine_SetFromLevel(from);
    /* Recruit: the recorded mounted guns turn at 0.52 rad/s, which is what
     * Skill_GetCannonTurnSpeed returns for skill 0 only (0.79, 1.57, 6.28 above it). */
    (void)Console_AddVariable("rule_skill", 0.0f, 0.0f, 3.0f, 0, NULL, NULL);
    if (Console_FindVariable("rule_skill") != NULL)
        (void)Console_SetFloat(Console_FindVariable("rule_skill"), 0.0f);
    client_reset(0);
    return 1;
}

int EngineDemo_Begin(void)
{
    if (D.mode == MODE_NONE)
        return 0;
    if (D.mode == MODE_FOLLOW) {
        client_reset(0);
        if (!follow_origin())
            Engine_RequestQuit();
        return 0;
    }
    if (D.watched) {                           /* the queue plays it, the demo loop follows */
        file_close();
        EngineLevel_LeaveGame(1);
        Engine_FlicWatch(D.path);
        return 1;
    }
    (void)play_begin();
    return 1;
}

int EngineDemo_Frame(int frame, float dt)
{
    if (D.mode == MODE_PLAY && !D.queued) {
        play_frame(frame, dt > 0.1f ? 0.1f : dt);
        return 1;
    }
    if (D.stateOpen) {                         /* the frame before this one, complete */
        write_state((float)D.stateClock);
        D.stateClock += (double)dt;
    }
    if (D.mode == MODE_FOLLOW)
        follow_frame(frame, dt);
    return 0;
}

void EngineDemo_Shutdown(void)
{
    if (D.stateOpen)
        PAL_FS_Close(D.state);
    D.stateOpen = 0;
    file_close();
}
