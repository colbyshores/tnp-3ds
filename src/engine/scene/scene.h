/*
 * scene.h — Take No Prisoners (Vampire engine) SCENE lane: the world-pass
 * wiring that turns a loaded Map into one INDEX8 frame, Phase 3 C11.
 *
 * This is the coordinator's lane that glues the four renderer submodules the
 * other Phase 3 lanes delivered — view setup (render/view), BSP face collection
 * (render/world), face projection + span emission (render/project) and the span
 * core (render/span) — into a single end-to-end call. It owns no rasterisation
 * of its own: it builds a view, places a camera, collects the world faces, and
 * hands each opaque face to the projection lane, which emits spans into a
 * caller-owned framebuffer.
 *
 * FIRST-IMAGE SCOPE. Each opaque face is drawn TEXTURED: its textureId resolves
 * through the map lane's texture-name path to a `.TEX`, whose mip0 is sampled
 * affinely by the projection lane (mip selection is unpinned, so mip0 is used).
 * A face whose texture cannot be resolved falls back to a flat palette index
 * derived from its textureId, so geometry always shows. Per-face lightmaps are
 * decoded and baked by scene_try_munge; dimmers, translucency, texture
 * animation and the per-16-pixel perspective re-derivation are later slices.
 * Translucent faces are skipped this slice.
 *
 * Platform surface: PAL only (PAL_Mem_Alloc / PAL_Mem_Free for the transient
 * collected-face scratch). No libc, no libm, no stdio. Portable C11.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_SCENE_H
#define TNP_SCENE_H

#include <stdint.h>

#include "map/map.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Scene_Camera — an explicit eye pose for the world pass, in the units the
 * engine itself uses for spawn actors: position in world units, angles in
 * DEGREES (map-geometry.md §6.3 converts the `angle`/`pitch`/`roll` key values
 * with 0.017453292 = pi/180, so degrees are the on-disk convention). Axis
 * assignment follows r3d.h: yaw about +Z, pitch about the right axis, roll about
 * forward, forward = (cos p cos y, cos p sin y, sin p).
 *
 * fovDeg is the FULL vertical field of view in DEGREES used for the projection
 * (the same quantity View_SetCamera's fovYRadians argument names, in the display
 * unit the CLI speaks). 0 means "leave the scene default (SCENE_FOVY_RAD, the
 * engine's 58.72 deg / vpFov 1.5)" so every caller that does not care about FOV
 * is unaffected. It exists so the
 * projection can be calibrated against the reference frame (the original's spawn
 * FOV is not pinned in the RE record); see tools/renderdiff/README.md.
 */
typedef struct {
    float origin[3];
    float yawDeg;
    float pitchDeg;
    float rollDeg;
    float fovDeg;
} Scene_Camera;

/*
 * Scene_FollowRig — the third-person height-boom follow camera (Phase 3 C11).
 *
 * The shipping camera is NOT a first-person eye: per research/reference/
 * CAMERA_SWEEP.md the original runs a boom that sits ABOVE and BEHIND the player
 * and always AIMS AT the player, so pitch follows height (the two are coupled).
 * The rig is fully described by the player it tracks and two scalars:
 *
 *   playerOrigin  world position of the player the boom tracks (the spawn, by
 *                 default — see SCENE_SPAWN_* below).
 *   playerYawDeg  the player's heading in DEGREES (r3d.h yaw about +Z).
 *   boom          horizontal distance the eye sits BEHIND the player, measured
 *                 along -forward (forward = (cos yaw, sin yaw, 0)).
 *   height        vertical distance the eye sits ABOVE the player, along +Z.
 *
 * The eye pose Scene_FollowCamera derives from this is
 *   origin = playerOrigin - forward*boom + (0,0,1)*height
 *   yaw    = playerYawDeg                       (camera faces the same way)
 *   pitch  = -(90 - SCENE_TILT_DEG)            (fixed calibrated tilt)
 *   roll   = 0
 * The pitch is NOT -atan2(height,boom): with boom 0 that would be -90, but the
 * live camera reads a fixed tilt (rig target -65.0, paired instant -65.294).
 * The eye therefore looks down along the player's vertical axis at a calibrated
 * tilt; larger height gives a steeper look-down. See CAMERA_SWEEP.md §4.
 */
