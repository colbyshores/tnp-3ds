/*
 * physics.h — Take No Prisoners (Vampire engine) collision cell grids, the
 * swept-hull trace core and the SLIDE / STEP / SLOPE movement model: subsystem 13
 * (PHYS) of the port, Phase 3, slices C11 (grids + trace) and C12 (movement).
 *
 * C11 built the three parallel 256-unit 2-D collision cell grids (faces /
 * actors / polyobjs), defined the 420-byte move block, and swept a mover AABB
 * against the world face grid, recording the first hit in a trace slot.
 *
 * C12 (this slice) adds the movement model that sits around that trace, using the
 * CORRECTED arithmetic — the draft's slide model was refuted four ways by
 * verification/physics-audit.md §5.2 and its notes on #64/#65/#66/#70/#71, and
 * none of the refuted forms are reproduced here:
 *   Phys_SweepActorsAndPolyobjs  the mover sweep: polyobjs, faces, actors,
 *                                 nearest hit wins (PH_SweepActorsAndPolyobjs
 *                                 0x45fec0, note §5.2).
 *   Phys_SlideMove               the iterating slide loop (PH_SlideMove 0x460eb0,
 *                                 note §5.3 as corrected): origin advances
 *                                 delta*f*0.95, the remainder is
 *                                 (1-f)*horizontalProjection*ph_friction with
 *                                 delta.z forced to 0, capped at 2 iterations.
 *   Phys_StepUp / Phys_GroundIsWalkable
 *                                the 0.707 slope limit and the 1.0 / 0.25 step
 *                                heights (audit #70/#71).
 *   Phys_SlopeSlide              the constant-speed fall-line slide
 *                                 (PH_SlopeSlide 0x4612c0, note §5.4).
 *   Phys_ApplyGravity / Phys_ApplyFriction
 *                                the velocity tweaks around the loop (note §8,
 *                                audit #100).
 * Still NOT here: the collision-record ring, the PHC_* event stack, the pcode
 * event emissions and the mode-1 resolver that sequences all of them (they need
 * the entity and pcode lanes). Where the slide loop would push an event record,
 * the port records the hit in the trace slot only (PD-P9).
 *
 * STATUS: THE GAME DOES NOT USE THE TRACE AND MOVEMENT FUNCTIONS BELOW. Actors move
 * through src/engine/world/world_collide.c, a port of the whole mode-1 mover against live
 * actors and moved polyobjs; it takes only the grids, the cell accessors and PhysParams
 * from here. The functions remain for physics_selftest, and re-reading 0x461700, 0x45eee0
 * and 0x45ec80 for that port showed three statements in this header to be wrong:
 *   - face flag 0x100000 makes a floor walkable HOWEVER steep; it does not forbid steps
 *     (line 88904: landing is accepted for `flag || normal.z > 0.707`);
 *   - mover flag 0x800 means "grounded", and is set by landing on walkable floor (line
 *     89122), not by steep floor;
 *   - the mover bit that makes 0x10000 faces solid is read from +0x120 (block +0x48),
 *     not from +0x11c / flags0.
 * There is likewise no 1.0-unit step limit: the step height is the actor's +0x16c.
 *
 * EVIDENCE (every offset/constant below cites one of these; the audit is the
 * authority wherever it disagrees with the draft note):
 *   research/notes/analysis/physics-collision.md   — the corrected subsystem note
 *                                                    (move block §3, trace record
 *                                                    §3, grids §5, face gates §6.2).
 *   research/notes/verification/physics-audit.md   — the independent audit. Where
 *                                                    the draft and the audit differ
 *                                                    the audit wins; the rows that
 *                                                    matter to this slice are
 *                                                    #27 (block is 420 not 412),
 *                                                    #41/#53 (+0x1c is a hit
 *                                                    DISTANCE, not a 0..1 fraction),
 *                                                    #50/#51 (hit TYPE is +0x02,
 *                                                    not +0x01), #55/#56 (plane
 *                                                    DISTANCE is +0x30, not an
 *                                                    end-position component),
 *                                                    #43/#47 (three 80-byte slots
 *                                                    at +0x64/+0xb4/+0x104),
 *                                                    #70/#71 (slope 0.707, step
 *                                                    1.0/0.25).
 *   research/notes/analysis/map-geometry.md        — the face cell grid §5, the
 *                                                    three grids §12 item 3, the
 *                                                    256-unit cell size §5.2.
 *   src/engine/map/map.h                           — Map / MapFace / MapPlane /
 *                                                    MapVertex records (the ONLY
 *                                                    source of plane/face layout;
 *                                                    nothing here invents one).
 *
 * NAMING NOTE. The engine's `PH_TraceHull` (0x461700) is actually move mode 1,
 * the actor move resolver that applies gravity and calls the sweeps (audit #111);
 * the function that actually traces a hull and returns a hit is `PH_TraceAny`
 * (0x45fb00). The task asks for a trace primitive named `Phys_TraceHull`, so this
 * port provides `Phys_TraceHull` as the swept-hull-vs-face-grid trace (the
 * PH_TraceAny role), NOT the mode-1 resolver. The mode-1 resolver is the next
 * slice.
 *
 * PINNED vs PORT DECISION. PINNED = a writer/reader at that offset in the binary
 * (cited above). PORT DECISION (PD-Pn) = a deliberate, recorded deviation from
 * the original, listed inline and in physics/README.md.
 *
 * LAYOUT / HOST WIDTH. The move block and trace slot are laid out to the retail
 * ILP32 byte offsets and asserted with _Static_assert under
 * `UINTPTR_MAX == 0xffffffffu`. On a 64-bit host the pointer members (face /
 * owner / collision-chain) widen and the record grows — same field order, same
 * meaning — exactly as src/engine/map/map.h (PD-1) and src/engine/zone/zone.h
 * (PD-1) handle their records. Callers read fields by name, never by raw byte
 * offset, so the port is correct on either width; the byte-exact 420/80 contract
 * is the ILP32 one (PD-P0).
 *
 * Platform surface: PAL-free and libc-light. physics.c includes <stddef.h>,
 * <stdint.h> and <math.h> only, and uses just the whitelisted math intrinsics
 * (fabsf, sqrtf) plus the zone allocator (Zone_*) and the map accessors (Map_*),
 * so `make -C src/engine boundary` still sees only PAL_/Zone_/Map_/Resource_ and
 * the math intrinsics in this object. No bundled assets: the grids are built from
 * a caller-supplied loaded Map (which itself came from a user-mounted VPK).
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only — nothing here
 * is copied from the binary.
 */
