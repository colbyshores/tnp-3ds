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
    MENU_OPTIONS,
    MENU_CONTROLS,
    MENU_AUDIO,
    MENU_VIDEO
} menu_screen;

/*
 * Each item carries its display name and its pinned item+0x80 text (menu-ui.md
 * §2.3/§4.2). That field is overloaded by item type: for a type-0 action it is a
 * console command line ("QUIT", "RULE_SKILL n"); for a toggle/slider/choice it
 * is the cvar NAME the retail menu writes through CON_FindVariable +
 * CON_SetVariableValue (§4.2). This lane records the pinned text verbatim and
 * never calls the console; the engine routes it (see menu.h). An empty cmd means
 * a disclosed no-op — a parked submenu entry, or an item whose command/cvar the
 * note does not pin. The lane never invents a toggle/slider/choice value.
 */
typedef struct {
    const char *name;
    const char *cmd;
    unsigned char type;   /* menu-ui.md §2.4 item type (0 action .. 6 spin) */
} menu_item;

#define NELEMS(a) ((int)(sizeof(a) / sizeof((a)[0])))

static const menu_item k_main[] = {
    { "Single Player", "", 0 }, { "Multiplayer", "", 0 }, { "Options", "", 0 },
    { "Quit", "QUIT", 0 }
};
static const menu_item k_skill[] = {
    { "Recruit", "", 0 }, { "Mercenary", "", 0 }, { "Commando", "", 0 },
    { "Legionnaire", "", 0 }, { "Back", "", 0 }
};
static const menu_item k_multi[] = {
    { "Host Game", "", 0 }, { "Join Game", "", 0 }, { "Back", "", 0 }
};
/* Options (menu-ui.md §2.5, 0x505AA0): three submenu items in retail order,
 * plus this lane's Back (retail pops the parent chain on Escape). */
static const menu_item k_opts[] = {
    { "Controls", "", 0 }, { "Audio", "", 0 }, { "Video", "", 0 }, { "Back", "", 0 }
};
/*
 * Controls (menu-ui.md §2.5, 0x507A78): 7 retail items. The note abbreviates the
 * two sensitivity pairs as "X/Y Sensitivity"; they are separate X and Y items
 * (that is what makes the count 7). Each records its pinned cvar name. Item 7
 * "Remap Controls" (submenu 0x509A50, 30 bind rows) is out of scope and parked
 * as a no-op because its entry item is pinned. Back is the lane's Escape
 * equivalent.
 */
static const menu_item k_controls[] = {
    { "Joystick", "JOYSTICK", 1 },
    { "X Sensitivity", "JoySensitivityX", 2 },
    { "Y Sensitivity", "JoySensitivityY", 2 },
    { "Mouse", "MOUSE", 1 },
    { "X Sensitivity", "MouseSensitivityX", 2 },
    { "Y Sensitivity", "MouseSensitivityY", 2 },
    { "Remap Controls", "", 0 },
    { "Back", "", 0 }
};
/* Audio (menu-ui.md §2.5, 0x50BA28): 6 retail items, each a pinned cvar name. */
static const menu_item k_audio[] = {
    { "MIDI", "MIDI_ACTIVE", 1 },
    { "MIDI Volume", "MIDI_VOLUME", 2 },
    { "CD", "CD_ACTIVE", 1 },
    { "CD Volume", "CD_VOLUME", 2 },
    { "SFX", "SND_ACTIVE", 1 },
    { "SFX Volume", "SND_VOLUME", 2 },
    { "Back", "", 0 }
};
/*
 * Video (menu-ui.md §2.5, 0x50DA00): the record has 6 items but the note pins
 * only four names — GAMMA, BRIGHTNESS, CONTRAST (sliders) and "Blit Overlays"
 * (a choice). The other two items are unnamed in the note (one is the "Choose
 * Mode" submenu entry, 0x50F9D8, whose entry-item label is not pinned), so they
 * are omitted here rather than invented. "Blit Overlays" is named but its cvar
 * name is not pinned, so it is a disclosed no-op. The slider display labels are
 * not pinned either, so the pinned cvar name is used as the label. Back is the
 * lane's Escape equivalent.
 */
static const menu_item k_video[] = {
    { "GAMMA", "GAMMA", 2 },
    { "BRIGHTNESS", "BRIGHTNESS", 2 },
    { "CONTRAST", "CONTRAST", 2 },
    { "Blit Overlays", "", 4 },
    { "Back", "", 0 }
};

static menu_screen g_screen = MENU_CLOSED;
static int         g_sel;
static int         g_skill;
static MenuAction  g_action;
static char        g_pending_cmd[64];
static int         g_pending_type;
static char        g_taken_cmd[64];
static TextFont    g_font;
static int         g_font_ok;

