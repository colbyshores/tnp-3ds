/*
 * engine_camera.h — the retail camera: a scripted actor (services Camera,
 * CameraThink, CameraUpdatePosition), not a formula.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_ENGINE_CAMERA_H
#define TNP_ENGINE_CAMERA_H

/* Spawn the camera for a player's actor (CAM_Init 0x414e90) in place of the one he has. Every player of the
 * table has his own; camera actors that belong to nobody go. */
void EngineCamera_Spawn(int playerSlot);

/* The player goes: his camera as well (0x414f50). */
void EngineCamera_Remove(int player);

/* An actor goes (the pool's callback); all actors have gone. */
void EngineCamera_ActorGone(int slot);
void EngineCamera_Reset(void);

/* Run CameraUpdatePosition for every player's camera once per simulated frame, after the actor sweep
 * (0x415330). `cmdBits` are the raw client command bits (bit 28 = look held) of the player at this
 * machine; the others' come with their commands (EnginePlayers_SetCommand). */
void EngineCamera_Frame(unsigned cmdBits);

/* View pose from the camera actor: origin, and yaw/pitch/roll in DEGREES for the
 * renderer. Returns 0 when there is no camera actor. */
int  EngineCamera_View(float origin[3], float *yawDeg, float *pitchDeg, float *rollDeg);
int  EngineCamera_ViewOf(int player, float origin[3], float *yawDeg, float *pitchDeg, float *rollDeg);

int  EngineCamera_Slot(void);          /* camera actor of the player at this machine, -1 = none */
int  EngineCamera_SlotOf(int player);

#endif /* TNP_ENGINE_CAMERA_H */
