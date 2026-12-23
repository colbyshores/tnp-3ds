/*
 * hud_text.c — draw the centerprint / chat / ALT rings through the text path.
 *
 * Reads the pinned §7 TEXT rings from hud_effects.c and blits them with Text_Draw.
 * The chat and ALT draws reproduce the pinned retail display windows (chat:
 * FUN_00420b50 28611-28656 — 19 slots from the read cursor, linear, 6 px per
 * line; ALT: SB_DrawChat 28668-28746 — 19 slots from the read cursor with wrap,
 * 31-byte slots, 6 px per line), and the centerprint draw uses the pinned 8 px
 * advance from FUN_004211f0:29170. Hud_DrawTextAtPinnedOrigins composes them at
 * the pinned overlay origins and is what Hud_Draw calls; Hud_DrawText is the
 * caller-origin variant. State is limited to the installed font/ink and the PDD
 * panel mode. See hud_text.h for the pinned-vs-seam record.
 *
 * Provenance: spec-derived (GPL v2 posture), see hud_text.h.
 */
#include "hud_text.h"

#include "hud.h"
#include "hud_effects.h"

/* Virtual->buffer mapping, identical to hud.c's (the origins are virtual). */
static int hud_text_sx(int v, int w) { return (int)((long)v * w / HUD_VIRT_W); }
static int hud_text_sy(int v, int h) { return (int)((long)v * h / HUD_VIRT_H); }

static const TextFont *g_text_font;
static int             g_text_ink;
static int             g_panel_mode;   /* retail DAT_00525658 */

void Hud_Text_SetFont(const TextFont *font, int ink)
{
    g_text_font = font;
    g_text_ink  = ink;
}

const TextFont *Hud_Text_Font(void) { return g_text_font; }
int Hud_Text_FontInk(void)          { return g_text_ink; }

void Hud_Text_SetPanelMode(int mode) { g_panel_mode = mode; }
int  Hud_Text_PanelMode(void)        { return g_panel_mode; }

int Hud_DrawCenterprint(uint8_t *fb, int w, int h, int x, int y,
                        const TextFont *font, int ink)
{
    int n, i, written = 0;

    if (fb == NULL || w <= 0 || h <= 0 || font == NULL)
        return 0;
    /*
     * Retail display (FUN_004211f0 29148-29171): walk the slots, draw those whose
     * time is > 0 at (x, y) and advance y by 8 — the count/line accessors already
     * filter to the live slots. The remaining-time alpha ramp (29152-29167) is
     * not ported; the line is drawn in the caller's uniform ink.
     */
    n = Hud_Effects_CenterprintCount();
    for (i = 0; i < n; i++) {
        const Hud_CenterprintLine *line = Hud_Effects_CenterprintLine(i);
        if (line == NULL)
            continue;
        written += Text_Draw(fb, w, h, x, y + i * HUD_CENTERPRINT_LINE_PX,
                             line->text, font, ink);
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

int Hud_DrawTextAtPinnedOrigins(uint8_t *fb, int w, int h)
{
    int written = 0;

    if (fb == NULL || w <= 0 || h <= 0 || g_text_font == NULL)
        return 0;

    /* Centerprint: its own overlay, always in the retail draw list. */
    written += Hud_DrawCenterprint(fb, w, h,
                                   hud_text_sx(HUD_CENTERPRINT_TEXT_X, w),
                                   hud_text_sy(HUD_CENTERPRINT_TEXT_Y, h),
                                   g_text_font, g_text_ink);

    /* Chat and ALT are modes 6/7 of the one pddmid panel — never both. */
    if (g_panel_mode == HUD_PANEL_MODE_CHAT) {
        written += Hud_DrawChat(fb, w, h,
                                hud_text_sx(HUD_CHAT_TEXT_X, w),
                                hud_text_sy(HUD_CHAT_TEXT_Y, h),
                                g_text_font, g_text_ink);
    } else if (g_panel_mode == HUD_PANEL_MODE_ALT) {
        written += Hud_DrawAlt(fb, w, h,
                               hud_text_sx(HUD_ALT_TEXT_X, w),
                               hud_text_sy(HUD_ALT_TEXT_Y, h),
                               g_text_font, g_text_ink);
    }
    return written;
}
