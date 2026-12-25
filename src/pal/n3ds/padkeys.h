/*
 * padkeys.h — the 3DS buttons as keys of pal.h. Apart from pal_n3ds.c so that
 * tests/padkeys_selftest.c can run it on the desktop; the KEY_ masks come from 3ds.h.
 *
 * Provenance: original code for this port; no retail counterpart.
 *
 *   Circle Pad  move + strafe     L / R      turn
 *   D-Pad       up next weapon, left/right choose item, down use it; menus: arrows
 *   A attack    B jump    Y use   X run    START menu (Esc)
 *   SELECT      let go without another button: accept (Enter), which also uses
 *   SELECT held, and
 *     D-Pad     up previous weapon, down medkit, left crouch, right stand up
 *     L / R     aim down / up     B aim level     A drop weapon
 *     Y         camera mode       X run lock      START quick save
 * What a key does is its binding (input/bind.c has the defaults), so Remap Controls applies.
 */
#ifndef TNP_PAL_PADKEYS_H
#define TNP_PAL_PADKEYS_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The buttons that mean something else while SELECT is held: all but the circle pad. */
#define PADKEYS_CHORDED (KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT | KEY_L | KEY_R | KEY_A | \
                         KEY_B | KEY_X | KEY_Y | KEY_ZL | KEY_ZR | KEY_START)
static uint32_t g_chord;                 /* those now held that were pressed so */
static int      g_used;                  /* this press of SELECT is not an Enter any more */
static uint8_t  g_down[PAL_KEY_MAX];
static uint32_t g_stale;                 /* held since something else was asked: nothing until they are let go */

static void pad_key(pal_key key, int now, pal_key_fn fn)
{
    if (now == g_down[key])
        return;
    g_down[key] = (uint8_t)now;
    if (fn != NULL)
        fn(key, now);
}

/* Once per pump, with every button now held. */
static void padkeys_step(uint32_t held, pal_key_fn fn)
{
    static const struct { uint32_t pad; pal_key key; } map[] = {
        { KEY_CPAD_UP, PAL_KEY_UP }, { KEY_CPAD_DOWN, PAL_KEY_DOWN },
        { KEY_L, PAL_KEY_LEFT }, { KEY_R, PAL_KEY_RIGHT },
        { KEY_CPAD_LEFT, PAL_KEY_A }, { KEY_CPAD_RIGHT, PAL_KEY_D },
        { KEY_DUP, PAL_KEY_R }, { KEY_DDOWN, PAL_KEY_F },            /* weapon, use item */
        { KEY_DLEFT, PAL_KEY_LBRACKET }, { KEY_DRIGHT, PAL_KEY_RBRACKET },   /* item */
        { KEY_A | KEY_ZR, PAL_KEY_LCTRL }, { KEY_B, PAL_KEY_SPACE }, { KEY_Y, PAL_KEY_E },
        { KEY_X | KEY_ZL, PAL_KEY_LSHIFT }, { KEY_START, PAL_KEY_ESCAPE },
    }, chord[] = {
        { KEY_DUP, PAL_KEY_Q }, { KEY_DDOWN, PAL_KEY_BACKSPACE },
        { KEY_DLEFT, PAL_KEY_C }, { KEY_DRIGHT, PAL_KEY_X },
        { KEY_L, PAL_KEY_DELETE }, { KEY_R, PAL_KEY_PAGEDOWN }, { KEY_B, PAL_KEY_END },
        { KEY_A | KEY_ZR, PAL_KEY_G }, { KEY_Y, PAL_KEY_TAB },
        { KEY_X | KEY_ZL, PAL_KEY_V }, { KEY_START, PAL_KEY_F6 },
    };
    static uint32_t before;
    uint32_t        pressed;
    size_t          i;

    g_stale &= held;
    held &= ~g_stale;
    pressed = held & ~before;

    /* A button belongs to the set it was pressed in until it is let go: letting SELECT go
     * first must not turn a held "aim up" into a turn. */
    if (pressed & KEY_SELECT)
        g_used = 0;
    if (held & KEY_SELECT)
        g_chord |= pressed & PADKEYS_CHORDED;
    g_chord &= held;
    if ((held & KEY_SELECT) && g_chord != 0)         /* also one still down from before */
        g_used = 1;
    pad_key(PAL_KEY_ENTER, (before & ~held & KEY_SELECT) != 0 && !g_used, fn);   /* one pump long */
    before = held;
    for (i = 0; i < sizeof map / sizeof map[0]; i++)
        pad_key(map[i].key, (held & ~g_chord & map[i].pad) != 0, fn);
    for (i = 0; i < sizeof chord / sizeof chord[0]; i++)
        pad_key(chord[i].key, (g_chord & chord[i].pad) != 0, fn);
}

/* The game stops being asked for a while. What is let go meanwhile is let go, but a SELECT
 * that was down was not meant as Enter. */
static void padkeys_suspend(void) { g_used = 1; }
/* It is asked again: what is down now was pressed for something else. */
static void padkeys_back(uint32_t held) { g_stale = held; }

/* The D-pad as a stick, for menus: its keys are weapon and item keys. The circle pad already
 * arrives there as the arrow keys and must not be reported twice. */
static void padkeys_menu(uint32_t held, float axes[6])
{
    held &= ~(g_chord | g_stale);
    memset(axes, 0, 6 * sizeof axes[0]);
    axes[0] = (held & KEY_DLEFT) ? -1.0f : (held & KEY_DRIGHT) ? 1.0f : 0.0f;
    axes[1] = (held & KEY_DUP) ? -1.0f : (held & KEY_DDOWN) ? 1.0f : 0.0f;
}

#endif /* TNP_PAL_PADKEYS_H */
