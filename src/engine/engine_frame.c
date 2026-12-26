/*
 * engine_frame.c — one frame of the game, VP_Frame 0x480a10.
 *
 * Phase sequence and names are taken from the decompiled frame loop
 * reconstruction in research/notes/analysis/renderer.md §2 (profile markers
 * FUN_004493d0("...") reveal the intended phase names: "DemoCmds", "Input",
 * "CL_Update", "SV_Update", "Before Render", "Before Blit", "AfterBlit").
 * Phases that another module covers are empty here and say which. The original prints
 * "%2.2f fps %u/%u/%u  S: %3u L: %3d" behind a display flag (_DAT_006914bc); the "frame"
 * line in the log stands for it.
 *
 * Platform effects in this file go through pal.h ONLY: PAL_Time_Seconds,
 * PAL_Input_Pump, PAL_Video_GetFramebuffer, PAL_Video_Update, PAL_Log (and the
 * PAL FPU bracket around the render span). PAL_Input_Pump and PAL_Video_Update
 * are init-guarded no-ops until their subsystems call PAL_Input_Init /
 * PAL_Video_Init, so the loop is headless-safe.
 *
 * CAMERA. With the game's scripts loaded the camera is their actor: engine_camera.c spawns
 * it, runs `CameraUpdatePosition` on it every frame, and phase_render takes origin and
 * angles from it (EngineCamera_View). The older formula in this file (camera_follow_step,
 * camera_actor_step) stands in only while there is no camera actor, that is without
 * SCRIPTS.RPC. It does not take over when the service faults: the camera then keeps its last
 * pose, and the fault is in the SCRIPTS: line at exit.
 *
 * CLOCKS. Retail has three, and what reads which one matters while the game stands still:
 *   0x6bc64c  game time: the clamped frame times added up at the top of 0x480a10, except
 *             while the server is paused (0x6c1978: the menu, help, a lost focus) or an exit
 *             is being chosen (0x6c1748 is 2 or 3). Scripts, thinks, animation cursors, the
 *             pulse of sprites (0x491674). A save stores it (0x472500). Here: World_Time().
 *   0x6c0e6c  real time since the program started. The PDD (0x4204e0, 0x42066f, 0x420860),
 *             the menus and the centreprint, so their markers blink on while the game
 *             stands still. Here: Engine_TotalTime().
 *   0x6b82a4  clamped frame times added up in R_RenderFrame (0x486a67), paused or not: the
 *             liquids. Here: phase_render, Scene_RunPictures().
 * Loading resets none of them; the frame after it counts 0.1 s of game time.
 *
 * Provenance: spec-derived (GPL v2 posture), see engine_frame.h.
 */
#include "engine_flic.h"
#include "engine_frame.h"
#include "engine_bots.h"
#include "engine_camera.h"
#include "engine_chat.h"
#include "engine_demo.h"
#include "engine_level.h"
#include "engine_net.h"
#include "engine_players.h"
#include "engine_prof.h"
#include "engine_script.h"
#include "engine_second.h"
#include "engine_subsystems.h"
#include "engine_update.h"
#include "world/world_effects.h"
#include "world/world.h"
#include "gpu/gpu_scene.h"
#include "scene/scene.h"
#include "entity/entity.h"
#include "input/input.h"
#include "hud/hud.h"
#include "hud/hud_player.h"
#include "net/stat.h"
#include "menu/menu.h"
#include "audio/engine_audio.h"
#include "console/console.h"
#include "console/ui.h"
#include "trace/trace.h"
#include "camera/camera.h"
#include "clactors/clactors.h"
#include "clactors/clactors_entity.h"
#include "render/render.h"
#include "render/particle.h"
#include "render/view/view.h"
#include "render/video_sink.h"

#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    double last_time;   /* clock at previous Engine_Frame entry          */
    double frame_time;  /* DAT_006bc684 analogue: seconds this frame     */
    double total_time;  /* 0x6c0e6c: real time, not game time (CLOCKS above) */
    long   frame_count;
    /* Per-frame render counters, DAT_006b61cc (faces visited),
     * DAT_006b61d4 (faces drawn), DAT_006b73bc (spans drawn),
     * DAT_006bc60c (MungeTexture calls). Reset every frame like the
     * original does between "Before Render" and R_RenderFrame. */
    unsigned long faces_visited;
    unsigned long faces_drawn;
    unsigned long spans_drawn;
    unsigned long texture_munges;
} engine_frame_state_t;

static engine_frame_state_t fr;
static int g_player_trace;
/* The "frame" line of every frame. A console build turns it off; --profile and
 * --trace-player turn it on again. */
#ifndef ENGINE_FRAME_LOG
#define ENGINE_FRAME_LOG 1
#endif
static int g_frame_log = ENGINE_FRAME_LOG;
static int g_quit_requested;
static int g_menu_skill = -1;
static int g_console_was_open;

/* Screen Size presentation state (FUN_00486670 :116309-116330). The animated
 * render scale (DAT_006b81e4 analogue) eases toward the Screen Size target at the
 * menu nudge (DAT_006b8068); the frame owns both because the scene sink stores the
 * target and the menu-set nudge but never clears the nudge. screen_scale_step()
 * (defined below) advances them once per frame; phase_input seeds the nudge when
 * the menu adjusts Screen Size. */
static float g_screen_animated = 1.0f;   /* DAT_006b81e4 analogue */
static float g_screen_nudge    = 0.0f;   /* DAT_006b8068 analogue (frame-owned) */

/* --- follow-camera POSITION wiring (camera/camera.h) -------------------- */
/*
 * Live wiring of the recovered shipping follow POSITION (camera-pcode.md §7).
 * camera_follow_step() advances the spring exactly once per frame (post world
 * tick) and caches the eye ORIGIN; the renderer and the audio listener both read
 * that cached origin so they agree. The eye ANGLES are untouched here.
 */
#define FRAME_CAMERA_HEIGHT_PRESET CAMERA_HEIGHT_384 /* retail default (camera.md §3, decomp 19165) */
/*
 * momentumMax (camera-pcode.md §4.2 slew threshold `speed < momentumMax/2`) is
 * the pcode global nat[12] `a_momentummax`. Its default IS pinned: the engine
 * registers it at FUN_00401170 (decomp line 99) `FUN_0042f910(&DAT_006e9600,
 * "a_momentummax", 0x43960000, 0)` = 300.0f (0x43960000 decodes to 300.0; the
 * same float is pinned as PHYS_PH_SLOPESLIDE_DEFAULT in physics.h:256). The port
 * registers no live cvar for it (physics treats it as a dead cvar, physics.h:271-
 * 275), so the camera uses the pinned default. Retail could override the nat via
 * config, but no override is pinned, so the recorded default is used verbatim.
 */
#define FRAME_CAMERA_MOMENTUM_MAX  CAMERA_MOMENTUM_MAX_DEFAULT

static CameraFollowState g_cam_follow;   /* persistent spring state        */
static int   g_cam_follow_ready;         /* spring seeded from a live pose */
static float g_cam_origin[3];            /* last follow eye origin         */
static int   g_cam_origin_ready;         /* g_cam_origin is valid          */

/* --- follow-camera VIEW-ANGLE wiring (camera/camera.h) ---------------- */
/*
 * Live wiring of the pinned view-angle transport (camera-escalation.md §B). The
 * camera actor's entity angles (pitch +0xa8, yaw +0xa4) are produced by the
 * synthesized source (FUN_0046f1b0's constant-rate slew toward the pcode
 * destinations tilt / player yaw - pi/2), mirrored into the console player's
 * CLACTORS record (+0x10 / +0x0c), and read back by the renderer via COPY_ONLY
 * (view pitch = record pitch - 90). The rendered yaw/FOV are untouched.
 */
static CameraAngleState g_cam_angle;     /* camera actor entity angle state */
static int   g_cam_angle_ready;          /* camera actor live + record seeded */
static int   g_cam_slot = -1;            /* dedicated camera-actor CLACTORS slot */
static float g_cam_view_pitch_deg = -65.0f;  /* camera-actor source pitch     */
static float g_cam_view_pitch_applied = -65.0f; /* pitch actually applied to view */
static float g_cam_tilt_deg = CAMERA_TILT_DEFAULT_DEG; /* last look-down tilt */

/* Fill `rig` from the live player (or the pinned spawn fallback) and report
 * whether a live player backed it. The rig carries the player origin + yaw that
 * Scene_FollowCamera turns into the view ANGLES (fixed tilt + player yaw); the
 * follow spring owns the eye POSITION. */
static int camera_build_rig(Scene_FollowRig *rig)
{
    EntityPool *pool = Engine_EntityPool();
    int         slot = Engine_FindPlayerSlot();

    rig->boom   = SCENE_FOLLOW_BOOM_DEFAULT;
    rig->height = SCENE_FOLLOW_HEIGHT_DEFAULT;
    if (pool != NULL && slot >= 0 && Entity_IsLive(pool, slot)) {
        const Entity *e = Entity_ConstAt(pool, slot);
        float o[3], a[3];
        Entity_GetOrigin(e, o);
        Entity_GetAngles(e, a);
        rig->playerOrigin[0] = o[0];
        rig->playerOrigin[1] = o[1];
        rig->playerOrigin[2] = o[2];
        rig->playerYawDeg    = a[0] * 57.29577951308232f;   /* entity angles are radians */
        return 1;
    }
    rig->playerOrigin[0] = SCENE_SPAWN_X;
    rig->playerOrigin[1] = SCENE_SPAWN_Y;
    rig->playerOrigin[2] = SCENE_SPAWN_Z;
    rig->playerYawDeg    = SCENE_SPAWN_YAW_DEG;
    return 0;
}

