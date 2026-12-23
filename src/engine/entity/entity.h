/*
 * entity.h — the runtime `Entity` (444 bytes) and its 512-slot pool: subsystem 7
 * (ENT) of the Take No Prisoners port, Phase 3.
 *
 * WHY THIS EXISTS. The pcode VM reads and writes entity members as raw dword
 * indices — `base + (entityIndex * 0x6f + memberIndex) * 4` (PC_Interpret
 * FUN_00455a40 cases 0x32..0x36 / 0x4b..0x4f, entity-members.md §0) — so the VM
 * needs a real 444-byte-per-entity array to address. `PcodeVm_SetSelfEntity`
 * takes such a buffer; this module produces and populates them.
 *
 * WHICH ARRAY. There are two actor-ish arrays in the original and only one of
 * them is the VM's:
 *   DAT_005245d0  512 x 444 (0x1bc)  THE entity array. `MM_Malloc(0x37800,
 *                 "a_actors")`, 0x37800/444 = 512 exactly; `EntityFromIndex(i)`
 *                 = base + i*0x1bc; the only array the member opcodes index.
 *                 This module models THIS one.
 *   DAT_005253cc  stride 0xb0        the render-object array (animation.md §9,
 *                 actor-defs.md §4.3: +0x24 model handle, +0x28 render flags,
 *                 +0x2c render type). Not an entity, not VM-addressable, and
 *                 deliberately NOT modelled here.
 *
 * EVIDENCE (every offset below is graded; nothing here is guessed):
 *   research/notes/analysis/actor-entity.md      §0/§1 storage, §3 field map,
 *                                                §4 flag word, §5 the +0x08 union
 *   research/notes/analysis/entity-axis.md       §0 yaw/pitch/roll ruling (+0xa4/a8/ac)
 *   research/notes/analysis/entity-members.md    §0 the 4*m member rule, §1 port contract
 *   research/notes/analysis/actor-defs.md        §4 spawn flow, §4.1 spawn-key handlers
 *   research/notes/analysis/map-geometry.md      §6 world actors + KV pool
 *   decomp FUN_00401370 (entity initialiser), FUN_00401460 (Actor_Create),
 *   SV_SpawnWorldActors FUN_00497620, spawn-key handlers FUN_00498080..FUN_004981a0,
 *   and the dispatch table itself read out of the shipped image at VA 0x0051ab90.
 *
 * PINNED vs UNKNOWN. Every offset this module writes is PINNED, i.e. backed by a
 * writer/reader at that offset in the binary. Offsets whose *initial value* is
 * pinned but whose meaning is not established are marked "value PINNED, meaning
 * UNKNOWN" and are still written, because a wrong initial value is a wrong
 * entity. Everything else is left zero and listed as UNKNOWN below — the port
 * does not invent fields.
 *
 * PORT DECISIONS (deviations from the original, recorded not hidden):
 *   PD-E1  allocation window. The original's round-robin cursor wraps at
 *          `base + 0xdd91`, i.e. ~128 slots of the 512 (actor-entity.md §0.2 and
 *          open question 2 — the reason is not established). Reproducing that
 *          would make 384 slots unallocatable for an unexplained reason, so the
 *          port scans the whole 512-slot array. The in-use test (bit 31 of
 *          +0x11c) and the pending-destruction takeover (bit 25) are reproduced
 *          exactly.
 *   PD-E2  no Sys_Error. `Actor_Create` calls `Sys_Error("Ran out of actors\n")`
 *          when the scan returns to its start. The port returns ENTITY_ERR_FULL
 *          and lets the caller decide.
 *   PD-E3  netgame gates are not modelled. `SV_SpawnWorldActors` only instantiates
 *          `actortype` actors when a multiplayer flag is set
 *          (`_DAT_006c188c != 0.0`) and `SV_CheckModeAllowed` passes. This slice
 *          has no server mode, so every spawn-relevant actor is spawned and the
 *          gate is reported as not-applied in the stats.
 *   PD-E4  `name` / `actortype` are deferred at spawn time because the object
 *          string table is not bound during ENT. The engine's post-spawn pass
 *          (Engine_InternEntityNames, after PC binds SCRIPTS.RPC) interns each
 *          live entity's map `name` KV through Object_StringIndex and writes the
 *          index to +0x1c, reproducing FUN_00459d70/FUN_004980c0; a miss stays
 *          0 as in retail. `actortype` is used for script binding, not +0x1c.
 *   PD-E5  allocation is the caller's. The original `MM_Malloc`'d the array with
 *          tag "a_actors". `EntityPool` is a plain object the caller may place in
 *          static storage, the zone or the heap; this lane links nothing.
 *          It is ~222 KB, so never put one on a stack.
 *
 * Platform surface: none. No libc beyond <stdint.h>/<stddef.h>, no PAL, no zone,
 * no resource — the module is pure computation over caller-owned memory, so it
 * adds nothing to `make boundary`. The test harness in tests/ is allowed stdio
 * and the resource/zone layers; this file is not.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. Decompiled
 * bodies are cited by address as specification only; nothing here is copied from
 * the binary.
 */
#ifndef TNP_ENTITY_H
#define TNP_ENTITY_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../map/map.h"   /* Map, MapWorldActor, MapKeyValuePair — read-only use */

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Pinned geometry                                                     */
/* ------------------------------------------------------------------ */

/*
 * Entity stride and size: 0x1bc = 444. Pinned by `EntityFromIndex`
 * (FUN_00401310: base + i*0x1bc), by the allocation `MM_Malloc(0x37800,
 * "a_actors")` (0x37800 / 444 = 512), and independently by the pcode member
 * arithmetic `0x6f * 4`. actor-entity.md §0.1/§1, entity-members.md §0.
 */
