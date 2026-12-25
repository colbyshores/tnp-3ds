/*
 * input.c — see input.h. PAL is the only platform surface here; entity setters
 * are the same ones the motion/physics slice already uses.
 *
 * Provenance: original, see input.h.
 */
#include "input.h"

#include "bind.h"

#include "entity/entity.h"
#include "pal.h"

#include <math.h>
#include <string.h>

/* PORT DECISIONS
 *   PD-I1 The walk and run speeds serve only the mode without scripts (tests). With them
 *         the engine scales the intent by the retail variables (0x43d520).
 *   PD-I2 Retail turns by clamp(mickeys of this frame / 100) * 4 * sensitivity *
 *         in_TurnSpeed * frame time (0x43ce20, 0x43d520), so the same hand movement turns
 *         further the slower the game runs. Here a frame's mickeys are first scaled to a
 *         30 Hz frame: at 30 Hz it is retail's result, and it is the same at any rate.
 *   PD-I3 Two keys on one action are independent; in retail letting go of one ends it. */
#define INPUT_WALK_SPEED      200.0f
#define INPUT_RUN_SPEED       400.0f
#define INPUT_KEY_TURN_DPS    160.0f      /* PINNED: in_TurnSpeed default, 0x42f910 */
#define MOUSE_FULL            100.0f      /* mickeys per frame that saturate, 0x4e4820 */
#define MOUSE_FRAME           (1.0f / 30.0f)            /* PD-I2 */
#define SENSITIVITY_GAIN      4.0f        /* 0x4e4848: 0.5 is twice the key's rate */
#define PAD_DEADZONE          (1000.0f / 32768.0f)      /* 0x4a4f80 */
#define INPUT_MAX_DT          0.1f
#define INPUT_DEG2RAD         0.017453292519943295f
/* Left-stick deadzone for menu navigation (disclosed port default, not pinned —
 * no menu-on-joystick path exists in the record). A deflection must exceed this
 * magnitude to register; see Input_GamepadSample. */
#define INPUT_PAD_MENU_DEADZONE 0.5f

static int          g_inited;
static unsigned char g_key[PAL_KEY_MAX];
static int          g_mouse_dx;
static int          g_mouse_dy;
static int          g_trace;
static float        g_forward_speed = INPUT_WALK_SPEED;
static float        g_side_speed    = INPUT_WALK_SPEED;
static unsigned char g_menu_queue[8];
static int           g_menu_rd, g_menu_wr, g_menu_count;
static int           g_pad_dir;   /* last stick direction fired (InputMenuAction), 0 = none */
typedef struct { unsigned char kind; char ch; } input_con_event;
static input_con_event g_con_queue[64];
static int             g_con_rd, g_con_wr, g_con_count;
static int             g_console_mode;
static float           g_intent_forward;
static float           g_intent_side;
static float           g_intent_yaw;

void Input_SetTrace(int on)
{
    g_trace = on ? 1 : 0;
}

static void input_log_key(pal_key key, int down)
{
    char buf[48];
    char tmp[8];
    size_t p = 0;
    int n = 0;
    unsigned v = (unsigned)key;

    const char *pre = "IN: key ";
    while (*pre && p + 1 < sizeof(buf)) buf[p++] = *pre++;
    if (!down) { if (p + 1 < sizeof(buf)) buf[p++] = '-'; }
    if (v == 0) tmp[n++] = '0';
    while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n > 0 && p + 1 < sizeof(buf)) buf[p++] = tmp[--n];
    buf[p] = '\0';
    PAL_Log(buf);
}

static void input_push_menu(unsigned char action)
{
    if (g_menu_count >= (int)sizeof(g_menu_queue))
        return;
    g_menu_queue[g_menu_wr] = action;
    g_menu_wr = (g_menu_wr + 1) % (int)sizeof(g_menu_queue);
    g_menu_count++;
}

