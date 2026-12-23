/*
 * input_selftest.c — the input seam against a real EntityPool.
 *
 * No pack is needed: PAL_Input_Init is headless-safe, and the handlers are
 * called directly (the same entry points PAL_Input_Pump dispatches to).
 *
 * The last section is the menu-adjust seam: key edges taken from the input queue
 * drive Menu_Adjust the way engine_frame.c's menu branch does, and the recorded
 * pending command is checked against the pinned value sets
 * (research/notes/analysis/menu-values.md §3). The console apply step itself is
 * not linked here — menu-values.md §7 covers "<cvar> <value>" -> Console_SetFloat
 * through the engine's apply path.
 *
 * Provenance: original.
 */
#include "input/input.h"
#include "entity/entity.h"
#include "menu/menu.h"
#include "pal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int checks, failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

/* Mirror of engine_frame.c's menu branch: take one queued edge, route it, then
 * consume the pending command the way apply_menu_command() does. Returns the
 * action taken so the caller can assert on it. */
static InputMenuAction route_menu_action(char *cmd, int cmdsz)
{
    InputMenuAction a = Input_TakeMenuAction();

    if (cmd != NULL && cmdsz > 0)
        cmd[0] = '\0';
    if (a == INPUT_MENU_NONE)
        return a;
    if (a == INPUT_MENU_UP)            Menu_Move(-1);
    else if (a == INPUT_MENU_DOWN)     Menu_Move(1);
    else if (a == INPUT_MENU_ACTIVATE) Menu_Activate();
    else if (a == INPUT_MENU_BACK)     Menu_Back();
    else if (a == INPUT_MENU_LEFT)     Menu_Adjust(-1);
    else if (a == INPUT_MENU_RIGHT)    Menu_Adjust(1);
    if (cmd != NULL)
        strncpy(cmd, Menu_TakePendingCommand(), (size_t)cmdsz - 1);
    else
        (void)Menu_TakePendingCommand();
    return a;
}

/* Press and release a key, then route the single edge it produced. */
static InputMenuAction press(pal_key key, char *cmd, int cmdsz)
{
    InputMenuAction a;
    Input_HandleKey(key, 1);
    a = route_menu_action(cmd, cmdsz);
    Input_HandleKey(key, 0);
    return a;
}

/* Feed one gamepad sample and take the menu edge it produced (if any). */
static InputMenuAction pad(const float axes[6])
{
    Input_GamepadSample(axes);
    return Input_TakeMenuAction();
}

static void vel(EntityPool *pool, int slot, float out[3])
{
    Entity_GetVelocity(Entity_At(pool, slot), out);
}

static void ang(EntityPool *pool, int slot, float out[3])
{
    Entity_GetAngles(Entity_At(pool, slot), out);
}

