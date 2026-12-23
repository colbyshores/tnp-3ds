/*
 * stat_live.c — see stat_live.h for the pinned entity->stat mapping
 * (FUN_0047b850 @ 0x47b850, key->index map FUN_0043e500 @ 0x43e500).
 *
 * Provenance: spec-derived (GPL v2 posture), see stat_live.h.
 */
#include "net/stat_live.h"

#include <stdint.h>

#define E_HEALTH      0xec
#define E_ARMOR       0xb4
#define E_STAT6       0xb8
#define E_STAT_A      0xf4
#define E_STAT_B      0xf8
#define E_STAT_C      0xfc
#define E_STAT_D      0x100
#define E_ITEM_CHAIN  0x138
#define E_ITEM_CUR    0x13c
#define E_WEAP_CHAIN  0x140
#define E_WEAP_CUR    0x144
#define E_KEY         0x58
#define E_COUNT       0x2c

static int32_t raw(const Entity *e, int off)
{
    return Entity_GetInt(e, (unsigned)(off / 4));
}

static uint32_t rawu(const Entity *e, int off)
{
    return Entity_GetRaw(e, (unsigned)(off / 4));
}

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* FUN_0043e500: index of the highest set bit (0 for a zero mask). For a
 * single-bit inventory key this is the key's bit position. */
static int mask_bit(uint32_t mask)
{
    int i = 0;
    while ((mask >>= 1) != 0)
        i++;
    return i;
}

static int single_bit(uint32_t mask)
{
    return mask != 0 && (mask & (mask - 1u)) == 0;
}

/* Walk one inventory chain from `head`, following each entry's `nextoff` link,
 * and fill the mask, the per-bit counts and the current bit. Bounded to
 * ENTITY_MAX_SLOTS steps and cycle-safe: a link that repeats or leaves the pool
 * stops the walk. An entry whose +0x58 key is not a single bit contributes
 * nothing (the retail mask OR would set no clean bit for it). */
static void walk_chain(const EntityPool *pool, int head, int nextoff, int curslot,
                       uint32_t *mask, int *counts, int *curbit)
{
    int cur = head;
    int guard = 0;

    while (cur >= 0 && cur < ENTITY_MAX_SLOTS && guard++ < ENTITY_MAX_SLOTS) {
        const Entity *e = &pool->slots[cur];
        uint32_t key;

        if (!Entity_IsPresent(e))
            break;
        key = rawu(e, E_KEY);
        if (single_bit(key)) {
            int bit = mask_bit(key);
            *mask |= key;
            counts[bit] = (int)(int16_t)(rawu(e, E_COUNT) & 0xFFFFu);
            if (cur == curslot)
                *curbit = bit;
        }
        cur = raw(e, nextoff);
    }
}

void NetStat_SnapshotFromPlayer(NetStatState *st, const EntityPool *pool,
                                int playerSlot)
{
    const Entity *p;

    if (st == NULL)
        return;
    NetStat_Init(st);
    if (pool == NULL || playerSlot < 0 || playerSlot >= ENTITY_MAX_SLOTS)
        return;
    p = &pool->slots[playerSlot];
    if (!Entity_IsPresent(p))
        return;

    st->health   = clamp((int)raw(p, E_HEALTH), 0, 999);
    st->stats[0] = clamp((int)raw(p, E_STAT_A), 0, 2000);
    st->stats[1] = clamp((int)raw(p, E_STAT_B), 0, 2000);
    st->stats[2] = clamp((int)raw(p, E_STAT_C), 0, 2000);
    st->stats[3] = clamp((int)raw(p, E_STAT_D), 0, 2000);
    st->stat6    = (int)raw(p, E_STAT6);
    st->stat7    = (int)raw(p, E_ARMOR);

    walk_chain(pool, (int)raw(p, E_ITEM_CHAIN), E_ITEM_CHAIN,
               (int)raw(p, E_ITEM_CUR), &st->itemMask, st->itemCount,
               &st->currentItemBit);
    walk_chain(pool, (int)raw(p, E_WEAP_CHAIN), E_WEAP_CHAIN,
               (int)raw(p, E_WEAP_CUR), &st->weaponMask, st->weaponAmmo,
               &st->currentWeaponBit);

    NetStat_Rebuild(st);
}
