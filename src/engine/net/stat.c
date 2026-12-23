/*
 * stat.c — CL_StatInfo wire reader (netcode.md §7.1 type 0x27).
 *
 * Provenance: spec-derived (GPL v2 posture), see stat.h.
 */
#include "net/stat.h"

#include <string.h>

static int clampv(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static int popcount32(uint32_t v)
{
    int n = 0;
    while (v != 0) { v &= v - 1u; n++; }
    return n;
}

void NetStat_Init(NetStatState *s)
{
    if (s == NULL)
        return;
    memset(s, 0, sizeof *s);
    s->currentWeaponBit = -1;
    s->currentItemBit   = -1;
    s->currentWeaponIndex = -1;
    s->currentItemIndex   = -1;
}

void NetStat_Rebuild(NetStatState *s)
{
    int i;
    uint32_t bit;

    s->weaponCount = 0;
    s->itemCount_used = 0;
    s->currentWeaponIndex = -1;
    s->currentItemIndex = -1;

    for (i = 0, bit = 1u; i < NET_STAT_BITS; i++, bit <<= 1) {
        if (s->weaponMask & bit) {
            if (s->currentWeaponBit == i)
                s->currentWeaponIndex = s->weaponCount;
            s->weaponList[s->weaponCount] = (int)bit;
            s->weaponListAmmo[s->weaponCount] = s->weaponAmmo[i];
            s->weaponCount++;
        }
        if (s->itemMask & bit) {
            if (s->currentItemBit == i)
                s->currentItemIndex = s->itemCount_used;
            s->itemList[s->itemCount_used] = (int)bit;
            s->itemListCount[s->itemCount_used] = s->itemCount[i];
            s->itemCount_used++;
        }
    }
}

int NetStat_Read(SizeBuf *sb, NetStatState *s)
{
    NetStatState tmp;
    NetStatState *out = s;
    uint32_t mask;
    int i;

    if (sb == NULL || s == NULL)
        return 0;
    tmp = *s;                           /* commit only after a complete read */
    s = &tmp;
    mask = (uint32_t)Msg_ReadLong(sb);
    if (sb->underread)
        return 0;

    /* Wire order is the writer's (FUN_0047b850), which is also the retail
     * reader's branch order. */
    if (mask & 0x1u)
        s->health = clampv((int)(int16_t)Msg_ReadShort(sb), 0, 999);
    if (mask & 0x2u)
        for (i = 0; i < 4; i++)
            s->stats[i] = clampv((int)(int16_t)Msg_ReadShort(sb), 0, 2000);
    if (mask & 0x4u)
        s->flags = (uint32_t)Msg_ReadLong(sb);
    for (i = 0; i < 8; i++)
        if (mask & (0x80u << i))
            s->stat8[i] = (int)Msg_ReadLong(sb);
    if (mask & 0x8000u)
        s->stat16 = (int)(int16_t)Msg_ReadShort(sb);

    if (mask & 0x8000000u) s->itemMask = (uint32_t)Msg_ReadLong(sb);
    if (mask & 0x20000000u) s->currentItemBit = Msg_ReadByte(sb);
    if (mask & 0x10000000u) {
        int idx = Msg_ReadByte(sb);
        int v   = (int)(int16_t)Msg_ReadShort(sb);
        if (idx < 0 || idx >= NET_STAT_BITS)
            return -1;
        s->itemCount[idx] = v;
    }
    if (mask & 0x1000000u) s->weaponMask = (uint32_t)Msg_ReadLong(sb);
    if (mask & 0x4000000u) s->currentWeaponBit = Msg_ReadByte(sb);
    if (mask & 0x2000000u) {
        int idx = Msg_ReadByte(sb);
        int v   = (int)(int16_t)Msg_ReadShort(sb);
        if (idx < 0 || idx >= NET_STAT_BITS)
            return -1;
        s->weaponAmmo[idx] = v;
    }
    if (mask & 0x20u) s->stat6 = (int)Msg_ReadLong(sb);
    if (mask & 0x40u) s->stat7 = (int)Msg_ReadLong(sb);

    if (sb->underread)
        return 0;
    NetStat_Rebuild(s);
    *out = tmp;
    return 1;
}

int NetStat_CurrentAmmo(const NetStatState *s)
{
    if (s == NULL || s->currentWeaponIndex < 0 ||
        s->currentWeaponIndex >= s->weaponCount)
        return 0;
    return s->weaponListAmmo[s->currentWeaponIndex];
}

int NetStat_ArmorPieces(const NetStatState *s)
{
    return s == NULL ? 0 : popcount32((uint32_t)s->stat7);
}