#ifndef TNP_PHYSICS_H
#define TNP_PHYSICS_H

#include <stddef.h>
#include <stdint.h>

#include "../map/map.h"   /* Map, MapFace, MapPlane, MapVertex — read-only use */
#include "../zone/zone.h" /* Zone, Zone_TagAlloc (grid storage)                */

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Result codes                                                        */
/* ------------------------------------------------------------------ */

typedef enum phys_result {
    PHYS_OK         =  0,
    PHYS_ERR_ARG    = -1,  /* NULL argument                                */
    PHYS_ERR_MEMORY = -2,  /* zone allocation refused                      */
    PHYS_ERR_NOZONE = -3,  /* the map carries no zone to allocate the grids in */
    PHYS_ERR_DIMS   = -4   /* derived cell grid is implausibly large (map.c parity) */
} phys_result;

const char *Phys_StatusText(phys_result r);

/* ------------------------------------------------------------------ */
/* Pinned constants                                                    */
/* ------------------------------------------------------------------ */

/*
 * Cell size is exactly 256 world units: every grid path multiplies
 * `(coord - origin) * 0.00390625` (physics-collision.md §5.1, map-geometry.md
 * §5.2; audit #73). Same value as map.h MAP_CELL_SIZE; restated so the physics
 * lane does not depend on map.h's spelling.
 */
#define PHYS_CELL_SIZE   256.0f
#define PHYS_CELL_SCALE  0.00390625f

/*
 * The move block is 0x1a4 = 420 bytes (PINNED — audit #27: "0x1a4 is 420, not
 * 412"; proven by 0x461700 copying 0x69 dwords = 420 and 0x46d150's last write
 * at +0x1a0). The draft's "412" was an arithmetic error.
 */
#define PHYS_MOVE_BLOCK_BYTES 0x1a4u   /* 420 */

/*
 * Each trace-result slot is 80 bytes (0x50) — PINNED (audit #47: 0x45fb00 /
 * 0x45fec0 copy 0x14 dwords; the three slots are 0x50 apart). Only a 0x40-byte
 * payload is ever copied between slots by PH_RecordCollision (audit #48), so the
 * upper 16 bytes of a slot are local scratch and never transferred.
 */
#define PHYS_TRACE_SLOT_BYTES 0x50u    /* 80 */

/* Trace slot byte offsets inside the move block (PINNED — audit #43). */
#define PHYS_SLOT_A_OFFSET 0x64u
#define PHYS_SLOT_B_OFFSET 0xb4u
#define PHYS_SLOT_C_OFFSET 0x104u

/*
 * Trace-record field byte offsets (PINNED — corrected note §3 / audit §4). These
 * are offsets WITHIN a slot. The audit corrected three of the draft's readings:
 *   +0x02 (not +0x01) is the hit TYPE (audit #50/#51);
 *   +0x30 (not an end-position component) is the plane DISTANCE (audit #55/#56);
 *   +0x1c is a hit DISTANCE along the move, not a 0..1 fraction (audit #41/#53).
 */
#define PHYS_TR_HIT        0x00u  /* uint8  hit flag: cleared before a sweep, set on hit */
#define PHYS_TR_SUB01      0x01u  /* uint8  sub-result (NOT the type — audit #50)        */
#define PHYS_TR_TYPE       0x02u  /* uint8  hit type: 0 none, 1 face, 2 actor (audit #50)*/
#define PHYS_TR_SUB03      0x03u  /* uint8  trace sub-result / return code (audit #52)   */
#define PHYS_TR_DIST       0x1cu  /* float  hit DISTANCE along the move (audit #41/#53)  */
#define PHYS_TR_FACE       0x20u  /* ptr    hit face pointer                             */
#define PHYS_TR_NORMAL     0x24u  /* float[3] plane normal xyz                           */
#define PHYS_TR_PLANEDIST  0x30u  /* float  plane distance (audit #55/#56)               */
#define PHYS_TR_OWNER      0x3cu  /* ptr    owning polyobj / other actor                 */
#define PHYS_TR_UNUSED40   0x40u  /* +0x40..+0x4f unused; never copied (audit §4 row)    */

/* Hit type values (PINNED — audit #50). */
#define PHYS_HIT_NONE   0u
#define PHYS_HIT_FACE   1u
#define PHYS_HIT_ACTOR  2u

/*
 * Sweep mask bits at block+0x4c (PINNED meanings — physics-collision.md §3). The
 * derivation differs from the draft (audit #37): the entity builder defaults to 7
 * and the delta builder sets 0x800/0x801/0x811; the meanings below are what the
 * consumers test.
 */
#define PHYS_MASK_FACES            0x0001u /* world faces                       */
#define PHYS_MASK_ACTORS           0x0002u /* actors                            */
#define PHYS_MASK_POLYOBJS         0x0004u /* polyobjs                          */
#define PHYS_MASK_SUPPRESS_MSGS    0x800u  /* stop PHC_* records (still blocks) */

/*
 * Face flag gates inside the leaf test (PINNED — physics-collision.md §6.2). The
 * same bits are spelled MAP_FF_* in map.h; restated for the physics lane.
 */
#define PHYS_FF_DISAGREE     0x00000020u /* plane normal disagrees with winding  */
#define PHYS_FF_NOCLIP       0x00000800u /* non-solid: skip                     */
#define PHYS_FF_SKIP_UNLESS  0x00010000u /* skip unless mover flag 0x1000000     */
#define PHYS_MOVER_FLAG_1000000 0x01000000u /* entity flag that re-enables the above */

/* Facing epsilon: a face is only a candidate when the mover approaches its front
 * (physics-collision.md §6.2 uses -0.001 on the plane-z test). */
#define PHYS_FACE_EPS 0.001f

