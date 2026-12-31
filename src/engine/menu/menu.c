/*
 * menu.c — see menu.h. Font loading is best-effort: a missing pack leaves the
 * menu navigable but undrawable, so headless tests need no assets.
 *
 * Provenance: spec-derived (GPL v2 posture), see menu.h.
 */
#include "menu.h"

#include "pal.h"
#include "resource/resource.h"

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
    MENU_VIDEO,
    MENU_MODES,
    MENU_SAVE,
    MENU_LOAD,
    MENU_CREDITS,
    MENU_REMAP,
    MENU_HOST,
    MENU_JOIN,
    MENU_TOLD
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
#define SPN(nm, c, n, st, d) { nm, c, 6, 0.0f, (float)(n), (float)(st), NULL, (float)(d) }
#define TXT(nm, c)           { nm, c, 3, 0.0f, 0.0f, 0.0f, NULL, 0.0f }
#define CHC(nm, c, n, ch, d) { nm, c, 4, 0.0f, (float)(n), 1.0f, ch, (float)(d) }

static const menu_item k_main[] = {
    { "Single Player", "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Multiplayer",   "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Save Game",     "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Load Game",     "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Options",       "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Credits",       "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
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
    TXT("Player Name:", "name"),
    ACT("Back", "")
};
static const menu_item k_multi_in[] = { ACT("Leave the Game", "disconnect"), ACT("Back", "") };
/*
 * PORT DECISION: one screen for what retail asks on two, Choose Game (0x4FDB40, MENU.TXT 29..34) and Host Options
 * (0x4FFB18), in its order: Start, Level, Play Until twice. Left out: Zoners, Skill, Handicap, Team Play, Respawning (they
 * keep the usual rules of the game that is chosen) and the host's name. New: computer players. Its steps are the pad's:
 * retail counts by ones up to 1000. Enter on a choice takes the next one.
 */
static const char *const k_games[] = { "", "Kill at will", "Strike Force", "Assassin", "Arsenal", "Capture Crystal", "Stockpile" };
static const char *const k_aims[] = {   /* MENU.TXT 118..123 */
    "", "Kill Anything that moves", "Cooperate with other players", "Assassinate your target",
    "Kill with each weapon to score", "Capture the opponents crystal", "Bring crystals to base to score"
};
enum { HOST_START, HOST_GAME, HOST_MAP, HOST_SCORE, HOST_MINUTES, HOST_BOTS, HOST_BACK, HOST_ROWS };
static const menu_item k_hosting[HOST_ROWS] = {
    ACT("Start", ""),
    { "Game:", "host_game", 4, 1.0f, 6.0f, 1.0f, k_games, 1.0f },
    { "Level:", "", 4, 0.0f, 0.0f, 1.0f, NULL, 0.0f },
    SPN("Play Until (score):", "host_score", 100, 5, 20),
    SPN("Play Until (minutes):", "host_minutes", 60, 5, 0),
    SPN("Computer Players:", "host_bots", 7, 1, 2),
    ACT("Back", "")
};
static const char *const k_onoff[] = { "OFF", "ON" };
/* Options (menu-ui.md §2.5, 0x505AA0): three submenu items in retail order,
 * plus this lane's Back (retail pops the parent chain on Escape), and before it
 * PORT DECISION: the remastered rules (engine_rules.h). */
static const menu_item k_opts[] = {
    { "Controls", "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Audio",    "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    { "Video",    "", 0, 0.0f, 0.0f, 0.0f, NULL, 0.0f },
    CHC("Remastered Rules", "remastered_rules", 1, k_onoff, 0),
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
    ACT("Remap Controls", ""),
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
 * populated, see k_modes), the three sliders, then two choices. GAMMA's lower bound
 * is 0.3, not the cvar's own clamp of 0 (menu-values.md §3.1); its starting
 * value is the registered default 0.8 (DAT_006bc5ec at tnp_decompiled.c:113261).
 * Screen Size is a 7-way choice retail draws as a bar with no text (flags 0x12),
 * Blit Overlays a 3-way choice whose labels are the strings at 0x513E44/4C/50
 * that its item callback appends (menu-values.md §3.2). Neither choice writes a
 * cvar in retail, so neither records a command here.
 */
static const char *const k_blit[] = { "AUTO", "ON", "OFF" };
/*
 * PORT DECISION: Video Modes. Retail fills this screen with the modes that the machine's cards offer, the
 * software ones and those that begin with "D3D" (0x40d080). Here the choice is who draws. Two things about the
 * chip's light (docs/GPU-RENDERER.md, 3) are in Video itself, after retail's items. All three write archived
 * variables. On a machine that has only the chip's pictures (host.chipOnly) there is nothing to choose, and what
 * is about the software's picture is left out as well; instead it has the two of its screen's depth and the one for
 * 800 dots across (host.wideScreen).
 */
static const char *const k_renderer[] = { "SOFTWARE", "3D CARD" };
static const char *const k_shadows[] = { "ORIGINAL", "FINE" };
static const char *const k_light[] = { "ORIGINAL", "BRIGHT" };
static const char *const k_textures[] = { "ORIGINAL", "HD" };      /* HD: from the pack, if there is one */
static const menu_item k_modes[] = {
    CHC("Renderer", "gpu_renderer", 1, k_renderer, 1),
    ACT("Back", "")
};
static const menu_item k_video[] = {
    ACT("Video Modes", ""),
    SLD("Gamma Correction", "GAMMA",      0.3f, 1.0f, 0.8f),
    SLD("Brightness",       "BRIGHTNESS", 0.0f, 1.0f, 0.5f),
    SLD("Contrast",         "CONTRAST",   0.0f, 1.0f, 0.5f),
    CHC("Screen Size",   "", 6, NULL,    0),
    CHC("Blit Overlays", "", 2, k_blit, 0),
    CHC("Light",         "gpu_light",   1, k_light, 1),
    CHC("Shadows",       "gpu_shadows", 1, k_shadows, 1),
    CHC("Textures",      "gpu_textures", 1, k_textures, 1),
    ACT("Back", "")
};
static const char *const k_style[] = { "CLASSIC", "DEEP" };
static const menu_item k_video_chip[] = {
    CHC("Light",            "gpu_light",    1, k_light, 1),
    CHC("Shadows",          "gpu_shadows",  1, k_shadows, 1),
    CHC("Textures",         "gpu_textures", 1, k_textures, 1),
    CHC("3D Style",         "stereo_style", 1, k_style, 1),
    CHC("3D Depth",         "stereo_depth", 10, NULL, 10),
    CHC("800px Mode",       "wide_800",     1, k_onoff, 0),
    SLD("Gamma Correction", "GAMMA",      0.3f, 1.0f, 0.8f),
    SLD("Brightness",       "BRIGHTNESS", 0.0f, 1.0f, 0.5f),
    SLD("Contrast",         "CONTRAST",   0.0f, 1.0f, 0.5f),
    ACT("Back", "")
};

enum { MAIN_SINGLE, MAIN_MULTI, MAIN_SAVE, MAIN_LOAD, MAIN_OPTIONS, MAIN_CREDITS, MAIN_QUIT };

/*
 * Save Game (0x4F5BE0) and Load Game (0x4F7BB8) are filled when they open (0x443440,
 * 0x443740): slots 1..8, "Empty Slot" for a free one, which Load greys out. A Save item is
 * a text entry (type 3, 32 characters). Load has the quicksave as a ninth row (PORT: retail
 * reaches it with F8 only, and the 3DS has no F8).
 */
#define SAVE_ROWS  8
/* Remap Controls: the texts of MENU.TXT 68.. with retail's commands (0x4f1680), then what
 * TNP.CFG and the fixed keys do there and the port lets one change. */
#define BND(nm, c) { nm, c, 5, 0.0f, 0.0f, 0.0f, NULL, 0.0f }
static const menu_item k_remap[] = {
    ACT("Reset to Defaults", ""),
    BND("Forward", "+forward"),             BND("Backward", "+backward"),
    BND("Left", "+turnleft"),               BND("Right", "+turnright"),
    BND("Strafe Left", "+strafeleft"),      BND("Strafe Right", "+straferight"),
    BND("Strafe Mode", "+strafe"),          BND("Crouch", "+down"),
    BND("Stand", "+up"),                    BND("Jump", "+jump"),
    BND("Run", "+speed"),                   BND("Run Lock", "speedtoggle"),
    BND("Use/Action", "+use"),              BND("Fire", "+attack"),
    BND("Prev Weapon", "prevweapon"),       BND("Next Weapon", "nextweapon"),
    BND("Drop Weapon", "dropweapon"),       BND("Use Item", "useitem"),
    BND("Prev Item", "previtem"),           BND("Next Item", "nextitem"),
    BND("Drop Item", "dropitem"),           BND("Camera Up", "+raisecamera"),
    BND("Camera Mid", "+midcamera"),        BND("Camera Down", "+lowercamera"),
    BND("Camera Mode", "looktoggle"),       BND("Aim Up", "+aimup"),
    BND("Aim Center", "aimcenter"),         BND("Aim Down", "+aimdown"),
    BND("Scores", "showscore"),             BND("Chat", "talktoggle"),
    BND("PDD", "sb_togglepdd"),
    BND("Use Medkit", "impulse 76"),        BND("Detonator", "impulse 85"),
    BND("Quick Save", "quicksave"),         BND("Quick Load", "quickload")
};
#define REMAP_VISIBLE 9
static int  g_remapTop;
static int  g_capture;              /* 1 waiting for a key, 2 asking about one */
static int  g_captureSlot;
#define LOAD_ROWS  9
#define ENTRY_MAX  31               /* item value 0x20 with the NUL */
static menu_item g_slot[LOAD_ROWS];
static char      g_slotText[LOAD_ROWS][ENTRY_MAX + 1];
static char      g_slotCmd[LOAD_ROWS][24];
static int       g_slotUsed[LOAD_ROWS];
static MenuHost  g_host;

static int       g_typing;          /* a Save item is being written */
static char      g_entry[ENTRY_MAX + 1];

/* TEXT\\CREDITS.TXT (0x5119B0: no items, it only scrolls). */
#define CREDIT_LINES 160
static char  *g_credits;            /* the file, cut into strings */
static const char *g_creditLine[CREDIT_LINES];
static int    g_creditCount, g_creditTop;

static menu_screen g_screen = MENU_CLOSED;
static int         g_sel;

#define FOUND_ROWS 6
static menu_item   g_hosting[HOST_ROWS];        /* k_hosting with the levels there are for the game */
static menu_item   g_join[FOUND_ROWS + 2];      /* the found games, the address, Back */
static char        g_found[FOUND_ROWS][48], g_foundMore[FOUND_ROWS][64], g_foundWhere[FOUND_ROWS][32];
static int         g_foundGone;                 /* the one that was selected has gone with this picture */
static unsigned    g_listSerial;                /* goes up when a row holds something else */
static int         g_founds;
static char        g_told[160];                 /* MENU_TOLD */
static int         g_toldWaits;
static menu_screen g_toldBack;
static size_t      g_entryMost;                 /* letters that fit; only digits and dots */
static int         g_entryDigits;
static int         g_skill;
static MenuAction  g_action;
static char        g_pending_cmd[96];
static int         g_pending_type;
static float       g_pending_value;
static int         g_pending_has_value;
static char        g_taken_cmd[96];
static TextFont    g_font;
static int         g_font_ok;
static uint8_t    *g_cells;             /* g_font's glyphs on their 8x8 cells */

/* The lane's copy of each value item's current value. Retail keeps these in the
 * cvars (and re-seeds Blit Overlays from the renderer globals when the Video
 * menu opens, 0x444820); this lane cannot read cvars, so it seeds from the
 * retail defaults and is corrected by Menu_SetItemValue. */
static float v_opts[NELEMS(k_opts)];
static float v_controls[NELEMS(k_controls)];
static float v_audio[NELEMS(k_audio)];
static float v_video[NELEMS(k_video)];
static float v_video_chip[NELEMS(k_video_chip)];
static float v_modes[NELEMS(k_modes)];
static float v_hosting[HOST_ROWS];

static int chip_only(void) { return g_host.chipOnly != NULL && g_host.chipOnly(); }
static int playing(void) { return g_host.netPlaying != NULL && g_host.netPlaying(); }

static const menu_item k_told[] = { ACT("Cancel", ""), ACT("OK", "") };

static const menu_item *items(int *count)
{
    switch (g_screen) {
    case MENU_MAIN:     *count = NELEMS(k_main);    return k_main;
    case MENU_SKILL:    *count = NELEMS(k_skill);   return k_skill;
    case MENU_MULTI:
        *count = playing() ? NELEMS(k_multi_in) : NELEMS(k_multi);
        return playing() ? k_multi_in : k_multi;
    case MENU_HOST:     *count = HOST_ROWS;         return g_hosting;
    case MENU_JOIN:     *count = g_founds + 2;      return g_join;
    case MENU_TOLD:     *count = 1;                 return g_toldWaits ? &k_told[0] : &k_told[1];
    case MENU_OPTIONS:  *count = NELEMS(k_opts);    return k_opts;
    case MENU_CONTROLS: *count = NELEMS(k_controls); return k_controls;
    case MENU_AUDIO:    *count = NELEMS(k_audio);   return k_audio;
    case MENU_VIDEO:
        *count = chip_only() ? NELEMS(k_video_chip) : NELEMS(k_video);
        return chip_only() ? k_video_chip : k_video;
    case MENU_MODES:    *count = NELEMS(k_modes);   return k_modes;
    case MENU_SAVE:     *count = SAVE_ROWS;         return g_slot;
    case MENU_LOAD:     *count = LOAD_ROWS;         return g_slot;
    case MENU_REMAP:    *count = NELEMS(k_remap);   return k_remap;
    default:            *count = 0; return NULL;
    }
}

static float *screen_values(int *count)
{
    switch (g_screen) {
    case MENU_OPTIONS:  *count = NELEMS(k_opts);     return v_opts;
    case MENU_CONTROLS: *count = NELEMS(k_controls); return v_controls;
    case MENU_AUDIO:    *count = NELEMS(k_audio);    return v_audio;
    case MENU_VIDEO:
        *count = chip_only() ? NELEMS(k_video_chip) : NELEMS(k_video);
        return chip_only() ? v_video_chip : v_video;
    case MENU_MODES:    *count = NELEMS(k_modes);    return v_modes;
    case MENU_HOST:     *count = HOST_ROWS;          return v_hosting;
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
    seed_screen(k_opts, v_opts, NELEMS(k_opts));
    seed_screen(k_controls, v_controls, NELEMS(k_controls));
    seed_screen(k_audio, v_audio, NELEMS(k_audio));
    seed_screen(k_video, v_video, NELEMS(k_video));
    seed_screen(k_video_chip, v_video_chip, NELEMS(k_video_chip));
    seed_screen(k_modes, v_modes, NELEMS(k_modes));
    seed_screen(k_hosting, v_hosting, HOST_ROWS);
    memcpy(g_hosting, k_hosting, sizeof g_hosting);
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

/* Retail prints scifnt.sfd with a fixed advance of 8, each glyph placed by its origin
 * (DR_DrawFont 0x438f10, e.g. from 0x4211f0). Text_Draw advances by the glyph's width and
 * ignores origins, so the glyphs are redrawn once as whole 8x8 cells. */
#define CELL 8
static void font_to_cells(TextFont *f)
{
    int i, x, y;

    PAL_Mem_Free(g_cells);
    g_cells = (uint8_t *)PAL_Mem_Alloc((size_t)f->count * CELL * CELL);
    if (g_cells == NULL)
        return;
    for (i = 0; i < f->count; i++) {
        TextGlyph *g = &f->glyphs[i];
        uint8_t   *cell = g_cells + (size_t)i * CELL * CELL;

        for (y = 0; y < g->height; y++)
            for (x = 0; x < g->width; x++) {
                int cx = x - g->originX, cy = y - g->originY;
                if (cx >= 0 && cx < CELL && cy >= 0 && cy < CELL)
                    cell[cy * CELL + cx] = g->pixels[y * g->width + x];
            }
        g->pixels = cell;
        g->width = g->height = CELL;
        g->originX = g->originY = 0;
    }
    f->lineHeight = CELL;
}

/* ---- retail art ------------------------------------------------------------- */

enum { ART_FONT, ART_GREY, ART_LINE, ART_LOGO, ART_COUNT };
#define CREDIT_ROWS 14
static TextFont g_art[ART_COUNT];
static int      g_artOk;

static void art_free(void)
{
    int i;

    for (i = 0; i < ART_COUNT; i++)
        Text_FontFree(&g_art[i]);
    memset(g_art, 0, sizeof g_art);
    g_artOk = 0;
}

static void art_load(void)
{
    static const char *const name[ART_COUNT] = {
        "fonts\\menufont.sfd", "fonts\\menugray.sfd", "fonts\\undrline.sfd", "fonts\\tnplogo.sfd"
    };
    int i;

    g_artOk = 1;
    for (i = 0; i < ART_COUNT; i++)
        if (!Text_FontLoad(name[i], 0x20, &g_art[i]) || g_art[i].count < 1)
            g_artOk = 0;
}

static int glyph_blit(uint8_t *fb, int w, int h, const TextGlyph *g, int x, int y, float scale)
{
    int dw = (int)((float)g->width * scale), dh = (int)((float)g->height * scale);
    int i, k, n = 0;

    x -= (int)((float)g->originX * scale);
    y -= (int)((float)g->originY * scale);
    for (k = 0; k < dh; k++) {
        for (i = 0; i < dw; i++) {
            uint8_t v = g->pixels[(k * g->height / dh) * g->width + i * g->width / dw];

            if (v != 0u && x + i >= 0 && x + i < w && y + k >= 0 && y + k < h) {
                fb[(y + k) * w + x + i] = v;
                n++;
            }
        }
    }
    return n;
}

/* PORT: menufont.sfd has no full stop and no underline, which addresses and the place to write at need. Both are drawn
 * in the colour of its letters. */
#define SIGN_W 8
static int is_sign(char c) { return c == '.' || c == '_'; }

static int sign_blit(uint8_t *fb, int w, int h, char c, const TextFont *f, int x, int y, float scale)
{
    const int        letter = 'I' - f->firstChar, wide = (int)((c == '.' ? 3.0f : 8.0f) * scale + 0.5f), high = (int)(3.0f * scale + 0.5f);
    const TextGlyph *g = letter >= 0 && letter < f->count ? &f->glyphs[letter] : NULL;
    uint8_t          ink = 0u;
    int              i, k, n = 0;

    for (i = 0; g != NULL && i < g->width && ink == 0u; i++)    /* from the middle: the edge is dark */
        ink = g->pixels[g->height / 2 * g->width + (g->width / 2 + i) % g->width];
    if (ink == 0u)
        return 0;
    x += (int)(c == '.' ? 2.5f * scale : 2.0f * scale);       /* the letters reach two over their place */
    y += (int)(((float)(g->height - g->originY) - 4.0f) * scale);
    for (k = 0; k < high; k++)
        for (i = 0; i < wide; i++)
            if (x + i >= 0 && x + i < w && y + k >= 0 && y + k < h) {
                fb[(y + k) * w + x + i] = ink;
                n++;
            }
    return n;
}

/* DR_DrawFont 0x438f10, flags 1|2|8: centred on x, a glyph advances by its width plus
 * the given -2 (one wider than that when it is under two pixels), a space by 6. */
static int big_text(uint8_t *fb, int w, int h, int x, int y, const char *s,
                    const TextFont *f, float scale)
{
    float pen = 0.0f;
    int   pass, i, n = 0;

    for (pass = 0; pass < 2; pass++) {
        if (pass == 1)
            pen = (float)x - pen * 0.5f;
        for (i = 0; s[i] != '\0'; i++) {
            int              c = (unsigned char)s[i] - f->firstChar, adv = 6;
            const TextGlyph *g = c >= 0 && c < f->count ? &f->glyphs[c] : NULL;

            if (is_sign(s[i]))
                adv = SIGN_W;
            else if (g != NULL && s[i] != ' ' && s[i] != '|')
                adv = g->width - 2 + (g->width < 2);
            if (pass == 1 && is_sign(s[i]))
                n += sign_blit(fb, w, h, s[i], f, (int)pen, y, scale);
            else if (pass == 1 && g != NULL)
                n += glyph_blit(fb, w, h, g, (int)pen, y, scale);
            pen += (float)adv * scale;
        }
    }
    return n;
}

static int big_width(const char *s, const TextFont *f, float scale)
{
    float pen = 0.0f;
    int   i;

    for (i = 0; s[i] != '\0'; i++) {
        int c = (unsigned char)s[i] - f->firstChar;
        pen += (float)(is_sign(s[i]) ? SIGN_W : c > 0 && c < f->count ? f->glyphs[c].width - 2 + (f->glyphs[c].width < 2) : 6) * scale;
    }
    return (int)pen;
}

/* ---- slots, credits ---------------------------------------------------------- */

void Menu_SetHost(const MenuHost *host)
{
    memset(&g_host, 0, sizeof g_host);
    if (host != NULL)
        g_host = *host;
}

static int in_game(void) { return g_host.inGame == NULL || g_host.inGame(); }

static void slots_fill(void)
{
    int i;

    for (i = 0; i < LOAD_ROWS; i++) {
        g_slotUsed[i] = g_host.slotText != NULL &&
                        g_host.slotText(i + 1, g_slotText[i], sizeof g_slotText[i]);
        if (!g_slotUsed[i])
            snprintf(g_slotText[i], sizeof g_slotText[i], "%s",
                     i < SAVE_ROWS ? "Empty Slot" : "Quicksave");
        g_slotCmd[i][0] = '\0';
        if (g_screen == MENU_LOAD && g_slotUsed[i])
            snprintf(g_slotCmd[i], sizeof g_slotCmd[i], "loadgame %d", i + 1);
        memset(&g_slot[i], 0, sizeof g_slot[i]);
        g_slot[i].name = g_slotText[i];
        g_slot[i].cmd = g_slotCmd[i];
        g_slot[i].type = g_screen == MENU_SAVE ? 3 : 0;
    }
}

/* `<id> "<text>"` per line, ';' comments. */
static void credits_load(void)
{
    void  *file = NULL;
    size_t n = 0;
    char  *p;

    if (g_credits != NULL || Resource_LoadFile("TEXT\\CREDITS.TXT", &file, &n) != RESOURCE_OK ||
        file == NULL)
        return;
    g_credits = (char *)PAL_Mem_Alloc(n + 1u);
    if (g_credits != NULL) {
        memcpy(g_credits, file, n);
        for (p = g_credits; *p != '\0' && g_creditCount < CREDIT_LINES; ) {
            char *end = p + strcspn(p, "\r\n"), *open = p, *close;
            int   last = *end == '\0';

            *end = '\0';
            if (*p != ';' && (open = strchr(p, '"')) != NULL &&
                (close = strrchr(open + 1, '"')) != NULL) {
                *close = '\0';
                g_creditLine[g_creditCount++] = open + 1;
            }
            p = last ? end : end + 1;
        }
    }
    Resource_Free(file);
}

static void text_of(const char *cvar, char *out, size_t cap)
{
    out[0] = '\0';
    if (g_host.text != NULL)
        g_host.text(cvar, out, cap);
}

static const char *map_of(int i, const char **title)
{
    const char *name = NULL;

    *title = NULL;
    return g_host.netMap != NULL && i >= 0 && g_host.netMap((int)v_hosting[HOST_GAME], i, &name, title) ? name : NULL;
}

/* The levels for the game that is chosen, with the one of the variable, or the first when it does not have this game. */
static void hosting_fill(void)
{
    char        was[16];
    const char *name, *title;
    int         i, n;

    memcpy(g_hosting, k_hosting, sizeof g_hosting);
    text_of("host_map", was, sizeof was);
    v_hosting[HOST_MAP] = 0.0f;
    for (n = 0; (name = map_of(n, &title)) != NULL; n++) {
        for (i = 0; was[i] != '\0' && name[i] == was[i]; i++)
            ;
        if (was[i] == '\0' && name[i] == '\0')
            v_hosting[HOST_MAP] = (float)n;
    }
    g_hosting[HOST_MAP].hi = (float)(n > 1 ? n - 1 : 0);
}

/* The rows stay under the hand: whoever is at a game or at the address stays there when others come and go. When it is
 * his game that goes, he is at the address, and a press that was meant for the game does nothing. */
static void join_fill(void)
{
    const int was = g_founds, sel = g_sel;
    char      address[16], where[FOUND_ROWS][32], mine[32] = "";
    int       i, n = 0;

    if (sel >= 0 && sel < was)
        snprintf(mine, sizeof mine, "%s", g_foundWhere[sel]);
    while (n < FOUND_ROWS && g_host.netGame != NULL &&
           g_host.netGame(n, g_found[n], sizeof g_found[n], g_foundMore[n], sizeof g_foundMore[n])) {
        where[n][0] = '\0';
        if (g_host.netWhere != NULL)
            (void)g_host.netWhere(n, where[n], sizeof where[n]);
        n++;
    }
    for (i = 0; i < n && i < was && strcmp(where[i], g_foundWhere[i]) == 0; i++)
        ;
    g_listSerial += n != was || i < n;
    memcpy(g_foundWhere, where, (size_t)n * sizeof where[0]);
    memset(g_join, 0, sizeof g_join);
    for (i = 0; i < n; i++) {
        g_join[i].name = g_found[i];
        g_join[i].cmd = "";
    }
    text_of("net_address", address, sizeof address);
    g_join[n].name = address[0] != '\0' || g_typing ? "Address:" : "Type an Address";
    g_join[n].cmd = "net_address";
    g_join[n].type = 3;
    g_join[n + 1].name = "Back";
    g_join[n + 1].cmd = "";
    g_founds = n;
    g_foundGone = 0;
    if (sel >= was) {
        g_sel = sel + n - was;
    } else {
        for (i = 0; i < n && strcmp(g_foundWhere[i], mine) != 0; i++)
            ;
        g_sel = i;                      /* n: the address */
        g_foundGone = i == n;
    }
}

unsigned Menu_ListSerial(void) { return g_listSerial; }

int Menu_Looking(void) { return g_screen == MENU_JOIN; }

void Menu_Frame(void)
{
    if (g_screen == MENU_JOIN)
        join_fill();
}

void Menu_Tell(const char *text, int waiting, int host)
{
    snprintf(g_told, sizeof g_told, "%s", text);
    g_toldWaits = waiting;
    g_toldBack = host ? MENU_HOST : MENU_JOIN;
    g_screen = MENU_TOLD;
    g_sel = 0;
    g_typing = g_capture = 0;
}

static void open_screen(menu_screen s)
{
    g_screen = s;
    g_sel = 0;
    g_typing = g_capture = 0;
    if (s == MENU_SAVE || s == MENU_LOAD)
        slots_fill();
    if (s == MENU_CREDITS) {
        credits_load();
        g_creditTop = 0;
    }
    if (s == MENU_JOIN) {
        g_founds = 0;
        join_fill();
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
    set_pending(NULL, 0);
    seed_values();
    g_font_ok = Text_FontLoad("fonts\\scifnt.sfd", 0x20, &g_font);
    if (g_font_ok)
        font_to_cells(&g_font);
    art_free();
    art_load();
}

void Menu_Shutdown(void)
{
    if (g_font_ok) {
        Text_FontFree(&g_font);
        g_font_ok = 0;
    }
    art_free();
    PAL_Mem_Free(g_cells);
    g_cells = NULL;
    PAL_Mem_Free(g_credits);
    g_credits = NULL;
    g_creditCount = 0;
    g_typing = 0;
    g_screen = MENU_CLOSED;
}

void Menu_Open(void)
{
    open_screen(MENU_MAIN);
    g_action = MENU_ACT_NONE;
    set_pending(NULL, 0);
}

void Menu_Close(void) { g_screen = MENU_CLOSED; g_typing = g_capture = 0; }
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
    case MENU_MODES:    return "VIDEO MODES";
    case MENU_SAVE:     return "SAVE GAME";
    case MENU_LOAD:     return "LOAD GAME";
    case MENU_CREDITS:  return "CREDITS";
    case MENU_REMAP:    return "REMAP CONTROLS";
    case MENU_HOST:     return "HOST GAME";
    case MENU_JOIN:     return "JOIN GAME";
    case MENU_TOLD:     return "MULTIPLAYER";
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

/* The retail flag bit 0: drawn grey, does nothing (0x443420, 0x443440, 0x443740). The
 * port adds what this machine cannot have. */
int Menu_ItemGreyed(int index)
{
    if (g_screen == MENU_MAIN)
        return (index == MAIN_SAVE && !in_game()) || ((index == MAIN_SAVE || index == MAIN_LOAD) && playing());
    if (g_screen == MENU_HOST)
        return (index == HOST_SCORE || index == HOST_MINUTES) && v_hosting[HOST_GAME] == 2.0f;
    if (g_screen == MENU_MULTI || g_screen == MENU_JOIN || g_screen == MENU_TOLD)
        return 0;
    if (g_screen == MENU_SAVE)
        return !in_game();
    if (g_screen == MENU_LOAD)
        return index >= 0 && index < LOAD_ROWS && !g_slotUsed[index];
    if (g_screen == MENU_OPTIONS || (g_screen == MENU_MODES && index == 0))
        return 0;                         /* its note is only a note */
    return Menu_ItemNote(index)[0] != '\0';
}

const char *Menu_ItemNote(int index)
{
    int              n = 0;
    const menu_item *v = items(&n);

    if (v == NULL || index < 0 || index >= n)
        return "";
    if (g_screen == MENU_OPTIONS && v[index].type == 4)
        return in_game() ? "Counts from the next level on" : "A locked terminal warns before the guards come";
    if (g_screen == MENU_AUDIO && strncmp(v[index].cmd, "CD_", 3) == 0 &&
        (g_host.cdPresent == NULL || !g_host.cdPresent()))
        return "No music CD: the MIDI score plays";
    if (g_screen == MENU_CONTROLS && (strcmp(v[index].cmd, "JOYSTICK") == 0 ||
                                      strncmp(v[index].cmd, "JoySens", 7) == 0) &&
        g_host.padIsKeys != NULL && g_host.padIsKeys())
        return "The pad is always on: see Remap Controls";
    if (g_screen == MENU_MODES && index == 0 && v_modes[0] != 0.0f && g_host.noChip != NULL && g_host.noChip())
        return "There is none: the software draws";
    if (g_screen == MENU_VIDEO && (strncmp(v[index].cmd, "gpu_", 4) == 0 || strncmp(v[index].cmd, "stereo_", 7) == 0 ||
                                   strcmp(v[index].cmd, "wide_800") == 0) &&
        g_host.noChip != NULL && g_host.noChip())
        return "There is none: the software draws";
    if (g_screen == MENU_VIDEO && strncmp(v[index].cmd, "gpu_", 4) == 0 && !chip_only() &&
        g_host.value != NULL && g_host.value("gpu_renderer", 1.0f) == 0.0f)
        return "This is for the 3D card: see Video Modes";
    if (g_screen == MENU_VIDEO && strcmp(v[index].cmd, "gpu_textures") == 0 && (g_host.hdPresent == NULL || !g_host.hdPresent()))
        return "No Textures/HD.pak: these are the original's";
    if (g_screen == MENU_VIDEO && strcmp(v[index].cmd, "wide_800") == 0 && (g_host.wideScreen == NULL || !g_host.wideScreen()))
        return "This console's screen cannot show it";
    if (g_screen == MENU_MAIN && (index == MAIN_SAVE || index == MAIN_LOAD) && playing())
        return "Not in a game with others";
    if (g_screen == MENU_HOST)
        return Menu_ItemGreyed(index)  ? "Strike Force ends with the mission"
               : index == HOST_START   ? "Others find it under Join Game"
               : index == HOST_GAME    ? k_aims[(int)v_hosting[HOST_GAME]]
               : index == HOST_BOTS    ? "They make room for whoever joins"
                                       : "";
    if (g_screen == MENU_JOIN) {
        if (index < g_founds)
            return g_foundMore[index];
        return g_host.netUp != NULL && !g_host.netUp() ? "There is no network"
               : g_founds == 0                         ? "Looking for games in the network..."
                                                       : "";
    }
    return "";
}

int Menu_Capturing(void) { return g_capture != 0; }
int Menu_Asking(void)    { return g_capture == 2; }
void Menu_CaptureCancel(void) { g_capture = 0; }

void Menu_CaptureAnswer(int yes)
{
    if (g_capture == 2 && yes && g_host.rebind != NULL)
        g_host.rebind(k_remap[g_sel].cmd, g_captureSlot);
    g_capture = 0;
}

void Menu_CaptureKey(int slot)
{
    const char *on;

    if (g_capture != 1)
        return;
    on = g_host.commandOn != NULL ? g_host.commandOn(slot) : "";
    g_captureSlot = slot;
    g_capture = 2;                  /* 0x444390: "Key already in use. ..." */
    if (on[0] == '\0' || strcmp(on, k_remap[g_sel].cmd) == 0)
        Menu_CaptureAnswer(1);
}

int Menu_Typing(void) { return g_typing; }
const char *Menu_EntryText(void) { return g_typing ? g_entry : ""; }

void Menu_TypeChar(int c)
{
    size_t n = strlen(g_entry);

    if (!g_typing)
        return;
    if (c == 8 || c == 127) {
        if (n > 0u)
            g_entry[n - 1u] = '\0';
    } else if (g_entryDigits && (c < '0' || c > '9') && c != '.') {
        return;
    } else if (c == '%' && n == 1u && g_entry[0] == '%') {
        return;                     /* a word that begins with two of them is a variable to the console */
    } else if (c >= ' ' && c < 127 && c != '"' && c != ';' && n < g_entryMost) {
        g_entry[n] = (char)c;       /* '"' and ';' would end the console command */
        g_entry[n + 1u] = '\0';
    }
}

/* Whatever its source, a title goes into a console command: only what may be typed. */
static void entry_set(const char *s)
{
    g_entry[0] = '\0';
    for (; *s != '\0'; s++)
        Menu_TypeChar((unsigned char)*s);
}

static void entry_begin(const char *s, size_t most, int digits)
{
    g_typing = 1;
    g_entryMost = most;
    g_entryDigits = digits;
    entry_set(s);
}

/* A variable's words: 1 = they are in g_entry, new; 0 = they are being written, or stay as they were. */
static int entry_done(const char *cvar, const char *hint, size_t most, int digits)
{
    char text[ENTRY_MAX + 1];
    int  k;

    if (g_typing) {
        g_typing = 0;
        return 1;
    }
    text_of(cvar, text, sizeof text);
    k = g_host.keyboard != NULL ? g_host.keyboard(hint, text, most + 1u, digits) : -1;
    if (k == 0)
        return 0;
    entry_begin(text, most, digits);
    if (k < 0)
        return 0;
    g_typing = 0;
    return 1;
}

int Menu_Selected(void) { return g_sel; }
int Menu_OnVideoScreen(void) { return g_screen == MENU_VIDEO && !chip_only(); }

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
    if ((v[index].type != 2 && v[index].type != 4 && v[index].type != 6) || !(v[index].lo < v[index].hi))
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
    if ((v[index].type != 2 && v[index].type != 4 && v[index].type != 6) || !(v[index].lo < v[index].hi))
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

    if (g_screen == MENU_HOST && index == HOST_MAP) {
        const char *title, *name = map_of((int)vals[index], &title);

        snprintf(out, (size_t)outsz, "%s", name == NULL ? "None" : title != NULL ? title : name);
        return 1;
    }
    if (v[index].type == 6) {
        if (vals[index] > 0.0f)
            snprintf(out, (size_t)outsz, "%d", (int)vals[index]);
        else
            snprintf(out, (size_t)outsz, "None");
        return 1;
    }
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

    g_foundGone = 0;
    set_pending(NULL, 0);
    if (g_screen == MENU_CREDITS) {
        g_creditTop += delta;
        if (g_creditTop > g_creditCount - CREDIT_ROWS) g_creditTop = g_creditCount - CREDIT_ROWS;
        if (g_creditTop < 0) g_creditTop = 0;
    }
    if (n <= 0 || g_typing || g_capture)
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
    else if (it->type == 4 && it->cmd[0] != '\0' && it->hi == 1.0f)      /* PORT DECISION: one of two, so a switch */
        Menu_Adjust(Menu_ItemValue(g_sel) > 0.0f ? -1 : 1);
}

/* Retail reads the variables themselves; the lane's copies follow them here. */
static void values_sync(void)
{
    int              n = 0, vn = 0, i;
    const menu_item *v = items(&n);
    float           *vals = screen_values(&vn);

    for (i = 0; g_host.value != NULL && vals != NULL && i < n && i < vn; i++)
        if ((v[i].type == 2 || v[i].type == 4 || v[i].type == 6) && v[i].cmd[0] != '\0')
            (void)Menu_SetItemValue(i, g_host.value(v[i].cmd, vals[i]));
    if (g_screen == MENU_HOST)
        hosting_fill();
}

void Menu_Refresh(void) { values_sync(); }

static void activate(void);

void Menu_Activate(void)
{
    menu_screen was = g_screen;

    activate();
    if (g_screen != was)
        values_sync();
}

static void activate(void)
{
    int n = Menu_ItemCount();
    const menu_item *v = items(&n);

    if (g_capture || (n > 0 && Menu_ItemGreyed(g_sel) && g_screen != MENU_MAIN)) {
        set_pending(NULL, 0);
        return;
    }
    /* An activation records a command only for a command or toggle item;
     * navigation, parked and value items leave the pending command empty. */
    set_pending(NULL, 0);
    switch (g_screen) {
    case MENU_MAIN:
        if (Menu_ItemGreyed(g_sel))
            break;
        if (g_sel == MAIN_SINGLE)       open_screen(MENU_SKILL);
        else if (g_sel == MAIN_MULTI)   open_screen(MENU_MULTI);
        else if (g_sel == MAIN_SAVE)    open_screen(MENU_SAVE);
        else if (g_sel == MAIN_LOAD)    open_screen(MENU_LOAD);
        else if (g_sel == MAIN_OPTIONS) open_screen(MENU_OPTIONS);
        else if (g_sel == MAIN_CREDITS) open_screen(MENU_CREDITS);
        else {
            /* Retail Quit item command string is "QUIT" (menu-ui.md §4.2). */
            set_pending("QUIT", 0);
            g_action = MENU_ACT_QUIT;
            g_screen = MENU_CLOSED;
        }
        break;
    case MENU_SAVE:
        if (Menu_ItemGreyed(g_sel))
            break;
        if (!g_typing) {                /* a used slot offers its old text for editing */
            char text[ENTRY_MAX + 1];
            int  k = -1;

            entry_begin(g_slotUsed[g_sel] ? g_slotText[g_sel] : "", ENTRY_MAX, 0);
            if (g_host.keyboard != NULL) {      /* a machine's own keyboard does not take an empty line: the title is there already */
                if (g_entry[0] == '\0' && g_host.levelTitle != NULL)
                    entry_set(g_host.levelTitle());
                snprintf(text, sizeof text, "%s", g_entry);
                k = g_host.keyboard("Name of the saved game", text, sizeof text, 0);
                entry_set(k > 0 ? text : g_slotUsed[g_sel] ? g_slotText[g_sel] : "");
            }
            if (k == 0)                 /* given up */
                g_typing = 0;
            if (k <= 0)
                break;
        }
        {                               /* 0x443550: no text means the level's title */
            char buf[64];
            if (g_entry[0] == '\0' && g_host.levelTitle != NULL)
                entry_set(g_host.levelTitle());
            snprintf(buf, sizeof buf, "SAVEGAME %d \"%s\"", g_sel + 1, g_entry);
            set_pending(buf, 0);
            Menu_Close();
        }
        break;
    case MENU_REMAP:
        if (g_sel > 0)
            g_capture = 1;
        else if (g_host.rebindDefaults != NULL)
            g_host.rebindDefaults();
        break;
    case MENU_LOAD:
        if (Menu_ItemGreyed(g_sel))
            break;
        set_pending(g_slotCmd[g_sel], 0);
        Menu_Close();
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
        if (g_sel == n - 1) { g_screen = MENU_MAIN; g_sel = MAIN_MULTI; }
        else if (playing()) {
            open_screen(MENU_MAIN);
            set_pending(k_multi_in[0].cmd, 0);
        }
        else if (g_sel == 0) open_screen(MENU_HOST);
        else if (g_sel == 1) open_screen(MENU_JOIN);
        else if (entry_done("name", "Player Name", 15u, 0) && g_entry[0] != '\0') {
            char buf[64];

            snprintf(buf, sizeof buf, "name \"%s\"", g_entry);
            set_pending(buf, 0);
        }
        break;
    case MENU_HOST:
        if (g_sel == HOST_BACK) { g_screen = MENU_MULTI; g_sel = 0; }
        else if (g_sel == HOST_START) {
            const char *title, *name = map_of((int)v_hosting[HOST_MAP], &title);
            const int   ends = v_hosting[HOST_GAME] != 2.0f;
            char        buf[80];

            if (name == NULL)
                break;
            snprintf(buf, sizeof buf, "host_map %.15s;host %.15s %d %d %d %d", name, name, (int)v_hosting[HOST_GAME],
                     ends ? (int)v_hosting[HOST_SCORE] : 0, ends ? (int)v_hosting[HOST_MINUTES] : 0, (int)v_hosting[HOST_BOTS]);
            set_pending(buf, 0);
            Menu_Close();
        }
        else if (v_hosting[g_sel] < g_hosting[g_sel].hi) Menu_Adjust(1);
        else if (g_hosting[g_sel].lo < g_hosting[g_sel].hi) {       /* round again */
            v_hosting[g_sel] = g_hosting[g_sel].lo + g_hosting[g_sel].step;
            Menu_Adjust(-1);
        }
        break;
    case MENU_JOIN:
        if (g_foundGone) break;
        if (g_sel == n - 1) { g_screen = MENU_MULTI; g_sel = 1; }
        else if (g_sel < g_founds) {
            char buf[48];

            snprintf(buf, sizeof buf, "connect %s", g_foundWhere[g_sel]);
            if (g_foundWhere[g_sel][0] != '\0')
                set_pending(buf, 0);
        }
        else if (entry_done("net_address", "Address of the host, as 192.168.0.10", 15u, 1) && g_entry[0] != '\0') {
            char buf[48];

            snprintf(buf, sizeof buf, "connect %s", g_entry);
            set_pending(buf, 0);
        }
        break;
    case MENU_TOLD:
        if (g_toldWaits)
            set_pending("disconnect", 0);
        open_screen(g_toldBack);
        break;
    case MENU_OPTIONS:
        if (g_sel == 0) { g_screen = MENU_CONTROLS; g_sel = 0; }
        else if (g_sel == 1) { g_screen = MENU_AUDIO; g_sel = 0; }
        else if (g_sel == 2) { g_screen = MENU_VIDEO; g_sel = 0; }
        else if (g_sel < n - 1) { if (v != NULL) activate_value_item(&v[g_sel]); }
        else { g_screen = MENU_MAIN; g_sel = MAIN_OPTIONS; }
        break;
    case MENU_CONTROLS:
        if (g_sel == n - 1) { g_screen = MENU_OPTIONS; g_sel = 0; }   /* Back */
        else if (g_sel == 0) { g_screen = MENU_REMAP; g_remapTop = 0; g_capture = 0; }
        else if (v != NULL) activate_value_item(&v[g_sel]);
        break;
    case MENU_AUDIO:
        if (g_sel == n - 1) { g_screen = MENU_OPTIONS; g_sel = 1; }   /* Back */
        else if (v != NULL) activate_value_item(&v[g_sel]);
        break;
    case MENU_VIDEO:
        if (g_sel == n - 1) { g_screen = MENU_OPTIONS; g_sel = 2; }   /* Back */
        else if (g_sel == 0 && !chip_only()) g_screen = MENU_MODES;
        else if (v != NULL) activate_value_item(&v[g_sel]);
        break;
    case MENU_MODES:
        if (g_sel == n - 1) { g_screen = MENU_VIDEO; g_sel = 0; }     /* Back */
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
    if (g_sel < 0 || g_sel >= n || Menu_ItemGreyed(g_sel))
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
    if ((v[i].type == 4 || v[i].type == 6) && v[i].lo < v[i].hi) {
        int idx = (int)vals[i];
        int lo = (int)v[i].lo, hi = (int)v[i].hi, by = (int)v[i].step;
        /* Retail clamps the index at both ends and does not wrap
         * (MNU_Responder :55494, :55600; the sound gate at :55514/:55620
         * confirms it). The sink is the item callback, not a cvar, so no
         * command is recorded. */
        if (dir < 0) {
            if (idx <= lo)
                return;
            idx = idx - by > lo ? idx - by : lo;
        } else {
            if (idx >= hi)
                return;
            idx = idx + by < hi ? idx + by : hi;
        }
        vals[i] = (float)idx;
        if (v[i].cmd[0] != '\0') {        /* the port's own: a variable */
            char buf[64];

            snprintf(buf, sizeof(buf), "%s %d", v[i].cmd, idx);
            set_pending(buf, 4);
        }
        if (g_screen == MENU_HOST && (i == HOST_GAME || i == HOST_MAP)) {
            const char *title, *name;
            char        buf[64];

            if (i == HOST_GAME)
                hosting_fill();         /* not every level has every game */
            if ((name = map_of((int)v_hosting[HOST_MAP], &title)) != NULL) {
                snprintf(buf, sizeof buf, "host_game %d;host_map %.15s", (int)v_hosting[HOST_GAME], name);
                set_pending(buf, 4);
            }
        }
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
    if (g_typing || g_capture) {
        g_typing = g_capture = 0;
        return;
    }
    switch (g_screen) {
    case MENU_SKILL:    g_screen = MENU_MAIN;    g_sel = MAIN_SINGLE; break;
    case MENU_MULTI:    g_screen = MENU_MAIN;    g_sel = MAIN_MULTI; break;
    case MENU_SAVE:     g_screen = MENU_MAIN;    g_sel = MAIN_SAVE; break;
    case MENU_LOAD:     g_screen = MENU_MAIN;    g_sel = MAIN_LOAD; break;
    case MENU_CREDITS:  g_screen = MENU_MAIN;    g_sel = MAIN_CREDITS; break;
    case MENU_OPTIONS:  g_screen = MENU_MAIN;    g_sel = MAIN_OPTIONS; break;
    case MENU_CONTROLS: g_screen = MENU_OPTIONS; g_sel = 0; break;
    case MENU_REMAP:    g_screen = MENU_CONTROLS; g_sel = 0; break;
    case MENU_AUDIO:    g_screen = MENU_OPTIONS; g_sel = 1; break;
    case MENU_VIDEO:    g_screen = MENU_OPTIONS; g_sel = 2; break;
    case MENU_MODES:    g_screen = MENU_VIDEO;   g_sel = 0; break;
    case MENU_HOST:     g_screen = MENU_MULTI;   g_sel = 0; break;
    case MENU_JOIN:     g_screen = MENU_MULTI;   g_sel = 1; break;
    case MENU_TOLD:     Menu_Activate(); break;
    default:            g_screen = MENU_CLOSED;  break;
    }
}

MenuAction Menu_TakeAction(void)
{
    MenuAction a = g_action;
    g_action = MENU_ACT_NONE;
    return a;
}

/* What the slot row or value item shows after its name. */
static void row_text(int i, char *line, size_t cap)
{
    char val[32];

    if (g_typing && i == g_sel) {
        snprintf(line, cap, "%s%s%s_", g_screen == MENU_SAVE ? "" : Menu_ItemName(i), g_screen == MENU_SAVE ? "" : " ", g_entry);
        return;
    }
    snprintf(line, cap, "%s", Menu_ItemName(i));
    if (Menu_ItemType(i) == 3 && g_screen != MENU_SAVE) {
        int n = 0;

        text_of(items(&n)[i].cmd, val, sizeof val);
        strncat(line, " ", cap - strlen(line) - 1u);
        strncat(line, val, cap - strlen(line) - 1u);
        return;
    }
    if (Menu_ItemType(i) == 1 && g_host.value != NULL) {
        int n = 0;                      /* MENU.TXT 1 and 2 */
        strncat(line, g_host.value(items(&n)[i].cmd, 0.0f) != 0.0f ? ": ON" : ": OFF",
                cap - strlen(line) - 1u);
        return;
    }
    if (Menu_ItemType(i) == 5 && g_host.keysOf != NULL) {
        int  n = 0;
        char keys[40] = "";

        g_host.keysOf(items(&n)[i].cmd, keys, sizeof keys);
        strncat(line, ": ", cap - strlen(line) - 1u);
        strncat(line, keys, cap - strlen(line) - 1u);
        return;
    }
    if (Menu_ItemType(i) == 2) {        /* the menu font has no decimal point */
        snprintf(val, sizeof val, " %d", (int)(Menu_ItemValue(i) * 100.0f + 0.5f));
        strncat(line, val, cap - strlen(line) - 1u);
        return;
    }
    /* Retail shows a type-4 choice as text inside the label and a type-2 slider as a
     * bar; the port prints both as text (menu.h). */
    if (Menu_ItemValueText(i, val, sizeof val) && val[0] != '\0') {
        strncat(line, " ", cap - strlen(line) - 1u);
        strncat(line, val, cap - strlen(line) - 1u);
    }
}

static int small_centred(uint8_t *fb, int w, int h, int x, int y, const char *s)
{
    return Text_Draw(fb, w, h, x - Text_Measure(s, &g_font) / 2, y, s, &g_font, -1);
}

/* 0x442cb0: names from the left edge, 15 apart, the keys at 185 in the small font. */
static int draw_remap(uint8_t *fb, int w, int h, int sy)
{
    int i, drawn = 0;

    if (g_sel < g_remapTop)                  g_remapTop = g_sel;
    if (g_sel >= g_remapTop + REMAP_VISIBLE) g_remapTop = g_sel - REMAP_VISIBLE + 1;
    for (i = g_remapTop; i < NELEMS(k_remap) && i < g_remapTop + REMAP_VISIBLE; i++) {
        const char     *s = k_remap[i].name;
        const TextFont *f = &g_art[Menu_ItemGreyed(i) ? ART_GREY : ART_FONT];
        float           scale = i == g_sel ? 1.0f : 0.75f;
        int             y = (54 + 15 * (i - g_remapTop)) * sy;
        char            keys[40] = "";

        drawn += big_text(fb, w, h, 5 + big_width(s, f, scale) / 2, y, s, f, scale);
        if (g_host.keysOf != NULL && k_remap[i].cmd[0] != '\0')
            g_host.keysOf(k_remap[i].cmd, keys, sizeof keys);
        if (i == g_sel && g_capture)
            snprintf(keys, sizeof keys, "press a key");
        drawn += Text_Draw(fb, w, h, 185 * w / 320, y + 5 * sy, keys, &g_font, -1);
    }
    if (g_capture == 2)                     /* 0x51442c */
        drawn += small_centred(fb, w, h, w / 2, 190 * sy, "Key already in use. Proceed? (y/n)");
    else if (g_capture == 1)
        drawn += small_centred(fb, w, h, w / 2, 190 * sy, "Escape leaves it as it is");
    return drawn;
}

static int row_step(int n, int h, int sy)
{
    const int step = n > 0 ? (h - 59 * sy) / n : 0;

    return step > 20 * sy ? 20 * sy : step;
}

int Menu_OnMain(void) { return g_screen == MENU_MAIN; }

int Menu_ItemAt(int h, int y)
{
    const int sy = h / 200 > 0 ? h / 200 : 1, n = Menu_ItemCount();
    const int remap = g_screen == MENU_REMAP, step = remap ? 15 * sy : row_step(n, h, sy);
    const int row = y < 54 * sy || y >= 190 * sy || step <= 0 ? -1 : (y - 54 * sy) / step;

    if (g_screen == MENU_TOLD)          /* there is only one */
        return y < 54 * sy ? -1 : 0;

    if (row < 0 || g_screen == MENU_CREDITS || (remap && row >= REMAP_VISIBLE) || row + (remap ? g_remapTop : 0) >= n)
        return -1;
    return row + (remap ? g_remapTop : 0);
}

void Menu_Select(int index)
{
    if (index >= 0 && index < Menu_ItemCount() && !g_typing && !g_capture) {
        g_sel = index;
        g_foundGone = 0;
    }
}

/* PORT: a level's whole name can be broader than the screen. */
static float fitting(const char *line, int w, float scale)
{
    const int most = w - 12, wide = big_width(line, &g_art[ART_FONT], scale);

    return wide > most ? scale * (float)most / (float)wide : scale;
}

/* The retail look, 0x4423a0 (320x200 space, centred): the logo or the title with its
 * underline, then the items in menufont, a grey one in menugray, and all but the selected
 * one at three quarters. PORT: no drop shadow, no spinning marker beside the selection. */
static int draw_art(uint8_t *fb, int w, int h)
{
    int n = Menu_ItemCount(), i, y, step, drawn = 0, cx = w / 2, sy = h / 200 > 0 ? h / 200 : 1;

    if (g_screen == MENU_MAIN)
        drawn += glyph_blit(fb, w, h, &g_art[ART_LOGO].glyphs[0], cx, 31 * sy, 1.0f);
    else {
        drawn += big_text(fb, w, h, cx, 5 * sy, Menu_Title(), &g_art[ART_FONT], 1.0f);
        drawn += glyph_blit(fb, w, h, &g_art[ART_LINE].glyphs[0],
                            cx - g_art[ART_LINE].glyphs[0].width / 2 +
                            g_art[ART_LINE].glyphs[0].originX,
                            26 * sy + g_art[ART_LINE].glyphs[0].originY, 1.0f);
    }
    if (g_screen == MENU_CREDITS) {
        for (i = 0; i < CREDIT_ROWS && g_creditTop + i < g_creditCount; i++) {
            const char *s = g_creditLine[g_creditTop + i];
            drawn += Text_Draw(fb, w, h, cx - Text_Measure(s, &g_font) / 2,
                               (54 + i * 10) * sy, s, &g_font, -1);
        }
        return drawn;
    }
    drawn += small_centred(fb, w, h, cx, 190 * sy, Menu_ItemNote(g_sel));     /* mostly why it is grey */
    if (g_screen == MENU_REMAP)
        return drawn + draw_remap(fb, w, h, sy);
    if (g_screen == MENU_TOLD) {
        const char *s = g_told;

        for (y = 66 * sy; *s != '\0'; y += 20 * sy) {
            char         line[64];
            const size_t len = strcspn(s, "\n");

            snprintf(line, sizeof line, "%.*s", (int)(len < sizeof line ? len : sizeof line - 1u), s);
            drawn += big_text(fb, w, h, cx, y, line, &g_art[ART_FONT], fitting(line, w, 0.75f));
            s += len + (s[len] == '\n');
        }
        return drawn + big_text(fb, w, h, cx, 140 * sy, Menu_ItemName(0), &g_art[ART_FONT], 1.0f);
    }
    step = row_step(n, h, sy);
    for (i = 0, y = 54 * sy; i < n; i++, y += step) {
        char line[96];

        row_text(i, line, sizeof line);
        drawn += big_text(fb, w, h, cx, y, line, &g_art[Menu_ItemGreyed(i) ? ART_GREY : ART_FONT],
                          fitting(line, w, i == g_sel ? 1.0f : 0.75f));
    }
    return drawn;
}

int Menu_Draw(uint8_t *fb, int w, int h, const TextFont *font, int ink)
{
    const TextFont *f = font != NULL ? font : Menu_Font();
    int             n = Menu_ItemCount();
    int             i, y, drawn = 0;

    if (fb == NULL || w <= 0 || h <= 0)
        return 0;
    memset(fb, 0, (size_t)w * (size_t)h);
    if (g_artOk && g_font_ok && f == &g_font)
        return draw_art(fb, w, h);
    if (f == NULL || f->count == 0)
        return 0;

    drawn += Text_Draw(fb, w, h, 16, 12, Menu_Title(), f, ink);
    y = 12 + f->lineHeight + 8;
    if (g_screen == MENU_TOLD) {
        drawn += Text_Draw(fb, w, h, 16, y, g_told, f, ink);
        y += 4 * f->lineHeight;
    }
    for (i = 0; i < n; i++) {
        char line[96] = "", row[92];

        row_text(i, row, sizeof row);
        strncat(line, (i == g_sel) ? "> " : "  ", sizeof(line) - 1);
        strncat(line, row, sizeof(line) - strlen(line) - 1);
        drawn += Text_Draw(fb, w, h, 16, y, line, f, ink);
        y += f->lineHeight + 4;
    }
    drawn += Text_Draw(fb, w, h, 16, h - f->lineHeight - 8,
                       Menu_ItemNote(g_sel)[0] != '\0' ? Menu_ItemNote(g_sel) : "Up/Down  Enter  Esc", f, ink);
    return drawn;
}
