/*
 * camera.h — shipping follow-camera POSITION state machine (Phase 3 camera lane).
 *
 * WHAT THIS IS. A standalone, allocation-free C11 port of the POSITION subset of
 * the shipping gameplay follow camera, recovered from the pcode service
 * `CameraUpdatePosition` (SCRIPTS.RPC 0x1151f) in
 * research/notes/analysis/camera-pcode.md, adversarially verified in
 * research/notes/verification/camera-pcode.md (verdict PASS WITH FINDINGS; the
 * headline "desired XY = target XY, no behind-offset" is upheld).
 *
 * The camera is a physics actor: the recovered service writes the camera's
 * velocity and writes position only on the reach-snap branches; the engine's
 * integrator advances position otherwise. This module reproduces that service-side
 * math — no PAL, no entity/scene/engine dependency, only <math.h>. No global
 * state, no malloc: the whole state is a caller-owned CameraFollowState passed in
 * and out.
 *
 * LIVE CALLER. engine_frame.c `camera_follow_step()` drives this service once per
 * frame (post world tick) and feeds the resulting eye ORIGIN to the renderer and
 * the audio listener. The caller owns the persistent CameraFollowState, seeds it
 * from the calibrated overhead pose, and integrates pos += vel*dt per the caller
 * contract below. The view ANGLES stay the existing calibrated source
 * (Scene_FollowCamera); this module still produces position only.
 *
 * SCOPE — POSITION ONLY. The view-angle / look-down-pitch plumbing is UNRESOLVED
 * (camera-pcode.md §6.1: the entity->client-record angle sync is not traced, so
 * it is unknown whether the render view reads self[42], self[52], or the
 * self[49..51] cone). Per the note's own gate ("Do NOT wire the look-down pitch
 * into the view until §6.1 is resolved", §7) this module implements NO view
 * angles, NO pitch/tilt, NO look-down. The multi-sub-branch tilt/view math
 * (§4.4, verification §2) is OUT OF SCOPE and deliberately absent.
 *
 * ---------------------------------------------------------------------------
 * EVIDENCE GRADE OF EVERY CONSTANT AND STEP
 *   V            = shown by pcode at a cited offset in camera-pcode.md.
 *   PORT         = port interface decision (the note is silent on the C surface).
 *   (uncited)    = none; nothing here is invented.
 *
 * V constants (camera-pcode.md §3, §4.1-4.3, §7):
 *   height presets {384, 256, 128}            §3 (0x1167a-0x1168a), §7
 *   floor pad 128 (player.z + height + 128)   §4.1 (0x11a94-0x11ab3), §7
 *   Z spring rate 5                           §4.2 (0x11b8f-0x11c09), §7
 *   XY spring rate 7.5 (= d*5 then *1.5)      §4.3 (0x11c0b-0x11cb7), §7
 *   slew {1200, 2400}                         §4.2, §7
 *   Z sentinel ceiling 999999                 §4.2 (0x11ba8-0x11bb1, per audit L2)
 *   snap-on-reach (strict >/<)                §4.2 + audit L2 (0x11be6-0x11c09)
 *   XY snap when d < 2*radius                 §4.3, §7
 *   desired XY = target XY verbatim           §0/§4.1 (0x11a56-0x11a60)
 *
 * PORT interface decisions (the note pins the math, not the C surface):
 *   - The three structs (Vec3 / State / Target / Params) and the field names.
 *   - `momentumMax` is an INPUT, not a constant: nat[12] a_momentummax is read by
 *     the service (§2), so the slew threshold `speed < momentumMax/2` takes it from
 *     the caller rather than baking a value into the service. The engine caller
 *     supplies the pinned default 300.0f (decomp 97, FUN_00401170 registers
 *     a_momentummax = 0x43960000 = 300.0); see engine_frame.c. The service itself
 *     stays value-agnostic.
 *   - `heightAdjust` (the §3 aimdown `adj` in {0,-64}) is an INPUT, not derived
 *     here: the pitch->adj selection is V-pinned (§3), but its pitch source is
 *     view bridge (§6.1), so the position function takes the already-chosen adj.
 *   - The §4.1 "desired Z stays at current unless self.z above preset OR target
 *     flags 0x800/!8" conditional is NOT modelled: those flag bits' triggering
 *     conditions are explicitly unresolved (§6.3). This port follows the note's
 *     sanctioned §7 subset, which always targets player.z + H + adj then floor-
 *     clamps. Disclosed, not invented.
 *   - The `local3 & 8` gate on the XY *position* snap (audit L1) is NOT modelled
 *     (same unresolved flag family, §6.3); per §7 the position+velocity snap both
 *     fire when d < 2*radius.
 *
 * FAITHFUL ASYMMETRY (V, not a bug to "fix"). The recovered service sets Z and
 * XY velocity and lets the engine integrate; it writes position (self[28], and
 * self[26..27] for XY) ONLY on the snap branches (0x11bf5/0x11c06 and the XY
 * close snap). Camera_Follow reproduces that: non-snap frames set velocity and
 * leave pos untouched; snap frames write pos and zero/set velocity. The caller
 * must integrate pos += vel*dt between calls. The interaction with the engine's
 * physics integrator is a disclosed residual (§6), not resolved here.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The pcode
 * is cited by address as specification only; nothing here is copied from a
 * binary.
 */