/*
 * Constants the movement model consumes. PINNED (audit #70/#71):
 *   slope limit 0.707 (cos 45°) on the ground-plane normal.z, with face flag
 *   0x100000, decides walkable vs steep — a steep floor sets mover flag 0x800;
 *   step-up is a hard 1.0-unit clearance test and a 0.25-unit lift (1.0 when
 *   standing on an actor).
 */
#define PHYS_SLOPE_LIMIT   0.707f  /* PINNED (audit #70) */
#define PHYS_STEP_CLEAR    1.0f    /* PINNED (audit #71) */
#define PHYS_STEP_LIFT     0.25f   /* PINNED (audit #71) */

/* Anti-jitter shrink factors (PINNED — physics-collision.md §5.3, audit #67:
 * 0.95 appears only in the slide loop, 0.99 in the slide loop and the slope
 * slide; mode 0 uses neither). */
#define PHYS_SHRINK_FREE   0.99f   /* PINNED — free-move / slope-slide shrink   */
#define PHYS_SHRINK_ADVANCE 0.95f  /* PINNED — origin advance before a hit      */
#define PHYS_MIN_DELTA_SQ  0.01f   /* PINNED — |delta|^2 below which the loop stops */
#define PHYS_REST_T        1.0e-4f /* parametric t below which a hit is resting  */

/*
 * Slide-loop iteration cap — PINNED (audit #64: the loop counter test
 * `if (1 < local_80) return;` bounds it at 2, not "N"). The draft's open-ended
 * loop is refuted.
 */
#define PHYS_SLIDE_MAX_ITER 2

/*
 * Mover flag set when the floor under the mover is steeper than the slope limit
 * (PINNED — audit #70: "a steep floor sets entity flag 0x800 (block +0x44)").
 * It is the block-side copy of entity +0x11c, so it lives in block->flags0.
 */
#define PHYS_MOVER_FLAG_STEEP 0x00000800u

/*
 * Face flag that forces a floor to be treated as steep whatever its normal says
 * (PINNED — audit #70: walkable requires `normal.z > 0.707` AND
 * `!(face->flags & 0x100000)`). No vr_defs.h name for it is recorded in map.h,
 * so the physics lane names it.
 */
#define PHYS_FF_NO_STEP 0x00100000u

/*
 * Console variables the movement model reads (physics-collision.md §8, defaults
 * and clamps PINNED by audit #98 from the registration literals in 0x4631f0 /
 * 0x401170). The port has no console in this lane, so they arrive through
 * PhysParams; the defaults below are the pinned ones.
 *   ph_friction    slide retention after a plane projection — NOT ground friction
 *   ph_slopeslide  constant downhill speed for PH_SlopeSlide
 *   a_gravity / a_lowgravity   downward velocity per second in mode 1
 *   a_friction / a_momentummin the Quake-style XY damping law and its floor
 */
#define PHYS_PH_FRICTION_DEFAULT    0.9f     /* PINNED 0x3f666666, clamp [0,10]   */
#define PHYS_PH_FRICTION_MIN        0.0f
#define PHYS_PH_FRICTION_MAX        10.0f
#define PHYS_PH_SLOPESLIDE_DEFAULT  300.0f   /* PINNED 0x43960000, clamp [0,1e4]  */
#define PHYS_PH_SLOPESLIDE_MIN      0.0f
#define PHYS_PH_SLOPESLIDE_MAX      10000.0f
#define PHYS_A_GRAVITY_DEFAULT      2400.0f  /* PINNED (note §8, audit #98)       */
#define PHYS_A_LOWGRAVITY_DEFAULT   1200.0f  /* PINNED (note §8, audit #98)       */
#define PHYS_A_FRICTION_DEFAULT     6.5f     /* PINNED (note §8, audit #98)       */
#define PHYS_A_MOMENTUMMIN_DEFAULT  12.0f    /* PINNED (note §8, audit #98)       */

/*
 * The `|delta| >= 1.0` gate in PH_SlopeSlide (PINNED existence — audit #68
 * records the gate; its exact placement in the branch is not, so the port skips
 * the whole slide below the gate: PD-P10).
 */
#define PHYS_SLOPESLIDE_MIN_DELTA 1.0f

/*
 * Dead cvars, recorded so nobody ports behaviour to them: `ph_playerbreak` and
 * `a_momentummax` are registered and clamped but have no reader anywhere in the
 * image (note §0.6, audit #9/#10). Nothing here references them.
 */

/* ------------------------------------------------------------------ */
/* Trace result record (one slot, 80 bytes on ILP32)                   */
/* ------------------------------------------------------------------ */

/*
 * One trace-result slot. Field order and meaning are PINNED (corrected note §3 /
 * audit §4). The `distance` member is the hit DISTANCE along the move (audit
 * #41/#53): the slide loop recovers the parametric fraction as
 * `distance / |delta|`. `Phys_TraceHull` returns that fraction directly (1.0 =
 * no hit) and stores the distance here, so both readings are available.
 *
 * `unk04` / `unk34` / `unk38` are bytes the audit could not decode (audit §4:
 * "unknown; not decoded"); they are present to hold the slot open at 80 bytes and
 * are left zero. `unused40` is the never-copied upper region (audit §4: "+0x40..+0x4f
 * unused; never copied by 0x45e640", and #48: only a 0x40-byte payload is
 * transferred). NOTE: the draft note labelled slot `+0x40` a "spawner / owner index
 * added by the audit", but the audit's own §4 table records `+0x40..+0x4f` as
 * unused and never copied — the audit is the authority, so this is a reserved
 * region, not a spawner field (the move block's own `+0x40` is the spawner index;
 * that is a different field).
 */
typedef struct PhysTrace {
    uint8_t          hit;        /* +0x00 hit flag (PINNED)                       */
    uint8_t          sub01;      /* +0x01 sub-result (PINNED: not the type)       */
    uint8_t          type;       /* +0x02 hit type 0/1/2 (PINNED)                 */
    uint8_t          sub03;      /* +0x03 trace sub-result (PINNED)               */
    uint32_t         unk04[6];   /* +0x04..+0x1b unknown (audit: not decoded)     */
    float            distance;   /* +0x1c hit distance along the move (PINNED)    */
    const MapFace   *face;       /* +0x20 hit face pointer (PINNED)               */
    float            normal[3];  /* +0x24..+0x2c plane normal xyz (PINNED)        */
    float            planeDist;  /* +0x30 plane distance (PINNED)                 */
    float            unk34;      /* +0x34 unknown (audit: not decoded)            */
    float            unk38;      /* +0x38 unknown (audit: not decoded)            */
    void            *owner;      /* +0x3c owning polyobj / other actor (PINNED)   */
    uint32_t         unused40[4];/* +0x40..+0x4f unused, never copied (audit §4)  */
} PhysTrace;

