/*
 * hud_text.h — draw the centerprint / chat / ALT text rings onto an INDEX8 buffer
 * through the lane's existing font/text path (text/text.h Text_Draw).
 *
 * The rings themselves live in hud_effects.c (the pinned §7 TEXT consumer):
 *   centerprint — 5 slots, 23-char cap (FUN_00421150), drop-oldest when full.
 *   chat        — 50 slots, 30-char cap (FUN_0041f340), drop-oldest when full.
 *   alt         — a recorded seam (FUN_0041f400 is a chunked ring not reproduced).
 * This module is the DRAW half: it reads those rings through the public
 * Hud_Effects_* accessors and blits their text with Text_Draw. It adds no state.
 *
 * PINNED: the ring contents, capacities and per-line caps (23 / 30) are enforced by
 * hud_effects.c, so the strings handed to Text_Draw are already bounded. The
 * channel routing that fills them is pinned (decomp 23838-23851).
 *
 * DISCLOSED SEAMS (not invented here):
 *   - Centerprint expiry. Retail FUN_00421150 stores a per-slot time and a
 *     per-frame tick frees a slot when its time reaches 0. hud_effects.c stores the
 *     time verbatim and runs no expiry tick (disclosed in hud_effects.h), so the
 *     ring is pure drop-oldest. Hud_DrawCenterprint therefore draws every surviving
 *     slot; it does NOT model the countdown.
 *   - Chat read window. Retail FUN_0041f340 keeps a read cursor and an 18-entry
 *     (0x12) display window. That read cursor / window is a read-side seam that is
 *     NOT modelled (hud_effects.h), so Hud_DrawChat draws the stored drop-oldest
 *     order, NOT a reconstructed 18-entry retail read window. Do not read the
 *     drawn order as the retail read order.
 *   - ALT. hud_effects.c records only the count and the last requested text/flags
 *     (the chunked ring is not reproduced). Hud_DrawAlt draws that recorded last
 *     text and is a seam marker, not a retail ring slot.
 *
 * Vertical line spacing uses the font's line height (TextFont.lineHeight); the
 * retail per-line pixel positions are not pinned, so stacking is a disclosed port
 * layout, not a recovered one.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The decompiled
 * tnp.exe bodies cited by address are specification only — nothing here is copied
 * from the binary.
 */
#ifndef TNP_HUD_TEXT_H
#define TNP_HUD_TEXT_H

#include <stdint.h>

#include "text/text.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Draw the centerprint ring (oldest -> newest) stacked from (x,y), one line per
 * slot, advancing y by the font line height. Returns pixels written. NULL font or
 * an empty ring writes nothing. Never writes outside [0,w) x [0,h).
 */
int Hud_DrawCenterprint(uint8_t *fb, int w, int h, int x, int y,
                        const TextFont *font, int ink);

/*
 * Draw the chat ring (oldest -> newest) stacked from (x,y). The retail 18-entry
 * read window / read cursor is NOT modelled (seam) — this draws the stored
 * drop-oldest order. Returns pixels written.
 */
int Hud_DrawChat(uint8_t *fb, int w, int h, int x, int y,
                 const TextFont *font, int ink);

/*
 * Draw the recorded ALT seam text (the last channel-2 request) at (x,y). This is a
 * seam marker (the chunked ALT ring is not reproduced), not a retail ring slot.
 * Returns pixels written; nothing if no ALT has been recorded.
 */
int Hud_DrawAlt(uint8_t *fb, int w, int h, int x, int y,
                const TextFont *font, int ink);

#ifdef __cplusplus
}
#endif

#endif /* TNP_HUD_TEXT_H */
