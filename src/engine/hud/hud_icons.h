/*
 * hud_icons.h — weapon / item / armor ICON SELECTION and the icon DRAW SEAM.
 *
 * WHAT IS PINNED. The statbar's icon callbacks select an inventory key from the
 * client stat record and hand it to a pcode script function that resolves a SEQ
 * animation, then blit the SEQ model as a sprite:
 *   FUN_0041ce50 (pddmid)  — current weapon: key = weaponList[currentWeaponIndex],
 *                            ammo = weaponListAmmo[currentWeaponIndex], then
 *                            FUN_00459280(0,"TranslateWeaponToInvAnim") ->
 *                            SEQ_ModelFromHandle -> FUN_00434a10 (sprite blit).
 *   FUN_0041d090 (weaplist) — a scrolling list of the weapon list, SIX rows visible
 *                            (loop `iVar7 < 0x29`, step 8), each row the same
 *                            TranslateWeaponToInvAnim icon + a "%03d" ammo.
 *   FUN_0041d290 (itemcur)  — current item: key = itemList[currentItemIndex],
 *                            count = itemListCount[currentItemIndex], then
 *                            "TranslateItemToInvAnim".
 *   FUN_0041ff20 (pddarmor) — armor: reads the armor mask (client stat[7] / entity
 *                            +0xb4) and rotates a display slot (DAT_005258c8) over
 *                            the SIX entries of the table DAT_004ee908 (mod 6),
 *                            advancing only when the current entry's mask bit is no
 *                            longer owned; the selected entry's mask is the
 *                            "TranslateArmorToPDDAnim" key. With no owned entry it
 *                            prints "No Armor Information".
 * The SELECTION (which key/slot is chosen from the masks and current indices) is
 * therefore pinned and is what this module reproduces, over the live NetStatState
 * (net/stat.h) that mirrors the same client record.
 *
 * WHAT IS NOT PINNED — THE DRAW SEAM.
 *   - The weapon-list SCROLL-PIN (FUN_0041d090 :25506-25519) is not reproduced;
 *     Hud_VisibleWeaponWindow takes the caller's scrollTop and shows six rows.
 *   - Hud_DrawIcon / Hud_DrawStatShorts are exposed but NOT called by Hud_Draw or
 *     the engine loop yet; a compositor must supply frames/positions.
 *   - The icon FRAMES require the pcode/SEQ lane; there is no static atlas. The icon FRAMES are not a static `.sfd`
 * atlas: retail resolves each frame through the pcode VM (TranslateWeaponToInvAnim
 * / TranslateItemToInvAnim / TranslateArmorToPDDAnim) into a SEQ animation handle
 * and draws the SEQ model. There is no recovered frame-index -> `.sfd`-sheet
 * mapping, and the six armor-entry masks in DAT_004ee908 are not in the exports.
 * So this module exposes the selection and provides Hud_DrawIcon, which blits a
 * caller-supplied `.sfd` frame through the lane's 2-D sprite path (Hud_DrawGlyph)
 * when one is available, and otherwise draws a clearly-marked placeholder box.
 * A later lane that wires the pcode/SEQ icon path supplies the real frame and the
 * seam closes without changing this selection logic.
 *
 * The armor rotation models the six DAT_004ee908 entries as the six low bits of
 * the armor mask (entry i's mask == 1<<i), because the table's mask values are not
 * in the exports; the rotation ALGORITHM (sticky slot, advance only when the owned
 * bit is lost, mod 6) is the pinned retail behaviour. This assumption is disclosed,
 * not asserted as a recovered table.
 *
 * SELF-CONTAINED. Includes only hud.h and net/stat.h (the struct definition only —
 * no NetStat_ function is called, so nothing from the net lane links in). No libc.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The decompiled
 * tnp.exe bodies cited by address are specification only — nothing here is copied
 * from the binary.
 */
#ifndef TNP_HUD_ICONS_H
#define TNP_HUD_ICONS_H

#include <stdint.h>

#include "hud.h"
#include "net/stat.h"

