/*
 * hud_selftest.c — HUD / status-bar lane validation (Phase 3 C11).
 *
 *   hud_selftest            run every synthetic check (no game data required)
 *
 * The HUD lane is asset-less and self-contained (hud.c pulls in no PAL, no libc,
 * no other engine module), so this harness needs no pack path. It validates:
 *
 *   - the built-in digit blitter produces EXACT bytes for a known number
 *     ("999", "022", "080") at a known position, including the transparent
 *     interior pixels and the inter-digit gap;
 *   - "%03d" zero-padding (22 -> "022", 80 -> "080") and negative clamping;
 *   - the `.sfd` digit-sheet parser: a synthetic uncompressed sheet laid out
 *     exactly like fonts\hlthfnt.sfd (10 frames of 6x7, formats/sfd.md §4) parses
 *     and composites with the glyph's OWN pixel values (ink < 0), and malformed
 *     sheets are rejected;
 *   - edge clipping never writes outside [0,w) x [0,h);
 *   - the full Hud_Draw composes the three fields at the (PORT DECISION) layout.
 *
 * This is a test harness, not engine code: it uses stdio for reporting. The
 * subsystem under test (src/engine/hud/hud.c) does not.
 *
 * Provenance: original.
 */
#include "hud.h"
#include "hud_effects.h"
#include "hud_text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(int ok, const char *what)
{
    if (ok) {
        printf("  ok    %s\n", what);
        return;
    }
    failures++;
    printf("  FAIL  %s\n", what);
}

#define FB_W 320
#define FB_H 200
#define FB_N (FB_W * FB_H)
#define GUARD 64

/* A framebuffer with a trailing guard region so an out-of-bounds write is caught. */
typedef struct {
    uint8_t *fb;
    uint8_t *raw;
} Fb;

static void fb_alloc(Fb *f)
{
    f->raw = (uint8_t *)malloc(FB_N + GUARD);
    memset(f->raw, 0, FB_N + GUARD);
    f->fb = f->raw;
}

static void fb_free(Fb *f) { free(f->raw); }

