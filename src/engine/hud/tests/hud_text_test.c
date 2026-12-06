/*
 * hud_text_test.c — draw the centerprint / chat / ALT rings through the text path.
 *
 * Builds a minimal TextFont (1x1 glyphs, fixed line height) so the number of
 * pixels and the rows written are predictable, fills the hud_effects rings via the
 * pinned router, and checks the draw. The ring caps (23 / 30) and drop-oldest order
 * are owned by hud_effects.c (tested in hud_effects_test.c); this harness owns the
 * draw and the disclosed seams (no centerprint expiry, no chat read window).
 *
 * Links hud_text.c + hud_effects.c + text.c; text.c's Resource_* references are
 * stubbed below (the test never calls Text_FontLoad).
 */
#include "hud_text.h"

#include "hud_effects.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Stubs for text.c's resource references (Text_FontLoad path is never exercised). */
int  Resource_LoadFile(const char *name, void **out, size_t *len)
{ (void)name; (void)out; (void)len; return -1; }
void Resource_Free(void *buf) { (void)buf; }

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

/* ---- centerprint draw + expiry seam ------------------------------------- */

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
    check(fb[28 * FB_W + 100] == 1, "centerprint line1 at y+lineHeight");
    check(guard_clean(raw), "centerprint draw stays in bounds");
    free(raw);

    /* Expiry seam: lines persist (no countdown) until overwritten drop-oldest. */
    Hud_Effects_Reset();
    {
        int i; char tag[4];
        for (i = 0; i < 7; i++) {
            tag[0] = (char)('A' + i); tag[1] = '\0';
            Hud_Effects_PushCenterprint(tag, 9.0f, 0);
        }
    }
    check(Hud_Effects_CenterprintCount() == HUD_CENTERPRINT_SLOTS,
          "centerprint ring capped at 5 (no expiry frees slots)");
    fb = raw = fb_alloc();
    written = Hud_DrawCenterprint(fb, FB_W, FB_H, 100, 20, &g_font, 1);
    check(written == 5, "centerprint draws the 5 surviving slots");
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

/* ---- chat draw + cap ---------------------------------------------------- */

static void test_chat_draw(void)
{
    uint8_t *raw, *fb;
    char big[64];
    int i, written;

    for (i = 0; i < 63; i++) big[i] = (char)('a' + (i % 26));
    big[63] = '\0';

    Hud_Effects_Reset();
    Hud_Effects_PushChat("hello", 0);
    fb = raw = fb_alloc();
    written = Hud_DrawChat(fb, FB_W, FB_H, 5, 5, &g_font, 1);
    check(written == 5, "chat draws the line (5 px)");
    free(raw);

    /* Cap seam: a >30-char line is truncated to 30 by the ring before draw. */
    Hud_Effects_Reset();
    Hud_Effects_PushChat(big, 0);
    fb = raw = fb_alloc();
    written = Hud_DrawChat(fb, FB_W, FB_H, 5, 5, &g_font, 1);
    check(written == HUD_CHAT_CAP, "chat line truncated to 30-char cap before draw");
    check(guard_clean(raw), "chat draw stays in bounds");
    free(raw);

    /* Read-window seam: many lines draw the stored drop-oldest order (no 18-cap). */
    Hud_Effects_Reset();
    for (i = 0; i < 25; i++) Hud_Effects_PushChat("ab", 0);
    fb = raw = fb_alloc();
    written = Hud_DrawChat(fb, FB_W, FB_H, 5, 5, &g_font, 1);
    /* 25 lines * 2 chars = 50 px (the 18-entry window is NOT applied). */
    check(written == 50, "chat draws all stored lines (18-window seam not applied)");
    free(raw);
}

/* ---- ALT seam ----------------------------------------------------------- */

static void test_alt_draw(void)
{
    uint8_t *raw, *fb;
    int written;

    Hud_Effects_Reset();
    fb = raw = fb_alloc();
    check(Hud_DrawAlt(fb, FB_W, FB_H, 10, 10, &g_font, 1) == 0,
          "no ALT recorded -> nothing drawn");
    free(raw);

    Hud_Effects_RouteText(NET_TEXT_CHANNEL_CENTER_ALT, "altmsg", 1.0f, 0);
    fb = raw = fb_alloc();
    written = Hud_DrawAlt(fb, FB_W, FB_H, 10, 10, &g_font, 1);
    check(written == 6, "ALT seam draws the recorded last text (6 px)");
    check(fb[10 * FB_W + 10] == 1, "ALT text drawn at (x,y)");
    check(guard_clean(raw), "ALT draw stays in bounds");
    free(raw);
}

int main(void)
{
    printf("hud_text_test:\n");
    make_font();
    test_centerprint_draw();
    test_chat_draw();
    test_alt_draw();
    printf("\nhud_text: %d checks, %d failures — %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
