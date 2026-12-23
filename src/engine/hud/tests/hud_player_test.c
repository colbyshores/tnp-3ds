/* hud_player_test.c — entity->Hud_State mapping pinned by FUN_0047b850.
 * Provenance: original. */
#include "hud/hud_player.h"

#include <stdio.h>

static EntityPool pool;
static int checks, failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static void set(Entity *e, int off, int v) { Entity_SetInt(e, (unsigned)(off / 4), v); }

int main(void)
{
    Hud_State st;
    int p, w;

    EntityPool_Init(&pool);
    p = Entity_Spawn(&pool, 960, -824, 48, 0, 0, 0);
    check(p >= 0, "player spawn");

    set(Entity_At(&pool, p), 0xec, 599);
    set(Entity_At(&pool, p), 0xb4, 0x5);          /* two armor bits */
    set(Entity_At(&pool, p), 0xf4, 100);          /* stat[1] */
    set(Entity_At(&pool, p), 0xf8, 250);          /* stat[2] */
    set(Entity_At(&pool, p), 0xfc, 5000);         /* stat[3] -> clamps to 2000 */
    set(Entity_At(&pool, p), 0x100, -7);          /* stat[4] -> clamps to 0 */
    set(Entity_At(&pool, p), 0x144, -1);
    Hud_FromPlayer(&pool, p, &st);
    check(st.health == 599, "health from +0xec");
    check(st.armorMask == 5 && st.armor == 2, "armor mask + popcount");
    check(st.stats[0] == 100 && st.stats[1] == 250, "stat shorts from +0xf4/+0xf8");
    check(st.stats[2] == 2000, "stat short clamps to 2000");
    check(st.stats[3] == 0, "negative stat short clamps to 0");
    check(st.ammo == 0 && st.weaponIndex == -1, "no current weapon");

    w = Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0);
    check(w >= 0, "weapon entity spawn");
    set(Entity_At(&pool, w), 0x58, 7);
    set(Entity_At(&pool, w), 0x2c, 42);
    set(Entity_At(&pool, p), 0x140, w);       /* weapon chain head */
    set(Entity_At(&pool, p), 0x144, w);
    Hud_FromPlayer(&pool, p, &st);
    check(st.ammo == 42, "ammo from current weapon +0x2c");
    check(st.weaponIndex == 7, "weapon key from +0x58");

    /* Neg16 ammo sign-extends like the MSG_WS/stat path. */
    set(Entity_At(&pool, w), 0x2c, -3);
    Hud_FromPlayer(&pool, p, &st);
    check(st.ammo == -3, "ammo is a signed short");

    /* A live entity at +0x144 that is not in the chain is not a weapon. */
    {
        int other = Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0);
        set(Entity_At(&pool, other), 0x58, 9);
        set(Entity_At(&pool, other), 0x2c, 99);
        set(Entity_At(&pool, p), 0x144, other);
        Hud_FromPlayer(&pool, p, &st);
        check(st.ammo == 0 && st.weaponIndex == -1, "unchained current slot ignored");
        set(Entity_At(&pool, p), 0x144, w);
        Entity_Destroy(&pool, other);
    }

    Entity_Destroy(&pool, w);
    Hud_FromPlayer(&pool, p, &st);
    check(st.ammo == 0 && st.weaponIndex == -1, "dead weapon yields none");

    set(Entity_At(&pool, p), 0xec, 5000);
    Hud_FromPlayer(&pool, p, &st);
    check(st.health == 999, "health clamps to 999");

    Hud_FromPlayer(&pool, -1, &st);
    check(st.health == 0 && st.armor == 0 && st.weaponIndex == -1 &&
          st.stats[0] == 0 && st.stats[1] == 0 && st.stats[2] == 0 && st.stats[3] == 0,
          "bad slot zeroes the state (incl. stat shorts)");
    Hud_FromPlayer(NULL, 0, &st);
    check(st.health == 0, "NULL pool zeroes the state");

    printf("\nhud_player: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
