/*
 * engine_demo.h — play a retail `.DEM` recording, and the two hooks the parity report
 * needs from the port's own simulation (tools/parity/demo_parity.py).
 *
 * Provenance: spec-derived (GPL v2 posture); the format and the client handlers are cited
 * in net/demo.h. Recording and stepping are port tooling without a retail counterpart.
 *
 *   --playdemo FILE     no server: the recording fills the client's records, and the world,
 *                       the actors, the HUD, sounds and particles are drawn from them
 *                       through the recorded camera. The map is the recording's. The
 *                       program ends with it when --frames or --script is given or nobody
 *                       watches (no window); else the menu and the demo loop follow.
 *   --demo-follow FILE  the port simulates the recording's map with the recording's own
 *                       frame times, and the player's actor is carried along the recorded
 *                       path (position, yaw, health). Nothing else is taken from the file.
 *                       --map must name the recording's map; otherwise, or when no player
 *                       appears in the recording, the program ends at once and says why.
 *   --demo-state FILE   write what the port's server would have to send, every frame; with
 *                       --playdemo, what the client decoded (demo_parity.py --verify)
 */
#ifndef TNP_ENGINE_DEMO_H
#define TNP_ENGINE_DEMO_H

#include <stdint.h>

/* argv[*i] is one of the flags above: take it and its value. Returns 1 when consumed, 0
 * when it is something else, -1 when the file cannot be used. */
int  EngineDemo_Option(int argc, char **argv, int *i);

/* After the subsystems are up, instead of spawning the level. Returns 1 when a recording
 * is being played (its map is loaded and empty), 0 for the normal start. */
int  EngineDemo_Begin(void);

/* First thing in a frame. Returns 1 when it was a playback frame, already presented. */
int  EngineDemo_Frame(int frame, float dt);

/* 1 when --playdemo was given to be watched: run until the player quits. */
int  EngineDemo_Watched(void);

/* The demo loop's recordings (`queuedemo`, engine_flic.c): start one, advance it by dt and
 * draw it into a 320x200 picture (0 = it is over; when the chip draws, only what comes over its picture goes there), jump ahead, and end it: its actors,
 * particles, effects, sounds and music go. The recording's level stays loaded until the
 * next one replaces it (Engine_SwapMap). No game may be in progress. */
int  EngineDemo_Play(const char *path);
int  EngineDemo_Draw(uint8_t *fb, float dt);
void EngineDemo_Skip(float seconds);
void EngineDemo_Stop(void);

/* The recorded player's status values, NULL while no recording is played. */
struct NetStatState;
int EngineDemo_Player(void);              /* the recorded player's place in Engine_EntityPool, or -1 */
const struct NetStatState *EngineDemo_Stat(void);

void EngineDemo_Shutdown(void);

#endif /* TNP_ENGINE_DEMO_H */