#define ENTITY_SIZE_BYTES   444
#define ENTITY_STRIDE_BYTES 444

/* 512 slots: 0x37800 / 444. actor-entity.md §0.1. */
#define ENTITY_MAX_SLOTS    512

/*
 * The member operand of the I_EXM / I_DPM opcodes is a DWORD index, so member m
 * lives at byte
 * 4*m and the array is 111 members wide. The binary does NOT bound-check m
 * (entity-members.md §0: m >= 111 silently walks into the next entity); the port
 * rejects it, matching PC_ENTITY_MEMBER_COUNT in pcode/vm.h.
 */
#define ENTITY_MEMBER_COUNT (ENTITY_SIZE_BYTES / 4)   /* 111 */

/* Degrees -> radians. The literal is the one in the spawn-key handlers
 * (0x4980a0/0x4980e0/0x498110: `fVar1 * 0.017453293005625408`, an x87 double
 * multiply whose result is stored as a float). The start-spot path in
 * SV_SpawnWorldActors uses the float literal 0.017453292f instead; both are
 * recorded, and Entity_DegToRad reproduces the handler form. */
#define ENTITY_DEG_TO_RAD_D 0.017453293005625408
#define ENTITY_DEG_TO_RAD_F 0.017453292f

/* ------------------------------------------------------------------ */
/* Pinned field offsets (byte offsets from the entity base)            */
/* ------------------------------------------------------------------ */
/*
 * PINNED  — a writer or reader at this offset is identified in the binary.
 * value   — the initial value written by the entity initialiser FUN_00401370 is
 *           pinned even where the field's meaning is not.
 *
 *   offset  grade            meaning / initial value
 *   ------  ---------------  -----------------------------------------------
 *   +0x00   PINNED           animation state, previous      SEQ_SetNextState
 *   +0x04   PINNED           animation state, current       SEQ_SetNextState
 *   +0x08   PINNED           class-keyed union: polyobj index when +0x11c bit 15
 *                            is set, animation frame index otherwise (0x4976b8
 *                            writes the polyobj index together with 0x8000)
 *   +0x0c   PINNED           animation end time (float)
 *   +0x10   PINNED           speed (float)
 *   +0x14   UNKNOWN          not characterised (backing-audit residual)
 *   +0x18   UNKNOWN          not characterised
 *   +0x1c   PINNED           string-table index (int), NOT a char*   init 0
 *   +0x20   PINNED           floor-align / camera reference          init -1
 *   +0x24   PINNED           spawner index                           init -1
 *   +0x28   UNKNOWN          not characterised — NOTE: the in-use flag is NOT
 *                            here, it is +0x11c bit 31 (actor-entity.md §4)
 *   +0x2c   UNKNOWN          not characterised
 *   +0x30   UNKNOWN          not characterised
 *   +0x34   UNKNOWN          not characterised
 *   +0x38   PINNED write     third float of the `centroid` KV        init 0
 *   +0x3c   PINNED write     second float of the `centroid` KV       init 0
 *   +0x40..+0x50 UNKNOWN      not characterised
 *   +0x54   PINNED           type mask A (countActors/findActors arg 1)
 *   +0x58   PINNED           type mask B (countActors/findActors arg 2)
 *   +0x5c..+0x60 UNKNOWN      not characterised
 *   +0x64   PINNED           next-think time (float)      init = level clock
 *   +0x68   PINNED           origin x                     init = spawn x
 *   +0x6c   PINNED           origin y                     init = spawn y
 *   +0x70   PINNED           origin z                     init = spawn z
 *   +0x74   PINNED           velocity x                   init 0
 *   +0x78   PINNED           velocity y                   init 0
 *   +0x7c   PINNED           velocity z                   init 0
 *   +0x80..+0x88 UNKNOWN      not characterised
 *   +0x8c..+0xa0 UNKNOWN      not characterised
 *   +0xa4   PINNED           yaw   (heading in XY)        init = spawn yaw
 *   +0xa8   PINNED           pitch (elevation)            init = spawn pitch
 *   +0xac   PINNED           roll  (bank)                 init = spawn roll
 *   +0xb0..+0xd8 UNKNOWN      not characterised
 *   +0xdc   PINNED           collider radius              init 2.0
 *   +0xe0   PINNED           collider height              init 2.0
 *   +0xe4   value PINNED     init 0.5, meaning UNKNOWN
 *   +0xe8   PINNED           mass (probable)              init 1.0
 *   +0xec   PINNED           health (int)                 init 0
 *   +0xf0..+0x10c UNKNOWN      not characterised
 *   +0x110  PINNED write     first float of the `centroid` KV        init 0
 *   +0x114..+0x118 UNKNOWN     not characterised
 *   +0x11c  PINNED           flag word, see ENTITY_FLAG_*  init 0x88000000
 *   +0x120  PINNED           bit 0 = has a PCsav block     init 0
 *   +0x124  PINNED write     `hscale` KV float                       init 1.0
 *   +0x128  PINNED write     `vscale` KV float                       init 1.0
 *   +0x12c  UNKNOWN          not characterised
 *   +0x130  value PINNED     init 2; cleared to 0 by the `pitch` and `yaw`
 *                            spawn-key handlers; meaning UNKNOWN
 *   +0x134  PINNED           keyed-value store index = the world-actor index
 *                            of the map actor that spawned this entity  init -1
 *   +0x138  PINNED           item inventory chain head, -1 terminated    init -1
 *   +0x13c  value PINNED     init -1, meaning UNKNOWN
 *   +0x140  PINNED           weapon inventory chain head, -1 terminated  init -1
 *   +0x144  value PINNED     init -1, meaning UNKNOWN
 *   +0x148  value PINNED     init -1, meaning UNKNOWN
 *   +0x14c..+0x150 UNKNOWN    not characterised
 *   +0x154..+0x16c UNKNOWN    not characterised (backing-audit residual)
 *   +0x170..+0x170 UNKNOWN    not characterised
 *   +0x174  PINNED           animation speed multiplier (float)  init 1.0
 *   +0x178..+0x18c UNKNOWN    not characterised
 *   +0x190..+0x1a0 UNKNOWN    engine-private, not characterised
 *   +0x1a4  PINNED           actor-grid prev link          init 0
 *   +0x1a8  PINNED           actor-grid next link          init 0
 *   +0x1ac  UNKNOWN          not characterised
 *   +0x1b0  PINNED           PCsav suspension block        init 0
 *   +0x1b4  value PINNED     init -1, meaning UNKNOWN
 *   +0x1b8  value PINNED     int16 init -1, meaning UNKNOWN
 *   +0x1ba  UNKNOWN          not characterised
 *
 * Script-visible members stop at +0x18f: SCRIPTS.RPC declares `entsize` 400
 * (actor-entity.md §3/§8), so members 100..110 are engine-private bytes that the
 * VM can still address but no shipped script touches.
 */

