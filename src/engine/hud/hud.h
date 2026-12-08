/*
 * hud.h — Take No Prisoners (Vampire engine) HUD / status-bar lane, Phase 3 C11.
 *
 * WHAT THE HUD ACTUALLY IS (pinned). The in-level status bar is the engine's
 * STATBAR overlay system, NOT a single composition function and NOT a Quake-style
 * `.bar` script (no `.bar` file ships anywhere in the tree). It is nine overlays
 * created in SB_Init (0x41c1e0) — `statbar\pddmid.sfd`, `pddleft.sfd`,
 * `pddright.sfd`, `weapcur.sfd` x2, `weaplist.sfd`, `itemcur.sfd` x2,
 * `itemlist.sfd` — laid out in a 320x200 VIRTUAL coordinate space
 * (SB_LayoutOverlays(0x140, 200)) and drawn by OVL_DrawList (0x44d030) in the
 * "Before Blit" phase AFTER R_RenderFrame (menu-ui.md §7, §9, §11).
 *
 * The numeric fields are formatted with CRT sprintf ("%03d" for health/ammo,
 * "%02d" for item counts) and drawn with DR_DrawFont (0x438f10) using dedicated
 * `.sfd` digit sheets loaded in SB_LoadGraphics (0x41bfb0): `fonts\hlthfnt.sfd`
 * (health), `fonts\wepnfnt.sfd` / `wepnfnt2.sfd` (weapon/ammo), `fonts\itemfnt.sfd`
 * (items), `fonts\pdfntgrn.sfd` / `pdfntred.sfd` / `pdfntdul.sfd` (generic
 * green/red/dull). HLTHFNT.SFD is 10 frames of 6x7 (digits 0-9), indexed by
 * `char - '0'` (formats/sfd.md §4). The panel art is `statbar\pieces.sfd` plus the
 * per-panel `pdd*.sfd` sheets.
 *
 * IMPORTANT CORRECTION carried into this lane: renderer.md §11 labels
 * FUN_0048bd30 ("HUD_ComposeFrame") as the "2-D HUD/status composition pass".
 * The decompiled body (tnp_decompiled.c:123261+) is a particle / dynamic-light /
 * effect TICK — it walks a record list and calls FX_EmitParticle /
 * FX_DispatchEffect; it draws no text and no statbar. The status bar is the
 * statbar overlay system above. See hud/README.md.
 *
 * WHAT THIS LANE IS, AND IS NOT.
 *   IN  — a platform-free INDEX8 status-bar compositor: a labelled placeholder
 *         panel background and the three numeric fields (health / ammo / armor)
 *         drawn with a built-in placeholder digit font, plus an optional path to
 *         install the REAL `.sfd` digit glyphs (decompressed by the caller) and
 *         the real panel art once the coordinator wires it after the world render.
 *         Hud_Draw also composes the lane's text layers (hud_text.h) at their
 *         PINNED overlay origins — centerprint, and chat or ALT by PDD panel mode
 *         — which is a no-op until a TextFont is installed. hud.c itself stays
 *         PAL/libc-free; the text half pulls only text/text.h.
 *   OUT — the overlay manager (ovl_man), the PDD string tables, the health colour
 *         ramp. The icon animation, frame anchors, statbar origins and the
 *         six-row weapon tables are now recovered (hud_frames.c/hud_glyphs.c).
 *
 * SELF-CONTAINED. hud.c includes only <stdint.h>/<stddef.h>: no PAL, no libc, no
 * other engine module. It writes into a caller-owned INDEX8 buffer and borrows any
 * glyph blob the caller supplies. The coordinator calls Hud_Draw(fb,w,h,&state)
 * after the world pass; this lane edits no other lane.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only — nothing here
 * is copied from the binary.
 */
#ifndef TNP_HUD_H
#define TNP_HUD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Pinned virtual coordinate space                                     */
/* ------------------------------------------------------------------ */

