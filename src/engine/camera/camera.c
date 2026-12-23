/*
 * camera.c — shipping follow-camera POSITION state machine.
 *
 * Standalone port of the position subset of `CameraUpdatePosition` recovered in
 * research/notes/analysis/camera-pcode.md (verified in
 * research/notes/verification/camera-pcode.md). See camera.h for the evidence
 * grade of every constant and step; nothing here is invented.
 *
 * Platform surface: <math.h> only (sqrtf, atan2f, cosf, sinf). No PAL, no engine,
 * no allocation, no globals.
 *
 * Provenance: spec-derived (GPL v2 posture), see camera.h.
 */
#include "camera.h"

#include <math.h>

/* clamp v into [lo, hi]. */
static float cam_clamp(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void Camera_Follow(CameraFollowState *cam,
                   const CameraFollowTarget *target,
                   const CameraFollowParams *params)
{
    float desiredX, desiredY, desiredZ;
    float floorZ;
    float slew;
    float vz;
    float newz;
    float dx, dy, d;
    float speed;
    float ang;

    if (cam == 0 || target == 0 || params == 0)
        return;

    /* --- desired position (camera-pcode.md §4.1 / §7) ------------------- */
    /* Desired XY = target XY verbatim: no heading/cos/sin term (V, 0x11a56-0x11a60). */
    desiredX = target->pos.x;
    desiredY = target->pos.y;
    /* Desired Z = player.z + H + adj (V, §3/§4.1). The §4.1 "stay at current Z
     * unless above preset / flags" conditional is the unresolved flag sub-mode
     * (§6.3) and is not modelled; this follows the sanctioned §7 subset. */
    desiredZ = target->pos.z + params->heightPreset + params->heightAdjust;

    /* Floor clamp: raise to player.z + player.height + 128 (V, 0x11a94-0x11ab3). */
    floorZ = target->pos.z + target->height + CAMERA_FLOOR_PAD;
    if (desiredZ < floorZ)
        desiredZ = floorZ;

    /* Sentinel ceiling on desired Z (V, 0x11ba8-0x11bb1; audit L2 places the cap
     * in the Z-spring region, i.e. here, before the spring). */
    if (desiredZ > CAMERA_Z_SENTINEL)
        desiredZ = CAMERA_Z_SENTINEL;

    /* Slew from target speed vs momentummax/2 (V, §4.2). momentumMax is a caller
     * input: its default value is not recorded in the note. */
    slew = (target->speed < params->momentumMax * 0.5f)
               ? CAMERA_SLEW_SLOW
               : CAMERA_SLEW_FAST;

    /* --- Z spring (camera-pcode.md §4.2, rate 5; service sets velocity) ---- */
    vz = cam_clamp((desiredZ - cam->pos.z) * CAMERA_Z_SPRING_RATE, -slew, slew);
    cam->vel.z = vz;
    newz = cam->pos.z + vz * params->dt;
    /* The service writes self[28] (z position) only on the two reach-snap
     * branches (bytecode 0x11bf5/0x11c06); otherwise it leaves position to the
     * engine's integrator. Reproduce that: snap here, integrate outside. */
    if (vz >= 0.0f && newz > desiredZ) {
        cam->pos.z = desiredZ;
        cam->vel.z = 0.0f;
    } else if (vz < 0.0f && newz < desiredZ) {
        cam->pos.z = desiredZ;
        cam->vel.z = 0.0f;
    }

    /* --- XY spring (camera-pcode.md §4.3, rate 7.5, velocity only) ------- */
    dx = desiredX - cam->pos.x;
    dy = desiredY - cam->pos.y;
    d  = sqrtf(dx * dx + dy * dy);

    if (d < target->radius * 2.0f) {
        /* Snap-on-close: position and velocity both track the target. The velocity
         * copy is NOT gated on the (unresolved) local3&8 bit — audit L1. */
        cam->pos.x = target->pos.x;
        cam->pos.y = target->pos.y;
        cam->vel.x = target->vel.x;
        cam->vel.y = target->vel.y;
    } else {
        /* speed = min(d * 7.5, slew); direction = angleToActor(self, desired)
         * = atan2(dy, dx) in radians, then cos/sin (V, 0x11c60-0x11cb7). */
        speed = d * CAMERA_XY_SPRING_RATE;
        if (speed > slew)
            speed = slew;
        ang = atan2f(dy, dx);
        cam->vel.x = speed * cosf(ang);
        cam->vel.y = speed * sinf(ang);
        /* XY position is NOT integrated here (note line 149): the engine does it. */
    }
}

/* --- view angle (look-down tilt + entity-angle slew) ------------------ */

float Camera_LookDownTiltDeg(float playerPitchRad, float cameraTiltDeg)
{
    /* V: camera-pcode.md §3 (0x1169c-0x116be). Only the sign of the player entity
     * pitch (member[42]) selects the delta; the sum is not re-clamped. */
    if (playerPitchRad > 0.0f)
        return cameraTiltDeg + 7.0f;
    if (playerPitchRad < 0.0f)
        return cameraTiltDeg - 10.0f;
    return cameraTiltDeg;
}

float Camera_ViewPitchDeg(float entityPitchRad)
{
    /* tilt-90: forward_z = -cos(entity_pitch) == sin(view_pitch) => view_pitch_deg
     * = entity_pitch_deg - 90 (camera-escalation.md / camera-angles.md §2). */
    return entityPitchRad * CAMERA_RAD2DEG - 90.0f;
}

int Camera_AngleSlewAxis(float *current, float dest, float *rate, float dt)
{
    float cur, step;
    int dir, newdir;

    if (current == 0 || rate == 0)
        return 0;
    /* Axis idle when the slew rate is ~0 (FUN_0046f1b0: 0.001 < ABS(rate)). */
    if (!(fabsf(*rate) > 0.001f))
        return 0;

    cur = *current;
    /* Arrival snap: within 0.01 of dest, land exactly and stop (rate -> 0). */
    if (fabsf(dest - cur) < 0.01f) {
        *current = dest;
        *rate = 0.0f;
        return 1;
    }
    /* Constant-rate step toward dest: sign * dt * rate (FUN_0046f1b0 97715-97722). */
    dir = (cur <= dest) ? 1 : -1;
    step = (float)dir * dt * (*rate) + cur;
    *current = step;
    /* Snap if the step crossed dest (FUN_0046f1b0 97723-97735). */
    newdir = (step <= dest) ? 1 : -1;
    if (newdir != dir) {
        *current = dest;
        *rate = 0.0f;
        return 1;
    }
    return 0;
}

void Camera_AnglesUpdate(CameraAngleState *st, const CameraAngleInput *in)
{
    float pitchDest, yawDest;

    if (st == 0 || in == 0)
        return;

    /* Destinations from the player (the pcode service's self[52]/self[54]). */
    pitchDest = Camera_LookDownTiltDeg(in->playerPitchRad, in->cameraTiltDeg)
                * CAMERA_DEG2RAD;
    yawDest = in->playerYawRad - 1.5707963267948966f;   /* self[54] = yaw - pi/2 */

    /* Re-arm a slew rate only when its destination moves (retail arms the rate in
     * the pcode branch and zeroes it on arrival; re-arming on change is equivalent
     * for a constant destination and chases a moving one). */
    if (pitchDest != st->pitchDestRad)
        st->pitchRate = in->pitchRate;
    if (yawDest != st->yawDestRad)
        st->yawRate = in->yawRate;
    st->pitchDestRad = pitchDest;
    st->yawDestRad = yawDest;

    /* FUN_0046f1b0 constant-rate slew on the two view angles. */
    Camera_AngleSlewAxis(&st->pitchRad, st->pitchDestRad, &st->pitchRate, in->dt);
    Camera_AngleSlewAxis(&st->yawRad, st->yawDestRad, &st->yawRate, in->dt);
}

void Camera_ActorSeed(CameraAngleState *st, float tiltDeg, float playerYawRad)
{
    if (st == 0)
        return;
    /* Place the camera entity angles at their destinations (no startup slew):
     * pitch = tilt (self[52] dest), yaw = playerYaw - pi/2 (self[54] dest). */
    st->pitchRad     = st->pitchDestRad = tiltDeg * CAMERA_DEG2RAD;
    st->yawRad       = st->yawDestRad   = playerYawRad - 1.5707963267948966f;
    st->pitchRate    = 0.0f;
    st->yawRate      = 0.0f;
}