/* ------------------------------------------------------------------ */
/* Move block (420 bytes on ILP32)                                     */
/* ------------------------------------------------------------------ */

/*
 * The 420-byte move block every physics entry point marshals its inputs into
 * (physics-collision.md §3, corrected by audit §3). Offsets are the retail ILP32
 * offsets and are asserted below. Fields the audit could not name are kept as
 * reserved members with their source noted, so the record stays byte-exact and no
 * field is invented.
 */
typedef struct PhysMoveBlock {
    int32_t   mode;            /* +0x00 move mode 0/1/2 (PINNED)                  */
    float     origin[3];       /* +0x04..+0x0c origin xyz (PINNED)                */
    float     velocity[3];     /* +0x10..+0x18 velocity xyz (PINNED)              */
    float     delta[3];        /* +0x1c..+0x24 this frame's move (PINNED)         */
    float     reserved28[3];   /* +0x28..+0x30 unclassified (audit: not written)  */
    float     radius;          /* +0x34 cylinder radius (PINNED)                  */
    float     height;          /* +0x38 cylinder height (PINNED)                  */
    float     extraZ;          /* +0x3c extra Z extent of the sweep box (audit:   */
                               /*       entity +0x16c, NOT a step threshold)      */
    int32_t   spawnerIndex;    /* +0x40 entity +0x24 spawner/owner (audit #35)    */
    uint32_t  flags0;          /* +0x44 entity +0x11c flag word (PINNED)          */
    uint32_t  flags1;          /* +0x48 entity +0x120 flag word (PINNED)          */
    uint32_t  sweepMask;       /* +0x4c sweep mask PHYS_MASK_* (PINNED)           */
    int32_t   selfIndex;       /* +0x50 mover's own entity index (audit #38)      */
    uint32_t  zeroed54;        /* +0x54 zeroed (audit: param_2[0x15]=0)           */
    float     slideDelta[3];   /* +0x58..+0x60 slide output (PINNED, next slice)  */
    PhysTrace traceA;          /* +0x64..+0xb3 trace slot A (PINNED)              */
    PhysTrace traceB;          /* +0xb4..+0x103 trace slot B (PINNED)             */
    PhysTrace traceC;          /* +0x104..+0x153 trace slot C (PINNED)            */
    void     *collisionChain;  /* +0x154 collision-record chain head (PINNED)     */
    float     sweptMins[3];    /* +0x158..+0x160 swept AABB mins (PINNED)         */
    float     sweptMaxs[3];    /* +0x164..+0x16c swept AABB maxs (PINNED)         */
    float     polyobjBasis[6]; /* +0x170..+0x184 polyobj basis (audit: unconfirmed)*/
    float     mode2Vec[3];     /* +0x188..+0x190 mode-2 path (audit: unconfirmed) */
    float     tailVec[3];      /* +0x194..+0x19c (audit: unconfirmed)             */
    uint32_t  lastDword;       /* +0x1a0 last dword, zeroed (PINNED)              */
} PhysMoveBlock;

/* ------------------------------------------------------------------ */
/* Layout assertions (ILP32 — the retail ABI)                          */
/* ------------------------------------------------------------------ */

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#  if UINTPTR_MAX == 0xffffffffu
_Static_assert(sizeof (PhysTrace) == PHYS_TRACE_SLOT_BYTES,
               "trace slot must be 80 bytes on ILP32 (audit #47)");
_Static_assert(offsetof (PhysTrace, hit)       == PHYS_TR_HIT,       "hit at +0x00");
_Static_assert(offsetof (PhysTrace, sub01)     == PHYS_TR_SUB01,     "sub01 at +0x01");
_Static_assert(offsetof (PhysTrace, type)      == PHYS_TR_TYPE,      "type at +0x02 (audit #50)");
_Static_assert(offsetof (PhysTrace, sub03)     == PHYS_TR_SUB03,     "sub03 at +0x03");
_Static_assert(offsetof (PhysTrace, distance)  == PHYS_TR_DIST,      "distance at +0x1c (audit #41)");
_Static_assert(offsetof (PhysTrace, face)      == PHYS_TR_FACE,      "face at +0x20");
_Static_assert(offsetof (PhysTrace, normal)    == PHYS_TR_NORMAL,    "normal at +0x24");
_Static_assert(offsetof (PhysTrace, planeDist) == PHYS_TR_PLANEDIST, "planeDist at +0x30 (audit #55)");
_Static_assert(offsetof (PhysTrace, owner)     == PHYS_TR_OWNER,     "owner at +0x3c");
_Static_assert(offsetof (PhysTrace, unused40)  == PHYS_TR_UNUSED40,  "unused region at +0x40");

_Static_assert(sizeof (PhysMoveBlock) == PHYS_MOVE_BLOCK_BYTES,
               "move block must be 420 bytes on ILP32 (audit #27)");
