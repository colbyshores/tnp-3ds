/* stat_test.c — STATINFO mask reader, clamps, lists and rejects.
 * Provenance: original. */
#include "net/stat.h"

#include <stdio.h>

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

int main(void)
{
    NetStatState s;
    SizeBuf sb;
    uint8_t buf[256];

    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteLong(&sb, 0x1u | 0x2u | 0x4u | 0x20u | 0x40u | 0x80u | 0x8000u |
                       0x1000000u | 0x2000000u | 0x4000000u |
                       0x8000000u | 0x10000000u | 0x20000000u);
    /* Writer order: health, four, flags, 0x80, 0x8000, items, weapons,
     * stat6, stat7. */
    Msg_WriteShort(&sb, 5000);            /* clamp 999 */
    Msg_WriteShort(&sb, -5);              /* clamp 0 */
    Msg_WriteShort(&sb, 3000);            /* clamp 2000 */
    Msg_WriteShort(&sb, 7);
    Msg_WriteShort(&sb, 8);
    Msg_WriteLong(&sb, 0xA5);
    Msg_WriteLong(&sb, 80);               /* stat8[0] */
    Msg_WriteShort(&sb, 16);              /* stat16 */
    Msg_WriteLong(&sb, 0x2u | 0x8u);      /* items 1 and 3 */
    Msg_WriteByte(&sb, 1);                /* current item bit 1 -> list 0 */
    Msg_WriteByte(&sb, 1);
    Msg_WriteShort(&sb, 3);
    Msg_WriteLong(&sb, 0x1u | 0x4u);      /* weapons 0 and 2 */
    Msg_WriteByte(&sb, 2);                /* current weapon bit 2 -> list 1 */
    Msg_WriteByte(&sb, 2);
    Msg_WriteShort(&sb, 42);              /* ammo for weapon bit 2 */
    Msg_WriteLong(&sb, 6);                /* stat6 */
    Msg_WriteLong(&sb, 0x5);              /* stat7/armor: two pieces */

    NetStat_Init(&s);
    Msg_StartRead(&sb);
    check(NetStat_Read(&sb, &s) == 1, "stat packet reads");
    check(s.health == 999, "health clamps to 999");
    check(s.stats[0] == 0 && s.stats[1] == 2000 && s.stats[2] == 7 && s.stats[3] == 8,
          "four stats clamp to 0..2000");
    check(s.flags == 0xA5 && s.stat6 == 6 && s.stat7 == 5, "flags/stat6/stat7");
    check(s.stat8[0] == 80 && s.stat16 == 16, "stat8[0] and stat16");
    check(s.weaponCount == 2 && s.weaponList[0] == 1 && s.weaponList[1] == 4,
          "weapon list from mask");
    check(s.weaponListAmmo[1] == 42 && s.currentWeaponIndex == 1,
          "ammo and current weapon index");
    check(NetStat_CurrentAmmo(&s) == 42, "current ammo helper");
    check(s.itemCount_used == 2 && s.itemListCount[0] == 3 &&
          s.currentItemIndex == 0, "item list and current item");
    check(NetStat_ArmorPieces(&s) == 2, "armor popcount");

    /* Health-only packet leaves lists intact; no clamp bug on negatives. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteLong(&sb, 0x1);
    Msg_WriteShort(&sb, -5);
    Msg_StartRead(&sb);
    check(NetStat_Read(&sb, &s) == 1 && s.health == 0, "negative health clamps to 0");

    /* Out-of-range weapon index is rejected. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteLong(&sb, 0x2000000);
    Msg_WriteByte(&sb, 32);
    Msg_WriteShort(&sb, 1);
    Msg_StartRead(&sb);
    check(NetStat_Read(&sb, &s) == -1, "weapon index 32 rejected");

    /* Truncated. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteLong(&sb, 0x1);
    Msg_StartRead(&sb);
    check(NetStat_Read(&sb, &s) == 0, "truncated health rejected");

    /* A truncated record rolls back instead of half-applying. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteLong(&sb, 0x1u | 0x4u);
    Msg_WriteShort(&sb, 444);
    s.health = 777;
    Msg_StartRead(&sb);
    check(NetStat_Read(&sb, &s) == 0 && s.health == 777,
          "truncated record leaves the state untouched");

    printf("\nstat: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