#ifndef TNP_CAMERA_H
#define TNP_CAMERA_H

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Pinned constants (V)                                                */
/* ------------------------------------------------------------------ */

/* Height presets, engine distance word (camera-pcode.md §3, §7). Named by value:
 * the note maps slot[-5] bits to {384,256,128} but assigns no high/mid/low
 * semantics beyond magnitude, so no such label is invented here. */
#define CAMERA_HEIGHT_384 384.0f   /* slot[-5] & 0x01000000 (0x1167a) */
#define CAMERA_HEIGHT_256 256.0f   /* slot[-5] & 0x00004000 (0x1168a) */
#define CAMERA_HEIGHT_128 128.0f   /* slot[-5] & 0x02000000 (0x11668) */

/* Floor clamp pad: desired.z is raised to player.z + player.height + 128
 * (camera-pcode.md §4.1 0x11a94-0x11ab3, §7). */
#define CAMERA_FLOOR_PAD 128.0f

/* Spring rates (camera-pcode.md §4.2 local19=5; §4.3 d*5 then *1.5 = 7.5). */
#define CAMERA_Z_SPRING_RATE   5.0f
#define CAMERA_XY_SPRING_RATE  7.5f

/* Velocity slew clamps (camera-pcode.md §4.2, §7). */
#define CAMERA_SLEW_SLOW 1200.0f
#define CAMERA_SLEW_FAST 2400.0f

/* a_momentummax default: FUN_0042f910(&DAT_006e9600,"a_momentummax",
 * 0x43960000,0) at decomp 99; 0x43960000 = 300.0f. Also
 * PHYS_PH_SLOPESLIDE_DEFAULT. Caller default; no live cvar override is pinned. */
#define CAMERA_MOMENTUM_MAX_DEFAULT 300.0f

/* Sentinel ceiling on desired Z (camera-pcode.md §4.2, 0x11ba8-0x11bb1 per audit
 * L2). A no-op for normal world coordinates; reproduced verbatim. */
#define CAMERA_Z_SENTINEL 999999.0f

/* ------------------------------------------------------------------ */
/* State / inputs (PORT surface)                                       */
/* ------------------------------------------------------------------ */

typedef struct CameraVec3 {
    float x, y, z;
} CameraVec3;

/* Camera state: position (self[26..28]) and velocity (self[29..31]). No global
 * state lives here — the caller owns and passes it in. */
