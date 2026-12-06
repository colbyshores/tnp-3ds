/*
 * clactors.h — the CLACTORS render-object array (DAT_005253cc), Phase 3.
 *
 * WHAT THIS IS. The renderer walks a 512-slot array of 0xb0-byte render objects
 * at DAT_005253cc (analysis/renderer.md §11 line 600-601: "walks the actor array
 * at DAT_005253cc, stride 0xb0, bound 0x16000 (= 512 slots — matches the CLACTORS
 * pool from names/map.csv CL_LoadLevel)"). This is a DIFFERENT array from the
 * runtime entity pool (DAT_005245d0, stride 444) that the entity lane models;
 * entity.h §"WHICH ARRAY" explicitly leaves this one out ("deliberately NOT
 * modelled here"). This module is that render-object array's home.
 *
 * WHY IT EXISTS NOW. SND_Play's per-emitter concurrency cap reads one bit out of
 * this array: the emitter's render-object record +0x28 bit 0x04000000 raises the
 * cap from 3 to 6 channels (decomp SND_Play 107992, branch 108006-108019; see
 * research/notes/verification/audio-sndpow.md "Cap-flag stop is evidence-backed").
 * The audio lane cannot read that bit from the entity pool (the entity pool's
 * +0x28 is an UNKNOWN field and its flag word is +0x11c, which has no bit 26), so
 * the render-object array has to be modelled and wired to the provider. This lane
 * models the array and exposes the flag; the coordinator wires the two together.
 *
 * PINNED (backed by the cited authority ranges):
 *   - stride 0xb0, 512 slots, base DAT_005253cc   renderer.md §11 line 600-601
 *   - +0x24 model handle (= frame index drawn this frame)
 *                                                 actor-defs.md §2.1 line 159-160,
 *                                                 §4 line 270
 *   - +0x28 render flags                          renderer.md §11 line 602,
 *                                                 actor-defs.md §2.1 line 160,
 *                                                 §4 line 271
 *   - +0x28 bit 31 = present                      renderer.md §11 line 602
 *   - +0x28 bit 26 (0x04000000) = audio 6-channel cap flag
 *                                                 decomp SND_Play 107992
 *   - +0x0c yaw / +0x10 pitch (float, radians) = the camera-record view angles
 *         the entity delta carries (mask 0x80 / 0x40) and COPY_ONLY copies to the
 *         view. camera.md §3; CL_ReadEntityDelta snapshot_v2 24761-24779;
 *         CL_UpdateConsolePlayerCamera COPY_ONLY snapshot_v2 19228-19229.
 *
 * NOT PINNED / DISCLOSED (this is the honest gap, per the task's stop rule):
 *   - +0x20 "entity index". The task directs a slot<-entity back-pointer at +0x20,
 *     and this module provides it, but NO cited authority range pins +0x20's retail
 *     meaning. renderer.md and actor-defs.md characterise +0x24 and +0x28 and say
 *     nothing about +0x20; SND_Play indexes this array DIRECTLY by the actor index
 *     (`param_1 * 0xb0 + 0x28`, decomp 107992) and never reads +0x20. So +0x20 here
 *     is a PORT-SIDE back-pointer the coordinator uses to associate a render slot
 *     with the entity that owns it — it is not a claim about the retail record.
 *   - The CLACTORS slot <-> entity-slot mapping is PINNED by netcode.md §6.2
 *     (the client's per-entity record is DAT_005253cc + entityIndex*0xb0) and
 *     camera.md §3 (camRec = consolePlayer*0xb0 + DAT_005253cc). The binding uses
 *     that identity: render slot N mirrors entity slot N. The audio provider still
 *     reaches the flag through EngineAudio_SetRenderFlagsProvider so the host owns
 *     the emitter-index convention.
 *   - +0x28 bit 26 (the 6-channel cap) IS mirrored from the actor flag word:
 *     CL_ReadEntityDelta writes the entity-delta flag bytes into
 *     CLACTORS[idx*0xb0+0x28] (decomp 24676-24705), and the delta's source is
 *     actor +0x11c. The binding copies +0x11c into +0x28; audio-sndpow.md's
 *     "no link" observation predates that reader finding.
 *
 * LIFETIME / OWNERSHIP. Like the entity pool (entity.h PD-E5), the array is a plain
 * object the caller places in static storage, the zone, or the heap; this lane links
 * nothing and allocates nothing. It is 512 * 0xb0 = 0x16000 (~88 KB), so never put
 * one on a stack. All access is byte-wise little-endian (no alignment or
 * strict-aliasing exposure, no host-endianness dependency), matching entity.c.
 *
 * Platform surface: none beyond <stdint.h>/<stddef.h>/<string.h> (memset only).
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. Decompiled
 * bodies are cited by address as specification only; nothing here is copied from
 * the binary.
 */
