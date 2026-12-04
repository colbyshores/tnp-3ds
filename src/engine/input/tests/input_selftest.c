/*
 * input_selftest.c — the input seam against a real EntityPool.
 *
 * No pack is needed: PAL_Input_Init is headless-safe, and the handlers are
 * called directly (the same entry points PAL_Input_Pump dispatches to).
 */
#include "input/input.h"
#include "entity/entity.h"
#include "pal.h"

#include <math.h>
#include <stdio.h>

static int checks, failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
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

    /* Left arrow turns at 120 deg/s for dt=0.1 -> -12 deg = -0.2094395 rad. */
    Input_HandleKey(PAL_KEY_LEFT, 1);
    Input_Frame(&pool, slot, 0.1f);
    ang(&pool, slot, a);
    check(fabsf(a[0] - (-1.6057029f)) < 1e-4f,
          "left arrow turns -12 degrees in 100 ms");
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

    Input_Shutdown();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
