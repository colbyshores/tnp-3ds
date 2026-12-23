/* hud_statbar_test.c — status-bar layout against the pinned .data positions.
 *
 * Every sheet is a 1x1 frame whose pixel names it, so a pixel's value proves both
 * which art was drawn and where. The Translate* service is stubbed: a picture's key
 * comes back as its frame.
 *
 * Provenance: original.
 */
#include "hud_statbar.h"

#include "hud_icons.h"
#include "render/sprite/sprite.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 320
#define H 200
enum { WEAPCUR, WEAPLIST, ITEMCUR, ITEMLIST, PIECES, F_HEALTH, F_AMMO, F_LIST, F_ITEM, ARMOUR };

static int     checks, failures, g_have_art = 1;
static uint8_t g_px[256];
static uint8_t fb[W * H + 64];

static void check(int ok, const char *what)
{
    checks++;
    if (!ok) failures++;
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
}

int Hud_ResolveIconFrame(const struct PcodeObject *scripts, const char *service, int key,
                         Hud_IconFrame *out)
{
    (void)scripts;
    memset(out, 0, sizeof *out);
    out->valid = 1;
    out->sheet = strcmp(service, HUD_ICON_SVC_WEAPON) == 0 ? 0 : 1;
    out->sfdFrameIndex = key;
    return 1;
}

/* art: 16 * sheet + frame + 1; pictures: 0xf0 + key (weapon), 0xf8 + key (item) */
static int provide(void *user, const Hud_IconFrame *f, Hud_Glyph *out)
{
    int v = f->sheet >= SPRITE_SHEET_EXTRA
          ? 16 * (f->sheet - SPRITE_SHEET_EXTRA) + f->sfdFrameIndex + 1
          : (f->sheet == 0 ? 0xf0 : 0xf8) + f->sfdFrameIndex;
    (void)user;
    if (!g_have_art)
        return 1;
    memset(out, 0, sizeof *out);
    g_px[v] = (uint8_t)v;
    out->pixels = &g_px[v];
    out->width = out->height = 1;
    return 0;
}

static int at(int x, int y) { return fb[y * W + x]; }
static int art(int sheet, int frame) { return 16 * sheet + frame + 1; }

static int draw(const NetStatState *s)
{
    memset(fb, 0, sizeof fb);
    return Hud_DrawStatbar(fb, W, H, s, NULL, provide, NULL);
}

int main(void)
{
    NetStatState s;
    int          i, n;

    memset(&s, 0, sizeof s);
    s.health = 599;
    s.stats[0] = 200; s.stats[1] = 1;       /* full gauge x1 px; shown but empty gauge */
    s.weaponCount = 2; s.currentWeaponIndex = 1;
    s.weaponList[0] = 1; s.weaponList[1] = 2;
    s.weaponListAmmo[0] = 5; s.weaponListAmmo[1] = 22;
    s.itemCount_used = 1; s.currentItemIndex = 0;
    s.itemList[0] = 1; s.itemListCount[0] = 60;

    printf("hud_statbar: layout\n");
    check(draw(&s) == 1, "drawn");
    check(at(0, 0) == art(WEAPCUR, 0) && at(260, 0) == art(ITEMCUR, 0), "panel origins");
    check(at(30, 8) == 0xf2 && at(303, 9) == 0xf9, "weapon and item pictures");
    check(at(35, 17) == art(F_AMMO, 0) && at(42, 17) == art(F_AMMO, 2) &&
          at(49, 17) == art(F_AMMO, 2), "ammo 022, 7 apart");
    check(at(6, 22) == art(F_HEALTH, 5) && at(13, 22) == art(F_HEALTH, 9) &&
          at(20, 22) == art(F_HEALTH, 9), "health 599");
    check(at(267, 4) == art(F_ITEM, 6) && at(275, 4) == art(F_ITEM, 0), "item count 60");
    for (n = 0; at(6 + n, 30) == 0x8c; n++) ;
    check(n == 31 && at(6, 31) == 0x8c && at(6, 32) == 0, "health bar 31x2 at 599");
    check(at(265, 22) == art(ARMOUR, 0) && at(278, 22) == art(ARMOUR + 1, 0) &&
          at(291, 22) == 0 && at(304, 22) == 0, "armour icons only for owned kinds");
    check(at(266, 33) == 0x8c && at(267, 33) == 0 && at(279, 33) == 0, "armour gauges");
    check(at(0, 38) == 0 && at(260, 38) == 0, "lists hidden by default");

    s.health = 999; s.stats[3] = 2000; s.weaponListAmmo[1] = -1;
    draw(&s);
    check(at(56, 30) == 0x8c && at(57, 30) == 0, "full health is 51 wide");
    check(at(314, 33) == 0x8c && at(315, 33) == 0, "full armour is 10 wide");
    check(at(35, 17) == 0 && at(42, 17) == art(F_AMMO, 0) && at(49, 17) == art(F_AMMO, 1),
          "negative count: the sign takes a column and draws nothing");

    printf("hud_statbar: lists and lamp\n");
    Hud_SetWeaplistVisible(1);
    Hud_ToggleItemlist();
    draw(&s);
    check(at(0, 38) == art(WEAPLIST, 0) && at(260, 39) == 0, "weapon list panel");
    check(at(1, 38 + 18) == 0xe9 && at(59, 38 + 34) == 0xe9 && at(60, 38 + 20) == 0,
          "current weapon row highlighted");
    check(at(30, 38 + 8) == 0xf1 && at(30, 38 + 26) == 0xf2, "weapon rows");
    check(at(56, 38 + 11) == art(F_LIST, 5), "row ammo");
    check(at(288, 38 + 21) == 0xe9 && at(303, 38 + 29) == 0xf9, "item row");
    Hud_ToggleItemlist();
    Hud_SetWeaplistVisible(0);

    Hud_SetMessageLamp(1, 3.75f); draw(&s);
    check(at(61, 2) == art(PIECES, 0), "message lamp on in the second half second");
    Hud_SetMessageLamp(1, 3.25f); draw(&s);
    check(at(61, 2) == 0, "and off in the first");
    Hud_SetMessageLamp(0, 3.75f); draw(&s);
    check(at(61, 2) == 0, "no message, no lamp");

    printf("hud_statbar: missing art and other sizes\n");
    g_have_art = 0;
    check(draw(&s) == 0, "no art: reports it");
    for (i = 0; i < (int)sizeof fb && fb[i] == 0; i++) ;
    check(i == (int)sizeof fb, "and draws nothing");
    g_have_art = 1;
    check(Hud_DrawStatbar(fb, W, H, NULL, NULL, provide, NULL) == 0, "no player: 0");
    memset(fb, 0, sizeof fb);
    Hud_DrawStatbar(fb, 160, 100, &s, NULL, provide, NULL);
    for (i = 160 * 100; i < (int)sizeof fb && fb[i] == 0; i++) ;
    check(i == (int)sizeof fb && fb[15 * 160 + 3] == 0x8c, "half size stays in bounds and scales");

    printf("\nhud_statbar: %d checks, %d failures — %s\n", checks, failures,
           failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