/*
 * Advance the recovered follow-camera POSITION spring once per frame and cache
 * the eye origin. This is the live wiring of the pinned position subset of
 * `CameraUpdatePosition` (camera-pcode.md §7): desired XY = player XY, desired Z
 * = player.z + preset + adjust (floor-clamped), Z/XY springs with snap-on-reach,
 * then the engine integrator pos += vel*dt (camera.h caller contract).
 *
 * The eye ANGLES are NOT touched here — see the file-header bridge disclosure.
 */
static void camera_follow_step(void)
{
    EntityPool         *pool = Engine_EntityPool();
    int                 slot = Engine_FindPlayerSlot();
    float               dt   = (float)Engine_FrameTime();
    if (!(dt >= 0.0f))
        dt = 0.0f;                       /* no backward/NaN time */
    if (dt > 0.1f)
        dt = 0.1f;                       /* PORT: clamp spikes; retail clamp unpinned */
    const Entity       *e;
    CameraFollowTarget  t;
    CameraFollowParams  p;
    float               o[3], v[3];

    if (pool == NULL || slot < 0 || !Entity_IsLive(pool, slot)) {
        g_cam_follow_ready = 0;
        g_cam_origin_ready = 0;
        return;
    }
    e = Entity_ConstAt(pool, slot);
    Entity_GetOrigin(e, o);
    Entity_GetVelocity(e, v);

    /* Seed the spring from the calibrated overhead pose the first time a live
     * player appears, so the follow starts on the overhead camera rather than
     * springing up from the world origin. */
    if (!g_cam_follow_ready) {
        Scene_FollowRig rig;
        Scene_Camera    seed;
        camera_build_rig(&rig);
        Scene_FollowCamera(&seed, &rig);
        g_cam_follow.pos.x = seed.origin[0];
        g_cam_follow.pos.y = seed.origin[1];
        g_cam_follow.pos.z = seed.origin[2];
        g_cam_follow.vel.x = g_cam_follow.vel.y = g_cam_follow.vel.z = 0.0f;
        g_cam_follow_ready = 1;
    }

    t.pos.x = o[0]; t.pos.y = o[1]; t.pos.z = o[2];
    t.height = Entity_GetFloat(e, 56);   /* member[56] collider height (+0xe0) */
    t.radius = Entity_GetFloat(e, 55);   /* member[55] collider radius (+0xdc) */
    t.speed  = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    t.vel.x  = v[0]; t.vel.y = v[1]; t.vel.z = v[2];

    p.heightPreset = FRAME_CAMERA_HEIGHT_PRESET;
    p.heightAdjust = 0.0f;               /* adj rule is V-pinned (pitch<0 -> -64);
                                            the port has no live pitch source yet */
    p.momentumMax  = FRAME_CAMERA_MOMENTUM_MAX;
    p.dt           = dt;

    /* Retail order: the actor tick integrates the PREVIOUS frame's velocity,
     * then CameraUpdatePosition sets the new velocity (and snaps position).
     * Consuming the new velocity in the same frame would lead retail by one
     * step. */
    g_cam_follow.pos.x += g_cam_follow.vel.x * dt;
    g_cam_follow.pos.y += g_cam_follow.vel.y * dt;
    g_cam_follow.pos.z += g_cam_follow.vel.z * dt;

    Camera_Follow(&g_cam_follow, &t, &p);

    g_cam_origin[0] = g_cam_follow.pos.x;
    g_cam_origin[1] = g_cam_follow.pos.y;
    g_cam_origin[2] = g_cam_follow.pos.z;
    g_cam_origin_ready = 1;
}

/*
 * Run the camera actor once per frame: produce its entity angles (the synthesized
 * source — FUN_0046f1b0's constant-rate slew toward the pcode destinations
 * self[52] = look-down tilt, self[54] = player yaw - pi/2), then write them into
 * the camera actor's OWN CLACTORS record (+0x10 pitch / +0x0c yaw), flagged
 * present|camera. That is the entity->CLACTORS hop (SV_WriteEntityDelta mask
 * 0x40/0x80 -> CL_ReadEntityDelta -> record +0x10/+0x0c, camera-escalation.md §B)
 * landing on the camera entity's record: retail gives the camera a separate entity
 * (CAM_Init) whose record COPY_ONLY selects by the camera flag (decomp 0x414ff0 (snapshot 19135-19148)).
 * The port spawns a dedicated camera entity and uses its CLACTORS slot as that
 * record (camera_entity_spawn) instead of overwriting the console
 * player's record. The renderer reads the camera record back via COPY_ONLY
 * (phase_render).
 *
 * The rendered YAW is NOT re-derived here: the port's renderer consumes view yaw =
 * player yaw (Scene_FollowCamera), which is the port-convention equivalent of the
 * retail entity-yaw value (player yaw - pi/2). The -pi/2 is a pre-existing
 * convention offset (camera-angles.md §2); applying the raw entity yaw would
 * rotate the render. The entity yaw is still transported into the record for
 * state/trace.
 *
 * The port has no live player-pitch source (input writes yaw only), so the tilt
 * holds at CameraTilt (25) and the view pitch holds at -65; the +7/-10 delta and
 * the slew transient activate only if a pitch source is added.
 */
/* Phase: retail calls FUN_0046f1b0 in the actor tick BEFORE the camera service
 * writes the next destinations; this runs after the position follow and computes
 * the destination from the current player angle. During a destination transient it
 * leads retail by one frame (dormant while pitch is 0/constant). */

/*
 * Reserve a CLACTORS slot for the camera actor's own render record. Retail gives
 * the camera a SEPARATE entity (CAM_Init 0x414e90, decomp 19146-19154) whose
 * CLACTORS record is flagged present|camera and read by COPY_ONLY; the camera
 * entity index is dynamic (Actor_Create), not a pinned constant. The port has no
 * camera entity in its pool, so it spawns one; its live slot is excluded from
 * a live entity) as the camera actor's record. Scans high-to-low so the low slots
 * the entity allocator favours stay free. Returns -1 only if every slot is live.
 */
/* Spawn the port's camera actor as a real entity, matching CAM_Init's separate
 * camera entity (0x414e90). A real live slot keeps Clactors_SyncAll from clearing
 * the record and prevents the entity allocator from reusing the record index.
 * The camera entity is flagged +0x11c bit30 and carries the synthesized angles;
 * its CLACTORS record is flagged present|camera and read COPY_ONLY by the view. */
