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
 * Each item carries its display name, its pinned item+0x80 text (menu-ui.md
 * §2.3/§4.2) and its pinned value set (menu-values.md §3). The +0x80 field is
 * overloaded by item type: for a type-0 action it is a console command line
 * ("QUIT", "RULE_SKILL n"); for a value item it is the cvar NAME the retail menu
 * writes through CON_FindVariable + CON_SetVariableValue (§4.2). This lane
 * records pinned text only and never calls the console; the engine routes it
 * (see menu.h). An empty cmd means a disclosed no-op — a parked submenu entry or
 * an item retail itself writes no cvar for.
 *
 * lo/hi are the shipped item_t+0x10/+0x14 bounds, step the retail step (0.05 for
 * every type-2 slider, 1 for a type-4 index), choices the per-index labels when
 * retail's item callback supplies text, and vdef the retail starting value — the
 * registered cvar default for a slider, the record's initial index for a choice.
 */
typedef struct {
    const char       *name;
    const char       *cmd;
    unsigned char     type;      /* menu-ui.md §2.4 item type (0 action .. 6 spin) */
    float             lo, hi, step;
    const char *const *choices;  /* type 4: hi+1 labels, or NULL for no text */
    float             vdef;
} menu_item;

#define NELEMS(a) ((int)(sizeof(a) / sizeof((a)[0])))

#define ACT(nm, c)           { nm, c, 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f }
#define PARK(nm)             { nm, "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f }
#define TOG(nm, c)           { nm, c, 1, 0.0f, 0.0f, 0.0f, NULL, 0.0f }
#define SLD(nm, c, l, h, d)  { nm, c, 2, l, h, 0.05f, NULL, d }
#define CHC(nm, c, n, ch, d) { nm, c, 4, 0.0f, (float)(n), 1.0f, ch, (float)(d) }

