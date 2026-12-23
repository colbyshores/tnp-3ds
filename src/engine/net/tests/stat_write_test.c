/* stat_write_test.c — the STATINFO delta writer (FUN_0047b850 order/mask bits)
 * and the full stat loop over NetLive: entity -> delta -> transport -> dispatch
 * -> client NetStatState, including the retail one-count-per-message streaming,
 * the empty second delta, clamps, and the unmapped-field (flags/stat8/stat16)
 * paths via a seeded previous record.
 * Provenance: original. */
#include "net/stat_write.h"
#include "net/stat_live.h"

#include "net/net_live.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static EntityPool        pool;
static NetEntityBaseline bases[ENTITY_MAX_SLOTS];
static NetLive           nl;
static NetLoopback       lb;

#define PLAYER 0
#define W1     1
#define W2     2
#define I1     3
#define I2     4

static Entity *mk(EntityPool *p, int slot)
{
    Entity *e = &p->slots[slot];
    Entity_Init(e);
    return e;
}
static void set_i(Entity *e, int off, int v) { Entity_SetInt(e, (unsigned)(off / 4), v); }
static void set16(Entity *e, int off, int v)
{
    uint32_t old = Entity_GetRaw(e, (unsigned)(off / 4));
    Entity_SetRaw(e, (unsigned)(off / 4), (old & 0xFFFF0000u) | ((uint32_t)v & 0xFFFFu));
}
static void set_key(Entity *e, uint32_t key) { Entity_SetRaw(e, 0x58u / 4u, key); }

/* Player with two weapons (bits 0,2; ammo 42,7; current bit 2) and two items
 * (bits 1,3; counts 3,5; current bit 1), health 150, stats 10/20/30/40,
 * stat6 6, armor mask 0x3. */
static void build_player(EntityPool *p)
{
    Entity *p0 = mk(p, PLAYER);
    Entity *w1 = mk(p, W1), *w2 = mk(p, W2);
    Entity *i1 = mk(p, I1), *i2 = mk(p, I2);
    set_i(p0, 0xec, 150);
    set_i(p0, 0xf4, 10); set_i(p0, 0xf8, 20); set_i(p0, 0xfc, 30); set_i(p0, 0x100, 40);
    set_i(p0, 0xb8, 6);  set_i(p0, 0xb4, 0x3);
    set_i(p0, 0x140, W1);
    set_key(w1, 0x1u); set16(w1, 0x2c, 42); set_i(w1, 0x140, W2);
    set_key(w2, 0x4u); set16(w2, 0x2c, 7);  set_i(w2, 0x140, -1);
    set_i(p0, 0x144, W2);
    set_i(p0, 0x138, I1);
    set_key(i1, 0x2u); set16(i1, 0x2c, 3);  set_i(i1, 0x138, I2);
    set_key(i2, 0x8u); set16(i2, 0x2c, 5);  set_i(i2, 0x138, -1);
    set_i(p0, 0x13c, I1);
}

static uint32_t body_mask(const uint8_t *body)
{
    return (uint32_t)body[1] | ((uint32_t)body[2] << 8) |
           ((uint32_t)body[3] << 16) | ((uint32_t)body[4] << 24);
}

static int stat_equal(const NetStatState *a, const NetStatState *b)
{
    int i;
    if (a->health != b->health || a->flags != b->flags) return 0;
    for (i = 0; i < 4; i++) if (a->stats[i] != b->stats[i]) return 0;
    for (i = 0; i < 8; i++) if (a->stat8[i] != b->stat8[i]) return 0;
    if (a->stat6 != b->stat6 || a->stat7 != b->stat7 || a->stat16 != b->stat16) return 0;
    if (a->weaponMask != b->weaponMask || a->itemMask != b->itemMask) return 0;
    for (i = 0; i < NET_STAT_BITS; i++)
        if (a->weaponAmmo[i] != b->weaponAmmo[i] || a->itemCount[i] != b->itemCount[i])
            return 0;
    if (a->currentWeaponBit != b->currentWeaponBit || a->currentItemBit != b->currentItemBit)
        return 0;
    if (a->weaponCount != b->weaponCount || a->itemCount_used != b->itemCount_used) return 0;
    for (i = 0; i < NET_STAT_BITS; i++)
        if (a->weaponList[i] != b->weaponList[i] ||
            a->weaponListAmmo[i] != b->weaponListAmmo[i] ||
            a->itemList[i] != b->itemList[i] ||
            a->itemListCount[i] != b->itemListCount[i])
            return 0;
    if (a->currentWeaponIndex != b->currentWeaponIndex ||
        a->currentItemIndex != b->currentItemIndex)
        return 0;
    return 1;
}

/* Pump deltas until the writer goes quiet; returns rounds used, -1 if it never
 * converges (a prev-update bug would spin here). */
static int drain(SizeBuf *sb, uint8_t *body, int cap, NetStatState *prev)
{
    int rounds = 0;
    for (;;) {
        int n;
        Msg_Init(sb, body, cap);
        n = NetStat_WriteDelta(sb, prev, &pool, PLAYER);
        if (n == 0)
            return rounds;
        if (NetLive_Send(&nl, sb, 0) <= 0)
            return -1;
        NetLive_Pump(&nl, 0);
        if (++rounds > 64)
            return -1;
    }
}