typedef struct {
    float playerOrigin[3];
    float playerYawDeg;
    float boom;
    float height;
} Scene_FollowRig;

/*
 * COMPANY single-player spawn (STARTSPOT06), read out of MAPS\COMPANY.VBM
 * through the port's own loader (tools/renderdiff/README.md §1): origin
 * (960,-824,48), heading carried by the `roll` key = -90, i.e. yaw -90 (faces
 * -Y, toward the desk). These are the default player the follow rig tracks.
 */
#define SCENE_SPAWN_X       960.0f
#define SCENE_SPAWN_Y      (-824.0f)
#define SCENE_SPAWN_Z       48.0f
#define SCENE_SPAWN_YAW_DEG (-90.0f)

/*
 * Recovered boom/height for the shipping default follow rig.
 *
 * CALIBRATION FROM THE ORACLE — NOT reverse-engineered constants. The original's
 * follow-camera boom/height are not pinned anywhere in the RE record. These were
 * recovered by a grid search of the port's --follow render against the captured
 * reference frame cam_baseline.png (see tools/renderdiff/README.md §7).
 *
 * The selection is the framing-calibrated pose, not the raw structural-composite
 * maximum: boom=192/height=192 (pitch -45 deg) reproduces the reference's
 * load-bearing framing metrics (floor 0.573 vs 0.553, wall 0.425 vs 0.430, floor/
 * wall junction y=51 vs 37) and sits in the physically plausible 30-50 deg look-
 * down band, while still clearing the known-wrong nulls on the renderdiff metric.
 * The structural-composite maximum (boom=384/height=640, pitch -59 deg) is a
 * flat-lighting S_lum artifact — its junction sits at y=144, nowhere near the
 * reference's 37 — and is disclosed but not shipped. No pose reaches a real match:
 * every candidate sits far below the positive-control floor (the port draws no
 * lighting, sprites, HUD or player model), so this is a calibration, not a match.
 *
 * S_grad/S_density calibration (Phase 3, tools/renderdiff/cam_calibrate.py): the
 * default was NOT moved. A search over player x/y/z, yaw, boom (100-600), height
 * (200-1200) and --fov (40-110), scored on the load-bearing channels only, pushed
 * S_grad only marginally positive (max ~0.082 over a null ceiling of -0.028) and
 * only at poses that do NOT reproduce the reference framing — near-empty frames
 * (boom 600/height 620, 48% cleared) or a skewed room reached by rotating yaw to
 * -105 so the wallpaper stripes correlate with the reference's. The upright,
 * recognisable overhead framing (boom 300/height 900, yaw -90) scores S_grad
 * NEGATIVE (-0.056). Separately, --fov is inert for the projection: Proj_Face
 * (render/project) projects with a fixed focal length (effective 90 deg vertical)
 * and ignores View_SetCamera's FOV, so FOV cannot be calibrated from this lane.
 * The residual mismatch is therefore not camera-pose-only — it points at the
 * projection convention (fixed FOV, affine/no-perspective-divide) and the missing
 * lighting/sprites/HUD, i.e. a project.c audit and/or the Camera pcode.
 */
/* Pinned from the LIVE process (research/reference/SPAWN_CAMERA_LIVE.md): the
 * eye is DIRECTLY ABOVE the player (boom 0). 384.457 is eye_z - map_spawn_z(48);
 * the measured boom constant is 0x4ed440 = 384.0 and the live separation above the
 * actor was 384.207-384.234. The pitch is a FIXED -(90-25) (rig target -65.0; the
 * paired instant read -65.294), NOT -atan2(height,boom) (which would be -90 at boom 0). */