static int camera_entity_spawn(EntityPool *pool, const Entity *player)
{
    int s;
    Entity *ce;
    ClactorsArray *cl;

    if (pool == NULL)
        return -1;
    s = Entity_Spawn(pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    if (s < 0) {
        PAL_Log("CAM: camera entity spawn failed; synthesized view fallback");
        return -1;
    }
    ce = Entity_At(pool, s);
    if (ce == NULL) {
        PAL_Log("CAM: camera entity slot invalid; synthesized view fallback");
        return -1;
    }
    Entity_OrFlags(ce, 0x40000000u);          /* camera flag (+0x11c bit30) */
    if (player != NULL) {
        float o[3];
        Entity_GetOrigin(player, o);
        Entity_SetOrigin(ce, o[0], o[1], o[2]);
    }
    Entity_SetInt(ce, 0x08 / 4u, 0);          /* no sprite model */
    cl = Engine_Clactors();
    if (cl != NULL)
        Clactors_SyncEntity(cl, ce, s);       /* mirror camera flag, keep record */
    PAL_Log("CAM: camera actor entity created");
    return s;
}

static void camera_actor_step(void)
{
    EntityPool       *pool = Engine_EntityPool();
    int               slot = Engine_FindPlayerSlot();
    float             dt   = (float)Engine_FrameTime();
    const Entity     *e;
    float             a[3];
    CameraAngleInput  in;
    ClactorsArray    *cl;

    if (!(dt >= 0.0f))
        dt = 0.0f;                       /* no backward/NaN time */
    if (dt > 0.1f)
        dt = 0.1f;                       /* PORT: clamp spikes; retail clamp unpinned */

    if (pool == NULL || slot < 0 || !Entity_IsLive(pool, slot)) {
        g_cam_angle_ready = 0;
        return;
    }
    e = Entity_ConstAt(pool, slot);
    Entity_GetAngles(e, a);              /* {yaw +0xa4, pitch +0xa8, roll +0xac} rad */

    in.playerPitchRad = a[1];            /* member[42] +0xa8: sign selects tilt delta */
    in.playerYawRad   = a[0];            /* member[41] +0xa4 */
    in.cameraTiltDeg  = CAMERA_TILT_DEFAULT_DEG;
    in.pitchRate      = CAMERA_PITCH_SLEW_RATE;
    in.yawRate        = CAMERA_YAW_SLEW_RATE;
    in.dt             = dt;

    g_cam_tilt_deg = Camera_LookDownTiltDeg(in.playerPitchRad, in.cameraTiltDeg);

    /* Seed the camera actor at its destinations so the default level case is the
     * calibrated -65 immediately (no startup slew), matching the position spring's
     * calibrated seed. */
    if (!g_cam_angle_ready) {
        Camera_ActorSeed(&g_cam_angle, g_cam_tilt_deg, in.playerYawRad);
        g_cam_angle_ready = 1;
    }

    /* Synthesized source: produce the camera actor's entity angles. */
    Camera_AnglesUpdate(&g_cam_angle, &in);

    /* Entity -> CLACTORS hop: write the camera entity angles into the camera
     * actor's OWN CLACTORS record (+0x10 pitch / +0x0c yaw), flagged present|camera
     * exactly as the retail camera entity's record is (the Camera pcode sets the
     * camera entity's +0x11c bit30; the entity delta mirrors it to +0x28). Retail
     * COPY_ONLY selects the view record by scanning for present|camera (decomp
     * 0x414ff0 (snapshot 19135-19148)), so the view reads the CAMERA entity's record, not the console
     * player's. The console player's record is left untouched. */
    cl = Engine_Clactors();
    if (cl != NULL) {
        if (g_cam_slot < 0 || g_cam_slot == slot) {
            g_cam_slot = camera_entity_spawn(pool, Entity_ConstAt(pool, slot));
        } else {
            const Entity *ce = Entity_ConstAt(pool, g_cam_slot);
            if (ce == NULL || !Entity_IsLive(pool, g_cam_slot) ||
                !(Entity_Flags(ce) & 0x40000000u))
                g_cam_slot = camera_entity_spawn(pool, Entity_ConstAt(pool, slot));
        }
        if (g_cam_slot >= 0) {
            Entity *ce = Entity_At(pool, g_cam_slot);
            if (ce != NULL) {
                Entity_SetFloat(ce, 0xa4 / 4u, g_cam_angle.yawRad);
                Entity_SetFloat(ce, 0xa8 / 4u, g_cam_angle.pitchRad);
                /* The camera entity origin follows the recovered eye; the view
                 * and listener read g_cam_origin directly, not this field. */
                if (g_cam_origin_ready)
                    Entity_SetOrigin(ce, g_cam_origin[0], g_cam_origin[1],
                                     g_cam_origin[2]);
            }
            Clactors_SetFlags(cl, g_cam_slot,
                              CLACTORS_FLAG_PRESENT | CLACTORS_FLAG_CAMERA);
            Clactors_SetAnglePitch(cl, g_cam_slot, g_cam_angle.pitchRad);
            Clactors_SetAngleYaw(cl, g_cam_slot, g_cam_angle.yawRad);
        }
    }

    /* The view pitch the transport delivers (entity pitch - 90). phase_render reads
     * the record back; this mirrors it for the trace and the no-CLACTORS fallback. */
    g_cam_view_pitch_deg = Camera_ViewPitchDeg(g_cam_angle.pitchRad);
}

/* > 0: every frame simulates exactly this long (scripted, reproducible runs). */
static double g_fixed_step;

/* PINNED: retail holds every frame time to 0.001 .. 0.1 s (WinMain loop, lines 111304-111310).
 * That is its only rule; nothing in it counts frames after a level start.
 *
 * PORT DECISION: the first two simulated frames of a level last 0.1 s here, however fast it
 * loaded. On the machines the game was made for the clamp had that effect: the frame after
 * loading, and the next one because the first picture reads its textures. The three shipped
 * recordings, the only measurements there are, begin 0.100 0.100 0.065, 0.100 0.100 0.054 and
 * 0.100 0.100 0.064. The maps depend on it. Props are placed up to a few dozen units above
 * the floor; one that reaches it within its first frame lands with no speed yet and takes
 * no landing damage, while at 1/30 s it gathers speed over several frames and breaks. Retail
 * on a machine that loads a level in less than 0.1 s would break them. */
#define FRAME_LONGEST  0.1
#define FRAME_SHORTEST 0.001
static int g_start_frames;

void Engine_LevelStarted(void) { g_start_frames = 2; }

/* --- VP_Frame phase stubs, in original order (renderer.md §2) ----------- */

/* renderer.md §2 line 1: "demo/time bookkeeping" + demo record/playback.
 * (The note attributes the demo step to FUN_00449830, while
 * research/notes/names/hotpath.csv names 0x449830 NET_EndFrame — the
 * attribution is unresolved, so the phase is kept by its profile-marker
 * name "DemoCmds" (FUN_004493d0) and the stub takes no side on it.) */
static void phase_demo_cmds(void) { }

/* tic / client tick pump, FUN_00419f80 in renderer.md §2. */
static void phase_tic_pump(void) { }

/* "Input" marker; device poll VP_PollInputDevices 0x47e8e0
 * (research/notes/names/hotpath.csv). The PAL seam for the input pump is
 * pal.h §7 PAL_Input_Pump ("called once per frame from the input phase of
 * the frame loop"). No-op until the input subsystem calls PAL_Input_Init. */
static void set_pcmd(const char *name, float v)
{
    ConsoleCvar *c = Console_FindVariable(name);
    if (c != NULL)
        (void)Console_SetFloat(c, v);
}

/* Publish the retail p_Cmd* cvar block (SV_RegisterPlayerCmdVars) that the
 * scripted player_ai routine reads. `clear` publishes zeros (console owns input
 * or no player). Yaw/angle values are radians, matching the entity angle lanes. */
static void publish_player_commands(int clear)
{
    /* PINNED scaling (0x43d520): forward uses the actor's own speed (+0x28) plus
     * in_ForwardSpeed; run multiplies the axes by in_SpeedModifier; turning goes
     * through AngleDelta, which PlayerThink adds to the actor's yaw. */
    float f = 0.0f, side = 0.0f, turn = 0.0f, k = 1.0f, own = 0.0f;
    unsigned flags = 0;
    int   impulse = 0, slot = Engine_FindPlayerSlot();
    EntityPool *p = Engine_EntityPool();

    if (!clear) {
        Input_GetMoveIntent(&f, &side, &turn);
        flags = Input_CommandFlags();
        impulse = Input_TakeImpulse();
        if (p != NULL && slot >= 0 && Entity_IsLive(p, slot))
            own = Entity_GetFloat(Entity_ConstAt(p, slot), 0x28u / 4u);
        if (flags & INPUT_CMD_RUN)
            k = Console_GetFloat("in_SpeedModifier", 3.0f);
    }
    set_pcmd("p_CmdForward", f * (own + Console_GetFloat("in_ForwardSpeed", 100.0f)) * k);
    set_pcmd("p_CmdSideways", side * Console_GetFloat("in_SideSpeed", 100.0f) * k);
    set_pcmd("p_CmdAngleDelta", turn);
    set_pcmd("p_CmdPlayerAngle", 0.0f);
    set_pcmd("p_CmdYawDelta", 0.0f);
    set_pcmd("p_CmdVertical", 0.0f);
    set_pcmd("p_CmdPitchDelta", 0.0f);
    set_pcmd("p_CmdEast", 0.0f);
    set_pcmd("p_CmdNorth", 0.0f);
    set_pcmd("p_CmdFlags", (float)flags);
    set_pcmd("p_CmdImpulse", (float)impulse);
}

/* The camera-actor pan field DAT_006b8088 reads -pi at the pinned spawn while
 * the measured player yaw is -1.5646363 rad (nominal -pi/2), so the port derives
 * the pan yaw as playerYaw - pi/2. Only the spawn relation is live-pinned; this
 * tracks a moving player with that documented nominal offset. Eye position is the
 * follow spring origin when available (so audio tracks the same eye the renderer
 * draws), else the instantaneous overhead pose. */
#define FRAME_PAN_PI (-3.14159265358979f)
static void publish_audio_listener(void)
{
    EntityPool     *pool = Engine_EntityPool();
    int             slot = Engine_FindPlayerSlot();
    Scene_FollowRig rig;
    Scene_Camera    cam;

    if (pool == NULL || slot < 0 || !Entity_IsLive(pool, slot)) {
        /* Match phase_render's static fallback so audio and camera agree. */
        EngineAudio_SetListener(SCENE_SPAWN_X, SCENE_SPAWN_Y,
                                SCENE_SPAWN_Z + SCENE_FOLLOW_HEIGHT_DEFAULT,
                                FRAME_PAN_PI);
        return;
    }
    {
        const Entity *e = Entity_ConstAt(pool, slot);
        float         a[3];
        Entity_GetAngles(e, a);
        camera_build_rig(&rig);
        Scene_FollowCamera(&cam, &rig);   /* view angles (fixed tilt + player yaw) */
        if (g_cam_origin_ready)
            EngineAudio_SetListener(g_cam_origin[0], g_cam_origin[1], g_cam_origin[2],
                                    a[0] - 1.5707963267948966f);
        else
            EngineAudio_SetListener(cam.origin[0], cam.origin[1], cam.origin[2],
                                    a[0] - 1.5707963267948966f);
    }
}

/* Route the menu's pending item text by its pinned type (menu-ui.md §2.4,
 * menu-values.md). Type 1 toggles a boolean cvar; type 0 is a console command
 * line; a type-2 slider write composed by Menu_Adjust (INPUT_MENU_LEFT/RIGHT,
 * the port's stand-in for retail's 172/174 arrow pair) arrives as
 * "<cvar> <value>" and goes through the console, whose set path is
 * Console_SetFloat — the same sink retail's CON_SetVariableValue is. */
static void apply_menu_command(void)
{
    const char *cmd = Menu_PendingCommand();
    int         type = Menu_PendingType();

    if (cmd != NULL && cmd[0] != '\0') {
        if (type == 1) {
            ConsoleCvar *v = Console_FindVariable(cmd);
            if (v != NULL && !Console_CvarIsString(v))
                (void)Console_SetFloat(v, Console_CvarValue(v) != 0.0f ? 0.0f : 1.0f);
        } else {
            Console_StuffCmd(cmd, 0);
        }
    }
    (void)Menu_TakePendingCommand();
}

static void phase_input(void)
{
    PAL_Input_Pump();

    /* Console input has priority over the menu and the player. The backquote
     * toggle is always delivered; text/enter/backspace/history only in console
     * mode (Input_SetConsoleMode). */
    {
        int               ch = 0;
        InputConsoleEvent ev;
        while ((ev = Input_TakeConsoleEvent(&ch)) != INPUT_CONSOLE_NONE) {
            if (ev == INPUT_CONSOLE_TOGGLE) {
                if (ConsoleUI_IsOpen()) {
                    ConsoleUI_Close();
                    Input_SetConsoleMode(0);
                    Input_ClearMenuActions();
                    Input_ResetMouse();
                    g_console_was_open = 0;
                } else {
                    ConsoleUI_Open();
                    Input_SetConsoleMode(1);
                    Input_ClearMenuActions();
                }
            } else if (ConsoleUI_IsOpen()) {
                if (ev == INPUT_CONSOLE_CHAR)
                    (void)ConsoleUI_KeyChar(ch);
                else if (ev == INPUT_CONSOLE_BACKSPACE)
                    (void)ConsoleUI_KeyBackspace();
                else if (ev == INPUT_CONSOLE_UP)
                    (void)ConsoleUI_KeyHistory(1);
                else if (ev == INPUT_CONSOLE_DOWN)
                    (void)ConsoleUI_KeyHistory(0);
                else if (ev == INPUT_CONSOLE_ENTER) {
                    char line[CONUI_LINE_MAX];
                    if (ConsoleUI_KeyEnter() &&
                        ConsoleUI_TakeLine(line, sizeof(line)))
                        Console_StuffCmd(line, 1);   /* human origin */
                }
            }
        }
        if (ConsoleUI_IsOpen()) {
            Input_ClearMenuActions();
            publish_player_commands(1);   /* script sees no movement */
            publish_audio_listener();     /* the world still ticks under the console */
            Input_ResetMouse();           /* no mouse-look snap on close */
            /* Input_Frame is not called while the console owns input; stop the
             * player's horizontal motion instead of letting the last velocity
             * drift. Vertical velocity is left to gravity. */
            if (!g_console_was_open) {
                /* On the opening frame only: stop horizontal motion so the
                 * player does not keep walking, without cancelling jump or
                 * knockback momentum on every later frame. */
                EntityPool *p = Engine_EntityPool();
                int         s = Engine_FindPlayerSlot();
                if (p != NULL && s >= 0 && Entity_IsLive(p, s)) {
                    Entity *e = Entity_At(p, s);
                    float   v[3];
                    Entity_GetVelocity(e, v);
                    Entity_SetVelocity(e, 0.0f, 0.0f, v[2]);
                }
                g_console_was_open = 1;
            }
            return;                       /* the console owns input */
        }
    }

    if (EngineUpdate_Frame()) {
        Input_ClearMenuActions();
        return;
    }
    if (Menu_IsOpen()) {
        InputMenuAction a;

        Menu_Frame();
        while ((a = Input_TakeMenuAction()) != INPUT_MENU_NONE) {
            int was_video = Menu_OnVideoScreen();
            if (a == INPUT_MENU_UP)            Menu_Move(-1);
            else if (a == INPUT_MENU_DOWN)     Menu_Move(1);
            else if (a == INPUT_MENU_ACTIVATE) Menu_Activate();
            else if (a == INPUT_MENU_BACK)     Menu_Back();
            /* Retail's 172/174 pair: adjust the selected slider/choice, then
             * run the same pending-command apply path as every other menu event
             * so a slider write reaches the console (menu-values.md §6.1). */
            else if (a == INPUT_MENU_LEFT)     Menu_Adjust(-1);
            else if (a == INPUT_MENU_RIGHT)    Menu_Adjust(1);
            apply_menu_command();

            /* The Video type-4 items write renderer globals, not cvars
             * (menu-values.md §3.2). Seed from the current sinks on entry and
             * push after an arrow adjustment (engine-side wiring; the sink API
             * itself is pinned in scene.h). */
            if (!was_video && Menu_OnVideoScreen()) {
                (void)Menu_SetItemValue(4, (float)Scene_ScreenSizeIndex());
                (void)Menu_SetItemValue(5, (float)Scene_BlitOverlayIndex());
            }
            if (Menu_OnVideoScreen() &&
                (a == INPUT_MENU_LEFT || a == INPUT_MENU_RIGHT)) {
                const char *sel = Menu_ItemName(Menu_Selected());
                if (sel != NULL && strcmp(sel, "Screen Size") == 0) {
                    Scene_SetScreenSize((int)Menu_ItemValue(Menu_Selected()));
                } else if (sel != NULL && strcmp(sel, "Blit Overlays") == 0) {
                    Scene_SetBlitOverlays((int)Menu_ItemValue(Menu_Selected()));
                    /* Real decision site: resolve the menu decision against the
                     * video layer's auto-detect (DAT_00692724) and push the gate
                     * to PAL. Before any decision the present sync is a no-op, so
                     * the retail-init gate (1) is never overwritten at boot. */
                    Ren_Present_PushBlitGate(Scene_BlitOverlayDecision(),
                                             PAL_Video_SupportsOverlayBlits());
                }
            }

            if (!Menu_IsOpen())
                break;
        }
        {
            MenuAction ma = Menu_TakeAction();
            if (ma == MENU_ACT_START) {
                g_menu_skill = Menu_Skill();
                PAL_Log("MENU: single-player start requested");
                EngineLevel_NewGame();
            } else if (ma == MENU_ACT_QUIT) {
                /* apply_menu_command stuffed the retail "QUIT" command; keep a
                 * direct fallback in case it is absent. */
                Engine_RequestQuit();
            }
        }
        if (EngineLevel_NetGame() && !EngineNet_Joined()) {     /* nobody waits for whoever is in the menu */
            publish_player_commands(1);
            publish_audio_listener();
            Input_ResetMouse();
        }
        return;                       /* the menu owns input while open */
    }
    if (EngineLevel_IsFrozen()) {     /* choosing an exit: the keys pick a level */
        InputMenuAction a;
        while ((a = Input_TakeMenuAction()) != INPUT_MENU_NONE)
            (void)EngineLevel_MenuAction((int)a);
        return;
    }
    Input_ClearMenuActions();         /* discard edges from gameplay keys */
    /* Input phase owns the player intent: the entity update (World_Tick) that
     * follows applies it through the motion/physics hook. */
    Input_Frame(Engine_EntityPool(), Engine_FindPlayerSlot(), (float)fr.frame_time);
    if (EngineNet_Joined())
        EngineNet_ReadInput();
    else
        publish_player_commands(0);
    publish_audio_listener();
}

/* "CL_Update" marker; client frame step, e.g. CL_SendMove 0x419d30,
 * CL_PredictMove 0x416600 (research/notes/names/hotpath.csv). */
static void phase_client_update(void) { }

/* "SV_Update" marker; server frame step, e.g. SV_RunServerThink 0x44d930,
 * VP_FramePolyobjs 0x478de0 (research/notes/names/hotpath.csv).
 *
 * The entity update lives here: in VP_Frame, Actor_TickEntities (FUN_00402b80)
 * is called right after SV_RunServerThink (decomp:116276), and it is the sweep
 * that runs each entity's per-frame script. The retail per-frame entry is the
 * message pump PC_RunEntityMessages, whose handler dispatch is unpinned
 * (research/notes/analysis/pcode-messages.md §4), so the port drives the World
 * tick driver over the caller-set / pinned spawn-time entries it can resolve.
 * World_Tick is fault-isolating and a no-op on an empty pool, so this is safe
 * headless and with no pack. */
static void server_update(void)
{
    World *w = Engine_World();
    static char level[32];

    /* A new map: drop the camera spring so it does not glide in from the old one. */
    if (strncmp(level, Engine_LevelName(), sizeof level) != 0) {
        strncpy(level, Engine_LevelName(), sizeof level - 1);
        g_cam_origin_ready = 0;
        g_cam_angle_ready = 0;
    }

    /* The menu gates the simulation: the world is pre-loaded, but nothing ticks
     * until the player leaves the menu (START/close). Subsystem updates below
     * still run so the console frame ring and audio stay responsive. */
    EngineLevel_Frame();              /* the safe point for a pending level change */
    if (EngineNet_Joined()) {         /* another machine runs it */
        int was = Prof_Enter(PROF_NET);

        EngineNet_ClientFrame((float)fr.frame_time);
        Prof_Leave(was);
        Scene_SetAnimTime(World_Time(w));
        return;
    }
    EngineNet_NewLevel();
    EngineBots_AtExit();
    if ((Menu_IsOpen() && !EngineLevel_NetGame()) || EngineLevel_IsFrozen())
        return;
    EngineBots_Frame((float)fr.frame_time);
    if (g_start_frames > 0) {
        g_start_frames--;
        if (g_fixed_step > 0.0)
            fr.total_time += FRAME_LONGEST - fr.frame_time;
        fr.frame_time = FRAME_LONGEST;
    }
    if (w != NULL) {
        int was = Prof_Enter(PROF_SCRIPTS);
        Engine_RunPlayerThink((float)fr.frame_time);
        Prof_Leave(was);
        was = Prof_Enter(PROF_MOTION);      /* scripts, queries and cursors mark themselves */
        World_Tick(w, (float)fr.frame_time);
        Engine_ShareNaturals();             /* what the scripts wrote, before input writes */
        Prof_Leave(was);
        was = Prof_Enter(PROF_EFFECTS);
        WorldEffects_Tick((float)fr.frame_time);
        EngineLevel_Rules();
        Prof_Leave(was);
    }
    if (w != NULL)
        Scene_SetAnimTime(World_Time(w));
}

static void phase_server_update(void)
{
    int was;

    server_update();
    was = Prof_Enter(PROF_NET);
    EngineNet_After((float)fr.frame_time);     /* also when the world stands still */
    Prof_Leave(was);
}

/* VID service pair VID_FlipFrame 0x47e630 / VID_ClearPaletteCache 0x4848e0
 * (research/notes/names/hotpath.csv). */
static void phase_vid_service(void) { Engine_FollowRenderer(); }

/* "Before Render": SND_Update 0x476390 (10 Hz mixer refresh, audio.csv),
 * HUD_ComposeFrame 0x48bd30, CL_PredictMove 0x416600 (renderer.md §2).
 * In this port the audio subsystem's per-frame reap runs from
 * Engine_UpdateSubsystems (the g_subsystems audio row, a few phases earlier);
 * the phase slot is kept for the remaining Before-Render work. */
static void phase_before_render(void) { }

/* DAT_006b61cc = DAT_006b61d4 = DAT_006b73bc = DAT_006bc60c = 0 in the
 * original, immediately before the render call (renderer.md §2). */
static void reset_frame_counters(void)
{
    fr.faces_visited = 0;
    fr.faces_drawn   = 0;
    fr.spans_drawn   = 0;
    fr.texture_munges = 0;
}

/* R_RenderFrame 0x486670 (zone 0): the live world pass. The camera is the
 * pinned third-person follow rig tracking the COMPANY spawn; the map + the live
 * entity pass (every live slot with a resolvable .SEQ->.SFD sprite) are
 * composited into the engine's own 320x200 buffer, then copied into the PAL
 * surface at its stride. The x87 control-word bracket
 * PAL_FpuBeginRender/PAL_FpuEndRender (VID_BeginFrame 0x47e360 /
 * VID_EndFrame 0x47e380, renderer.md §3) wraps the span as the original does.
 * This phase is the world pass only: HUD/overlay composition is still absent.
 *
 * The rig target pitch is -65.0 (SCENE_TILT_DEG 25); the paired live instant
 * read was -65.294, a 0.294-degree residual documented in
 * research/reference/SPAWN_CAMERA_LIVE.md.
 *
 * Headless: PAL_Video_Init still creates an offscreen INDEX8 surface, so this
 * runs; only faces_drawn feeds the stat line (visited/spans/munge are not
 * produced by this pass yet) and PAL_Video_Update is a no-op without a window. */
#define LIVE_W 320
#define LIVE_H 200
static uint8_t live_fbs[2][LIVE_W * LIVE_H];
static uint8_t *live_fb = live_fbs[0];        /* the last picture's, or the one being made */
static uint8_t world_fb[LIVE_W * LIVE_H];   /* world raster before letterbox placement */

/* With a second processor the picture is finished while the game goes on: Scene_LeaveRow, then
 * PAL_Video_UpdateAfter in phase_present. What is drawn over the world waits in a layer meanwhile,
 * where 0 is clear: neither the status bar nor the text ever writes that. The next picture is made
 * in the other buffer. */
typedef struct {
    uint8_t *dst, *fb;
    int      stride, row;
    uint32_t over[LIVE_W * LIVE_H / 4];
} Unfinished;
static Unfinished  g_unfinished[2];
static Unfinished *g_later;               /* this frame's; NULL = there is none */
static uint8_t    *g_over;                /* this frame's picture is the GPU renderer's, under this one */
static int         g_overSays;            /* with a second screen: something is written on it */

static void live_blit(uint8_t *dst, int stride, const uint8_t *fb)
{
    int y;
    if (stride == LIVE_W) {
        memcpy(dst, fb, LIVE_W * LIVE_H);
        return;
    }
    for (y = 0; y < LIVE_H; y++)
        memcpy(dst + (size_t)y * (size_t)stride,
               fb + (size_t)y * LIVE_W, LIVE_W);
}

/* An unfinished picture's steps, on either processor. */
static void live_band(void *picture, int band)
{
    Scene_RowBand(((const Unfinished *)picture)->row, band);
}

static void live_finish(void *picture)
{
    const Unfinished *u = (const Unfinished *)picture;
    const uint8_t    *over = (const uint8_t *)u->over;
    size_t            i;
    int               k;

    for (i = 0; i < sizeof u->over / sizeof u->over[0]; i++)
        if (u->over[i] != 0u)
            for (k = 0; k < 4; k++)
                if (over[i * 4u + (size_t)k] != 0u)
                    u->fb[i * 4u + (size_t)k] = over[i * 4u + (size_t)k];
    live_blit(u->dst, u->stride, u->fb);
}

/* --- Screen Size presentation (FUN_00486670 :116309-116330) -------------- */
/*
 * The animated render scale (DAT_006b81e4 analogue) eases toward the Screen Size
 * target (Scene_ScreenScale, DAT_006bc5d4) at the menu nudge (DAT_006b8068);
 * Ren_ScreenScaleEase reproduces the retail branch order (:116309-116318). The
 * coordinator owns the animated scale and the live nudge: the scene sink stores
 * the target and its nudge but never clears the nudge, so the frame owns
 * the easing state exactly as retail's globals do. The eased scale drives the
 * centred sub-rect the world is rasterised into (see phase_render).
 */
static void screen_scale_step(void)
{
    float dt = (float)fr.frame_time;
    if (!(dt >= 0.0f))
        dt = 0.0f;                       /* no backward/NaN time */
    /* A new size starts the easing, whoever chose it: the menu, sizeup, userdef.cfg. */
    if (g_screen_animated != Scene_ScreenScale())
        g_screen_nudge = Scene_ScreenScaleNudge();
    g_screen_animated = Ren_ScreenScaleEase(g_screen_animated, Scene_ScreenScale(),
                                            g_screen_nudge, dt, &g_screen_nudge);
    Ren_SetScreenScale(g_screen_animated);
}

/* Can this frame's picture be left unfinished? The PDD's panel over it has black in it. */
static int may_leave(void)
{
    return !Gpu_On() && PAL_Jobs_Helper() && Engine_Map() != NULL && !Menu_IsOpen() && !ConsoleUI_IsOpen() &&
           (EnginePlayers_Pdd()->openSection < 0 || Engine_HasSecondScreen());
}

/* The system's keyboard has the screens (engine_chat.c), and the game with others goes on: what a picture does beside drawing. */
static void phase_unseen(void)
{
    Scene_RunPictures((float)fr.frame_time);
    if (!EngineNet_Joined())
        Engine_SyncClactors();
    (void)Ren_ParticleThink(Engine_Particles(), fr.frame_time > 0.1 ? 0.1f : fr.frame_time >= 0.0 ? (float)fr.frame_time : 0.0f);
    PAL_Video_Update();                   /* shows nothing then, but keeps the pace */
}

static void phase_render(void)
{
    Map        *map = Engine_Map();
    static uint8_t *dst;
    static int  stride, height, asked;
    int         drawn = 0, pslot = -1;
    Ren_Rect    sub;
    Scene_FollowRig rig;
    Scene_Camera    cam;

    /* Asking for the framebuffer waits for the last picture: not from one unfinished picture to
     * the next, during which it stays where it is. */
    if (!may_leave() || !asked) {
        const int was = Prof_Enter(PROF_LAST), there = PAL_Video_GetFramebuffer(&dst, &stride, &height) == PAL_OK;

        Prof_Leave(was);
        if (!there || dst == NULL)
            return;
        asked = may_leave();
    }
    if (stride < LIVE_W || height < LIVE_H)
        return;

    /* Ease the animated scale (retail eases in the render frame every frame,
     * :116309) then compute the centred sub-rect the world is rasterised into
     * (FUN_00486670 :116321-116330, horizontal centre from the surface stride). */
    screen_scale_step();
    Ren_ScreenSubRect(stride, height, Ren_ScreenScale(), &sub);

    g_over = NULL;
    if (Menu_IsOpen() && !((Gpu_On() || Engine_HasSecondScreen()) && map != NULL)) {
        if (Engine_HasSecondScreen())
            memset(live_fb, 0, LIVE_W * LIVE_H);        /* the menu is down there */
        else
            (void)Menu_Draw(live_fb, LIVE_W, LIVE_H, Menu_Font(), 15);
        if (ConsoleUI_IsOpen())
            (void)ConsoleUI_Draw(live_fb, LIVE_W, LIVE_H, ConsoleUI_Font(), 0, 15);
        fr.faces_drawn = 0;
        live_blit(dst, stride, live_fb);
        return;
    }
    if (map == NULL) {
        if (ConsoleUI_IsOpen()) {
            (void)ConsoleUI_Draw(live_fb, LIVE_W, LIVE_H, ConsoleUI_Font(), 0, 15);
            live_blit(dst, stride, live_fb);
        }
        return;
    }

    /* Track the designated player entity when it is live; fall back to the
     * map's pinned spawn before the world spawns. */
    {
        struct EntityPool *pool = Engine_EntityPool();

        pslot = Engine_FindPlayerSlot();

        if (pool != NULL && pslot >= 0 && Entity_IsLive(pool, pslot)) {
            const Entity *pe = Entity_ConstAt(pool, pslot);
            float o[3], a[3];
            Entity_GetOrigin(pe, o);
            Entity_GetAngles(pe, a);
            rig.playerOrigin[0] = o[0];
            rig.playerOrigin[1] = o[1];
            rig.playerOrigin[2] = o[2];
            rig.playerYawDeg    = a[0] * 57.29577951308232f;   /* entity is radians */
        } else {
            rig.playerOrigin[0] = SCENE_SPAWN_X;
            rig.playerOrigin[1] = SCENE_SPAWN_Y;
            rig.playerOrigin[2] = SCENE_SPAWN_Z;
            rig.playerYawDeg    = SCENE_SPAWN_YAW_DEG;
        }
    }
    rig.boom            = SCENE_FOLLOW_BOOM_DEFAULT;
    rig.height          = SCENE_FOLLOW_HEIGHT_DEFAULT;
    Scene_FollowCamera(&cam, &rig);
    /* Replace the instantaneous overhead eye with the follow spring origin
     * (camera-pcode.md §7 position), keeping Scene_FollowCamera's yaw/roll and
     * FOV/projection unchanged. */
    if (g_cam_origin_ready) {
        cam.origin[0] = g_cam_origin[0];
        cam.origin[1] = g_cam_origin[1];
        cam.origin[2] = g_cam_origin[2];
    }
    /* COPY_ONLY view copy (CL_UpdateConsolePlayerCamera, decomp 0x414ff0 (snapshot 19135-19148)): read
     * the pitch (+0x10) from the camera actor's OWN CLACTORS record (the slot
     * camera_actor_step flagged present|camera) and apply the tilt-90 mapping. In
     * retail COPY_ONLY selects this record by scanning for present|camera; the port
     * tracks the camera slot directly (its stable equivalent of that scan). In the
     * default level case this equals the Scene_FollowCamera -65; it moves only where
     * the tilt delta is pinned. If the camera record is unavailable, fall back to the
     * value camera_actor_step computed (the same pitch, degraded path). */
    if (g_cam_angle_ready) {
        ClactorsArray *cl = Engine_Clactors();
        if (cl != NULL && g_cam_slot >= 0 &&
            Entity_IsLive(Engine_EntityPool(), g_cam_slot))
            g_cam_view_pitch_applied = Camera_ViewPitchDeg(
                Clactors_GetAnglePitch(cl, g_cam_slot));
        else
            g_cam_view_pitch_applied = g_cam_view_pitch_deg;
        cam.pitchDeg = g_cam_view_pitch_applied;
    }

    /* The camera is the game's own scripted actor whenever its scripts are loaded. */
    {
        float o[3], yaw, pitch, roll;
        if (EngineCamera_View(o, &yaw, &pitch, &roll)) {
            memcpy(cam.origin, o, sizeof o);
            cam.yawDeg = yaw;
            cam.pitchDeg = pitch;
            cam.rollDeg = roll;
            memcpy(g_cam_origin, o, sizeof o);     /* the audio listener reads these */
            g_cam_origin_ready = 1;
            g_cam_view_pitch_applied = pitch;
        }
        if (EngineScript_Eye(o, &yaw, &pitch)) {       /* a test looks from elsewhere */
            memcpy(cam.origin, o, sizeof o);
            cam.yawDeg = yaw;
            cam.pitchDeg = pitch;
            cam.rollDeg = 0.0f;
        }
    }

    if (Gpu_On() && pslot >= 0 && Entity_IsLive(Engine_EntityPool(), pslot)) {
        float o[3];

        Entity_GetOrigin(Entity_ConstAt(Engine_EntityPool(), pslot), o);
        Gpu_SetFocus(sqrtf((o[0] - cam.origin[0]) * (o[0] - cam.origin[0]) + (o[1] - cam.origin[1]) * (o[1] - cam.origin[1]) +
                           (o[2] - cam.origin[2]) * (o[2] - cam.origin[2])));
    }

    /* Rasterise the world at the centred sub-rect size (render_w x render_h,
     * FUN_00486670 :116321-116330): the world is rendered at reduced resolution
     * and placed 1:1 in the surface centre -- NO resampling (the sub-rect is a 1:1
     * window, exactly as the retail /2 centring implies). live_fb is sized to the
     * surface (320x200), so the sub-rect always fits; clamp defensively. At scale
     * 1.0 rw==LIVE_W, rh==LIVE_H and the present covers the full surface, so the
     * frame is byte-identical to the pre-letterbox path. */
    {
        int rw = sub.w, rh = sub.h;
        if (rw > LIVE_W) rw = LIVE_W;
        if (rh > LIVE_H) rh = LIVE_H;

        const int gpu = Gpu_On(), still = Menu_IsOpen(), stands = still && !EngineLevel_NetGame();
        const int full = gpu || (rw == LIVE_W && rh == LIVE_H);      /* no border: draw it in place */
        /* the PDD's panel over the picture has black in it */
        const int later = full && may_leave();
        uint8_t  *over;
        int y, was = Prof_Enter(PROF_SPRITES);
        if (gpu) {                        /* the chip fills the screen */
            rw = LIVE_W;
            rh = LIVE_H;
            const int before = Prof_Enter(PROF_LAST);

            PAL_Gpu_Wait();               /* the last picture is shown from there */
            Prof_Leave(before);
            memset(g_unfinished[0].over, 0, sizeof g_unfinished[0].over);
            g_over = (uint8_t *)g_unfinished[0].over;
        }
        Scene_RunPictures(stands ? 0.0f : (float)fr.frame_time);   /* 0x486a67: with every picture of the world */
        if (!EngineNet_Joined())            /* there it is done with each actor that changes */
            Engine_SyncClactors();
        /* 0x48bd30 runs just before the picture, with the client's time step (DAT_006bc684). */
        (void)Ren_ParticleThink(Engine_Particles(), stands ? 0.0f :
                                fr.frame_time > 0.1 ? 0.1f
                                : fr.frame_time >= 0.0 ? (float)fr.frame_time : 0.0f);
        Scene_SetParticles(Engine_Particles());
        Prof_Leave(was);
        if (!later && asked) {            /* a picture with a border: into the same buffer */
            asked = 0;
            (void)PAL_Video_GetFramebuffer(&dst, &stride, &height);
        }
        if (later) {
            const int i = live_fb == live_fbs[0];

            g_later = &g_unfinished[i];
            g_later->dst = dst;
            g_later->stride = stride;
            g_later->fb = live_fb = live_fbs[i];
            memset(g_later->over, 0, sizeof g_later->over);
        }
        over = later ? (uint8_t *)g_later->over : gpu ? g_over : live_fb;
        PAL_FpuBeginRender();
        Scene_LeaveRow(later);
        (void)Scene_RenderMapToIndex8Entities(map, rw, rh, full ? live_fb : world_fb, &drawn,
                                             &cam, NULL, 0, Engine_EntityPool(), NULL);
        PAL_FpuEndRender();

        /* Retail composes the full surface: the world occupies the centred
         * sub-rect, the HUD/console draw at absolute full-surface coordinates
         * (FUN_00434510/FUN_0042f320), and the full surface is presented with
         * the border left at the clear colour. */
        if (!full)
            memset(live_fb, 0, LIVE_W * LIVE_H);
        for (y = 0; !full && y < rh; y++)
            memcpy(live_fb + (size_t)(sub.y + y) * LIVE_W + sub.x,
                   world_fb + (size_t)y * rw, (size_t)rw);

        /* Live statbar from the player entity. The primary source is the live
         * NetStatState (Engine_UpdateStatState, the FUN_0047b850 mapping): health,
         * the current weapon's ammo, armor as the +0xb4 mask's piece count and the
         * current weapon +0x58 key (matching Hud_FromPlayer). When the snapshot is
         * unpopulated (no live player) fall back to the direct entity read. */
        {
            Hud_State st;
            const NetStatState *ss = Engine_StatState();
            int was = Prof_Enter(PROF_HUD);

            if (ss != NULL) {
                st.health     = ss->health;
                st.ammo       = NetStat_CurrentAmmo(ss);
                st.armor      = NetStat_ArmorPieces(ss);
                st.armorMask  = ss->stat7;
                st.weaponIndex = ss->currentWeaponIndex >= 0
                               ? ss->weaponList[ss->currentWeaponIndex] : -1;
                st.stats[0] = ss->stats[0]; st.stats[1] = ss->stats[1];
                st.stats[2] = ss->stats[2]; st.stats[3] = ss->stats[3];
            } else {
                Hud_FromPlayer(Engine_EntityPool(), pslot, &st);
            }
            if (!Engine_BlackAndWhite() && !Engine_HasSecondScreen())
                Hud_Draw(over, LIVE_W, LIVE_H, &st);
            g_overSays = Engine_HasSecondScreen() && Engine_DrawExitHelp(over, LIVE_W, LIVE_H);
            Prof_Leave(was);
        }

        if (still && !Engine_HasSecondScreen())     /* the world stays behind the menu */
            (void)Menu_Draw(over, LIVE_W, LIVE_H, Menu_Font(), 15);
        if (ConsoleUI_IsOpen())
            (void)ConsoleUI_Draw(gpu ? over : live_fb, LIVE_W, LIVE_H, ConsoleUI_Font(), 0, 15);

        fr.faces_drawn = (unsigned long)(drawn > 0 ? drawn : 0);
        if (!later && !gpu)
            live_blit(dst, stride, live_fb);
        (void)height;
    }
}

/* Network frame close, NET_EndFrame / NET_IdleFrame 0x449830 / 0x449d00
 * (research/notes/names/hotpath.csv, both "1 caller (VP_Frame)"). */
static void phase_net_end(void) { }

/* --- stat line (original emits "%2.2f fps ..." behind _DAT_006914bc, renderer.md §2) --- */

static size_t fmt_append(char *buf, size_t cap, size_t pos, const char *s)
{
    while (*s && pos + 1 < cap)
        buf[pos++] = *s++;
    buf[pos] = '\0';
    return pos;
}

static size_t fmt_ulong(char *buf, size_t cap, size_t pos, unsigned long v)
{
    char tmp[24];
    int n = 0;
    if (v == 0)
        tmp[n++] = '0';
    while (v > 0) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n > 0 && pos + 1 < cap)
        buf[pos++] = tmp[--n];
    buf[pos] = '\0';
    return pos;
}