void Input_GamepadSample(const float axes[6])
{
    float lx, ly, ax, ay;
    int   dir = INPUT_MENU_NONE;

    if (axes == NULL)
        return;
    lx = axes[0];
    ly = axes[1];
    ax = fabsf(lx);
    ay = fabsf(ly);
    /* Dominant axis beyond the deadzone is the menu direction. SDL reports +Y as
     * down, so ly > 0 is DOWN. Taking the larger deflection means a slightly-off
     * diagonal fires one edge, not two. */
    if (ax >= ay) {
        if (lx >  INPUT_PAD_MENU_DEADZONE) dir = INPUT_MENU_RIGHT;
        else if (lx < -INPUT_PAD_MENU_DEADZONE) dir = INPUT_MENU_LEFT;
    } else {
        if (ly >  INPUT_PAD_MENU_DEADZONE) dir = INPUT_MENU_DOWN;
        else if (ly < -INPUT_PAD_MENU_DEADZONE) dir = INPUT_MENU_UP;
    }
    /* Edge only: fire on the transition INTO a direction, never while held and
     * never on release (no auto-repeat). */
    if (dir != g_pad_dir) {
        if (dir != INPUT_MENU_NONE)
            input_push_menu((unsigned char)dir);
        g_pad_dir = dir;
    }
}

static void input_poll_gamepad(void)
{
    float          axes[6];
    unsigned int   buttons = 0;
    if (PAL_Input_Gamepad(0, axes, &buttons))
        Input_GamepadSample(axes);
}

InputMenuAction Input_TakeMenuAction(void)
{
    unsigned char a;
    /* The engine drains this queue every frame while the menu is open and calls
     * no other input entry point on that path, so the gamepad is folded in here.
     * Edge detection makes a re-poll within one frame idempotent (a held stick
     * adds no second edge), so polling on the empty-queue check is safe. */
    if (g_menu_count <= 0)
        input_poll_gamepad();
    if (g_menu_count <= 0)
        return INPUT_MENU_NONE;
    a = g_menu_queue[g_menu_rd];
    g_menu_rd = (g_menu_rd + 1) % (int)sizeof(g_menu_queue);
    g_menu_count--;
    return (InputMenuAction)a;
}

void Input_QueueMenuAction(InputMenuAction a)
{
    if (a != INPUT_MENU_NONE)
        input_push_menu((unsigned char)a);
}

void Input_ClearMenuActions(void)
{
    g_menu_rd = g_menu_wr = g_menu_count = 0;
    g_pad_dir = 0;   /* a stick held across a menu close may fire one edge on reopen */
}

/* Pinned PAL physical key -> retail chat-scroll responder code (see input.h).
 * The literals are the retail key-name-table codes and MUST equal the
 * HUD_CHAT_SCROLL_* values in hud/hud_effects.h; input_selftest.c pins both sides
 * to the same numbers so they cannot drift. input.c does not include the HUD
 * header (input is the PAL-key owner; HUD stays PAL-free). */
int Input_ChatScrollCode(pal_key key)
{
    switch (key) {
    case PAL_KEY_UP:       return 0xad;   /* retail UPARROW   */
    case PAL_KEY_DOWN:     return 0xaf;   /* retail DOWNARROW */
    case PAL_KEY_HOME:     return 0xc7;   /* retail HOME      */
    case PAL_KEY_PAGEUP:   return 0xc9;   /* retail PGUP      */
    case PAL_KEY_END:      return 0xcf;   /* retail END       */
    case PAL_KEY_PAGEDOWN: return 0xd1;   /* retail PGDN      */
    default:               return 0;
    }
}

void Input_ResetMouse(void)
{
    g_mouse_dx = 0;
    g_mouse_dy = 0;
}

void Input_SetConsoleMode(int on)
{
    g_console_mode = on ? 1 : 0;
    g_con_rd = g_con_wr = g_con_count = 0;
}

static void input_push_console(InputConsoleEvent kind, char ch)
{
    if (g_con_count >= (int)(sizeof(g_con_queue) / sizeof(g_con_queue[0])))
        return;
    g_con_queue[g_con_wr].kind = (unsigned char)kind;
    g_con_queue[g_con_wr].ch = ch;
    g_con_wr = (g_con_wr + 1) % (int)(sizeof(g_con_queue) / sizeof(g_con_queue[0]));
    g_con_count++;
}

InputConsoleEvent Input_TakeConsoleEvent(int *ch)
{
    InputConsoleEvent ev;
    if (g_con_count <= 0)
        return INPUT_CONSOLE_NONE;
    ev = (InputConsoleEvent)g_con_queue[g_con_rd].kind;
    if (ch != NULL)
        *ch = (unsigned char)g_con_queue[g_con_rd].ch;
    g_con_rd = (g_con_rd + 1) % (int)(sizeof(g_con_queue) / sizeof(g_con_queue[0]));
    g_con_count--;
    return ev;
}