int main(void)
{
    EntityPool pool;
    int slot;
    float v[3], a[3];
    const float tol = 0.05f;

    Input_Init();

    /* Chat read-cursor scroll mapping: PAL physical key -> retail responder code
     * (OVL_KeyResponder case 6). Pinned by the retail key-name table in tnp.exe
     * (.data VA 0x4f0760): 0xad UPARROW 0xaf DOWNARROW 0xc7 HOME 0xc9 PGUP
     * 0xcf END 0xd1 PGDN. These literals must equal HUD_CHAT_SCROLL_* in
     * hud/hud_effects.h (pinned to the same numbers in hud_effects_test.c). */
    check(Input_ChatScrollCode(PAL_KEY_UP)       == 0xad, "PAL UP -> 0xad (retail UPARROW)");
    check(Input_ChatScrollCode(PAL_KEY_DOWN)     == 0xaf, "PAL DOWN -> 0xaf (retail DOWNARROW)");
    check(Input_ChatScrollCode(PAL_KEY_HOME)     == 0xc7, "PAL HOME -> 0xc7 (retail HOME)");
    check(Input_ChatScrollCode(PAL_KEY_PAGEUP)   == 0xc9, "PAL PAGEUP -> 0xc9 (retail PGUP)");
    check(Input_ChatScrollCode(PAL_KEY_END)      == 0xcf, "PAL END -> 0xcf (retail END)");
    check(Input_ChatScrollCode(PAL_KEY_PAGEDOWN) == 0xd1, "PAL PAGEDOWN -> 0xd1 (retail PGDN)");
    /* Non-scroll keys map to 0 (LEFT/RIGHT are menu/gameplay, not chat scroll). */
    check(Input_ChatScrollCode(PAL_KEY_LEFT)  == 0, "PAL LEFT is not a chat-scroll key");
    check(Input_ChatScrollCode(PAL_KEY_RIGHT) == 0, "PAL RIGHT is not a chat-scroll key");
    check(Input_ChatScrollCode(PAL_KEY_A)     == 0, "PAL A is not a chat-scroll key");
    check(Input_ChatScrollCode(PAL_KEY_ENTER) == 0, "PAL ENTER is not a chat-scroll key");

    EntityPool_Init(&pool);
    /* Entity angle fields are radians (entity lane): -90 deg = -pi/2. */
    slot = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, -1.5707963268f, 0.0f, 0.0f);
    check(slot >= 0, "spawned a test entity");

    /* W walks along the facing (-Y at yaw -90). */
    Input_HandleKey(PAL_KEY_W, 1);
    Input_Frame(&pool, slot, 0.016f);
    vel(&pool, slot, v);
    check(fabsf(v[0]) < tol && fabsf(v[1] + 200.0f) < 1.0f,
          "W at yaw -90 -> (0,-200) world velocity");

    Input_HandleKey(PAL_KEY_LSHIFT, 1);
    Input_Frame(&pool, slot, 0.016f);
    vel(&pool, slot, v);
    check(fabsf(v[1] + 400.0f) < 1.0f, "shift runs at 400 units/s");

    Input_HandleKey(PAL_KEY_LSHIFT, 0);
    Input_HandleKey(PAL_KEY_W, 0);
    Input_HandleKey(PAL_KEY_S, 1);
    Input_Frame(&pool, slot, 0.016f);
    vel(&pool, slot, v);
    check(fabsf(v[1] - 200.0f) < 1.0f, "S reverses (walk backwards)");
    Input_HandleKey(PAL_KEY_S, 0);

    /* D strafes right of -Y: +X. */
    Input_HandleKey(PAL_KEY_D, 1);
    Input_Frame(&pool, slot, 0.016f);
    vel(&pool, slot, v);
    check(fabsf(v[0] - 200.0f) < 1.0f && fabsf(v[1]) < tol,
          "D at yaw -90 strafes +X");
    Input_HandleKey(PAL_KEY_D, 0);

    /* Diagonal W+D is normalised: |v| = 200, not 200*sqrt(2). */
    Input_HandleKey(PAL_KEY_W, 1);
    Input_HandleKey(PAL_KEY_D, 1);
    Input_Frame(&pool, slot, 0.016f);
    vel(&pool, slot, v);
    check(fabsf(v[0] - 141.42136f) < 1.0f && fabsf(v[1] + 141.42136f) < 1.0f,
          "diagonal W+D is normalised to walk speed");
    Input_HandleKey(PAL_KEY_W, 0);
    Input_HandleKey(PAL_KEY_D, 0);

    /* Mouse look: 40 px * 0.25 = +10 degrees = +0.1745329 rad. */
    Input_HandleMouse(40, 0, 0);
    Input_Frame(&pool, slot, 0.0f);
    ang(&pool, slot, a);
    check(fabsf(a[0] - (-1.3962634f)) < 1e-4f,
          "mouse dx 40 turns yaw by +10 degrees (radians stored)");

    /* Left arrow turns at 160 deg/s (in_TurnSpeed) for dt=0.1 -> -16 deg = -0.2792527 rad. */
    Input_HandleKey(PAL_KEY_LEFT, 1);
    Input_Frame(&pool, slot, 0.1f);
    ang(&pool, slot, a);
    check(fabsf(a[0] - (-1.6755161f)) < 1e-4f,
          "left arrow turns -16 degrees in 100 ms");
    Input_HandleKey(PAL_KEY_LEFT, 0);

    /* A dead slot is a no-op, not a crash: state must be unchanged. */
    {
        float o0[3], v0[3], a0[3], o1[3], v1[3], a1[3];
        Entity_GetOrigin(Entity_At(&pool, slot), o0);
        Entity_GetVelocity(Entity_At(&pool, slot), v0);
        Entity_GetAngles(Entity_At(&pool, slot), a0);
        Input_Frame(&pool, -1, 0.016f);
        Input_Frame(&pool, ENTITY_MAX_SLOTS + 5, 0.016f);
        Entity_GetOrigin(Entity_At(&pool, slot), o1);
        Entity_GetVelocity(Entity_At(&pool, slot), v1);
        Entity_GetAngles(Entity_At(&pool, slot), a1);
        check(o0[0] == o1[0] && o0[1] == o1[1] && o0[2] == o1[2] &&
              v0[0] == v1[0] && v0[1] == v1[1] && v0[2] == v1[2] &&
              a0[0] == a1[0] && a0[1] == a1[1] && a0[2] == a1[2],
              "bad player slots leave the entity unchanged");
    }

    /* menu edges */
    Input_ClearMenuActions();
    Input_HandleKey(PAL_KEY_ENTER, 1);
    check(Input_TakeMenuAction() == INPUT_MENU_ACTIVATE, "Enter queues activate");
    Input_HandleKey(PAL_KEY_ENTER, 0);
    check(Input_TakeMenuAction() == INPUT_MENU_NONE, "activate is consumed once");
    Input_HandleKey(PAL_KEY_W, 1);
    check(Input_TakeMenuAction() == INPUT_MENU_UP, "W queues up");
    Input_HandleKey(PAL_KEY_W, 0);
    Input_HandleKey(PAL_KEY_W, 1);
    check(Input_TakeMenuAction() == INPUT_MENU_UP, "key repeat from a new edge queues up");
    Input_HandleKey(PAL_KEY_W, 0);
    Input_HandleKey(PAL_KEY_ESCAPE, 1);
    check(Input_TakeMenuAction() == INPUT_MENU_BACK, "Escape queues back");
    Input_HandleKey(PAL_KEY_ESCAPE, 0);
    Input_ClearMenuActions();
    check(Input_TakeMenuAction() == INPUT_MENU_NONE, "clear drops queued actions");

    /* left/right arrows queue retail's 172/174 value-adjust pair (the two arrows
     * other than the selection pair, menu-values.md §0.2). */
    Input_HandleKey(PAL_KEY_LEFT, 1);
    check(Input_TakeMenuAction() == INPUT_MENU_LEFT, "left arrow queues adjust down");
    check(Input_TakeMenuAction() == INPUT_MENU_NONE, "adjust down is consumed once");
    Input_HandleKey(PAL_KEY_LEFT, 1);
    check(Input_TakeMenuAction() == INPUT_MENU_NONE, "a held key does not re-queue");
    Input_HandleKey(PAL_KEY_LEFT, 0);
    Input_HandleKey(PAL_KEY_LEFT, 1);
    check(Input_TakeMenuAction() == INPUT_MENU_LEFT, "left repeat from a new edge queues");
    Input_HandleKey(PAL_KEY_LEFT, 0);
    Input_HandleKey(PAL_KEY_RIGHT, 1);
    check(Input_TakeMenuAction() == INPUT_MENU_RIGHT, "right arrow queues adjust up");
    Input_HandleKey(PAL_KEY_RIGHT, 0);
    check(Input_TakeMenuAction() == INPUT_MENU_NONE, "adjust up is consumed once");

    /* Both arrows in one frame keep their order, and the other edges are intact. */
    Input_HandleKey(PAL_KEY_LEFT, 1);
    Input_HandleKey(PAL_KEY_RIGHT, 1);
    Input_HandleKey(PAL_KEY_UP, 1);
    check(Input_TakeMenuAction() == INPUT_MENU_LEFT &&
          Input_TakeMenuAction() == INPUT_MENU_RIGHT &&
          Input_TakeMenuAction() == INPUT_MENU_UP &&
          Input_TakeMenuAction() == INPUT_MENU_NONE,
          "left/right/up queue in press order without dropping edges");
    Input_HandleKey(PAL_KEY_LEFT, 0);
    Input_HandleKey(PAL_KEY_RIGHT, 0);
    Input_HandleKey(PAL_KEY_UP, 0);
    Input_ClearMenuActions();
    check(Input_TakeMenuAction() == INPUT_MENU_NONE, "clear drops queued adjust edges");

    /* The adjust keys stay menu-only: with no menu the engine drops the edges and
     * the same keys still turn the player. */
    Input_HandleKey(PAL_KEY_LEFT, 1);
    Input_ClearMenuActions();
    Input_Frame(&pool, slot, 0.1f);
    ang(&pool, slot, a);
    check(fabsf(a[0] - (-1.9547688f)) < 1e-4f,
          "held left still turns the player after the menu queue is cleared");
    Input_HandleKey(PAL_KEY_LEFT, 0);

    /* console events */
    {
        int ch = -1;
        Input_SetConsoleMode(0);
        Input_HandleKey(PAL_KEY_BACKQUOTE, 1);
        check(Input_TakeConsoleEvent(&ch) == INPUT_CONSOLE_TOGGLE,
              "backquote queues the toggle while console mode is off");
        Input_HandleKey(PAL_KEY_BACKQUOTE, 0);
        Input_HandleKey(PAL_KEY_A, 1);
        check(Input_TakeConsoleEvent(&ch) == INPUT_CONSOLE_NONE,
              "text keys are ignored while console mode is off");
        Input_HandleKey(PAL_KEY_A, 0);

        Input_SetConsoleMode(1);
        Input_HandleKey(PAL_KEY_A, 1);
        check(Input_TakeConsoleEvent(&ch) == INPUT_CONSOLE_CHAR && ch == 'a',
              "A queues the character a");
        Input_HandleKey(PAL_KEY_A, 0);
        Input_HandleKey(PAL_KEY_1, 1);
        check(Input_TakeConsoleEvent(&ch) == INPUT_CONSOLE_CHAR && ch == '1',
              "digit key");
        Input_HandleKey(PAL_KEY_1, 0);
        Input_HandleKey(PAL_KEY_MINUS, 1);
        check(Input_TakeConsoleEvent(&ch) == INPUT_CONSOLE_CHAR && ch == '-',
              "punctuation key");
        Input_HandleKey(PAL_KEY_MINUS, 0);
        Input_HandleKey(PAL_KEY_ENTER, 1);
        check(Input_TakeConsoleEvent(&ch) == INPUT_CONSOLE_ENTER, "enter event");
        Input_HandleKey(PAL_KEY_ENTER, 0);
        Input_HandleKey(PAL_KEY_BACKSPACE, 1);
        check(Input_TakeConsoleEvent(&ch) == INPUT_CONSOLE_BACKSPACE, "backspace event");
        Input_HandleKey(PAL_KEY_BACKSPACE, 0);
        Input_HandleKey(PAL_KEY_UP, 1);
        check(Input_TakeConsoleEvent(&ch) == INPUT_CONSOLE_UP, "history up event");
        Input_HandleKey(PAL_KEY_UP, 0);
        Input_HandleKey(PAL_KEY_DOWN, 1);
        check(Input_TakeConsoleEvent(&ch) == INPUT_CONSOLE_DOWN, "history down event");
        Input_HandleKey(PAL_KEY_DOWN, 0);
        Input_HandleKey(PAL_KEY_ESCAPE, 1);
        check(Input_TakeConsoleEvent(&ch) == INPUT_CONSOLE_TOGGLE,
              "Escape closes the console (toggle event)");
        Input_HandleKey(PAL_KEY_ESCAPE, 0);
        Input_SetConsoleMode(0);
    }

    /* --- menu-adjust seam: input edges -> Menu_Adjust -> pending command -----
     * Same routing as engine_frame.c's menu branch (route_menu_action above).
     * Video is the screen with the pinned value sets: Gamma Correction is the
     * [0.3, 1.0] slider with retail default 0.8 and the 0.05 step, Blit Overlays
     * the [0, 2] AUTO/ON/OFF choice whose retail sink is the item callback, not a
     * cvar (menu-values.md §3.1/§3.2). */
    {
        char cmd[64];
        float v;

        Menu_Init();
        Menu_Open();                       /* MAIN, sel 0 */
        Menu_Move(4); Menu_Activate();     /* -> OPTIONS, sel 0 */
        Menu_Move(2); Menu_Activate();     /* -> VIDEO, sel 0 */
        check(strcmp(Menu_Title(), "VIDEO") == 0, "navigated to the Video screen");
        Input_ClearMenuActions();

        Menu_Move(1);                      /* sel 1 = Gamma Correction */
        check(strcmp(Menu_ItemName(Menu_Selected()), "Gamma Correction") == 0,
              "selection is the Gamma Correction slider");
        check(fabsf(Menu_ItemValue(Menu_Selected()) - 0.8f) < 1e-5f,
              "slider starts at the retail default 0.8");

        check(press(PAL_KEY_RIGHT, cmd, sizeof(cmd)) == INPUT_MENU_RIGHT &&
              strcmp(cmd, "GAMMA 0.85") == 0,
              "right arrow steps the slider +0.05 and records GAMMA 0.85");
        check(fabsf(Menu_ItemValue(1) - 0.85f) < 1e-5f, "slider shadow is 0.85");
        check(Menu_PendingCommand()[0] == '\0', "the routed command is consumed once");

        check(press(PAL_KEY_LEFT, cmd, sizeof(cmd)) == INPUT_MENU_LEFT &&
              strcmp(cmd, "GAMMA 0.80") == 0,
              "left arrow steps the slider -0.05 and records GAMMA 0.80");
        check(fabsf(Menu_ItemValue(1) - 0.8f) < 1e-5f, "slider shadow is back to 0.8");

        Menu_Adjust(1);
        check(Menu_PendingValue(&v) && fabsf(v - 0.85f) < 1e-5f &&
              strcmp(Menu_PendingCommand(), "GAMMA 0.85") == 0,
              "Menu_PendingValue exposes the value the engine writes");
        (void)Menu_TakePendingCommand();

        Menu_SetItemValue(1, 0.3f);        /* the pinned low bound of GAMMA */
        press(PAL_KEY_LEFT, cmd, sizeof(cmd));
        check(cmd[0] == '\0' && fabsf(Menu_ItemValue(1) - 0.3f) < 1e-5f,
              "left arrow at the low bound is a silent no-op");
        Menu_SetItemValue(1, 1.0f);
        press(PAL_KEY_RIGHT, cmd, sizeof(cmd));
        check(cmd[0] == '\0' && fabsf(Menu_ItemValue(1) - 1.0f) < 1e-5f,
              "right arrow at the high bound is a silent no-op");

        Menu_Move(4);                      /* sel 5 = Blit Overlays (choice) */
        check(strcmp(Menu_ItemName(Menu_Selected()), "Blit Overlays") == 0,
              "selection is the Blit Overlays choice");
        press(PAL_KEY_RIGHT, cmd, sizeof(cmd));
        check(cmd[0] == '\0', "a choice adjustment records no command (retail sink is the callback)");
        (void)Menu_ItemValueText(5, cmd, sizeof(cmd));
        check(strcmp(cmd, "ON") == 0 && fabsf(Menu_ItemValue(5) - 1.0f) < 1e-5f,
              "right arrow steps the choice to ON");
        Menu_SetItemValue(5, 2.0f);
        press(PAL_KEY_RIGHT, cmd, sizeof(cmd));
        check(cmd[0] == '\0' && fabsf(Menu_ItemValue(5) - 2.0f) < 1e-5f,
              "choice clamps at its high index");
        Menu_SetItemValue(5, 0.0f);
        press(PAL_KEY_LEFT, cmd, sizeof(cmd));
        check(cmd[0] == '\0' && fabsf(Menu_ItemValue(5) - 0.0f) < 1e-5f,
              "choice clamps at its low index");

        Menu_Move(-5);                     /* sel 0 = Video Modes (parked, no value) */
        press(PAL_KEY_RIGHT, cmd, sizeof(cmd));
        check(cmd[0] == '\0', "adjusting an item with no value set records nothing");

        Menu_Back();
        Menu_Shutdown();
    }

    /* --- gamepad menu navigation (disclosed port extension) ------------------
     * PAL exposes an axis API (PAL_Input_Gamepad, six axes, no hat), so the left
     * stick maps to the menu directions with a deadzone and edge (no auto-repeat).
     * No menu-on-joystick path is pinned in the record; this is a port extension.
     * Tests feed Input_GamepadSample directly with synthetic axes (no pad). */
    {
        static const float c[6]    = { 0.0f,  0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        static const float up[6]   = { 0.0f, -0.9f, 0.0f, 0.0f, 0.0f, 0.0f};
        static const float dn[6]   = { 0.0f,  0.9f, 0.0f, 0.0f, 0.0f, 0.0f};
        static const float lf[6]   = {-0.9f,  0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        static const float rt[6]   = { 0.9f,  0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        static const float dz[6]   = { 0.0f, -0.4f, 0.0f, 0.0f, 0.0f, 0.0f}; /* inside deadzone */
        static const float diagx[6]= { 0.9f, -0.2f, 0.0f, 0.0f, 0.0f, 0.0f}; /* |x|>|y| -> RIGHT */
        static const float diagy[6]= { 0.2f, -0.9f, 0.0f, 0.0f, 0.0f, 0.0f}; /* |y|>|x| -> UP */
        static const float eqx[6]  = { 0.5f,  0.0f, 0.0f, 0.0f, 0.0f, 0.0f}; /* exactly deadzone */
        static const float eqy[6]  = { 0.0f,  0.5f, 0.0f, 0.0f, 0.0f, 0.0f};

        Input_ClearMenuActions();
        check(pad(c) == INPUT_MENU_NONE, "centered stick queues no edge");
        check(pad(up) == INPUT_MENU_UP, "stick up queues UP");
        check(pad(up) == INPUT_MENU_NONE, "a held stick does not auto-repeat");
        check(pad(c) == INPUT_MENU_NONE, "release queues no edge");
        check(pad(up) == INPUT_MENU_UP, "re-push after release queues UP again");

        Input_ClearMenuActions();
        check(pad(dn) == INPUT_MENU_DOWN, "stick down queues DOWN");
        Input_ClearMenuActions();
        check(pad(lf) == INPUT_MENU_LEFT, "stick left queues LEFT");
        Input_ClearMenuActions();
        check(pad(rt) == INPUT_MENU_RIGHT, "stick right queues RIGHT");

        Input_ClearMenuActions();
        check(pad(dz) == INPUT_MENU_NONE, "a deflection inside the deadzone queues nothing");
        Input_ClearMenuActions();
        check(pad(diagx) == INPUT_MENU_RIGHT, "a diagonal resolves to the dominant X axis");
        Input_ClearMenuActions();
        check(pad(diagy) == INPUT_MENU_UP, "a diagonal resolves to the dominant Y axis");
        Input_ClearMenuActions();
        check(pad(eqx) == INPUT_MENU_NONE, "exactly 0.5 X is inside the strict deadzone");
        Input_ClearMenuActions();
        check(pad(eqy) == INPUT_MENU_NONE, "exactly 0.5 Y is inside the strict deadzone");

        /* Keyboard edge queued before a gamepad edge drains FIFO in one frame. */
        Input_ClearMenuActions();
        Input_HandleKey(PAL_KEY_DOWN, 1);
        Input_GamepadSample(rt);
        check(Input_TakeMenuAction() == INPUT_MENU_DOWN, "keyboard edge drains first");
        check(Input_TakeMenuAction() == INPUT_MENU_RIGHT, "gamepad edge follows in FIFO order");
        Input_HandleKey(PAL_KEY_DOWN, 0);
        Input_ClearMenuActions();
    }

    Input_Shutdown();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