_Static_assert(offsetof (PhysMoveBlock, mode)           == 0x00u, "mode at +0x00");
_Static_assert(offsetof (PhysMoveBlock, origin)         == 0x04u, "origin at +0x04");
_Static_assert(offsetof (PhysMoveBlock, velocity)       == 0x10u, "velocity at +0x10");
_Static_assert(offsetof (PhysMoveBlock, delta)          == 0x1cu, "delta at +0x1c");
_Static_assert(offsetof (PhysMoveBlock, radius)         == 0x34u, "radius at +0x34");
_Static_assert(offsetof (PhysMoveBlock, height)         == 0x38u, "height at +0x38");
_Static_assert(offsetof (PhysMoveBlock, extraZ)         == 0x3cu, "extraZ at +0x3c");
_Static_assert(offsetof (PhysMoveBlock, spawnerIndex)   == 0x40u, "spawnerIndex at +0x40");
_Static_assert(offsetof (PhysMoveBlock, flags0)         == 0x44u, "flags0 at +0x44");
_Static_assert(offsetof (PhysMoveBlock, flags1)         == 0x48u, "flags1 at +0x48");
_Static_assert(offsetof (PhysMoveBlock, sweepMask)      == 0x4cu, "sweepMask at +0x4c");
_Static_assert(offsetof (PhysMoveBlock, selfIndex)      == 0x50u, "selfIndex at +0x50");
_Static_assert(offsetof (PhysMoveBlock, slideDelta)     == 0x58u, "slideDelta at +0x58");
_Static_assert(offsetof (PhysMoveBlock, traceA)         == PHYS_SLOT_A_OFFSET, "slot A at +0x64");
_Static_assert(offsetof (PhysMoveBlock, traceB)         == PHYS_SLOT_B_OFFSET, "slot B at +0xb4");
_Static_assert(offsetof (PhysMoveBlock, traceC)         == PHYS_SLOT_C_OFFSET, "slot C at +0x104");
_Static_assert(offsetof (PhysMoveBlock, collisionChain) == 0x154u, "collisionChain at +0x154");
_Static_assert(offsetof (PhysMoveBlock, sweptMins)      == 0x158u, "sweptMins at +0x158");
_Static_assert(offsetof (PhysMoveBlock, sweptMaxs)      == 0x164u, "sweptMaxs at +0x164");
_Static_assert(offsetof (PhysMoveBlock, lastDword)      == 0x1a0u, "lastDword at +0x1a0");
#  endif
#endif

/* ------------------------------------------------------------------ */
/* Tuning parameters                                                   */
/* ------------------------------------------------------------------ */

/*
 * The cvar values the movement model consumes, supplied by the caller. The
 * original read them from console variables (physics-collision.md §8); this lane
 * has no console, so they are passed in. Every default is the pinned one (see the
 * PHYS_*_DEFAULT macros) — Phys_DefaultParams fills them in and any function
 * taking a `const PhysParams *` treats NULL as "use the defaults".
 *
 * PORT DECISION PD-P11: `frametime` has no pinned default. The original read the
 * wall-clock global DAT_006bc684 (audit §8 item 1 — the dominant desync source);
 * the port uses 1/60 s as a placeholder default and leaves the frame driver's
 * choice to the caller. `lowGravity` is the mode-1 gravity selection flag whose
 * producing writer is unpinned (note §13.4 open question 4), so the caller passes
 * it explicitly instead of the port inventing a flag test.
 */
typedef struct PhysParams {
    float ph_friction;    /* slide retention after a plane projection (0.9)     */
    float ph_slopeslide;  /* constant downhill speed for Phys_SlopeSlide (300)  */
    float frametime;      /* dt (PD-P11: 1/60 placeholder, original wall-clock) */
    float a_gravity;      /* downward velocity per second (2400)                 */
    float a_lowgravity;   /* low-gravity variant (1200)                          */
    float a_friction;     /* XY damping coefficient (6.5)                        */
    float a_momentummin;  /* damping floor / "stopspeed" (12)                    */
    int   lowGravity;     /* non-zero selects a_lowgravity (PD-P11)              */
} PhysParams;

/* Fill `out` with the pinned defaults (no-op for NULL). */
void Phys_DefaultParams(PhysParams *out);

/* ------------------------------------------------------------------ */
/* Collision cell grids                                                */
/* ------------------------------------------------------------------ */

/*
 * One 256-unit 2-D cell grid over the map's world AABB. Each cell holds a dense
 * array of indices (into Map.faces / Map.worldActors / Map.polyobjs) — the
 * physics-side membership, zone-allocated. This mirrors the engine's three
 * parallel grids (physics-collision.md §0.3, map-geometry.md §12 item 3): the
 * face grid keys on the face 2-D AABB (Grid_InsertFace), the actor grid on the
 * actor origin point (Actor_GridLink), the polyobj grid on the polyobj's
 * face-derived AABB.
 *
 * PORT DECISION PD-P2 — index lists, not the map's records. The map's own face
 * grid stores 20-byte Z-sorted MapFaceCellRecord entries (map.h); the physics
 * grid stores plain face INDICES because the trace only needs candidate faces,
 * not the Z-envelope the renderer's vertical sweep uses. The actor/polyobj grids
 * likewise store indices (the engine threads intrusive entity links; the port has
 * no live entities here). The tiling, origin and 1/256 transform are identical.
 */
typedef struct PhysGrid {
    uint32_t   cols;        /* X extent (DAT_006b5d54)                       */
    uint32_t   rows;        /* Y extent (DAT_006b5d98)                       */
    float      originX;     /* world origin of cell (0,0) (DAT_006b5dc0)     */
    float      originY;     /* world origin of cell (0,0) (DAT_006b5dc4)     */
    uint32_t **cells;       /* rows*cols index arrays, NULL for an empty cell */
    uint32_t  *counts;      /* rows*cols entries per cell                     */
    uint32_t   totalEntries;/* port addition: sum of counts, for tests        */
} PhysGrid;

/*
 * The three parallel grids, built together over one map.
 *
 * `faceEpoch` / `polyobjEpoch` / `epoch` implement the per-query mark-and-sweep
 * the original uses to test each candidate at most once (physics-collision.md
 * §5.2: a monotonic epoch counter stamped into each candidate). The original
 * stamps the candidate itself; MapFace and MapPolyobj are map-owned and have no
 * stamp field, so the port keeps parallel per-candidate epoch arrays (PD-P4).
 * Phys_TraceHull and Phys_SweepActorsAndPolyobjs bump `epoch` once per query and
 * stamp the arrays; a candidate already stamped with the current epoch is
 * skipped. That matters for the combined sweep because a polyobj's faces are also
 * world faces: without the second array the same brush would be clipped twice (or
 * the second visit silently dropped). The epoch is guarded against wrap (a wrap
 * would make every candidate look already-seen — the hazard
 * physics-collision.md §11.4 names).
 */
typedef struct PhysGrids {
    PhysGrid   faces;
    PhysGrid   actors;
    PhysGrid   polyobjs;
    Zone      *zone;        /* the zone the grids were allocated in (borrowed)  */
    int        built;       /* 1 once Phys_BuildGrids succeeded                 */
    uint32_t  *faceEpoch;   /* faceCount per-face epoch stamps (NULL if none)   */
    uint32_t  *polyobjEpoch;/* polyobjCount per-polyobj stamps (NULL if none)    */
    uint32_t   epoch;       /* current query epoch (bumped per sweep)            */
} PhysGrids;