static const menu_item k_main[] = {
    { "Single Player", "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Multiplayer",   "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Options",       "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    ACT("Quit", "QUIT")
};
static const menu_item k_skill[] = {
    { "Recruit",     "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Mercenary",   "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Commando",    "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Legionnaire", "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    ACT("Back", "")
};
static const menu_item k_multi[] = {
    { "Host Game", "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Join Game", "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    ACT("Back", "")
};
/* Options (menu-ui.md §2.5, 0x505AA0): three submenu items in retail order,
 * plus this lane's Back (retail pops the parent chain on Escape). */
static const menu_item k_opts[] = {
    { "Controls", "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Audio",    "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Video",    "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    ACT("Back", "")
};
/*
 * Controls (0x507A78), record order: item 0 is the Remap Controls submenu entry
 * (0x509A50, 30 bind rows) and items 1..6 the toggles and sensitivity pairs
 * (menu-values.md §3.1). Remap Controls is out of scope and parked as a no-op
 * because its entry item is pinned. The slider bounds are the shipped
 * item_t+0x10/+0x14 (0..1 for all four) and the starting value is the registered
 * cvar default (0.5 at tnp_decompiled.c:49857-49860). Back is the lane's Escape
 * equivalent.
 */
static const menu_item k_controls[] = {
    PARK("Remap Controls"),
    TOG("Joystick", "JOYSTICK"),
    SLD("X Sensitivity", "JoySensitivityX",  0.0f, 1.0f, 0.5f),
    SLD("Y Sensitivity", "JoySensitivityY",  0.0f, 1.0f, 0.5f),
    TOG("Mouse", "MOUSE"),
    SLD("X Sensitivity", "MouseSensitivityX", 0.0f, 1.0f, 0.5f),
    SLD("Y Sensitivity", "MouseSensitivityY", 0.0f, 1.0f, 0.5f),
    ACT("Back", "")
};
/*
 * Audio (0x50BA28): 6 retail items, each a pinned cvar name. Slider bounds
 * 0..1; starting values are the registered defaults midi_volume 1.0
 * (tnp_decompiled.c:140692), cd_volume 0.2 (:132935), snd_volume 0.5 (:135671).
 */
static const menu_item k_audio[] = {
    TOG("MIDI", "MIDI_ACTIVE"),
    SLD("MIDI Volume", "MIDI_VOLUME", 0.0f, 1.0f, 1.0f),
    TOG("CD", "CD_ACTIVE"),
    SLD("CD Volume", "CD_VOLUME",     0.0f, 1.0f, 0.2f),
    TOG("SFX", "SND_ACTIVE"),
    SLD("SFX Volume", "SND_VOLUME",   0.0f, 1.0f, 0.5f),
    ACT("Back", "")
};
/*
 * Video (0x50DA00), record order: Video Modes (submenu 0x50F9D8, runtime
 * populated, parked), the three sliders, then two choices. GAMMA's lower bound
 * is 0.3, not the cvar's own clamp of 0 (menu-values.md §3.1); its starting
 * value is the registered default 0.8 (DAT_006bc5ec at tnp_decompiled.c:113261).
 * Screen Size is a 7-way choice retail draws as a bar with no text (flags 0x12),
 * Blit Overlays a 3-way choice whose labels are the strings at 0x513E44/4C/50
 * that its item callback appends (menu-values.md §3.2). Neither choice writes a
 * cvar in retail, so neither records a command here.
 */
static const char *const k_blit[] = { "AUTO", "ON", "OFF" };
static const menu_item k_video[] = {
    PARK("Video Modes"),
    SLD("Gamma Correction", "GAMMA",      0.3f, 1.0f, 0.8f),
    SLD("Brightness",       "BRIGHTNESS", 0.0f, 1.0f, 0.5f),
    SLD("Contrast",         "CONTRAST",   0.0f, 1.0f, 0.5f),
    CHC("Screen Size",   "", 6, NULL,    0),
    CHC("Blit Overlays", "", 2, k_blit, 0),
    ACT("Back", "")
};

static menu_screen g_screen = MENU_CLOSED;
static int         g_sel;
static int         g_skill;
static MenuAction  g_action;
static char        g_pending_cmd[64];
static int         g_pending_type;
static float       g_pending_value;
static int         g_pending_has_value;
static char        g_taken_cmd[64];
static TextFont    g_font;
static int         g_font_ok;

/* The lane's copy of each value item's current value. Retail keeps these in the
 * cvars (and re-seeds Blit Overlays from the renderer globals when the Video
 * menu opens, 0x444820); this lane cannot read cvars, so it seeds from the
 * retail defaults and is corrected by Menu_SetItemValue. */
static float v_controls[NELEMS(k_controls)];
static float v_audio[NELEMS(k_audio)];
static float v_video[NELEMS(k_video)];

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

static float *screen_values(int *count)
{
    switch (g_screen) {
    case MENU_CONTROLS: *count = NELEMS(k_controls); return v_controls;
    case MENU_AUDIO:    *count = NELEMS(k_audio);    return v_audio;
    case MENU_VIDEO:    *count = NELEMS(k_video);    return v_video;
    default:            *count = 0; return NULL;
    }
}

static void seed_screen(const menu_item *items, float *vals, int n)
{
    int i;
    for (i = 0; i < n; i++)
        vals[i] = items[i].vdef;
}

static void seed_values(void)
{
    seed_screen(k_controls, v_controls, NELEMS(k_controls));
    seed_screen(k_audio, v_audio, NELEMS(k_audio));
    seed_screen(k_video, v_video, NELEMS(k_video));
}

static void set_pending(const char *cmd, int type)
{
    g_pending_cmd[0] = '\0';
    if (cmd != NULL)
        strncat(g_pending_cmd, cmd, sizeof(g_pending_cmd) - 1);
    g_pending_type = type;
    g_pending_value = 0.0f;
    g_pending_has_value = 0;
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
    seed_values();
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
int Menu_OnVideoScreen(void) { return g_screen == MENU_VIDEO; }

int Menu_ItemType(int index)
{
    int n = 0;
    const menu_item *v = items(&n);
    return (v != NULL && index >= 0 && index < n) ? (int)v[index].type : -1;
}

int Menu_ItemValueSet(int index, float *lo, float *hi, float *step)
{
    int n = 0;
    const menu_item *v = items(&n);

    if (v == NULL || index < 0 || index >= n)
        return 0;
    if ((v[index].type != 2 && v[index].type != 4) || !(v[index].lo < v[index].hi))
        return 0;
    if (lo != NULL)
        *lo = v[index].lo;
    if (hi != NULL)
        *hi = v[index].hi;
    if (step != NULL)
        *step = v[index].step;
    return 1;
}

float Menu_ItemValue(int index)
{
    int n = 0, vn = 0;
    const menu_item *v = items(&n);
    float *vals = screen_values(&vn);

    if (v == NULL || vals == NULL || vn != n || index < 0 || index >= n)
        return 0.0f;
    return vals[index];
}

int Menu_SetItemValue(int index, float value)
{
    int n = 0, vn = 0;
    const menu_item *v = items(&n);
    float *vals = screen_values(&vn);

    if (v == NULL || vals == NULL || vn != n || index < 0 || index >= n)
        return 0;
    if ((v[index].type != 2 && v[index].type != 4) || !(v[index].lo < v[index].hi))
        return 0;
    if (value < v[index].lo) value = v[index].lo;
    if (value > v[index].hi) value = v[index].hi;
    vals[index] = value;
    return 1;
}

int Menu_ItemValueText(int index, char *out, int outsz)
{
    int n = 0, vn = 0;
    const menu_item *v = items(&n);
    float *vals = screen_values(&vn);

    if (out == NULL || outsz <= 0)
        return 0;
    out[0] = '\0';
    if (v == NULL || vals == NULL || vn != n || index < 0 || index >= n)
        return 0;

    if (v[index].type == 4 && v[index].lo < v[index].hi) {
        int idx = (int)vals[index];
        if (v[index].choices != NULL && idx >= 0 && idx <= (int)v[index].hi)
            snprintf(out, (size_t)outsz, "%s", v[index].choices[idx]);
        else
            snprintf(out, (size_t)outsz, "%d", idx);
        return 1;
    }
    if (v[index].type == 2 && v[index].lo < v[index].hi) {
        snprintf(out, (size_t)outsz, "%.2f", (double)vals[index]);
        return 1;
    }
    return 0;
}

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

/* Retail's Enter switch (MNU_Responder :55355) handles types 0, 1, 3 and 5.
 * A type-0 item stuffs its command line, a type-1 item flips its cvar, and
 * types 2/4/6 fall through to `return 1` having done nothing — values move on
 * the 172/174 pair, which this lane exposes as Menu_Adjust. */
static void activate_value_item(const menu_item *it)
{
    if (it->type == 1 && it->cmd[0] != '\0')
        set_pending(it->cmd, 1);
    else if (it->type == 0 && it->cmd[0] != '\0')
        set_pending(it->cmd, 0);
}

void Menu_Activate(void)
{
    int n = Menu_ItemCount();
    const menu_item *v = items(&n);

    /* An activation records a command only for a command or toggle item;
     * navigation, parked and value items leave the pending command empty. */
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
        else if (v != NULL) activate_value_item(&v[g_sel]);
        break;
    case MENU_AUDIO:
        if (g_sel == n - 1) { g_screen = MENU_OPTIONS; g_sel = 1; }   /* Back */
        else if (v != NULL) activate_value_item(&v[g_sel]);
        break;
    case MENU_VIDEO:
        if (g_sel == n - 1) { g_screen = MENU_OPTIONS; g_sel = 2; }   /* Back */
        else if (v != NULL) activate_value_item(&v[g_sel]);
        break;
    default:
        break;
    }
}

void Menu_Adjust(int delta)
{
    int n = 0, vn = 0, i;
    const menu_item *v = items(&n);
    float *vals = screen_values(&vn);
    int dir;

    set_pending(NULL, 0);
    if (delta == 0 || v == NULL || vals == NULL || vn != n)
        return;
    if (g_sel < 0 || g_sel >= n)
        return;
    dir = delta > 0 ? 1 : -1;
    i = g_sel;

    /* Retail: both arrows toggle a type-1 item, same as Enter (:55367, :55467,
     * :55565). */
    if (v[i].type == 1 && v[i].cmd[0] != '\0') {
        set_pending(v[i].cmd, 1);
        return;
    }

    if (v[i].type == 2 && v[i].cmd[0] != '\0' && v[i].lo < v[i].hi) {
        float val = vals[i];
        char buf[64];
        /* Retail: decrement only when lo < value, increment only when
         * value < hi, then clamp to the bound (MNU_Responder :55475, :55570). */
        if (dir < 0) {
            if (!(v[i].lo < val))
                return;
            val -= v[i].step;
            if (val < v[i].lo)
                val = v[i].lo;
        } else {
            if (!(val < v[i].hi))
                return;
            val += v[i].step;
            if (val > v[i].hi)
                val = v[i].hi;
        }
        vals[i] = val;
        snprintf(buf, sizeof(buf), "%s %.2f", v[i].cmd, (double)val);
        set_pending(buf, 2);
        g_pending_value = val;
        g_pending_has_value = 1;
        return;
    }
    if (v[i].type == 4 && v[i].lo < v[i].hi) {
        int idx = (int)vals[i];
        int lo = (int)v[i].lo, hi = (int)v[i].hi;
        /* Retail clamps the index at both ends and does not wrap
         * (MNU_Responder :55494, :55600; the sound gate at :55514/:55620
         * confirms it). The sink is the item callback, not a cvar, so no
         * command is recorded. */
        if (dir < 0) {
            if (idx <= lo)
                return;
            idx--;
        } else {
            if (idx >= hi)
                return;
            idx++;
        }
        vals[i] = (float)idx;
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

int Menu_PendingValue(float *value)
{
    if (value == NULL || !g_pending_has_value)
        return 0;
    *value = g_pending_value;
    return 1;
}

const char *Menu_TakePendingCommand(void)
{
    strncpy(g_taken_cmd, g_pending_cmd, sizeof(g_taken_cmd) - 1);
    g_taken_cmd[sizeof(g_taken_cmd) - 1] = '\0';
    g_pending_cmd[0] = '\0';
    g_pending_type = 0;
    g_pending_value = 0.0f;
    g_pending_has_value = 0;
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
        char val[32];
        line[0] = '\0';
        strncat(line, (i == g_sel) ? "> " : "  ", sizeof(line) - 1);
        strncat(line, Menu_ItemName(i), sizeof(line) - strlen(line) - 1);
        /* Retail shows a type-4 choice as text inside the label and a type-2
         * slider as a bar; the port prints both as text (menu.h). */
        if (Menu_ItemValueText(i, val, sizeof(val)) && val[0] != '\0') {
            strncat(line, " ", sizeof(line) - strlen(line) - 1);
            strncat(line, val, sizeof(line) - strlen(line) - 1);
        }
        drawn += Text_Draw(fb, w, h, 16, y, line, f, ink);
        y += f->lineHeight + 4;
    }
    drawn += Text_Draw(fb, w, h, 16, h - f->lineHeight - 8,
                       "Up/Down  Enter  Esc", f, ink);
    return drawn;
}