static const menu_item *items(int *count)
{
    switch (g_screen) {
    case MENU_MAIN:     *count = NELEMS(k_main);    return k_main;
    case MENU_SKILL:    *count = NELEMS(k_skill);   return k_skill;
    case MENU_MULTI:    *count = NELEMS(k_multi);   return k_multi;
    case MENU_OPTIONS:  *count = NELEMS(k_opts);    return k_opts;
    case MENU_CONTROLS: *count = NELEMS(k_controls); return k_controls;
    case MENU_AUDIO:    *count = NELEMS(k_audio);   return k_audio;
    case MENU_VIDEO:    *count = NELEMS(k_video);   return k_video;
    default:            *count = 0; return NULL;
    }
}

static void set_pending(const char *cmd, int type)
{
    g_pending_cmd[0] = '\0';
    if (cmd != NULL)
        strncat(g_pending_cmd, cmd, sizeof(g_pending_cmd) - 1);
    g_pending_type = type;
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
    set_pending(NULL, 0);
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
    set_pending(NULL, 0);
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
    case MENU_MAIN:     return "TAKE NO PRISONERS";
    case MENU_SKILL:    return "SINGLE PLAYER";
    case MENU_MULTI:    return "MULTIPLAYER";
    case MENU_OPTIONS:  return "OPTIONS";
    case MENU_CONTROLS: return "CONTROLS";
    case MENU_AUDIO:    return "AUDIO";
    case MENU_VIDEO:    return "VIDEO";
    default:            return "";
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
    const menu_item *v = items(&n);
    return (v != NULL && index >= 0 && index < n) ? v[index].name : "";
}

int Menu_Selected(void) { return g_sel; }

void Menu_Move(int delta)
{
    int n = Menu_ItemCount();
    set_pending(NULL, 0);
    if (n <= 0)
        return;
    g_sel = (g_sel + delta) % n;
    if (g_sel < 0)
        g_sel += n;
}

void Menu_Activate(void)
{
    int n = Menu_ItemCount();

    /* An activation records a command only for a command item; navigation and
     * no-op items leave the pending command empty. */
    set_pending(NULL, 0);
    switch (g_screen) {
    case MENU_MAIN:
        if (g_sel == 0) { g_screen = MENU_SKILL; g_sel = 0; }
        else if (g_sel == 1) { g_screen = MENU_MULTI; g_sel = 0; }
        else if (g_sel == 2) { g_screen = MENU_OPTIONS; g_sel = 0; }
        else {
            /* Retail Quit item command string is "QUIT" (menu-ui.md §4.2). */
            set_pending("QUIT", 0);
            g_action = MENU_ACT_QUIT;
            g_screen = MENU_CLOSED;
        }
        break;
    case MENU_SKILL:
        if (g_sel < 4) {
            char buf[32];
            g_skill = g_sel;
            /* Retail skill item command string is "RULE_SKILL n"
             * (menu-ui.md:250); the engine stuffs it through the console. */
            snprintf(buf, sizeof(buf), "RULE_SKILL %d", g_skill);
            set_pending(buf, 0);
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
        if (g_sel == 0) { g_screen = MENU_CONTROLS; g_sel = 0; }
        else if (g_sel == 1) { g_screen = MENU_AUDIO; g_sel = 0; }
        else if (g_sel == 2) { g_screen = MENU_VIDEO; g_sel = 0; }
        else { g_screen = MENU_MAIN; g_sel = 2; }
        break;
    case MENU_CONTROLS:
        if (g_sel == n - 1) { g_screen = MENU_OPTIONS; g_sel = 0; }   /* Back */
        else set_pending(k_controls[g_sel].cmd, k_controls[g_sel].type);
        break;
    case MENU_AUDIO:
        if (g_sel == n - 1) { g_screen = MENU_OPTIONS; g_sel = 1; }   /* Back */
        else set_pending(k_audio[g_sel].cmd, k_audio[g_sel].type);
        break;
    case MENU_VIDEO:
        if (g_sel == n - 1) { g_screen = MENU_OPTIONS; g_sel = 2; }   /* Back */
        else set_pending(k_video[g_sel].cmd, k_video[g_sel].type);
        break;
    default:
        break;
    }
}

const char *Menu_PendingCommand(void)
{
    return g_pending_cmd;
}

int Menu_PendingType(void)
{
    return g_pending_type;
}

const char *Menu_TakePendingCommand(void)
{
    strncpy(g_taken_cmd, g_pending_cmd, sizeof(g_taken_cmd) - 1);
    g_taken_cmd[sizeof(g_taken_cmd) - 1] = '\0';
    g_pending_cmd[0] = '\0';
    g_pending_type = 0;
    return g_taken_cmd;
}

void Menu_Back(void)
{
    set_pending(NULL, 0);
    switch (g_screen) {
    case MENU_SKILL:    g_screen = MENU_MAIN;    g_sel = 0; break;
    case MENU_MULTI:    g_screen = MENU_MAIN;    g_sel = 1; break;
    case MENU_OPTIONS:  g_screen = MENU_MAIN;    g_sel = 2; break;
    case MENU_CONTROLS: g_screen = MENU_OPTIONS; g_sel = 0; break;
    case MENU_AUDIO:    g_screen = MENU_OPTIONS; g_sel = 1; break;
    case MENU_VIDEO:    g_screen = MENU_OPTIONS; g_sel = 2; break;
    default:            g_screen = MENU_CLOSED;  break;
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