static char input_key_char(pal_key key)
{
    if (key >= PAL_KEY_A && key <= PAL_KEY_Z)
        return (char)('a' + (key - PAL_KEY_A));
    if (key >= PAL_KEY_0 && key <= PAL_KEY_9)
        return (char)('0' + (key - PAL_KEY_0));
    switch (key) {
    case PAL_KEY_SPACE:      return ' ';
    case PAL_KEY_MINUS:      return '-';
    case PAL_KEY_EQUALS:     return '=';
    case PAL_KEY_LBRACKET:   return '[';
    case PAL_KEY_RBRACKET:   return ']';
    case PAL_KEY_SEMICOLON:  return ';';
    case PAL_KEY_APOSTROPHE: return '\'';
    case PAL_KEY_COMMA:      return ',';
    case PAL_KEY_PERIOD:     return '.';
    case PAL_KEY_SLASH:      return '/';
    case PAL_KEY_BACKSLASH:  return '\\';
    default:                 return 0;
    }
}

void Input_HandleKey(pal_key key, int down)
{
    if (key <= PAL_KEY_NONE || key >= PAL_KEY_MAX)
        return;
    if (g_trace)
        input_log_key(key, down);
    if (down && !g_key[key]) {
        if (key == PAL_KEY_BACKQUOTE) {
            input_push_console(INPUT_CONSOLE_TOGGLE, 0);
        } else if (g_console_mode) {
            char c = input_key_char(key);
            if (key == PAL_KEY_ESCAPE)         input_push_console(INPUT_CONSOLE_TOGGLE, 0);
            else if (key == PAL_KEY_ENTER)     input_push_console(INPUT_CONSOLE_ENTER, 0);
            else if (key == PAL_KEY_BACKSPACE) input_push_console(INPUT_CONSOLE_BACKSPACE, 0);
            else if (key == PAL_KEY_UP)        input_push_console(INPUT_CONSOLE_UP, 0);
            else if (key == PAL_KEY_DOWN)      input_push_console(INPUT_CONSOLE_DOWN, 0);
            else if (c != 0)                   input_push_console(INPUT_CONSOLE_CHAR, c);
        }
        if (key == PAL_KEY_ENTER || key == PAL_KEY_SPACE)
            input_push_menu(INPUT_MENU_ACTIVATE);
        else if (key == PAL_KEY_ESCAPE)
            input_push_menu(INPUT_MENU_BACK);
        else if (key == PAL_KEY_UP || key == PAL_KEY_W)
            input_push_menu(INPUT_MENU_UP);
        else if (key == PAL_KEY_DOWN || key == PAL_KEY_S)
            input_push_menu(INPUT_MENU_DOWN);
        /* Retail adjusts a slider/choice/spin with the other two arrows, keys
         * 172/174 (menu-values.md §0.2); the binary key-name table pins them as
         * LEFTARROW/RIGHTARROW (VA 0x4f0798/0x4f0790). They are menu-only: in
         * gameplay the same keys still turn
         * the player in Input_Frame, and the engine drops queued menu edges
         * whenever the menu is closed. */
        else if (key == PAL_KEY_LEFT)
            input_push_menu(INPUT_MENU_LEFT);
        else if (key == PAL_KEY_RIGHT)
            input_push_menu(INPUT_MENU_RIGHT);
    }
    g_key[key] = down ? 1 : 0;
}

void Input_HandleMouse(int dx, int dy, int buttons)
{
    (void)buttons;
    g_mouse_dx += dx;
    g_mouse_dy += dy;
}

void Input_SetMoveSpeeds(float forward, float side)
{
    if (forward < 0.0f) forward = 0.0f;
    if (forward > 2000.0f) forward = 2000.0f;
    if (side < 0.0f) side = 0.0f;
    if (side > 2000.0f) side = 2000.0f;
    g_forward_speed = forward;
    g_side_speed = side;
}

static int      g_script_driven;
static int      g_attack_was_down;
static unsigned g_cmd_flags;
static int      g_impulse;

/* ---- actions ----------------------------------------------------------------- */

static const char *const k_action[INPUT_ACTIONS] = {
    "forward", "backward", "turnleft", "turnright", "strafeleft", "straferight", "strafe",
    "up", "down", "jump", "speed", "use", "attack", "look", "raisecamera", "midcamera",
    "lowercamera", "aimup", "aimdown"
};

