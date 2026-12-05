/*
 * menu.c — see menu.h. Font loading is best-effort: a missing pack leaves the
 * menu navigable but undrawable, so headless tests need no assets.
 */
#include "menu.h"

#include <stdio.h>
#include <string.h>

typedef enum {
    MENU_CLOSED = 0,
    MENU_MAIN,
    MENU_SKILL,
    MENU_MULTI,
    MENU_OPTIONS
} menu_screen;

static const char *const k_main[]  = { "Single Player", "Multiplayer",
                                       "Options", "Quit" };
static const char *const k_skill[] = { "Recruit", "Mercenary", "Commando",
                                       "Legionnaire", "Back" };
static const char *const k_multi[] = { "Host Game", "Join Game", "Back" };
/* Options (menu-ui.md §2.5, 0x505AA0): three submenu items in retail order,
 * plus this lane's Back. Controls/Audio/Video are parked submenu entries —
 * their screens bind cvars via the console (menu-ui.md §4.2), which this
 * PAL-free lane cannot drive, so activating them is a no-op (no command is
 * invented). */
static const char *const k_opts[]  = { "Controls", "Audio", "Video", "Back" };

static menu_screen g_screen = MENU_CLOSED;
static int         g_sel;
static int         g_skill;
static MenuAction  g_action;
static char        g_pending_cmd[64];
static TextFont    g_font;
static int         g_font_ok;

static const char *const *items(int *count)
{
    switch (g_screen) {
    case MENU_MAIN:    *count = 4; return k_main;
    case MENU_SKILL:   *count = 5; return k_skill;
    case MENU_MULTI:   *count = 3; return k_multi;
    case MENU_OPTIONS: *count = 4; return k_opts;
    default:           *count = 0; return NULL;
    }
}

void Menu_Init(void)
{
    if (g_font_ok) {
        Text_FontFree(&g_font);      /* repeated init does not leak the blob */
        g_font_ok = 0;
    }
    g_screen = MENU_CLOSED;
    g_sel = 0;
    g_skill = 0;
    g_action = MENU_ACT_NONE;
    g_pending_cmd[0] = '\0';
    g_font_ok = Text_FontLoad("fonts\\scifnt.sfd", 0x20, &g_font);
}

void Menu_Shutdown(void)
{
    if (g_font_ok) {
        Text_FontFree(&g_font);
        g_font_ok = 0;
    }
    g_screen = MENU_CLOSED;
}

void Menu_Open(void)
{
    g_screen = MENU_MAIN;
    g_sel = 0;
    g_action = MENU_ACT_NONE;
    g_pending_cmd[0] = '\0';
}

void Menu_Close(void) { g_screen = MENU_CLOSED; }
int  Menu_IsOpen(void) { return g_screen != MENU_CLOSED; }
int  Menu_Skill(void) { return g_skill; }

const TextFont *Menu_Font(void)
{
    return g_font_ok ? &g_font : NULL;
}

const char *Menu_Title(void)
{
    switch (g_screen) {
    case MENU_MAIN:    return "TAKE NO PRISONERS";
    case MENU_SKILL:   return "SINGLE PLAYER";
    case MENU_MULTI:   return "MULTIPLAYER";
    case MENU_OPTIONS: return "OPTIONS";
    default:           return "";
    }
}

int Menu_ItemCount(void)
{
    int n = 0;
    (void)items(&n);
    return n;
}

const char *Menu_ItemName(int index)
{
    int n = 0;
    const char *const *v = items(&n);
    return (v != NULL && index >= 0 && index < n) ? v[index] : "";
}

int Menu_Selected(void) { return g_sel; }

void Menu_Move(int delta)
{
    int n = Menu_ItemCount();
    if (n <= 0)
        return;
    g_sel = (g_sel + delta) % n;
    if (g_sel < 0)
        g_sel += n;
}

void Menu_Activate(void)
{
    switch (g_screen) {
    case MENU_MAIN:
        if (g_sel == 0) { g_screen = MENU_SKILL; g_sel = 0; }
        else if (g_sel == 1) { g_screen = MENU_MULTI; g_sel = 0; }
        else if (g_sel == 2) { g_screen = MENU_OPTIONS; g_sel = 0; }
        else {
            /* Retail Quit item command string is "QUIT" (menu-ui.md §4.2). */
            g_pending_cmd[0] = '\0';
            strncat(g_pending_cmd, "QUIT", sizeof(g_pending_cmd) - 1);
            g_action = MENU_ACT_QUIT;
            g_screen = MENU_CLOSED;
        }
        break;
    case MENU_SKILL:
        if (g_sel < 4) {
            g_skill = g_sel;
            /* Retail skill item command string is "RULE_SKILL n"
             * (menu-ui.md:250); the engine stuffs it through the console. */
            snprintf(g_pending_cmd, sizeof(g_pending_cmd), "RULE_SKILL %d",
                     g_skill);
            g_action = MENU_ACT_START;
            g_screen = MENU_CLOSED;
        } else {
            g_screen = MENU_MAIN;
            g_sel = 0;
        }
        break;
    case MENU_MULTI:
        if (g_sel == 2) { g_screen = MENU_MAIN; g_sel = 1; }
        break;                       /* Host/Join parked until netcode */
    case MENU_OPTIONS:
        /* Controls/Audio/Video (0..2) are parked submenu entries; Back (3)
         * returns to Main on the Options item. */
        if (g_sel >= 3) { g_screen = MENU_MAIN; g_sel = 2; }
        break;
    default:
        break;
    }
}

const char *Menu_PendingCommand(void)
{
    return g_pending_cmd;
}

void Menu_Back(void)
{
    switch (g_screen) {
    case MENU_SKILL:   g_screen = MENU_MAIN; g_sel = 0; break;
    case MENU_MULTI:   g_screen = MENU_MAIN; g_sel = 1; break;
    case MENU_OPTIONS: g_screen = MENU_MAIN; g_sel = 2; break;
    default:           g_screen = MENU_CLOSED; break;
    }
}

MenuAction Menu_TakeAction(void)
{
    MenuAction a = g_action;
    g_action = MENU_ACT_NONE;
    return a;
}

int Menu_Draw(uint8_t *fb, int w, int h, const TextFont *font, int ink)
{
    const TextFont *f = font != NULL ? font : Menu_Font();
    int             n = Menu_ItemCount();
    int             i, y, drawn = 0;

    if (fb == NULL || w <= 0 || h <= 0)
        return 0;
    memset(fb, 0, (size_t)w * (size_t)h);
    if (f == NULL || f->count == 0)
        return 0;

    drawn += Text_Draw(fb, w, h, 16, 12, Menu_Title(), f, ink);
    y = 12 + f->lineHeight + 8;
    for (i = 0; i < n; i++) {
        char line[96];
        line[0] = '\0';
        strncat(line, (i == g_sel) ? "> " : "  ", sizeof(line) - 1);
        strncat(line, Menu_ItemName(i), sizeof(line) - strlen(line) - 1);
        drawn += Text_Draw(fb, w, h, 16, y, line, f, ink);
        y += f->lineHeight + 4;
    }
    drawn += Text_Draw(fb, w, h, 16, h - f->lineHeight - 8,
                       "Up/Down  Enter  Esc", f, ink);
    return drawn;
}