#ifndef TNP_CLACTORS_H
#define TNP_CLACTORS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Pinned geometry                                                     */
/* ------------------------------------------------------------------ */

/* Record stride 0xb0 = 176 (renderer.md §11 line 600). */
#define CLACTORS_STRIDE_BYTES 0xb0u

/* 512 slots: the renderer's bound 0x16000 / 0xb0 (renderer.md §11 line 601). */
#define CLACTORS_MAX_SLOTS 512

/* ------------------------------------------------------------------ */
/* Pinned field offsets (byte offsets from the record base)            */
/* ------------------------------------------------------------------ */

/* +0x0c — camera-record YAW (float, radians). PINNED: camera.md §3 lists the
 * camera client-actor record as `+0x00 x, +0x04 y, +0x08 z, +0x0c yaw, +0x10
 * pitch, +0x14 roll`, and CL_ReadEntityDelta (FUN_0041b8d0, snapshot_v2
 * 24770-24779) writes the entity-delta yaw (source entity +0xa4, mask 0x80) into
 * `pfVar9[3]` = record +0x0c. CL_UpdateConsolePlayerCamera COPY_ONLY
 * (FUN_00414ff0, snapshot_v2 19229) copies record +0x0c to the view yaw. */
#define CLACTORS_O_YAW   0x0cu
/* +0x10 — camera-record PITCH (float, radians). PINNED: camera.md §3; the entity
 * delta writer (SV_WriteEntityDelta FUN_0047abb0, snapshot_v2 107387-107399)
 * writes entity +0xa8 pitch under mask 0x40 and CL_ReadEntityDelta (snapshot_v2
 * 24761-24768) reads mask 0x40 into `pfVar9[4]` = record +0x10. COPY_ONLY
 * (snapshot_v2 19228) copies record +0x10 to the view pitch. */
#define CLACTORS_O_PITCH 0x10u
/* +0x14 — camera-record ROLL (float, radians). PINNED by camera.md §3 and read
 * by COPY_ONLY (snapshot_v2 19227, pfVar9[5]), but NOT carried by the pinned
 * entity-delta masks (only 0x40 pitch / 0x80 yaw are), so no accessor is
 * provided: the port does not invent a roll producer. */
#define CLACTORS_O_ROLL  0x14u

/* +0x20 — PORT-SIDE slot<-entity back-pointer. NOT retail-pinned (see the header
 * disclosure). Written by Clactors_Link, read by Clactors_GetEntity. */
#define CLACTORS_O_ENTITY_INDEX 0x20u
/* +0x24 — model handle = the frame index drawn this frame (PINNED). */
#define CLACTORS_O_MODEL_HANDLE 0x24u
/* +0x28 — render flags (PINNED). */
#define CLACTORS_O_RENDER_FLAGS 0x28u

/* ------------------------------------------------------------------ */
/* Pinned render-flag bits (+0x28)                                     */
/* ------------------------------------------------------------------ */