static unsigned char g_latch[INPUT_ACTIONS];    /* "+forward" typed at the console */
static unsigned char g_was[INPUT_ACTIONS];      /* down in the previous frame */
static unsigned char g_pad[BIND_PAD_BUTTONS];
static float         g_pad_x, g_pad_y;          /* smoothed */
static float         g_pad_now[2];
static int           g_look_on = 1;             /* PINNED: on from the start, 0x43da00 */
static int           g_run_lock;
static int           g_aim;
static unsigned      g_camera;
static float         g_vertical;
static void        (*g_run_command)(const char *command);

static InputTuning g_tune = {
    INPUT_KEY_TURN_DPS, 1, 0.5f, 0.5f, 1, 0, 0.5f, 0.5f, 0, 0, 1
};

void Input_SetTuning(const InputTuning *t) { g_tune = *t; }
void Input_SetCommandHandler(void (*run)(const char *command)) { g_run_command = run; }

const char *Input_ActionName(int action)
{
    return action >= 0 && action < INPUT_ACTIONS ? k_action[action] : NULL;
}

void Input_Latch(int action, int on)
{
    if (action >= 0 && action < INPUT_ACTIONS)
        g_latch[action] = on != 0;
}

static int action_of(int slot)
{
    const char *c = Bind_Get(slot);
    int         i;

    if (c[0] == '+')
        for (i = 0; i < INPUT_ACTIONS; i++)
            if (strcmp(k_action[i], c + 1) == 0)
                return i;
    return -1;
}

static void actions_gather(unsigned char down[INPUT_ACTIONS])
{
    int slot, a;

    memcpy(down, g_latch, INPUT_ACTIONS);
    for (slot = PAL_KEY_NONE + 1; slot < BIND_SLOTS; slot++) {
        int held = slot < (int)PAL_KEY_MAX ? g_key[slot]
                                           : g_tune.pad && g_pad[slot - BIND_PAD(0)];
        if (held && (a = action_of(slot)) >= 0)
            down[a] = 1u;
    }
}

void Input_RunBinding(int slot)
{
    const char *c = Bind_Get(slot);

    if (c[0] != '\0' && c[0] != '+' && g_run_command != NULL)
        g_run_command(c);
}

void Input_SetScriptDriven(int on) { g_script_driven = on ? 1 : 0; }

int Input_ToggleLook(void)    { return g_look_on = !g_look_on; }
int Input_ToggleRunLock(void) { return g_run_lock = !g_run_lock; }
void Input_AimCenter(void)    { g_aim = INPUT_AIM_CENTER; }

int Input_LookHeld(void) { return g_look_on || g_was[INPUT_LOOK]; }

unsigned Input_CameraBits(void)
{
    unsigned b = g_camera | (Input_LookHeld() ? INPUT_CAMERA_LOOK : 0u);

    g_camera = 0u;
    return b;
}

int      Input_TakeAim(void)      { int a = g_aim; g_aim = INPUT_AIM_NONE; return a; }
float    Input_Vertical(void)     { return g_vertical; }
unsigned Input_CommandFlags(void) { return g_cmd_flags; }
void     Input_Impulse(int n)     { g_impulse = n; }
int      Input_TakeImpulse(void)  { int i = g_impulse; g_impulse = 0; return i; }

static void gather_command_flags(const unsigned char down[INPUT_ACTIONS])
{
    int attack = down[INPUT_ATTACK];

    g_cmd_flags = 0;
    if ((down[INPUT_SPEED] != 0) != (g_run_lock != 0)) g_cmd_flags |= INPUT_CMD_RUN;
    if (attack) g_cmd_flags |= INPUT_CMD_ATTACK;
    else if (g_attack_was_down) g_cmd_flags |= INPUT_CMD_ATTACKUP;
    g_attack_was_down = attack;
    if (down[INPUT_JUMP]) g_cmd_flags |= INPUT_CMD_JUMP;
    if (down[INPUT_USE]) g_cmd_flags |= INPUT_CMD_USE;
}

/* What retail does once per press: aim (0x43d520: the actor's pitch) and camera height. */
static void gather_presses(const unsigned char down[INPUT_ACTIONS])
{
#define PRESSED(a) (down[a] && !g_was[a])
    if (PRESSED(INPUT_AIMUP))    g_aim = INPUT_AIM_UP;
    if (PRESSED(INPUT_AIMDOWN))  g_aim = INPUT_AIM_DOWN;
    if (PRESSED(INPUT_RAISECAM)) g_camera |= INPUT_CAMERA_RAISE;
    if (PRESSED(INPUT_MIDCAM))   g_camera |= INPUT_CAMERA_MID;
    if (PRESSED(INPUT_LOWERCAM)) g_camera |= INPUT_CAMERA_LOWER;
#undef PRESSED
    memcpy(g_was, down, sizeof g_was);
    g_vertical = (float)(down[INPUT_UP] - down[INPUT_DOWN]);
}

