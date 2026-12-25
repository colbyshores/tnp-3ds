/*
 * hud_statbar.h — the in-level status bar drawn with its own art (cl_stat.c).
 *
 * The bar is a set of overlays in a 320x200 virtual space (SB_Init 0x41c1e0,
 * SB_LayoutOverlays 0x41c940, OVL_DrawList 0x44d030). With the PDD closed the
 * visible ones, in draw order (OVL_Create priority), are
 *
 *   0x69 weaplist   (0, 38)     statbar\weaplist.sfd   sb_toggle1
 *   0x6a weapcur    (0, 0)      statbar\weapcur.sfd    draw func 0x41ce50
 *   0x6b itemlist   (260, 38)   statbar\itemlist.sfd   sb_toggle2
 *   0x6c itemcur    (260, 0)    statbar\itemcur.sfd    draw func 0x41d290
 *
 * Each overlay blits its sheet's frame 0 and then calls its draw function. Every
 * field position below is a .data table entry (0x4ee6f8.., 0x4ef068.., 0x4ef0b8..)
 * and every width/colour comes from the disassembly of those functions.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_HUD_STATBAR_H
#define TNP_HUD_STATBAR_H

#include <stdint.h>

#include "hud_frames.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HUD_ITEMLIST_X 260  /* 0x140 - 0x3c */
#define HUD_ITEMLIST_Y 38   /* itemcur frame-0 height */

/* `scripts` + `provide` resolve weapon/item pictures; `provide` also loads the
 * sheets, asked for by complete resource path in Hud_IconFrame.sfd. Returns 1 when
 * the bar was drawn, 0 (nothing written) when the art or the player state is
 * missing, so the caller can fall back to the placeholder panel. */
int Hud_DrawStatbar(uint8_t *fb, int w, int h, const NetStatState *stat,
                    const struct PcodeObject *scripts,
                    Hud_IconGlyphProvider provide, void *user);

/* The item list overlay flag (retail DAT_005256d4, console `sb_toggle2` 0x41da70). */
int  Hud_ItemlistVisible(void);
void Hud_ToggleItemlist(void);

/* The new-message lamp: client stat byte +0x14, set when a note arrives (0x420ef0)
 * and cleared when the PDD shows it. It blinks at 1 Hz on the level clock. */
void Hud_SetMessageLamp(int on, float levelTime);
int  Hud_MessageLamp(void);               /* 1 while it is lit; it blinks */

#ifdef __cplusplus
}
#endif
#endif /* TNP_HUD_STATBAR_H */
