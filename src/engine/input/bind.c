/*
 * bind.c — see bind.h.
 *
 * Provenance: spec-derived (GPL v2 posture), see bind.h.
 */
#include "bind.h"

#include <string.h>

static char g_cmd[BIND_SLOTS][BIND_CMD_MAX];

static int upper(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

static int same(const char *a, const char *b)
{
    for (; *a != '\0' && upper((unsigned char)*a) == upper((unsigned char)*b); a++, b++)
        ;
    return *a == '\0' && *b == '\0';
}

/* Retail's names (0x4f0760), then the characters. */
static const struct { int slot; const char *name; } k_name[] = {
    { PAL_KEY_LALT, "ALT" },          { PAL_KEY_SPACE, "SPACE" },
    { PAL_KEY_BACKSPACE, "BACKSPACE" }, { PAL_KEY_ENTER, "ENTER" },
    { PAL_KEY_UP, "UPARROW" },        { PAL_KEY_DOWN, "DOWNARROW" },
    { PAL_KEY_RIGHT, "RIGHTARROW" },  { PAL_KEY_LEFT, "LEFTARROW" },
    { PAL_KEY_LSHIFT, "SHIFT" },      { PAL_KEY_LCTRL, "CTRL" },
    { PAL_KEY_TAB, "TAB" },           { PAL_KEY_ESCAPE, "ESCAPE" },
    { PAL_KEY_F1, "F1" },   { PAL_KEY_F2, "F2" },   { PAL_KEY_F3, "F3" },
    { PAL_KEY_F4, "F4" },   { PAL_KEY_F5, "F5" },   { PAL_KEY_F6, "F6" },
    { PAL_KEY_F7, "F7" },   { PAL_KEY_F8, "F8" },   { PAL_KEY_F9, "F9" },
    { PAL_KEY_F10, "F10" }, { PAL_KEY_F11, "F11" }, { PAL_KEY_F12, "F12" },
    { PAL_KEY_PAGEUP, "PGUP" },       { PAL_KEY_PAGEDOWN, "PGDN" },
    { PAL_KEY_HOME, "HOME" },         { PAL_KEY_END, "END" },
    { PAL_KEY_INSERT, "INS" },        { PAL_KEY_DELETE, "DEL" },
    { PAL_KEY_SEMICOLON, "SEMICOLON" }, { PAL_KEY_APOSTROPHE, "QUOTE" },
    { PAL_KEY_MINUS, "-" },           { PAL_KEY_EQUALS, "+" },
    { PAL_KEY_LBRACKET, "[" },        { PAL_KEY_RBRACKET, "]" },
    { PAL_KEY_COMMA, "," },           { PAL_KEY_PERIOD, "." },
    { PAL_KEY_SLASH, "/" },           { PAL_KEY_BACKSLASH, "\\" },
    { PAL_KEY_BACKQUOTE, "`" },       { PAL_KEY_EQUALS, "=" },
    { PAL_KEY_MOUSE1, "mouse1" },     { PAL_KEY_MOUSE2, "mouse2" },
    { PAL_KEY_MOUSE3, "mouse3" }
};
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

typedef struct { int slot; const char *cmd; } Pair;

/* TNP.CFG, which both sets include so that a machine without the file has them. */
#define TNP_CFG \
    { PAL_KEY_F6, "quicksave" },      { PAL_KEY_F8, "quickload" }, \
    { PAL_KEY_F11, "sizedown" },      { PAL_KEY_F12, "sizeup" }, \
    { PAL_KEY_1, "impulse 1" },       { PAL_KEY_2, "impulse 2" }, \
    { PAL_KEY_3, "impulse 3" },       { PAL_KEY_4, "impulse 4" }, \
    { PAL_KEY_5, "impulse 5" },       { PAL_KEY_6, "impulse 6" }, \
    { PAL_KEY_7, "impulse 7" },       { PAL_KEY_8, "impulse 8" }, \
    { PAL_KEY_9, "impulse 9" },       { PAL_KEY_0, "impulse 10" }, \
    { PAL_KEY_MINUS, "impulse 11" },  { PAL_KEY_EQUALS, "impulse 12" }, \
    { PAL_KEY_BACKSPACE, "impulse 76" }, { PAL_KEY_BACKSLASH, "impulse 85" }

/* The same in both sets: retail 0x4f1660 where the port had nothing on the key. */
#define SHARED \
    { PAL_KEY_UP, "+forward" },       { PAL_KEY_DOWN, "+backward" }, \
    { PAL_KEY_LEFT, "+turnleft" },    { PAL_KEY_RIGHT, "+turnright" }, \
    { PAL_KEY_COMMA, "+strafeleft" }, { PAL_KEY_PERIOD, "+straferight" }, \
    { PAL_KEY_LALT, "+strafe" },      { PAL_KEY_C, "+down" }, \
    { PAL_KEY_SLASH, "+jump" },       { PAL_KEY_LSHIFT, "+speed" }, \
    { PAL_KEY_LCTRL, "+attack" },     { PAL_KEY_Q, "prevweapon" }, \
    { PAL_KEY_G, "dropweapon" },      { PAL_KEY_H, "dropitem" }, \
    { PAL_KEY_PAGEUP, "+raisecamera" }, { PAL_KEY_HOME, "+midcamera" }, \
    { PAL_KEY_INSERT, "+lowercamera" }, { PAL_KEY_TAB, "looktoggle" }, \
    { PAL_KEY_PAGEDOWN, "+aimup" },   { PAL_KEY_END, "aimcenter" }, \
    { PAL_KEY_DELETE, "+aimdown" },   { PAL_KEY_MOUSE1, "+attack" }, \
    { PAL_KEY_MOUSE2, "+forward" },   { PAL_KEY_MOUSE3, "+jump" }, \
    { PAL_KEY_V, "speedtoggle" },     { PAL_KEY_P, "sb_togglepdd" }, \
    { PAL_KEY_F1, "showscore" },      { PAL_KEY_T, "talktoggle" }

static const Pair k_default[] = {
    { PAL_KEY_W, "+forward" },        { PAL_KEY_S, "+backward" },
    { PAL_KEY_A, "+strafeleft" },     { PAL_KEY_D, "+straferight" },
    { PAL_KEY_X, "+up" },             { PAL_KEY_SPACE, "+jump" },
    { PAL_KEY_E, "+use" },            { PAL_KEY_ENTER, "+use" },
    { PAL_KEY_R, "nextweapon" },      { PAL_KEY_F, "useitem" },
    { PAL_KEY_LBRACKET, "previtem" }, { PAL_KEY_RBRACKET, "nextitem" },
    /* No retail default for a pad: joy1.. are unbound there. */
    { BIND_PAD(0), "+attack" },       { BIND_PAD(1), "+jump" },
    { BIND_PAD(2), "useitem" },       { BIND_PAD(3), "+use" },
    { BIND_PAD(4), "prevweapon" },    { BIND_PAD(5), "nextweapon" },
    SHARED, TNP_CFG
};

static const Pair k_retail[] = {
    { PAL_KEY_D, "+up" },             { PAL_KEY_SPACE, "+use" },
    { PAL_KEY_A, "nextweapon" },      { PAL_KEY_ENTER, "useitem" },
    { PAL_KEY_W, "previtem" },        { PAL_KEY_S, "nextitem" },
    SHARED, TNP_CFG
};

int Bind_Canon(int slot)
{
    switch (slot) {
    case PAL_KEY_RSHIFT: return PAL_KEY_LSHIFT;
    case PAL_KEY_RCTRL:  return PAL_KEY_LCTRL;
    case PAL_KEY_RALT:   return PAL_KEY_LALT;
    default:             return slot;
    }
}

static int usable(int slot)
{
    return slot > (int)PAL_KEY_NONE && slot < BIND_SLOTS && slot != PAL_KEY_BACKQUOTE &&
           slot != PAL_KEY_ESCAPE;
}

const char *Bind_Get(int slot)
{
    slot = Bind_Canon(slot);
    return usable(slot) ? g_cmd[slot] : "";
}

int Bind_Set(int slot, const char *command)
{
    size_t n = 0;

    slot = Bind_Canon(slot);
    if (!usable(slot))
        return 0;
    /* A quote would end the word in the settings file; retail turns it into a space. */
    for (; command != NULL && command[n] != '\0' && n + 1u < BIND_CMD_MAX; n++)
        g_cmd[slot][n] = command[n] == '"' || (unsigned char)command[n] < ' ' ? ' ' : command[n];
    g_cmd[slot][n] = '\0';
    return 1;
}

void Bind_Clear(void) { memset(g_cmd, 0, sizeof g_cmd); }

static void install(const Pair *p, int n, int keep)
{
    for (; n > 0; n--, p++)
        if (!keep || g_cmd[p->slot][0] == '\0')
            (void)Bind_Set(p->slot, p->cmd);
}

void Bind_Defaults(int keep)
{
    if (!keep)
        Bind_Clear();
    install(k_default, COUNT(k_default), keep);
}

const char *Bind_Default(int slot)
{
    int i;

    for (i = 0; i < COUNT(k_default); i++)
        if (k_default[i].slot == Bind_Canon(slot))
            return k_default[i].cmd;
    return "";
}

void Bind_Retail(void)
{
    Bind_Clear();
    install(k_retail, COUNT(k_retail), 0);
}

const char *Bind_Name(int slot)
{
    static char text[8];
    int         i;

    slot = Bind_Canon(slot);
    for (i = 0; i < COUNT(k_name); i++)
        if (k_name[i].slot == slot)
            return k_name[i].name;
    text[1] = '\0';
    if (slot >= PAL_KEY_A && slot <= PAL_KEY_Z) {
        text[0] = (char)('a' + (slot - PAL_KEY_A));
    } else if (slot >= PAL_KEY_0 && slot <= PAL_KEY_9) {
        text[0] = (char)('0' + (slot - PAL_KEY_0));
    } else if (slot >= BIND_PAD(0) && slot < BIND_SLOTS) {
        int n = slot - BIND_PAD(0) + 1, at = 3;

        memcpy(text, "joy", 3);
        if (n >= 10)
            text[at++] = '1';
        text[at++] = (char)('0' + n % 10);
        text[at] = '\0';
    } else {
        return "";
    }
    return text;
}

int Bind_Slot(const char *name)
{
    int i, c;

    if (name == NULL || name[0] == '\0')
        return -1;
    for (i = 0; i < COUNT(k_name); i++)
        if (same(k_name[i].name, name))
            return k_name[i].slot;
    if (name[1] == '\0') {
        c = upper((unsigned char)name[0]);
        if (c >= 'A' && c <= 'Z') return PAL_KEY_A + (c - 'A');
        if (c >= '0' && c <= '9') return PAL_KEY_0 + (c - '0');
        if (c == '\'')            return PAL_KEY_APOSTROPHE;
        return -1;
    }
    if (upper(name[0]) == 'J' && upper(name[1]) == 'O' && upper(name[2]) == 'Y') {
        for (i = 3, c = 0; name[i] >= '0' && name[i] <= '9' && c < 100; i++)
            c = c * 10 + (name[i] - '0');
        if (i > 3 && name[i] == '\0' && c >= 1 && c <= BIND_PAD_BUTTONS)
            return BIND_PAD(c - 1);
    }
    return -1;
}

int Bind_Find(const char *command, int *slots, int max)
{
    int i, n = 0;

    for (i = PAL_KEY_NONE + 1; i < BIND_SLOTS; i++) {
        if (g_cmd[i][0] == '\0' || !same(g_cmd[i], command))
            continue;
        if (n < max)
            slots[n] = i;
        n++;
    }
    return n;
}

int Bind_Remap(const char *command, int slot)
{
    int have[2], n = Bind_Find(command, have, 2), i;

    slot = Bind_Canon(slot);
    if (!usable(slot))
        return 0;
    if (same(g_cmd[slot], command))
        return 1;
    if (n >= 2)
        for (i = PAL_KEY_NONE + 1; i < BIND_SLOTS; i++)
            if (same(g_cmd[i], command))
                g_cmd[i][0] = '\0';
    return Bind_Set(slot, command);
}
