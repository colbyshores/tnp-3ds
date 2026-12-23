/*
 * engine_frame.h — one frame of the engine (VP_Frame 0x480a10 analogue).
 *
 * The original frame loop is FUN_00480a10 ("VP_Frame", anchored by the
 * embedded "Vampire.c" module string at 0x519f04, sole caller WinMain
 * FUN_0047f7a0) — research/notes/analysis/renderer.md §2. This slice
 * reproduces its PHASE STRUCTURE with empty phase stubs and real PAL timing;
 * no phase has behaviour yet.
 *
 * Provenance: spec-derived (GPL v2 posture), from renderer.md.
 */
#ifndef TNP_ENGINE_FRAME_H
#define TNP_ENGINE_FRAME_H

/* Run exactly one frame: time bookkeeping, then the VP_Frame phase sequence
 * (demo -> tic -> input -> CL_Update -> SV_Update -> VID service -> HUD ->
 * render -> stats -> present). Calls only PAL functions for platform
 * effects (PAL_Time_Seconds, PAL_Input_Pump, PAL_Video_Update, PAL_Log). */
void Engine_Frame(void);

/* Seconds this frame, within 0.001 .. 0.1 (retail 0x6bc684). */
double Engine_FrameTime(void);

/* Simulate a fixed `seconds` per frame instead of wall time; 0 restores wall time. */
void   Engine_SetFixedStep(double seconds);

/* Real seconds since the program started (retail 0x6c0e6c): it runs on in the menu, at an
 * exit and while loading. For what blinks, not for the game: game time is World_Time(). */
double Engine_TotalTime(void);

/* A level has just been spawned: its first two simulated frames last 0.1 s whatever the
 * clock says. A port decision, see engine_frame.c. */
void   Engine_LevelStarted(void);

/* Skill selected in the single-player menu (0 Recruit .. 3 Legionnaire), -1
 * before a selection. START closes the menu, un-gates the world tick, and
 * stuffs "RULE_SKILL n" (the retail menu command string); the gameplay effect
 * of the cvar is a later slice. */
int  Engine_MenuSkill(void);

/* Request the main loop to stop after the current frame (console `quit`). */
void Engine_RequestQuit(void);
int  Engine_QuitRequested(void);

/* Frames executed so far (Engine_Frame increments before returning). */
long Engine_FrameCount(void);

/* Diagnostic: log the designated player's origin/velocity/yaw with the per-frame
 * stat line (--trace-player). Off by default. */
void Engine_Frame_SetPlayerTrace(int on);

/* --profile: time every phase of the frame (engine_prof.h); a "PROF" line per 60 frames
 * and one over the whole run (without its first 60 frames) from Engine_ProfileReport. */
void Engine_ProfileStart(void);
void Engine_ProfileReport(void);

#endif /* TNP_ENGINE_FRAME_H */
