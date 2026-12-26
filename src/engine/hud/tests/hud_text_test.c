/*
 * hud_text_test.c — draw the centerprint / chat / ALT rings through the text path.
 *
 * Builds a minimal TextFont (1x1 glyphs, fixed line height) so the number of
 * pixels and the rows written are predictable, fills the hud_effects rings via the
 * pinned router, and checks the draw. The ring caps (23 / 30) and drop-oldest order
 * are owned by hud_effects.c (tested in hud_effects_test.c); this harness owns the
 * draw, the pinned chat read window / cursor (FUN_0041f340 27311-27317 +
 * FUN_00420b50 28629-28650), the pinned ALT chunked ring + window (FUN_0041f400
 * 27331-27391 + SB_DrawChat 28707-28740), and the Hud_DrawText composition entry.
 *
 * Links hud_text.c + hud_effects.c + text.c; text.c's Resource_* references are
 * stubbed below (the test never calls Text_FontLoad).
 *
 * Provenance: original.
 */
#include "hud_text.h"

#include "hud_effects.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* text.c's resource references are stubbed in text_stubs.c (linked here). */

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

#define FB_W 320
#define FB_H 200
#define FB_N (FB_W * FB_H)
#define GUARD 64

static uint8_t *fb_alloc(void)
{
    uint8_t *p = (uint8_t *)malloc(FB_N + GUARD);
    memset(p, 0, FB_N + GUARD);
    return p;
}
static int guard_clean(const uint8_t *raw)
{
    size_t i;
    for (i = FB_N; i < FB_N + GUARD; i++) if (raw[i] != 0) return 0;
    return 1;
}

/* A font of 1x1 glyphs (value 1) over printable ASCII, line height 8. */
static uint8_t g_px = 1;
static TextFont g_font;
static void make_font(void)
{
    int i;
    memset(&g_font, 0, sizeof g_font);
    g_font.firstChar = 0x20;
    g_font.count = 95;            /* 0x20..0x7E */
    g_font.lineHeight = 8;
    for (i = 0; i < 95; i++) {
        g_font.glyphs[i].pixels = &g_px;
        g_font.glyphs[i].width = 1;
        g_font.glyphs[i].height = 1;
    }
}

/* ---- centerprint draw + pinned expiry tick ------------------------------- */

static void test_centerprint_draw(void)
{
    uint8_t *raw, *fb;
    int written;

    Hud_Effects_Reset();
    Hud_Effects_PushCenterprint("alpha", 5.0f, 0);
    Hud_Effects_PushCenterprint("beta",  5.0f, 0);

    fb = raw = fb_alloc();
    written = Hud_DrawCenterprint(fb, FB_W, FB_H, 100, 20, &g_font, 1);
    /* "alpha" (5) + "beta" (4) = 9 glyph pixels, stacked at y and y+8. */
    check(written == 9, "centerprint draws both lines (9 px)");
    check(fb[20 * FB_W + 100] == 1, "centerprint line0 at y");
    check(fb[28 * FB_W + 100] == 1, "centerprint line1 at y + the pinned 8 px advance");
    check(guard_clean(raw), "centerprint draw stays in bounds");
    free(raw);

    /* While every slot is live the ring caps at 5 (drop-oldest via the shift). */
    Hud_Effects_Reset();
    {
        int i; char tag[4];
        for (i = 0; i < 7; i++) {
            tag[0] = (char)('A' + i); tag[1] = '\0';
            Hud_Effects_PushCenterprint(tag, 9.0f, 0);
        }
    }
    check(Hud_Effects_CenterprintCount() == HUD_CENTERPRINT_SLOTS,
          "centerprint ring capped at 5 while every slot is live");
    fb = raw = fb_alloc();
    written = Hud_DrawCenterprint(fb, FB_W, FB_H, 100, 20, &g_font, 1);
    check(written == 5, "centerprint draws the 5 surviving slots");
    free(raw);

    /* The pinned tick frees expired lines: they stop drawing with no push at all. */
    Hud_Effects_TickCenterprint(9.5f);
    fb = raw = fb_alloc();
    check(Hud_Effects_CenterprintCount() == 0 &&
          Hud_DrawCenterprint(fb, FB_W, FB_H, 100, 20, &g_font, 1) == 0,
          "after the tick expires them the lines are gone from the draw");
    check(guard_clean(raw), "expired-ring draw stays in bounds");
    free(raw);

    /* Only live slots draw, and the survivors stack from the top (running y). */
    Hud_Effects_Reset();
    Hud_Effects_PushCenterprint("short", 1.0f, 0);
    Hud_Effects_PushCenterprint("long", 9.0f, 0);
    Hud_Effects_TickCenterprint(2.0f);
    fb = raw = fb_alloc();
    written = Hud_DrawCenterprint(fb, FB_W, FB_H, 100, 20, &g_font, 1);
    check(written == 4, "only the live slot draws after a tick (4 px)");
    check(fb[20 * FB_W + 100] == 1, "the surviving line stacks at the top");
    check(fb[28 * FB_W + 100] == 0, "no gap is left for the expired slot");
    check(guard_clean(raw), "live-slot draw stays in bounds");
    free(raw);

    /* NULL font / empty ring write nothing. */
    Hud_Effects_Reset();
    fb = raw = fb_alloc();
    check(Hud_DrawCenterprint(fb, FB_W, FB_H, 10, 10, NULL, 1) == 0,
          "NULL font writes nothing");
    Hud_Effects_PushCenterprint("x", 1.0f, 0);
    check(Hud_DrawCenterprint(fb, FB_W, FB_H, 10, 10, &g_font, 1) == 1,
          "single-char centerprint draws 1 px");
    check(guard_clean(raw), "centerprint edge draw in bounds");
    free(raw);
}

