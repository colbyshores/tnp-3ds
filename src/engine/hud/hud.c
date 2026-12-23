/*
 * hud.c — Take No Prisoners (Vampire engine) HUD / status-bar compositor.
 *
 * Platform-free: includes <stdint.h>/<stddef.h> plus this lane's own hud_text.h
 * (the pinned text-layer composition). No PAL, no libc, no other engine module.
 * Writes into a caller-owned INDEX8 buffer and borrows any glyph blob the caller
 * supplies. See hud.h for the pinned-vs-open summary and hud/README.md for the
 * full evidence record.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only.
 */
#include "hud.h"

#include <stddef.h>
#include <stdint.h>

#include "hud_text.h"

/* ------------------------------------------------------------------ */
/* Built-in placeholder digit font (3x5) — PORT DECISION               */
/* ------------------------------------------------------------------ */

/*
 * Each digit is 3 wide x 5 tall, row-major, 1 = ink, 0 = transparent. This is a
 * legible placeholder, NOT the game's font (HLTHFNT.SFD is 6x7). The real glyphs
 * are installed with Hud_DigitFontFromSFD.
 */
#define D0 {1,1,1, 1,0,1, 1,0,1, 1,0,1, 1,1,1}
#define D1 {0,1,0, 1,1,0, 0,1,0, 0,1,0, 1,1,1}
#define D2 {1,1,1, 0,0,1, 1,1,1, 1,0,0, 1,1,1}
#define D3 {1,1,1, 0,0,1, 1,1,1, 0,0,1, 1,1,1}
#define D4 {1,0,1, 1,0,1, 1,1,1, 0,0,1, 0,0,1}
#define D5 {1,1,1, 1,0,0, 1,1,1, 0,0,1, 1,1,1}
#define D6 {1,1,1, 1,0,0, 1,1,1, 1,0,1, 1,1,1}
#define D7 {1,1,1, 0,0,1, 0,0,1, 0,0,1, 0,0,1}
#define D8 {1,1,1, 1,0,1, 1,1,1, 1,0,1, 1,1,1}
#define D9 {1,1,1, 1,0,1, 1,1,1, 0,0,1, 1,1,1}

static const uint8_t hud_builtin_px[10][15] = { D0, D1, D2, D3, D4, D5, D6, D7, D8, D9 };

const Hud_DigitFont HUD_BUILTIN_DIGITS = {
    {
        { 3, 5, hud_builtin_px[0], 0, 0 },
        { 3, 5, hud_builtin_px[1], 0, 0 },
        { 3, 5, hud_builtin_px[2], 0, 0 },
        { 3, 5, hud_builtin_px[3], 0, 0 },
        { 3, 5, hud_builtin_px[4], 0, 0 },
        { 3, 5, hud_builtin_px[5], 0, 0 },
        { 3, 5, hud_builtin_px[6], 0, 0 },
        { 3, 5, hud_builtin_px[7], 0, 0 },
        { 3, 5, hud_builtin_px[8], 0, 0 },
        { 3, 5, hud_builtin_px[9], 0, 0 }
    },
    4 /* advance: 3px glyph + 1px gap */
};

/* Active style (module state). Default = built-in font, placeholder inks. */
static Hud_Style g_style = {
    NULL,
    HUD_INK_HEALTH_PLACEHOLDER,
    HUD_INK_AMMO_PLACEHOLDER,
    HUD_INK_AMMO_PLACEHOLDER,
    HUD_PANEL_BORDER_PLACEHOLDER,
    HUD_PANEL_FILL_PLACEHOLDER
};

/* Installed icon drawer (see hud.h "Icon-drawer seam"). NULL until a consumer
 * installs one; the platform-free compositor never links the pcode/SEQ lane that
 * produces the frames, so the drawer is injected. */
static Hud_IconDrawer g_iconDrawer = NULL;

void Hud_InstallIconDrawer(Hud_IconDrawer drawer)
{
    g_iconDrawer = drawer;
}

Hud_IconDrawer Hud_GetIconDrawer(void)
{
    return g_iconDrawer;
}

static Hud_IconDrawer g_statbarDrawer = NULL;

void Hud_InstallStatbarDrawer(Hud_IconDrawer drawer)
{
    g_statbarDrawer = drawer;
}

/* ------------------------------------------------------------------ */
/* Weapon-list visibility + draw seam                                  */
/* ------------------------------------------------------------------ */

/* The `weaplist` overlay visibility flag (retail DAT_00525668). Retail defaults
 * it to 0 in SB_Init; the console `sb_toggle1` (FUN_0041d9b0) flips it. */
static int g_weaplistVisible = 0;

/* Installed weapon-list drawer (see hud.h "Weapon-list draw seam"). NULL until a
 * consumer installs one; the platform-free compositor cannot link the pcode/SEQ
 * lane that produces the rows, so the drawer is injected. */