/* Inclusive, clamped cell-index rectangle (Grid_CellRangeForSphere's output). */
typedef struct PhysCellRange {
    uint32_t col0;
    uint32_t col1;
    uint32_t row0;
    uint32_t row1;
} PhysCellRange;

/*
 * Phys_BuildGrids — build the three collision grids over `map`'s world AABB, in
 * `map`'s zone (tag ZONE_TAG_LEVEL, like the original's level-scoped grids). The
 * face grid is keyed on each face's 2-D AABB (face->mins/maxs, the pinned bbox
 * derived from the face's vertices — map-geometry.md §3), the actor grid on each
 * world actor's origin, the polyobj grid on each polyobj's derived AABB
 * (Map.polyobjMins/Maxs). Returns PHYS_OK, PHYS_ERR_ARG for a NULL map/out, or
 * PHYS_ERR_NOZONE when the map carries no zone.
 *
 * The grids are level-scoped: their bytes live in the zone until the level/zone
 * is released (Zone_TagFree(5,5) or Zone_Destroy), matching the original, which
 * built them with tag 5 and freed them with the level. Phys_FreeGrids only resets
 * the struct; it does not return bytes to the zone (PD-P3).
 */
phys_result Phys_BuildGrids(const Map *map, PhysGrids *out);

/* Reset a PhysGrids to empty. Does not free zone memory (the zone owns it). */
void Phys_FreeGrids(PhysGrids *grids);

/*
 * Phys_CellRangeForAABB — the inclusive, clamped cell rectangle covering the 2-D
 * AABB [minx,maxx] x [miny,maxy] (the grid query every sweep funnels through,
 * physics-collision.md §5.1). Returns 1 and fills `out`, or 0 when the box misses
 * the grid entirely (the one place an out-of-bounds mover is tolerated).
 */
int Phys_CellRangeForAABB(const PhysGrid *grid, float minx, float miny,
                          float maxx, float maxy, PhysCellRange *out);

/* Cell index for a world point, or -1 when outside the grid. */
int Phys_CellIndex(const PhysGrid *grid, float x, float y);

/* Index array for one cell; `*outCount` receives 0 for an empty cell. */
const uint32_t *Phys_CellEntries(const PhysGrid *grid, uint32_t cell,
                                 uint32_t *outCount);

/* ------------------------------------------------------------------ */
/* Trace                                                               */
/* ------------------------------------------------------------------ */

/*
 * Phys_TraceHull — sweep the mover along block->delta against the world face grid
 * and record the FIRST (nearest) hit in block->traceA. Returns the parametric hit
 * fraction in [0,1]; 1.0 means no hit.
 *
 * The mover support is the retail ellipsoid with a circular XY cross-section at
 * (block->origin, radius, height): centre (origin.x, origin.y, origin.z +
 * height/2), semi-axes (radius, radius, height/2). PH_FaceTraceSetup (0x465080)
 * computes sqrt((n.x*r)^2 + (n.y*r)^2 + (n.z*h/2)^2) for face and edge planes;
 * the port's phys_support matches it. The candidate BROADPHASE is still the
 * hull's AABB (a conservative superset, as in the retail grid query), so only
 * the candidate count differs, not the clip result.
 *
 * For each candidate face in the cells the swept AABB overlaps, the test sweeps
 * that support against the convex-face clip: the face plane plus its inward edge
 * planes form a convex prism, and the face is hit iff the earliest entry time
 * through that prism is achieved by the FACE plane (not an edge plane) and lies
 * in [0,1].
 * The earliest hit over all candidates is recorded:
 *   traceA.distance  = fraction * |delta|   (the hit DISTANCE — audit #41/#53)
 *   traceA.normal    = the face's effective plane normal (FF_DISAGREE applied)
 *   traceA.planeDist = the face's effective plane distance
 *   traceA.face      = the hit MapFace pointer
 *   traceA.type      = PHYS_HIT_FACE
 *   traceA.hit       = 1
 * On no hit, traceA.hit is cleared, traceA.type is PHYS_HIT_NONE and the function
 * returns 1.0.
 *
 * Face gates applied (physics-collision.md §6.2): faces with PHYS_FF_NOCLIP are
 * skipped; faces with PHYS_FF_SKIP_UNLESS are skipped unless block->flags0 carries
 * PHYS_MOVER_FLAG_1000000; a face is only a candidate when the mover approaches
 * its front. Face testing is gated on (block->sweepMask & PHYS_MASK_FACES).
 *
 * The actor and polyobj grids are built but NOT swept here (next slice). Returns
 * 1.0 (and leaves traceA cleared) for a NULL map/grids/block, an unbuilt grid, or
 * a zero-length delta.
 *
 * `grids` is non-const because the per-query epoch stamp (`grids->epoch` /
 * `grids->faceEpoch`) is mutable scratch state, exactly as the original's epoch
 * `DAT_006cea60` is mutable global state (physics-collision.md §5.2).
 */
float Phys_TraceHull(const Map *map, PhysGrids *grids, PhysMoveBlock *block);

/*
 * Phys_CellBoxFromBlock — fill block->sweptMins/sweptMaxs with the swept AABB of
 * the mover hull (the bounding box of the start and end hull boxes), the port of
 * PH_CellBoxFromBlock 0x460c40 (physics-collision.md §5.1). Exposed so the next
 * slice and tests can reuse it. Returns PHYS_OK or PHYS_ERR_ARG.
 */
phys_result Phys_CellBoxFromBlock(PhysMoveBlock *block);

/* ------------------------------------------------------------------ */
/* Movement model (C12)                                                */
/* ------------------------------------------------------------------ */