/* ---- chat draw: cap + pinned read window / cursor ------------------------ */

static void test_chat_draw(void)
{
    uint8_t *raw, *fb;
    char big[64];
    int i, written;

    for (i = 0; i < 63; i++) big[i] = (char)('a' + (i % 26));
    big[63] = '\0';

    Hud_Effects_Reset();
    Hud_Effects_PushChat("hello", 0);
    check(Hud_Effects_ChatReadCursor() == 0, "read cursor stays 0 while write <= 18");
    check(Hud_Effects_ChatWindowCount() == HUD_CHAT_DISPLAY_SLOTS,
          "window count is 19 slots (0x13 display loop)");
    fb = raw = fb_alloc();
    written = Hud_DrawChat(fb, FB_W, FB_H, 5, 5, &g_font, 1);
    check(written == 5, "chat draws the line (5 px), empty window slots draw nothing");
    free(raw);

    /* Cap seam: a >30-char line is truncated to 30 by the ring before draw. */
    Hud_Effects_Reset();
    Hud_Effects_PushChat(big, 0);
    fb = raw = fb_alloc();
    written = Hud_DrawChat(fb, FB_W, FB_H, 5, 5, &g_font, 1);
    check(written == HUD_CHAT_CAP, "chat line truncated to 30-char cap before draw");
    check(guard_clean(raw), "chat draw stays in bounds");
    free(raw);

    /*
     * Pinned read window: 25 pushes -> write=25, read=25-18=7 (FUN_0041f340
     * 27313-27317). Display = slots 7..25 (19 slots, linear): slots 7..24 hold
     * "ab" (18 lines), slot 25 was never written -> draws nothing.
     */
    Hud_Effects_Reset();
    for (i = 0; i < 25; i++) Hud_Effects_PushChat("ab", 0);
    check(Hud_Effects_ChatReadCursor() == 7, "read cursor = write - 18 once write passes 18");
    check(Hud_Effects_ChatWindowCount() == 19, "window still 19 slots");
    fb = raw = fb_alloc();
    written = Hud_DrawChat(fb, FB_W, FB_H, 5, 5, &g_font, 1);
    check(written == 36, "chat draws the 18-entry window (18x2=36 px), not all 25 lines");
    check(fb[5 * FB_W + 5] == 1, "window line 0 at y");
    check(fb[(5 + HUD_TEXT_LINE_PX) * FB_W + 5] == 1, "window line 1 at y+6 (pinned advance)");
    check(fb[(5 + 18 * HUD_TEXT_LINE_PX) * FB_W + 5] == 0, "window slot 18 (unwritten) draws nothing");
    check(guard_clean(raw), "chat window draw stays in bounds");
    free(raw);

    /*
     * Retail wrap quirk reproduced: past 50 pushes the mod-based keep test stops
     * firing and the cursor sticks at 31 (newest lines leave the auto window;
     * retail scroll keys are the only other cursor writer and are not ported).
     */
    Hud_Effects_Reset();
    for (i = 0; i < 60; i++) Hud_Effects_PushChat("cd", 0);
    check(Hud_Effects_ChatReadCursor() == 31, "read cursor sticks at 31 after the ring wraps");
    fb = raw = fb_alloc();
    written = Hud_DrawChat(fb, FB_W, FB_H, 5, 5, &g_font, 1);
    check(written == 38, "window draws slots 31..49 (19x2=38 px), newest lines excluded");
    free(raw);

    /* Window accessors: out-of-range NULL, live slot text matches ring order. */
    {
        const Hud_ChatLine *l0 = Hud_Effects_ChatWindowLine(0);
        const Hud_ChatLine *l18 = Hud_Effects_ChatWindowLine(18);
        check(l0 != NULL && strcmp(l0->text, "cd") == 0, "window line 0 is slot 31");
        check(l18 != NULL && strcmp(l18->text, "cd") == 0, "window line 18 is slot 49");
        check(Hud_Effects_ChatWindowLine(19) == NULL, "window line past the end is NULL");
        check(Hud_Effects_ChatWindowLine(-1) == NULL, "negative window index is NULL");
    }
}