static size_t fmt_long(char *buf, size_t cap, size_t pos, long v)
{
    if (v < 0) {
        pos = fmt_append(buf, cap, pos, "-");
        v = -v;
    }
    return fmt_ulong(buf, cap, pos, (unsigned long)v);
}

static void report_frame_stats(void)
{
    char line[384];
    size_t p = 0;

    if (!g_frame_log && !g_player_trace)
        return;
    p = fmt_append(line, sizeof(line), p, "frame ");
    p = fmt_ulong(line, sizeof(line), p, (unsigned long)fr.frame_count);
    p = fmt_append(line, sizeof(line), p, " t_ms=");
    p = fmt_ulong(line, sizeof(line), p, (unsigned long)(fr.total_time * 1000.0 + 0.5));
    p = fmt_append(line, sizeof(line), p, " ft_ms=");
    p = fmt_ulong(line, sizeof(line), p, (unsigned long)(fr.frame_time * 1000.0 + 0.5));
    p = fmt_append(line, sizeof(line), p, " faces ");
    p = fmt_ulong(line, sizeof(line), p, fr.faces_visited);
    p = fmt_append(line, sizeof(line), p, "/");
    p = fmt_ulong(line, sizeof(line), p, fr.faces_drawn);
    p = fmt_append(line, sizeof(line), p, " spans ");
    p = fmt_ulong(line, sizeof(line), p, fr.spans_drawn);
    p = fmt_append(line, sizeof(line), p, " munge ");
    p = fmt_ulong(line, sizeof(line), p, fr.texture_munges);
    if (g_player_trace) {
        struct EntityPool *pool = Engine_EntityPool();
        int ps = Engine_FindPlayerSlot();
        if (pool != NULL && ps >= 0 && Entity_IsLive(pool, ps)) {
            const Entity *pe = Entity_ConstAt(pool, ps);
            float o[3], v[3], a[3];
            Entity_GetOrigin(pe, o);
            Entity_GetVelocity(pe, v);
            Entity_GetAngles(pe, a);
            p = fmt_append(line, sizeof(line), p, " player (");
            p = fmt_long(line, sizeof(line), p, (long)o[0]); p = fmt_append(line, sizeof(line), p, ",");
            p = fmt_long(line, sizeof(line), p, (long)o[1]); p = fmt_append(line, sizeof(line), p, ",");
            p = fmt_long(line, sizeof(line), p, (long)o[2]); p = fmt_append(line, sizeof(line), p, ") v ");
            p = fmt_long(line, sizeof(line), p, (long)v[0]); p = fmt_append(line, sizeof(line), p, ",");
            p = fmt_long(line, sizeof(line), p, (long)v[1]); p = fmt_append(line, sizeof(line), p, ",");
            p = fmt_long(line, sizeof(line), p, (long)v[2]); p = fmt_append(line, sizeof(line), p, " yaw ");
            p = fmt_long(line, sizeof(line), p, (long)(a[0] * 57.29577951308232f));
            /* Follow spring eye origin the renderer + audio listener use, so the
             * trace shows the camera tracking the player (camera-pcode.md §7). */
            if (g_cam_origin_ready) {
                p = fmt_append(line, sizeof(line), p, " cam (");
                p = fmt_long(line, sizeof(line), p, (long)g_cam_origin[0]); p = fmt_append(line, sizeof(line), p, ",");
                p = fmt_long(line, sizeof(line), p, (long)g_cam_origin[1]); p = fmt_append(line, sizeof(line), p, ",");
                p = fmt_long(line, sizeof(line), p, (long)g_cam_origin[2]); p = fmt_append(line, sizeof(line), p, ")");
            }
            /* Derived view angle (camera-escalation.md hop): the look-down tilt and
             * the view pitch (entity pitch - 90). Default level case: 25 / -65. */
            if (g_cam_angle_ready) {
                p = fmt_append(line, sizeof(line), p, " tilt_deg ");
                p = fmt_long(line, sizeof(line), p, lrintf(g_cam_tilt_deg)); p = fmt_append(line, sizeof(line), p, " view_pitch_deg ");
                p = fmt_long(line, sizeof(line), p, lrintf(g_cam_view_pitch_applied));
                p = fmt_append(line, sizeof(line), p, " cam_slot ");
                p = fmt_long(line, sizeof(line), p, g_cam_slot);
                p = fmt_append(line, sizeof(line), p, " cam_flags ");
                p = fmt_long(line, sizeof(line), p,
                             (g_cam_slot >= 0 && Engine_Clactors() != NULL)
                             ? (long)Clactors_GetFlags(Engine_Clactors(), g_cam_slot)
                             : 0L);
            }
        } else {
            p = fmt_append(line, sizeof(line), p, " player none");
        }
    }
    PAL_Log(line);
}

