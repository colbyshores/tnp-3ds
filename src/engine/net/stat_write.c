/*
 * stat_write.c — see stat_write.h. The wire order, mask bits and widths are the
 * pinned writer FUN_0047b850 @ 0x47b850 (decomp 107886-107944); the entity ->
 * field mapping is reused from net/stat_live.c (NetStat_SnapshotFromPlayer)
 * rather than duplicated here.
 *
 * Provenance: spec-derived (GPL v2 posture), see stat_write.h.
 */
#include "net/stat_write.h"

#include "net/stat_live.h"

/* Mask bits, exactly as the retail writer sets them (uVar8 in FUN_0047b850). */
#define SBIT_HEALTH     0x00000001u
#define SBIT_STATS      0x00000002u
#define SBIT_FLAGS      0x00000004u
#define SBIT_STAT8_0    0x00000080u
#define SBIT_STAT16     0x00008000u
#define SBIT_ITEM_MASK  0x08000000u
#define SBIT_ITEM_CUR   0x20000000u
#define SBIT_ITEM_COUNT 0x10000000u
#define SBIT_WEAP_MASK  0x01000000u
#define SBIT_WEAP_CUR   0x04000000u
#define SBIT_WEAP_AMMO  0x02000000u
#define SBIT_STAT6      0x00000020u
#define SBIT_STAT7      0x00000040u

/* Wire width of each field group, used for the fit check before writing. */
static int delta_width(uint32_t mask)
{
    int n = 1 + 4;                       /* type byte + mask long */
    if (mask & SBIT_HEALTH)    n += 2;
    if (mask & SBIT_STATS)     n += 8;
    if (mask & SBIT_FLAGS)     n += 4;
    if (mask & SBIT_STAT8_0)   n += 4;
    if (mask & SBIT_STAT16)    n += 2;
    if (mask & SBIT_ITEM_MASK) n += 4;
    if (mask & SBIT_ITEM_CUR)  n += 1;
    if (mask & SBIT_ITEM_COUNT) n += 3;
    if (mask & SBIT_WEAP_MASK) n += 4;
    if (mask & SBIT_WEAP_CUR)  n += 1;
    if (mask & SBIT_WEAP_AMMO) n += 3;
    if (mask & SBIT_STAT6)     n += 4;
    if (mask & SBIT_STAT7)     n += 4;
    return n;
}

/* Lowest set bit index among the per-bit arrays that differ (retail streams one
 * count/ammo per message; see the header for the lowest-index deviation). */
static int first_changed(const int *cur, const int *prev, uint32_t cur_mask)
{
    int i;
    /* Only bits still present are count changes. A removed bit is carried by
     * the mask alone; retail does not stream a zero count for it. */
    for (i = 0; i < NET_STAT_BITS; i++)
        if ((cur_mask & (1u << i)) && cur[i] != prev[i])
            return i;
    return -1;
}

