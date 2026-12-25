/* hud_statbar.c — see hud_statbar.h.
 * Provenance: spec-derived (GPL v2 posture), see hud_statbar.h. */
#include "hud_statbar.h"

#include "hud_icons.h"
#include "render/sprite/sprite.h"   /* SPRITE_SHEET_EXTRA */

#include <stddef.h>

#define BAR_INK       0x8c   /* health and armour gauges */
#define SELECTED_INK  0xe9   /* current row of a list    */

enum {
    ART_WEAPCUR, ART_WEAPLIST, ART_ITEMCUR, ART_ITEMLIST, ART_PIECES,
    FONT_HEALTH, FONT_AMMO, FONT_LIST, FONT_ITEM,
    ART_ARMOUR                          /* four sheets, in stat order */
};
static const char *const g_art[] = {
    "statbar\\weapcur.sfd", "statbar\\weaplist.sfd", "statbar\\itemcur.sfd",
    "statbar\\itemlist.sfd", "statbar\\pieces.sfd",
    "fonts\\hlthfnt.sfd", "fonts\\wepnfnt.sfd", "fonts\\wepnfnt2.sfd", "fonts\\itemfnt.sfd",
    "statbar\\iconimpc.sfd", "statbar\\iconexp.sfd",
    "statbar\\iconheat.sfd", "statbar\\iconenrg.sfd"
};

typedef struct {
    uint8_t                  *fb;
    int                       w, h;
    const struct PcodeObject *scripts;
    Hud_IconGlyphProvider     provide;
    void                     *user;
} Bar;

static int   g_itemlist;          /* DAT_005256d4 */
static int   g_weapTop;           /* DAT_005258d4 */
static int   g_itemTop;           /* DAT_005258d8 */
static int   g_lamp;
static float g_lampTime;

int  Hud_ItemlistVisible(void) { return g_itemlist; }
void Hud_ToggleItemlist(void)  { g_itemlist = !g_itemlist; }

void Hud_SetMessageLamp(int on, float levelTime)
{
    g_lamp = on != 0;
    g_lampTime = levelTime;
}

int Hud_MessageLamp(void) { return g_lamp && g_lampTime - (float)(int)g_lampTime > 0.5f; }

/* ---- virtual-space primitives ---- */

/* 0x434a10: the frame, stretched from 320x200 to the surface, index 0 clear. */
static void blit(const Bar *b, const Hud_Glyph *g, int vx, int vy)
{
    const float sx = (float)b->w / (float)HUD_VIRT_W, sy = (float)b->h / (float)HUD_VIRT_H;
    int x0 = (int)((float)(vx - g->originX) * sx), y0 = (int)((float)(vy - g->originY) * sy);
    int dw = (int)((float)g->width * sx), dh = (int)((float)g->height * sy);
    int x, y;

    for (y = 0; y < dh; y++) {
        const uint8_t *row = g->pixels + (size_t)((long)y * g->height / dh) * (size_t)g->width;
        if (y0 + y < 0 || y0 + y >= b->h)
            continue;
        if (dw == g->width) {                       /* 320 columns: one for one */
            uint8_t  *to = b->fb + (size_t)(y0 + y) * (size_t)b->w;
            const int end = b->w - x0 < dw ? b->w - x0 : dw;

            for (x = x0 < 0 ? -x0 : 0; x < end; x++)
                if (row[x] != 0)
                    to[x0 + x] = row[x];
            continue;
        }
        for (x = 0; x < dw; x++) {
            uint8_t v = row[(long)x * g->width / dw];
            if (v != 0 && x0 + x >= 0 && x0 + x < b->w)
                b->fb[(size_t)(y0 + y) * (size_t)b->w + (size_t)(x0 + x)] = v;
        }
    }
}