/* "Before Blit": animated-frame ticker ANIM_TickFrames 0x415c70
 * (research/notes/names/renderer.csv). */
static void phase_before_blit(void) { }

/* Present / page flip: thunk_FUN_004a47a0 = VID_SwapBuffers 0x47e640
 * (renderer.csv). PAL seam is PAL_Video_Update (pal.h §2); no-op until
 * PAL_Video_Init, so headless runs are safe. */
static void phase_present(void)
{
    int was;

    Ren_Present_SyncBlitGate();   /* no-op until a Blit decision; then hand it to PAL */
    was = Prof_Enter(PROF_LOWER);
    Engine_SecondScreen();
    Prof_Leave(was);
    if (g_over != NULL) {
        /* with a second screen only the console and the question at an exit lie over the picture, and nothing costs less */
        Gpu_Show(Engine_HasSecondScreen() && !ConsoleUI_IsOpen() && !g_overSays ? NULL : g_over, LIVE_W, LIVE_H);
        g_over = NULL;
    } else if (g_later != NULL) {
        const int bands = Scene_RowBands(&g_later->row);

        PAL_Video_UpdateAfter(live_band, bands, live_finish, g_later);
        g_later = NULL;
    } else {
        PAL_Video_Update();
    }
}

/* "AfterBlit": console/overlay draw tail — OVL_DrawList 0x44d030,
 * CON_Draw 0x42f320 (renderer.md §2, menu.csv). */