/* bit 31 — "present" (renderer.md §11 line 602). The port uses it as the
 * linked/live marker for a render slot: Clactors_Link sets it, Clactors_Unlink
 * clears it, Clactors_IsLinked tests it. */
#define CLACTORS_FLAG_PRESENT     0x80000000u
/* bit 26 — raises SND_Play's per-emitter cap from 3 to 6 channels
 * (decomp SND_Play 107992). The audio provider reads this bit. */
#define CLACTORS_FLAG_AUDIO_CAP6  0x04000000u
/* bit 30 — "camera" flag. PINNED: the camera entity's flag word +0x11c carries
 * bit 30 (the `Camera` pcode sets self[71] |= 0x40010060, camera-pcode.md §1),
 * and CL_ReadEntityDelta mirrors actor +0x11c into CLACTORS +0x28 (decomp
 * 24676-24705). Two independent readers confirm the meaning: the render/cull
 * passes SKIP bit-30 records (decomp 105389 / 110633 / 110738 — a camera is not
 * drawn), and the per-record yaw passes apply the camera rule (yaw - pi/2) only
 * to bit-30 records (decomp 20852 / 20981). CL_UpdateConsolePlayerCamera COPY_ONLY
 * selects the view record by scanning for present|camera (decomp 0x414ff0 (snapshot 19135-19148)),
 * so the view reads the CAMERA entity's own record, not the console player's. */
#define CLACTORS_FLAG_CAMERA      0x40000000u

/* ------------------------------------------------------------------ */
/* Result codes                                                        */
/* ------------------------------------------------------------------ */

typedef enum clactors_result {
    CLACTORS_OK      =  0,
    CLACTORS_ERR_ARG = -1   /* NULL array, or slot outside 0..511 */
} clactors_result;

/* Stable text for a clactors_result. Static storage, never NULL. */
const char *Clactors_StatusText(clactors_result r);

/* ------------------------------------------------------------------ */
/* Record / array                                                      */
/* ------------------------------------------------------------------ */

/* One render object: exactly 0xb0 raw bytes, little-endian, byte-compatible with
 * the retail array on any host (all access is byte-wise). */
typedef struct ClactorsRecord {
    uint8_t bytes[CLACTORS_STRIDE_BYTES];
} ClactorsRecord;

/* The 512-slot array. Caller-owned storage (static / zone / heap), never a stack
 * temporary (~88 KB). */
typedef struct ClactorsArray {
    ClactorsRecord slots[CLACTORS_MAX_SLOTS];
} ClactorsArray;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(ClactorsRecord) == CLACTORS_STRIDE_BYTES,
               "render object must stay 0xb0 bytes: the renderer indexes it as such");
_Static_assert((unsigned)CLACTORS_MAX_SLOTS * CLACTORS_STRIDE_BYTES == 0x16000u,
               "512 slots x 0xb0 must equal the renderer's 0x16000 bound");
#endif

/*
 * Zero the whole array (every byte of every slot). After this, no slot is present
 * (bit 31 clear) and every field reads 0. Clactors_Reset is an alias. NULL is a
 * no-op.
 */
void Clactors_Init(ClactorsArray *a);
void Clactors_Reset(ClactorsArray *a);

/* Borrowed pointer to a slot, NULL when out of range. Valid for the array's
 * lifetime (slots are never moved). */
ClactorsRecord       *Clactors_At      (ClactorsArray *a, int slot);
const ClactorsRecord *Clactors_ConstAt (const ClactorsArray *a, int slot);

/* ------------------------------------------------------------------ */
/* slot <- entity association (PORT-SIDE, +0x20)                       */
/* ------------------------------------------------------------------ */

/*
 * Associate render `slot` with `entityIndex`: write the entity index at +0x20 and
 * set the pinned present bit (bit 31) at +0x28. The coordinator calls this from
 * entity spawn. Returns CLACTORS_OK, or CLACTORS_ERR_ARG for a NULL array or a
 * slot outside 0..511.
 */
