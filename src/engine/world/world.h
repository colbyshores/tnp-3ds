/*
 * world.h — the RUNTIME TICK DRIVER: runs the pcode VM once per live entity per
 * frame. Phase 3, C11. Lane: this file + world.c + tests/ (Makefile.world,
 * world_selftest.c). Nothing outside src/engine/world/ is touched.
 *
 * WHY THIS EXISTS
 *   The VM (pcode/vm.c), the object loader (pcode/object.c) and the entity pool
 *   (entity/entity.c) are each complete on their own and none of them knows the
 *   others exist. This module is the seam that turns them into a running game:
 *   every frame it walks the 512-slot pool, points the VM's `self` at one
 *   entity's 444 bytes, runs that entity's pinned script entry, and keeps going
 *   when an individual script faults.
 *
 * THE ACTOR -> SCRIPT BINDING (what is PINNED, and what is not)
 *
 *   PINNED — the SPAWN-TIME binding, `actortype` KV -> a Service in the loaded
 *   object. `SV_SpawnWorldActors` (FUN_00497620) creates the entity, applies the
 *   spawn-key table, then calls (decomp tnp_decompiled.c:130561, sprite path;
 *   :130598 and :130625, polyobj path with the `def_polyobj` default):
 *
 *       PC_CallScriptFunction(entityIndex, <actortype KV value>);
 *
 *   `PC_CallScriptFunction` (FUN_00459280, decomp:82156-82183) resolves the name
 *   and enters the interpreter:
 *
 *       scan DAT_0052e5e8 [0, DAT_0052e5fc) with __strcmpi   -> the Services
 *                                                             table (the loader
 *                                                             MM_Mallocs it as
 *                                                             "PC_Services",
 *                                                             decomp:78280)
 *       DAT_006d4a68[0x100] = *(byte *)(codeAddr + objbase);  -> exec SP = the
 *                                                              routine's 1-byte
 *                                                              locals reserve
 *       DAT_006d4924[0x100] = 0;                              -> empty value stack
 *       DAT_006d4a64        = entityIndex;                    -> SELF ENTITY
 *       PC_Interpret(codeAddr + 1 + objbase, 0);              -> frame base 0
 *
 *   `DAT_006d4a64` is the self-entity index the interpreter's self-scope member
 *   opcodes dereference — `DAT_005245d0 + (DAT_006d4a64*0x6f + member)*4`
 *   (decomp:80124, 80382) — and the prims' `self` (`EntityFromIndex(DAT_006d4a64)`,
 *   decomp:71595, 76868, 76980). So the concrete pair the engine runs is
 *
 *       entryPc   = service.codeAddr + 1 (object-base-relative; the +1 skips the
 *                   declared-locals byte, which becomes the entry frame's exec SP)
 *       selfIndex = the entity SLOT INDEX, passed through the global DAT_006d4a64,
 *                   never as a parameter.
 *
 *   Confirmed against the shipped data: in SCRIPTS.RPC (v2.17, 345 services)
 *   `def_sprite` is a service at codeAddr 0x13b5e, `def_polyobj` at 0x11e04,
 *   `GenericPolyobj` at 0x11d7d, `PlayerThink` at 0x75be, `player_spawn` at
 *   0xb152, `common_pre` at 0x465ba — and `b_gurney_pillow` is NOT a service.
 *   That last one is the two-level distinction: `actortype` selects the service,
 *   `type` is a string the service reads from inside (actor-defs.md §1.2, §4.2).
 *
 *   PINNED — the PER-FRAME entry is `entity+0x60` (member 24). The engine does
 *   NOT re-run the actor's service each frame. Its per-frame driver is
 *   `Actor_TickEntities` (FUN_00402b80, 1 caller = VP_Frame, decomp:1375-1426):
 *
 *       for slot in 0..511:
 *         if (entity+0x11c & 0x80000000)                 // in use
 *           if (0 < *(int *)(entity + 0x60))             // has a per-frame routine
 *             if (PC_RunEntityMessages(entityPtr, slot) == 0) skip the rest;
 *           ... animation / collider recompute ...
 *
 *   The dispatch hop that `pcode-messages.md` §4 left OPEN is now closed by
 *   `analysis/pcode-dispatch.md`: the engine-resident stub at `DAT_005154f8` is
 *   six bytes of pcode — `I_CALLD <dword @ 0x5154f9>; I_END` — and the pump
 *   patches `entity+0x60` into that operand dword before each
 *   `PC_Interpret(&DAT_005154f8, 0)` (decomp:82361, 82372). So the per-frame
 *   entry is literally `call <entity+0x60>; end`: `entity+0x60` is an
 *   object-relative code address (a routine in `[0x14, object_size)`, the same
 *   kind of code pointer a Services record holds, pcode-dispatch.md §3.2/§3.3),
 *   NOT a queue count and NOT a switch. The message id and its four args are
 *   delivered to that routine as pcode globals, and the routine does its own
 *   per-message switch in SCRIPTS.RPC. There is no engine message-id -> handler
 *   table to recover (pcode-dispatch.md §4).
 *
 *   So the per-tick pair is now derivable: `selfIndex` is the slot index (always,
 *   the global DAT_006d4a64) and `entryPc` is the routine at `entity+0x60`,
 *   resolved against the bound object's code region. `World_Tick` reads member 24
 *   per live entity and runs it (PD-W6).
 *
 *   STILL OPEN (recorded, not fabricated):
 *     - the WRITER of `entity+0x60` is now PINNED to the spawn service: the
 *       actor's actortype service deposits its per-frame routine into member 24
 *       at spawn time (a pcode member-24 deposit, I_DPSI/I_DPSC/I_DPMI with
 *       member 24). Confirmed two ways: disassembling SCRIPTS.RPC finds 817
 *       member-24 deposits across its services/routines (def_sprite writes 0 —
 *       a static prop has no think routine — while doors/platforms/level-scripts/
 *       items write 1+), and running the real services over MAPS\COMPANY.VBM
 *       leaves entity+0x60 > 0 on 36 of 258 spawned entities (CompanyScript,
 *       dummy, AmbientSound, ... — those that deposit before their first
 *       unimplemented-prim fault). So World_Tick's member-24 dispatch is fed by
 *       the spawn driver (World_SpawnServices), not by a C function. The
 *       caller-set entry (World_SetScript / World_BindActorType) remains the
 *       fallback for a zero +0x60 (PD-W6) — running a service every frame is a
 *       port convention for entities whose service sets no routine, not retail.
 *     - the ARG-GLOBAL slot mapping: the Amsg id/args live at engine `.data`
 *       addresses `DAT_006d494c/9cc/98c/a4c/a0c`, which have NO pinned index in
 *       the VM's `globals[]` array (the object's Globals table is a bare count,
 *       object.h). The driver therefore runs with the current globals and does
 *       NOT invent slot indices (PD-W6, `world_load_arg_globals`).
 *     - the `I_CALLD` routine-header width: retail's CALL epilogue enters a
 *       routine at `routineAddr + 2` (2-byte frame: locals + arg count,
 *       decomp:81180-81204); the port's VM entry frame is hardcoded (PD-W3) and
 *       the driver applies the service-path rule `codeAddr + 1` (decomp:82180).
 *       The exact +0x60 header width is OPEN and is not asserted beyond that.
 *     - the message QUEUE itself (the 0x18-byte records in the DAT_0052b5d8 pool,
 *       the +0x1ac/+0x1ae cursors) and the `PCsav` coroutine resume at +0x1b0
 *       (with `I_SUS`/`I_DLY`, which vm.c stops with PCVM_SUSPEND) are not
 *       implemented here; the driver runs the per-frame routine directly rather
 *       than draining a queue.
 *
 * PORT DECISIONS
 *   PD-W1  one VM per tick, reused, not one per entity. The retail engine has
 *          exactly one interpreter instance with process-global state: one value
 *          stack (DAT_006d4924), one exec stack (DAT_006d4a68), one Globals
 *          namespace and one Nats table per loaded object (DAT_0052e5f0). Script
 *          globals and naturals are MODULE state — they persist across entities
 *          and across frames, and `natural` is documented as engine-provided
 *          module data (rcc.txt:65-69, vm.h). A VM per entity would give every
 *          entity its own copy of that module state, which is a different
 *          program. So: one `PcodeVm` in the `World`, and between entities the
 *          driver clears exactly the transient state (value stack, call frames,
 *          locals window) and preserves globals/nats — see vm_begin_entity().
 *          It also keeps the ~8 KB VM and its tables off the per-entity path.
 *   PD-W2  the step bound is the VM's own. `PcodeVm_Execute` has no step-cap
 *          parameter; vm.c caps one run at PCVM_MAX_STEPS (1 000 000) and returns
 *          PCVM_STEP_LIMIT. The driver treats that as a fault (counted, isolated)
 *          and adds the bound it can add: a per-tick entity budget
 *          (`World_SetEntityBudget`) so a pathological pool cannot stall a frame.
 *          A per-run cap belongs in vm.c as a parameter; noted as an integration
 *          request rather than faked here.
 *   PD-W3  the entry frame's locals window is the VM default. Retail takes the
 *          service's declared locals from the byte at `codeAddr` and uses it as
 *          the entry exec SP; `PcodeVm_Execute` hardcodes the entry frame to
 *          `localCount = 0` (= PC_LOCALS_PER_FRAME = 4) and overwrites whatever
 *          the driver sets. A real SCRIPTS.RPC service that declares more than 4
 *          entry locals therefore faults in the port. Reported as an integration
 *          request (vm.c should take the entry locals count); not worked around
 *          by poking, because Execute would undo it.
 *   PD-W4  the think gate is opt-in and off by default. `entity+0x64` vs the level
 *          clock IS compared in retail — inside PC_RunEntityMessages, when the
 *          message queue is empty: `if (think < 0) stop; if (clock < think) stop;`
 *          (decomp:82350-82359). That is the message pump's rule, not a proven
 *          per-frame gate for a caller-set entry, so `World_SetThinkGate` exists,
 *          reproduces that comparison exactly, and is documented as the pump's
 *          rule rather than asserted as the frame rule.
 *   PD-W5  no allocation. `World` is a plain object the caller places wherever it
 *          likes (static, zone, heap). It embeds a `PcodeVm` and one script slot
 *          per entity slot (~30 KB total), so — like `EntityPool` — never put one
 *          on a stack.
 *   PD-W6  the per-frame entry is `entity+0x60` (member 24), with a caller-set
 *          fallback. Per live entity `World_Tick` reads member 24 as an
 *          object-relative code address and, when it is `> 0` (the retail gate),
 *          resolves it against the bound object's code region and runs it — this
 *          is the pinned dispatch (pcode-dispatch.md). Resolution uses
 *          `Object_CodeAt` and the service entry rule `codeAddr + 1`
 *          (decomp:82180); an address that is not a valid code offset (no object
 *          bound, or outside the code region) is a clean per-slot fault, never a
 *          crash. When member 24 is `<= 0` the driver falls back to the slot's
 *          caller-set entry (`World_SetScript` / `World_BindActorType`), because
 *          the writer of +0x60 is still OPEN (spawn/establish deposit) and real
 *          entities carry +0x60 == 0 until it is pinned; a slot with neither is
 *          skipped and counted. The Amsg arg globals are NOT loaded: their engine
 *          `.data` addresses have no pinned `globals[]` slot (the object's Globals
 *          table is a bare count), so the routines run against the current
 *          globals and the gap is documented in `world_load_arg_globals` rather
 *          than filled with invented indices.
 *
 * FAULT ISOLATION
 *   One entity's fault cannot stop the others: `PcodeVm_Execute` returns a nonzero
 *   code instead of trapping (vm.c's every-fault-is-a-return-code design), the
 *   driver records it, bumps the per-slot fault count, and continues with the next
 *   slot. A script that destroys its own entity is detected after the run (the
 *   in-use bit is re-read) and counted, matching the engine's own re-test of
 *   `+0x11c` bit 31 after each script run (decomp:82397).
 *
 * Platform surface: none. No PAL, no libc beyond <string.h>'s memset (which is on
 * src/engine's boundary allowlist). NOTE for the coordinator: world.o is the first
 * engine object that REFERENCES another lane's entry points, so `make boundary`
 * needs `Entity_`, `EntityPool_` and `PcodeVm_` added to its allowlist — see the
 * README in this directory.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. Decompiled
 * bodies are cited by address as specification only; nothing here is copied from
 * the binary.
 */
