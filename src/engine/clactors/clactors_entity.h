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
 * +0x28 is the actor flag word: CL_ReadEntityDelta writes the delta flag bytes
 * (source actor +0x11c) into CLACTORS[idx*0xb0+0x28] (decomp 24676-24705), so
 * the SND_Play 6-channel cap bit 0x04000000 is produced by mirroring +0x11c.
 * The audio provider reads the live record.
 *
 * Polyobj actors use entity +0x08 as a poly index, not a sprite frame, so the
 * model-handle producer leaves those records at 0 until the polyobj render
 * mapping is pinned.
 *
 * Provenance: spec-derived (GPL v2 posture), from netcode.md and camera.md.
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

/*
 * The whole retail record as CL_ReadEntityDelta fills it (0x41b8d0), for playing a remote
 * stream. Offsets: +0x00 origin, +0x0c yaw, +0x10 pitch, +0x14 roll, +0x24 frame index or
 * polyobj, +0x28 flags, +0x2c sprite type (byte), +0x2d tint (byte), +0x30 radius,
 * +0x34 height, +0x38/+0x3c scales, +0x40 centre (+0xe4), +0x44 +0x14c, +0x48 +0x150,
 * +0x4c..+0x5c the five floats at +0x178, +0x60 short of +0x18c, +0x62 short of +0x1b8,
 * +0x70 origin as last received. `wire` holds the received fields at their actor
 * offsets (net/entity_delta.h). The derived velocity (+0x18..+0x20) is not written:
 * nothing reads it and +0x20 is this module's back-pointer.
 */
void Clactors_FromWire(ClactorsArray *a, int slot, const Entity *wire);

/* The reverse, for a renderer that reads actors: *out is overwritten. The client has no
 * animation state; +0x04 becomes 1 for a sprite record with a frame so that the view
 * draws exactly its cursor. */
void Clactors_ToEntity(const ClactorsArray *a, int slot, Entity *out);

/* EngineAudioRenderFlagsFn-compatible provider (user is a ClactorsArray). */
uint32_t Clactors_RenderFlagsProvider(int emitterIndex, void *user);

#endif /* TNP_CLACTORS_ENTITY_H */
