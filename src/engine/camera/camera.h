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
 * contract below. The view-angle path is a separate update in the same caller: it
 * runs the camera actor's entity-angle update, mirrors the camera entity angles
 * into the console player's CLACTORS record, and the renderer reads that record
 * back (COPY_ONLY) for the view pitch (see the view-angle section). Scene_FollowCamera
 * remains the source of yaw/roll and of the default pitch until the caller overrides
 * the pitch from the transported record.
 *
 * SCOPE — POSITION + VIEW ANGLE. The position subset is §7. The view-angle hop is
 * pinned as retail evidence (verification/camera-escalation.md): the camera entity
 * pitch/yaw (+0xa8/+0xa4) reach the selected CLACTORS record (+0x10/+0x0c) through
 * the shipping entity delta (SV_WriteEntityDelta mask 0x40 pitch / 0x80 yaw,
 * CL_ReadEntityDelta), and CL_UpdateConsolePlayerCamera (COPY_ONLY under
 * cl_ClientSideCamera==0) SELECTS the view record by scanning CLACTORS +0x28 for
 * present|camera (bit31|bit30) and copies that record's +0x10/+0x0c to the view
 * pitch/yaw. The camera flag (bit30) is set on the camera entity's +0x11c by the
 * `Camera` pcode (self[71] |= 0x40010060) and mirrored to +0x28 by the delta, so
 * the view reads the CAMERA entity's own record — CAM_Init spawns the camera as a
 * separate entity. The caller runs that transport: it tracks a camera actor (the
 * CameraAngleState below holds the camera entity's +0xa8/+0xa4 angles), writes them
 * into a DEDICATED camera-actor CLACTORS record (+0x10/+0x0c, flagged present|camera),
 * and the view reads that record back via the COPY_ONLY tilt-90 mapping. The port
 * spawns a camera entity and uses its CLACTORS slot as
 * the camera actor's record rather than overwriting the console player's record;
 * the retail camera entity index is dynamic (Actor_Create), not a pinned constant.
 * The one synthesized step is the camera entity ANGLE SOURCE: the pcode service
 * `CameraUpdatePosition` is not executable in the port, so the camera actor's
 * entity angles are produced by the validated synthesized source (look-down tilt §3
 * + the constant-rate entity-angle slew FUN_0046f1b0) rather than by running the
 * service. The transport itself (entity -> dedicated CLACTORS record -> COPY_ONLY
 * view) is the pinned route. NOT modelled (no
 * invention): the nat[2] mode bit (slot[-5] bit 28) that selects the tilted-look
 * vs level branch, the local3 hysteresis bits (128/256) that gate the
 * destination/rate writes, and the branch-dependent slew-rate values — see the
 * view-angle section below.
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

/* ------------------------------------------------------------------ */
/* Camera actor view angle (entity angles + transport + synthesized src) */
/* ------------------------------------------------------------------ */
/*
 * The shipping view angle reaches the render through a transport, not a direct
 * write. The shipping path is COPY_ONLY (cl_ClientSideCamera==0): the camera
 * entity's pitch (+0xa8) and yaw (+0xa4) are carried by the entity delta into the
 * selected CLACTORS record (+0x10 / +0x0c) and copied to the view by
 * CL_UpdateConsolePlayerCamera (verification/camera-escalation.md §B; decomp
 * SV_WriteEntityDelta snapshot_v2 107387-107416, CL_ReadEntityDelta 24761-24791,
 * COPY_ONLY 0x414ff0 (snapshot 19135-19148)). The caller models that transport: it tracks a camera
 * actor (CameraAngleState below = the camera entity's +0xa8/+0xa4 angles), writes
 * them into a dedicated camera-actor CLACTORS record (flagged present|camera), and
 * the view reads that record back (COPY_ONLY, tilt-90).
 *
 * WHAT IS STILL SYNTHESIZED (the one disclosed gap): the camera entity ANGLE
 * SOURCE. In retail the pcode service `CameraUpdatePosition` writes the slew
 * destinations self[52] (+0xd0, look-down tilt) and self[54] (+0xd8, yaw) and
 * FUN_0046f1b0 slews the entity angles toward them. Executing the service on the
 * port VM was attempted (2026-12-06) and is BLOCKED, not merely unbuilt:
 *   (1) The service faults on unregistered prims before it ever writes self[52]/
 *       self[54]: copyFloatToInt (FUN_0045a330) at 0x11617 on the cameraCode==706
 *       path, findNonThinkingVisible (FUN_0046b4d0) at 0x11582 on the default
 *       path (PCVM_PRIM_UNREGISTERED, vm.c:449/948). Ten normal-path prims are
 *       unregistered: copyIntToFloat (FUN_0045a370), findActor (FUN_0044efc0:
 *       present && +0x54&m1 && +0x58&m2 scan, pushes indices + count),
 *       cameraAngleAdjust (FUN_0046ce90: wrap to [-90deg,270deg)),
 *       cameraAngleAdjust2 (FUN_0046cf20: wrap to [-180deg,180deg)), spawnXYZ
 *       (FUN_0044e410: Actor_Create at xyz with self yaw, stamps spawner +0x24),
 *       angleToActor (FUN_0046cc60: 2D yaw in [0,2pi)), crossProduct (0x117f0),
 *       dotProduct (0x1188e/0x118c7). Their semantics are pinned
 *       from the retail bodies and PcodePrims_Register/RegisterMulti are public,
 *       so this half is closable — but it does not make the service runnable (2).
 *   (2) The load-bearing mode is unpinned: cameraCode (SCRIPTS.RPC Nats nat[16],
 *       int) gates the service at 0x11552 (==706 skips the trace block at
 *       0x1155a-0x115b0). No writer of it exists: "cameraCode" is not a console
 *       variable in tnp.exe (nats bind lazily to same-named cvars, default 0,
 *       FUN_00459a60), the full SCRIPTS.RPC disassembly (345 services + 1242
 *       routines) contains zero writes to nat[16], and no shipped config sets it;
 *       after object load it becomes a console variable, so the default 0 is
 *       inferred, not pinned. On the default path the service aborts at the
 *       unregistered findNonThinkingVisible (0x11582) before the angle state
 *       machine (0x11a00/0x11aba) runs; the 0x1155a +pi add is paired with a
 *       0x11587 subtract on normal return, so the earlier "hysteresis lock" claim
 *       was wrong. The mode's normal-play writer remains unpinned, so the angle
 *       output cannot be reproduced without inventing it.
 *   (3) Even with 706 assumed, the service mutates live world state outside this
 *       lane: the player's member[41] yaw wrap (0x11b19-0x11b24), a conditional
 *       temp-actor spawn/remove (0x11c67/0x11c7a), and the findActorsInRange
 *       watchdog's member[25]/member[86] writes + playSound (0x115d1-0x11606).
 *   The VM dispatch itself is NOT the gap: Object_FindService + entry codeAddr+1
 *   + PcodeVm_SetSelf reproduce retail PC_CallService (FUN_00459470, decomp
 *   79826-79846: args -> AMsgParm1..4 nats, return nat[1], height out nat[4])
 *   exactly, and the World driver already runs SCRIPTS.RPC services that way
 *   (world.c world_run_bound). So Camera_AnglesUpdate below reproduces the same
 *   destinations and the same constant-rate slew to fill the camera actor's
 *   entity angles. The transport downstream of those angles is real; only their
 *   production is synthesized.
 *
 * EVIDENCE GRADE:
 *   V      = shown by code at a cited pcode offset / decomp line.
 *   PORT   = port interface decision (the note is silent on the C surface).
 *
 * V facts:
 *   tilt = CameraTilt + {+7 if player pitch>0, -10 if <0, 0}   §3 (0x11691-0x116be)
 *   CameraTilt default 25, clamp [0,25]                        camera.md §5/§6
 *   constant-rate entity-angle slew (sign*dt*rate, arrival/cross snap)
 *                                       FUN_0046f1b0 (snapshot_v2 97676-97785)
 *   entity +0xa8 <- dest +0xd0 rate +0xc4; +0xa4 <- +0xd8 rate +0xcc
 *                                       FUN_0046f1b0 / camera-wiring F6
 *   entity +0xa8/+0xa4 -> CLACTORS +0x10/+0x0c (delta mask 0x40/0x80)
 *                                       camera-escalation.md §B (107387-107416 /
 *                                       24761-24791)
 *   CLACTORS +0x10/+0x0c -> view pitch/yaw (COPY_ONLY)         snapshot_v2 19228-19229
 *   view pitch = entity pitch - 90 (tilt-90)   camera-escalation.md / camera-angles.md §2
 *
 * NOT modelled (disclosed, not invented):
 *   - The nat[2] mode bit (slot[-5] bit 28) selects the tilted-look branch (writes
 *     self[52]=tilt) vs the level branch (self[52]=0). Who sets that bit in normal
 *     play is unpinned; the calibrated -65 default corresponds to the tilted-look
 *     branch at CameraTilt=25, which is what this port models.
 *   - The local3 hysteresis bits (128/256) gate WHEN the destinations/rates are
 *     rewritten. The port re-arms a slew rate only when its destination moves,
 *     which is equivalent for a constant destination and chases a moving one.
 *   - The slew-rate VALUES are branch-dependent (the nat[2]!=0 tilted-look branch
 *     sets self[49]=pi/2, self[51]=3pi/2). Those are the defaults passed by the
 *     caller; the rate only shapes the transient, not the steady-state view angle.
 *   - Roll (self[53] dest = 0) is not modelled: the view roll stays 0.
 *   - ROUTING HOP (resolved): COPY_ONLY selects the view record by scanning CLACTORS
 *     +0x28 for present|camera (bit31|bit30, decomp 0x414ff0 (snapshot 19135-19148)), i.e. it reads the
 *     CAMERA entity's own record, not the console player's. The camera flag (bit30)
 *     is set on the camera entity's +0x11c by the `Camera` pcode (self[71] |=
 *     0x40010060) and mirrored to +0x28 by the delta; CAM_Init (0x414e90) spawns the
 *     camera as a separate entity. The camera entity index is dynamic (Actor_Create),
 *     not a pinned constant. The port spawns a real camera entity (Entity_Spawn,
 *     +0x11c bit30) and uses its live CLACTORS slot (present|camera); the console
 *     player's record is untouched. The spawned entity is the stable stand-in for
 *     the retail dynamic camera entity index; Clactors_FindCameraSlot implements
 *     the pinned present|camera predicate.
 */

/* CameraTilt cvar default (degrees). camera.md §5/§6:
 * CON_AddVariable(&DAT_006bc6a0,"CameraTilt",0x41c80000,0) = 25.0, clamp [0,25].
 * The pcode service reads it as nat[5] and uses it as the look-down base. */
#define CAMERA_TILT_DEFAULT_DEG 25.0f

/* Entity-angle slew rates (rad/s) for the nat[2]!=0 tilted-look branch
 * (camera-pcode.md §2, 0x11b11-0x11b52): self[49]=pi/2 (pitch), self[51]=3pi/2
 * (yaw). Branch selection is the unpinned mode bit; these are the values for the
 * branch that yields the calibrated -65 default. Caller inputs (PORT). */
#define CAMERA_PITCH_SLEW_RATE  1.5707963267948966f  /* pi/2  rad/s */
#define CAMERA_YAW_SLEW_RATE    4.7123889803846900f  /* 3*pi/2 rad/s */

/* Exact degree/radian factors so the tilt-90 mapping is exact in degrees. The
 * pcode multiplies by the truncated 0.0174532; the difference is < 0.001 deg. */
#define CAMERA_DEG2RAD 0.017453292519943295f
#define CAMERA_RAD2DEG 57.29577951308232f

/*
 * Look-down tilt in DEGREES: CameraTilt + {+7 if player pitch>0, -10 if <0, 0}.
 * V: camera-pcode.md §3 (0x11691-0x116be). `playerPitchRad` is the player entity
 * pitch (member[42], +0xa8); only its sign is read. The sum is NOT re-clamped:
 * the [0,25] clamp is on the CameraTilt cvar, not on the tilt after the delta.
 */
float Camera_LookDownTiltDeg(float playerPitchRad, float cameraTiltDeg);

/*
 * View pitch in DEGREES from the camera entity pitch in RADIANS (the tilt-90
 * mapping). Retail's view matrix gives forward_z = -cos(entity_pitch); the port's
 * view uses forward_z = sin(view_pitch). sin(q) = -cos(p) => q = p_deg - 90
 * (camera-escalation.md, camera-angles.md §2). Default tilt 25 deg -> entity pitch
 * 25 deg -> view pitch -65 (the calibrated level case).
 */
float Camera_ViewPitchDeg(float entityPitchRad);

/*
 * One axis of FUN_0046f1b0's constant-rate angle slew. `*current` slews toward
 * `dest` at `*rate` rad/s (rate is a positive magnitude; direction is toward
 * dest). Returns 1 and zeroes `*rate` when the axis reaches or crosses `dest`;
 * returns 0 otherwise. V: FUN_0046f1b0 (decomp 97690-97785): the axis is idle
 * when |rate| <= 0.001; it snaps to dest when |dest-current| < 0.01; otherwise it
 * steps sign*dt*rate and snaps when that step crosses dest.
 */
int Camera_AngleSlewAxis(float *current, float dest, float *rate, float dt);

/* Camera entity view-angle state: the two entity angles the view reads
 * (+0xa8 pitch, +0xa4 yaw), their slew destinations (self[52] +0xd0, self[54]
 * +0xd8), and their slew rates (self[49] +0xc4, self[51] +0xcc). Caller-owned. */
typedef struct CameraAngleState {
    float pitchRad;     /* entity +0xa8: view pitch source (tilt-90) */
    float yawRad;       /* entity +0xa4: view yaw source */
    float pitchDestRad; /* self[52] +0xd0: look-down tilt destination */
    float yawDestRad;   /* self[54] +0xd8: yaw destination */
    float pitchRate;    /* self[49] +0xc4: pitch slew rate (rad/s) */
    float yawRate;      /* self[51] +0xcc: yaw slew rate (rad/s) */
} CameraAngleState;

/* Per-frame angle inputs (the pcode service's writes to self[52]/self[54]).
 *   playerPitchRad  member[42] (+0xa8): sign selects the tilt delta.
 *   playerYawRad    member[41] (+0xa4): yaw dest = playerYaw - pi/2.
 *   cameraTiltDeg   CameraTilt base (default CAMERA_TILT_DEFAULT_DEG).
 *   pitchRate       slew rate to arm on a pitch-destination change (rad/s).
 *   yawRate         slew rate to arm on a yaw-destination change (rad/s).
 *   dt              frame time (seconds). */
typedef struct CameraAngleInput {
    float playerPitchRad;
    float playerYawRad;
    float cameraTiltDeg;
    float pitchRate;
    float yawRate;
    float dt;
} CameraAngleInput;

/*
 * Advance the camera entity view angles one frame: set the destinations from the
 * player (self[52] = tilt, self[54] = playerYaw - pi/2), arm a slew rate only
 * when a destination moves, then run FUN_0046f1b0's constant-rate slew on pitch
 * and yaw. NULL `st` or `in` is a no-op. The caller reads the rendered view pitch
 * as Camera_ViewPitchDeg(st->pitchRad).
 */
void Camera_AnglesUpdate(CameraAngleState *st, const CameraAngleInput *in);

/*
 * Seed a freshly created camera actor's entity angles at their destinations, so
 * the default level case is the calibrated -65 immediately (no startup slew),
 * matching the position spring's calibrated seed. `tiltDeg` is the look-down tilt
 * (Camera_LookDownTiltDeg of the player pitch), `playerYawRad` the player yaw; the
 * yaw destination is playerYaw - pi/2 (self[54]). Rates start at 0 (no slew until a
 * destination moves). NULL `st` is a no-op. This is the camera-actor lifecycle
 * entry point the caller runs when a live player first appears.
 */
void Camera_ActorSeed(CameraAngleState *st, float tiltDeg, float playerYawRad);

#ifdef __cplusplus
}
#endif

#endif /* TNP_CAMERA_H */