int Clactors_Link(ClactorsArray *a, int slot, int entityIndex);

/* Clear the present bit on `slot` (the render object is no longer live). The +0x20
 * back-pointer is left in place; test Clactors_IsLinked, not Clactors_GetEntity,
 * to decide whether a slot is live. Returns CLACTORS_OK or CLACTORS_ERR_ARG. */
int Clactors_Unlink(ClactorsArray *a, int slot);

/* The entity index stored at +0x20 (the raw port-side back-pointer). Returns
 * CLACTORS_ERR_ARG for a bad slot; otherwise the stored int32 (0 for a slot that
 * was never linked — check Clactors_IsLinked for liveness). */
int Clactors_GetEntity(const ClactorsArray *a, int slot);

/* 1 when the slot carries the present bit (bit 31), else 0. 0 for a bad slot. */
int Clactors_IsLinked(const ClactorsArray *a, int slot);

/* ------------------------------------------------------------------ */
/* Model handle (+0x24, PINNED)                                        */
/* ------------------------------------------------------------------ */

int      Clactors_SetModelHandle(ClactorsArray *a, int slot, int32_t handle);
int32_t  Clactors_GetModelHandle(const ClactorsArray *a, int slot);

/* ------------------------------------------------------------------ */
/* Render flags (+0x28, PINNED)                                        */
/* ------------------------------------------------------------------ */

int      Clactors_SetFlags(ClactorsArray *a, int slot, uint32_t flags);
uint32_t Clactors_GetFlags(const ClactorsArray *a, int slot);
int      Clactors_OrFlags (ClactorsArray *a, int slot, uint32_t mask);
int      Clactors_AndFlags(ClactorsArray *a, int slot, uint32_t mask);
/* 1 when every bit in `mask` is set on the slot, else 0 (0 for a bad slot). */
int      Clactors_HasFlag (const ClactorsArray *a, int slot, uint32_t mask);

/* ------------------------------------------------------------------ */
/* Camera-record angles (+0x10 pitch, +0x0c yaw, PINNED)               */
/* ------------------------------------------------------------------ */
/*
 * The camera client-actor record carries the camera entity's view angles as
 * floats in RADIANS: pitch at +0x10, yaw at +0x0c (camera.md §3). These are the
 * fields the shipping entity delta fills (SV_WriteEntityDelta mask 0x40 pitch /
 * 0x80 yaw -> CL_ReadEntityDelta -> record +0x10 / +0x0c) and that
 * CL_UpdateConsolePlayerCamera COPY_ONLY copies to the render view. The accessors
 * store the IEEE-754 bits little-endian, matching the retail record bytes.
 *
 * Set returns CLACTORS_OK or CLACTORS_ERR_ARG (NULL array / slot outside 0..511);
 * Get returns 0.0f for a bad slot.
 */
int   Clactors_SetAnglePitch(ClactorsArray *a, int slot, float pitchRad);
float Clactors_GetAnglePitch(const ClactorsArray *a, int slot);
int   Clactors_SetAngleYaw  (ClactorsArray *a, int slot, float yawRad);
float Clactors_GetAngleYaw  (const ClactorsArray *a, int slot);

/*
 * Faithful COPY_ONLY record selection (CL_UpdateConsolePlayerCamera, decomp
 * 0x414ff0 (snapshot 19135-19148)): return the first slot whose render flags carry BOTH present
 * (bit 31) and camera (bit 30) — the camera entity's own render record — else -1.
 * The retail COPY_ONLY path indexes the view record by this scan, so the view
 * reads the camera entity's record rather than the console player's. The scan
 * walks slots low-to-high exactly as the retail loop does (decomp 19229-19234).
 * NULL array yields -1.
 */
int Clactors_FindCameraSlot(const ClactorsArray *a);

#ifdef __cplusplus
}
#endif

#endif /* TNP_CLACTORS_H */
