/*
 * hud_icons_test.c — weapon / item / armor icon SELECTION and the icon draw seam.
 *
 * Builds a NetStatState the way NetStat_Rebuild leaves it (ordered lists + current
 * indices) and checks the selection the pinned statbar callbacks would make. The
 * rebuild itself is owned/tested by net/tests/stat_test.c; this harness owns the
 * HUD-side selection and the draw seam. Self-contained: links hud_icons.c + hud.c
 * only (no NetStat_* call, no libc beyond stdio for reporting).
 */
#include "hud_icons.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

#define FB_W 320
#define FB_H 200
#define FB_N (FB_W * FB_H)
#define GUARD 64

static uint8_t *fb_alloc(void)
{
    uint8_t *p = (uint8_t *)malloc(FB_N + GUARD);
    memset(p, 0, FB_N + GUARD);
    return p;
}
static int guard_clean(const uint8_t *raw)
{
    size_t i;
    for (i = FB_N; i < FB_N + GUARD; i++) if (raw[i] != 0) return 0;
    return 1;
}

/* Populate a NetStatState as NetStat_Rebuild would, from a weapon mask + per-bit
 * ammo + a current bit. */
static void build_weapons(NetStatState *s, uint32_t mask, const int ammo[32],
                          int currentBit)
{
    int i;
    uint32_t bit;
    s->weaponMask = mask;
    s->currentWeaponBit = currentBit;
    for (i = 0; i < 32; i++) s->weaponAmmo[i] = ammo[i];
    s->weaponCount = 0;
    s->currentWeaponIndex = -1;
    for (i = 0, bit = 1u; i < 32; i++, bit <<= 1) {
        if (mask & bit) {
            if (currentBit == i) s->currentWeaponIndex = s->weaponCount;
            s->weaponList[s->weaponCount] = (int)bit;
            s->weaponListAmmo[s->weaponCount] = ammo[i];
            s->weaponCount++;
        }
    }
}

static void build_items(NetStatState *s, uint32_t mask, const int counts[32],
                        int currentBit)
{
    int i;
    uint32_t bit;
    s->itemMask = mask;
    s->currentItemBit = currentBit;
    for (i = 0; i < 32; i++) s->itemCount[i] = counts[i];
    s->itemCount_used = 0;
    s->currentItemIndex = -1;
    for (i = 0, bit = 1u; i < 32; i++, bit <<= 1) {
        if (mask & bit) {
            if (currentBit == i) s->currentItemIndex = s->itemCount_used;
            s->itemList[s->itemCount_used] = (int)bit;
            s->itemListCount[s->itemCount_used] = counts[i];
            s->itemCount_used++;
        }
    }
}

/* ---- weapon selection --------------------------------------------------- */

static void test_weapon_selection(void)
{
    NetStatState s;
    int ammo[32] = {0};
    Hud_WeaponIcon w;

    memset(&s, 0, sizeof s);
    /* weapons on bits 1,3,5; current = bit 3; ammo per bit. */
    ammo[1] = 10; ammo[3] = 42; ammo[5] = 7;
    build_weapons(&s, (1u<<1)|(1u<<3)|(1u<<5), ammo, 3);

    w = Hud_SelectCurrentWeaponIcon(&s);
    check(w.valid == 1, "current weapon selected");
    check(w.bit == (1<<3), "current weapon bit is bit 3");
    check(w.ammo == 42, "current weapon ammo from list");
    check(w.listIndex == 1, "current weapon list index (2nd owned)");

    /* No current weapon. */
    build_weapons(&s, (1u<<1)|(1u<<3), ammo, -1);
    w = Hud_SelectCurrentWeaponIcon(&s);
    check(w.valid == 0 && w.bit == -1 && w.listIndex == -1,
          "no current weapon -> invalid");

    /* NULL state. */
    w = Hud_SelectCurrentWeaponIcon(NULL);
    check(w.valid == 0 && w.bit == -1, "NULL state -> invalid");
}

static void test_weapon_window(void)
{
    NetStatState s;
    int ammo[32] = {0};
    Hud_WeaponIcon rows[HUD_WEAPON_VISIBLE];
    int n, i;

    memset(&s, 0, sizeof s);
    /* eight weapons on bits 0..7, ammo = bit index. */
    for (i = 0; i < 8; i++) ammo[i] = i;
    build_weapons(&s, 0xFFu, ammo, 2);

    n = Hud_VisibleWeaponWindow(&s, 0, rows);
    check(n == HUD_WEAPON_VISIBLE, "six rows visible from scroll 0");
    check(rows[0].bit == 1 && rows[0].ammo == 0, "row0 = bit0");
    check(rows[5].bit == (1<<5) && rows[5].ammo == 5, "row5 = bit5");

    /* scroll to 3 -> rows are bits 3..7 then stop (only 8 owned). */
    n = Hud_VisibleWeaponWindow(&s, 3, rows);
    check(n == 5, "scroll 3 -> 5 rows (8 owned, 6 window)");
    check(rows[0].bit == (1<<3) && rows[4].bit == (1<<7), "scrolled rows are bits 3..7");
    check(rows[0].listIndex == 3, "scrolled row0 absolute list index 3");

    /* negative scroll clamps to 0. */
    n = Hud_VisibleWeaponWindow(&s, -4, rows);
    check(n == HUD_WEAPON_VISIBLE && rows[0].bit == 1, "negative scroll clamps to 0");

    /* fewer than six owned -> only those rows. */
    build_weapons(&s, (1u<<0)|(1u<<1), ammo, 0);
    n = Hud_VisibleWeaponWindow(&s, 0, rows);
    check(n == 2, "two owned -> two rows");
}

