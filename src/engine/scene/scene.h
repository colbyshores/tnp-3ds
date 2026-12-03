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
 * derived from its textureId, so geometry always shows. Lightmaps, dimmers,
 * translucency and the per-16-pixel perspective re-derivation are later slices.
 * Translucent faces are skipped this slice.
 *
 * Platform surface: PAL only (PAL_Mem_Alloc / PAL_Mem_Free for the transient
 * collected-face scratch). No libc, no libm, no stdio. Portable C11.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative.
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
 *   pitch  = -atan2(height, boom)              (looks down at the player)
 *   roll   = 0
 * which points the view axis straight at the player: the camera-to-player vector
 * is forward*boom - (0,0,1)*height, and -atan2(height,boom) is exactly its
 * elevation. Larger height / smaller boom => steeper look-down and a nearer,
 * larger player — the raise/lower sweep direction CAMERA_SWEEP.md §4 measures.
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
/* Scene_SetAnimTime — drive actor-sprite animation at `seconds` (>=0); <0 = static
 * (the state's start frame). Applies to the def_sprite pass via Anim_FrameAt. */
void Scene_SetAnimTime(float seconds);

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

#ifdef __cplusplus
}
#endif

#endif /* TNP_SCENE_H */