static void phase_after_blit(void) { }

/* --- profile (--profile) ------------------------------------------------- */

static double   prof_total[PROF_COUNT], prof_worst;
static unsigned prof_frames, prof_calls[PROF_COUNT], prof_bakes, prof_reloads;

static void profile_line(const char *what, const double *sec, const unsigned *calls,
                         unsigned bakes, unsigned reloads, double worst, unsigned n, const double *chip)
{
    static const char *const name[PROF_COUNT] = {
        "other", "input", "scripts", "motion", "effects", "query", "walk", "faces",
        "bake", "spans", "sprites", "hud", "present", "net", "wait", "last", "begin",
        "sound", "lower"
    };
    char   line[600];
    size_t at;
    double sum = 0.0;
    int    i;

    if (n == 0u)
        return;
    for (i = 0; i < PROF_COUNT; i++)
        sum += sec[i];
    at = (size_t)snprintf(line, sizeof line, "PROF %s n=%u ms/frame total=%.2f worst=%.1f", what,
                          n, sum * 1000.0 / n, worst * 1000.0);
    for (i = 0; i < PROF_COUNT && at < sizeof line; i++)
        at += (size_t)snprintf(line + at, sizeof line - at, " %s=%.2f", name[i],
                               sec[i] * 1000.0 / n);
    if (at < sizeof line)
        at += (size_t)snprintf(line + at, sizeof line - at, " queries=%.1f bakes=%u reloads=%u",
                               (double)calls[PROF_QUERY] / n, bakes, reloads);
    if (at < sizeof line && chip != NULL && chip[1] > 0.0)
        (void)snprintf(line + at, sizeof line - at, " chip=%.1f worst=%.1f hand=%.1f/%.1f/%.1f", chip[0] / n, chip[1], chip[2] / n,
                       chip[3] / n, chip[4] / n);
    PAL_Log(line);
}