#define SCENE_FOLLOW_BOOM_DEFAULT   0.0f
#define SCENE_FOLLOW_HEIGHT_DEFAULT 384.457f
#define SCENE_TILT_DEG              25.0f

/*
 * Scene_FollowCamera — fill `out` with the eye pose for `rig` (see the struct
 * comment for the exact construction). Angles are written in DEGREES, matching
 * Scene_Camera, so the result feeds Scene_RenderMapToIndex8Camera unchanged.
 */
void Scene_FollowCamera(Scene_Camera *out, const Scene_FollowRig *rig);

/*
 * Scene_FlushMungeCache — free the baked-surface cache and forget its map /
 * colormap key. The scene flushes automatically when the map or colormap
 * signature changes; call this when a caller replaces either out of band
 * (map reload, texture/palette swap) or at teardown.
 */
void Scene_FlushMungeCache(void);

/*
 * Scene_SetBakeBudget — how many texels of lit surfaces one frame may bake before faces that
 * still lack theirs are drawn from a coarser mip until a later frame. 0, the default unless
 * SCENE_BAKE_BUDGET says otherwise at build time, is no limit, and always the exact picture.
 */
void Scene_SetBakeBudget(uint32_t texelsPerFrame);

/* The particles to draw among the actors of Scene_RenderMapToIndex8Entities, NULL for none.
 * Moving them (Ren_ParticleThink) is the caller's, once per frame and before the picture. */
struct Ren_ParticlePool;
void Scene_SetParticles(struct Ren_ParticlePool *pool);

/* The "scene:" and "entities:" lines of every rendered frame: 1 unless SCENE_FRAME_LOG says
 * 0 at build time. */
void Scene_SetFrameLog(int on);

/*
 * Scene_RenderMapToIndex8 — render one view of `map` into an INDEX8 buffer.
 *
 *   map        a loaded map (read-only). Its BSP is traversed from the root.
 *   w, h       framebuffer dimensions in pixels; `fb` is w*h bytes, stride w.
 *   fb         destination, caller-owned, w*h bytes. Cleared to index 0 first.
 *   facesDrawn receives the number of opaque faces that projected in front of
 *              the near plane and had spans emitted. May be NULL.
 *
 * Camera: the exterior AABB camera described in scene.c (unchanged default).
 *
 * Returns the number of faces drawn (>= 0), or -1 on a bad argument, an empty
 * map (no faces or no BSP), or a scratch-allocation failure.
 */
int Scene_RenderMapToIndex8(const Map *map, int w, int h, uint8_t *fb, int *facesDrawn);

/*
 * Scene_RenderMapToIndex8Camera — same world pass, with the eye pose supplied
 * by the caller instead of derived from the map AABB.
 *
 *   cam        explicit camera, or NULL for the exterior default used by
 *              Scene_RenderMapToIndex8. Its fovDeg (when > 0) also overrides the
 *              projection's vertical field of view; 0 keeps the scene default.
 *
 * Everything else (near/far, collection, painter's-algorithm order, texture
 * resolution and fallback) is identical, so the only differences between a
 * default and an overridden render are the eye pose and (optionally) the FOV.
 * That is what makes the differential honest: the override changes the camera
 * and nothing else.
 */
/* Draw each actor's own animation cursor instead of an elapsed-clock frame. */
void Scene_UseEntityCursors(int on);

/* Adds faces that no BSP leaf holds (moving brushes) to the collected set and returns
 * the new count; see WorldEffects_MergePolyFaces. NULL = none. */
typedef int (*Scene_FaceMergeFn)(const struct Map *map, const float eye[3],
                                 void *faces /* WorldFace[] */, int count, int cap);
void Scene_SetFaceMerge(Scene_FaceMergeFn fn);
/* The same for the GPU renderer, without a list to put them into (WorldEffects_PolyFaces). */
typedef int (*Scene_BrushFacesFn)(const struct Map *map, const float eye[3], void *worldFaces, int max);
void Scene_SetBrushFaces(Scene_BrushFacesFn fn);