#define ENTITY_O_STATE_PREV      0x00u  /* PINNED */
#define ENTITY_O_STATE           0x04u  /* PINNED */
#define ENTITY_O_UNION_08        0x08u  /* PINNED: polyobj index | anim frame index */
#define ENTITY_O_ANIM_END        0x0cu  /* PINNED (float) */
#define ENTITY_O_SPEED           0x10u  /* PINNED (float) */
#define ENTITY_O_STRING_INDEX    0x1cu  /* PINNED (string-table index) */
#define ENTITY_O_FLOORREF        0x20u  /* PINNED, init -1 */
#define ENTITY_O_SPAWNER         0x24u  /* PINNED, init -1 */
#define ENTITY_O_CENTROID_Z      0x38u  /* PINNED write (`centroid` 3rd float) */
#define ENTITY_O_CENTROID_Y      0x3cu  /* PINNED write (`centroid` 2nd float) */
#define ENTITY_O_TYPEMASK_A      0x54u  /* PINNED */
#define ENTITY_O_TYPEMASK_B      0x58u  /* PINNED */
#define ENTITY_O_NEXT_THINK      0x64u  /* PINNED (float) */
#define ENTITY_O_ORIGIN_X        0x68u  /* PINNED */
#define ENTITY_O_ORIGIN_Y        0x6cu  /* PINNED */
#define ENTITY_O_ORIGIN_Z        0x70u  /* PINNED */
#define ENTITY_O_VELOCITY_X      0x74u  /* PINNED */
#define ENTITY_O_VELOCITY_Y      0x78u  /* PINNED */
#define ENTITY_O_VELOCITY_Z      0x7cu  /* PINNED */
#define ENTITY_O_YAW             0xa4u  /* PINNED — entity-axis.md §0 */
#define ENTITY_O_PITCH           0xa8u  /* PINNED — entity-axis.md §0 */
#define ENTITY_O_ROLL            0xacu  /* PINNED — entity-axis.md §0 */
#define ENTITY_O_RADIUS          0xdcu  /* PINNED, init 2.0 */
#define ENTITY_O_HEIGHT          0xe0u  /* PINNED, init 2.0 */
#define ENTITY_O_E4              0xe4u  /* value PINNED (0.5), meaning UNKNOWN */
#define ENTITY_O_MASS            0xe8u  /* PINNED (probable), init 1.0 */
#define ENTITY_O_HEALTH          0xecu  /* PINNED */
#define ENTITY_O_CENTROID_X      0x110u  /* PINNED write (`centroid` 1st float) */
#define ENTITY_O_FLAGS           0x11cu  /* PINNED, init 0x88000000 */
#define ENTITY_O_PCSAV_FLAG      0x120u  /* PINNED */
#define ENTITY_O_HSCALE          0x124u  /* PINNED write, init 1.0 */
#define ENTITY_O_VSCALE          0x128u  /* PINNED write, init 1.0 */
#define ENTITY_O_ANGLE_DIRTY     0x130u  /* value PINNED (init 2), meaning UNKNOWN */
#define ENTITY_O_KV_INDEX        0x134u  /* PINNED: world-actor index, init -1 */
#define ENTITY_O_ITEM_CHAIN      0x138u  /* PINNED, init -1 */
#define ENTITY_O_13C             0x13cu  /* value PINNED (-1), meaning UNKNOWN */
#define ENTITY_O_WEAPON_CHAIN    0x140u  /* PINNED, init -1 */
#define ENTITY_O_144             0x144u  /* value PINNED (-1), meaning UNKNOWN */
#define ENTITY_O_148             0x148u  /* value PINNED (-1), meaning UNKNOWN */
#define ENTITY_O_ANIM_SPEED      0x174u  /* PINNED (float), init 1.0 */
#define ENTITY_O_GRID_PREV       0x1a4u  /* PINNED, init 0 */
#define ENTITY_O_GRID_NEXT       0x1a8u  /* PINNED, init 0 */
#define ENTITY_O_PCSAV           0x1b0u  /* PINNED, init 0 */
#define ENTITY_O_1B4             0x1b4u  /* value PINNED (-1), meaning UNKNOWN */
#define ENTITY_O_1B8_I16         0x1b8u  /* value PINNED (int16 -1), meaning UNKNOWN */