void Engine_ProfileStart(void)
{
    memset(&g_prof, 0, sizeof g_prof);
    g_prof.mark  = PAL_Time_Seconds();
    g_prof.clock = PAL_Time_Seconds;
    g_frame_log = 1;
    Scene_SetFrameLog(1);
}

/* Fold the finished frame into the running totals; one line per 60 frames. The first
 * frames load textures and bake surfaces, so the final line leaves out the first 60. */
static void profile_frame(void)
{
    static double   sec[PROF_COUNT], worst;
    static unsigned calls[PROF_COUNT], n, bakes, reloads;
    char            what[24];
    double          frame = 0.0;
    pal_gpu_info    gpu;
    static double   chip[5];              /* its time, all of it and the longest; pal_gpu_info.hand */
    int             i;

    if (g_prof.clock == NULL)
        return;
    Prof_Leave(PROF_OTHER);
    for (i = 0; i < PROF_COUNT; i++) {
        frame += g_prof.sec[i];
        sec[i] += g_prof.sec[i];
        calls[i] += g_prof.enters[i];
        if (fr.frame_count > 60) {
            prof_total[i] += g_prof.sec[i];
            prof_calls[i] += g_prof.enters[i];
        }
        g_prof.sec[i] = 0.0;
        g_prof.enters[i] = 0u;
    }
    if (frame > worst)
        worst = frame;
    if (fr.frame_count > 60 && frame > prof_worst)
        prof_worst = frame;
    bakes += g_prof.bakes;
    reloads += g_prof.reloads;
    if (fr.frame_count > 60) {
        prof_frames++;
        prof_bakes += g_prof.bakes;
        prof_reloads += g_prof.reloads;
    }
    g_prof.bakes = g_prof.reloads = 0u;
    if (PAL_Gpu_Info(&gpu)) {             /* it works beside all that, on the picture before */
        chip[0] += (double)gpu.ms;
        chip[1] = (double)gpu.ms > chip[1] ? (double)gpu.ms : chip[1];
        for (i = 0; i < 3; i++)
            chip[2 + i] += (double)gpu.hand[i];
    }
    if (++n == 60u) {
        (void)snprintf(what, sizeof what, "f%ld", fr.frame_count);
        profile_line(what, sec, calls, bakes, reloads, worst, n, chip);
        worst = 0.0;
        memset(chip, 0, sizeof chip);
        memset(sec, 0, sizeof sec);
        memset(calls, 0, sizeof calls);
        n = bakes = reloads = 0u;
    }
}