/* Scene_SetAnimTime — drive sprite animation at `seconds` of elapsed level time
 * (>=0); <0 = static (the state's start frame). This is the caller-provided clock:
 * the scene lane owns no clock of its own, so the caller accumulates the frame dt
 * into it (retail keeps its own global float clock DAT_006bc64c advanced by
 * DAT_006bc684 per frame, animation.md §1 — not modelled here, see the PD note in
 * scene.c). It drives BOTH the def_sprite prop pass and the runtime-entity pass
 * through Anim_FrameAt / Anim_FrameAtFrame, so props and actors animate on one
 * clock. */
void Scene_SetAnimTime(float seconds);
/* 1 = through the IR goggles: warm actors glow red. */
void Scene_SetHeatVision(int on);
/* Flags of the BSP's faces are not what they were: a saved level has been put over the fresh one. */
void Scene_FacesChanged(void);
/* The pictures have a clock of their own in retail (0x6b82a4, 0x486670), which also runs while the
 * game stands still and never goes back. Liquids and glowing lights follow it. Call this before
 * each picture with the seconds since the last; without it they follow Scene_SetAnimTime. */
void Scene_RunPictures(float seconds);

/* With a second processor the sprites and what else is drawn over the world can be left for later:
 * after Scene_LeaveRow(1) the next picture lacks them, and perhaps some of the world. Then
 * Scene_RowBands says into how many bands to cut what is left, and Scene_RowBand(row, i) draws band
 * i into the same buffer, on any processor. 0 = the picture is finished. PAL_Video_UpdateAfter has
 * to follow at once: it sees to the world, and the next picture but one uses `row` again. */
void Scene_LeaveRow(int leave);
int  Scene_RowBands(int *row);
void Scene_RowBand(int row, int band);

int Scene_RenderMapToIndex8Camera(const Map *map, int w, int h, uint8_t *fb,
                                  int *facesDrawn, const Scene_Camera *cam);

/*
 * Scene_ActorSprite — one runtime sprite actor to composite over the world pass
 * (Phase 3 C11: the player/enemy billboard path). The values come from the live
 * engine's client-actor record: origin = the actor origin (entity +0x68/6c/70),
 * the `.SFD` sheet + frame are what the entity's animation state resolves to
 * through ANIMS.SEQ (e.g. the COMPANY spawn player reads state 258
 * `player_stand_wait`, frame 1486 -> Waits.sfd frame 7).
 *
 *   sfdName     bare `.SFD` name (resolved as "sprites\<name>.sfd", the same
 *               path the SEQ lane's Seq_SfdPath builds); NOT a raw path.
 *   frameIndex  frame inside that sheet (the SEQ frame record's sfdFrameIndex).
 *   origin      world anchor (world units), the actor's feet.
 *   size        full world-space HEIGHT of the quad; <= 0 means "the frame's
 *               pixel height at 1 world unit per pixel" — the same size
 *               convention scene_draw_sprites uses for static props.
 *
 * The frame's originX/originY anchor is applied exactly as for props
 * (dx = w/2 - originX along view-right, dy = originY - h/2 along view-up), the
 * quad is camera-facing (SPRITE_TYPE_CAMERA) and reads colormap row 0 of the
 * installed 64x256 table — the same colormap-row convention as props.
 */
typedef struct {
    const char *sfdName;
    int         frameIndex;
    float       origin[3];
    float       size;
} Scene_ActorSprite;

/*
 * Scene_RenderMapToIndex8Actors — the world pass of
 * Scene_RenderMapToIndex8Camera plus `actorCount` sprite actors composited
 * AFTER the world/prop pass (so they cover geometry, Z-buffer permitting), into
 * the same framebuffer and (when present) the same 16-bit Z stage.
 *
 * Returns the number of faces drawn (>= 0) or -1 on a bad argument, exactly as
 * Scene_RenderMapToIndex8Camera. An actor whose sheet or frame fails to load
 * is skipped (logged through PAL_Log); it is not an error. actors may be NULL
 * or actorCount 0, which makes this identical to the Camera entry point.
 */