/* 0x437f70: a solid rectangle, right and bottom edges exclusive. */
static void fill(const Bar *b, int vx, int vy, int vw, int vh, uint8_t ink)
{
    int x0 = vx * b->w / HUD_VIRT_W, x1 = (vx + vw) * b->w / HUD_VIRT_W;
    int y0 = vy * b->h / HUD_VIRT_H, y1 = (vy + vh) * b->h / HUD_VIRT_H;
    int x, y;

    for (y = y0 < 0 ? 0 : y0; y < y1 && y < b->h; y++)
        for (x = x0 < 0 ? 0 : x0; x < x1 && x < b->w; x++)
            b->fb[(size_t)y * (size_t)b->w + (size_t)x] = ink;
}

static int art_frame(const Bar *b, int which, int frame, Hud_Glyph *out)
{
    const char   *path = g_art[which];
    Hud_IconFrame f;
    size_t i;

    f.valid = 1;
    f.state = 0;
    f.sfdFrameIndex = frame;
    f.sheet = SPRITE_SHEET_EXTRA + which;
    for (i = 0; path[i] != '\0' && i + 1 < sizeof f.sfd; i++)
        f.sfd[i] = path[i];
    f.sfd[i] = '\0';
    out->pixels = NULL;
    return b->provide(b->user, &f, out) == 0 && out->pixels != NULL &&
           out->width > 0 && out->height > 0;
}

static void art(const Bar *b, int which, int frame, int vx, int vy)
{
    Hud_Glyph g;
    if (art_frame(b, which, frame, &g))
        blit(b, &g, vx, vy);
}

/* sprintf "%0<digits>d" through DR_DrawFont 0x438f10 with flags 0x12: digit sheets
 * start at '0', other characters only advance, and the advance is fixed. */
static void number(const Bar *b, int font, int value, int digits, int advance,
                   int vx, int vy)
{
    unsigned v = value < 0 ? 0u - (unsigned)value : (unsigned)value;
    unsigned rest = v;
    int      n = 1, i;

    while ((rest /= 10u) != 0u)
        n++;
    if (value < 0)
        n++;                        /* the sign takes one column and draws nothing */
    if (n < digits)
        n = digits;
    for (i = n - 1; i >= (value < 0 ? 1 : 0); i--, v /= 10u)
        art(b, font, (int)(v % 10u), vx + i * advance, vy);
}

static void icon(const Bar *b, const char *service, int key, int vx, int vy)
{
    Hud_IconFrame f;
    Hud_Glyph     g;

    g.pixels = NULL;
    if (Hud_ResolveIconFrame(b->scripts, service, key, &f) &&
        b->provide(b->user, &f, &g) == 0 && g.pixels != NULL)
        blit(b, &g, vx, vy);
}

/* 0x43e510 rounds to nearest here (retail lights 31 columns at 599 health). */
static int gauge(int value, float scale, int max)
{
    int n = value > 0 ? (int)((float)value * scale + 0.5f) : 0;
    return n > max ? max : n;
}

/* ---- the four overlays ---- */

static void draw_weapon(const Bar *b, const NetStatState *s)      /* 0x41ce50 */
{
    Hud_WeaponIcon cur = Hud_SelectCurrentWeaponIcon(s);

    art(b, ART_WEAPCUR, 0, HUD_ICON_WEAPON_X, HUD_ICON_WEAPON_Y);
    if (Hud_MessageLamp())
        art(b, ART_PIECES, 0, 61, 2);
    if (cur.valid) {
        icon(b, HUD_ICON_SVC_WEAPON, cur.bit, 30, 8);
        number(b, FONT_AMMO, cur.ammo, 3, 7, 35, 17);
    }
    fill(b, 6, 30, gauge(s->health, 51.0f / 999.0f, 51), 2, BAR_INK);
    number(b, FONT_HEALTH, s->health, 3, 7, 6, 22);
}