/* Pinned initial values from the entity initialiser FUN_00401370. */
#define ENTITY_INIT_FLAGS        0x88000000u /* bit 31 in use | bit 27 (meaning UNKNOWN) */
#define ENTITY_INIT_RADIUS       2.0f
#define ENTITY_INIT_HEIGHT       2.0f
#define ENTITY_INIT_E4           0.5f
#define ENTITY_INIT_MASS         1.0f
#define ENTITY_INIT_HSCALE       1.0f
#define ENTITY_INIT_VSCALE       1.0f
#define ENTITY_INIT_ANIM_SPEED   1.0f
#define ENTITY_INIT_ANGLE_DIRTY  2
#define ENTITY_INIT_NEG1         (-1)

/* ------------------------------------------------------------------ */
/* Flag word +0x11c (actor-entity.md §4)                              */
/* ------------------------------------------------------------------ */

#define ENTITY_FLAG_IN_USE          0x80000000u /* bit 31 — the "present/live" bit.
                                                 * NOT at +0x28: the flag word is
                                                 * +0x11c (actor-entity.md §0.3/§4) */
#define ENTITY_FLAG_PENDING_DESTROY 0x02000000u /* bit 25 — serviced by the allocator */
#define ENTITY_FLAG_UNKNOWN_27      0x08000000u /* bit 27 — set by the initialiser,
                                                 * meaning not established */
#define ENTITY_FLAG_BLOCK_GRID      0x00010000u /* bit 16: Actor_GridLink tests 0x14000 */
#define ENTITY_FLAG_GRID_LINKED     0x00004000u /* bit 14 — linked into the actor grid */
#define ENTITY_FLAG_POLYOBJ         0x00008000u /* bit 15 — selects the +0x08 polyobj arm */
#define ENTITY_FLAG_SOLID           0x00000004u /* bit 2 — other movers collide with it */

/* ------------------------------------------------------------------ */
/* Result codes                                                        */
/* ------------------------------------------------------------------ */

typedef enum entity_result {
    ENTITY_OK        =  0,
    ENTITY_ERR_ARG   = -1,  /* NULL argument / slot out of range            */
    ENTITY_ERR_FULL  = -2,  /* no free slot in the pool (PD-E2)             */
    ENTITY_ERR_RANGE = -3   /* member index outside 0..ENTITY_MEMBER_COUNT-1 */
} entity_result;

/* Stable text for an entity_result. Static storage, never NULL. */
const char *Entity_StatusText(entity_result r);

/* ------------------------------------------------------------------ */
/* Entity                                                              */
/* ------------------------------------------------------------------ */

/*
 * One entity: exactly 444 raw bytes, little-endian, byte-compatible with the
 * retail array on any host (all access is byte-wise, so there is no alignment or
 * strict-aliasing exposure and no host-endianness dependency).
 */
typedef struct Entity {
    uint8_t bytes[ENTITY_SIZE_BYTES];
} Entity;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(Entity) == ENTITY_SIZE_BYTES,
               "Entity must stay 444 bytes: the pcode VM indexes it as 111 dwords");
_Static_assert(ENTITY_MAX_SLOTS * ENTITY_STRIDE_BYTES == 0x37800u,
               "512 slots x 444 must equal the engine's 0x37800 a_actors allocation");
#endif

/*
 * Reset one entity to the pinned initial state (FUN_00401370): zero the whole
 * 444 bytes, then apply the pinned initial values — +0x11c = 0x88000000, radius
 * and height 2.0, +0xe4 0.5, mass / hscale / vscale / anim-speed 1.0, the -1
 * sentinels at +0x20/+0x24/+0x134/+0x138/+0x13c/+0x140/+0x144/+0x148/+0x1b4 and
 * the int16 -1 at +0x1b8, +0x130 = 2. The next-think field +0x64 is set to 0;
 * the engine writes the level clock there, use Entity_InitTimed for that.
 * NULL is a no-op.
 */
void Entity_Init(Entity *e);

/* As Entity_Init but with the pinned +0x64 next-think value (the engine stores
 * the level clock DAT_006bc64c; the port takes it as a parameter because this
 * lane owns no clock). */
void Entity_InitTimed(Entity *e, float nextThink);

/* --- raw member access (the VM's view: dword index m at byte 4*m) --------- */

/*
 * Map a member index to its byte offset. Returns ENTITY_OK and *outOffset = 4*m
 * for m in [0, ENTITY_MEMBER_COUNT) — i.e. every accepted member lies wholly
 * inside the 444 bytes (largest accepted offset 440, last byte 443) — or
 * ENTITY_ERR_RANGE for m >= 111, which the original would have let spill into
 * the next entity.
 */
int Entity_MemberOffset(unsigned memberIndex, size_t *outOffset);

/* The accessors below are inline because the script VM, the movers and the finders call
 * them hundreds of thousands of times per second. A little-endian host loads the dword
 * straight from the retail bytes; any other host assembles it byte by byte. */
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define ENTITY_LE_HOST 1
#else
#define ENTITY_LE_HOST 0
#endif

static inline uint32_t Entity_GetRaw(const Entity *e, unsigned memberIndex)
{
    const uint8_t *p;
    uint32_t       v;

    if (e == NULL || memberIndex >= (unsigned)ENTITY_MEMBER_COUNT)
        return 0;
    p = e->bytes + (size_t)memberIndex * 4u;
    if (ENTITY_LE_HOST)
        memcpy(&v, p, sizeof v);
    else
        v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
            ((uint32_t)p[3] << 24);
    return v;
}

/* Port: goes up whenever an entity comes into being or ceases to be, a brush or solid, or
 * gets another height, by any of the setters here. Whoever keeps a list of the actors in the way (world_collide.c) knows
 * by it that the list is out of date. The script VM writes members directly and is not
 * counted; no script runs while such a list is kept. */
