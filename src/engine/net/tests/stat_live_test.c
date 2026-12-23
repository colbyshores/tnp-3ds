/* stat_live_test.c — live NetStatState from a static entity pool: clamps, the
 * four stats, armor, the weapon/item chains (mask/count/current), the dead and
 * current-not-in-chain cases, and cycle/bounds safety.
 * Provenance: original. */
#include "net/stat_live.h"

#include <stdio.h>

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static Entity *mk(EntityPool *pool, int slot)   /* present, chains -1 */
{
    Entity *e = &pool->slots[slot];
    Entity_Init(e);
    return e;
}

static void set_i(Entity *e, int off, int v) { Entity_SetInt(e, (unsigned)(off / 4), v); }
static void set16(Entity *e, int off, int v)
{
    uint32_t old = Entity_GetRaw(e, (unsigned)(off / 4));
    Entity_SetRaw(e, (unsigned)(off / 4),
                  (old & 0xFFFF0000u) | ((uint32_t)v & 0xFFFFu));
}
static void set_key(Entity *e, uint32_t key) { Entity_SetRaw(e, 0x58u / 4u, key); }

#define PLAYER 0
#define W1     1
#define W2     2
#define W3     3
#define I1     4
#define I2     5

int main(void)
{
    static EntityPool pool;
    NetStatState s;

    /* --- health clamps + four stats + stat6 + armor --------------------- */
    EntityPool_Init(&pool);
    {
        Entity *p = mk(&pool, PLAYER);
        set_i(p, 0xec, 5000);          /* health clamp 999 */
        set_i(p, 0xf4, 3000);          /* stats[0] clamp 2000 */
        set_i(p, 0xf8, -5);            /* stats[1] clamp 0 */
        set_i(p, 0xfc, 7);
        set_i(p, 0x100, 8);
        set_i(p, 0xb8, 6);             /* stat6 */
        set_i(p, 0xb4, 0x5);           /* stat7 armor mask: two pieces */
    }
    NetStat_SnapshotFromPlayer(&s, &pool, PLAYER);
    check(s.health == 999, "health clamps to 999");
    check(s.stats[0] == 2000 && s.stats[1] == 0 && s.stats[2] == 7 && s.stats[3] == 8,
          "four stats clamp to 0..2000");
    check(s.stat6 == 6, "stat6 from +0xb8");
    check(s.stat7 == 5 && NetStat_ArmorPieces(&s) == 2, "armor mask and piece count");

    /* negative health clamps to 0 */
    set_i(&pool.slots[PLAYER], 0xec, -5);
    NetStat_SnapshotFromPlayer(&s, &pool, PLAYER);
    check(s.health == 0, "negative health clamps to 0");

    /* --- weapon chain: mask, ammo, current ------------------------------ */
    EntityPool_Init(&pool);
    {
        Entity *p  = mk(&pool, PLAYER);
        Entity *w1 = mk(&pool, W1);
        Entity *w2 = mk(&pool, W2);
        set_i(p, 0x140, W1);           /* weapon chain head */
        set_key(w1, 0x1u);             /* bit 0 */
        set16(w1, 0x2c, 42);
        set_i(w1, 0x140, W2);          /* next */
        set_key(w2, 0x4u);             /* bit 2 */
        set16(w2, 0x2c, 7);
        set_i(w2, 0x140, -1);
        set_i(p, 0x144, W2);           /* current weapon = W2 (bit 2) */
    }
    NetStat_SnapshotFromPlayer(&s, &pool, PLAYER);
    check(s.weaponMask == (0x1u | 0x4u), "weapon mask from chain keys");
    check(s.weaponAmmo[0] == 42 && s.weaponAmmo[2] == 7, "weapon ammo per bit");
    check(s.currentWeaponBit == 2, "current weapon bit from +0x144");
    check(s.weaponCount == 2 && s.weaponList[0] == 1 && s.weaponList[1] == 4,
          "weapon list rebuilt from mask");
    check(s.currentWeaponIndex == 1, "current weapon index in list");
    check(NetStat_CurrentAmmo(&s) == 7, "current ammo helper");

    /* --- item chain: mask, count, current ------------------------------- */
    EntityPool_Init(&pool);
    {
        Entity *p  = mk(&pool, PLAYER);
        Entity *i1 = mk(&pool, I1);
        Entity *i2 = mk(&pool, I2);
        set_i(p, 0x138, I1);           /* item chain head */
        set_key(i1, 0x2u);             /* bit 1 */
        set16(i1, 0x2c, 3);
        set_i(i1, 0x138, I2);
        set_key(i2, 0x8u);             /* bit 3 */
        set16(i2, 0x2c, 5);
        set_i(i2, 0x138, -1);
        set_i(p, 0x13c, I1);           /* current item = I1 (bit 1) */
    }
    NetStat_SnapshotFromPlayer(&s, &pool, PLAYER);
    check(s.itemMask == (0x2u | 0x8u), "item mask from chain keys");
    check(s.itemCount[1] == 3 && s.itemCount[3] == 5, "item count per bit");
    check(s.currentItemBit == 1, "current item bit from +0x13c");
    check(s.itemCount_used == 2 && s.itemList[0] == 2 && s.itemList[1] == 8,
          "item list rebuilt from mask");
    check(s.currentItemIndex == 0, "current item index in list");

    /* --- dead slot: zeroed state, current indices -1 -------------------- */
    EntityPool_Init(&pool);           /* every slot free (not present) */
    NetStat_SnapshotFromPlayer(&s, &pool, PLAYER);
    check(s.health == 0 && s.stat7 == 0 && s.weaponMask == 0 && s.itemMask == 0,
          "dead slot yields a zeroed state");
    check(s.currentWeaponIndex == -1 && s.currentItemIndex == -1,
          "dead slot current indices are -1");

    /* bad slot index */
    EntityPool_Init(&pool);
    mk(&pool, PLAYER);
    NetStat_SnapshotFromPlayer(&s, &pool, -1);
    check(s.health == 0 && s.currentWeaponIndex == -1, "negative slot yields zeroed state");
    NetStat_SnapshotFromPlayer(&s, &pool, ENTITY_MAX_SLOTS);
    check(s.health == 0 && s.currentItemIndex == -1, "out-of-range slot yields zeroed state");

    /* --- current not in chain: bit stays -1 ----------------------------- */
    EntityPool_Init(&pool);
    {
        Entity *p  = mk(&pool, PLAYER);
        Entity *w1 = mk(&pool, W1);
        Entity *w3 = mk(&pool, W3);   /* present but NOT linked into the chain */
        set_i(p, 0x140, W1);
        set_key(w1, 0x1u);
        set16(w1, 0x2c, 9);
        set_i(w1, 0x140, -1);
        set_key(w3, 0x10u);
        set_i(p, 0x144, W3);          /* current points off-chain */
    }
    NetStat_SnapshotFromPlayer(&s, &pool, PLAYER);
    check(s.weaponMask == 0x1u && s.weaponCount == 1, "off-chain current does not extend mask");
    check(s.currentWeaponBit == -1 && s.currentWeaponIndex == -1,
          "current not in chain leaves index -1");

    /* --- cycle safety: W1 -> W2 -> W1 must terminate -------------------- */
    EntityPool_Init(&pool);
    {
        Entity *p  = mk(&pool, PLAYER);
        Entity *w1 = mk(&pool, W1);
        Entity *w2 = mk(&pool, W2);
        set_i(p, 0x140, W1);
        set_key(w1, 0x1u);
        set_i(w1, 0x140, W2);
        set_key(w2, 0x4u);
        set_i(w2, 0x140, W1);          /* cycle back */
    }
    NetStat_SnapshotFromPlayer(&s, &pool, PLAYER);
    check(s.weaponMask == (0x1u | 0x4u) && s.weaponCount == 2,
          "cyclic weapon chain terminates and collects both bits");

    /* --- bounds safety: chain head / next link out of range ------------- */
    EntityPool_Init(&pool);
    {
        Entity *p = mk(&pool, PLAYER);
        set_i(p, 0x140, 99999);        /* head out of range */
        set_i(p, 0x138, -7);           /* head negative */
    }
    NetStat_SnapshotFromPlayer(&s, &pool, PLAYER);
    check(s.weaponMask == 0 && s.itemMask == 0, "out-of-range chain heads are ignored");

    /* --- non-single-bit key contributes nothing ------------------------- */
    EntityPool_Init(&pool);
    {
        Entity *p  = mk(&pool, PLAYER);
        Entity *w1 = mk(&pool, W1);
        set_i(p, 0x140, W1);
        set_key(w1, 0x3u);             /* two bits: malformed */
        set_i(w1, 0x140, -1);
    }
    NetStat_SnapshotFromPlayer(&s, &pool, PLAYER);
    check(s.weaponMask == 0 && s.weaponCount == 0, "non-single-bit key is skipped");

    printf("\nstat_live: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