int Scene_RenderMapToIndex8Actors(const Map *map, int w, int h, uint8_t *fb,
                                  int *facesDrawn, const Scene_Camera *cam,
                                  const Scene_ActorSprite *actors,
                                  int actorCount);

/* ------------------------------------------------------------------ */
/* Runtime entities (Phase 3 C11)                                      */
/* ------------------------------------------------------------------ */

/* entity/entity.h — the runtime pool the engine spawns into. Forward-declared so
 * this header does not pull the entity lane (and everything entity.h pulls);
 * scene.c includes the real header. Borrowed, read-only. */
struct EntityPool;

/*
 * How one entity's drawn frame was chosen. The order is the priority order:
 *
 *   FRAME        the entity's own frame cursor, `+0x08`, read as an index into
 *                the `.SEQ` frame table. This is the authoritative cursor
 *                (animation.md §0.7 "the authoritative one lives on the entity
 *                (+0x08/+0x0c)", §6.1, §6.3 — the retail driver FUN_00475c70
 *                advances exactly this field). Used only when the class-keyed
 *                union at +0x08 is NOT the polyobj arm (entity.h +0x08 /
 *                actor-entity.md §5: `+0x11c` bit 15 selects the polyobj index).
 *   STATE        the current state's start frame, `Seq_FrameForState(+0x04)` —
 *                what SEQ_SetState/SEQ_SetNextState write into +0x08 alongside
 *                the state (animation.md §6.2), used when the cursor is unusable
 *                (polyobj arm, or an out-of-range index).
 *   TYPEKV       fallback: the entity's map `type` key value (entity +0x134 ->
 *                Map_FindKey) resolved as a `.SEQ` animation name, start frame.
 *                This is the pinned actor-defs.md §2 chain, i.e. exactly what the
 *                def_sprite prop pass draws, reached from the entity side.
 *   ACTORTYPEKV  fallback: the `actortype` key value resolved as a `.SEQ` name,
 *                start frame. Retail resolves the actortype through the pcode
 *                Services table, not `.SEQ`; the sprite names that happen to be
 *                both (COMPANY: w_shotgun, i_medical_kit, w_chain_gun, ...) are
 *                the ones this fallback can draw, and it is the brief's "type
 *                sprite (actortype KV) at frame 0". "Frame 0" is the first frame
 *                of that animation's chain (its start-frame record), not literal
 *                `.SFD` frame 0: the two differ for 9 of the 10 COMPANY `type`
 *                names (e.g. c_officechair -> state 828 -> frame 3720 ->
 *                Sprite3h frame 0, b_gurney_pillow -> state 742 -> frame 3613).
 *   ANIM         the frame the state's chain shows at the animation clock
 *                (Scene_SetAnimTime): `Anim_FrameAtFrame(+0x04, elapsed)` walked
 *                from the state's start frame. This is the ANIMATED frame and it
 *                takes precedence over FRAME/STATE whenever a clock is set
 *                (elapsed >= 0) AND the entity carries a real, non-polyobj state,
 *                because the port has no entity tick to advance the +0x08 cursor
 *                (retail advances it in FUN_00475c70, animation.md §6.3) so the
 *                cursor is static here. Polyobj actors are excluded from that
 *                driver (animation.md §11) and keep their static frame; a state of
 *                0 (not set) and an unset clock (elapsed < 0) also keep the static
 *                FRAME/STATE/KV frame, so a static render is byte-identical to the
 *                pre-animation pass.
 *
 * A state of 0 counts as NOT SET. `.SEQ` animation 0 is the `-NIL-` placeholder
 * (start frame 0, `default.sfd` frame 0, `next` self-loop, duration 0 —
 * animation.md §0.3/§6.3 "exactly one frame has next == 0 (frame 0 itself, the
 * -NIL- self-loop)") and Entity_Init leaves +0x04 at 0, so 0 is the uninitialised
 * value, not an animation.
 */