/*
 * The statbar lays out in a 320x200 virtual space (SB_LayoutOverlays is called
 * with 0x140, 200 — menu-ui.md §9) and is scaled to the render resolution by the
 * overlay clip rects (1/320, 1/200). Hud_Draw maps its layout constants from this
 * space to the caller's (w,h); at w=320,h=200 the map is the identity.
 */
#define HUD_VIRT_W 320
#define HUD_VIRT_H 200

/* ------------------------------------------------------------------ */
/* Field layout (VIRTUAL coords) — PORT DECISION                       */
/* ------------------------------------------------------------------ */
/*
 * The original reads the numeric-field positions from static tables
 * (DAT_004ef070/074/078/07c for the weapon/health fields, DAT_004ef0b8/0bc for
 * items) offset by each overlay's screen position, which SB_LayoutOverlays
 * computes from the panel content sizes. Those table VALUES are not present in
 * the available Ghidra exports (data_symbols.txt carries no values for them), so
 * the exact pixel positions are NOT pinned. The constants below are read off the
 * reference frame (research/reference/frames/paired_company_t120s.png: health red
 * lower-left, ammo green upper-left, armor green upper-right) and are a PORT
 * DECISION, not a recovered layout. See hud/README.md "Open".
 */
#define HUD_PANEL_LEFT_X   2
#define HUD_PANEL_LEFT_Y   2
#define HUD_PANEL_LEFT_W   64
#define HUD_PANEL_LEFT_H   44
#define HUD_PANEL_RIGHT_X  (HUD_VIRT_W - 66)
#define HUD_PANEL_RIGHT_Y  2
#define HUD_PANEL_RIGHT_W  64
#define HUD_PANEL_RIGHT_H  44

#define HUD_AMMO_X   40   /* green, %03d, upper-left panel  */
#define HUD_AMMO_Y   6
#define HUD_HEALTH_X 6    /* red,   %03d, lower-left panel  */
#define HUD_HEALTH_Y 26
#define HUD_ARMOR_X  286  /* green, %03d, upper-right panel */
#define HUD_ARMOR_Y  6

/* ------------------------------------------------------------------ */
/* Icon-frame origins (VIRTUAL coords) — DERIVED, not invented         */
/* ------------------------------------------------------------------ */
/*
 * The three single-icon statbar callbacks are each the draw func of one overlay,
 * and OVL_DrawList calls a draw func with that overlay's screen position, which
 * SB_LayoutOverlays (0x41c940) computes from the per-panel content sizes that
 * SB_Init pins via OVL_SetContentSize (tnp_decompiled.c:25417-25425). At the
 * default panel mode (DAT_00525658 == 0) with the statbar visible
 * (DAT_0052566c != 0) those positions are:
 *
 *   weapon  FUN_0041ce50 on the `weapcur` overlay (DAT_005257b8):
 *           OVL_SetPos(DAT_005257b8, 0, 0)                       -> (0, 0)
 *   item    FUN_0041d290 on the `itemcur` overlay (DAT_00525760):
 *           OVL_SetPos(DAT_00525760, 0x140 - width, 0), width = 0x3c -> (260, 0)
 *   armor   FUN_0041ff20 on the `pddmid` overlay (DAT_005256d8):
 *           OVL_SetPos(DAT_005256d8, DAT_00525438, 0), pddleft width = 0x40 -> (64, 0)
 *
 * These are the overlay origins the retail callbacks receive as (param_1,param_2);
 * they are derived from the pinned content sizes + the pinned layout arithmetic,
 * NOT read off a reference frame. The retail blitter (DR_DrawResource 0x434a10)
 * additionally offsets the sprite by the `.sfd` frame's own originX/originY
 * anchor; Hud_Glyph carries those fields and Hud_DrawGlyph subtracts them. The
 * six-row weapon list (FUN_0041d090) is drawn by Hud_DrawWeaponList with the
 * recovered DAT_004ee700/ef088/ef1f0 tables. Its visibility is pinned to the
 * console command `sb_toggle1` (FUN_0041d9b0); the port models that with the
 * Hud_WeaplistVisible flag + Hud_WeaplistDrawer seam below, which Hud_Draw drives
 * at the pinned origin. What is still absent is the retail statbar OVL system the
 * command flips (the overlay move/clip), so the drawer is only live once a
 * consumer installs it (Hud_Icons_Connect).
 */
