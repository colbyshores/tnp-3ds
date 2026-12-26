/*
 * hud_lower.c - see hud_lower.h.
 *
 * Provenance: original.
 */
#include "hud_lower.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "hud_icons.h"
#include "hud_pdd.h"
#include "hud_scores.h"
#include "hud_statbar.h"
#include "render/sprite/sprite.h"
#include "world/world_players.h"

/* VAMPIRE.PAL */
enum { INK_BACK = 1, INK_DARK = 232, INK_DIM = 234, INK_GREEN = 237, INK_LIT = 238, INK_STEEL = 14, INK_SHADE = 6, INK_LIGHT = 20 };

enum { S_LEFT, S_MID, S_GREEN, S_DULL, SHEETS };
static const char *const k_sheet[SHEETS] = {
    "statbar\\pddleft.sfd", "statbar\\pddmid.sfd", "fonts\\pdfntgrn.sfd", "fonts\\pdfntdul.sfd"
};
#define SHEET_KEY (SPRITE_SHEET_EXTRA + HUD_PDD_KEYS)
_Static_assert(SHEET_KEY + SHEETS <= SPRITE_SHEET_KEYS, "keys of sheets");
#define PITCH 6

/* Where to, between the gauges: the longest name has 31 letters. */
#define CHOICE_X     68
#define CHOICE_W     190
#define CHOICE_ROWS  5
#define CHOICE_PITCH 7

#define FIELDS_ACROSS 3
#define FIELDS_DOWN   4
#define FIELDS (FIELDS_ACROSS * FIELDS_DOWN)
#define FIELD_W 100
#define FIELD_H 40
#define FIELD_X 10
#define FIELD_Y (LOWER_TOP + 2)

static int sheet(const LowerInput *in, int s, int frame, Hud_Glyph *g)
{
    Hud_IconFrame f;

    memset(&f, 0, sizeof f);
    f.valid = 1;
    f.sheet = SHEET_KEY + s;
    f.sfdFrameIndex = frame;
    snprintf(f.sfd, sizeof f.sfd, "%s", k_sheet[s]);
    g->pixels = NULL;
    return in->provide != NULL && in->provide(in->user, &f, g) == 0 && g->pixels != NULL && g->width > 0 && g->height > 0;
}

/* A part of a picture into a rectangle, repeated where that is larger. `solid`: its holes are drawn as well, black. */
static void part(uint8_t *fb, const Hud_Glyph *g, int sx, int sy, int sw, int sh, int x, int y, int w, int h, int solid)
{
    int i, k;

    if (sx + sw > g->width || sy + sh > g->height)
        return;
    for (k = 0; k < h; k++)
        for (i = 0; i < w; i++) {
            const uint8_t v = g->pixels[(size_t) (sy + k % sh) * (size_t) g->width + (size_t) (sx + i % sw)];

            if ((v != 0u || solid) && x + i >= 0 && x + i < LOWER_W && y + k >= 0 && y + k < LOWER_H)
                fb[(y + k) * LOWER_W + x + i] = v != 0u ? v : INK_BACK;
        }
}

static void fill(uint8_t *fb, int x, int y, int w, int h, uint8_t ink)
{
    int k;

    for (k = y; k < y + h; k++)
        memset(fb + k * LOWER_W + x, ink, (size_t) w);
}

static void frame(uint8_t *fb, int x, int y, int w, int h, uint8_t ink)
{
    fill(fb, x, y, w, 1, ink);
    fill(fb, x, y + h - 1, w, 1, ink);
    fill(fb, x, y, 1, h, ink);
    fill(fb, x + w - 1, y, 1, h, ink);
}

/* The PDD's own letters; centred on x. */
static void text(uint8_t *fb, const LowerInput *in, int font, const char *s, int x, int y)
{
    x -= (int) strlen(s) * PITCH / 2;
    for (; *s != '\0'; s++, x += PITCH) {
        Hud_Glyph g;

        if (*s > ' ' && *s < 0x7e && sheet(in, font, *s - ' ', &g))
            part(fb, &g, 0, 0, g.width, g.height, x - g.originX, y - g.originY, g.width, g.height, 0);
    }
}

void Lower_DrawText(uint8_t *fb, const LowerInput *in, const char *s, int x, int y) { text(fb, in, S_GREEN, s, x, y); }

static int buttons(const LowerInput *in) { return in->game != 0 ? LOWER_PAGES : LOWER_SCORES; }