/*
 * Phys_SweepActorsAndPolyobjs — the mover's sweep, the port of
 * PH_SweepActorsAndPolyobjs 0x45fec0 (physics-collision.md §5.2). Unlike
 * Phys_TraceHull (the PH_TraceAny role, faces only, early-out) this collects
 * every candidate hit across all three grids and keeps the NEAREST, which is what
 * the slide loop and the slope slide need. Stage order follows the note's table
 * (polyobjs, then faces, then actors); ties keep the earlier stage because the
 * keep-test is a strict `<`, exactly as audit §8 item 4 describes the original.
 *
 * Grids are gated by the sweep mask at block+0x4c (PINNED meanings, note §3):
 * PHYS_MASK_POLYOBJS (0x4) walks the polyobj grid, PHYS_MASK_FACES (0x1) the
 * world face grid, PHYS_MASK_ACTORS (0x2) the actor grid. The engine's own mask
 * DEFAULT is 7 for the entity path and 0x801/0x811 for the delta path (audit
 * #37); the port does not invent a default — the caller sets the mask, and a mask
 * of 0 sweeps nothing and returns 1.0.
 *
 * Actors and polyobjs have no hull of their own in the map-side records: a world
 * actor is a polyobj index plus an origin (map.h MapWorldActor) and a polyobj is
 * a face range (MapPolyobj.startFace/faceCount). So both are swept as the FACES
 * they own — the same shape the original uses, where the actor branch of 0x45fec0
 * runs PH_SweepFaceList over the actor's face array (audit #79) and the polyobj
 * stage clips the brush's own faces. An actor whose polyIndex is negative is a
 * spawn point, not a brush (map.h), and is skipped.
 *
 * Result slot A is written as in Phys_TraceHull, plus:
 *   traceA.type   PHYS_HIT_FACE for world-face and polyobj hits, PHYS_HIT_ACTOR
 *                 for actor hits (PINNED type values, audit #50);
 *   traceA.owner  the MapPolyobj for a polyobj hit, the MapPolyobj of the brush
 *                 the actor is for an actor hit. PORT DECISION PD-P12: the
 *                 pinned meaning of slot +0x3c is "owning polyobj / other actor",
 *                 but the entity array belongs to the entity lane and this lane
 *                 must not reach into it, so the port names the brush rather than
 *                 the actor entity. The face pointer is always the hit face.
 *
 * PORT DECISION PD-P13: polyobj geometry is used as loaded. The original rebases
 * and pre-rotates each brush in InitializePolyobjData 0x498200 at spawn time
 * (map-geometry.md §7), which is a spawn-time step this lane does not own, so an
 * animated polyobj sweeps at its loaded pose.
 *
 * Returns the parametric fraction in [0,1] of the nearest hit (1.0 = nothing
 * hit) and stores the hit DISTANCE (fraction * |delta|) in traceA.distance.
 * `grids` is non-const for the same reason as in Phys_TraceHull: the epoch stamps
 * are mutable per-query scratch.
 */
float Phys_SweepActorsAndPolyobjs(const Map *map, PhysGrids *grids, PhysMoveBlock *block);

/*
 * Phys_SlideMove — the iterating slide loop, the port of PH_SlideMove 0x460eb0,
 * using the CORRECTED arithmetic (physics-collision.md §5.3 as corrected by
 * verification/physics-audit.md §5.2 and rows #64/#65/#66). Per iteration:
 *
 *   if |delta|^2 < 0.01: zero the slide slot, clear the hit, stop
 *   recompute the swept AABB, clear the hit flag, run the full mover sweep
 *   no hit:            origin += delta * 0.99 and stop   (anti-jitter shrink)
 *   hit:               f = traceA.distance / |delta|     (+0x80 is a HIT DISTANCE,
 *                                                        not a remaining fraction
 *                                                        — audit #41/#53)
 *                      origin += delta * f * 0.95        (advance to just before
 *                                                        the surface — the step
 *                                                        the draft omitted)
 *                      dir  = normalised perpendicular of normal.xy, flipped so
 *                             dot(delta.xy, dir) >= 0   (the horizontal contour)
 *                      s    = (1 - f) * dot(delta.xy, dir) * ph_friction
 *                      delta = (s*dir.x + n.x, s*dir.y + n.y, 0)
 *   at most PHYS_SLIDE_MAX_ITER (2) iterations — the draft's open-ended loop is
 *   refuted (audit #64).
 *
 * The remainder is therefore a HORIZONTAL slide: delta.z is forced to 0 (audit
 * #66), the retention is (1 - f) * ph_friction, and 0.95 belongs to the origin
 * advance, not to the slide (audit #65). The `+ n.x` / `+ n.y` terms are the
 * audit's transcription of the decompiled body ("result ... added to n.x/n.y",
 * #66) and are reproduced as recorded, with no scale factor, because none is
 * recorded.
 *
 * The slide is written to block->slideDelta (the pinned +0x58 slide output slot,
 * audit #39) and also becomes block->delta for the next iteration. On the
 * |delta|^2 < 0.01 exit the slide slot is zeroed and the hit flag cleared, as the
 * note specifies; block->delta is left alone (the original's write-back does not
 * publish delta to the entity).
 *
 * PORT DECISION PD-P9: on a hit the original pushes the face, sends the step
 * event and queues a PHC_* record when the mask does not carry
 * PHYS_MASK_SUPPRESS_MSGS (0x800). The collision-record ring and the event stack
 * are not in this lane, so the hit is recorded in the trace slot only; the
 * suppress bit is therefore inert here. Hits block identically either way, which
 * is the pinned semantics of 0x800 ("hits still stop the mover but no PHC_*
 * record is queued", note §3).
 *
 * Returns the number of hits consumed (0..PHYS_SLIDE_MAX_ITER) or PHYS_ERR_ARG.
 * The resulting position is block->origin; a leftover (unconsumed) delta after the
 * iteration cap stays in block->delta, as it does in the original.
 */
int Phys_SlideMove(const Map *map, PhysGrids *grids, PhysMoveBlock *block,
                   const PhysParams *params);

/*
 * Phys_GroundIsWalkable — the PINNED slope test (audit #70): a floor is walkable
 * when the ground plane's `normal.z > 0.707` (cos 45°) and the hit face does not
 * carry PHYS_FF_NO_STEP (0x100000). Anything else — including no ground at all —
 * is steep. The normal is the effective one stored in the trace slot (the
 * PHYS_FF_DISAGREE negation already applied).
 */
int Phys_GroundIsWalkable(const PhysTrace *ground);

