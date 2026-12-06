/*
 * hud_icons.c — weapon / item / armor icon selection and the icon draw seam.
 *
 * Reproduces the SELECTION logic of the pinned statbar icon callbacks
 * (FUN_0041ce50 / FUN_0041d090 / FUN_0041d290 / FUN_0041ff20) over the live
 * NetStatState, and provides the draw seam (a real `.sfd` frame when supplied,
 * else a disclosed placeholder). See hud_icons.h for the full evidence record and
 * the pinned-vs-seam split. Self-contained: no libc, no NetStat_* call.
 */
#include "hud_icons.h"

Hud_WeaponIcon Hud_SelectCurrentWeaponIcon(const NetStatState *s)
{
    Hud_WeaponIcon r;
    r.valid = 0;
    r.bit = -1;
    r.ammo = 0;
    r.listIndex = -1;

    if (s == NULL)
        return r;
    if (s->currentWeaponIndex < 0 || s->currentWeaponIndex >= s->weaponCount)
        return r;

    r.valid = 1;
    r.listIndex = s->currentWeaponIndex;
    r.bit = s->weaponList[s->currentWeaponIndex];
    r.ammo = s->weaponListAmmo[s->currentWeaponIndex];
    return r;
}

int Hud_VisibleWeaponWindow(const NetStatState *s, int scrollTop,
                            Hud_WeaponIcon out[HUD_WEAPON_VISIBLE])
{
    int i, n = 0;

    if (s == NULL || out == NULL)
        return 0;
    if (scrollTop < 0)
        scrollTop = 0;

    for (i = 0; i < HUD_WEAPON_VISIBLE; i++) {
        int li = scrollTop + i;
        if (li >= s->weaponCount)
            break;
        out[n].valid = 1;
        out[n].listIndex = li;
        out[n].bit = s->weaponList[li];
        out[n].ammo = s->weaponListAmmo[li];
        n++;
    }
    return n;
}

Hud_ItemIcon Hud_SelectCurrentItemIcon(const NetStatState *s)
{
    Hud_ItemIcon r;
    r.valid = 0;
    r.bit = -1;
    r.count = 0;
    r.listIndex = -1;

    if (s == NULL)
        return r;
    if (s->currentItemIndex < 0 || s->currentItemIndex >= s->itemCount_used)
        return r;

    r.valid = 1;
    r.listIndex = s->currentItemIndex;
    r.bit = s->itemList[s->currentItemIndex];
    r.count = s->itemListCount[s->currentItemIndex];
    return r;
}

Hud_ArmorIcon Hud_SelectArmorIcon(const NetStatState *s, int *rotation)
{
    Hud_ArmorIcon r;
    uint32_t mask;
    int slot, i;

    r.valid = 0;
    r.bit = -1;
    r.slot = -1;

    if (s == NULL) {
        if (rotation != NULL)
            *rotation = 0;
        return r;
    }

    /* Retail tests the six DAT_004ee908 entries against the armor mask; the entry
     * masks are not in the exports, so entry i is modelled as bit i (disclosed). */
    mask = (uint32_t)s->stat7 & 0x3fu;

    slot = (rotation != NULL) ? *rotation : 0;
    if (slot < 0 || slot >= HUD_ARMOR_SLOTS)
        slot = 0;

    /* Sticky rotation: advance only when the current slot's bit is no longer
     * owned, cycling at most once around the six slots (FUN_0041ff20). */
    if (mask != 0 && (mask & (1u << slot)) == 0) {
        for (i = 0; i < HUD_ARMOR_SLOTS; i++) {
            slot = (slot + 1) % HUD_ARMOR_SLOTS;
            if (mask & (1u << slot))
                break;
        }
    }
    if (rotation != NULL)
        *rotation = slot;

    if (mask & (1u << slot)) {
        r.valid = 1;
        r.bit = (int)(1u << slot);
        r.slot = slot;
    }
    return r;
}

int Hud_DrawIconPlaceholder(uint8_t *fb, int w, int h, int x, int y,
                            int ww, int hh, uint8_t ink)
{
    int r, c, written = 0;

    if (fb == NULL || w <= 0 || h <= 0 || ww <= 0 || hh <= 0)
        return 0;
    for (r = 0; r < hh; r++) {
        int py = y + r;
        if (py < 0 || py >= h)
            continue;
        for (c = 0; c < ww; c++) {
            int px = x + c;
            int edge = (r == 0 || r == hh - 1 || c == 0 || c == ww - 1);
            if (px < 0 || px >= w)
                continue;
            if (edge) {
                fb[(size_t)py * (size_t)w + (size_t)px] = ink;
                written++;
            }
        }
    }
    return written;
}

int Hud_DrawIcon(uint8_t *fb, int w, int h, int x, int y,
                 const Hud_Glyph *frame, uint8_t placeholderInk)
{
    if (fb == NULL || w <= 0 || h <= 0)
        return 0;
    if (frame != NULL && frame->pixels != NULL &&
        frame->width > 0 && frame->height > 0) {
        /* Real `.sfd` frame: blit through the lane's 2-D sprite path, using the
         * glyph's own pixel values (the retail icon frames carry their colour). */
        return Hud_DrawGlyph(fb, w, h, x, y, frame, -1);
    }
    /* Frame not pinned (pcode/SEQ Translate* path): disclosed placeholder box. */
    return Hud_DrawIconPlaceholder(fb, w, h, x, y,
                                   HUD_ICON_PLACEHOLDER_W, HUD_ICON_PLACEHOLDER_H,
                                   placeholderInk);
}