void Engine_ProfileReport(void)
{
    if (g_prof.clock != NULL)
        profile_line("all>60", prof_total, prof_calls, prof_bakes, prof_reloads, prof_worst,
                     prof_frames, NULL);
}

/* --- public ------------------------------------------------------------ */

void Engine_Frame(void)
{
    double now = PAL_Time_Seconds();
    int    was, away;

    /* Frame time 0x6bc684. Game time is advanced by World_Tick, with the frame time
     * alone and only in a frame that simulates: what 0x480a10 does with 0x6bc64c. */
    fr.frame_time = (fr.frame_count == 0) ? 0.0 : (now - fr.last_time);
    if (fr.frame_time > FRAME_LONGEST)
        fr.frame_time = FRAME_LONGEST;
    if (fr.frame_time < FRAME_SHORTEST)
        fr.frame_time = FRAME_SHORTEST;
    if (g_fixed_step > 0.0)
        fr.frame_time = g_fixed_step;
    fr.last_time  = now;
    /* A scripted run counts its steps instead, so that what blinks repeats exactly. */
    fr.total_time = (g_fixed_step > 0.0) ? fr.total_time + g_fixed_step : now;
    fr.frame_count++;
    g_prof.mark = now;                  /* the main loop's sleep is nobody's time */

    if (EngineDemo_Frame((int)fr.frame_count, (float)fr.frame_time)) {
        profile_frame();
        return;                       /* a recording was played instead of the game */
    }
    was = Prof_Enter(PROF_NET);
    EngineNet_Before((float)fr.frame_time);
    Prof_Leave(was);
    EngineChat_Frame();
    away = PAL_Video_Away();                /* nothing may be drawn: no movies and no recordings either, they wait */
    phase_demo_cmds();
    phase_tic_pump();
    was = Prof_Enter(PROF_INPUT);
    EngineScript_Input((int)fr.frame_count);
    if (!away && Engine_FlicFrame(g_fixed_step)) {   /* a movie is up: the game stands still */
        Engine_SecondDark();
        Prof_Leave(was);
        EngineScript_Present((int)fr.frame_count);
        profile_frame();
        return;
    }
    phase_input();
    Prof_Leave(was);
    phase_client_update();
    phase_server_update();
    if (!away && Engine_FlicBusy()) {       /* the level opens with one: not a glimpse of it */
        profile_frame();
        return;
    }
    if (!away && Engine_FlicAttract((float)fr.frame_time)) {     /* a recording, with the menu over it */
        g_over = Engine_FlicOver();       /* the recording as the chip has drawn it, with this over it; or NULL */
        Engine_UpdateSubsystems();
        Engine_FollowPowers(EngineDemo_Stat() != NULL ? EngineDemo_Stat()->flags : 0u);
        was = Prof_Enter(PROF_PRESENT);
        Engine_ApplyPalette(0);
        phase_present();
        Prof_Leave(was);
        EngineScript_Present((int)fr.frame_count);
        profile_frame();
        return;
    }

    /* Advance the follow-camera POSITION spring once per frame, after the world
     * tick so it reads the player's post-tick origin, then publish the listener
     * and render against the same cached eye origin. */
    if (!EngineLevel_IsFrozen() && (!Menu_IsOpen() || EngineLevel_NetGame()) && !EngineNet_Joined())
        EngineCamera_Frame(Input_CameraBits());
    if (EngineCamera_Slot() < 0 && !EngineNet_Joined())     /* no script object: the old formula stands in */
        camera_follow_step();

    /* Run the camera actor (synthesized entity angles) and mirror them into the
     * console player's CLACTORS record (the entity->CLACTORS hop), after the
     * position follow. phase_render reads the record back via COPY_ONLY. */
    if (EngineCamera_Slot() < 0 && !EngineNet_Joined())
        camera_actor_step();

    /* Re-publish the listener after the world tick so the 10 Hz audio refresh
     * pairs the post-tick player origin with the post-tick listener origin (the
     * pre-tick publish still covers sounds started inside the tick). */
    was = Prof_Enter(PROF_SOUND);
    publish_audio_listener();
    Prof_Leave(was);

    Engine_FollowPowers(EnginePlayers_Table()->p[EnginePlayers_Local()].powers);

    /* Rebuild the player STATINFO snapshot from the post-tick entity so the HUD
     * (phase_render) reads health/ammo/armor from the live stat state. */
    Engine_UpdateStatState();

    was = Prof_Enter(PROF_SOUND);
    Engine_UpdateSubsystems();
    Prof_Leave(was);
    if (!away && Engine_FlicBusy()) {       /* a deferred command started one */
        profile_frame();
        return;
    }
    if (away) {
        phase_unseen();
        EngineScript_Present((int)fr.frame_count);
        profile_frame();
        return;
    }
    phase_vid_service();
    phase_before_render();
    reset_frame_counters();
    phase_render();
    phase_net_end();
    report_frame_stats();
    phase_before_blit();
    was = Prof_Enter(PROF_PRESENT);
    Engine_ApplyPalette(0);
    phase_present();
    Prof_Leave(was);
    EngineScript_Present((int)fr.frame_count);
    phase_after_blit();

    /* Parity trace hook (trace/trace.h): one META + one ENTITY per frame when
     * TNP_TRACE names a path; a cheap no-op otherwise. */
    if (Trace_Enabled())
        Trace_Frame((int)fr.frame_count - 1, (float)fr.total_time, (float)fr.frame_time);
    profile_frame();
}

void Engine_SetFixedStep(double seconds) { g_fixed_step = seconds; }
double Engine_FrameTime(void) { return fr.frame_time; }
double Engine_TotalTime(void) { return fr.total_time; }
int  Engine_MenuSkill(void) { return g_menu_skill; }

void Engine_RequestQuit(void) { g_quit_requested = 1; }
int  Engine_QuitRequested(void) { return g_quit_requested || PAL_QuitRequested(); }

long   Engine_FrameCount(void) { return fr.frame_count; }

void Engine_Frame_SetPlayerTrace(int on) { g_player_trace = on ? 1 : 0; }