/*
 * Phys_StepUp — the step-up retry, mode-1 step 6 (physics-collision.md §4). The
 * CONSTANTS are PINNED (audit #71): a 1.0-unit clearance test and a 0.25-unit
 * lift, 1.0 when the mover is standing on an actor. The MECHANISM is not pinned
 * — audit #60 shows the original re-runs the world-face sweep and adjusts Z by
 * the vertical fraction, and note §13.1 leaves the retry shape open — so the
 * port's sequence is a reconstruction (PORT DECISION PD-P8):
 *
 *   1. ground = traceB when it has a hit (the pinned slope source, audit #44:
 *      block+0xd8 is slot B's normal.x), else traceC (the vertical/floor slot).
 *      No ground: nothing to step from, return 0.
 *   2. ground not walkable (Phys_GroundIsWalkable): set PHYS_MOVER_FLAG_STEEP on
 *      block->flags0 (audit #70) and reject — the slope limit blocks the step and
 *      Phys_SlopeSlide takes over.
 *   3. nothing in the way (no traceA hit): return 0 — there is no step to take.
 *   4. clearance test: the blocking face's top must not rise more than
 *      PHYS_STEP_CLEAR (1.0) above the mover's feet; above that the step is
 *      rejected and the mover stays blocked.
 *   5. lift by PHYS_STEP_LIFT (0.25), or PHYS_STEP_CLEAR (1.0) when the floor hit
 *      is an actor (traceC.type == PHYS_HIT_ACTOR), and at least as high as the
 *      obstacle's top so the mover stands on it.
 *   6. re-sweep from the raised origin. A hit by anything other than the face the
 *      mover stepped onto means there is no room: the lift is undone and the step
 *      rejected.
 *
 * Returns 1 when the mover was raised, 0 when the step was rejected, PHYS_ERR_ARG
 * on bad arguments. block->traceA holds the last sweep result on return.
 */
int Phys_StepUp(const Map *map, PhysGrids *grids, PhysMoveBlock *block,
                const PhysParams *params);

/*
 * Phys_ApplyGravity — mode-1 step 1 (physics-collision.md §4): pick a_gravity
 * (2400) or a_lowgravity (1200) and fold it into the frame delta as
 * `delta.z -= g * frametime * frametime` (audit §8 item 1: gravity enters delta.z
 * as g·dt²). Only delta.z is touched. The flag that selects low gravity is
 * unpinned (note §13.4), so the caller states it through params->lowGravity
 * (PD-P11). NULL params means the pinned defaults.
 */
void Phys_ApplyGravity(PhysMoveBlock *block, const PhysParams *params);

/*
 * Phys_ApplyFriction — the port of PH_ApplyFriction 0x46f0b0, the law upheld
 * verbatim by audit #100 (physics-collision.md §8):
 *
 *   speed = |(vx, vy)|                       (XY only; vz is untouched)
 *   s     = max(speed, a_momentummin)
 *   new   = speed - s * a_friction * frametime
 *   new > 0 ? v.xy *= new / speed : v.xy = 0
 *
 * Damping is proportional to a_momentummin, not to the actual speed, once the
 * mover is slower than 12 u/s — which is what snaps small velocities to a stop in
 * one frame instead of decaying asymptotically. `velocity` is the mover's velocity
 * triple (block->velocity or any other triple); the dead PH_ApplyFrictionToVec
 * copy on a different field pair is not reproduced (note §13.5).
 */
void Phys_ApplyFriction(float velocity[3], const PhysParams *params);

/*
 * Phys_SlopeSlide — the port of PH_SlopeSlide 0x4612c0 (physics-collision.md
 * §5.4): a mover standing on a non-horizontal surface is driven at exactly
 * ph_slopeslide units/second along the fall line, regardless of its own velocity
 * — a constant-speed slide, not an acceleration (upheld by audit #68).
 *
 *   n    = the ground plane normal, taken from traceB (PINNED source: the engine
 *          passes block+0xd8, which is slot B's normal — audit #44)
 *   fall = normalise(cross((-n.y, n.x, 0), n)), flipped when its z is positive so
 *          it points downhill
 *   v    = fall * ph_slopeslide * frametime
 *   write v as block->delta and as velocity x/y (velocity z untouched — audit #68)
 *   recompute the swept AABB and sweep: free -> origin += v * 0.99; blocked ->
 *   origin += v * (traceA.distance / |v|) * 0.99
 *
 * PORT DECISION PD-P7: the note transcribes the intermediate as
 * "(-n.x/n.y, 1, 0) or (1, -n.y/n.x, 0), cross with the normal". Crossed with the
 * normal that vector is the surface's CONTOUR line, not its fall line (for
 * n = (0.6,0,0.8) it yields (0,-1,0), i.e. sideways along the contour), so it
 * cannot produce the behaviour the same note asserts two lines later ("driven at
 * exactly ph_slopeslide units/second along the fall line"), which the audit
 * upheld (#68). The port builds the fall line directly — cross the horizontal
 * contour (-n.y, n.x, 0) with the normal — which keeps the note's structure
 * (build a helper vector, cross with the normal, normalise, flip if z > 0) and
 * its divide-by-zero safety without dividing by n.x or n.y at all: the helper is
 * zero only when n is vertical, i.e. a horizontal floor, where there is nothing
 * to slide down.
 *
 * PORT DECISION PD-P14: the audit found that the original writes the X component
 * into velocity Y as well ("block+0x14 receives the X component", audit #14 item
 * 14) and explicitly says to verify against the disassembly before reproducing it.
 * The port writes the correct Y component and does NOT reproduce the suspected
 * original bug.
 *
 * PORT DECISION PD-P10: the `|delta| >= 1.0` gate (audit #68) is applied to the
 * whole slide — below it the slide is sub-unit and is skipped entirely — because
 * the audit records the gate but not which branch it guards.
 *
 * Returns 1 when the mover was driven, 0 when there was nothing to do (no ground
 * hit, horizontal floor, or sub-unit slide), PHYS_ERR_ARG on bad arguments.
 */
int Phys_SlopeSlide(const Map *map, PhysGrids *grids, PhysMoveBlock *block,
                    const PhysParams *params);

#ifdef __cplusplus
}
#endif

#endif /* TNP_PHYSICS_H */