extern uint32_t Entity_roleChanges;
#define ENTITY_ROLE_BITS (ENTITY_FLAG_IN_USE | ENTITY_FLAG_POLYOBJ | ENTITY_FLAG_SOLID)

static inline int Entity_SetRaw(Entity *e, unsigned memberIndex, uint32_t bits)
{
    uint8_t *p;

    if (e == NULL)
        return ENTITY_ERR_ARG;
    if (memberIndex >= (unsigned)ENTITY_MEMBER_COUNT)
        return ENTITY_ERR_RANGE;
    if (memberIndex == ENTITY_O_FLAGS / 4u &&
        ((Entity_GetRaw(e, memberIndex) ^ bits) & ENTITY_ROLE_BITS) != 0u)
        Entity_roleChanges++;
    if (memberIndex == ENTITY_O_HEIGHT / 4u && Entity_GetRaw(e, memberIndex) != bits)
        Entity_roleChanges++;
    p = e->bytes + (size_t)memberIndex * 4u;
    if (ENTITY_LE_HOST) {
        memcpy(p, &bits, sizeof bits);
    } else {
        p[0] = (uint8_t)bits;
        p[1] = (uint8_t)(bits >> 8);
        p[2] = (uint8_t)(bits >> 16);
        p[3] = (uint8_t)(bits >> 24);
    }
    return ENTITY_OK;
}

static inline float Entity_GetFloat(const Entity *e, unsigned memberIndex)
{
    uint32_t bits = Entity_GetRaw(e, memberIndex);
    float    f;

    memcpy(&f, &bits, sizeof f);
    return f;
}

static inline int Entity_SetFloat(Entity *e, unsigned memberIndex, float value)
{
    uint32_t bits;

    memcpy(&bits, &value, sizeof bits);
    return Entity_SetRaw(e, memberIndex, bits);
}

static inline int32_t Entity_GetInt(const Entity *e, unsigned memberIndex)
{ return (int32_t)Entity_GetRaw(e, memberIndex); }
static inline int Entity_SetInt(Entity *e, unsigned memberIndex, int32_t value)
{ return Entity_SetRaw(e, memberIndex, (uint32_t)value); }

/* --- typed accessors for the pinned fields ------------------------------- */

static inline void Entity_SetVec3(Entity *e, unsigned byteOff, float a, float b, float c)
{
    if (e != NULL) {
        Entity_SetFloat(e, byteOff / 4u, a);
        Entity_SetFloat(e, byteOff / 4u + 1u, b);
        Entity_SetFloat(e, byteOff / 4u + 2u, c);
    }
}
static inline void Entity_GetVec3(const Entity *e, unsigned byteOff, float out[3])
{
    if (out != NULL) {                  /* a NULL entity reads as zeros, like GetRaw */
        out[0] = Entity_GetFloat(e, byteOff / 4u);
        out[1] = Entity_GetFloat(e, byteOff / 4u + 1u);
        out[2] = Entity_GetFloat(e, byteOff / 4u + 2u);
    }
}

static inline void Entity_SetOrigin(Entity *e, float x, float y, float z)
{ Entity_SetVec3(e, ENTITY_O_ORIGIN_X, x, y, z); }
static inline void Entity_GetOrigin(const Entity *e, float out[3])
{ Entity_GetVec3(e, ENTITY_O_ORIGIN_X, out); }
static inline void Entity_SetVelocity(Entity *e, float x, float y, float z)
{ Entity_SetVec3(e, ENTITY_O_VELOCITY_X, x, y, z); }
static inline void Entity_GetVelocity(const Entity *e, float out[3])
{ Entity_GetVec3(e, ENTITY_O_VELOCITY_X, out); }
/* Angles are RADIANS, in the pinned axis order {yaw +0xa4, pitch +0xa8, roll +0xac}
 * (entity-axis.md §0). */
static inline void Entity_SetAngles(Entity *e, float yaw, float pitch, float roll)
{ Entity_SetVec3(e, ENTITY_O_YAW, yaw, pitch, roll); }
static inline void Entity_GetAngles(const Entity *e, float out[3])
{ Entity_GetVec3(e, ENTITY_O_YAW, out); }

static inline int32_t Entity_Health(const Entity *e)
{ return Entity_GetInt(e, ENTITY_O_HEALTH / 4u); }
static inline void Entity_SetHealth(Entity *e, int32_t health)
{ Entity_SetInt(e, ENTITY_O_HEALTH / 4u, health); }
/* +0x134 world-actor index, -1 when none */
static inline int32_t Entity_KVIndex(const Entity *e)
{ return Entity_GetInt(e, ENTITY_O_KV_INDEX / 4u); }
static inline void Entity_SetKVIndex(Entity *e, int32_t worldActorIndex)
{ Entity_SetInt(e, ENTITY_O_KV_INDEX / 4u, worldActorIndex); }

static inline uint32_t Entity_Flags(const Entity *e)
{ return Entity_GetRaw(e, ENTITY_O_FLAGS / 4u); }
static inline int Entity_HasFlag(const Entity *e, uint32_t mask)
{ return (Entity_Flags(e) & mask) != 0u; }
static inline void Entity_SetFlags(Entity *e, uint32_t flags)
{ Entity_SetRaw(e, ENTITY_O_FLAGS / 4u, flags); }
static inline void Entity_OrFlags(Entity *e, uint32_t mask)
{ Entity_SetFlags(e, Entity_Flags(e) | mask); }
static inline void Entity_AndFlags(Entity *e, uint32_t mask)
{ Entity_SetFlags(e, Entity_Flags(e) & mask); }

