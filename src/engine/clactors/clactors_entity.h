/*
 * clactors_entity.h — bind the CLACTORS render array to the entity pool.
 *
 * MAPPING IS PINNED: netcode.md §6.2 stores the client's per-entity record at
 * `DAT_005253cc + entityIndex * 0xb0`, and camera.md §3 indexes the camera
 * record as `consolePlayerIndex * 0xb0 + DAT_005253cc`. So render slot N and
 * entity slot N are the same record index; this binding uses that identity.
 * (+0x20 remains a PORT-SIDE back-pointer: its retail meaning is not pinned.)
 *
 * Pinned producer fields:
 *   - +0x28 bit 31 present: set on spawn, cleared on destroy.
 *   - +0x24 model handle = the frame index drawn this frame; synced from the
 *     entity's +0x08 frame index (actor-defs.md §2.1/§4).
 *
 * NOT PINNED / DISCLOSED: who sets +0x28 bit 26 (the SND_Play 6-channel cap).
 * audio-audit.md records the bit's effect; audio-sndpow.md explicitly finds no
 * entity+0x11c bit 26, and no cited code links the two structures. This binding
 * therefore does not fabricate a producer; the cap stays 3 until that hop is
 * pinned, and the audio provider still reads the live record.
 *
 * Polyobj actors use entity +0x08 as a poly index, not a sprite frame, so the
 * model-handle producer leaves those records at 0 until the polyobj render
 * mapping is pinned.
 */
#ifndef TNP_CLACTORS_ENTITY_H
#define TNP_CLACTORS_ENTITY_H

#include "clactors.h"
#include "entity/entity.h"

/* EntityPool observer-compatible callbacks (user is a ClactorsArray). */
void Clactors_EntitySpawnObserver(void *user, const Entity *entity, int slot);
void Clactors_EntityDestroyObserver(void *user, int slot);

/* Direct helpers (same behaviour without the callback indirection). */
void Clactors_EntitySpawned(ClactorsArray *a, const Entity *e, int slot);
void Clactors_EntityDestroyed(ClactorsArray *a, int slot);

/* Refresh the pinned model handle from entity +0x08; link when live, unlink
 * when not. Cheap; safe to call for every slot each frame. */
void Clactors_SyncEntity(ClactorsArray *a, const Entity *e, int slot);
void Clactors_SyncAll(ClactorsArray *a, const EntityPool *pool);

/* EngineAudioRenderFlagsFn-compatible provider (user is a ClactorsArray). */
uint32_t Clactors_RenderFlagsProvider(int emitterIndex, void *user);

#endif /* TNP_CLACTORS_ENTITY_H */