#ifndef TNP_ENGINE_WORLD_H
#define TNP_ENGINE_WORLD_H

#include <stddef.h>
#include <stdint.h>

#include "../entity/entity.h"   /* EntityPool, Entity, Entity_VMSelf — read-only use */
#include "../pcode/object.h"    /* PcodeObject, Object_FindService — read-only use   */
#include "../pcode/vm.h"        /* PcodeVm                                           */
#include "../physics/physics.h" /* PhysMoveBlock, Phys_SlideMove, PhysParams (C11)   */

#ifdef __cplusplus
extern "C" {
#endif

/* One script slot per entity slot: the driver's index space is the pool's. */
#define WORLD_MAX_SCRIPTS ENTITY_MAX_SLOTS

/* entity+0x64 as a dword member index (the think gate's field, PD-W4). */
#define WORLD_MEMBER_NEXT_THINK (0x64u / 4u)

/*
 * entity+0x60 as a dword member index — the entity's PER-FRAME script routine
 * pointer (member 24, since 0x60 = 24*4). PINNED: the message pump patches this
 * value into the dispatch stub's I_CALLD operand and runs `I_CALLD <entity+0x60>;
 * I_END` (analysis/pcode-dispatch.md §2/§3.1, decomp:82361/82372), and the
 * interpreter's I_DPMI member arithmetic `base + (entity*0x6f + member)*4` makes
 * byte +0x60 exactly member 24 (decomp:80344). The value is an object-relative
 * code address — the same kind of code pointer a Services record holds — so the
 * driver reads it as an int and treats `> 0` as "this entity has a per-frame
 * routine" (the retail gate `0 < *(int*)(entity+0x60)`, decomp:1394).
 */
#define WORLD_MEMBER_SCRIPT_ROUTINE (0x60u / 4u)

/* ------------------------------------------------------------------ */
/* Result codes                                                        */
/* ------------------------------------------------------------------ */

typedef enum world_result {
    WORLD_OK         =  0,
    WORLD_ERR_ARG    = -1,  /* NULL world/pool, slot out of range, bad entry  */
    WORLD_ERR_NOOBJ  = -2,  /* name lookup requested with no object bound     */
    WORLD_ERR_NOTFOUND = -3,/* no service/routine of that name in the object  */
    WORLD_ERR_NOGRID = -4   /* mover motion requested but the collision grids */
} world_result;                          /* could not be built from the map     */

/* Stable text for a world_result. Static storage, never NULL. */
const char *World_StatusText(world_result r);

/* ------------------------------------------------------------------ */
/* One entity's script entry                                           */
/* ------------------------------------------------------------------ */

/*
 * The pinned entry for one entity slot. `code`/`len`/`entryPc` are exactly the
 * arguments handed to PcodeVm_Execute, so a caller can point a slot at any
 * bytecode buffer it owns. All three are BORROWED: the code buffer must outlive
 * the World (the retail engine is the same — the interpreter reads the
 * resource-manager blob in place, vm.h).
 *
 * For a real .RPC object, prefer World_BindActorType / World_BindRoutine: they
 * pass the WHOLE object code region as `code`/`len` and put `entryPc` inside it,
 * which is what makes an intra-object branch land where the retail interpreter
 * would land it. A hand-assembled buffer (tests, tools) is self-contained and
 * passes its own buffer instead.
 */
typedef struct WorldScript {
    const uint8_t *code;      /* borrowed bytecode window, NULL when unbound */
    size_t         len;       /* bytes readable from code                     */
    size_t         entryPc;   /* first instruction, an index into code[]      */
    int            bound;     /* 1 when an entry is pinned for this slot       */
    const char    *label;     /* borrowed diagnostic name, may be NULL         */
} WorldScript;

/* ------------------------------------------------------------------ */
/* Stats                                                               */
/* ------------------------------------------------------------------ */

typedef struct WorldStats {
    uint32_t ticks;             /* World_Tick calls since Init                 */
    uint32_t runs;              /* script runs started                          */
    uint32_t skippedNoScript;   /* live slots with no pinned entry              */
    uint32_t skippedNotDue;     /* think-gate skips (only when the gate is on)  */
    uint32_t skippedBudget;     /* skips because the per-tick budget ran out     */
    uint32_t faults;            /* runs that returned nonzero                    */
    uint32_t stepLimitFaults;   /* faults that were the VM's step cap (PD-W2)    */
    uint32_t destroyedDuringRun;/* the script removed its own entity             */
    int      lastFault;         /* the VM fault code of the most recent fault     */
    int      lastFaultSlot;     /* and its slot, -1 when no fault has happened    */
    uint32_t lastFaultPc;       /* object code address of the most recent fault   */
    uint32_t faultAt[8], faultAtCount[8];   /* distinct fault sites, first 8        */
    uint32_t faultByCode[32];   /* VM code histogram; [31] collects driver codes  */
} WorldStats;

/* ------------------------------------------------------------------ */
/* World                                                               */
/* ------------------------------------------------------------------ */

/*
 * The motion hook (C11 mover integration). world.c itself never references a
 * `Phys_*` symbol — it only calls this function pointer when it is non-NULL — so
 * the tick-driver object stays free of the physics lane's link surface and the
 * asset-free world_selftest still links without physics.c/zone/map/PAL. The hook
 * is installed by World_SetMotion (defined in world_motion.c, the only world-lane
 * translation unit that calls into physics) and reads the motion state below.
 */
struct World;
#include "world_msg.h"
typedef void (*WorldMotionFn)(struct World *world, Entity *e, int slot, float dt);

/* Optional pre-motion hook (engine player-intent application). Called after a
 * mover's velocity is read (script tick done) and before the PD-W7 gate/physics;
 * the hook may rewrite the entity's velocity so engine input wins over a
 * script-written velocity at the motion boundary. */
typedef void (*WorldPreMotionFn)(struct World *world, Entity *e, int slot);

typedef struct World {
    EntityPool         *pool;    /* borrowed; must outlive the World           */
    const PcodeObject  *object;  /* borrowed .RPC for name lookups, may be NULL */
    PcodeVm             vm;      /* the one VM for the whole tick (PD-W1)       */
    WorldScript         scripts[WORLD_MAX_SCRIPTS];
    uint32_t            slotFaults[WORLD_MAX_SCRIPTS];
    float               time;    /* level clock analogue (DAT_006bc64c)         */
    int                 thinkGate;    /* PD-W4, default 0                        */
    uint32_t            budget;       /* per-tick run cap, 0 = unlimited (PD-W2) */
    WorldStats          stats;

    /* --- mover motion (C11). Off until World_SetMotion (PD-W7..PD-W10). ----- */
    WorldMotionFn       motionFn;       /* NULL = no motion applied in a tick    */
    WorldPreMotionFn    preMotion;      /* NULL = no pre-motion intent override  */
    const Map          *map;            /* collision source, borrowed            */
    PhysGrids          *grids;          /* grids in use (points at embeddedGrids */
    PhysGrids           embeddedGrids;  /* when this World built them itself)    */
    PhysParams          params;         /* gravity / friction / slide cvars      */
    int                 motionOn;       /* 1 once World_SetMotion succeeded      */
    int                 motionGravity;  /* apply gravity to movers (default 1)   */
    int                 motionFriction; /* apply ground friction (default 1)     */
    int                 gridsBuilt;     /* 1 when Phys_BuildGrids succeeded here */

    /* --- message pump (retail PC_RunEntityMessages). See world_msg.h. ------- */
    WorldMsgState       msg;
    /* Animation driver, run for an actor right after its pump unless the pump says
     * skip (0x402b80); NULL = none. Receives the level clock. */
    int               (*animate)(int slot, float now);
    int                 playerSlot;     /* actor that runs PlayerThink, 0 = none */
} World;

/* Driver-detected fault codes (negative: never collide with the VM's PCVM_*). */
#define WORLD_FAULT_ENTRY_RANGE (-1000)  /* +0x60 is not a valid code address     */
#define WORLD_FAULT_NO_DELAY    (-1001)  /* "No delay for Actor": drain guard hit */

/* Resolve an object code address to the interpreter window + entry pc (codeAddr+1).
 * Returns 0 when it is not executable. Shared with world_msg.c. */
int  World_ResolveCode(const World *world, uint32_t codeAddr, const uint8_t **outCode,
                       size_t *outLen, size_t *outEntryPc);
void World_RecordFault(World *world, int slot, int rc);

/*
 * Bind a pool (and optionally a loaded object for name lookups) and clear every
 * script slot. Re-Init on a live World drops all bindings, so call it once.
 * A NULL world is a no-op; a NULL pool leaves the World unusable until a later
 * World_Init with one, and World_Tick reports WORLD_ERR_ARG.
 */
void World_Init(World *world, EntityPool *pool, const PcodeObject *object);

/* Replace the bound object (NULL unbinds). Does not touch script slots. */
void World_SetObject(World *world, const PcodeObject *object);

/* ------------------------------------------------------------------ */
/* Entry binding                                                       */
/* ------------------------------------------------------------------ */

/*
 * Pin an arbitrary entry for one slot — the caller-set entryPc path this lane
 * falls back to because the retail per-frame entry is unpinned (see the header).
 * `entryPc` must be < len. `label` is borrowed and only used for diagnostics.
 * Returns WORLD_ERR_ARG on a bad slot, a NULL code or an out-of-range entryPc.
 */
int World_SetScript(World *world, int slot,
                    const uint8_t *code, size_t len, size_t entryPc,
                    const char *label);

/* Unpin one slot. WORLD_ERR_ARG on a bad slot. */
int World_ClearScript(World *world, int slot);

/*
 * The PINNED spawn-time binding: resolve `actortype` against the bound object's
 * Services table exactly as PC_CallScriptFunction does (case-insensitive, first
 * match — object.h) and pin `entryPc` at the service's codeAddr + 1, i.e. the
 * address PC_Interpret is entered at (decomp:82180). The whole object code
 * region is used as the code window so intra-object branches behave.
 *
 * WORLD_ERR_NOOBJ with no object bound, WORLD_ERR_NOTFOUND when no service of
 * that name exists, WORLD_ERR_ARG on a bad slot.
 */
int World_BindActorType(World *world, int slot, const char *actortype);

/* Same, against the Routines table (PC_FindScriptByName's table is Services;
 * this exists for named routines such as a per-level think routine). */
int World_BindRoutine(World *world, int slot, const char *routineName);

/* Borrowed view of one slot's entry, NULL for a bad slot. */
const WorldScript *World_ScriptAt(const World *world, int slot);

/* ------------------------------------------------------------------ */
/* Ticking                                                             */
/* ------------------------------------------------------------------ */

/*
 * Run every live entity's per-frame routine once. Per slot, in pool order:
 *
 *   1. skip unless the slot carries ENTITY_FLAG_IN_USE (the same +0x11c bit 31
 *      test Actor_TickEntities uses);
 *   2. resolve the entry: read entity+0x60 (member 24) and, when it is `> 0`,
 *      use it as the per-frame routine (resolved against the bound object — the
 *      pinned dispatch, PD-W6); otherwise fall back to the slot's caller-set
 *      entry, and skip and count when there is neither;
 *   3. apply the per-tick budget and the opt-in think gate;
 *   4. reset the VM's transient state, bind the slot's 444 bytes as self, and
 *      PcodeVm_Execute; a nonzero return — or an unresolvable +0x60 — is counted
 *      as a fault and the loop continues with the next slot, so one entity cannot
 *      stop the others;
 *   5. re-read the in-use bit and count a self-destroy.
 *
 * `dt` advances the level clock (World_Time), which the opt-in think gate
 * compares against entity+0x64 (PD-W4). Returns the number of runs started, or
 * WORLD_ERR_ARG for a NULL world / NULL pool.
 */
int World_Tick(World *world, float dt);

/*
 * Run one entity's actortype service immediately — the pinned spawn-time call
 * (PC_CallScriptFunction), not a per-frame thing. Binds the slot and runs it
 * once, so it is the "actor constructor" entry point. Returns the VM's own
 * return code (0 = clean stop) or a negative world_result.
 */
int World_RunActorType(World *world, int slot, const char *actortype);

/* ------------------------------------------------------------------ */
/* Spawn-time service batch                                            */
/* ------------------------------------------------------------------ */

/*
 * Per-batch tally from World_SpawnServices. This is the spawn-time analogue of
 * WorldStats: it counts ONLY the runs this batch started, so a caller can report
 * "N actors' spawn services ran, M faulted, K now have entity+0x60 set" without
 * subtracting tick history. Faults are ALSO folded into the shared WorldStats
 * (world->stats.faults / slotFaults) so the per-slot fault view stays accurate.
 */
typedef struct WorldSpawnStats {
    uint32_t attempted;          /* (slot, actortype) pairs handed in          */
    uint32_t skippedNotLive;     /* slot was not a live entity                 */
    uint32_t notFound;           /* no service of that name, or entry unresolvable */
    uint32_t servicesFound;      /* resolved to a service and entered          */
    uint32_t ran;                /* runs started (== servicesFound)            */
    uint32_t faults;             /* runs that returned nonzero                 */
    uint32_t stepLimitFaults;    /* faults that were the VM's step cap (PD-W2) */
    uint32_t member24Set;        /* entities whose entity+0x60 > 0 after the run */
    uint32_t destroyedDuringRun; /* the spawn service removed its own entity   */
    int      lastFault;          /* VM code of the last fault in this batch     */
    int      lastFaultSlot;      /* and its slot, -1 when no fault happened     */
} WorldSpawnStats;

/*
 * Run each spawned actor's actortype service once — the batch form of the
 * pinned spawn-time call. For every (slots[i], actortypes[i]) pair it resolves
 * the service exactly as PC_CallScriptFunction does (case-insensitive Services
 * lookup, entry at codeAddr + 1, self = the slot), runs it once with the slot's
 * 444 bytes as self, and — because the spawn service is what deposits the
 * per-frame routine into member 24 — records whether entity+0x60 became > 0.
 *
 * Fault isolation is the whole point: a service that aborts, hits an unimplemented
 * opcode, or trips the VM step cap is counted and the batch continues with the
 * next actor, so one bad actor cannot stop the level from spawning. A service
 * that faults AFTER it has already deposited member 24 still counts toward
 * member24Set — the deposit survives the later fault, which is exactly what the
 * retail engine relies on (the routine pointer is set early in the constructor).
 *
 * `count` may be 0 (no-op). NULL slots/actortypes/world/pool -> WORLD_ERR_ARG.
 * Per-item results land in *outStats when it is non-NULL. Returns WORLD_OK.
 */
int World_SpawnServices(World *world, const int *slots,
                        const char *const *actortypes, int count,
                        WorldSpawnStats *outStats);

/* ------------------------------------------------------------------ */
/* Knobs and reporting                                                 */
/* ------------------------------------------------------------------ */

/* Level clock, advanced by World_Tick. DAT_006bc64c analogue. */
float World_Time(const World *world);

/* PD-W4: gate each entity on entity+0x64 vs the clock. Off by default. */
void World_SetThinkGate(World *world, int enabled);
int  World_ThinkGate(const World *world);

/* PD-W2: cap the runs started per tick (0 = unlimited, the default). */
void World_SetEntityBudget(World *world, uint32_t maxRunsPerTick);
uint32_t World_EntityBudget(const World *world);

const WorldStats *World_Stats(const World *world);
uint32_t World_FaultCount(const World *world);
uint32_t World_SlotFaults(const World *world, int slot);

/* Zero the stats block (not the clock, not the bindings). */
void World_ResetStats(World *world);

/* ------------------------------------------------------------------ */
/* Mover motion (C11)                                                  */
/* ------------------------------------------------------------------ */
/*
 * After the per-entity script step, World_Tick applies motion to live MOVER
 * entities through the physics core. The integration is:
 *
 *   1. read the entity velocity from entity +0x74/+0x78/+0x7c (PINNED — audit
 *      row 31: move-block +0x10 velocity comes from entity +0x74..7c; the move
 *      block's own +0x10 is the COPY, not the entity field);
 *   2. gravity: velocity.z -= g*dt (g = a_gravity 2400 or a_lowgravity 1200).
 *      Because delta is then built as velocity*dt, this reproduces the pinned
 *      "gravity enters delta.z as g·dt²" (audit §8 item 1) while letting free
 *      fall accumulate in the persisted velocity (PD-W8);
 *   3. friction: Phys_ApplyFriction on velocity.xy (the Quake PM_Friction law,
 *      note §8 / audit #100);
 *   4. build a PhysMoveBlock from the entity origin (+0x68/6c/70), collider
 *      radius/height (+0xdc/+0xe0), spawner (+0x24), flag words (+0x11c/+0x120)
 *      and delta = velocity*dt (PINNED — audit row 32: delta is velocity*frametime,
 *      NOT entity +0x80), sweepMask = faces|actors|polyobjs (the entity-builder
 *      default 7, audit #37);
 *   5. Phys_SlideMove against the map collision grids (built with
 *      Phys_BuildGrids if this World has not built them yet);
 *   6. write the resulting origin back to +0x68/6c/70 and the velocity back to
 *      +0x74/78/7c. On a blocked move the velocity component along the hit
 *      normal is removed (the slide model's horizontal-contour result: the
 *      normal component is what the surface stops).
 *
 * THE GATE (PD-W7). entity.h pins no dedicated "is a mover" flag, and the
 * vertical floor sweep that would set an on-ground flag (PH_SweepVertical) is not
 * in this lane. So motion is gated on: the slot is live (ENTITY_FLAG_IN_USE) AND
 * its velocity is non-zero (|v|² > WORLD_MOTION_MIN_SPEED_SQ). A static prop has
 * zero velocity and is therefore never moved; a mover whose velocity is killed by
 * a wall stops being driven. The airborne/grounded split that retail uses to pick
 * gravity-vs-friction is unpinned (PD-W8): the port applies gravity and friction
 * to movers and lets the floor hold a grounded mover (the slide blocks downward
 * motion and the normal-kill zeroes the accumulated z velocity). Both are
 * individually switchable for tests via World_SetMotionGravity /
 * World_SetMotionFriction.
 */
#define WORLD_MOTION_MIN_SPEED_SQ 1e-6f

/*
 * Enable mover motion. `map` is the collision source (borrowed, must outlive the
 * World). If this World has not built collision grids yet it builds them from
 * `map` with Phys_BuildGrids (the map must carry a zone). `params` NULL selects
 * the pinned Phys_DefaultParams. Returns WORLD_OK, WORLD_ERR_ARG on a NULL
 * world/map, or WORLD_ERR_NOGRID if the grids could not be built.
 */
int World_SetMotion(World *world, const Map *map, const PhysParams *params);
void World_SetPreMotion(World *world, WorldPreMotionFn fn);

/* Turn motion off (the hook is cleared; grids/bindings are left in place). */
void World_DisableMotion(World *world);
int  World_MotionEnabled(const World *world);

/* Gravity / friction sub-switches (both default ON when motion is enabled). */
void World_SetMotionGravity(World *world, int enabled);
void World_SetMotionFriction(World *world, int enabled);

#ifdef __cplusplus
}
#endif

#endif /* TNP_ENGINE_WORLD_H */
