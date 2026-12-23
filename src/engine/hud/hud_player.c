/*
 * hud_player.c — see hud_player.h for the pinned entity->stat mapping.
 *
 * Provenance: spec-derived (GPL v2 posture), see hud_player.h.
 */
#include "hud/hud_player.h"

#include <stdint.h>

#define E_HEALTH   0xec
#define E_STAT1    0xf4
#define E_STAT2    0xf8
#define E_STAT3    0xfc
#define E_STAT4    0x100
#define E_ARMOR    0xb4
#define E_ITEM_CUR 0x13c
#define E_WEAP_NEXT 0x140
#define E_WEAP_CUR  0x144
#define E_KEY      0x58
#define E_COUNT    0x2c

static int32_t raw(const Entity *e, int off)
{
    return Entity_GetInt(e, (unsigned)(off / 4));
}

static int popcount32(uint32_t v)
{
    int n = 0;
    while (v != 0) { v &= v - 1u; n++; }
    return n;
}

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void Hud_FromPlayer(const EntityPool *pool, int playerSlot, Hud_State *st)
{
    const Entity *p;

    if (st == NULL)
        return;
    st->health = 0;
    st->ammo = 0;
    st->armor = 0;
    st->armorMask = 0;
    st->weaponIndex = -1;
    st->stats[0] = 0;
    st->stats[1] = 0;
    st->stats[2] = 0;
    st->stats[3] = 0;

    if (pool == NULL || playerSlot < 0 || playerSlot >= ENTITY_MAX_SLOTS)
        return;
    p = &pool->slots[playerSlot];
    if (!Entity_IsPresent(p))
        return;

    st->health    = clamp((int)raw(p, E_HEALTH), 0, 999);
    st->armorMask = (int)raw(p, E_ARMOR);
    st->armor     = popcount32((uint32_t)st->armorMask);
    /* The four stat shorts (client stat[1..4]), clamped 0..2000 exactly as
     * CL_StatInfo 0x41b220 clamps DAT_005258c0[1..4]. Pinned as state; their
     * on-screen layout is unpinned (see hud.h Hud_State.stats). */
    st->stats[0]  = clamp((int)raw(p, E_STAT1), 0, 2000);
    st->stats[1]  = clamp((int)raw(p, E_STAT2), 0, 2000);
    st->stats[2]  = clamp((int)raw(p, E_STAT3), 0, 2000);
    st->stats[3]  = clamp((int)raw(p, E_STAT4), 0, 2000);

    {
        /* The current weapon must be a member of the +0x140 inventory chain;
         * a recycled slot that merely equals +0x144 is not a weapon. */
        int wslot = (int)raw(p, E_WEAP_CUR);
        int cur   = (int)raw(p, E_WEAP_NEXT);
        int guard = 0;

        while (cur >= 0 && cur < ENTITY_MAX_SLOTS && guard++ < ENTITY_MAX_SLOTS) {
            const Entity *w = &pool->slots[cur];
            if (!Entity_IsPresent(w))
                break;
            if (cur == wslot) {
                st->ammo        = (int)(int16_t)((uint32_t)raw(w, E_COUNT) & 0xFFFFu);
                st->weaponIndex = (int)raw(w, E_KEY);
                break;
            }
            cur = (int)raw(w, E_WEAP_NEXT);
        }
        (void)wslot;
    }
}