/* ---- item selection ----------------------------------------------------- */

static void test_item_selection(void)
{
    NetStatState s;
    int counts[32] = {0};
    Hud_ItemIcon it;

    memset(&s, 0, sizeof s);
    counts[2] = 5; counts[4] = 12;
    build_items(&s, (1u<<2)|(1u<<4), counts, 4);
    it = Hud_SelectCurrentItemIcon(&s);
    check(it.valid == 1 && it.bit == (1<<4) && it.count == 12 && it.listIndex == 1,
          "current item bit/count/listIndex");

    build_items(&s, (1u<<2), counts, -1);
    it = Hud_SelectCurrentItemIcon(&s);
    check(it.valid == 0 && it.bit == -1, "no current item -> invalid");
    it = Hud_SelectCurrentItemIcon(NULL);
    check(it.valid == 0, "NULL item state -> invalid");
}

/* ---- armor rotation ----------------------------------------------------- */

static void test_armor_rotation(void)
{
    NetStatState s;
    Hud_ArmorIcon a;
    int rot;

    memset(&s, 0, sizeof s);

    /* No armor -> invalid (retail "No Armor Information"). */
    s.stat7 = 0;
    rot = 0;
    a = Hud_SelectArmorIcon(&s, &rot);
    check(a.valid == 0 && a.bit == -1 && a.slot == -1, "no armor -> invalid");

    /* Single bit (bit 2): always selects bit 2 regardless of cursor. */
    s.stat7 = (1u<<2);
    rot = 0;
    a = Hud_SelectArmorIcon(&s, &rot);
    check(a.valid == 1 && a.bit == (1<<2) && a.slot == 2, "single bit -> that bit");

    /* Sticky: with bits 1 and 4 owned and cursor on 1, stays on 1. */
    s.stat7 = (1u<<1)|(1u<<4);
    rot = 1;
    a = Hud_SelectArmorIcon(&s, &rot);
    check(a.valid == 1 && a.bit == (1<<1) && rot == 1, "sticky: stays on owned slot");

    /* Advance: cursor on a now-unowned slot moves to the next owned slot. */
    s.stat7 = (1u<<4);          /* bit 1 lost */
    rot = 1;                    /* cursor still on 1 */
    a = Hud_SelectArmorIcon(&s, &rot);
    check(a.valid == 1 && a.bit == (1<<4) && rot == 4,
          "advance to next owned slot when current lost");

    /* High bits above bit 5 are masked out (six DAT_004ee908 entries). */
    s.stat7 = 0xFFFFFFFFu;
    rot = 0;
    a = Hud_SelectArmorIcon(&s, &rot);
    check(a.valid == 1 && a.bit == 1 && a.slot == 0, "high bits masked to six slots");
    s.stat7 = 0xFFFF0000u;      /* only high bits -> masked to 0 */
    rot = 0;
    a = Hud_SelectArmorIcon(&s, &rot);
    check(a.valid == 0, "only high bits -> masked to no armor");

    /* NULL state zeroes the cursor. */
    rot = 3;
    a = Hud_SelectArmorIcon(NULL, &rot);
    check(a.valid == 0 && rot == 0, "NULL armor state -> invalid, cursor reset");
}

/* ---- icon draw seam ----------------------------------------------------- */

static void test_icon_draw(void)
{
    uint8_t *raw, *fb;
    int written;

    /* Placeholder when no frame: a hollow 16x16 box (perimeter). */
    fb = raw = fb_alloc();
    written = Hud_DrawIcon(fb, FB_W, FB_H, 50, 50, NULL, 9);
    check(written > 0, "placeholder icon draws pixels");
    check(fb[50 * FB_W + 50] == 9, "placeholder top-left corner = ink");
    check(fb[(50 + 1) * FB_W + 58] == 0, "placeholder interior stays clear (hollow)");
    check(fb[(50 + 15) * FB_W + 50] == 9, "placeholder bottom edge = ink");
    check(guard_clean(raw), "placeholder draw stays in bounds");
    free(raw);

    /* Real frame: blit a 4x4 glyph (all value 7) through the SFD path. */
    {
        static const uint8_t px[16] = {
            7,7,7,7, 7,0,0,7, 7,0,0,7, 7,7,7,7
        };
        Hud_Glyph g; g.width = 4; g.height = 4; g.pixels = px;
        fb = raw = fb_alloc();
        written = Hud_DrawIcon(fb, FB_W, FB_H, 10, 10, &g, 1);
        check(written == 12, "real frame writes 12 opaque px (centre hollow)");
        check(fb[10 * FB_W + 10] == 7, "real frame uses glyph's own value");
        check(fb[11 * FB_W + 11] == 0, "real frame transparent centre skipped");
        check(guard_clean(raw), "real frame draw stays in bounds");
        free(raw);
    }

    /* Clipping: placeholder off the right edge never writes past the buffer. */
    fb = raw = fb_alloc();
    Hud_DrawIcon(fb, FB_W, FB_H, FB_W - 2, FB_H - 2, NULL, 5);
    check(guard_clean(raw), "off-edge icon draw never writes past the buffer");
    free(raw);
}

int main(void)
{
    printf("hud_icons_test:\n");
    test_weapon_selection();
    test_weapon_window();
    test_item_selection();
    test_armor_rotation();
    test_icon_draw();
    printf("\nhud_icons: %d checks, %d failures — %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
