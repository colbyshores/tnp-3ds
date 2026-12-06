/*
 * hud_text.c — draw the centerprint / chat / ALT rings through the text path.
 *
 * Reads the pinned §7 TEXT rings from hud_effects.c and blits them with Text_Draw.
 * Adds no state and invents no layout beyond a disclosed line-height stack. See
 * hud_text.h for the pinned-vs-seam record.
 */
#include "hud_text.h"

#include "hud_effects.h"

/* A safe line height when a font reports none. */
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
    int n, i, written = 0, lh;

    if (fb == NULL || w <= 0 || h <= 0 || font == NULL)
        return 0;
    n = Hud_Effects_ChatCount();
    lh = hud_line_height(font);
    for (i = 0; i < n; i++) {
        const Hud_ChatLine *line = Hud_Effects_ChatLine(i);
        if (line == NULL)
            continue;
        written += Text_Draw(fb, w, h, x, y + i * lh, line->text, font, ink);
    }
    return written;
}

int Hud_DrawAlt(uint8_t *fb, int w, int h, int x, int y,
                const TextFont *font, int ink)
{
    if (fb == NULL || w <= 0 || h <= 0 || font == NULL)
        return 0;
    if (Hud_Effects_AltCount() <= 0)
        return 0;
    return Text_Draw(fb, w, h, x, y, Hud_Effects_LastAltText(), font, ink);
}