void Lower_DrawCase(uint8_t *fb, const LowerInput *in, LowerPage page)
{
    static const char *const name[LOWER_PAGES] = { "Map", "Weapons", "Items", "Data", "Scores" };
    const int each = LOWER_W / buttons(in);
    Hud_Glyph g;
    int       i;

    fill(fb, 0, LOWER_BOTTOM, LOWER_W, LOWER_H - LOWER_BOTTOM, INK_BACK);
    if (sheet(in, S_MID, 0, &g) && g.width >= 216 && g.height >= 140) {
        if (page != LOWER_DATA) {         /* that has its own */
            part(fb, &g, 0, 0, 9, 126, 0, LOWER_TOP, 9, LOWER_BOTTOM - LOWER_TOP, 0);
            part(fb, &g, 207, 0, 9, 126, LOWER_W - 9, LOWER_TOP, 9, LOWER_BOTTOM - LOWER_TOP, 0);
        }
        /* the pipe below: its two ends, and its middle in the middle */
        part(fb, &g, 0, 126, 80, 14, 0, LOWER_BOTTOM - 2, 80, 14, 0);
        part(fb, &g, 136, 126, 80, 14, LOWER_W - 80, LOWER_BOTTOM - 2, 80, 14, 0);
        part(fb, &g, 68, 126, 80, 14, 80, LOWER_BOTTOM - 2, 80, 14, 0);
        part(fb, &g, 68, 126, 80, 14, 160, LOWER_BOTTOM - 2, 80, 14, 0);
    }
    for (i = 0; i < buttons(in); i++) {   /* a slot of the PDD's left side: its ends, and one column again and again */
        const int x = i * each + 1, y = LOWER_BAR, w = each - 2, h = LOWER_H - LOWER_BAR;

        if (sheet(in, S_LEFT, 0, &g) && g.width >= 60 && g.height >= 70) {
            part(fb, &g, 2, 39, 14, h, x, y, 14, h, 1);
            part(fb, &g, 24, 39, 20, h, x + 14, y, w - 28, h, 1);
            part(fb, &g, 45, 39, 14, h, x + w - 14, y, 14, h, 1);
        } else {
            frame(fb, x, y, w, h, INK_STEEL);
        }
        fill(fb, x + 7, y + 8, w - 14, 15, i == (int) page ? INK_DARK : INK_BACK);
        text(fb, in, i == (int) page ? S_GREEN : S_DULL, name[i], x + w / 2, y + 12);
    }
}

void Lower_DrawGauges(uint8_t *fb, const LowerInput *in, int talking)
{
    fill(fb, 0, 0, LOWER_W, LOWER_TOP, INK_BACK);
    /* it thinks of a screen of 320 x 200 with the gauges in its upper corners */
    if (in->stat != NULL)
        (void) Hud_DrawStatbar(fb, LOWER_W, 200, in->stat, in->scripts, in->provide, in->user);
    fill(fb, 67, LOWER_TOP - 2, 193, 1, INK_STEEL);
    fill(fb, 67, LOWER_TOP - 1, 193, 1, INK_SHADE);
    if (!talking && in->place != NULL)
        text(fb, in, S_DULL, in->place, 163, 15);
}

void Lower_DrawChoice(uint8_t *fb, const LowerInput *in, const int *levels, int count, int chosen)
{
    const int head = count < CHOICE_ROWS, y = (LOWER_TOP - 2 - (count + head) * CHOICE_PITCH) / 2 + 1;
    int       i;
    char      line[32];

    snprintf(line, sizeof line, in->left > 0 ? "Leave for: (%d)" : "Leave for:", in->left);
    if (head)
        text(fb, in, S_DULL, line, CHOICE_X + CHOICE_W / 2, y);
    for (i = 0; i < count && i < CHOICE_ROWS; i++) {
        const int row = y + (i + head) * CHOICE_PITCH;

        if (i == chosen)                  /* lit as a button is */
            fill(fb, CHOICE_X, row - 1, CHOICE_W, CHOICE_PITCH, INK_DARK);
        text(fb, in, i == chosen ? S_GREEN : S_DULL, World_LevelTitle(levels[i]), CHOICE_X + CHOICE_W / 2, row);
    }
}

static int carried(const LowerInput *in, LowerPage page)
{ return in->stat == NULL ? 0 : page == LOWER_WEAPONS ? in->stat->weaponCount : in->stat->itemCount_used; }

/* The last field is the one for more when not all have room. */
static int each(const LowerInput *in, LowerPage page)
{ return carried(in, page) > FIELDS ? FIELDS - 1 : FIELDS; }

static int fields(const LowerInput *in, LowerPage page)
{
    const int rest = carried(in, page) - in->first, most = each(in, page);

    return in->first < 0 || rest < 0 ? 0 : rest < most ? rest : most;
}

int Lower_More(const LowerInput *in, LowerPage page)
{
    const int next = in->first + each(in, page);

    return next < carried(in, page) ? next : 0;
}

