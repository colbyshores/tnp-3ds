/*
 * hud_text.h — draw the centerprint / chat / ALT text rings onto an INDEX8 buffer
 * through the lane's existing font/text path (text/text.h Text_Draw).
 *
 * The rings themselves live in hud_effects.c (the pinned §7 TEXT consumer):
 *   centerprint — 5 slots, 23-char cap (FUN_00421150), drop-oldest when full.
 *   chat        — 50 slots, 30-char cap (FUN_0041f340) + pinned read cursor /
 *                 display window (see below).
 *   alt         — 50x31 chunked ring (FUN_0041f400) + pinned read cursor /
 *                 19-slot display window (see below).
 * This module is the DRAW half: it reads those rings through the public
 * Hud_Effects_* accessors and blits their text with Text_Draw. Its only own state
 * is the installed font/ink and the PDD panel mode (both injection points, see
 * the seams below).
 *
 * PINNED: the ring contents, capacities and per-line caps (23 / 30) are enforced by
 * hud_effects.c, so the strings handed to Text_Draw are already bounded. The
 * channel routing that fills them is pinned (decomp 23838-23851).
 *
 * The chat and ALT read sides are pinned from the retail display callbacks:
 *   - Chat (FUN_00420b50, decomp 28611-28656): draws 19 slots (0x13) from the
 *     read cursor LINEARLY (slots read..read+18, slots >= 50 skipped, no wrap),
 *     one line per slot advancing y by 6 px (28645), at panel origin +0xc/+0xc
 *     (28628/28641). Hud_DrawChat draws exactly this window via the
 *     Hud_Effects_ChatWindow* accessors — including the retail quirk that the
 *     auto cursor sticks at slot 31 after the ring wraps (hud_effects.h).
 *   - ALT (SB_DrawChat, decomp 28668-28746): draws 19 slots (0x13) from the read
 *     cursor WITH wrap (slot = (read+i) % 50, 28715), each slot as 31 bytes +
 *     NUL, advancing y by 6 px (28738), at panel origin +5/+10 (28706/28726).
 *     Hud_DrawAlt draws this window via Hud_Effects_AltWindow*. The console-edit
 *     caret (28730-28737) is NOT drawn: its display math is pinned (blink phase
 *     > 0.5 and drawn slot == write cursor => glyph 0x5f '_' at x = origin_x + 5
 *     + edit column * 6) but its inputs are seams — the edit column DAT_0052580c
 *     (driven only by the console-edit overlay), the blink rate (FUN_004aeb1a, a
 *     CRT stub), and the ALT panel-mode owner. Disclosed, not invented.
 *
 * PINNED PANEL ORIGINS (320x200 virtual space). The retail text draws receive
 * their (x,y) from the overlay layout, and both overlays used here are pinned:
 *   - centerprint: OVL_Create(&DAT_00525810,0x41,0,0,99) at decomp 25397, draw
 *     func installed at 25434, and that overlay is never repositioned anywhere in
 *     the binary (no OVL_SetPos/OVL_MoveTo on it). Its display adds +5 to x
 *     (29168) and advances y by 8 (29170) => text origin (0x46,0) = (70,0).
 *   - chat / ALT: the pddmid overlay &DAT_005256d8, laid out by SB_LayoutOverlays
 *     (25572-25588). Modes 0..3 take x = the pddleft width = OVL_SetWidth
 *     (&DAT_00525430,0x40) = 64; modes 4..7 take x = (0x140 - 0xc6) - 0x3a = 64
 *     (widths set at 25452 / 25450). Both branches are 64. y = 0 while the
 *     statbar is visible (DAT_0052566c != 0, 25566-25571); otherwise the overlay
 *     is parked at y = -height and OVL_DrawList culls it (0 < height + y).
 *     => chat text (64+12, 0+12) = (76,12), ALT text (64+5, 0+10) = (69,10).
 * Chat and ALT are mutually exclusive modes (6/7) of that SAME panel, so the
 * composition picks one by the panel mode — it never draws both (audit F3).
 *
 * DISCLOSED SEAMS (not invented here):
 *   - Text font installation. Nothing in the port installs a TextFont for the HUD
 *     text layers; Hud_Text_SetFont is the injection point and Hud_DrawTextAtPinnedOrigins
 *     is a no-op until one is set. Retail loads the statbar font during statbar
 *     init; the asset/DR font path is not ported.
 *   - Panel mode. Retail DAT_00525658 is driven by the PDD-open message and the
 *     statbar key cycling (26473/26506); the port's seam delivers PDDOPEN but no
 *     HUD-side mode plumbing exists, so Hud_Text_SetPanelMode is the injection
 *     point and defaults to 0 (SB_Init's value) — i.e. neither chat nor ALT.
 *   - Statbar visibility. Retail parks the panel off-screen when the statbar is
 *     hidden (DAT_0052566c == 0). The port always draws at the visible origin;
 *     there is no statbar-visibility state to consult.
 *   - Centerprint alpha ramp. The retail display fades a line by its remaining
 *     time / total ratio (29152-29167); the port draws with one uniform ink. The
 *     countdown itself IS ported (Hud_Effects_TickCenterprint) but no frame-loop
 *     caller exists yet, so lines persist until something ticks them.
 *   - ALT single-player branch. SB_DrawChat :28693-28704 draws "Chat Not
 *     Available" and never the ring when netgame_isMultiplayer == 0. The port
 *     suppresses the ALT ring by default; Hud_Text_SetMultiplayer(1) enables the
 *     ring draw. The replacement panel text/centering is not invented.
 *   - Chat per-line color. Retail derives the line color from its flags byte;
 *     the port draws with one uniform ink.
 *   - Chat scroll / ALT caret. The chat read-cursor scroll math (OVL_KeyResponder
 *     case 6, 26819-26850) is pinned and lives in Hud_Effects_ChatScroll. The
 *     physical-key mapping is now pinned too, from the retail key-name table in
 *     tnp.exe (.data VA 0x4f0760): 0xad UPARROW / 0xaf DOWNARROW / 0xc7 HOME /
 *     0xc9 PGUP / 0xcf END / 0xd1 PGDN, all exposed by PAL (Input_ChatScrollCode
 *     maps them). The remaining seam is the input-owner / panel-mode gate that
 *     decides when the chat panel owns the keyboard: the port models the
 *     discriminant DAT_00525658 as Hud_Text_PanelMode() but nothing sets it to
 *     chat (the N-key -> mode 6 transition at 26600-26608 is not ported), so the
 *     scroll keys are never routed. The ALT caret (28730-28737) needs the
 *     console-edit overlay's edit column, the CRT blink rate, and the ALT panel-mode
 *     owner — none exist, so the caret is not drawn.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#ifndef TNP_HUD_TEXT_H
#define TNP_HUD_TEXT_H

#include <stdint.h>

#include "text/text.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Pinned retail text metrics. The chat and ALT display callbacks advance y by a
 * fixed 6 px per line (FUN_00420b50:28645, SB_DrawChat:28738) and offset their
 * first line from the overlay panel origin by +0xc/+0xc (chat, 28628/28641) and
 * +5/+10 (ALT, 28706/28726). The panel origins themselves are unpinned.
 */