/* ---- ALT: pinned chunked ring + display window -------------------------- */

static void test_alt_draw(void)
{
    uint8_t *raw, *fb;
    char msg[80];
    int i, written;

    Hud_Text_SetMultiplayer(1);
    Hud_Effects_Reset();
    fb = raw = fb_alloc();
    Hud_Text_SetMultiplayer(0);
    check(Hud_DrawAlt(fb, FB_W, FB_H, 10, 10, &g_font, 1) == 0,
          "single-player ALT ring is suppressed (retail Chat Not Available branch)");
    Hud_Text_SetMultiplayer(1);
    check(Hud_DrawAlt(fb, FB_W, FB_H, 10, 10, &g_font, 1) == 0,
          "no ALT pushed -> nothing drawn");
    free(raw);

    /* Short message: one chunk in slot 0, window draws it at (x,y). */
    Hud_Effects_RouteText(NET_TEXT_CHANNEL_CENTER_ALT, "altmsg", 1.0f, 0);
    check(Hud_Effects_AltCount() == 1 &&
          strcmp(Hud_Effects_LastAltText(), "altmsg") == 0,
          "raw-request record still tracks count/last text");
    fb = raw = fb_alloc();
    written = Hud_DrawAlt(fb, FB_W, FB_H, 10, 10, &g_font, 1);
    check(written == 6, "ALT draws the chunked slot (6 px)");
    check(fb[10 * FB_W + 10] == 1, "ALT text drawn at (x,y)");
    check(guard_clean(raw), "ALT draw stays in bounds");
    free(raw);

    /*
     * Chunking (FUN_0041f400 27354-27383): a 70-byte message splits 31+31+8
     * into slots 0..2 (write=3, read stays 0 since 0+18 < 3 is false). The
     * window draws all three chunks: 31+31+8 = 70 px, 6 px apart.
     */
    Hud_Effects_Reset();
    for (i = 0; i < 70; i++) msg[i] = (char)('A' + (i % 26));
    msg[70] = '\0';
    Hud_Effects_PushAlt(msg);
    check(Hud_Effects_AltWindowCount() == 19, "ALT window is 19 slots (0x13)");
    fb = raw = fb_alloc();
    written = Hud_DrawAlt(fb, FB_W, FB_H, 4, 4, &g_font, 1);
    check(written == 70, "70-byte ALT draws as 31+31+8 chunk lines (70 px)");
    check(fb[4 * FB_W + 4] == 1, "ALT chunk line 0 at y");
    check(fb[(4 + HUD_TEXT_LINE_PX) * FB_W + 4] == 1, "ALT chunk line 1 at y+6");
    check(fb[(4 + 2 * HUD_TEXT_LINE_PX) * FB_W + 4] == 1, "ALT chunk line 2 at y+12");
    check(fb[(4 + 3 * HUD_TEXT_LINE_PX) * FB_W + 4] == 0, "ALT line 3 (empty slot) draws nothing");
    check(guard_clean(raw), "ALT chunk draw stays in bounds");
    free(raw);

    /* Chunk line content: slot i holds bytes [31i, 31i+31). */
    {
        char line[HUD_ALT_CHUNK + 1];
        check(Hud_Effects_AltWindowLine(0, line, (int)sizeof line) == 1 &&
              strncmp(line, msg, 31) == 0 && line[31] == '\0',
              "ALT window line 0 = first 31-byte chunk + NUL");
        check(Hud_Effects_AltWindowLine(2, line, (int)sizeof line) == 1 &&
              strcmp(line, msg + 62) == 0,
              "ALT window line 2 = final 8-byte chunk");
        check(Hud_Effects_AltWindowLine(19, line, (int)sizeof line) == 0,
              "ALT window index 19 rejected");
        check(Hud_Effects_AltWindowLine(0, line, HUD_ALT_CHUNK) == 0,
              "ALT window line needs a 32-byte buffer");
    }

    /*
     * Read cursor follow (27385-27388): 20 single-chunk pushes -> write=20,
     * read=(20+32)%50=2. Window slots 2..20: 18 live "x" lines; slot 20 holds
     * the pre-write shift (zeros) and draws nothing -> 18 px.
     */
    Hud_Effects_Reset();
    for (i = 0; i < 20; i++) Hud_Effects_PushAlt("x");
    fb = raw = fb_alloc();
    written = Hud_DrawAlt(fb, FB_W, FB_H, 4, 4, &g_font, 1);
    check(written == 18, "ALT window keeps the newest 18 chunks (18 px)");
    check(Hud_Effects_AltWindowNext() == 18, "the free row is the last one");
    free(raw);

    /* Past the wrap the free-running write keeps the window following: 60
     * pushes -> read=(60+32)%50=42, the window wraps slots 42..49,0..10. The
     * retail shift copies each slot's PRE-write bytes forward, so one hole slot
     * (the write-cursor slot, holding the propagated pre-write zeros) walks the
     * ring and the last window position draws nothing: 18 live lines. */
    Hud_Effects_Reset();
    check(Hud_Effects_AltWindowNext() == 0, "with nothing said the free row is the first");
    for (i = 0; i < 160; i++) {                  /* wherever the ring begins again, that row is empty and in the window */
        char row[HUD_ALT_CHUNK + 1];

        Hud_Effects_PushAlt("y");
        if (Hud_Effects_AltWindowNext() != (i < 18 ? i + 1 : 18) || !Hud_Effects_AltWindowLine(Hud_Effects_AltWindowNext(), row, (int)sizeof row) || row[0] != '\0')
            break;
    }
    check(i == 160, "the free row stays the last of the window past the wrap");
    Hud_Effects_Reset();
    for (i = 0; i < 60; i++) Hud_Effects_PushAlt("y");
    fb = raw = fb_alloc();
    written = Hud_DrawAlt(fb, FB_W, FB_H, 4, 4, &g_font, 1);
    check(written == 18, "ALT window wraps mod 50 and keeps following (18 px + shift hole)");
    free(raw);
    Hud_Text_SetMultiplayer(0);
}

