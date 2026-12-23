/*
 * engine_camera.h — the retail camera: a scripted actor (services Camera,
 * CameraThink, CameraUpdatePosition), not a formula.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_ENGINE_CAMERA_H
#define TNP_ENGINE_CAMERA_H

/* Spawn the camera for a player's actor (CAM_Init 0x414e90). Replaces any camera. */
void EngineCamera_Spawn(int playerSlot);

/* Run CameraUpdatePosition once per simulated frame, after the actor sweep
 * (0x415330). `cmdBits` are the raw client command bits (bit 28 = look held). */
void EngineCamera_Frame(unsigned cmdBits);

/* View pose from the camera actor: origin, and yaw/pitch/roll in DEGREES for the
 * renderer. Returns 0 when there is no camera actor. */
int  EngineCamera_View(float origin[3], float *yawDeg, float *pitchDeg, float *rollDeg);

int  EngineCamera_Slot(void);          /* camera actor, -1 = none */

#endif /* TNP_ENGINE_CAMERA_H */