#define HUD_ICON_WEAPON_X 0
#define HUD_ICON_WEAPON_Y 0
#define HUD_ICON_ITEM_X   260   /* 0x140 - 0x3c (overlay +0x08 width) */
#define HUD_ICON_ITEM_Y   0
#define HUD_ICON_ARMOR_X  64    /* 0x40 (pddleft content width)         */
#define HUD_ICON_ARMOR_Y  0

/*
 * The six-row weapon list (the `weaplist` overlay DAT_00525608, draw func
 * TranslateWeaponToInvAnim2 = FUN_0041d090) is positioned by SB_LayoutOverlays
 * (0x41c940, tnp_decompiled.c:25554-25559):
 *
 *   OVL_SetPos(DAT_00525608, 0, iVar1)
 *     iVar1 = DAT_005257c4            when the list is visible (DAT_00525668 != 0)
 *     iVar1 = DAT_005257c4 - DAT_00525614  when hidden (moved off the top)
 *
 * The X origin is the literal 0 in that call — PINNED. The Y origin is
 * DAT_005257c4 = the `weapcur` overlay (DAT_005257b8) height field (+0x0c), which
 * OVL_Create fills from the loaded `statbar\weapcur.sfd` frame-0 height. That
 * exact pixel value is not in the exports, so — exactly as the single-icon origins
 * above are derived from the pinned content sizes rather than read off a frame —
 * the Y is the `weapcur` frame-0 height (67x38), i.e. the list sits directly
 * under the 38-px weapon icon: (0, 38). The 0x40x0x24 OVL_SetContentSize is the
 * clip height used by the overlay, not this origin. This is a disclosed
 * derivation at the same tier as HUD_ICON_*, not an invented pixel. The console `sb_toggle1` (FUN_0041d9b0) flips
 * DAT_00525668 and OVL_MoveTo's the overlay on/off; the port models that with
 * Hud_ToggleWeaplist + the Hud_WeaplistDrawer seam below.
 */
#define HUD_WEAPLIST_X 0    /* pinned literal (SB_LayoutOverlays OVL_SetPos x) */
#define HUD_WEAPLIST_Y 38   /* weapcur 67x38 frame height (retail OVL layout)  */
_Static_assert(HUD_WEAPLIST_Y == 38, "weaplist origin below the 38-px weapcur");

/*
 * Placeholder palette indices for the built-in font ink and the placeholder
 * panels. These are ARBITRARY indices, not recovered VAMPIRE.PAL colours — the
 * real HUD bakes colour into the `.sfd` glyph pixels (pdfntred = red digits,
 * pdfntgrn = green digits), so when a real font is installed the ink is set to -1
 * ("use the glyph's own pixel value"). PORT DECISION.
 */
#define HUD_INK_HEALTH_PLACEHOLDER 13
#define HUD_INK_AMMO_PLACEHOLDER   25
#define HUD_PANEL_BORDER_PLACEHOLDER 8
#define HUD_PANEL_FILL_PLACEHOLDER   2

/* ------------------------------------------------------------------ */
/* Records                                                             */
/* ------------------------------------------------------------------ */

/*
 * The HUD state the coordinator hands in after the world pass. In the original
 * these come from the player-state record at DAT_005258c0: health is *DAT_005258c0
 * (offset 0), ammo is the current weapon's ammo (weapon index at +0x79, ammo at
 * +0x7b), drawn with "%03d". weaponIndex is reserved for the weapon-slot art (not
 * drawn this slice); -1 means none.
 */
