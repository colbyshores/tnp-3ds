/*
 * engine_demo.h — play a retail `.DEM` recording, and the two hooks the parity report
 * needs from the port's own simulation (tools/parity/demo_parity.py).
 *
 * Provenance: spec-derived (GPL v2 posture); the format and the client handlers are cited
 * in net/demo.h. Recording and stepping are port tooling without a retail counterpart.
 *
 *   --playdemo FILE     no server: the recording fills the client's records, and the world,
 *                       the actors, the HUD, sounds and particles are drawn from them
 *                       through the recorded camera. The map is the recording's.
 *   --demo-follow FILE  the port simulates the recording's map with the recording's own
 *                       frame times, and the player's actor is carried along the recorded
 *                       path (position, yaw, health). Nothing else is taken from the file.
 *   --demo-state FILE   write what the port's server would have to send, every frame; with
 *                       --playdemo, what the client decoded (demo_parity.py --verify)
 */
#ifndef TNP_ENGINE_DEMO_H
#define TNP_ENGINE_DEMO_H

/* argv[*i] is one of the flags above: take it and its value. Returns 1 when consumed, 0
 * when it is something else, -1 when the file cannot be used. */
int  EngineDemo_Option(int argc, char **argv, int *i);

/* After the subsystems are up, instead of spawning the level. Returns 1 when a recording
 * is being played (its map is loaded and empty), 0 for the normal start. */
int  EngineDemo_Begin(void);

/* First thing in a frame. Returns 1 when it was a playback frame, already presented. */
int  EngineDemo_Frame(int frame, float dt);

void EngineDemo_Shutdown(void);

#endif /* TNP_ENGINE_DEMO_H */
