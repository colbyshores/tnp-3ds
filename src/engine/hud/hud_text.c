/*
 * hud_text.c — draw the centerprint / chat / ALT rings through the text path.
 *
 * Reads the pinned §7 TEXT rings from hud_effects.c and blits them with Text_Draw.
 * The chat and ALT draws reproduce the pinned retail display windows (chat:
 * FUN_00420b50 28611-28656 — 19 slots from the read cursor, linear, 6 px per
 * line; ALT: SB_DrawChat 28668-28746 — 19 slots from the read cursor with wrap,
 * 31-byte slots, 6 px per line). Hud_DrawText composes all three at a
 * caller-supplied origin using the pinned intra-panel offsets. Adds no state.
 * See hud_text.h for the pinned-vs-seam record.
 */
#include "hud_text.h"

#include "hud_effects.h"

/* A safe line height when a font reports none (centerprint stack only). */
#define HUD_TEXT_FALLBACK_LINEHEIGHT 8

static int hud_line_height(const TextFont *font)
{
    if (font == NULL || font->lineHeight <= 0)
        return HUD_TEXT_FALLBACK_LINEHEIGHT;
    return font->lineHeight;
}

int Hud_DrawCenterprint(uint8_t *fb, int w, int h, int x, int y,
                        const TextFont *font, int ink)
{
    int n, i, written = 0, lh;

    if (fb == NULL || w <= 0 || h <= 0 || font == NULL)
        return 0;
    n = Hud_Effects_CenterprintCount();
    lh = hud_line_height(font);
    for (i = 0; i < n; i++) {
        const Hud_CenterprintLine *line = Hud_Effects_CenterprintLine(i);
        if (line == NULL)
            continue;
        written += Text_Draw(fb, w, h, x, y + i * lh, line->text, font, ink);
    }
    return written;
}

int Hud_DrawChat(uint8_t *fb, int w, int h, int x, int y,
                 const TextFont *font, int ink)
{
    int n, i, written = 0;

    if (fb == NULL || w <= 0 || h <= 0 || font == NULL)
        return 0;
    /*
     * Retail chat display (FUN_00420b50 28629-28650): 19 slots from the read
     * cursor, linear (no wrap), 6 px per line. Never-written slots hold the
     * retail empty init bytes and draw nothing.
     */
    n = Hud_Effects_ChatWindowCount();
    for (i = 0; i < n; i++) {
        const Hud_ChatLine *line = Hud_Effects_ChatWindowLine(i);
        if (line == NULL || line->text[0] == '\0')
            continue;
        written += Text_Draw(fb, w, h, x, y + i * HUD_TEXT_LINE_PX, line->text, font, ink);
    }
    return written;
}

static int g_alt_multiplayer = 0;
void Hud_Text_SetMultiplayer(int on) { g_alt_multiplayer = on != 0; }

int Hud_DrawAlt(uint8_t *fb, int w, int h, int x, int y,
                const TextFont *font, int ink)
{
    int i, written = 0;
    char slot[HUD_ALT_CHUNK + 1];

    if (fb == NULL || w <= 0 || h <= 0 || font == NULL)
        return 0;
    if (!g_alt_multiplayer)
        return 0;                    /* retail single-player branch; ring suppressed */
    /*
     * Retail ALT display (SB_DrawChat 28707-28740): 19 slots from the read
     * cursor WITH wrap, each slot copied as 31 bytes + NUL, 6 px per line.
     * The blink caret over the console-edit slot (28730-28737) is not ported.
     */
    for (i = 0; i < Hud_Effects_AltWindowCount(); i++) {
        if (!Hud_Effects_AltWindowLine(i, slot, (int)sizeof slot))
            continue;
        if (slot[0] == '\0')
            continue;
        written += Text_Draw(fb, w, h, x, y + i * HUD_TEXT_LINE_PX, slot, font, ink);
    }
    return written;
}

int Hud_DrawText(uint8_t *fb, int w, int h, int x, int y,
                 const TextFont *font, int ink)
{
    int written = 0;

    if (fb == NULL || w <= 0 || h <= 0 || font == NULL)
        return 0;
    written += Hud_DrawCenterprint(fb, w, h, x, y, font, ink);
    written += Hud_DrawChat(fb, w, h, x + HUD_CHAT_TEXT_DX, y + HUD_CHAT_TEXT_DY,
                            font, ink);
    written += Hud_DrawAlt(fb, w, h, x + HUD_ALT_TEXT_DX, y + HUD_ALT_TEXT_DY,
                           font, ink);
    return written;
}