typedef struct Hud_State {
    int health;       /* drawn "%03d" (red)   */
    int ammo;         /* drawn "%03d" (green) */
    int armor;        /* drawn "%03d" (green); port placeholder = armor-bit count */
    int armorMask;    /* entity +0xb4 armor-equipment mask (retail draws icons) */
    int weaponIndex;  /* current weapon +0x58 key, -1 = none  */
    /*
     * The four stat shorts (client stat[1..4], entity +0xf4/f8/fc/0x100, clamped
     * 0..2000 by CL_StatInfo 0x41b220). PINNED as STATE (values + clamp);
     * FUN_0041d290:25632-25662 reads all four and blits a presence icon per
     * positive stat, but no native callback draws them as numeric fields, so the
     * numeric on-screen layout is NOT pinned. They are carried for
     * Hud_DrawStatShorts at a DISCLOSED placeholder layout; Hud_Draw does not
     * read them.
     */
    int stats[4];
} Hud_State;

/*
 * One glyph: a tight bitmap, row-major, stride == width, index 0 transparent
 * (formats/sfd.md §1.4: TRANSPARENT_COLOR 0, blitter `if (*px != 0)`).
 *
 * originX/originY are the `.sfd` frame's signed anchor (formats/sfd.md §1.5,
 * spritedef_t fields +4/+6). The retail blitter DR_Blit (FUN_00434510) places the
 * frame's top-left at `(drawX - originX, drawY - originY)` — the anchor is
 * SUBTRACTED from the draw position (confirmed: `screen_x = drawX - p[2]`,
 * `screen_y = drawY - p[3]`; 1955/6730 shipped frames carry a negative origin).
 * Hud_DrawGlyph applies this anchor; the digit-text path (Hud_DrawDigits) does
 * not (its glyphs carry origin 0), so the pinned digit layout is unchanged.
 */
typedef struct Hud_Glyph {
    int             width;
    int             height;
    const uint8_t  *pixels;   /* width*height, 0 = transparent */
    int             originX;  /* signed frame anchor, subtracted from the draw x */
    int             originY;  /* signed frame anchor, subtracted from the draw y */
} Hud_Glyph;

/*
 * A digit font: glyphs for '0'..'9' and a per-digit horizontal advance. For the
 * real `.sfd` sheets the advance is the glyph frame width (DR_DrawFont reads the
 * advance from the frame header width — formats/sfd.md §3, textures.md §545).
 */
typedef struct Hud_DigitFont {
    Hud_Glyph digits[10];
    int       advance;
} Hud_DigitFont;

/*
 * Built-in placeholder digit font: 3x5 monospace digits, ink drawn from the style
 * ink index. Clearly a PORT DECISION — it is not the game's font. The real font is
 * installed with Hud_DigitFontFromSFD + Hud_SetStyle.
 */
extern const Hud_DigitFont HUD_BUILTIN_DIGITS;

/*
 * Draw style. font == NULL selects HUD_BUILTIN_DIGITS. An ink value < 0 means
 * "write the glyph's own pixel value" (the real coloured `.sfd` fonts); an ink
 * value >= 0 paints every non-transparent glyph pixel with that index.
 */
typedef struct Hud_Style {
    const Hud_DigitFont *font;
    int      inkHealth;
    int      inkAmmo;
    int      inkArmor;
    uint8_t  panelBorder;
    uint8_t  panelFill;
} Hud_Style;

/* Install a style (NULL restores the built-in default). Copies the struct. */
void Hud_SetStyle(const Hud_Style *style);

/* The active style (never NULL). */
const Hud_Style *Hud_GetStyle(void);

/* ------------------------------------------------------------------ */
/* Drawing                                                             */
/* ------------------------------------------------------------------ */

