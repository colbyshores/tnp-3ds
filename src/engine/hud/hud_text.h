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
 * Hud_Effects_* accessors and blits their text with Text_Draw. It adds no state.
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
 *     caret (blink phase, edit column DAT_0052580c, 28730-28737) is NOT ported —
 *     console input state, disclosed.
 *
 * DISCLOSED SEAMS (not invented here):
 *   - Centerprint expiry. Retail FUN_00421150 stores a per-slot time and a
 *     per-frame tick frees a slot when its time reaches 0. hud_effects.c stores the
 *     time verbatim and runs no expiry tick (disclosed in hud_effects.h), so the
 *     ring is pure drop-oldest. Hud_DrawCenterprint therefore draws every surviving
 *     slot; it does NOT model the countdown. Its stacking uses the font line
 *     height (the retail centerprint display consumer is untraced).
 *   - Panel origins. The retail chat/ALT callbacks receive their (x,y) from the
 *     overlay layout (SB_LayoutOverlays), whose values are NOT pinned
 *     (hud/README.md §3). Hud_Draw therefore does NOT call the text draws:
 *     Hud_DrawText is the disclosed reachable entry — the caller supplies the
 *     statbar text origin and the lane applies only the pinned intra-panel
 *     offsets (+0xc/+0xc chat, +5/+10 ALT). Chat and ALT are mutually exclusive
 *     modes (6/7) of the SAME overlay panel; the single caller-supplied origin
 *     is the disclosed seam, the offsets are not.
 *   - ALT single-player branch. SB_DrawChat :28693-28704 draws "Chat Not
 *     Available" and never the ring when netgame_isMultiplayer == 0. The port
 *     suppresses the ALT ring by default; Hud_Text_SetMultiplayer(1) enables the
 *     ring draw. The replacement panel text/centering is not invented.
 *   - Chat per-line color. Retail derives the line color from its flags byte;
 *     the port draws with one uniform ink.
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
 * Draw the centerprint ring (oldest -> newest) stacked from (x,y), one line per
 * slot, advancing y by the font line height. Returns pixels written. NULL font or
 * an empty ring writes nothing. Never writes outside [0,w) x [0,h).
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
 * Hud_DrawText — the composition entry that makes all three text draws
 * reachable from one call at a caller-supplied statbar text origin (x,y).
 * Draws the centerprint ring at (x,y), the chat read window at
 * (x + HUD_CHAT_TEXT_DX, y + HUD_CHAT_TEXT_DY) and the ALT read window at
 * (x + HUD_ALT_TEXT_DX, y + HUD_ALT_TEXT_DY). The intra-panel offsets and line
 * advance are pinned; the origin is not (retail overlay origins unpinned, see
 * the header), which is why Hud_Draw does not call this — the coordinator wires
 * it once the overlay layout is pinned. Returns pixels written. NULL font or
 * empty rings write nothing; never writes outside [0,w) x [0,h).
 */
int Hud_DrawText(uint8_t *fb, int w, int h, int x, int y,
                 const TextFont *font, int ink);

#ifdef __cplusplus
}
#endif

#endif /* TNP_HUD_TEXT_H */
