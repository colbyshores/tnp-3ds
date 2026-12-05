/*
 * input.h — keyboard/mouse -> player intent (the port's IN_* analogue).
 *
 * PROJECT-SPEC §2.2 puts "input handling" under subsystem 11 (console/config/
 * parsers), so CON_Init owns PAL_Input_Init and Engine_Frame drives this module
 * from the "Input" phase, before SV_Update/World_Tick so the motion hook sees
 * the velocity this frame.
 *
 * SCOPE (port decision, not an RE claim): the retail player movement is driven
 * by pcode + the client move (`CL_SendMove`), and the cvar speeds
 * (`cl_forwardspeed` etc.) are not pinned in the RE record. This module provides
 * the smallest playable control seam: WASD/arrows + shift, mouse yaw, applied to
 * the designated player entity's velocity and yaw. The motion/physics hook then
 * slides the entity with collision. Speeds and sensitivities are documented
 * defaults, not reconstructed constants. Movement through the retail scripted
 * intent is a later fidelity pass.
 */
#ifndef TNP_ENGINE_INPUT_H
#define TNP_ENGINE_INPUT_H

#include "pal.h"

struct EntityPool;

void Input_Init(void);
void Input_Shutdown(void);

/* Apply held keys/mouse to the player entity. `playerSlot` is the slot found by
 * Engine_FindPlayerSlot(); a bad/dead slot is a no-op. `dt` is the frame time
 * in seconds (clamped internally). */
void Input_Frame(struct EntityPool *pool, int playerSlot, float dt);

/* PAL handler entry points, also callable by tests. */
typedef enum {
    INPUT_MENU_NONE = 0,
    INPUT_MENU_UP,
    INPUT_MENU_DOWN,
    INPUT_MENU_ACTIVATE,
    INPUT_MENU_BACK
} InputMenuAction;

void Input_HandleKey(pal_key key, int down);
InputMenuAction Input_TakeMenuAction(void);   /* one queued edge per call */
void Input_ClearMenuActions(void);

/* Console text input. The engine enables console mode while the overlay is
 * open; only the backquote toggle is queued while it is closed. Characters are
 * unshifted (console commands are case-insensitive). */
typedef enum {
    INPUT_CONSOLE_NONE = 0,
    INPUT_CONSOLE_TOGGLE,
    INPUT_CONSOLE_ENTER,
    INPUT_CONSOLE_BACKSPACE,
    INPUT_CONSOLE_UP,
    INPUT_CONSOLE_DOWN,
    INPUT_CONSOLE_CHAR
} InputConsoleEvent;

void               Input_SetConsoleMode(int on);
void               Input_ResetMouse(void);   /* consume accumulated motion */

/* Last frame's movement intent, after normalisation and speed scaling:
 * forward/side are world units per second, yawDelta is radians. Zeroed when
 * there is no live player. The engine publishes these as the retail p_Cmd*
 * cvars that the player_ai script reads. */
void Input_GetMoveIntent(float *forward, float *side, float *yawDeltaRad);
InputConsoleEvent  Input_TakeConsoleEvent(int *ch);
void Input_HandleMouse(int dx, int dy, int buttons);

/* Diagnostic: log key events (paired with --trace-player). */
void Input_SetTrace(int on);

/* Movement speeds in world units/second (cl_forwardspeed / cl_sidespeed; run is
 * 2x). Values are clamped to [0,2000]; the defaults are the port's 200/200. */
void Input_SetMoveSpeeds(float forward, float side);

/* Relative mouse capture (best-effort; no-op without a PAL device). */
void Input_SetGrab(int on);

#endif /* TNP_ENGINE_INPUT_H */