int NetStat_WriteDelta(SizeBuf *sb, NetStatState *prev,
                       const EntityPool *pool, int playerSlot)
{
    NetStatState cur;
    uint32_t mask = 0;
    int itemIdx = -1, weapIdx = -1;
    int need, i;

    if (sb == NULL || prev == NULL || pool == NULL)
        return -1;
    if (playerSlot < 0 || playerSlot >= ENTITY_MAX_SLOTS)
        return -1;

    NetStat_SnapshotFromPlayer(&cur, pool, playerSlot);

    if (cur.health != prev->health)
        mask |= SBIT_HEALTH;
    for (i = 0; i < 4; i++)
        if (cur.stats[i] != prev->stats[i]) { mask |= SBIT_STATS; break; }
    if (cur.flags != prev->flags)
        mask |= SBIT_FLAGS;
    if (cur.stat8[0] != prev->stat8[0])
        mask |= SBIT_STAT8_0;
    if (cur.stat16 != prev->stat16)
        mask |= SBIT_STAT16;
    if (cur.itemMask != prev->itemMask)
        mask |= SBIT_ITEM_MASK;
    if (cur.currentItemBit >= 0 && cur.currentItemBit != prev->currentItemBit)
        mask |= SBIT_ITEM_CUR;
    itemIdx = first_changed(cur.itemCount, prev->itemCount, cur.itemMask);
    if (itemIdx >= 0)
        mask |= SBIT_ITEM_COUNT;
    if (cur.weaponMask != prev->weaponMask)
        mask |= SBIT_WEAP_MASK;
    if (cur.currentWeaponBit >= 0 && cur.currentWeaponBit != prev->currentWeaponBit)
        mask |= SBIT_WEAP_CUR;
    weapIdx = first_changed(cur.weaponAmmo, prev->weaponAmmo, cur.weaponMask);
    if (weapIdx >= 0)
        mask |= SBIT_WEAP_AMMO;
    if (cur.stat6 != prev->stat6)
        mask |= SBIT_STAT6;
    if (cur.stat7 != prev->stat7)
        mask |= SBIT_STAT7;

    if (mask == 0)
        return 0;                        /* retail sends no message at all */

    need = delta_width(mask);
    if (sb->len + need > sb->cap)
        return -1;                       /* leave sb untouched on a short buffer */

    /* Writer order is FUN_0047b850's (decomp 107888-107944). */
    Msg_WriteByte(sb, 0x27);
    Msg_WriteLong(sb, (int32_t)mask);
    if (mask & SBIT_HEALTH)
        Msg_WriteShort(sb, cur.health);
    if (mask & SBIT_STATS)
        for (i = 0; i < 4; i++)
            Msg_WriteShort(sb, cur.stats[i]);
    if (mask & SBIT_FLAGS)
        Msg_WriteLong(sb, (int32_t)cur.flags);
    if (mask & SBIT_STAT8_0)
        Msg_WriteLong(sb, cur.stat8[0]);
    if (mask & SBIT_STAT16)
        Msg_WriteShort(sb, cur.stat16);
    if (mask & SBIT_ITEM_MASK)
        Msg_WriteLong(sb, (int32_t)cur.itemMask);
    if (mask & SBIT_ITEM_CUR)
        Msg_WriteByte(sb, cur.currentItemBit);
    if (mask & SBIT_ITEM_COUNT) {
        Msg_WriteByte(sb, itemIdx);
        Msg_WriteShort(sb, cur.itemCount[itemIdx]);
    }
    if (mask & SBIT_WEAP_MASK)
        Msg_WriteLong(sb, (int32_t)cur.weaponMask);
    if (mask & SBIT_WEAP_CUR)
        Msg_WriteByte(sb, cur.currentWeaponBit);
    if (mask & SBIT_WEAP_AMMO) {
        Msg_WriteByte(sb, weapIdx);
        Msg_WriteShort(sb, cur.weaponAmmo[weapIdx]);
    }
    if (mask & SBIT_STAT6)
        Msg_WriteLong(sb, cur.stat6);
    if (mask & SBIT_STAT7)
        Msg_WriteLong(sb, cur.stat7);

    /* Update prev exactly for what was sent (retail records each emitted field
     * in its previous record; unsent counts/ammo stay pending for the next
     * message). */
    if (mask & SBIT_HEALTH)
        prev->health = cur.health;
    if (mask & SBIT_STATS)
        for (i = 0; i < 4; i++)
            prev->stats[i] = cur.stats[i];
    if (mask & SBIT_FLAGS)
        prev->flags = cur.flags;
    if (mask & SBIT_STAT8_0)
        prev->stat8[0] = cur.stat8[0];
    if (mask & SBIT_STAT16)
        prev->stat16 = cur.stat16;
    if (mask & SBIT_ITEM_MASK)
        prev->itemMask = cur.itemMask;
    if (mask & SBIT_ITEM_CUR)
        prev->currentItemBit = cur.currentItemBit;
    if (mask & SBIT_ITEM_COUNT)
        prev->itemCount[itemIdx] = cur.itemCount[itemIdx];
    if (mask & SBIT_WEAP_MASK)
        prev->weaponMask = cur.weaponMask;
    if (mask & SBIT_WEAP_CUR)
        prev->currentWeaponBit = cur.currentWeaponBit;
    if (mask & SBIT_WEAP_AMMO)
        prev->weaponAmmo[weapIdx] = cur.weaponAmmo[weapIdx];
    if (mask & SBIT_STAT6)
        prev->stat6 = cur.stat6;
    if (mask & SBIT_STAT7)
        prev->stat7 = cur.stat7;

    return need;
}