#define SCENE_ENTSRC_FRAME        0
#define SCENE_ENTSRC_STATE        1
#define SCENE_ENTSRC_TYPEKV       2
#define SCENE_ENTSRC_ACTORTYPEKV  3
#define SCENE_ENTSRC_ANIM         4   /* state chain advanced by the anim clock  */

/* Per-entity records kept for the census (spot-checks, tests). Bounded: the
 * summary counters always cover every entity. */
#define SCENE_ENTITY_DRAW_LOG_MAX 32

typedef struct {
    int   slot;             /* pool slot                                  */
    int   state;            /* entity +0x04 as read                       */
    int   cursor;           /* entity +0x08 as read (polyobj arm included)*/
    int   source;           /* SCENE_ENTSRC_*                             */
    int   frameIndex;       /* .SEQ frame-table index actually used       */
    int   sfdFrameIndex;    /* frame index inside the .SFD                */
    int   wrote;            /* framebuffer pixels written (0 = off-screen)*/
    int   polyobj;          /* +0x11c bit 15 (the +0x08 union arm)        */
    float origin[3];        /* entity +0x68/6c/70                         */
    float screenX;          /* projected origin x (centre-0.5 convention) */
    float screenY;          /* projected origin y                         */
    float size;             /* world-space quad height actually used      */
    char  sfd[24];          /* resolved .SFD name                         */
} Scene_EntityDraw;

typedef struct {
    int live;               /* slots carrying ENTITY_FLAG_IN_USE          */
    int attempted;          /* entities whose state/name resolved to a frame */
    int drawn;              /* entities that wrote at least one pixel     */
    int noState;            /* no state and no resolvable fallback name   */
    int unresolved;         /* resolved name/frame but no usable .SFD frame */
    int loadFailed;         /* the .SFD itself could not be loaded         */
    int polyobjUnion;       /* +0x11c bit 15 set (cursor not a frame)     */
    int overlapProp;        /* drawn entities whose world actor is a
                             * `def_sprite` prop the prop pass already drew */
    int listed;             /* records filled in `draws`                   */
    Scene_EntityDraw draws[SCENE_ENTITY_DRAW_LOG_MAX];
} Scene_EntityStats;

/*
 * Scene_RenderMapToIndex8Entities — the world pass plus every LIVE runtime entity
 * from the engine's EntityPool, composited after the map/prop sprites and after
 * the explicit `actors` list (painter order, no Z stage: later draws overwrite).
 *
 * For each slot carrying ENTITY_FLAG_IN_USE (the same +0x11c bit 31 test
 * Actor_TickEntities / World_Tick use), the entity's animation state is read from
 * the setAnim-anchored fields — +0x04 current state, +0x08 frame cursor (with the
 * +0x11c bit 15 polyobj qualifier) — resolved through `.SEQ` to a `.SFD` frame,
 * and drawn with Sprite_DrawQuad camera-facing at the entity origin
 * (+0x68/6c/70) with the same anchor and colormap-row conventions as props.
 * +0x0c (the animation deadline, -1 = stopped) selects no frame — the cursor is
 * authoritative — and is read for diagnostics only.
 *
 * SIZE (PORT DECISION, see the SCENE_ENT_SIZE_* note in scene.c): the quad height
 * is the `.SFD` frame's pixel height at the scene's 1-world-unit-per-pixel
 * convention, multiplied by the entity's `vscale` (+0x128, PINNED `vscale` spawn
 * KV, init 1.0). The collider extent (+0xdc radius / +0xe0 height, both init 2.0)
 * is NOT used: it is a collision capsule, and at 1 unit/pixel it would draw every
 * entity two pixels tall.
 *
 * An entity with no resolvable sprite (no state, no fallback name, a missing or
 * malformed `.SFD`, a bad frame index) is counted and skipped — never fatal.
 *
 *   pool       the engine's pool (Engine_EntityPool()); NULL disables the pass,
 *              which makes this identical to Scene_RenderMapToIndex8Actors.
 *   outStats   optional census, zeroed and filled by this call; NULL is allowed.
 *
 * Returns the number of faces drawn (>= 0) or -1 on a bad argument, exactly as
 * Scene_RenderMapToIndex8Camera.
 */
