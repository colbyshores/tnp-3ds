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
 *
 * Provenance: original; numbers taken from retail are cited where used.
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

/* PAL handler entry points, also callable by tests.
 *
 * LEFT/RIGHT are the port's stand-in for retail's value-adjust arrow pair: the
 * MNU_Responder keys Ghidra decodes as 172 (decrement) and 174 (increment),
 * which are the two arrows other than the pair that moves the selection
 * (research/notes/analysis/menu-values.md §0.2/§2). The binary's key-name table
 * pins 0xAC/0xAE as LEFTARROW/RIGHTARROW (VA 0x4f0798/0x4f0790), so the physical
 * mapping is V-grade; PAL_KEY_LEFT/RIGHT are the direct port analogue of the
 * already-mapped up/down arrows (INPUT_MENU_UP/DOWN). */
typedef enum {
    INPUT_MENU_NONE = 0,
    INPUT_MENU_UP,
    INPUT_MENU_DOWN,
    INPUT_MENU_ACTIVATE,
    INPUT_MENU_BACK,
    INPUT_MENU_LEFT,
    INPUT_MENU_RIGHT
} InputMenuAction;

void Input_HandleKey(pal_key key, int down);
InputMenuAction Input_TakeMenuAction(void);   /* one queued edge per call */
void Input_ClearMenuActions(void);

/* Chat read-cursor scroll: map a PAL physical key to the retail chat-scroll
 * responder code (OVL_KeyResponder case 6), or 0 when the key is not a scroll
 * key. The mapping is pinned by the retail key-name table in tnp.exe (.data VA
 * 0x4f0760, entries {char *name; int code}); the returned codes are the same
 * values as HUD_CHAT_SCROLL_* in hud/hud_effects.h:
 *   PAL_KEY_UP       -> 0xad (retail UPARROW)
 *   PAL_KEY_DOWN     -> 0xaf (retail DOWNARROW)
 *   PAL_KEY_HOME     -> 0xc7 (retail HOME)
 *   PAL_KEY_PAGEUP   -> 0xc9 (retail PGUP)
 *   PAL_KEY_END      -> 0xcf (retail END, jumps to the auto-park slot)
 *   PAL_KEY_PAGEDOWN -> 0xd1 (retail PGDN, pages by 19)
 * These are the game's internal responder codes, not Windows VK values.
 *
 * This is only the pinned mapping. Routing a scroll requires the chat panel to
 * own input, which the port does not model: the PDD panel mode (DAT_00525658 /
 * Hud_Text_PanelMode) is never set to chat (the N-key -> mode 6 transition at
 * decomp 26600-26608 is not ported), so no caller invokes this in the running
 * engine. A coordinator who ports the panel-mode owner gates the call on
 * `Hud_Text_PanelMode() == HUD_PANEL_MODE_CHAT && !ConsoleUI_IsOpen() &&
 * !Menu_IsOpen()` (retail reaches OVL_KeyResponder case 6 only after the console
 * and menu responders decline the key) and feeds the result to
 * Hud_Effects_ChatScroll. */
int Input_ChatScrollCode(pal_key key);

/* Gamepad menu navigation — a DISCLOSED PORT EXTENSION, not a pinned path.
 *
 * The record pins the menu only inside the key-dispatcher chain (menu-ui.md §5);
 * no menu-on-joystick path is pinned anywhere. PAL exposes an axis API
 * (PAL_Input_Gamepad, six axes, no hat), so the port maps the LEFT STICK to the
 * menu directions: axes[0] (lx) -> LEFT/RIGHT, axes[1] (ly) -> UP/DOWN (SDL
 * reports +Y as down). A deflection must clear a deadzone to count, the dominant
 * axis wins so a slightly-off push does not fire two edges, and an edge fires
 * only on the transition INTO a direction — never while held and never on
 * release (no auto-repeat). The edges go into the same menu action queue the keys
 * use, so the engine's existing menu branch consumes them unchanged.
 *
 * Input_GamepadSample is the seam: production feeds it the axes PAL_Input_Gamepad
 * returns (from the menu-drain path in Input_TakeMenuAction, the only input entry
 * point the engine calls while the menu is open); tests feed it synthetic axes
 * with no physical pad, exactly as they call Input_HandleKey directly. */