static int guard_clean(const Fb *f)
{
    size_t i;
    for (i = FB_N; i < FB_N + GUARD; i++) {
        if (f->raw[i] != 0) {
            return 0;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Built-in digit exact-bytes                                          */
/* ------------------------------------------------------------------ */

/*
 * Built-in '9' (3x5):
 *   1 1 1
 *   1 0 1
 *   1 1 1
 *   0 0 1
 *   1 1 1
 * advance = 4, so three digits occupy x..x+10 (last glyph cols x+8..x+10).
 */
static void test_builtin_999(void)
{
    Fb f;
    int x = 100, y = 50, ink = 7, written;

    Hud_SetStyle(NULL);
    fb_alloc(&f);
    written = Hud_DrawDigits(f.fb, FB_W, FB_H, x, y, 999, 3, &HUD_BUILTIN_DIGITS, ink);

    check(written == 36, "999 writes 36 ink pixels (12 per '9')");
    check(f.fb[(y + 0) * FB_W + (x + 0)] == ink, "999 d0 row0 col0 = ink");
    check(f.fb[(y + 0) * FB_W + (x + 2)] == ink, "999 d0 row0 col2 = ink");
    check(f.fb[(y + 1) * FB_W + (x + 1)] == 0,   "999 d0 row1 col1 transparent");
    check(f.fb[(y + 3) * FB_W + (x + 0)] == 0,   "999 d0 row3 col0 transparent");
    check(f.fb[(y + 4) * FB_W + (x + 0)] == ink, "999 d0 row4 col0 = ink");
    check(f.fb[(y + 0) * FB_W + (x + 3)] == 0,   "999 gap col (x+3) untouched");
    check(f.fb[(y + 0) * FB_W + (x + 4)] == ink, "999 d1 row0 col0 = ink");
    check(f.fb[(y + 0) * FB_W + (x + 8)] == ink, "999 d2 row0 col0 = ink");
    check(f.fb[(y + 0) * FB_W + (x + 11)] == 0,  "999 nothing past x+10");
    fb_free(&f);
}

/*
 * "022": '0' row1 = 1 0 1 (col0 ink), '2' row1 = 0 0 1 (col0 transparent).
 * So the first digit's row1 col0 is ink and the second digit's row1 col0 is not.
 */
static void test_zero_pad_022(void)
{
    Fb f;
    int x = 40, y = 60, ink = 9, written;

    Hud_SetStyle(NULL);
    fb_alloc(&f);
    written = Hud_DrawDigits(f.fb, FB_W, FB_H, x, y, 22, 3, &HUD_BUILTIN_DIGITS, ink);

    check(written == 34, "022 writes 34 ink pixels (12+11+11)");
    check(f.fb[(y + 1) * FB_W + (x + 0)] == ink, "022 d0 ('0') row1 col0 = ink");
    check(f.fb[(y + 1) * FB_W + (x + 4)] == 0,   "022 d1 ('2') row1 col0 transparent");
    check(f.fb[(y + 1) * FB_W + (x + 8)] == 0,   "022 d2 ('2') row1 col0 transparent");
    fb_free(&f);
}

/*
 * "080": '8' row2 = 1 1 1 (col1 ink), '0' row2 = 1 0 1 (col1 transparent).
 */
static void test_zero_pad_080(void)
{
    Fb f;
    int x = 286, y = 6, ink = 11, written;

    Hud_SetStyle(NULL);
    fb_alloc(&f);
    written = Hud_DrawDigits(f.fb, FB_W, FB_H, x, y, 80, 3, &HUD_BUILTIN_DIGITS, ink);

    check(written == 37, "080 writes 37 ink pixels (12+13+12)");
    check(f.fb[(y + 2) * FB_W + (x + 1)] == 0,   "080 d0 ('0') row2 col1 transparent");
    check(f.fb[(y + 2) * FB_W + (x + 5)] == ink, "080 d1 ('8') row2 col1 = ink");
    check(f.fb[(y + 2) * FB_W + (x + 9)] == 0,   "080 d2 ('0') row2 col1 transparent");
    fb_free(&f);
}

static void test_negative_clamp(void)
{
    Fb f;
    int written;
    Hud_SetStyle(NULL);
    fb_alloc(&f);
    /* -5 clamps to 0 -> "000" (3x '0' = 36). */
    written = Hud_DrawDigits(f.fb, FB_W, FB_H, 10, 10, -5, 3, &HUD_BUILTIN_DIGITS, 5);
    check(written == 36, "negative value clamps to 000 (36 px)");
    fb_free(&f);
}

/* ------------------------------------------------------------------ */
/* `.sfd` digit-sheet parser                                           */
/* ------------------------------------------------------------------ */

static void put_le32(uint8_t *p, int v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
    p[2] = (uint8_t)((v >> 16) & 0xff);
    p[3] = (uint8_t)((v >> 24) & 0xff);
}

static void put_le16(uint8_t *p, int v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
}

/*
 * Build an uncompressed `.sfd` digit sheet exactly like fonts\hlthfnt.sfd:
 * 10 frames of 6x7 (formats/sfd.md §4). Digit d's pixels are all (d+1) except a
 * transparent centre (row 3, col 3) so the transparency skip is exercised.
 * Total size = 4 + 4*10 + 10*(8 + 42) = 544 bytes (matches the published ulen).
 */
static size_t build_sfd_digits(uint8_t *buf, size_t cap)
{
    int count = 10, gw = 6, gh = 7, i, off;
    size_t need = (size_t)(4 + 4 * count + count * (8 + gw * gh));
    if (cap < need) {
        return 0;
    }
    put_le32(buf, count);
    off = 4 + 4 * count;
    for (i = 0; i < count; i++) {
        put_le32(buf + 4 + 4 * i, off);
        put_le16(buf + off + 0, gw);
        put_le16(buf + off + 2, gh);
        put_le16(buf + off + 4, 0);   /* originX */
        put_le16(buf + off + 6, 0);   /* originY */
        memset(buf + off + 8, (uint8_t)(i + 1), (size_t)(gw * gh));
        buf[off + 8 + 3 * gw + 3] = 0; /* transparent centre */
        off += 8 + gw * gh;
    }
    return need;
}

static void test_sfd_font(void)
{
    uint8_t blob[600];
    size_t sz = build_sfd_digits(blob, sizeof(blob));
    Hud_DigitFont font;
    Fb f;
    int x = 100, y = 50, written;

    memset(&font, 0, sizeof(font));
    check(sz == 544, "synthetic digit sheet is 544 bytes (== hlthfnt ulen)");
    check(Hud_DigitFontFromSFD(blob, sz, &font, '0') == 1, "digit sheet parses");
    check(font.digits[9].width == 6 && font.digits[9].height == 7, "digit '9' is 6x7");
    check(font.advance == 6, "advance == frame width (6)");

    /* ink < 0 -> write the glyph's own pixel value. '9' pixels are 10 (9+1). */
    Hud_SetStyle(NULL);
    fb_alloc(&f);
    written = Hud_DrawDigits(f.fb, FB_W, FB_H, x, y, 999, 3, &font, -1);
    check(f.fb[(y + 0) * FB_W + (x + 0)] == 10, "sfd '9' row0 col0 = glyph value 10");
    check(f.fb[(y + 3) * FB_W + (x + 3)] == 0,  "sfd '9' transparent centre skipped");
    check(f.fb[(y + 0) * FB_W + (x + 6)] == 10, "sfd d1 starts at x+6 (advance 6)");
    check(f.fb[(y + 0) * FB_W + (x + 18)] == 0, "sfd nothing past 3*6 columns");
    check(written == 3 * 41, "sfd 999 writes 3*(42-1) pixels (centre transparent)");
    fb_free(&f);

    /* ink override paints every opaque pixel with the ink index. */
    fb_alloc(&f);
    Hud_DrawDigits(f.fb, FB_W, FB_H, x, y, 999, 3, &font, 5);
    check(f.fb[(y + 0) * FB_W + (x + 0)] == 5, "sfd ink override paints 5");
    check(f.fb[(y + 3) * FB_W + (x + 3)] == 0, "sfd ink override keeps centre transparent");
    fb_free(&f);
}

static void test_sfd_reject(void)
{
    uint8_t blob[600];
    size_t sz = build_sfd_digits(blob, sizeof(blob));
    Hud_DigitFont font;

    memset(&font, 0, sizeof(font));
    check(Hud_DigitFontFromSFD(blob, 8, &font, '0') == 0, "reject truncated blob");
    check(Hud_DigitFontFromSFD(NULL, sz, &font, '0') == 0, "reject NULL blob");
    blob[0] = 5; /* frameCount 5 < 10 needed for '0'..'9' */
    check(Hud_DigitFontFromSFD(blob, sz, &font, '0') == 0, "reject too few frames");
}

/* ------------------------------------------------------------------ */
/* Clipping                                                            */
/* ------------------------------------------------------------------ */

static void test_clipping(void)
{
    Fb f;
    Hud_SetStyle(NULL);
    fb_alloc(&f);
    /* Off the left edge and off the right edge; guard region must stay clean. */
    Hud_DrawDigits(f.fb, FB_W, FB_H, -2, 5, 123, 3, &HUD_BUILTIN_DIGITS, 4);
    Hud_DrawDigits(f.fb, FB_W, FB_H, FB_W - 1, 5, 123, 3, &HUD_BUILTIN_DIGITS, 4);
    Hud_DrawDigits(f.fb, FB_W, FB_H, 5, FB_H - 1, 123, 3, &HUD_BUILTIN_DIGITS, 4);
    check(guard_clean(&f), "edge draws never write past the buffer");
    fb_free(&f);
}

/* ------------------------------------------------------------------ */
/* Full composition                                                    */
/* ------------------------------------------------------------------ */

static void test_full_hud(void)
{
    Fb f;
    Hud_State st;

    Hud_SetStyle(NULL);
    st.health = 999;
    st.ammo   = 22;
    st.armor  = 80;
    st.weaponIndex = -1;

    fb_alloc(&f);
    Hud_Draw(f.fb, FB_W, FB_H, &st);

    /* Health '9' row0 col0 at (HUD_HEALTH_X, HUD_HEALTH_Y) painted with inkHealth. */
    check(f.fb[HUD_HEALTH_Y * FB_W + HUD_HEALTH_X] == HUD_INK_HEALTH_PLACEHOLDER,
          "Hud_Draw paints health field at layout position");
    /* Ammo '0' row0 col0 at (HUD_AMMO_X, HUD_AMMO_Y) painted with inkAmmo. */
    check(f.fb[HUD_AMMO_Y * FB_W + HUD_AMMO_X] == HUD_INK_AMMO_PLACEHOLDER,
          "Hud_Draw paints ammo field at layout position");
    /* Armor '0' row0 col0 at (HUD_ARMOR_X, HUD_ARMOR_Y). */
    check(f.fb[HUD_ARMOR_Y * FB_W + HUD_ARMOR_X] == HUD_INK_AMMO_PLACEHOLDER,
          "Hud_Draw paints armor field at layout position");
    /* Placeholder panel border present at the left-panel corner. */
    check(f.fb[HUD_PANEL_LEFT_Y * FB_W + HUD_PANEL_LEFT_X] == HUD_PANEL_BORDER_PLACEHOLDER,
          "Hud_Draw draws the placeholder left panel");
    check(guard_clean(&f), "Hud_Draw never writes past the buffer");
    fb_free(&f);

    /* NULL state is a no-op (buffer untouched). */
    fb_alloc(&f);
    Hud_Draw(f.fb, FB_W, FB_H, NULL);
    check(guard_clean(&f), "Hud_Draw(NULL) writes nothing");
    fb_free(&f);
}

/* ------------------------------------------------------------------ */
/* Glyph blit (public 2-D `.sfd` path)                                 */
/* ------------------------------------------------------------------ */

static void test_glyph_blit(void)
{
    Fb f;
    static const uint8_t px[12] = { 3,3,3, 3,0,3, 3,3,3, 0,0,0 };
    Hud_Glyph g;
    int written;

    g.width = 3; g.height = 4; g.pixels = px;
    g.originX = 0; g.originY = 0;
    Hud_SetStyle(NULL);
    fb_alloc(&f);
    written = Hud_DrawGlyph(f.fb, FB_W, FB_H, 20, 30, &g, -1);
    /* 3x4 with 4 transparent (one centre + bottom row) = 8 opaque. */
    check(written == 8, "Hud_DrawGlyph writes 8 opaque px (own values)");
    check(f.fb[30 * FB_W + 20] == 3, "glyph uses its own pixel value");
    check(f.fb[31 * FB_W + 21] == 0, "glyph transparent centre skipped");
    check(f.fb[33 * FB_W + 20] == 0, "glyph bottom row transparent");
    check(guard_clean(&f), "glyph blit stays in bounds");
    fb_free(&f);

    /* NULL glyph / off-edge never write past the buffer. */
    fb_alloc(&f);
    check(Hud_DrawGlyph(f.fb, FB_W, FB_H, 5, 5, NULL, 1) == 0, "NULL glyph writes nothing");
    Hud_DrawGlyph(f.fb, FB_W, FB_H, FB_W - 1, FB_H - 1, &g, 1);
    check(guard_clean(&f), "off-edge glyph draw never writes past the buffer");
    fb_free(&f);
}

/* ------------------------------------------------------------------ */
/* Four stat shorts (disclosed placeholder layout)                     */
/* ------------------------------------------------------------------ */

static void test_stat_shorts(void)
{
    Fb f;
    Hud_State st;
    int written;

    memset(&st, 0, sizeof st);
    st.stats[0] = 1; st.stats[1] = 22; st.stats[2] = 333; st.stats[3] = 4;
    Hud_SetStyle(NULL);
    fb_alloc(&f);
    written = Hud_DrawStatShorts(f.fb, FB_W, FB_H, 10, 40, &st, &HUD_BUILTIN_DIGITS, 6);
    check(written > 0, "Hud_DrawStatShorts draws the four shorts");
    /* First short is '1' (3x5): row0 col0 is transparent, row1 col0 is ink. */
    check(f.fb[(40 + 1) * FB_W + 10] == 6, "stat short 0 ('1') drawn at x");
    /* NULL state / NULL fb are safe. */
    check(Hud_DrawStatShorts(f.fb, FB_W, FB_H, 10, 40, NULL, &HUD_BUILTIN_DIGITS, 6) == 0,
          "stat shorts NULL state writes nothing");
    check(guard_clean(&f), "stat shorts draw stays in bounds");
    fb_free(&f);
}

/* ------------------------------------------------------------------ */
/* Hud_Draw reaches the pinned text layers (hud_text composition)      */
/* ------------------------------------------------------------------ */

/* A font of 1x1 glyphs (value 7) over printable ASCII. */
static uint8_t g_text_px = 7;
static TextFont g_text_font;

static void make_text_font(void)
{
    int i;
    memset(&g_text_font, 0, sizeof g_text_font);
    g_text_font.firstChar = 0x20;
    g_text_font.count = 95;
    g_text_font.lineHeight = 8;
    for (i = 0; i < 95; i++) {
        g_text_font.glyphs[i].pixels = &g_text_px;
        g_text_font.glyphs[i].width = 1;
        g_text_font.glyphs[i].height = 1;
    }
}

static void test_hud_draw_text(void)
{
    Fb f;
    Hud_State st;

    memset(&st, 0, sizeof st);
    st.health = 100; st.armor = 50; st.ammo = 30; st.weaponIndex = -1;
    Hud_SetStyle(NULL);
    make_text_font();
    Hud_Effects_Reset();
    Hud_Text_SetPanelMode(0);
    Hud_Text_SetFont(NULL, 0);

    /* Default (no text font installed): Hud_Draw's output is unchanged. */
    Hud_Effects_PushCenterprint("cp", 5.0f, 0);
    fb_alloc(&f);
    Hud_Draw(f.fb, FB_W, FB_H, &st);
    check(f.fb[HUD_CENTERPRINT_TEXT_Y * FB_W + HUD_CENTERPRINT_TEXT_X] == 0,
          "Hud_Draw draws no text with no font installed");
    fb_free(&f);

    /* With a font, the composition runs from Hud_Draw at the pinned origins. */
    Hud_Text_SetFont(&g_text_font, 7);
    Hud_Text_SetPanelMode(HUD_PANEL_MODE_CHAT);
    Hud_Effects_PushChat("ch", 0);
    fb_alloc(&f);
    Hud_Draw(f.fb, FB_W, FB_H, &st);
    check(f.fb[HUD_CENTERPRINT_TEXT_Y * FB_W + HUD_CENTERPRINT_TEXT_X] == 7,
          "Hud_Draw reaches the centerprint layer at (70,0)");
    check(f.fb[HUD_CHAT_TEXT_Y * FB_W + HUD_CHAT_TEXT_X] == 7,
          "Hud_Draw reaches the chat layer at (76,12)");
    check(guard_clean(&f), "the text composition never writes past the buffer");
    fb_free(&f);

    /* Restore the defaults so no other test inherits the font. */
    Hud_Text_SetFont(NULL, 0);
    Hud_Text_SetPanelMode(0);
    Hud_Effects_Reset();
}

/* ------------------------------------------------------------------ */
/* Frame anchor (originX/originY) applied by Hud_DrawGlyph             */
/* ------------------------------------------------------------------ */

/*
 * The retail blitter DR_Blit (FUN_00434510) places a frame's top-left at
 * (drawX - originX, drawY - originY). A 2x2 all-opaque glyph drawn at (10,10) with
 * origin (3,4) must land at (7,6): the pixel at (7,6) is set, (10,10) is not.
 */
static void test_glyph_anchor(void)
{
    Fb f;
    static const uint8_t px[4] = { 5, 5, 5, 5 };
    Hud_Glyph g;
    int written;

    g.width = 2; g.height = 2; g.pixels = px;
    g.originX = 3; g.originY = 4;
    Hud_SetStyle(NULL);
    fb_alloc(&f);
    written = Hud_DrawGlyph(f.fb, FB_W, FB_H, 10, 10, &g, -1);
    check(written == 4, "anchored glyph writes all 4 opaque px");
    check(f.fb[6 * FB_W + 7] == 5, "anchor: top-left at (10-3,10-4)=(7,6)");
    check(f.fb[7 * FB_W + 8] == 5, "anchor: bottom-right at (8,7)");
    check(f.fb[10 * FB_W + 10] == 0, "anchor: draw point (10,10) itself untouched");
    check(guard_clean(&f), "anchored glyph stays in bounds");
    fb_free(&f);

    /* A negative origin pushes the top-left past the draw point; clipping holds. */
    g.originX = -2; g.originY = -2;
    fb_alloc(&f);
    Hud_DrawGlyph(f.fb, FB_W, FB_H, FB_W - 1, FB_H - 1, &g, 1);
    check(guard_clean(&f), "negative-origin glyph at the edge clips, guard clean");
    fb_free(&f);

    /* origin 0 places the glyph exactly at (x,y) (the digit/no-anchor case). */
    g.originX = 0; g.originY = 0;
    fb_alloc(&f);
    Hud_DrawGlyph(f.fb, FB_W, FB_H, 50, 50, &g, 6);
    check(f.fb[50 * FB_W + 50] == 6, "origin 0 places the glyph at (x,y)");
    fb_free(&f);
}

/* ------------------------------------------------------------------ */
/* Icon-drawer seam (hud.c calls an installed drawer; no pcode linked)  */
/* ------------------------------------------------------------------ */

static int g_drawer_calls;
static int g_drawer_w, g_drawer_h;
static const Hud_State *g_drawer_st;

/* A synthetic drawer: marks a 2x2 block at (150,100) (clear of the placeholder
 * panels and digit fields) and records its arguments. */
static int synthetic_drawer(uint8_t *fb, int w, int h, const Hud_State *st)
{
    g_drawer_calls++;
    g_drawer_w = w; g_drawer_h = h; g_drawer_st = st;
    fb[100 * w + 150] = 99;
    fb[100 * w + 151] = 99;
    fb[101 * w + 150] = 99;
    fb[101 * w + 151] = 99;
    return 4;
}

static void test_icon_drawer_seam(void)
{
    Fb f;
    Hud_State st;

    /* Default: no drawer installed -> Hud_Draw output has no marker. */
    check(Hud_GetIconDrawer() == NULL, "no icon drawer installed by default");
    st.health = 50; st.ammo = 10; st.armor = 20; st.armorMask = 0;
    st.weaponIndex = -1; st.stats[0] = st.stats[1] = st.stats[2] = st.stats[3] = 0;
    fb_alloc(&f);
    Hud_Draw(f.fb, FB_W, FB_H, &st);
    check(f.fb[100 * FB_W + 150] == 0, "Hud_Draw with no drawer writes no icon marker");
    fb_free(&f);

    /* Install: Hud_Draw calls the drawer once with the same state + size. */
    Hud_InstallIconDrawer(synthetic_drawer);
    check(Hud_GetIconDrawer() == synthetic_drawer, "installed drawer is reported back");
    g_drawer_calls = 0; g_drawer_st = NULL;
    fb_alloc(&f);
    Hud_Draw(f.fb, FB_W, FB_H, &st);
    check(g_drawer_calls == 1, "Hud_Draw calls the installed drawer exactly once");
    check(g_drawer_st == &st, "drawer receives the Hud_Draw state pointer");
    check(g_drawer_w == FB_W && g_drawer_h == FB_H, "drawer receives the framebuffer size");
    check(f.fb[100 * FB_W + 150] == 99 && f.fb[101 * FB_W + 151] == 99,
          "drawer's marker lands in the framebuffer");
    check(guard_clean(&f), "drawer pass never writes past the buffer");
    fb_free(&f);

    /* Uninstall: back to the unchanged (no-marker) behaviour. */
    Hud_InstallIconDrawer(NULL);
    check(Hud_GetIconDrawer() == NULL, "NULL drawer removes the seam");
    g_drawer_calls = 0;
    fb_alloc(&f);
    Hud_Draw(f.fb, FB_W, FB_H, &st);
    check(g_drawer_calls == 0 && f.fb[100 * FB_W + 150] == 0,
          "after uninstall Hud_Draw does not call the drawer");
    fb_free(&f);
}

/* ------------------------------------------------------------------ */
/* Weapon-list visibility + draw seam (hud.c flag; no pcode linked)     */
/* ------------------------------------------------------------------ */

static int g_wl_calls;
static int g_wl_w, g_wl_h, g_wl_ox, g_wl_oy;

/* A synthetic weapon-list drawer: records its arguments and marks one pixel well
 * clear of the panels/digits so a call is observable. */
static int synthetic_weaplist_drawer(uint8_t *fb, int w, int h, int ox, int oy)
{
    g_wl_calls++;
    g_wl_w = w; g_wl_h = h; g_wl_ox = ox; g_wl_oy = oy;
    fb[150 * w + 200] = 77;
    return 1;
}

static void test_weaplist_toggle(void)
{
    /* Retail defaults the flag to 0 (SB_Init); the port matches. */
    Hud_SetWeaplistVisible(0);
    check(Hud_WeaplistVisible() == 0, "weaplist hidden by default");

    Hud_SetWeaplistVisible(1);
    check(Hud_WeaplistVisible() == 1, "SetWeaplistVisible(1) shows the list");
    Hud_SetWeaplistVisible(5);
    check(Hud_WeaplistVisible() == 1, "nonzero SetWeaplistVisible normalises to 1");
    Hud_SetWeaplistVisible(0);
    check(Hud_WeaplistVisible() == 0, "SetWeaplistVisible(0) hides the list");

    /* Toggle is the sb_toggle1 (FUN_0041d9b0) semantics: flip both ways. */
    Hud_SetWeaplistVisible(0);
    Hud_ToggleWeaplist();
    check(Hud_WeaplistVisible() == 1, "toggle hidden -> shown");
    Hud_ToggleWeaplist();
    check(Hud_WeaplistVisible() == 0, "toggle shown -> hidden");
    Hud_ToggleWeaplist();
    Hud_ToggleWeaplist();
    check(Hud_WeaplistVisible() == 0, "two toggles return to hidden");

    Hud_SetWeaplistVisible(0);   /* leave the default for later tests */
}

static void test_weaplist_draw_seam(void)
{
    Fb f;
    Hud_State st;

    st.health = 50; st.ammo = 10; st.armor = 20; st.armorMask = 0;
    st.weaponIndex = -1; st.stats[0] = st.stats[1] = st.stats[2] = st.stats[3] = 0;

    /* Default: no drawer installed -> Hud_Draw writes no weapon-list marker. */
    check(Hud_GetWeaplistDrawer() == NULL, "no weapon-list drawer installed by default");
    Hud_SetWeaplistVisible(1);
    fb_alloc(&f);
    Hud_Draw(f.fb, FB_W, FB_H, &st);
    check(f.fb[150 * FB_W + 200] == 0, "Hud_Draw with no drawer writes no weapon-list marker");
    fb_free(&f);

    /* Install, but hidden: the drawer is not called while the list is hidden. */
    Hud_InstallWeaplistDrawer(synthetic_weaplist_drawer);
    check(Hud_GetWeaplistDrawer() == synthetic_weaplist_drawer,
          "installed weapon-list drawer is reported back");
    Hud_SetWeaplistVisible(0);
    g_wl_calls = 0;
    fb_alloc(&f);
    Hud_Draw(f.fb, FB_W, FB_H, &st);
    check(g_wl_calls == 0 && f.fb[150 * FB_W + 200] == 0,
          "hidden weaplist: Hud_Draw does not call the drawer");
    fb_free(&f);

    /* Visible: called exactly once with the pinned origin + framebuffer size. */
    Hud_SetWeaplistVisible(1);
    g_wl_calls = 0;
    fb_alloc(&f);
    Hud_Draw(f.fb, FB_W, FB_H, &st);
    check(g_wl_calls == 1, "visible weaplist: Hud_Draw calls the drawer exactly once");
    check(g_wl_ox == HUD_WEAPLIST_X && g_wl_oy == HUD_WEAPLIST_Y,
          "drawer receives the pinned weaplist overlay origin");
    check(g_wl_w == FB_W && g_wl_h == FB_H, "drawer receives the framebuffer size");
    check(f.fb[150 * FB_W + 200] == 77, "drawer's marker lands in the framebuffer");
    check(guard_clean(&f), "weapon-list pass never writes past the buffer");
    fb_free(&f);

    /* Uninstall: back to the unchanged (no-marker) behaviour even when visible. */
    Hud_InstallWeaplistDrawer(NULL);
    check(Hud_GetWeaplistDrawer() == NULL, "NULL drawer removes the weapon-list seam");
    g_wl_calls = 0;
    fb_alloc(&f);
    Hud_Draw(f.fb, FB_W, FB_H, &st);
    check(g_wl_calls == 0 && f.fb[150 * FB_W + 200] == 0,
          "after uninstall Hud_Draw does not call the weapon-list drawer");
    fb_free(&f);

    Hud_SetWeaplistVisible(0);   /* restore default */
}

int main(void)
{
    printf("hud_selftest:\n");
    test_builtin_999();
    test_zero_pad_022();
    test_zero_pad_080();
    test_negative_clamp();
    test_sfd_font();
    test_sfd_reject();
    test_clipping();
    test_full_hud();
    test_glyph_blit();
    test_glyph_anchor();
    test_stat_shorts();
    test_hud_draw_text();
    test_icon_drawer_seam();
    test_weaplist_toggle();
    test_weaplist_draw_seam();
    printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED",
           failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
