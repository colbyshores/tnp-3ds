/*
 * clactors_entity.c — entity-pool <-> CLACTORS binding. See the header for the
 * pinned mapping and the unpinned cap-flag producer.
 *
 * Provenance: spec-derived (GPL v2 posture), see clactors_entity.h.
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

/* actor offset -> record offset, for the fields that keep their 32 bits */
static const struct { uint16_t actor, record; } WIRE[] = {
    { ENTITY_O_ORIGIN_X, 0x00 }, { ENTITY_O_ORIGIN_Y, 0x04 }, { ENTITY_O_ORIGIN_Z, 0x08 },
    { ENTITY_O_YAW, 0x0c }, { ENTITY_O_PITCH, 0x10 }, { ENTITY_O_ROLL, 0x14 },
    { ENTITY_O_UNION_08, 0x24 }, { ENTITY_O_FLAGS, 0x28 },
    { ENTITY_O_RADIUS, 0x30 }, { ENTITY_O_HEIGHT, 0x34 },
    { ENTITY_O_HSCALE, 0x38 }, { ENTITY_O_VSCALE, 0x3c }, { ENTITY_O_E4, 0x40 },
    { 0x14c, 0x44 }, { 0x150, 0x48 },
    { 0x178, 0x4c }, { 0x17c, 0x50 }, { 0x180, 0x54 }, { 0x184, 0x58 }, { 0x188, 0x5c }
};
#define WIRE_N (sizeof WIRE / sizeof WIRE[0])

void Clactors_FromWire(ClactorsArray *a, int slot, const Entity *wire)
{
    uint8_t *r;
    int16_t  v;
    size_t   i;

    if (a == NULL || wire == NULL || slot < 0 || slot >= CLACTORS_MAX_SLOTS)
        return;
    r = a->slots[slot].bytes;
    /* 0x41b8d0 clears all 0xb0 bytes of an actor that goes; nothing of the last one may show
     * in the next. +0x20 is this module's back-pointer, not retail's field. */
    memset(r, 0, CLACTORS_O_ENTITY_INDEX);
    memset(r + CLACTORS_O_ENTITY_INDEX + 4, 0, CLACTORS_STRIDE_BYTES - CLACTORS_O_ENTITY_INDEX - 4);
    for (i = 0; i < WIRE_N; i++)
        memcpy(r + WIRE[i].record, wire->bytes + WIRE[i].actor, 4);
    r[0x2c] = wire->bytes[ENTITY_O_ANGLE_DIRTY];
    r[0x2d] = wire->bytes[0x170];
    v = (int16_t)Entity_GetFloat(wire, 0x18cu / 4u);
    memcpy(r + 0x60, &v, 2);
    memcpy(r + 0x62, wire->bytes + ENTITY_O_1B8_I16, 2);
    memcpy(r + 0x70, r, 12);
}

void Clactors_ToEntity(const ClactorsArray *a, int slot, Entity *out)
{
    const uint8_t *r;
    int16_t        v;
    size_t         i;

    if (out == NULL)
        return;
    memset(out, 0, sizeof *out);
    if (a == NULL || slot < 0 || slot >= CLACTORS_MAX_SLOTS)
        return;
    r = a->slots[slot].bytes;
    for (i = 0; i < WIRE_N; i++)
        memcpy(out->bytes + WIRE[i].actor, r + WIRE[i].record, 4);
    out->bytes[ENTITY_O_ANGLE_DIRTY] = r[0x2c];
    out->bytes[0x170] = r[0x2d];
    memcpy(&v, r + 0x60, 2);
    Entity_SetFloat(out, 0x18cu / 4u, (float)v);
    memcpy(out->bytes + ENTITY_O_1B8_I16, r + 0x62, 2);
    Entity_SetKVIndex(out, -1);
    if (!Entity_HasFlag(out, ENTITY_FLAG_POLYOBJ) && Entity_GetInt(out, ENTITY_O_UNION_08 / 4u) > 0)
        Entity_SetInt(out, ENTITY_O_STATE / 4u, 1);
}