/*
 * Hud_Draw — compose the status bar into an INDEX8 buffer.
 *
 *   fb   caller-owned w*h bytes, stride w (the same buffer the world pass drew
 *        into; this is an overlay, it does not clear).
 *   w,h  framebuffer size. Layout constants are mapped from the 320x200 virtual
 *        space to (w,h); at 320x200 the map is the identity.
 *   st   the state to display. NULL is a no-op.
 *
 * Draws the placeholder panels then the three numeric fields. Never writes
 * outside [0,w) x [0,h). Returns nothing; use Hud_DrawDigits for a pixel count.
 */
void Hud_Draw(uint8_t *fb, int w, int h, const Hud_State *st);

/*
 * Icon-drawer seam. The weapon/item/armor icon frames are resolved through the
 * pcode/SEQ lane (hud_frames.c), which is NOT platform-free, so hud.c cannot call
 * it directly (that would drag pcode/SEQ/sprite into the platform-free compositor
 * and its selftest). Instead hud.c holds a function pointer; Hud_Draw calls it
 * after the placeholder panels and before the digit fields (the retail order in
 * each icon callback is icon-then-digits). The consumer installs the drawer with
 * Hud_InstallIconDrawer — the engine wiring lives in hud_frames.c
 * (Hud_Icons_Connect), which is outside the platform-free compositor.
 *
 * The drawer returns pixels written and must never write outside [0,w) x [0,h).
 * A NULL drawer (the default) makes Hud_Draw's icon pass a no-op, so the
 * compositor's output is unchanged until a drawer is installed.
 */
typedef int (*Hud_IconDrawer)(uint8_t *fb, int w, int h, const Hud_State *st);

/* Install the icon drawer (NULL removes it). Copies the pointer only. */
void Hud_InstallIconDrawer(Hud_IconDrawer drawer);

/* The installed drawer (NULL when none). */
Hud_IconDrawer Hud_GetIconDrawer(void);

/* ------------------------------------------------------------------ */
/* Weapon-list visibility + draw seam                                  */
/* ------------------------------------------------------------------ */

/*
 * The `weaplist` overlay visibility flag — the port's analogue of retail
 * DAT_00525668. Retail defaults it to 0 in SB_Init (tnp_decompiled.c:25345) and
 * the console command `sb_toggle1` (FUN_0041d9b0, registered by SB_LoadGraphics
 * at 25288) flips it and OVL_MoveTo's the overlay on/off screen. The port has no
 * statbar OVL system, so the flag is modelled directly and Hud_Draw consults it:
 * when set, the installed Hud_WeaplistDrawer is called at the pinned origin.
 *
 *   Hud_WeaplistVisible()   -> 1 when shown, 0 when hidden (default 0).
 *   Hud_SetWeaplistVisible(v) -> set explicitly (nonzero = shown).
 *   Hud_ToggleWeaplist()    -> flip (the sb_toggle1 semantics: shown<->hidden).
 */
int  Hud_WeaplistVisible(void);
void Hud_SetWeaplistVisible(int visible);
void Hud_ToggleWeaplist(void);

/*
 * Weapon-list draw seam. The six-row list (Hud_DrawWeaponList, hud_frames.h) is
 * NOT platform-free — it resolves each row's icon through the pcode/SEQ lane — so
 * hud.c cannot call it directly (that would drag pcode/SEQ/sprite into the
 * platform-free compositor and its selftest), exactly the reason for the
 * Hud_IconDrawer seam above. hud.c holds a function pointer instead; Hud_Draw
 * calls it with the pinned overlay origin (HUD_WEAPLIST_X/Y, virtual coords) only
 * when the list is visible. The consumer installs the drawer with
 * Hud_InstallWeaplistDrawer — the engine wiring lives in hud_frames.c
 * (Hud_Icons_Connect), which is outside the platform-free compositor.
 *
 * The drawer receives the overlay origin in the 320x200 virtual space (it maps to
 * (w,h) itself, as Hud_DrawIcons does) and returns pixels written; it must never
 * write outside [0,w) x [0,h). A NULL drawer (the default) makes Hud_Draw's
 * weapon-list pass a no-op, so the compositor's output is unchanged until one is
 * installed.
 */