/* The "present/live" test the engine applies everywhere: +0x11c bit 31. */
static inline int Entity_IsPresent(const Entity *e)
{ return Entity_HasFlag(e, ENTITY_FLAG_IN_USE); }

/* Degrees -> radians exactly as the spawn-key handlers do (double multiply,
 * float result). */
float Entity_DegToRad(float degrees);

/* ------------------------------------------------------------------ */
/* Spawn-key dispatch table (read out of the image at VA 0x0051ab90)   */
/* ------------------------------------------------------------------ */

/*
 * Apply one map key/value pair to a freshly spawned entity, exactly as
 * SV_SpawnWorldActors does for every KV whose name appears in the dispatch table
 * at 0x0051ab90. Case-insensitive key match, values parsed with the same
 * float-token scan the engine's CRT scanner performs.
 *
 *   key          effect (all offsets PINNED)
 *   ---------    ----------------------------------------------------------
 *   angle        +0xa4 yaw   = deg->rad          (handler 0x4980a0)
 *   name         deferred — needs the string interner (0x4980c0 -> +0x1c)
 *   pitch        +0x130 = 0; +0xa8 pitch = deg->rad (0x4980e0)
 *   yaw          +0x130 = 0; +0xac roll  = deg->rad (0x498110)
 *   hscale       +0x124 float                    (0x498140)
 *   vscale       +0x128 float                    (0x498160)
 *   height       +0xe0 collider height           (0x498180)
 *   radius       +0xdc collider radius           (0x4981a0)
 *   centroid     +0x110, +0x3c, +0x38 = "%g %g %g" in that order (0x4981c0);
 *                the field meanings are UNKNOWN, the write order is verbatim
 *                from the call site
 *   normal       recognised, NO effect — the handler at 0x4981f0 is an empty
 *                stub (a single `ret`), so `normal` is accepted and ignored at
 *                spawn time
 *   actortype    deferred — writes +0x1c only when it is still 0 (0x498080)
 *
 * NOTE on the key names: the KV called `yaw` writes +0xac, which entity-axis.md
 * rules is the entity's ROLL slot, and the KV called `angle` writes +0xa4, the
 * yaw slot. The key names are the mapper-facing spellings, not the axis names;
 * the offsets above are what the handlers actually write.
 *
 * The verdict distinguishes the four ways a KV can fail to write bytes, because
 * they mean different things to the port: "not in the table" is a key this slice
 * does not model at all, "deferred" is a known gap with a named owner (PD-E4),
 * "noop" is a pinned empty handler in the binary, and "bad value" is map data
 * the engine's own scanner would also have rejected. Collapsing them into one
 * counter is what made a real-map run report 1350 "ignored" keys that were
 * mostly unmodelled names such as `target` and `message`.
 */
typedef enum entity_key_result {
    ENTITY_KEY_NOT_IN_TABLE = 0, /* key is not one of the 0x0051ab90 names       */
    ENTITY_KEY_APPLIED      = 1, /* entity bytes were written                    */
    ENTITY_KEY_DEFERRED     = 2, /* recognised, needs the string interner (PD-E4) */
    ENTITY_KEY_NOOP         = 3, /* recognised, the handler is a pinned `ret`     */
    ENTITY_KEY_BAD_VALUE    = 4  /* recognised, value did not parse, nothing was  */
} entity_key_result;             /* written (the engine's scanner rejects it too) */

int Entity_ApplySpawnKey(Entity *e, const char *key, const char *value);

/* ------------------------------------------------------------------ */
/* Pool                                                                */
/* ------------------------------------------------------------------ */

/*
 * 512 entity slots plus the allocation cursor. ~222 KB: allocate it statically,
 * in the zone, or on the heap — never on a stack (PD-E5).
 */
/* Optional host observers, called after a slot enters/leaves the live set.
 * PORT SEAM: retail has no such callback; it exists so the render-object
 * (CLACTORS) lane can mirror spawn/destroy without entity.c depending on it. */
typedef void (*EntityPoolSpawnFn)(void *user, const Entity *entity, int slot);
typedef void (*EntityPoolDestroyFn)(void *user, int slot);
/* Destroys an actor that is pending when its slot is wanted, with all that goes with it. */
typedef int (*EntityPoolReclaimFn)(void *pool, int slot);

typedef struct EntityPool {
    Entity   slots[ENTITY_MAX_SLOTS];
    uint32_t cursor;      /* next slot the round-robin scan examines (slot index) */
    uint32_t liveCount;   /* slots currently carrying ENTITY_FLAG_IN_USE          */
    uint32_t highWater;   /* port diagnostic: most slots ever live at once         */
    uint32_t exhausted;   /* port diagnostic: times a spawn found no free slot     */
    /* When each actor was last linked into the grid, for the order in which traces and
     * finders meet actors (retail: 0x402980 puts the actor at the head of its cell's list).
     * Set by Entity_Spawn and Entity_Linked. EntityPool_Init, that is every level, starts
     * the clock again, so it does not wrap: 2^32 is over a year of 100 links a second. */
    uint32_t linkClock;
    uint32_t linkedAt[ENTITY_MAX_SLOTS];
    EntityPoolSpawnFn   spawnObserver;   /* optional, may be NULL */
    EntityPoolDestroyFn destroyObserver; /* optional, may be NULL */
    void               *observerUser;
    EntityPoolReclaimFn reclaim;         /* NULL = Entity_Destroy */
} EntityPool;

void EntityPool_SetEventCallbacks(EntityPool *pool, EntityPoolSpawnFn spawn,
                                  EntityPoolDestroyFn destroy, void *user);