static Hud_WeaplistDrawer g_weaplistDrawer = NULL;

int Hud_WeaplistVisible(void)
{
    return g_weaplistVisible ? 1 : 0;
}

void Hud_SetWeaplistVisible(int visible)
{
    g_weaplistVisible = visible ? 1 : 0;
}

void Hud_ToggleWeaplist(void)
{
    g_weaplistVisible = g_weaplistVisible ? 0 : 1;
}

void Hud_InstallWeaplistDrawer(Hud_WeaplistDrawer drawer)
{
    g_weaplistDrawer = drawer;
}

Hud_WeaplistDrawer Hud_GetWeaplistDrawer(void)
{
    return g_weaplistDrawer;
}

void Hud_SetStyle(const Hud_Style *style)
{
    if (style == NULL) {
        g_style.font        = NULL;
        g_style.inkHealth   = HUD_INK_HEALTH_PLACEHOLDER;
        g_style.inkAmmo     = HUD_INK_AMMO_PLACEHOLDER;
        g_style.inkArmor    = HUD_INK_AMMO_PLACEHOLDER;
        g_style.panelBorder = HUD_PANEL_BORDER_PLACEHOLDER;
        g_style.panelFill   = HUD_PANEL_FILL_PLACEHOLDER;
        return;
    }
    g_style = *style;
}

const Hud_Style *Hud_GetStyle(void)
{
    return &g_style;
}

/* ------------------------------------------------------------------ */
/* Glyph / digit blitting                                              */
/* ------------------------------------------------------------------ */

/*
 * Blit one glyph at (x,y). Index 0 is transparent (formats/sfd.md §1.4). If
 * ink >= 0 every opaque pixel is written with `ink`; if ink < 0 the glyph's own
 * pixel value is written (the real coloured `.sfd` fonts). Out-of-bounds pixels
 * are skipped, so a glyph may hang off any edge. Returns pixels written.
 */
static int hud_blit_glyph(uint8_t *fb, int w, int h,
                          const Hud_Glyph *g, int x, int y, int ink)
{
    int written = 0;
    int r, c;

    if (g == NULL || g->pixels == NULL) {
        return 0;
    }
    for (r = 0; r < g->height; r++) {
        int py = y + r;
        if (py < 0 || py >= h) {
            continue;
        }
        for (c = 0; c < g->width; c++) {
            int px = x + c;
            uint8_t v;
            if (px < 0 || px >= w) {
                continue;
            }
            v = g->pixels[r * g->width + c];
            if (v == 0) {
                continue;
            }
            fb[py * w + px] = (uint8_t)((ink >= 0) ? ink : (int)v);
            written++;
        }
    }
    return written;
}

int Hud_DrawDigits(uint8_t *fb, int w, int h, int x, int y,
                   int value, int minDigits,
                   const Hud_DigitFont *font, int ink)
{
    const Hud_DigitFont *f = (font != NULL) ? font : &HUD_BUILTIN_DIGITS;
    char  buf[16];
    int   n = 0;
    int   i, pad, written = 0, px = x, adv;

    if (fb == NULL || w <= 0 || h <= 0) {
        return 0;
    }
    if (value < 0) {
        value = 0;
    }
    if (minDigits < 1) {
        minDigits = 1;
    }

    /* Decimal digits, most-significant first (the "%03d" the statbar formats). */
    if (value == 0) {
        buf[n++] = '0';
    } else {
        char tmp[16];
        int  t = 0;
        while (value > 0 && t < (int)sizeof(tmp)) {
            tmp[t++] = (char)('0' + (value % 10));
            value /= 10;
        }
        while (t > 0) {
            buf[n++] = tmp[--t];
        }
    }

    adv = (f->advance > 0) ? f->advance : (f->digits[0].width > 0 ? f->digits[0].width : 1);

    /* Zero-pad on the left to minDigits (so 22 -> "022", 80 -> "080"). */
    pad = minDigits - n;
    for (i = 0; i < pad; i++) {
        written += hud_blit_glyph(fb, w, h, &f->digits[0], px, y, ink);
        px += adv;
    }
    for (i = 0; i < n; i++) {
        int d = buf[i] - '0';
        if (d < 0 || d > 9) {
            d = 0;
        }
        written += hud_blit_glyph(fb, w, h, &f->digits[d], px, y, ink);
        px += adv;
    }
    return written;
}