static void draw_item(const Bar *b, const NetStatState *s)        /* 0x41d290 */
{
    Hud_ItemIcon cur = Hud_SelectCurrentItemIcon(s);
    int i;

    art(b, ART_ITEMCUR, 0, HUD_ICON_ITEM_X, HUD_ICON_ITEM_Y);
    if (cur.valid) {
        icon(b, HUD_ICON_SVC_ITEM, cur.bit, HUD_ICON_ITEM_X + 43, 9);
        number(b, FONT_ITEM, cur.count, 2, 8, HUD_ICON_ITEM_X + 7, 4);
    }
    for (i = 0; i < 4; i++)
        fill(b, HUD_ICON_ITEM_X + 6 + 13 * i, 33, gauge(s->stats[i], 0.005f, 10), 1, BAR_INK);
    for (i = 0; i < 4; i++)
        if (s->stats[i] > 0)
            art(b, ART_ARMOUR + i, 0, HUD_ICON_ITEM_X + 5 + 13 * i, 22);
}

static void draw_weapon_list(const Bar *b, const NetStatState *s) /* 0x41d090 */
{
    Hud_WeaponIcon rows[HUD_WEAPON_VISIBLE];
    Hud_WeaponRow  at;
    int            i;

    art(b, ART_WEAPLIST, 0, HUD_WEAPLIST_X, HUD_WEAPLIST_Y);
    if (s->currentWeaponIndex < 0)
        return;
    Hud_WeaponListScrollPin(&g_weapTop, s->currentWeaponIndex);
    (void)Hud_VisibleWeaponWindow(s, g_weapTop, rows);
    for (i = 0; i < HUD_WEAPON_VISIBLE; i++) {
        if (!rows[i].valid || !Hud_WeaponListRowLayout(i, &at))
            continue;
        if (rows[i].listIndex == s->currentWeaponIndex)
            fill(b, HUD_WEAPLIST_X + at.hlX, HUD_WEAPLIST_Y + at.hlY, 60, 17, SELECTED_INK);
        icon(b, HUD_ICON_SVC_WEAPON, rows[i].bit, HUD_WEAPLIST_X + at.iconX,
             HUD_WEAPLIST_Y + at.iconY);
        number(b, FONT_LIST, rows[i].ammo, 3, 4, HUD_WEAPLIST_X + at.textX,
               HUD_WEAPLIST_Y + at.textY);
    }
}

static void draw_item_list(const Bar *b, const NetStatState *s)   /* 0x41d610 */
{
    const int x = HUD_ITEMLIST_X, y = HUD_ITEMLIST_Y;
    int       i;

    art(b, ART_ITEMLIST, 0, x, y);
    if (s->currentItemIndex < 0)
        return;
    Hud_WeaponListScrollPin(&g_itemTop, s->currentItemIndex);     /* same window rule */
    if (g_itemTop > 0)
        art(b, ART_PIECES, 1, x + 13, y);
    if (g_itemTop + 5 < s->itemCount_used - 1)
        art(b, ART_PIECES, 2, x + 13, y + 116);
    for (i = 0; i < 6; i++) {
        int k = g_itemTop + i;
        if (k < 0 || k >= s->itemCount_used)
            continue;
        if (k == s->currentItemIndex)
            fill(b, x + 28, y + 20 * i, 37, 19, SELECTED_INK);
        icon(b, HUD_ICON_SVC_ITEM, s->itemList[k], x + 43, y + 9 + 20 * i);
        number(b, FONT_ITEM, s->itemListCount[k], 2, 8, x + 9, y + 4 + 20 * i);
    }
}

int Hud_DrawStatbar(uint8_t *fb, int w, int h, const NetStatState *stat,
                    const struct PcodeObject *scripts,
                    Hud_IconGlyphProvider provide, void *user)
{
    Hud_Glyph probe;
    Bar       b;

    if (fb == NULL || w <= 0 || h <= 0 || stat == NULL || provide == NULL)
        return 0;
    b.fb = fb;
    b.w = w;
    b.h = h;
    b.scripts = scripts;
    b.provide = provide;
    b.user = user;
    if (!art_frame(&b, ART_WEAPCUR, 0, &probe) || !art_frame(&b, ART_ITEMCUR, 0, &probe))
        return 0;
    if (Hud_WeaplistVisible())
        draw_weapon_list(&b, stat);
    draw_weapon(&b, stat);
    if (g_itemlist)
        draw_item_list(&b, stat);
    draw_item(&b, stat);
    return 1;
}
