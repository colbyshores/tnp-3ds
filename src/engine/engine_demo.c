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

#include "audio/engine_audio.h"
#include "audio/net_effects_audio.h"
#include "clactors/clactors_entity.h"
#include "console/console.h"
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

    /* the client: actors at their wire offsets, then the CLACTORS image of them */
    EntityPool         client;
    NetEntityBaseline  base[ENTITY_MAX_SLOTS];
    NetDispatch        dispatch;
    NetEffects         effects;
    NetEffectsProvider provider;
    void             (*hudParticle)(void *ctx, const NetParticleEvent *ev);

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

static void client_reset(int withEffects)
{
    int i;

    memset(&D.client, 0, sizeof D.client);
    for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
        NetEntityDelta_Defaults(&D.client.slots[i]);
        NetBaseline_FromEntity(&D.base[i], &D.client.slots[i]);
    }
    NetDispatch_Init(&D.dispatch, &D.client, D.base);
    memset(&D.provider, 0, sizeof D.provider);
    if (withEffects) {
        Hud_Effects_CombineProvider(&EngineAudio_NetEffectsProvider, &D.provider);
        D.hudParticle = D.provider.particle;
        D.provider.particle = on_particle;
    }
    D.provider.activepulse = on_activepulse;
    NetEffects_Init(&D.effects, &D.provider, NULL);
    NetDemo_Rewind(&D.demo);
    D.clock = 0.0f;
    D.ended = 0;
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
    }
}

/* Actor index of the recorded player: fourth long of its PLAYERINFO entry (0x419f80,
 * case 0x31, stored at player +0xa4 and used as the camera's target in 0x414ff0). */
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

static void play_frame(int frame, float dt)
{
    static uint8_t fb[W * H];
    static Scene_Camera cam;
    ClactorsArray *cl = Engine_Clactors();
    EntityPool    *view = Engine_EntityPool();
    Scene_EntityStats stats;
    uint8_t       *dst = NULL;
    int            stride = 0, height = 0, slot, y, faces = 0;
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
    PAL_Input_Pump();
    EnginePlayers_Frame(dt);                  /* the centreprint countdown */
    Engine_UpdateSubsystems();

    if (PAL_Video_GetFramebuffer(&dst, &stride, &height) == PAL_OK && dst != NULL &&
        stride >= W && height >= H) {
        memset(fb, 0, sizeof fb);
        memset(&stats, 0, sizeof stats);
        if (slot >= 0) {
            PAL_FpuBeginRender();
            (void)Scene_RenderMapToIndex8Entities(Engine_Map(), W, H, fb, &faces, &cam, NULL, 0,
                                                  view, &stats);
            draw_particles(fb, &cam, dt);
            PAL_FpuEndRender();
        }
        draw_hud(fb);
        for (y = 0; y < H; y++)
            memcpy(dst + (size_t)y * (size_t)stride, fb + (size_t)y * W, W);
        if (frame % 150 == 0) {
            snprintf(line, sizeof line, "DEMO: t=%.2f live=%u drawn=%d faces=%d hp=%d "
                     "camera slot %d at %.0f,%.0f,%.0f yaw %.0f pitch %.0f",
                     (double)D.clock, (unsigned)view->liveCount, stats.drawn, faces,
                     D.dispatch.stat.health, slot, (double)cam.origin[0], (double)cam.origin[1],
                     (double)cam.origin[2], (double)cam.yawDeg, (double)cam.pitchDeg);
            PAL_Log(line);
        }
    }
    Engine_ApplyPalette(0);
    PAL_Video_Update();
    EngineScript_Present(frame);
    if (D.ended) {
        snprintf(line, sizeof line, "DEMO: end of the recording at %.2f s, %u messages, %d errors",
                 (double)D.clock, D.messages, D.errors);
        PAL_Log(line);
        Engine_RequestQuit();
    }
}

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
    if (next < 0.0f)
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

int EngineDemo_Option(int argc, char **argv, int *i)
{
    const char *flag = argv[*i], *path;
    size_t      len = 0;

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
    if (D.mode != MODE_NONE || PAL_FS_LoadFile(path, &D.file, &len) != PAL_OK)
        return -1;
    if (!NetDemo_Open(&D.demo, D.file, len)) {
        PAL_Log("DEMO: not a recording this game can play");
        return -1;
    }
    NetDemo_MapName(&D.demo, D.map, sizeof D.map);
    D.mode = option_is(flag, "--playdemo") ? MODE_PLAY : MODE_FOLLOW;
    return 1;
}

/* The level the recording's player came from. The stream does not say, but which start
 * spots exist depends on it (0x497ae0) and he stands on one of them in the first frame. */
static void follow_origin(void)
{
    const Map   *map = Engine_Map();
    const Entity *p;
    float        o[3], best = 64.0f * 64.0f;
    const char  *from = "";
    char         line[96];
    uint32_t     i;

    client_run(0.15f);
    if (recorded_player() < 0 || map == NULL)
        return;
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
}

int EngineDemo_Begin(void)
{
    char   line[128];
    size_t i;

    if (D.mode == MODE_NONE)
        return 0;
    for (i = 0; D.map[i] != '\0'; i++)
        if (D.map[i] >= 'a' && D.map[i] <= 'z')
            D.map[i] = (char)(D.map[i] - 'a' + 'A');
    client_reset(D.mode == MODE_PLAY);
    if (D.mode == MODE_FOLLOW) {               /* --map must name the same level */
        follow_origin();
        return 0;
    }
    if (D.map[0] == '\0' || !Engine_SwapMap(D.map)) {
        PAL_Log("DEMO: the recording's map cannot be loaded");
        D.ended = 1;
    }
    snprintf(line, sizeof line, "DEMO: playing %s, %lu bytes, server clock %.2f", D.map,
             (unsigned long)D.demo.len, (double)D.demo.startClock);
    PAL_Log(line);
    return 1;
}

int EngineDemo_Frame(int frame, float dt)
{
    if (D.mode == MODE_PLAY) {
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
    if (D.file != NULL)
        PAL_FS_FreeFile(D.file);
    D.stateOpen = 0;
    D.file = NULL;
    D.mode = MODE_NONE;
}