/* Reset every slot to the pinned initial state (all slots free) and the cursor
 * to 0. NULL is a no-op. */
void EntityPool_Init(EntityPool *pool);

/* Number of live slots. */
uint32_t EntityPool_LiveCount(const EntityPool *pool);

/*
 * Spawn one entity — the port of Actor_Create (FUN_00401460) + its initialiser
 * FUN_00401370. The slot is taken by a round-robin scan from the pool cursor:
 * a slot is free when +0x11c bit 31 is clear; a slot that is in use but flagged
 * ENTITY_FLAG_PENDING_DESTROY is reclaimed on the spot, exactly as the original
 * does. Origin and the three angle slots are written after the pinned reset.
 *
 * Returns the slot index (0..511) or ENTITY_ERR_FULL (PD-E2).
 */
int Entity_Spawn(EntityPool *pool,
                 float x, float y, float z,
                 float yaw, float pitch, float roll);

/* Release a slot: clears the in-use bit and the grid-linked bit and decrements
 * the live count. What else 0x402660 does (messages, inventory, subactors, brush) is
 * World_DestroyActor's: use that for an actor of the running game. */
void Entity_Destroy(EntityPool *pool, int slot);

/* The actor was linked just now: created, moved, pushed or linked by a script. */
static inline void Entity_Linked(EntityPool *pool, int slot)
{
    if (pool != NULL && (unsigned)slot < (unsigned)ENTITY_MAX_SLOTS)
        pool->linkedAt[slot] = ++pool->linkClock;
}

/* Borrowed pointer to a slot, NULL when out of range. The pointer stays valid
 * for the pool's lifetime (slots are never moved). */
static inline Entity *Entity_At(EntityPool *pool, int slot)
{
    return (pool == NULL || (unsigned)slot >= (unsigned)ENTITY_MAX_SLOTS)
               ? NULL : &pool->slots[slot];
}
static inline const Entity *Entity_ConstAt(const EntityPool *pool, int slot)
{
    return (pool == NULL || (unsigned)slot >= (unsigned)ENTITY_MAX_SLOTS)
               ? NULL : &pool->slots[slot];
}

/* 1 when the slot exists and carries the in-use bit, else 0. */
static inline int Entity_IsLive(const EntityPool *pool, int slot)
{ return Entity_IsPresent(Entity_ConstAt(pool, slot)); }

/*
 * The 444-byte base of one slot, ready for the VM:
 *     PcodeVm_SetSelfEntity(&vm, Entity_VMSelf(pool, slot));
 * Returns NULL for a bad slot. The buffer is BORROWED by the VM and must
 * outlive it — the pool must not be freed or re-Initialised while bound.
 * This returns void* on purpose: it keeps this lane free of any symbol from the
 * pcode lane, so nothing here has to be added to the engine link allowlist.
 */
void *Entity_VMSelf(EntityPool *pool, int slot);

/* The size of the buffer Entity_VMSelf hands out (444). Lets a caller assert the
 * two lanes agree without including both headers. */
size_t Entity_VMSelfSize(void);

/* ------------------------------------------------------------------ */
/* World-actor spawn                                                   */
/* ------------------------------------------------------------------ */

/* Per-class tallies of one Entity_World_Spawn pass. */
typedef struct EntityWorldSpawn {
    uint32_t worldActors;      /* Map.worldActorCount                        */
    uint32_t polyobjActors;    /* polyIndex >= 0  -> entities with +0x08 set  */
    uint32_t spawnPointActors; /* polyIndex < 0                               */
    uint32_t startSpots;       /* actortype == "startspot": recorded by the
                                * engine as a player start, NOT an entity     */
    uint32_t noActorType;      /* polyIndex < 0 with no actortype KV: the
                                * engine instantiates nothing for these       */
    uint32_t spawned;          /* entities created                            */
    uint32_t spawnFailed;      /* pool exhausted                              */
    uint32_t keysApplied;      /* KV hits that wrote entity bytes             */
    uint32_t keysDeferred;     /* KV hits recognised but not applied (PD-E4)  */
    uint32_t keysNoop;         /* KV hits whose handler is a pinned `ret`      */
    uint32_t keysBadValue;     /* KV hits whose value the scanner rejected     */
    uint32_t keysUnrecognised; /* KV names not in the 0x0051ab90 table at all  */
} EntityWorldSpawn;

/*
 * Spawn entities from a loaded map's world actors — the port of
 * SV_SpawnWorldActors (FUN_00497620), restricted to the parts that produce
 * entity bytes (the polyobj geometry pre-transform, the start-spot table and
 * the pcode class dispatch are other lanes' work).
 *
 * Rule, per the original:
 *   polyIndex >= 0   -> spawn an entity at the actor origin, write the polyobj
 *                       index at +0x08 and set +0x11c bit 15 (0x8000), exactly
 *                       as 0x4976b8..0x4976c8 does.
 *   polyIndex < 0    -> a spawn point. Only actors carrying an `actortype` KV
 *                       become entities; `actortype == "startspot"` does not
 *                       (the engine records it as a player start instead).
 *   every spawned entity gets +0x134 = its world-actor index (the keyed-value
 *                       store handle the pcode KV prims read) and has every one
 *                       of its KVs run through Entity_ApplySpawnKey, in map
 *                       order, exactly like the engine's KV/dispatch loop.
 *
 * Origin comes from the world-actor record (+0x04..+0x0c), heading from the
 * `angle` KV (yaw), `pitch` from `pitch` and the +0xac slot from `yaw` — see
 * Entity_ApplySpawnKey. The netgame gates are not modelled (PD-E3).
 *
 * `stats` may be NULL. Returns the number of entities spawned, or
 * ENTITY_ERR_ARG for a NULL pool/map.
 */