int Hud_DrawGlyph(uint8_t *fb, int w, int h, int x, int y,
                  const Hud_Glyph *glyph, int ink)
{
    if (fb == NULL || w <= 0 || h <= 0) {
        return 0;
    }
    /*
     * Apply the `.sfd` frame anchor: the retail blitter DR_Blit (FUN_00434510)
     * places the frame top-left at (drawX - originX, drawY - originY). The anchor
     * is a per-glyph field, so a glyph that carries no anchor (origin 0 — the
     * built-in font, the digit sheets) is placed exactly at (x,y) as before.
     */
    if (glyph == NULL) {
        return 0;
    }
    return hud_blit_glyph(fb, w, h, glyph, x - glyph->originX, y - glyph->originY, ink);
}

/*
 * Column pitch for the four stat shorts. PORT PLACEHOLDER (see hud.h): retail has
 * no native layout for these fields, so this is a legible fixed pitch, not a
 * recovered value.
 */
#define HUD_STAT_SHORT_PITCH 28

int Hud_DrawStatShorts(uint8_t *fb, int w, int h, int x, int y,
                       const Hud_State *st, const Hud_DigitFont *font, int ink)
{
    const Hud_DigitFont *f = (font != NULL) ? font : &HUD_BUILTIN_DIGITS;
    int written = 0;
    int i;

    if (fb == NULL || w <= 0 || h <= 0 || st == NULL) {
        return 0;
    }
    for (i = 0; i < 4; i++) {
        int v = st->stats[i];
        if (v < 0) {
            v = 0;
        }
        written += Hud_DrawDigits(fb, w, h, x + i * HUD_STAT_SHORT_PITCH, y,
                                  v, 1, f, ink);
    }
    return written;
}

/* ------------------------------------------------------------------ */
/* Placeholder panel                                                   */
/* ------------------------------------------------------------------ */

/*
 * A framed rectangle: 1px border in `border`, interior in `fill`. This stands in
 * for the real `statbar\pieces.sfd` / `pdd*.sfd` panel art, which is not loaded
 * here (PORT DECISION — see README "Open").
 */
