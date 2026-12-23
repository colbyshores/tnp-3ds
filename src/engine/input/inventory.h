/*
 * inventory.h — the item and weapon keys that retail's engine serves itself.
 *
 * Provenance: spec-derived (GPL v2 posture): 0x43dba0, reached by impulses 10000..10143 from
 * nextweapon, prevweapon, nextitem, previtem, dropweapon, dropitem and useitem (0x43da50).
 * The smaller impulses (weapon numbers, 76 medkit, 85 detonator) belong to the scripts.
 */
#ifndef TNP_ENGINE_INVENTORY_H
#define TNP_ENGINE_INVENTORY_H

struct World;

typedef enum InventoryKey {
    INVENTORY_PREV_ITEM   = 10000,
    INVENTORY_NEXT_ITEM   = 10001,
    INVENTORY_DROP_ITEM   = 10002,
    INVENTORY_USE_ITEM    = 10003,
    INVENTORY_PREV_WEAPON = 10010,
    INVENTORY_NEXT_WEAPON = 10011,
    INVENTORY_DROP_WEAPON = 10012
} InventoryKey;

/* Returns 1 when the key had something to act on. */
int Inventory_Key(struct World *w, int player, InventoryKey key);

#endif /* TNP_ENGINE_INVENTORY_H */