#define HUD_TEXT_LINE_PX  6   /* pinned: retail chat/ALT line advance */
#define HUD_CHAT_TEXT_DX  12  /* pinned: FUN_00420b50 param_1 + 0xc */
#define HUD_CHAT_TEXT_DY  12  /* pinned: FUN_00420b50 param_2 + 0xc */
#define HUD_ALT_TEXT_DX   5   /* pinned: SB_DrawChat param_1 + 5 */
#define HUD_ALT_TEXT_DY   10  /* pinned: SB_DrawChat param_2 + 10 */

/*
 * Pinned overlay panel origins in the 320x200 virtual space the lane already
 * maps (see hud.h HUD_VIRT_W/H and the header above).
 */
#define HUD_CENTERPRINT_PANEL_X 0x41  /* OVL_Create(&DAT_00525810,0x41,0,...) 25397 */
#define HUD_CENTERPRINT_PANEL_Y 0
#define HUD_PDD_PANEL_X         64    /* SB_LayoutOverlays 25572-25588, modes 0..7 */
#define HUD_PDD_PANEL_Y         0     /* statbar-visible branch, 25566-25571 */

/* Pinned intra-panel offsets for the centerprint display (FUN_004211f0). */
#define HUD_CENTERPRINT_TEXT_DX 5    /* 29168: param_1 + 5 */
#define HUD_CENTERPRINT_TEXT_DY 0    /* 29168: param_2 unchanged */
#define HUD_CENTERPRINT_LINE_PX 8    /* 29170: param_2 += 8 */

/* Absolute pinned text origins (virtual pixels). */
#define HUD_CENTERPRINT_TEXT_X (HUD_CENTERPRINT_PANEL_X + HUD_CENTERPRINT_TEXT_DX) /* 70 */
#define HUD_CENTERPRINT_TEXT_Y (HUD_CENTERPRINT_PANEL_Y + HUD_CENTERPRINT_TEXT_DY)  /* 0 */
#define HUD_CHAT_TEXT_X        (HUD_PDD_PANEL_X + HUD_CHAT_TEXT_DX)                 /* 76 */
#define HUD_CHAT_TEXT_Y        (HUD_PDD_PANEL_Y + HUD_CHAT_TEXT_DY)                 /* 12 */
#define HUD_ALT_TEXT_X         (HUD_PDD_PANEL_X + HUD_ALT_TEXT_DX)                  /* 69 */
#define HUD_ALT_TEXT_Y         (HUD_PDD_PANEL_Y + HUD_ALT_TEXT_DY)                  /* 10 */