int Scene_RenderMapToIndex8Entities(const Map *map, int w, int h, uint8_t *fb,
                                    int *facesDrawn, const Scene_Camera *cam,
                                    const Scene_ActorSprite *actors,
                                    int actorCount,
                                    const struct EntityPool *pool,
                                    Scene_EntityStats *outStats);

/* ------------------------------------------------------------------ */
/* Renderer option sinks (Video-menu type-4 callbacks)                 */
/* ------------------------------------------------------------------ */
/*
 * The Video menu's two type-4 choices write renderer globals, NOT cvars
 * (menu-values.md §3.2). Retail's item callbacks are the only writers:
 *   Blit Overlays  0x4449a0 -> pair (force_on @0x69920c, force_off @0x6991cc)
 *   Screen Size    0x444f20 -> scale DAT_006bc5d4 (+ nudge DAT_006b8068, and
 *                  the statbar sprite bit-0x80 toggle 0x41d8c0(1)/(0) on indices 5/6)
 * The port has NO consumer for these yet: the blit_overlays decision
 * (tnp_decompiled.c:134383/:134560), the animated screen scale DAT_006b81e4
 * (:116309) and the statbar sprite bit 0x80 toggled by 0x41d8c0 are not ported. So this is a
 * MINIMAL SINK: it stores exactly the pinned globals the callbacks write and
 * exposes them for a future consumer and for tests. No render effect is invented
 * here — the 0x41d8c0 request is recorded, not acted on. Wiring the menu to
 * these (re-seed on Video open, push on adjust) is the engine lane's, not here.
 */

/* Blit Overlays index -> (force_on, force_off) pair, exactly 0x4449a0:
 *   0 AUTO -> (0.0, 1.0)   1 ON -> (1.0, 0.0)   2 OFF -> (0.0, 0.0).
 * An out-of-range index is a no-op. */
void  Scene_SetBlitOverlays(int index);
/* Read back the stored pair (either argument may be NULL). */
void  Scene_GetBlitOverlays(float *force_on, float *force_off);
/* Re-seed the menu index from the pair, exactly as the Video open callback
 * 0x444820 does: (force_off != 0) ? 0 : ((force_on != 0) ? 1 : 2). */
int   Scene_BlitOverlayIndex(void);
/* The consumer rule at :134383/:134560: if force_off <= 0.5 the choice forces
 * blit overlays to (force_on > 0.5); otherwise AUTO defers to auto-detect.
 * Returns 1 (force on), 0 (force off) or -1 (AUTO / defer to auto-detect). */
int   Scene_BlitOverlayDecision(void);

/* Screen Size index -> scale, exactly 0x444f20: {0.5,0.6,0.7,0.8,0.9,1.0,1.0}.
 * Indices 5 and 6 also request the statbar sprite bit-0x80 toggle 0x41d8c0(1)/(0); the
 * request is recorded, not acted on (consumer not ported). The scale sink
 * DAT_006bc5d4 is updated and the nudge DAT_006b8068 set to +0.8 when the scale
 * rises, -0.8 when it falls, unchanged when equal — exactly the callback. An
 * out-of-range index is a no-op. */
void  Scene_SetScreenSize(int index);
float Scene_ScreenScale(void);        /* DAT_006bc5d4 (retail init 1.0, :114908) */
float Scene_ScreenScaleNudge(void);   /* DAT_006b8068 */
int   Scene_ScreenSizeFlags(void);    /* last 0x41d8c0 arg: 1 = clear request, 0 = set request, -1 none */
int   Scene_ScreenSizeIndex(void);    /* last index written (6 until first set) */

#ifdef __cplusplus
}
#endif

#endif /* TNP_SCENE_H */