static float clamp1(float v) { return v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v; }

/* 0x4a4f80: a small deflection is none, a larger one is averaged with the last. */
static float pad_axis(float raw, float *last)
{
    if (fabsf(raw) <= PAD_DEADZONE)
        return 0.0f;                    /* and keeps the old average, as retail does */
    *last = (*last + clamp1(raw)) * 0.5f;
    return *last;
}

static void pad_poll(void)
{
    float        axes[6] = { 0 };
    unsigned int buttons = 0u;

    /* 2: the pad arrives as keys, and must not act a second time. */
    if (!g_tune.pad || PAL_Input_Gamepad(0, axes, &buttons) != 1) {
        axes[0] = axes[1] = 0.0f;
        buttons = 0u;
    }
    Input_PadSample(axes[0], axes[1], buttons);
}

void Input_PadSample(float x, float y, unsigned buttons)
{
    int i;

    g_pad_now[0] = pad_axis(x, &g_pad_x);
    g_pad_now[1] = pad_axis(y, &g_pad_y);
    for (i = 0; i < BIND_PAD_BUTTONS; i++) {
        int now = (buttons >> i & 1u) != 0u;

        if (now && !g_pad[i]) {
            g_pad[i] = 1u;
            Input_RunBinding(BIND_PAD(i));
        }
        g_pad[i] = (unsigned char)now;
    }
}

/* Mouse and stick, 0x43ce20..0x43d1a0 and the end of 0x43d520. `turn` is radians to the
 * right, `forward` and `side` are in units of the walking speed. */
static void gather_analog(int mdx, int mdy, float dt, int strafe, float *turn, float *forward,
                          float *side)
{
    const float rate = SENSITIVITY_GAIN * g_tune.turnSpeed * INPUT_DEG2RAD * dt;
    float       x, y;

    if (g_tune.mouse && dt > 0.0f) {
        x = clamp1((float)mdx * MOUSE_FRAME / (dt * MOUSE_FULL)) * g_tune.mouseX;
        y = clamp1((float)mdy * MOUSE_FRAME / (dt * MOUSE_FULL)) * g_tune.mouseY;
        if (strafe) *side += x * SENSITIVITY_GAIN;
        else        *turn += x * rate;
        *forward += (g_tune.mouseFlipY ? -y : y) * SENSITIVITY_GAIN;
    }
    if (g_tune.pad) {
        x = (g_tune.padFlipX ? -1.0f : 1.0f) * g_pad_now[0] * g_tune.padX;
        y = g_pad_now[1] * g_tune.padY;
        if (strafe || g_tune.padStrafe) *side += x * SENSITIVITY_GAIN;
        else                            *turn += x * rate;
        *forward += (g_tune.padFlipY ? -y : y) * SENSITIVITY_GAIN;
    }
}

void Input_GetMoveIntent(float *forward, float *side, float *yawDeltaRad)
{
    if (forward != NULL) *forward = g_intent_forward;
    if (side != NULL)    *side = g_intent_side;
    if (yawDeltaRad != NULL) *yawDeltaRad = g_intent_yaw;
}

void Input_SetGrab(int on)
{
    if (g_inited)
        PAL_Input_SetGrab(on ? 1 : 0);
}

void Input_Init(void)
{
    int i;
    for (i = 0; i < PAL_KEY_MAX; i++)
        g_key[i] = 0;
    g_mouse_dx = 0;
    g_mouse_dy = 0;
    g_pad_dir = 0;
    memset(g_latch, 0, sizeof g_latch);
    memset(g_was, 0, sizeof g_was);
    memset(g_pad, 0, sizeof g_pad);
    g_pad_x = g_pad_y = g_pad_now[0] = g_pad_now[1] = 0.0f;
    g_look_on = 1;
    g_run_lock = 0;
    g_aim = g_impulse = 0;
    g_camera = 0u;
    Bind_Defaults(0);
    Input_ClearMenuActions();
    Input_SetConsoleMode(0);
    if (PAL_Input_Init() != PAL_OK) {
        g_inited = 0;
        PAL_Log("IN: input device unavailable; keyboard/mouse control disabled");
        return;
    }
    PAL_Input_SetKeyHandler(Input_HandleKey);
    PAL_Input_SetMouseHandler(Input_HandleMouse);
    g_inited = 1;
}

