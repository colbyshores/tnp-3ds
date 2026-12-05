/*
 * clactors_entity.c — entity-pool <-> CLACTORS binding. See the header for the
 * pinned mapping and the unpinned cap-flag producer.
 */
#include "clactors_entity.h"

#include <string.h>

/* +0x08: animation frame index for sprite actors / poly index for polyobjs. */
#define ENTITY_O_FRAME 0x08u

static int32_t entity_model_handle(const Entity *e)
{
    if (e == NULL || Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ))
        return 0;   /* +0x08 is a poly index for polyobjs, not a sprite frame */
    return Entity_GetInt(e, ENTITY_O_FRAME / 4u);
}

void Clactors_EntitySpawned(ClactorsArray *a, const Entity *e, int slot)
{
    if (a == NULL || slot < 0 || slot >= CLACTORS_MAX_SLOTS)
        return;
    /* CL_ReadEntityDelta writes the entity-delta flag bytes into
     * CLACTORS[id*0xb0+0x28] (decomp 24676-24705); the wire source is actor
     * +0x11c. In single-player the same loopback semantics are the actor flag
     * word, so mirror it whole (bit31 present, bit26 audio cap6, polyobj, ...). */
    Clactors_SetFlags(a, slot, e != NULL ? Entity_Flags(e) : 0u);
    Clactors_SetModelHandle(a, slot, entity_model_handle(e));
    if (e != NULL)
        Clactors_Link(a, slot, slot);
}

void Clactors_EntityDestroyed(ClactorsArray *a, int slot)
{
    if (a == NULL || slot < 0 || slot >= CLACTORS_MAX_SLOTS)
        return;
    Clactors_SetFlags(a, slot, 0);
    Clactors_SetModelHandle(a, slot, 0);
}

void Clactors_EntitySpawnObserver(void *user, const Entity *entity, int slot)
{
    Clactors_EntitySpawned((ClactorsArray *)user, entity, slot);
}

void Clactors_EntityDestroyObserver(void *user, int slot)
{
    Clactors_EntityDestroyed((ClactorsArray *)user, slot);
}

void Clactors_SyncEntity(ClactorsArray *a, const Entity *e, int slot)
{
    if (a == NULL || slot < 0 || slot >= CLACTORS_MAX_SLOTS)
        return;
    if (e == NULL || !Entity_IsPresent(e)) {
        Clactors_SetFlags(a, slot, 0);
        Clactors_SetModelHandle(a, slot, 0);
        return;
    }
    Clactors_SetFlags(a, slot, Entity_Flags(e));
    Clactors_SetModelHandle(a, slot, entity_model_handle(e));
}

void Clactors_SyncAll(ClactorsArray *a, const EntityPool *pool)
{
    int i;
    if (a == NULL || pool == NULL)
        return;
    for (i = 0; i < CLACTORS_MAX_SLOTS; i++)
        Clactors_SyncEntity(a, &pool->slots[i], i);
}

uint32_t Clactors_RenderFlagsProvider(int emitterIndex, void *user)
{
    const ClactorsArray *a = (const ClactorsArray *)user;
    if (a == NULL || emitterIndex < 0 || emitterIndex >= CLACTORS_MAX_SLOTS)
        return 0;
    return Clactors_GetFlags(a, emitterIndex);
}