/* ---- Hud_DrawText composition reachability ------------------------------ */

static void test_draw_text(void)
{
    uint8_t *raw, *fb;
    int written;

    Hud_Text_SetMultiplayer(1);
    Hud_Effects_Reset();
    fb = raw = fb_alloc();
    check(Hud_DrawText(fb, FB_W, FB_H, 50, 40, &g_font, 1) == 0,
          "Hud_DrawText with empty rings writes nothing");
    check(Hud_DrawText(fb, FB_W, FB_H, 50, 40, NULL, 1) == 0,
          "Hud_DrawText NULL font writes nothing");
    free(raw);

    Hud_Effects_PushCenterprint("cp", 1.0f, 0);   /* 2 px at (50,40) */
    Hud_Effects_PushChat("ch", 0);                /* 2 px at (50+12,40+12) */
    Hud_Effects_PushAlt("al");                    /* 2 px at (50+5,40+10) */

    fb = raw = fb_alloc();
    written = Hud_DrawText(fb, FB_W, FB_H, 50, 40, &g_font, 1);
    check(written == 6, "Hud_DrawText reaches all three groups (2+2+2 px)");
    check(fb[40 * FB_W + 50] == 1, "centerprint at the supplied origin");
    check(fb[(40 + HUD_CHAT_TEXT_DY) * FB_W + (50 + HUD_CHAT_TEXT_DX)] == 1,
          "chat window at origin + pinned +0xc/+0xc");
    check(fb[(40 + HUD_ALT_TEXT_DY) * FB_W + (50 + HUD_ALT_TEXT_DX)] == 1,
          "ALT window at origin + pinned +5/+10");
    check(guard_clean(raw), "Hud_DrawText stays in bounds");
    free(raw);
    Hud_Text_SetMultiplayer(0);
}