void Input_GamepadSample(const float axes[6]);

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
/*
 * Script-driven player (the engine's mode): Input_Frame then only gathers intent and
 * never writes the entity. Axes are -1/0/+1 (forward, left-strafe NEGATIVE as in
 * retail: +straferight adds), `turnRad` this frame's yaw change, and flags are the
 * PINNED p_CmdFlags bits the PlayerThink script tests (0x43d520).
 */
#define INPUT_CMD_RUN      0x001u
#define INPUT_CMD_ATTACK   0x002u
#define INPUT_CMD_ATTACKUP 0x004u    /* the frame attack was released */
#define INPUT_CMD_JUMP     0x008u
#define INPUT_CMD_USE      0x080u
void     Input_SetScriptDriven(int on);
unsigned Input_CommandFlags(void);
int      Input_LookHeld(void);       /* looktoggle or +look: the camera looks ahead */
int      Input_TakeImpulse(void);    /* the `impulse` typed or bound, 0 = none */
void     Input_Impulse(int n);

/* ---- actions and bindings (bind.h says which key does what) ---------------------- */

/* Lasting actions, "+name" in a binding or at the console (retail 0x43b880). */
typedef enum InputAction {
    INPUT_FORWARD, INPUT_BACKWARD, INPUT_TURNLEFT, INPUT_TURNRIGHT, INPUT_STRAFELEFT,
    INPUT_STRAFERIGHT, INPUT_STRAFE, INPUT_UP, INPUT_DOWN, INPUT_JUMP, INPUT_SPEED,
    INPUT_USE, INPUT_ATTACK, INPUT_LOOK, INPUT_RAISECAM, INPUT_MIDCAM, INPUT_LOWERCAM,
    INPUT_AIMUP, INPUT_AIMDOWN, INPUT_ACTIONS
} InputAction;

const char *Input_ActionName(int action);       /* without the '+'; NULL past the end */
void        Input_Latch(int action, int on);    /* "+name" / "-name" at the console */

/* Run the command on a slot, if it holds one that is not an action. The engine calls this
 * for a key pressed in the game; pad buttons come here by themselves. */
void        Input_RunBinding(int slot);
void        Input_SetCommandHandler(void (*run)(const char *command));

int  Input_ToggleLook(void);         /* `looktoggle`, returns the new state */
int  Input_ToggleRunLock(void);      /* `speedtoggle`: +speed now means walk */

enum { INPUT_AIM_NONE, INPUT_AIM_UP, INPUT_AIM_CENTER, INPUT_AIM_DOWN };
void  Input_AimCenter(void);         /* `aimcenter` */
int   Input_TakeAim(void);           /* pitch to give the actor: 45, 0 or -45 degrees */
float Input_Vertical(void);          /* -1 crouch, 1 stand up (p_CmdVertical) */

/* The client command bits CameraUpdatePosition tests. The three heights last one call. */
#define INPUT_CAMERA_LOOK  0x10000000u
#define INPUT_CAMERA_RAISE 0x01000000u
#define INPUT_CAMERA_MID   0x00004000u
#define INPUT_CAMERA_LOWER 0x02000000u
unsigned Input_CameraBits(void);

/* The console variables that shape input; the engine passes them on when one changes. */
typedef struct InputTuning {
    float turnSpeed;                 /* in_TurnSpeed, degrees per second */
    int   mouse;                     /* MOUSE */
    float mouseX, mouseY;            /* MouseSensitivityX: turning, Y: walking */
    int   mouseFlipY;                /* in_FlipMouseY: pushing the mouse walks forward */
    int   pad;                       /* JOYSTICK */
    float padX, padY;                /* JoySensitivityX, JoySensitivityY */
    int   padStrafe;                 /* joyStrafe: the stick steps sideways */
    int   padFlipX, padFlipY;        /* in_FlipJoyX, in_FlipJoyY */
} InputTuning;
void Input_SetTuning(const InputTuning *t);

/* One sample of the stick (y down, -1..1) and buttons; Input_Frame takes it from the
 * PAL, tests call it. */
void Input_PadSample(float x, float y, unsigned buttons);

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