/* The screen's grid, as behind everything of the PDD. */
static void grid(uint8_t *fb)
{
    int x, y;

    for (y = LOWER_TOP; y < LOWER_BOTTOM - 1; y++)
        for (x = 6; x < LOWER_W - 6; x++)
            fb[y * LOWER_W + x] = (y - LOWER_TOP) % 8 == 7 || (x - 6) % 8 == 7 ? 128 : INK_BACK;
}

#define SCORE_W 220
#define SCORE_H 15
void Lower_DrawScores(uint8_t *fb, const LowerInput *in, const WorldPlayers *wp, int local)
{
    Hud_Score s[HUD_SCORES_MOST];
    const int x = (LOWER_W - SCORE_W) / 2, n = Hud_Scores_List(wp, in->game, local, s);
    int       i, y = LOWER_TOP + 8;

    grid(fb);
    text(fb, in, S_GREEN, Hud_Scores_Game(in->game), LOWER_W / 2, y);
    for (i = 0, y += 16; i < n && y + SCORE_H < LOWER_BOTTOM; i++, y += SCORE_H + 1) {
        const int font = s[i].here ? S_GREEN : S_DULL;
        char      points[24], name[16];

        fill(fb, x, y, SCORE_W, SCORE_H, s[i].here ? INK_DARK : INK_BACK);
        frame(fb, x, y, SCORE_W, SCORE_H, s[i].here ? INK_LIT : INK_DIM);
        if (s[i].hasMore)
            snprintf(points, sizeof points, "%d(%d)", s[i].points, s[i].more);
        else
            snprintf(points, sizeof points, "%d", s[i].points);
        snprintf(name, sizeof name, "%.15s", wp->p[s[i].player].name);
        text(fb, in, font, name, x + 8 + (int) strlen(name) * PITCH / 2, y + 4);
        text(fb, in, font, points, x + SCORE_W - 8 - (int) strlen(points) * PITCH / 2, y + 4);
    }
}

void Lower_DrawPage(uint8_t *fb, const LowerInput *in, LowerPage page)
{
    const NetStatState *s = in->stat;
    const int           guns = page == LOWER_WEAPONS, n = fields(in, page);
    int                 i, x, y;

    grid(fb);
    if (n == 0)
        text(fb, in, S_DULL, guns ? "No weapons" : "No items", LOWER_W / 2, (LOWER_TOP + LOWER_BOTTOM) / 2);
    for (i = 0; i < n; i++) {
        const int     k = in->first + i, bit = guns ? s->weaponList[k] : s->itemList[k];
        const int     many = guns ? s->weaponListAmmo[k] : s->itemListCount[k], lit = k == (guns ? s->currentWeaponIndex : s->currentItemIndex);
        Hud_IconFrame f;
        Hud_Glyph     g;
        char          count[12];

        x = FIELD_X + i % FIELDS_ACROSS * FIELD_W;
        y = FIELD_Y + i / FIELDS_ACROSS * FIELD_H;
        fill(fb, x + 2, y + 1, FIELD_W - 4, FIELD_H - 3, lit ? INK_DARK : INK_BACK);
        frame(fb, x + 1, y, FIELD_W - 2, FIELD_H - 2, lit ? INK_LIT : INK_DIM);
        g.pixels = NULL;
        if (Hud_ResolveIconFrame(in->scripts, guns ? HUD_ICON_SVC_WEAPON : HUD_ICON_SVC_ITEM, bit, &f) &&
            in->provide(in->user, &f, &g) == 0 && g.pixels != NULL)
            part(fb, &g, 0, 0, g.width, g.height, x + 42 - g.width / 2, y + 19 - g.height / 2, g.width, g.height, 0);
        snprintf(count, sizeof count, "%d", many);
        text(fb, in, lit ? S_GREEN : S_DULL, count, x + FIELD_W - 16, y + 26);
    }
    if (carried(in, page) > FIELDS) {
        x = FIELD_X + (FIELDS_ACROSS - 1) * FIELD_W;
        y = FIELD_Y + (FIELDS_DOWN - 1) * FIELD_H;
        fill(fb, x + 2, y + 1, FIELD_W - 4, FIELD_H - 3, INK_BACK);
        frame(fb, x + 1, y, FIELD_W - 2, FIELD_H - 2, INK_DIM);
        text(fb, in, S_GREEN, "More...", x + FIELD_W / 2, y + 16);
    }
    if (!guns && n > 0 && n <= FIELDS - FIELDS_ACROSS)
        text(fb, in, S_DULL, "Touch the lit one to use it", LOWER_W / 2, LOWER_BOTTOM - 10);
}