typedef struct CameraFollowState {
    CameraVec3 pos;
    CameraVec3 vel;
} CameraFollowState;

/* Target (player) state the follow reads. Field provenance:
 *   pos    target origin, member[26..28] (V, §4.1)
 *   height target.height, member[56] (V, floor clamp §4.1)
 *   radius target.radius, member[55] (V, XY snap threshold §4.3)
 *   speed  target.speed (V, slew selection §4.2)
 *   vel    target velocity, member[29..31] (V, copied on XY snap §4.3 / audit L1) */
typedef struct CameraFollowTarget {
    CameraVec3 pos;
    float      height;
    float      radius;
    float      speed;
    CameraVec3 vel;
} CameraFollowTarget;

/* Per-frame parameters.
 *   heightPreset  H in {CAMERA_HEIGHT_384/256/128} (V).
 *   heightAdjust  adj in {0, -64} (§3 aimdown). INPUT: the pitch->adj rule is
 *                 V-pinned, but the pitch source is part of the unresolved view
 *                 bridge (§6.1), so the caller supplies it.
 *                 Pass 0 for the level / position-only case.
 *   momentumMax   nat[12] a_momentummax. INPUT: the service stays value-agnostic;
 *                 the engine caller passes the pinned default 300.0f (decomp 97).
 *   dt            FrameTime, nat[7] (seconds). */
typedef struct CameraFollowParams {
    float heightPreset;
    float heightAdjust;
    float momentumMax;
    float dt;
} CameraFollowParams;

/*
 * Advance the follow camera by one frame, in place.
 *
 * Reproduces camera-pcode.md §7 (the sanctioned pinned subset), with the audit
 * corrections L1 (XY velocity copy ungated), L2 (strict snap comparisons; sentinel
 * cap applied to desired Z before the spring), and the §4.2/§4.3 order (Z spring
 * then XY spring, sharing one slew).
 *
 *   desired.x = target.pos.x                       (V, no behind-offset)
 *   desired.y = target.pos.y                       (V, no behind-offset)
 *   desired.z = target.pos.z + H + adj
 *   desired.z = max(desired.z, target.pos.z + target.height + 128)   floor clamp
 *   desired.z = min(desired.z, 999999)            sentinel ceiling (audit L2)
 *   slew = (target.speed < momentumMax/2) ? 1200 : 2400
 *   -- Z spring (rate 5; velocity, snap writes position) --
 *   vz = clamp((desired.z - cam.pos.z) * 5, -slew, +slew)
 *   cam.vel.z = vz; newz = cam.pos.z + vz*dt
 *   if (vz >= 0 && newz > desired.z) { cam.pos.z = desired.z; cam.vel.z = 0 }
 *   if (vz <  0 && newz < desired.z) { cam.pos.z = desired.z; cam.vel.z = 0 }
 *   (non-snap: caller integrates cam.pos.z += vz*dt)
 *   -- XY spring (rate 7.5, velocity only) --
 *   d = sqrt(dx*dx + dy*dy),  dx = desired.x - cam.pos.x, dy = desired.y - cam.pos.y
 *   if (d < target.radius * 2):                   snap-on-close
 *       cam.pos.x = target.pos.x; cam.pos.y = target.pos.y
 *       cam.vel.x = target.vel.x; cam.vel.y = target.vel.y
 *   else:
 *       speed = min(d * 7.5, slew)
 *       ang   = atan2(dy, dx)                     (angleToActor, radians)
 *       cam.vel.x = speed * cos(ang)
 *       cam.vel.y = speed * sin(ang)
 *
 * NULL `cam`, `target`, or `params` is a no-op. dt == 0 leaves every position
 * unchanged (newz == pos, so no snap) while still recomputing velocity.
 */
void Camera_Follow(CameraFollowState *cam,
                   const CameraFollowTarget *target,
                   const CameraFollowParams *params);

#ifdef __cplusplus
}
#endif

#endif /* TNP_CAMERA_H */