void Input_Shutdown(void)
{
    if (!g_inited)
        return;
    PAL_Input_SetKeyHandler(NULL);
    PAL_Input_SetMouseHandler(NULL);
    PAL_Input_Shutdown();
    g_inited = 0;
}

void Input_Frame(struct EntityPool *pool, int playerSlot, float dt)
{
    Entity *e;
    float   angles[3];
    float   vel[3];
    float   yawRad;
    float   fwd = 0.0f, strafe = 0.0f, speed;
    float   turn = 0.0f, analogForward = 0.0f, analogSide = 0.0f;
    int     mdx = g_mouse_dx, mdy = g_mouse_dy, turnKeys;
    unsigned char down[INPUT_ACTIONS];

    g_intent_forward = 0.0f;
    g_intent_side = 0.0f;
    g_intent_yaw = 0.0f;
    g_cmd_flags = 0;
    g_vertical = 0.0f;

    pad_poll();
    /* Motion with no player to receive it is dropped, so that it does not burst into the
     * first frame after a respawn; motion in a frame without length waits for the next. */
    if (dt > 0.0f || playerSlot < 0) {
        g_mouse_dx = 0;
        g_mouse_dy = 0;
    }
    if (!g_inited || pool == NULL)
        return;
    if (!Entity_IsLive(pool, playerSlot))
        return;
    e = Entity_At(pool, playerSlot);
    if (e == NULL)
        return;

    if (dt < 0.0f) dt = 0.0f;
    if (dt > INPUT_MAX_DT) dt = INPUT_MAX_DT;

    Entity_GetAngles(e, angles);
    Entity_GetVelocity(e, vel);

    /* Entity angles are radians; the variables are in degrees. */
    actions_gather(down);
    turnKeys = down[INPUT_TURNRIGHT] - down[INPUT_TURNLEFT];
    fwd    = (float)(down[INPUT_FORWARD] - down[INPUT_BACKWARD]);
    strafe = (float)(down[INPUT_STRAFERIGHT] - down[INPUT_STRAFELEFT]);
    if (down[INPUT_STRAFE]) {           /* 0x43c930: the turn keys step sideways */
        strafe = clamp1(strafe + (float)turnKeys);
        turnKeys = 0;
    }
    turn = (float)turnKeys * g_tune.turnSpeed * INPUT_DEG2RAD * dt;
    gather_analog(mdx, mdy, dt, down[INPUT_STRAFE], &turn, &analogForward, &analogSide);
    angles[0] += turn;
    speed = down[INPUT_SPEED] ? 2.0f : 1.0f;

    /* PINNED 0x43d520 (bits 1, 2, 4, 8): forward and sideways are added one by one and never
     * scaled down together. The scripts do the limiting: on the ground the accel routines cap
     * the sum, a jump (PlayerJump 0x8b5c) caps the forward part only. The normalised diagonal
     * is this module's own, for motion without the scripts. */
    if (!g_script_driven && fwd * fwd + strafe * strafe > 1.0f) {
        float inv = 1.0f / sqrtf(fwd * fwd + strafe * strafe);
        fwd *= inv;
        strafe *= inv;
    }
    fwd += analogForward;
    strafe += analogSide;

    yawRad = angles[0];
    gather_command_flags(down);
    gather_presses(down);
    if (g_script_driven) {
        g_intent_forward = fwd;
        g_intent_side    = strafe;
        g_intent_yaw     = -turn;    /* PINNED: +turnleft ADDS yaw (0x43d520 bit 0x40) */
        return;                      /* PlayerThink owns the actor's motion */
    }
    g_intent_forward = fwd * g_forward_speed * speed;
    g_intent_side    = strafe * g_side_speed * speed;
    g_intent_yaw     = turn;

    vel[0] = (cosf(yawRad) * fwd * g_forward_speed -
              sinf(yawRad) * strafe * g_side_speed) * speed;
    vel[1] = (sinf(yawRad) * fwd * g_forward_speed +
              cosf(yawRad) * strafe * g_side_speed) * speed;
    /* vel[2] is left to gravity/the motion hook. */

    Entity_SetVelocity(e, vel[0], vel[1], vel[2]);
    Entity_SetAngles(e, angles[0], angles[1], angles[2]);
}