int Entity_World_Spawn(EntityPool *pool, const Map *map, EntityWorldSpawn *stats);

/* ------------------------------------------------------------------ */
/* Actor grid (Actor_GridLink / Actor_GridUnlink)                      */
/* ------------------------------------------------------------------ */
/*
 * The runtime actor grid — the third of the three parallel 256-unit cell grids
 * (actor-entity.md §1/§2, map-geometry.md §12 item 3). The engine keeps it as a
 * head array `DAT_005245d4 = MM_Malloc(rows*cols*4, "a_actorgrid")` of entity
 * POINTERS, with intrusive doubly-linked lists threaded through each entity at
 * +0x1a4 (prev) and +0x1a8 (next), and a "linked" marker in flag bit 14
 * (ENTITY_FLAG_GRID_LINKED). `Actor_GridLink` (FUN_00402980) and
 * `Actor_GridUnlink` (FUN_00402a60) insert into / remove from the cell the
 * entity's ORIGIN maps to:
 *
 *   cx = floor((entity[0x68] - originX) * 0.00390625);   // (x - originX) / 256
 *   cy = floor((entity[0x6c] - originY) * 0.00390625);   // (y - originY) / 256
 *   if (0 <= cx < cols && 0 <= cy < rows) cell = cy*cols + cx;
 *
 * PORT DECISION PD-G1 — index links, not pointers. The retail links and heads
 * are 32-bit POINTERS (ILP32). The port's entity pool is index-addressed and the
 * host may be 64-bit, where a pointer does not fit the 4-byte +0x1a4/+0x1a8
 * slots, so the port stores 32-bit SLOT INDICES there instead, with -1 as the
 * null sentinel (retail uses 0/null-pointer; slot 0 is a valid slot here). The
 * grid is engine-private (beyond SCRIPTS.RPC's entsize 400, so no shipped script
 * reads +0x1a4/+0x1a8), which makes the representation free to choose.
 *
 * PORT DECISION PD-G2 — the head array is caller-owned. `EntityGrid_Init` binds a
 * caller-supplied `heads` buffer of rows*cols int32 (the port's stand-in for the
 * engine's "a_actorgrid" allocation); the grid never allocates, matching the
 * allocation-is-the-caller's rule the pool already follows (PD-E5).
 *
 * PORT DECISION PD-G3 — faithful guards, clean traversal. The link guard
 * (`+0x11c & 0x14000 == 0`, i.e. not already linked and not grid-blocked) and the
 * unlink guard (`+0x11c & 0x4000 != 0`) are reproduced exactly, as is the
 * cell-recompute-from-current-origin on unlink (retail recomputes the cell in
 * both routines, so an entity that moved between link and unlink unlinks from its
 * NEW cell — reproduced, not "fixed"). The list splice itself is the clean
 * doubly-linked removal; retail's slightly odd traversal (unlink starts the walk
 * at head->next) is not observable and is not reproduced.
 */
#define ENTITY_GRID_CELL_SIZE  256.0f     /* map.h MAP_CELL_SIZE, actor-entity.md §2 */
#define ENTITY_GRID_CELL_SCALE 0.00390625f

typedef struct EntityGrid {
    uint32_t  cols;        /* X extent (DAT_006b5d54)                       */
    uint32_t  rows;        /* Y extent (DAT_006b5d98)                       */
    float     originX;     /* world origin of cell (0,0) (DAT_006b5dc0)     */
    float     originY;     /* world origin of cell (0,0) (DAT_006b5dc4)     */
    int32_t  *heads;       /* rows*cols cell heads: slot index, or -1 empty */
} EntityGrid;

/*
 * Bind a grid over `cols`*`rows` 256-unit cells whose (0,0) corner is at
 * (originX, originY). `heads` must point to at least rows*cols int32 slots and is
 * initialised to -1 (empty). The buffer is BORROWED and must outlive the grid.
 * NULL heads / zero extent leaves the grid inert (every link/unlink is a no-op).
 */
void EntityGrid_Init(EntityGrid *g, uint32_t cols, uint32_t rows,
                     float originX, float originY, int32_t *heads);

/* The cell index an entity's origin maps to, or -1 when it lies outside the grid
 * (the same bounds test Actor_GridLink applies before inserting). */
int Entity_GridCell(const EntityGrid *g, const Entity *e);

/*
 * Link / unlink one pool slot into / out of the cell its origin maps to, exactly
 * as Actor_GridLink / Actor_GridUnlink. Both are idempotent and never fault:
 *   - link:   no-op when the slot is already linked or grid-blocked (+0x11c &
 *             0x14000), or when its origin is outside the grid; otherwise insert
 *             at the cell head and set ENTITY_FLAG_GRID_LINKED.
 *   - unlink: no-op when the slot is not linked (+0x11c & 0x4000 clear) or its
 *             cell is empty; otherwise splice it out and clear the flag.
 * Returns ENTITY_OK on success (including the no-op cases), ENTITY_ERR_ARG for a
 * NULL grid/pool, a bad slot, or an uninitialised grid.
 */
int Entity_GridLink  (EntityGrid *g, EntityPool *pool, int slot);
int Entity_GridUnlink(EntityGrid *g, EntityPool *pool, int slot);

/* 1 when `slot` is currently threaded into the list of the cell its origin maps
 * to, else 0. This is the "findable in its cell" test the link/unlink prims need. */
int Entity_GridContains(const EntityGrid *g, const EntityPool *pool, int slot);

#ifdef __cplusplus
}
#endif

#endif /* TNP_ENTITY_H */