typedef int (*Hud_WeaplistDrawer)(uint8_t *fb, int w, int h,
                                  int overlay_x, int overlay_y);

/* Install the weapon-list drawer (NULL removes it). Copies the pointer only. */
void Hud_InstallWeaplistDrawer(Hud_WeaplistDrawer drawer);

/* The installed drawer (NULL when none). */
Hud_WeaplistDrawer Hud_GetWeaplistDrawer(void);

/*
 * Hud_DrawDigits — draw one integer as decimal digits at (x,y) in framebuffer
 * pixels, zero-padded to at least minDigits (the "%03d" the statbar uses). A
 * negative value is clamped to 0. Returns the number of pixels written.
 *
 *   font  glyph set; NULL is treated as HUD_BUILTIN_DIGITS.
 *   ink   >=0 paints every glyph pixel with that index; <0 writes the glyph's own
 *         pixel value (real coloured font).
 */
int Hud_DrawDigits(uint8_t *fb, int w, int h, int x, int y,
                   int value, int minDigits,
                   const Hud_DigitFont *font, int ink);

/*
 * Hud_DrawGlyph — blit one glyph/frame with its anchor at (x,y). This is the lane's
 * 2-D `.sfd` sprite path: index 0 is transparent (formats/sfd.md §1.4), `ink >= 0`
 * paints every opaque pixel with `ink`, `ink < 0` writes the glyph's own pixel value
 * (a real coloured `.sfd` frame). The frame's originX/originY anchor is applied: the
 * top-left lands at `(x - originX, y - originY)`, matching the retail blitter
 * DR_Blit (FUN_00434510). Out-of-bounds pixels are skipped, so a glyph may hang off
 * any edge (clipping preserved). Returns pixels written. Exposed so the icon layer
 * (hud_icons.c) can blit a supplied `.sfd` frame through the same path.
 */
int Hud_DrawGlyph(uint8_t *fb, int w, int h, int x, int y,
                  const Hud_Glyph *glyph, int ink);

/*
 * Hud_DrawStatShorts — draw the four stat shorts (st->stats[0..3]) as four
 * left-to-right decimal fields starting at (x,y), each advancing by a fixed
 * column width. LAYOUT IS A PORT PLACEHOLDER: the four shorts are pinned as
 * STATE (client stat[1..4], clamped 0..2000) but no native statbar callback draws
 * them (they are surfaced through the pcode/PDD module path in retail), so there
 * is no recovered pixel layout. This is the "expose them for the compositor with
 * a disclosed layout" branch — Hud_Draw does NOT call it. `font` NULL selects
 * HUD_BUILTIN_DIGITS; `ink < 0` uses the glyph's own value. Returns pixels
 * written. Never writes outside [0,w) x [0,h).
 */
int Hud_DrawStatShorts(uint8_t *fb, int w, int h, int x, int y,
                       const Hud_State *st, const Hud_DigitFont *font, int ink);

/*
 * Hud_DigitFontFromSFD — parse an UNCOMPRESSED `.sfd` digit sheet (the form the
 * resource layer hands back after RLE-decompressing fonts\hlthfnt.sfd) into a
 * Hud_DigitFont for digits '0'..'9'. ZERO-COPY: out->digits[].pixels borrow
 * `blob`; the caller must keep it alive. firstChar is the sheet's first glyph
 * ('0' for the digit-only statbar fonts). Returns 1 on success, 0 if the blob is
 * too small, the frame table is malformed, or it does not contain '0'..'9'.
 *
 * The container rules are formats/sfd.md §1/§5: {int32 frameCount; int32
 * frameOffset[count]; frames}, each frame {int16 w,h,originX,originY; byte
 * pixels[w*h]}, offsets absolute-from-blob-start.
 */
int Hud_DigitFontFromSFD(const void *blob, size_t size,
                         Hud_DigitFont *out, int firstChar);

#ifdef __cplusplus
}
#endif

#endif /* TNP_HUD_H */
