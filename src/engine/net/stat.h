/*
 * stat.h — STATINFO client state (netcode.md §7.1 type 0x27).
 *
 * The layout is pinned by CL_StatInfo @ 0x41b220 (decomp 24334-24500) and the
 * writer FUN_0047b850 @ 0x47b850: a mask long, then fields in this order:
 *   0x1  short health (clamped 0..999)
 *   0x2  four shorts (clamped 0..2000)
 *   0x4  long flags
 *   0x80..0x4000 eight longs (stat8..stat15)
 *   0x8000 short stat16
 *   0x8000000 long item mask
 *   0x20000000 byte current item bit
 *   0x10000000 byte index + short item count
 *   0x1000000 long weapon mask
 *   0x4000000 byte current weapon bit
 *   0x2000000 byte index + short ammo
 *   0x20 long stat6
 *   0x40 long stat7 (armor mask; the statbar's armor icons)
 * The handler then rebuilds the weapon/item lists from the masks. Invalid
 * index bytes are rejected (the retail code would write out of bounds; the port
 * refuses to reproduce that).
 *
 * Provenance: spec-derived (GPL v2 posture), from netcode.md.
 */
#ifndef TNP_STAT_H
#define TNP_STAT_H

#include <stdint.h>

#include "net/sizebuf.h"

#define NET_STAT_BITS 32

typedef struct NetStatState {
    int      health;
    int      stats[4];
    uint32_t flags;
    int      stat6;
    int      stat7;                 /* armor equipment mask */
    int      stat8[8];
    int      stat16;
    uint32_t weaponMask;
    uint32_t itemMask;
    int      weaponAmmo[NET_STAT_BITS];
    int      itemCount[NET_STAT_BITS];
    int      currentWeaponBit;
    int      currentItemBit;
    int      weaponCount;
    int      itemCount_used;
    int      weaponList[NET_STAT_BITS];
    int      weaponListAmmo[NET_STAT_BITS];
    int      itemList[NET_STAT_BITS];
    int      itemListCount[NET_STAT_BITS];
    int      currentWeaponIndex;    /* -1 when absent */
    int      currentItemIndex;      /* -1 when absent */
} NetStatState;

void NetStat_Init(NetStatState *s);

/* Rebuild the ordered weapon/item lists and the current indices from the masks,
 * the per-bit ammo/count arrays and the current bit bytes. Shared by the wire
 * reader and the live snapshot builder (net/stat_live.c); the retail client does
 * the same pass at the tail of CL_StatInfo (FUN_0041b220, decomp 24462-24497). */
void NetStat_Rebuild(NetStatState *s);

/* 1 on success, 0 on a short read, -1 on an out-of-range index byte. */
int  NetStat_Read(SizeBuf *sb, NetStatState *s);

/* Convenience for the statbar: current weapon ammo, or 0. */
int  NetStat_CurrentAmmo(const NetStatState *s);
int  NetStat_ArmorPieces(const NetStatState *s);

#endif /* TNP_STAT_H */
