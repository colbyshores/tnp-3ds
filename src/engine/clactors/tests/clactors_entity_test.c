/* clactors_entity_test.c — spawn/destroy mirroring and the render-flags provider.
 * Provenance: original. */
#include "clactors/clactors_entity.h"

#include <stdio.h>

static EntityPool   pool;
static ClactorsArray arr;
static int checks, failures;

typedef struct Obs {
    ClactorsArray *a;
    int spawns, destroys;
} Obs;
static Obs obs;

static void spawn_cb(void *user, const Entity *e, int slot)
{
    Obs *o = (Obs *)user;
    o->spawns++;
    Clactors_EntitySpawnObserver(o->a, e, slot);
}
static void destroy_cb(void *user, int slot)
{
    Obs *o = (Obs *)user;
    o->destroys++;
    Clactors_EntityDestroyObserver(o->a, slot);
}

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

int main(void)
{
    int a, b;
    Entity *e;

    EntityPool_Init(&pool);
    Clactors_Init(&arr);
    obs.a = &arr; obs.spawns = 0; obs.destroys = 0;
    EntityPool_SetEventCallbacks(&pool, spawn_cb, destroy_cb, &obs);

    a = Entity_Spawn(&pool, 1, 2, 3, 0, 0, 0);
    check(a >= 0, "spawn");
    check(Clactors_IsLinked(&arr, a), "spawn links the same-index slot");
    check(Clactors_GetEntity(&arr, a) == a, "back-pointer is the entity index");
    check((Clactors_GetFlags(&arr, a) & CLACTORS_FLAG_PRESENT) != 0,
          "present bit set");
    check(Clactors_GetFlags(&arr, a) == Entity_Flags(Entity_At(&pool, a)),
          "render flags mirror the actor flag word");

    /* Direct spawn path with the cap6 bit already in +0x11c. */
    {
        Entity *se = Entity_At(&pool, a);
        Entity_OrFlags(se, 0x04000000u);
        Clactors_EntitySpawned(&arr, se, a);
        check((Clactors_GetFlags(&arr, a) & CLACTORS_FLAG_AUDIO_CAP6) != 0,
              "spawn path mirrors cap6");
        Entity_AndFlags(se, ~0x04000000u);
    }

    e = Entity_At(&pool, a);
    Entity_OrFlags(e, 0x04000000u);              /* player / audio cap6 */
    Entity_SetInt(e, 0x08 / 4, 8);
    Clactors_SyncAll(&arr, &pool);
    check((Clactors_GetFlags(&arr, a) & CLACTORS_FLAG_AUDIO_CAP6) != 0,
          "cap6 flag is produced from entity +0x11c");
    check(Clactors_GetModelHandle(&arr, a) == 8, "model handle follows +0x08");

    b = Entity_Spawn(&pool, 4, 5, 6, 0, 0, 0);
    check(b >= 0 && b != a, "second spawn takes another slot");
    check(Clactors_IsLinked(&arr, b), "second slot linked");

    Entity_Destroy(&pool, a);
    check(!Clactors_IsLinked(&arr, a), "destroy unlinks");
    check(Clactors_GetModelHandle(&arr, a) == 0, "destroy clears the model handle");
    check(Clactors_IsLinked(&arr, b), "destroy leaves other slots linked");

    /* A destroyed slot can be respawned and links again. */
    a = Entity_Spawn(&pool, 7, 8, 9, 0, 0, 0);
    check(a >= 0 && Clactors_IsLinked(&arr, a), "respawn re-links");

    /* Pending-destroy reclaim notifies the destroy observer before reuse.
     * Force the cursor onto the pending slot so the scan actually reclaims it. */
    Entity_OrFlags(Entity_At(&pool, a), ENTITY_FLAG_PENDING_DESTROY);
    {
        int before = obs.destroys;
        int spawns_before = obs.spawns;
        pool.cursor = (uint32_t)a;
        b = Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0);
        check(b == a, "pending slot is reclaimed by the cursor");
        check(obs.destroys == before + 1 && obs.spawns == spawns_before + 1,
              "reclaim calls destroy observer then spawn observer");
    }
    check(b >= 0 && Clactors_IsLinked(&arr, b), "reclaimed slot ends linked");

    /* Camera-actor record: a live camera-flagged entity survives SyncAll. */
    {
        int cs = Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0);
        Entity *ce = Entity_At(&pool, cs);
        Entity_OrFlags(ce, 0x40000000u);         /* CLACTORS_FLAG_CAMERA */
        Clactors_SetAnglePitch(&arr, cs, 0.436f);
        Clactors_SetAngleYaw(&arr, cs, -1.5f);
        Clactors_SyncAll(&arr, &pool);
        check((Clactors_GetFlags(&arr, cs) & CLACTORS_FLAG_CAMERA) != 0 &&
              (Clactors_GetFlags(&arr, cs) & CLACTORS_FLAG_PRESENT) != 0,
              "SyncAll preserves a live camera-flagged record");
        check(Clactors_GetAnglePitch(&arr, cs) == 0.436f &&
              Clactors_GetAngleYaw(&arr, cs) == -1.5f,
              "SyncAll leaves camera-record angles intact");
        Entity_Destroy(&pool, cs);
    }

    /* Provider. */
    Clactors_SetFlags(&arr, b, CLACTORS_FLAG_PRESENT | CLACTORS_FLAG_AUDIO_CAP6);
    check(Clactors_RenderFlagsProvider(b, &arr) ==
          (CLACTORS_FLAG_PRESENT | CLACTORS_FLAG_AUDIO_CAP6), "provider returns flags");
    check(Clactors_RenderFlagsProvider(-1, &arr) == 0, "provider rejects -1");
    check(Clactors_RenderFlagsProvider(CLACTORS_MAX_SLOTS, &arr) == 0,
          "provider rejects 512");

    /* Sync unlinks a no-longer-present entity and ignores NULL/bad slots. */
    Entity_AndFlags(Entity_At(&pool, b), ~ENTITY_FLAG_IN_USE);
    Clactors_SetModelHandle(&arr, b, 77);
    Clactors_SetFlags(&arr, b, CLACTORS_FLAG_AUDIO_CAP6);
    Clactors_SyncAll(&arr, &pool);
    check(!Clactors_IsLinked(&arr, b) && Clactors_GetModelHandle(&arr, b) == 0 &&
          Clactors_GetFlags(&arr, b) == 0, "sync clears a non-present record");
    Clactors_SyncEntity(&arr, NULL, -1);
    Clactors_SyncEntity(&arr, NULL, CLACTORS_MAX_SLOTS);
    check(1, "bad sync arguments are inert");

    /* A received record in the retail layout (0x41b8d0) and back. */
    {
        Entity         in, out;
        const uint8_t *r = arr.slots[9].bytes;
        float          f;
        int16_t        h;
        memset(&in, 0, sizeof in);
        Entity_SetOrigin(&in, 10.0f, -20.0f, 30.0f);
        Entity_SetAngles(&in, 1.0f, 0.5f, 0.25f);
        Entity_SetInt(&in, 0x08 / 4u, 2965);
        Entity_SetFlags(&in, 0x88000025u);
        Entity_SetFloat(&in, 0xe0 / 4u, 48.0f);
        Entity_SetFloat(&in, 0x128 / 4u, 1.25f);
        in.bytes[0x130] = 3;
        in.bytes[0x170] = 7;
        Entity_SetFloat(&in, 0x188 / 4u, 9.5f);
        Entity_SetFloat(&in, 0x18c / 4u, -12.0f);
        in.bytes[0x1b8] = in.bytes[0x1b9] = 0xff;
        Clactors_FromWire(&arr, 9, &in);
        memcpy(&f, r + 0x34, 4);
        memcpy(&h, r + 0x60, 2);
        check(f == 48.0f && h == -12 && r[0x2c] == 3 && r[0x2d] == 7 && r[0x62] == 0xff &&
              Clactors_GetModelHandle(&arr, 9) == 2965 && Clactors_GetAngleYaw(&arr, 9) == 1.0f &&
              memcmp(r, r + 0x70, 12) == 0, "wire record has the retail field offsets");
        Clactors_ToEntity(&arr, 9, &out);
        Entity_SetInt(&in, 0x04 / 4u, 1);        /* the drawable marker */
        Entity_SetKVIndex(&in, -1);
        check(memcmp(&in, &out, sizeof in) == 0, "wire record converts back to an actor");
        memset(arr.slots[9].bytes, 0xee, sizeof arr.slots[9].bytes);
        Clactors_FromWire(&arr, 9, &in);
        check(r[0x18] == 0 && r[0x1f] == 0 && r[0x2e] == 0 && r[0x64] == 0 && r[0x7c] == 0 &&
              r[0xaf] == 0 && Clactors_GetEntity(&arr, 9) == (int)0xeeeeeeeeu,
              "nothing of the slot's last actor stays but the back-pointer");
        Entity_OrFlags(&in, ENTITY_FLAG_POLYOBJ);
        Clactors_FromWire(&arr, 9, &in);
        Clactors_ToEntity(&arr, 9, &out);
        check(Entity_GetInt(&out, 0x04 / 4u) == 0, "a brush record gets no animation state");
    }

    EntityPool_SetEventCallbacks(&pool, NULL, NULL, NULL);
    printf("\nclactors_entity: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
