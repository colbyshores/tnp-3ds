/*
 * inventory.c — see inventory.h.
 *
 * Provenance: spec-derived (GPL v2 posture), see inventory.h.
 */
#include "inventory.h"

#include "entity/entity.h"
#include "world/world.h"

#define O_OWNER   (0x24u / 4u)
#define O_ITEMS   (0x138u / 4u)         /* next in the list; on the player its head */
#define O_WEAPONS (0x140u / 4u)
#define MSG_DROP  0x29
#define MSG_USE   0x2b

static Entity *live(EntityPool *pool, int slot)
{
    return slot >= 0 && Entity_IsLive(pool, slot) ? Entity_At(pool, slot) : NULL;
}

/* The one after `at`, the first when `at` is the last or not in the list; or the one
 * before, and the last when `at` is the first. */
static int step(EntityPool *pool, const Entity *player, unsigned list, int at, int back)
{
    int first = Entity_GetInt(player, list), prev = -1, i = first, guard, next;

    if (live(pool, first) == NULL)
        return -1;
    for (guard = 0; guard < ENTITY_MAX_SLOTS; guard++) {
        next = Entity_GetInt(Entity_At(pool, i), list);
        if (live(pool, next) == NULL)
            next = -1;
        if (i == at && !back)
            return next >= 0 ? next : first;
        if (i == at && prev >= 0)
            return prev;
        if (next < 0)
            return back ? i : first;
        prev = i;
        i = next;
    }
    return first;
}

int Inventory_Key(World *w, int player, InventoryKey key)
{
    EntityPool *pool = w != NULL ? w->pool : NULL;
    Entity     *p = pool != NULL ? live(pool, player) : NULL, *held;
    int         weapon = key >= INVENTORY_PREV_WEAPON, at, owner;
    unsigned    list = weapon ? O_WEAPONS : O_ITEMS;

    if (p == NULL)
        return 0;
    at = Entity_GetInt(p, list + 1u);           /* +0x13c / +0x144: the selected one */
    switch (key) {
    case INVENTORY_PREV_ITEM: case INVENTORY_PREV_WEAPON:
    case INVENTORY_NEXT_ITEM: case INVENTORY_NEXT_WEAPON:
        at = step(pool, p, list, at, key == INVENTORY_PREV_ITEM || key == INVENTORY_PREV_WEAPON);
        Entity_SetInt(p, list + 1u, at);
        return at >= 0;
    default:
        held = live(pool, at);
        owner = held != NULL ? Entity_GetInt(held, O_OWNER) : -1;
        return World_PostMessage(w, owner, key == INVENTORY_USE_ITEM ? MSG_USE : MSG_DROP,
                                 (float)at, -1.0f, -1.0f, -1.0f);
    }
}