int main(void)
{
    SizeBuf sb;
    uint8_t body[512];
    NetStatState prev, expected, got;
    int n, rounds;

    /* ---- first delta: every mapped field, retail mask bits and width ---- */
    EntityPool_Init(&pool);
    build_player(&pool);
    NetStat_Init(&prev);
    NetStat_SnapshotFromPlayer(&expected, &pool, PLAYER);
    Msg_Init(&sb, body, sizeof body);
    n = NetStat_WriteDelta(&sb, &prev, &pool, PLAYER);
    check(n > 0 && n == sb.len, "first delta appends to sb");
    check(body[0] == 0x27, "body starts with type 0x27");
    check(body_mask(body) == 0x3F000063u,
          "mask = health|stats|stat6|stat7|itemMask|itemCur|itemCount|weapMask|weapCur|weapAmmo");
    check(n == 39, "first delta width is 39 bytes (retail widths)");

    /* Parse back with the retail reader (which, like the dispatcher, starts at
     * the mask — the type byte is consumed first). Everything except the
     * counts/ammo that retail streams one-per-message must match the snapshot. */
    Msg_StartRead(&sb);
    check(Msg_ReadByte(&sb) == 0x27, "type byte precedes the stat body");
    NetStat_Init(&got);
    check(NetStat_Read(&sb, &got) == 1 && sb.readPos == sb.len,
          "first delta parses cleanly with NetStat_Read");
    check(got.health == 150 && got.stats[0] == 10 && got.stats[3] == 40 &&
          got.stat6 == 6 && got.stat7 == 3, "scalars round-trip");
    check(got.itemMask == 0xAu && got.weaponMask == 0x5u, "masks round-trip");
    check(got.currentItemBit == 1 && got.currentWeaponBit == 2, "current bits round-trip");
    check(got.itemCount[1] == 3 && got.weaponAmmo[0] == 42,
          "lowest changed count/ammo are in the first message");
    check(got.itemCount[3] == 0 && got.weaponAmmo[2] == 0,
          "second changed count/ammo are NOT in the first message (retail one-per-message)");
    check(prev.itemCount[1] == 3 && prev.itemCount[3] == 0 &&
          prev.weaponAmmo[0] == 42 && prev.weaponAmmo[2] == 0,
          "prev records only what was sent");

    /* ---- second delta streams the remaining count + ammo ---- */
    Msg_Init(&sb, body, sizeof body);
    n = NetStat_WriteDelta(&sb, &prev, &pool, PLAYER);
    check(body_mask(body) == 0x12000000u && n == 11,
          "second delta carries only itemCount[3] + weaponAmmo[2]");
    Msg_StartRead(&sb);
    (void)Msg_ReadByte(&sb);
    check(NetStat_Read(&sb, &got) == 1 && got.itemCount[3] == 5 && got.weaponAmmo[2] == 7,
          "remaining count/ammo round-trip");

    /* ---- third delta: nothing left, retail sends no message ---- */
    Msg_Init(&sb, body, sizeof body);
    n = NetStat_WriteDelta(&sb, &prev, &pool, PLAYER);
    check(n == 0 && sb.len == 0, "identical state produces an empty delta (no message)");

    /* ---- single-field change: health only ---- */
    set_i(&pool.slots[PLAYER], 0xec, 250);
    Msg_Init(&sb, body, sizeof body);
    n = NetStat_WriteDelta(&sb, &prev, &pool, PLAYER);
    check(n == 7 && body_mask(body) == 0x1u, "health-only change emits mask 0x1 (7 bytes)");
    check(prev.health == 250, "prev.health updated");

    /* ---- clamps land on the wire (snapshot domain) ---- */
    set_i(&pool.slots[PLAYER], 0xec, 5000);
    set_i(&pool.slots[PLAYER], 0xf8, -5);
    Msg_Init(&sb, body, sizeof body);
    n = NetStat_WriteDelta(&sb, &prev, &pool, PLAYER);
    Msg_StartRead(&sb);
    (void)Msg_ReadByte(&sb);
    {
        NetStatState got2;
        NetStat_Init(&got2);
        check(NetStat_Read(&sb, &got2) == 1 && got2.health == 999 && got2.stats[1] == 0,
              "health clamps to 999 and stat to 0 on the wire");
    }

    /* ---- item removal: mask shrinks ---- */
    set_i(&pool.slots[I1], 0x138, -1);            /* unlink I2 */
    Msg_Init(&sb, body, sizeof body);
    n = NetStat_WriteDelta(&sb, &prev, &pool, PLAYER);
    check((body_mask(body) & 0x08000000u) != 0 && n == 9,
          "item removal sets 0x08000000 and sends no zero count (9 bytes)");
    Msg_StartRead(&sb);
    (void)Msg_ReadByte(&sb);
    check(NetStat_Read(&sb, &got) == 1 && got.itemMask == 0x2u, "removed item leaves the mask");

    /* ---- restore the chain: mask/count return, unchanged current is NOT
     * re-sent (retail keeps its previous current byte) ---- */
    set_i(&pool.slots[I1], 0x138, I2);            /* restore chain */
    Msg_Init(&sb, body, sizeof body);
    n = NetStat_WriteDelta(&sb, &prev, &pool, PLAYER);
    check((body_mask(body) & 0x20000000u) == 0,
          "unchanged current item is not re-sent");
    check((body_mask(body) & 0x08000000u) != 0 &&
          (body_mask(body) & 0x10000000u) == 0 && n == 9,
          "restored chain re-adds the mask bit only (9 bytes, count unchanged)");
    Msg_StartRead(&sb);
    (void)Msg_ReadByte(&sb);
    check(NetStat_Read(&sb, &got) == 1 && got.itemMask == 0xAu && got.itemCount[3] == 5,
          "restored item mask and count round-trip");

    /* ---- unmapped fields (flags/stat8[0]/stat16) via a seeded prev ---- */
    NetStat_Init(&prev);
    prev.flags = 0x77; prev.stat8[0] = 9; prev.stat16 = 4;
    Msg_Init(&sb, body, sizeof body);
    n = NetStat_WriteDelta(&sb, &prev, &pool, PLAYER);
    check((body_mask(body) & (0x4u | 0x80u | 0x8000u)) == (0x4u | 0x80u | 0x8000u),
          "seeded flags/stat8[0]/stat16 emit 0x4|0x80|0x8000");
    check(prev.flags == 0 && prev.stat8[0] == 0 && prev.stat16 == 0,
          "unmapped fields settle to the snapshot value in prev");

    /* ---- invalid args and short buffer ---- */
    NetStat_Init(&prev);
    check(NetStat_WriteDelta(NULL, &prev, &pool, PLAYER) == -1, "null sb rejected");
    check(NetStat_WriteDelta(&sb, NULL, &pool, PLAYER) == -1, "null prev rejected");
    check(NetStat_WriteDelta(&sb, &prev, NULL, PLAYER) == -1, "null pool rejected");
    check(NetStat_WriteDelta(&sb, &prev, &pool, -1) == -1, "negative slot rejected");
    check(NetStat_WriteDelta(&sb, &prev, &pool, ENTITY_MAX_SLOTS) == -1, "past-end slot rejected");
    {
        uint8_t tiny[8];
        Msg_Init(&sb, tiny, sizeof tiny);
        check(NetStat_WriteDelta(&sb, &prev, &pool, PLAYER) == -1 && sb.len == 0,
              "short buffer rejected without writing");
    }

    /* ================= full NetLive loop ================= */
    NetLoopback_Init(&lb);
    EntityPool_Init(&pool);
    build_player(&pool);
    NetLive_Init(&nl, &lb.transport, &pool, bases);
    NetStat_Init(&prev);
    NetStat_SnapshotFromPlayer(&expected, &pool, PLAYER);

    rounds = drain(&sb, body, sizeof body, &prev);
    check(rounds >= 2, "loop pumped the full-state deltas");
    check(nl.dispatched == rounds && nl.shortReads == 0 && nl.malformed == 0,
          "every loop message dispatched cleanly");
    check(stat_equal(&nl.dispatch.stat, &expected),
          "client NetStatState equals the entity snapshot");

    /* second identical delta: empty, nothing sent, nothing pumped */
    Msg_Init(&sb, body, sizeof body);
    check(NetStat_WriteDelta(&sb, &prev, &pool, PLAYER) == 0,
          "second identical delta is empty where retail sends nothing");
    check(NetLive_Send(&nl, &sb, 0) == 0, "empty delta is not sent");
    check(NetLive_Pump(&nl, 0) == 0, "nothing queued after the empty delta");

    /* live change over the class-1 app-reliable path */
    set_i(&pool.slots[PLAYER], 0xec, 250);
    set16(&pool.slots[W1], 0x2c, 60);
    NetStat_SnapshotFromPlayer(&expected, &pool, PLAYER);
    rounds = drain(&sb, body, sizeof body, &prev);
    check(rounds >= 1 && nl.dispatch.stat.health == 250,
          "health change reaches the client through the loop");
    check(stat_equal(&nl.dispatch.stat, &expected),
          "client state re-converges after the change");

    {   /* same loop over the reliable (class-1) framing */
        int before = nl.dispatched;
        Msg_Init(&sb, body, sizeof body);
        set_i(&pool.slots[PLAYER], 0xb4, 0x7);
        NetStat_SnapshotFromPlayer(&expected, &pool, PLAYER);
        n = NetStat_WriteDelta(&sb, &prev, &pool, PLAYER);
        check(n > 0 && NetLive_Send(&nl, &sb, 1) > 0, "armor delta sent class-1");
        NetLive_Pump(&nl, 0);
        check(nl.dispatched == before + 1 && nl.lastClass == 1 &&
              nl.dispatch.stat.stat7 == 7, "class-1 armor delta applied");
        check(stat_equal(&nl.dispatch.stat, &expected), "client matches after class-1 delta");
    }

    printf("\nstat_write: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