/*
 * PDD panel modes — the retail DAT_00525658 values that select which display the
 * pddmid overlay runs (SB_LayoutOverlays switch + the draw-func table). Chat and
 * ALT are modes 6 and 7 of the SAME panel and are never both visible.
 */
#define HUD_PANEL_MODE_WEAPON 0   /* SB_Init's value: weapon PDD panel */
#define HUD_PANEL_MODE_CHAT   6   /* FUN_00420b50 (chat) */
#define HUD_PANEL_MODE_ALT    7   /* SB_DrawChat (ALT) */

/*
 * Install the font + ink the pinned composition draws with. font == NULL (the
 * default) makes Hud_DrawTextAtPinnedOrigins a no-op — the retail statbar font is
 * not loaded by the port, so nothing draws until a coordinator installs one.
 */
void             Hud_Text_SetFont(const TextFont *font, int ink);
const TextFont  *Hud_Text_Font(void);
int              Hud_Text_FontInk(void);

/* The PDD panel mode the composition honours (retail DAT_00525658). Default 0. */
void Hud_Text_SetPanelMode(int mode);
int  Hud_Text_PanelMode(void);

/*
 * Draw the centerprint ring (live slots, oldest -> newest) stacked from (x,y),
 * one line per slot, advancing y by HUD_CENTERPRINT_LINE_PX (pinned, 8 px).
 * Returns pixels written. NULL font or an empty ring writes nothing. Never
 * writes outside [0,w) x [0,h).
 */
int Hud_DrawCenterprint(uint8_t *fb, int w, int h, int x, int y,
                        const TextFont *font, int ink);

/*
 * Draw the chat READ WINDOW at (x,y): the pinned retail display window — 19
 * slots from the read cursor, linear (no wrap), advancing y by HUD_TEXT_LINE_PX.
 * Slots never written draw nothing (retail empty init bytes). Returns pixels
 * written. (x,y) is the text origin; add HUD_CHAT_TEXT_DX/DY for the retail
 * panel-origin-relative position (Hud_DrawText does this).
 */
int Hud_DrawChat(uint8_t *fb, int w, int h, int x, int y,
                 const TextFont *font, int ink);

/*
 * Draw the ALT read window at (x,y): the pinned retail display window — 19
 * slots from the ALT read cursor WITH wrap, each slot 31 bytes + NUL, advancing
 * y by HUD_TEXT_LINE_PX. Empty slots draw nothing. Returns pixels written;
 * nothing if no ALT has been pushed. (x,y) is the text origin; add
 * HUD_ALT_TEXT_DX/DY for the retail panel-relative position (Hud_DrawText).
 */
int Hud_DrawAlt(uint8_t *fb, int w, int h, int x, int y,
                const TextFont *font, int ink);

/* Retail ALT ring drawing only applies in multiplayer; default 0 = the
 * single-player "Chat Not Available" branch, which this port suppresses. */
void Hud_Text_SetMultiplayer(int on);

/*
 * Hud_DrawTextAtPinnedOrigins — the composition Hud_Draw calls every frame. It
 * maps the pinned virtual origins into the (w,h) buffer and draws:
 *   - the centerprint ring at (HUD_CENTERPRINT_TEXT_X, HUD_CENTERPRINT_TEXT_Y);
 *   - the chat read window at (HUD_CHAT_TEXT_X, HUD_CHAT_TEXT_Y) when the panel
 *     mode is HUD_PANEL_MODE_CHAT;
 *   - the ALT read window at (HUD_ALT_TEXT_X, HUD_ALT_TEXT_Y) when the mode is
 *     HUD_PANEL_MODE_ALT (and multiplayer, retail's own gate).
 * Chat and ALT are exclusive because they are modes of one panel. No-op with no
 * font installed. Returns pixels written; never writes outside [0,w) x [0,h).
 */
int Hud_DrawTextAtPinnedOrigins(uint8_t *fb, int w, int h);

/*
 * Hud_DrawText — the caller-origin variant of the same composition, for a
 * consumer that positions the statbar panel itself. Draws the centerprint ring at
 * (x,y), the chat read window at (x + HUD_CHAT_TEXT_DX, y + HUD_CHAT_TEXT_DY) and
 * the ALT read window at (x + HUD_ALT_TEXT_DX, y + HUD_ALT_TEXT_DY), ignoring the
 * panel mode (both chat and ALT draw here, which retail never does — prefer
 * Hud_DrawTextAtPinnedOrigins). Returns pixels written. NULL font or empty rings
 * write nothing; never writes outside [0,w) x [0,h).
 */
int Hud_DrawText(uint8_t *fb, int w, int h, int x, int y,
                 const TextFont *font, int ink);

#ifdef __cplusplus
}
#endif

#endif /* TNP_HUD_TEXT_H */