/* ---- pinned composition origins (Hud_DrawTextAtPinnedOrigins) ------------ */

static void test_pinned_origins(void)
{
    uint8_t *raw, *fb;
    int written;

    check(HUD_CENTERPRINT_TEXT_X == 70 && HUD_CENTERPRINT_TEXT_Y == 0 &&
          HUD_CHAT_TEXT_X == 76 && HUD_CHAT_TEXT_Y == 12 &&
          HUD_ALT_TEXT_X == 69 && HUD_ALT_TEXT_Y == 10,
          "pinned text origins: centerprint (70,0), chat (76,12), ALT (69,10)");

    Hud_Effects_Reset();
    Hud_Text_SetPanelMode(0);
    Hud_Text_SetFont(NULL, 0);
    Hud_Text_SetMultiplayer(1);
    Hud_Effects_PushCenterprint("cp", 5.0f, 0);   /* 2 px */
    Hud_Effects_PushChat("ch", 0);                /* 2 px */
    Hud_Effects_PushAlt("al");                    /* 2 px */

    /* No font installed (the port's default): the composition is a no-op. */
    fb = raw = fb_alloc();
    check(Hud_DrawTextAtPinnedOrigins(fb, FB_W, FB_H) == 0,
          "no installed font: the pinned composition writes nothing");
    check(guard_clean(raw), "no-font composition touches nothing");
    free(raw);

    Hud_Text_SetFont(&g_font, 1);

    /* Panel mode 0 (SB_Init's value): only the centerprint overlay draws. */
    fb = raw = fb_alloc();
    written = Hud_DrawTextAtPinnedOrigins(fb, FB_W, FB_H);
    check(written == 2, "mode 0 draws only the centerprint ring");
    check(fb[HUD_CENTERPRINT_TEXT_Y * FB_W + HUD_CENTERPRINT_TEXT_X] == 1,
          "centerprint draws at its pinned origin");
    check(guard_clean(raw), "mode 0 composition stays in bounds");
    free(raw);

    /* Chat mode: chat at its origin; the ALT ring is not drawn (exclusive modes). */
    Hud_Text_SetPanelMode(HUD_PANEL_MODE_CHAT);
    fb = raw = fb_alloc();
    written = Hud_DrawTextAtPinnedOrigins(fb, FB_W, FB_H);
    check(written == 4, "chat mode draws centerprint + chat (2+2 px)");
    check(fb[HUD_CHAT_TEXT_Y * FB_W + HUD_CHAT_TEXT_X] == 1,
          "chat draws at its pinned origin");
    check(fb[HUD_ALT_TEXT_Y * FB_W + HUD_ALT_TEXT_X] == 0,
          "ALT is not drawn in chat mode (one panel, one mode)");
    check(guard_clean(raw), "chat composition stays in bounds");
    free(raw);

    /* ALT mode: ALT at its origin; chat is not drawn. */
    Hud_Text_SetPanelMode(HUD_PANEL_MODE_ALT);
    fb = raw = fb_alloc();
    written = Hud_DrawTextAtPinnedOrigins(fb, FB_W, FB_H);
    check(written == 4, "ALT mode draws centerprint + ALT (2+2 px)");
    check(fb[HUD_ALT_TEXT_Y * FB_W + HUD_ALT_TEXT_X] == 1,
          "ALT draws at its pinned origin");
    check(fb[HUD_CHAT_TEXT_Y * FB_W + HUD_CHAT_TEXT_X] == 0,
          "chat is not drawn in ALT mode");
    check(guard_clean(raw), "ALT composition stays in bounds");
    free(raw);

    /* The origins are virtual: a 640x400 buffer maps them by 2x. */
    {
        const int W = 640, H = 400;
        size_t n = (size_t)W * H;
        uint8_t *big = (uint8_t *)malloc(n);
        memset(big, 0, n);
        Hud_Text_SetPanelMode(HUD_PANEL_MODE_CHAT);
        (void)Hud_DrawTextAtPinnedOrigins(big, W, H);
        check(big[HUD_CENTERPRINT_TEXT_Y * W + HUD_CENTERPRINT_TEXT_X * 2] == 1,
              "centerprint origin scales to (140,0) at 640x400");
        check(big[(HUD_CHAT_TEXT_Y * 2) * W + HUD_CHAT_TEXT_X * 2] == 1,
              "chat origin scales to (152,24) at 640x400");
        free(big);
    }

    /* Restore the defaults so no other test inherits the installed font. */
    Hud_Text_SetFont(NULL, 0);
    Hud_Text_SetPanelMode(0);
    Hud_Text_SetMultiplayer(0);
    Hud_Effects_Reset();
}

