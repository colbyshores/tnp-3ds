/*
 * padkeys_selftest.c — the 3DS buttons as keys (n3ds/padkeys.h), run on the desktop with the
 * button masks of libctru's hid.h.
 *
 * Provenance: original.
 */
#include <stdio.h>

#include "pal.h"

#define BIT(n) (1U << (n))
enum {
    KEY_A = BIT(0), KEY_B = BIT(1), KEY_SELECT = BIT(2), KEY_START = BIT(3), KEY_DRIGHT = BIT(4),
    KEY_DLEFT = BIT(5), KEY_DUP = BIT(6), KEY_DDOWN = BIT(7), KEY_R = BIT(8), KEY_L = BIT(9),
    KEY_X = BIT(10), KEY_Y = BIT(11), KEY_ZL = BIT(14), KEY_ZR = BIT(15),
    KEY_CPAD_RIGHT = BIT(28), KEY_CPAD_LEFT = BIT(29), KEY_CPAD_UP = BIT(30)
};
#define KEY_CPAD_DOWN BIT(31)
#include "../n3ds/padkeys.h"

static int g_fails, g_checks, g_n;
static struct { pal_key key; int down; } g_ev[64];
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static void on_key(pal_key k, int down) { if (g_n < 64) { g_ev[g_n].key = k; g_ev[g_n++].down = down; } }
static int step(uint32_t held) { g_n = 0; padkeys_step(held, on_key); return g_n; }
static int is(int i, pal_key k, int down) { return i < g_n && g_ev[i].key == k && g_ev[i].down == down; }

int main(void)
{
    static const struct { uint32_t pad; pal_key alone, chord; } k[] = {
        { KEY_DUP, PAL_KEY_R, PAL_KEY_Q }, { KEY_DDOWN, PAL_KEY_F, PAL_KEY_BACKSPACE },
        { KEY_DLEFT, PAL_KEY_LBRACKET, PAL_KEY_C }, { KEY_DRIGHT, PAL_KEY_RBRACKET, PAL_KEY_X },
        { KEY_L, PAL_KEY_LEFT, PAL_KEY_DELETE }, { KEY_R, PAL_KEY_RIGHT, PAL_KEY_PAGEDOWN },
        { KEY_A, PAL_KEY_LCTRL, PAL_KEY_G }, { KEY_B, PAL_KEY_SPACE, PAL_KEY_END },
        { KEY_X, PAL_KEY_LSHIFT, PAL_KEY_V }, { KEY_Y, PAL_KEY_E, PAL_KEY_TAB },
        { KEY_START, PAL_KEY_ESCAPE, PAL_KEY_F6 }
    };
    float  axes[6];
    size_t i;

    for (i = 0; i < sizeof k / sizeof k[0]; i++) {
        CHECK(step(k[i].pad) == 1 && is(0, k[i].alone, 1));
        CHECK(step(k[i].pad) == 0 && step(0) == 1 && is(0, k[i].alone, 0));
        CHECK(step(KEY_SELECT) == 0);
        CHECK(step(KEY_SELECT | k[i].pad) == 1 && is(0, k[i].chord, 1));
        CHECK(step(k[i].pad) == 0);                     /* SELECT first: still the same key */
        CHECK(step(0) == 1 && is(0, k[i].chord, 0));    /* and no Enter */
        CHECK(step(0) == 0);
    }
    /* SELECT by itself is Enter, pressed and let go. */
    CHECK(step(KEY_SELECT) == 0 && step(0) == 1 && is(0, PAL_KEY_ENTER, 1));
    CHECK(step(0) == 1 && is(0, PAL_KEY_ENTER, 0) && step(0) == 0);
    /* What was held before stays what it is: running, then "previous weapon". */
    CHECK(step(KEY_X | KEY_CPAD_UP) == 2);
    CHECK(step(KEY_X | KEY_CPAD_UP | KEY_SELECT) == 0);
    CHECK(step(KEY_X | KEY_CPAD_UP | KEY_SELECT | KEY_DUP) == 1 && is(0, PAL_KEY_Q, 1));
    CHECK(step(0) == 3 && step(0) == 0);

    /* SELECT again while the other button is still down: that is no Enter either. */
    CHECK(step(KEY_SELECT | KEY_DUP) == 1 && is(0, PAL_KEY_Q, 1) && step(KEY_DUP) == 0);
    CHECK(step(KEY_SELECT | KEY_DUP) == 0 && step(KEY_SELECT) == 1 && is(0, PAL_KEY_Q, 0));
    CHECK(step(0) == 0);
    CHECK(step(KEY_SELECT) == 0 && step(0) == 1 && step(0) == 1);       /* the next one is */
    /* HOME while SELECT and "run" are held, both let go there: only releases come back. */
    CHECK(step(KEY_X) == 1 && step(KEY_X | KEY_SELECT) == 0);
    padkeys_suspend();
    CHECK(step(0) == 1 && is(0, PAL_KEY_LSHIFT, 0) && step(0) == 0);
    CHECK(step(KEY_SELECT) == 0 && step(0) == 1 && is(0, PAL_KEY_ENTER, 1) && step(0) == 1);

    /* The system's keyboard was closed with buttons that are still down: nothing until they are pressed again. */
    CHECK(step(KEY_A) == 1);
    padkeys_suspend();
    padkeys_back(KEY_A | KEY_SELECT | KEY_CPAD_UP);
    CHECK(step(KEY_A | KEY_SELECT | KEY_CPAD_UP) == 1);                 /* the old A is let go, and that is all */
    padkeys_menu(KEY_A | KEY_SELECT | KEY_CPAD_UP, axes);
    CHECK(step(KEY_A | KEY_CPAD_UP) == 0 && step(KEY_CPAD_UP) == 0 && step(KEY_CPAD_UP | KEY_B) == 1 && is(0, PAL_KEY_SPACE, 1));
    CHECK(step(0) == 1 && step(KEY_CPAD_UP) == 1 && is(0, PAL_KEY_UP, 1) && step(0) == 1);

    /* Menus: the circle pad is keys already, the D-pad is a stick, not both. */
    padkeys_menu(KEY_CPAD_UP | KEY_CPAD_LEFT, axes);
    CHECK(axes[0] == 0.0f && axes[1] == 0.0f);
    padkeys_menu(KEY_DDOWN | KEY_DLEFT, axes);
    CHECK(axes[0] == -1.0f && axes[1] == 1.0f && axes[2] == 0.0f);
    (void)step(KEY_SELECT); (void)step(KEY_SELECT | KEY_DUP);
    padkeys_menu(KEY_SELECT | KEY_DUP, axes);
    CHECK(axes[1] == 0.0f);
    printf("padkeys_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