#ifdef __cplusplus
extern "C" {
#endif

/* FUN_0041d090 shows six weapon rows (loop iVar7 < 0x29, step 8). */
#define HUD_WEAPON_VISIBLE 6
/* FUN_0041ff20 rotates over the six DAT_004ee908 armor entries (mod 6). */
#define HUD_ARMOR_SLOTS 6

/* Placeholder icon box size when no real frame is supplied (PORT PLACEHOLDER). */
#define HUD_ICON_PLACEHOLDER_W 16
#define HUD_ICON_PLACEHOLDER_H 16

/* Placeholder box ink index (PORT PLACEHOLDER — arbitrary palette index; the real
 * icon frames carry their own colour, drawn with ink < 0). */
#define HUD_ICON_PLACEHOLDER_INK 13

typedef struct Hud_WeaponIcon {
    int valid;     /* 1 when a weapon is selected */
    int bit;       /* inventory bit (1<<i) — the TranslateWeaponToInvAnim key */
    int ammo;      /* the weapon's ammo (the "%03d" drawn beside the icon) */
    int listIndex; /* index into the ordered weapon list, -1 when none */
} Hud_WeaponIcon;

typedef struct Hud_ItemIcon {
    int valid;     /* 1 when an item is selected */
    int bit;       /* inventory bit (1<<i) — the TranslateItemToInvAnim key */
    int count;     /* the item's count (the "%02d" drawn beside the icon) */
    int listIndex; /* index into the ordered item list, -1 when none */
} Hud_ItemIcon;

typedef struct Hud_ArmorIcon {
    int valid; /* 0 -> retail prints "No Armor Information" */
    int bit;   /* the selected armor-piece bit — the TranslateArmorToPDDAnim key */
    int slot;  /* the rotating display slot (0..5), -1 when none */
} Hud_ArmorIcon;

/*
 * Current weapon icon (FUN_0041ce50). Reads currentWeaponIndex / weaponList /
 * weaponListAmmo. A NULL state or an out-of-range current index yields
 * { valid=0, bit=-1, ammo=0, listIndex=-1 }.
 */
Hud_WeaponIcon Hud_SelectCurrentWeaponIcon(const NetStatState *s);

/*
 * The scrolling weapon list (FUN_0041d090): fill out[0..n) with the six visible
 * rows starting at list index `scrollTop` (clamped to >= 0), stopping at the end
 * of the list. Returns the number of rows filled (0..HUD_WEAPON_VISIBLE). Each
 * row's listIndex is its absolute index into the weapon list, so the caller can
 * mark the current one (listIndex == currentWeaponIndex).
 */
int Hud_VisibleWeaponWindow(const NetStatState *s, int scrollTop,
                            Hud_WeaponIcon out[HUD_WEAPON_VISIBLE]);

/* Current item icon (FUN_0041d290). NULL / out-of-range -> { valid=0, bit=-1 }. */
Hud_ItemIcon Hud_SelectCurrentItemIcon(const NetStatState *s);

/*
 * Armor icon (FUN_0041ff20). `*rotation` is the caller-held display-slot cursor
 * (the retail DAT_005258c8); it is read, advanced to the next owned slot only when
 * the current slot's bit is no longer set, and written back. The armor mask is
 * stat7 masked to the six low bits (the six DAT_004ee908 entries). With no owned
 * bit the result is { valid=0, bit=-1, slot=-1 } (retail "No Armor Information").
 * A NULL `rotation` uses a fresh cursor (always selects the lowest owned bit).
 */
Hud_ArmorIcon Hud_SelectArmorIcon(const NetStatState *s, int *rotation);

/*
 * Draw a selected icon at (x,y). If `frame` is non-NULL with pixels, it is blitted
 * through the lane's 2-D `.sfd` sprite path (Hud_DrawGlyph, index-0 transparent,
 * the glyph's own pixel values). Otherwise the icon frame is not pinned (retail
 * resolves it via the pcode/SEQ Translate* path), so a placeholder box is drawn in
 * `placeholderInk`. Returns pixels written; never writes outside [0,w) x [0,h).
 */
int Hud_DrawIcon(uint8_t *fb, int w, int h, int x, int y,
                 const Hud_Glyph *frame, uint8_t placeholderInk);

/*
 * Draw the placeholder icon box alone (a 1px border in `ink`, hollow interior).
 * Exposed for tests and for a compositor that wants the seam marker explicitly.
 */
int Hud_DrawIconPlaceholder(uint8_t *fb, int w, int h, int x, int y,
                            int ww, int hh, uint8_t ink);

#ifdef __cplusplus
}
#endif

#endif /* TNP_HUD_ICONS_H */