static void hud_draw_panel(uint8_t *fb, int w, int h,
                           int x, int y, int ww, int hh,
                           uint8_t border, uint8_t fill)
{
    int r, c;
    for (r = 0; r < hh; r++) {
        int py = y + r;
        if (py < 0 || py >= h) {
            continue;
        }
        for (c = 0; c < ww; c++) {
            int px = x + c;
            int edge = (r == 0 || r == hh - 1 || c == 0 || c == ww - 1);
            if (px < 0 || px >= w) {
                continue;
            }
            fb[py * w + px] = (uint8_t)(edge ? border : fill);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Composition                                                         */
/* ------------------------------------------------------------------ */

/* Map a virtual coordinate to the framebuffer (identity at 320x200). */
static int hud_sx(int v, int w) { return (int)((long)v * w / HUD_VIRT_W); }
static int hud_sy(int v, int h) { return (int)((long)v * h / HUD_VIRT_H); }

/* The bar without its art: panels and digits at placeholder positions, for runs
 * with no pack or no live player. */
static void hud_draw_placeholder(uint8_t *fb, int w, int h, const Hud_State *st)
{
    const Hud_DigitFont *f;

    f = (g_style.font != NULL) ? g_style.font : &HUD_BUILTIN_DIGITS;

    /* Placeholder panels (PORT DECISION — real art is statbar\*.sfd). */
    hud_draw_panel(fb, w, h,
                   hud_sx(HUD_PANEL_LEFT_X, w),  hud_sy(HUD_PANEL_LEFT_Y, h),
                   hud_sx(HUD_PANEL_LEFT_W, w),  hud_sy(HUD_PANEL_LEFT_H, h),
                   g_style.panelBorder, g_style.panelFill);
    hud_draw_panel(fb, w, h,
                   hud_sx(HUD_PANEL_RIGHT_X, w), hud_sy(HUD_PANEL_RIGHT_Y, h),
                   hud_sx(HUD_PANEL_RIGHT_W, w), hud_sy(HUD_PANEL_RIGHT_H, h),
                   g_style.panelBorder, g_style.panelFill);

    /*
     * Weapon/item/armor icon frames at the pinned overlay origins. The drawer is
     * injected (hud.h "Icon-drawer seam"): it resolves each icon through the
     * pcode/SEQ lane and blits the `.sfd` frame, falling back to the disclosed
     * placeholder box where a frame cannot be produced. No-op until installed, so
     * the compositor's output is unchanged for callers that do not wire it.
     */
    if (g_iconDrawer != NULL) {
        (void)g_iconDrawer(fb, w, h, st);
    }

    /*
     * The six-row weapon list, drawn only when the `weaplist` overlay is visible
     * (retail DAT_00525668, flipped by the console `sb_toggle1`). The drawer is
     * injected (hud.h "Weapon-list draw seam"): it resolves each row through the
     * pcode/SEQ lane and blits at the pinned overlay origin (HUD_WEAPLIST_X/Y),
     * falling back to the disclosed placeholder box where a frame cannot be
     * produced. No-op while hidden or until a drawer is installed, so the
     * compositor's output is unchanged for callers that do not wire it.
     */
    if (g_weaplistVisible && g_weaplistDrawer != NULL) {
        (void)g_weaplistDrawer(fb, w, h, HUD_WEAPLIST_X, HUD_WEAPLIST_Y);
    }

    /* Numeric fields, "%03d" each (pinned format), positions PORT DECISION. */
    Hud_DrawDigits(fb, w, h, hud_sx(HUD_AMMO_X, w),   hud_sy(HUD_AMMO_Y, h),
                   st->ammo,   3, f, g_style.inkAmmo);
    Hud_DrawDigits(fb, w, h, hud_sx(HUD_HEALTH_X, w), hud_sy(HUD_HEALTH_Y, h),
                   st->health, 3, f, g_style.inkHealth);
    Hud_DrawDigits(fb, w, h, hud_sx(HUD_ARMOR_X, w),  hud_sy(HUD_ARMOR_Y, h),
                   st->armor,  3, f, g_style.inkArmor);
}

void Hud_Draw(uint8_t *fb, int w, int h, const Hud_State *st)
{
    if (fb == NULL || w <= 0 || h <= 0 || st == NULL) {
        return;
    }
    if (g_statbarDrawer == NULL || g_statbarDrawer(fb, w, h, st) == 0) {
        hud_draw_placeholder(fb, w, h, st);
    }

    /*
     * Text layers at the pinned overlay origins (centerprint always; chat or ALT
     * by PDD panel mode). Retail blits each overlay's graphic and then calls its
     * draw callback (OVL_DrawList 70245-70248), so text lands on top of its panel
     * — drawing the text after the placeholder panels matches that. This is a
     * no-op until a TextFont is installed (Hud_Text_SetFont), so the engine's
     * output is unchanged until the coordinator supplies the statbar font.
     */
    (void)Hud_DrawTextAtPinnedOrigins(fb, w, h);
}

/* ------------------------------------------------------------------ */
/* `.sfd` digit-sheet parser (formats/sfd.md §1/§5)                    */
/* ------------------------------------------------------------------ */

static int hud_le16(const uint8_t *p)
{
    return (int)(uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int hud_le32(const uint8_t *p)
{
    return (int)((uint32_t)p[0]        |
                 ((uint32_t)p[1] << 8)  |
                 ((uint32_t)p[2] << 16) |
                 ((uint32_t)p[3] << 24));
}

int Hud_DigitFontFromSFD(const void *blob, size_t size,
                         Hud_DigitFont *out, int firstChar)
{
    const uint8_t *b = (const uint8_t *)blob;
    int count, d, maxw = 0;

    if (b == NULL || out == NULL || size < 8) {
        return 0;
    }
    count = hud_le32(b);
    if (count < 1 || count > 4096) {
        return 0;
    }
    /* frameCount + the offset table must fit. */
    if ((size_t)(4 + 4 * count) > size) {
        return 0;
    }
    /* Need frames for '0'..'9' at index (c - firstChar). */
    if (count <= (0x39 - firstChar)) {   /* 0x39 == '9' */
        return 0;
    }

    for (d = 0; d < 10; d++) {
        int idx = (0x30 + d) - firstChar;   /* 0x30 == '0' */
        int off, gw, gh;
        if (idx < 0 || idx >= count) {
            return 0;
        }
        off = hud_le32(b + 4 + 4 * idx);
        if (off < 0 || (size_t)off + 8 > size) {
            return 0;
        }
        gw = hud_le16(b + off);
        gh = hud_le16(b + off + 2);
        if (gw < 0 || gh < 0) {
            return 0;
        }
        if ((size_t)off + 8 + (size_t)gw * (size_t)gh > size) {
            return 0;
        }
        out->digits[d].width  = gw;
        out->digits[d].height = gh;
        out->digits[d].pixels = b + off + 8;
        /*
         * The digit path (Hud_DrawDigits) advances by the frame width and places
         * each glyph at the running pen x — it does NOT apply the frame anchor, so
         * the pinned digit layout is unchanged. The retail DR_DrawFont routes each
         * glyph through DR_Blit (which subtracts originX/originY), but the statbar
         * digit sheets are authored with origin 0 and the task pins the digit text
         * layout as-is, so the parsed glyphs carry origin 0.
         */
        out->digits[d].originX = 0;
        out->digits[d].originY = 0;
        if (gw > maxw) {
            maxw = gw;
        }
    }
    /* DR_DrawFont advances by the frame width (formats/sfd.md §3). */
    out->advance = (maxw > 0) ? maxw : 1;
    return 1;
}