/*
 * ALT console-edit caret + panel-mode owner seam (SB_DrawChat 28730-28737).
 *
 * The caret DISPLAY math is pinned: glyph 0x5f '_' at x = panel_origin + 5 +
 * edit_col*6, drawn only when blink phase (FUN_004aeb1a -> __cintrindisp2) > 0.5
 * AND the slot being drawn == the ALT write cursor (DAT_00525864). Its three
 * inputs are all seams and none exist in the port:
 *   - edit column DAT_0052580c: driven only by the ALT console-edit overlay
 *     (OVL_KeyResponder case 7 typing, 26890-26891) — not ported;
 *   - blink phase FUN_004aeb1a: a CRT cursor-blink stub — no port equivalent;
 *   - ALT panel owner: DAT_00525658 == 7, modelled as Hud_Text_PanelMode() but
 *     never set to ALT (the T-key -> mode 7 transition is not ported).
 * So the caret is never drawn. This locks the ALT composition: with the ALT panel
 * forced on (the owner the port never sets in production), the draw is exactly the
 * ring with no caret glyph (a caret would add a pixel beyond the ring). The
 * default-owner claim (weapon panel, owner absent) is checked in main() before any
 * setter runs — asserting it here after a SetPanelMode call would only re-test the
 * setter.
 */
static void test_caret_edit_seam(void)
{
    uint8_t *raw, *fb;
    int written;

    /* Precondition: weapon panel (no chat/ALT owner). Not asserted as the default
     * (that is checked in main()); set here so the seam test is self-contained. */
    Hud_Text_SetPanelMode(0);

    /* ALT mode with a ring line: the draw is exactly the ring (2 px), i.e. no
     * caret glyph is emitted (the caret inputs are seams). */
    Hud_Effects_Reset();
    Hud_Text_SetFont(&g_font, 1);
    Hud_Text_SetMultiplayer(1);
    Hud_Text_SetPanelMode(HUD_PANEL_MODE_ALT);
    Hud_Effects_PushAlt("al");                 /* 2 px ring line, 1x1 glyphs */
    fb = raw = fb_alloc();
    written = Hud_DrawAlt(fb, FB_W, FB_H, HUD_ALT_TEXT_X, HUD_ALT_TEXT_Y, &g_font, 1);
    check(written == 2, "ALT ring draws 2 px and no caret glyph (caret seam)");
    check(guard_clean(raw), "ALT caret-seam draw stays in bounds");
    free(raw);

    Hud_Text_SetFont(NULL, 0);
    Hud_Text_SetPanelMode(0);
    Hud_Text_SetMultiplayer(0);
    Hud_Effects_Reset();
}

int main(void)
{
    printf("hud_text_test:\n");

    /* The module default (zero-init) is the weapon panel: no chat/ALT owner, so
     * neither the scroll keys nor the ALT caret are reachable. Checked here, at
     * the very start, before any test calls Hud_Text_SetPanelMode — otherwise it
     * would only re-test the setter (the seam test below). */
    check(Hud_Text_PanelMode() == HUD_PANEL_MODE_WEAPON,
          "panel mode default (zero-init) is the weapon panel");
    check(Hud_Text_PanelMode() != HUD_PANEL_MODE_CHAT &&
          Hud_Text_PanelMode() != HUD_PANEL_MODE_ALT,
          "default owner is neither chat nor ALT");

    make_font();
    test_centerprint_draw();
    test_chat_draw();
    test_alt_draw();
    test_draw_text();
    test_pinned_origins();
    test_caret_edit_seam();
    printf("\nhud_text: %d checks, %d failures — %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
