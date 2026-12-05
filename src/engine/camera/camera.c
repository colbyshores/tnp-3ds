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
