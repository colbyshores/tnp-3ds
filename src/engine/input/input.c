/*
 * input.c — see input.h. PAL is the only platform surface here; entity setters
 * are the same ones the motion/physics slice already uses.
 *
 * Provenance: original, see input.h.
 */
#include "input.h"

#include "entity/entity.h"
#include "pal.h"

#include <math.h>

/* PORT DECISIONS (not pinned in the RE record): retail moves the player from
 * pcode + CL_SendMove with cl_*speed cvars; these values are a playable default
 * until that path is recovered. Walk/run are per-second world units, key turn is
 * degrees/second, and mouse sensitivity is degrees/pixel. */
#define INPUT_WALK_SPEED      200.0f
#define INPUT_RUN_SPEED       400.0f
#define INPUT_KEY_TURN_DPS    160.0f      /* PINNED: in_TurnSpeed default, 0x42f910 */
#define INPUT_MOUSE_DEG_PER_PX 0.25f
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

static int key_down(pal_key k)
{
    if (k <= PAL_KEY_NONE || k >= PAL_KEY_MAX)
        return 0;
    return g_key[k] != 0;
}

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

void Input_SetScriptDriven(int on) { g_script_driven = on ? 1 : 0; }
/* Retail switches `looktoggle` on when input starts (IN_Init, decomp 49929-49934: bit 0 of
 * 0x528134), so command bit 28 is set and the camera tilts 25 degrees and turns with
 * the player. PORT DECISION: Alt holds the straight-down view; retail toggles with Tab. */
int Input_LookHeld(void) { return !key_down(PAL_KEY_LALT); }
unsigned Input_CommandFlags(void) { return g_cmd_flags; }
int Input_TakeImpulse(void) { int i = g_impulse; g_impulse = 0; return i; }

static void gather_command_flags(void)
{
    int k, attack = key_down(PAL_KEY_MOUSE1) || key_down(PAL_KEY_LCTRL) ||
                    key_down(PAL_KEY_RCTRL);

    g_cmd_flags = 0;
    if (key_down(PAL_KEY_LSHIFT) || key_down(PAL_KEY_RSHIFT)) g_cmd_flags |= INPUT_CMD_RUN;
    if (attack) g_cmd_flags |= INPUT_CMD_ATTACK;
    else if (g_attack_was_down) g_cmd_flags |= INPUT_CMD_ATTACKUP;
    g_attack_was_down = attack;
    if (key_down(PAL_KEY_SPACE)) g_cmd_flags |= INPUT_CMD_JUMP;
    if (key_down(PAL_KEY_E) || key_down(PAL_KEY_ENTER)) g_cmd_flags |= INPUT_CMD_USE;
    for (k = 0; k <= 9; k++)
        if (key_down((pal_key)(PAL_KEY_0 + k))) g_impulse = (k == 0) ? 10 : k;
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
    float   turn = 0.0f;
    int     mdx = g_mouse_dx;

    /* Consume mouse motion even when there is no live player, so it does not
     * burst into the first frame after a respawn. */
    g_mouse_dx = 0;
    g_mouse_dy = 0;

    g_intent_forward = 0.0f;
    g_intent_side = 0.0f;
    g_intent_yaw = 0.0f;
    g_cmd_flags = 0;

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

    /* Entity angle fields are RADIANS (entity lane); the mouse/key rates are
     * authored in degrees, converted here. Mouse look is frame-independent. */
    turn += (float)mdx * (INPUT_MOUSE_DEG_PER_PX * INPUT_DEG2RAD);
    if (key_down(PAL_KEY_LEFT))  turn -= INPUT_KEY_TURN_DPS * INPUT_DEG2RAD * dt;
    if (key_down(PAL_KEY_RIGHT)) turn += INPUT_KEY_TURN_DPS * INPUT_DEG2RAD * dt;
    angles[0] += turn;

    if (key_down(PAL_KEY_W) || key_down(PAL_KEY_UP))    fwd += 1.0f;
    if (key_down(PAL_KEY_S) || key_down(PAL_KEY_DOWN))  fwd -= 1.0f;
    if (key_down(PAL_KEY_D)) strafe += 1.0f;
    if (key_down(PAL_KEY_A)) strafe -= 1.0f;

    /* Right/left arrows are turn-only; A/D are the strafe keys. */
    speed = (key_down(PAL_KEY_LSHIFT) || key_down(PAL_KEY_RSHIFT)) ? 2.0f : 1.0f;

    if (fwd * fwd + strafe * strafe > 1.0f) {
        float inv = 1.0f / sqrtf(fwd * fwd + strafe * strafe);
        fwd *= inv;
        strafe *= inv;
    }

    yawRad = angles[0];
    gather_command_flags();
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