void Lower_DrawArrow(uint8_t *fb, int x, int y, float angle)
{
    const float dx = cosf(angle), dy = -sinf(angle);
    int         i, k;

    for (k = -8; k <= 8; k++)
        for (i = -8; i <= 8; i++) {
            const float along = (float) i * dx + (float) k * dy, across = fabsf((float) i * -dy + (float) k * dx);
            /* a head that narrows to the tip, with a notch behind */
            const int   in = along <= 7.0f && across <= (7.0f - along) * 0.5f && along >= -5.0f + (5.0f - across) * 0.6f;
            const int   rim = along <= 8.5f && across <= (8.8f - along) * 0.5f && along >= -6.5f + (5.0f - across) * 0.6f;
            const int   at = (y + k) * LOWER_W + x + i;

            if (x + i < 0 || x + i >= LOWER_W || y + k < LOWER_TOP || y + k >= LOWER_BOTTOM || !rim)
                continue;
            fb[at] = in ? INK_LIT : INK_BACK;
        }
}

#define KEY_W 77
#define KEY_X 6
#define KEY_H 20
#define ZOOM_W 26
#define ZOOM_X (LOWER_W - 12 - ZOOM_W)
#define ZOOM_Y (LOWER_BOTTOM - 26)
#define ZOOM_H 20
/* Left of the scores, which begin at 50. Lit as a button is that can be pressed: nobody looks for it otherwise. */
#define CHAT_X 10
#define CHAT_W 37
#define CHAT_H 26
#define CHAT_Y (LOWER_BOTTOM - 6 - CHAT_H)

void Lower_DrawKeys(uint8_t *fb, const LowerInput *in, const char *const name[LOWER_KEYS], int y)
{
    int i;

    for (i = 0; i < LOWER_KEYS; i++) {
        const int x = KEY_X + i * KEY_W;

        if (name[i] == NULL)
            continue;
        fill(fb, x + 1, y + 3, KEY_W - 2, KEY_H, INK_BACK);
        frame(fb, x + 1, y + 3, KEY_W - 2, KEY_H, INK_DIM);
        text(fb, in, S_GREEN, name[i], x + KEY_W / 2, y + 10);
    }
}

void Lower_DrawZoom(uint8_t *fb, int far)
{
    const int x = ZOOM_X + ZOOM_W / 2, y = ZOOM_Y + ZOOM_H / 2;

    fill(fb, ZOOM_X, ZOOM_Y, ZOOM_W, ZOOM_H, INK_BACK);
    frame(fb, ZOOM_X, ZOOM_Y, ZOOM_W, ZOOM_H, INK_DIM);
    fill(fb, x - 5, y - 1, 11, 2, INK_LIT);
    if (far)                              /* a plus: nearer again */
        fill(fb, x - 1, y - 6, 2, 11, INK_LIT);
}

void Lower_DrawChat(uint8_t *fb, const LowerInput *in)
{
    if (!in->chat)
        return;
    fill(fb, CHAT_X, CHAT_Y, CHAT_W, CHAT_H, INK_DARK);
    frame(fb, CHAT_X, CHAT_Y, CHAT_W, CHAT_H, INK_LIT);
    text(fb, in, S_GREEN, "Chat", CHAT_X + CHAT_W / 2 + 1, CHAT_Y + CHAT_H / 2 - 3);
}

int Lower_KeyAt(int x, int y, int row)
{
    const int i = x < KEY_X ? -1 : (x - KEY_X) / KEY_W;

    return y < row || y >= LOWER_BAR - 4 || i >= LOWER_KEYS ? -1 : i;
}

int Lower_ZoomAt(int x, int y)            /* a finger is broader than the sign */
{ return x >= ZOOM_X - 6 && x < ZOOM_X + ZOOM_W + 6 && y >= ZOOM_Y - 6 && y < LOWER_BAR - 4; }

int Lower_ChatAt(const LowerInput *in, int x, int y)
{ return in->chat && x >= 0 && x < CHAT_X + CHAT_W + 6 && y >= CHAT_Y - 6 && y < LOWER_BAR - 4; }

int Lower_ButtonAt(const LowerInput *in, int x, int y)
{
    return y >= LOWER_BAR - 4 && x >= 0 && x < LOWER_W ? x / (LOWER_W / buttons(in)) : -1;
}

int Lower_FieldAt(const LowerInput *in, LowerPage page, int x, int y)
{
    const int i = x < FIELD_X || y < FIELD_Y ? -1 : (y - FIELD_Y) / FIELD_H * FIELDS_ACROSS + (x - FIELD_X) / FIELD_W;

    if (i < 0 || i >= FIELDS || x >= FIELD_X + FIELDS_ACROSS * FIELD_W)
        return -1;
    if (i == FIELDS - 1 && carried(in, page) > FIELDS)
        return LOWER_MORE;
    return i < fields(in, page) ? in->first + i : -1;
}
