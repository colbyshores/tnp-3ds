/*
 * prims.h — PC_PRIM host-function FRAMEWORK for the Take No Prisoners pcode VM.
 * Phase 3, C11. Lane: this file + prims.c + tests/prims_selftest.c
 * (+ tests/Makefile.prims). This lane does NOT touch vm.c/vm.h, values.c,
 * opcodes.* or object.* — it only adds the registry and a few self-contained
 * prims that the interpreter will later call when a script invokes a registered
 * primitive.
 *
 * WHAT A "PRIM" IS
 *   The `.RPC` object's Prims table (object.h: `ObjectEntry` with `field2` =
 *   native identity `0xffff - i` and `aux` = declared arity) names the native C
 *   functions a script may call. The retail engine keeps a separate registry of
 *   host implementations and binds them to the loaded table LAZILY, by name, on
 *   first call (scripting.md §6): `PC_RegisterPrim(name, fn)` prepends a
 *   `{ name, fn, next }` record to a list, and `PC_Interpret` walks that list,
 *   compares the registered name against the loaded record's name byte-wise
 *   (CASE-SENSITIVE), caches the pointer, and faults with
 *   `"PC_Parse: Primary (%s) unregistered!"` when nothing matches. This file is
 *   the port's equivalent of that registry: a name-keyed table of host
 *   implementations, plus an optional object-identity binding so the interpreter
 *   can also resolve a prim by the `0xffff - i` value it read from bytecode.
 *
 *   The registry is the seam between the interpreter (which owns the value stack
 *   and the loaded object) and the engine subsystems (which own the actual
 *   effects). A prim here must be self-contained: it may not reach into the
 *   entity table, netcode, or the loaded object, because none of that is wired
 *   yet. The prims implemented in prims.c are exactly the ones that need nothing
 *   beyond their arguments and a log sink.
 *
 * ONLY REGISTER WHAT YOU IMPLEMENT
 *   The retail engine registers 234 prims; the shipped objects declare 238, and
 *   eight of those (e.g. `rand`, `setFaceFlags`, `thrustStraffe`) are declared
 *   but NEVER registered and fault at run time (scripting.md §7). This port
 *   registers only the prims it actually implements and leaves the rest
 *   unregistered, so an unimplemented prim resolves to NULL and the interpreter
 *   faults exactly as the original does for an unregistered prim. A prim whose
 *   NAME and ARITY are pinned but whose exact semantics are inferred is marked
 *   PORT DECISION in prims.c; a prim whose semantics cannot be pinned at all is
 *   not registered.
 *
 * CALLING CONVENTION — PORT DECISION (PD-P1)
 *   Retail calls a prim as `fn(argc, &values[sp], &tags[sp])` (cdecl, three
 *   args) and the callee pushes its own result onto the shared value stack, so
 *   the callee owns stack discipline (scripting.md §6). That convention hands a
 *   raw stack pointer and a parallel tag array to every native, which is the
 *   wrong shape for a portable port. This framework instead uses the signature
 *   the lane brief specifies: the interpreter pops `argc` arguments into a
 *   contiguous `args[]` array, calls the prim, and pushes `*ret` when the prim
 *   returns 0 and wrote a non-void value. The prim never touches the stack.
 *   Return 0 = ok; nonzero = fault (see the PCODE_PRIM_ERR_* codes).
 *
 * STRING ARGUMENTS — PORT DECISION (PD-P2)
 *   A string the compiler emitted as a literal reaches the VM as
 *   `PCV_STRING_INDEX` (vm.h): a raw string-table INDEX, not a `char *`. Only
 *   the interpreter, which holds the loaded object's string table, can turn that
 *   index into text. A prim therefore accepts BOTH shapes:
 *     - `PCV_STRING`  -> the resolved `char *`, used directly;
 *     - `PCV_STRING_INDEX` or `PCV_INT` -> an UNRESOLVED index, rendered as
 *       `<str #N>` (N = the integer value). A printing prim must not crash or
 *       `strcmp` an integer; it prints the placeholder and returns success.
 *   The interpreter is expected to resolve indices before calling, but the prims
 *   are written to survive an unresolved one.
 *
 * LOOKUP KEYS
 *   Name lookup is CASE-SENSITIVE, matching retail's byte-wise lazy binding
 *   (scripting.md §6) — note this is the OPPOSITE of the object table's
 *   case-insensitive `Object_Find*` (object.h), so the two must not be
 *   conflated. Identity lookup matches the bound `nativeId` (`0xffff - i`); a
 *   prim registered without an identity (`nativeId == -1`) is found by name only
 *   until the interpreter binds it with PcodePrims_BindIdentity while walking a
 *   loaded object's Prims table.
 *
 * Storage: a fixed static table (PCODE_PRIMS_MAX rows). Retail uses a bump
 * arena; a static table is simpler, allocation-free, and large enough for the
 * 234 retail prims with headroom. Names are BORROWED (a string literal for a
 * built-in, or a pointer into a loaded object's blob for an interpreter-registered
 * prim) and must outlive the entry — the same lifetime rule as object.h.
 *
 * Platform surface: PAL_Log only (the default log sink), plus libm
 * (sinf/cosf/floorf) for the math prims. No libc string/memory calls — the
 * integer/float formatters are hand-rolled so `make -C src/engine boundary`
 * stays clean (sprintf is not on the engine's allowlist).
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only — nothing
 * here is copied from the binary.
 */
#ifndef TNP_PCODE_PRIMS_H
#define TNP_PCODE_PRIMS_H

#include <stddef.h>
#include "vm.h"   /* PcodeValue, PcodeVm */

#ifdef __cplusplus
extern "C" {
#endif

/* Registry capacity. The retail engine registers 234 prims; this leaves room. */
#define PCODE_PRIMS_MAX 256

/*
 * Result codes for PcodePrimFn and the registry helpers. 0 = success (the brief's
 * "0 = ok"); nonzero = a fault the interpreter should treat as a prim failure.
 */
enum {
    PCODE_PRIM_OK        = 0,
    PCODE_PRIM_ERR_ARG   = 1,  /* wrong argc, or an argument of the wrong type */
    PCODE_PRIM_ERR_STATE = 2   /* bad registration: NULL/dup name, dup id, full */
};

/*
 * A host primitive. `args` holds `argc` already-popped arguments in source order
 * (args[0] is the first/outermost argument, the deepest on the stack). `ret` is
 * where the prim writes its result; a void prim leaves it PCV_VOID. Returns 0 on
 * success, nonzero (a PCODE_PRIM_ERR_*) to fault. `vm` is provided for prims that
 * will later need VM context; the self-contained prims in this lane ignore it.
 */
typedef int (*PcodePrimFn)(PcodeVm *vm, const PcodeValue *args, int argc,
                           PcodeValue *ret);

/*
 * A MULTI-VALUE host primitive. Some retail natives push more than one value:
 * `keyNormalFor` pushes three floats (an entity's `normal` vector, or 0,0,1 when
 * absent) and `manyKeyValuesFor` pushes one float per matching key plus the count
 * as an int. The single-return PcodePrimFn contract (one *ret) cannot express that,
 * so a multi-value prim takes no `ret` and pushes its own results directly through
 * PcodeVm_Push (vm.h), exactly as the retail natives write successive slots into
 * the shared value stack. The dispatcher (vm.c vm_call_prim) recognises a multi
 * prim by its registry entry carrying a non-NULL multifn and pushes NOTHING after
 * it, so the prim owns its full stack effect.
 *
 * Bounds: every push goes through PcodeVm_Push, which faults the VM on overflow. A
 * multi prim must check each push's return and stop (returning a nonzero
 * PCODE_PRIM_ERR_* code) the moment a push fails, so a prim that would run off the
 * stack faults rather than corrupting memory. Returns 0 on success, nonzero to fault.
 */
typedef int (*PcodePrimMultiFn)(PcodeVm *vm, const PcodeValue *args, int argc);

/* One registry entry. Fields are read directly by the interpreter. */
typedef struct PcodePrim {
    const char      *name;     /* script-visible name, borrowed, never NULL         */
    PcodePrimFn      fn;       /* single-value impl, or NULL for a multi-value prim */
    PcodePrimMultiFn multifn;  /* multi-value impl, or NULL for a single-value prim */
    int              arity;    /* declared arg count (object Prims `aux`), >= 0     */
    int              nativeId; /* bound object identity (0xffff - i), or -1 unbound */
} PcodePrim;

/* ------------------------------------------------------------------ */
/* Registry lifecycle                                                  */
/* ------------------------------------------------------------------ */

/*
 * Register the built-in prims implemented in prims.c. Idempotent: a name already
 * present is left untouched, so calling it after the interpreter has registered
 * its own prims is safe. Built-ins are registered with nativeId = -1 (their real
 * identity is object-specific) and are found by name until bound.
 */
void PcodePrims_Init(void);

/* Drop every registration (used by tests; the engine does not call this). */
void PcodePrims_Reset(void);

/* 1 for a prim the retail exe itself never registers (it warns and carries on). */
int PcodePrims_IsRetailUnregistered(const char *name);

/* ------------------------------------------------------------------ */
/* Register / query                                                    */
/* ------------------------------------------------------------------ */

/*
 * Register `fn` under `name`. `arity` is the declared argument count.
 * `nativeId` is the object identity to bind now, or -1 to leave unbound.
 * Returns PCODE_PRIM_OK, or PCODE_PRIM_ERR_STATE on a NULL name/fn, a negative
 * arity, a full table, a duplicate name (case-sensitive — retail refuses
 * duplicates via PC_PrimExists, scripting.md §1), or a nativeId already taken.
 */
int PcodePrims_Register(const char *name, int nativeId, int arity, PcodePrimFn fn);

/*
 * Register a MULTI-VALUE prim (PcodePrimMultiFn) under `name`. Identical validation
 * to PcodePrims_Register (NULL name/fn, negative arity, full table, duplicate
 * case-sensitive name, or an already-taken nativeId all yield PCODE_PRIM_ERR_STATE),
 * but the entry's `fn` is NULL and its `multifn` is `fn`, which is how the
 * interpreter distinguishes a multi prim from a single one. A name may be registered
 * as at most one kind.
 */
int PcodePrims_RegisterMulti(const char *name, int nativeId, int arity,
                             PcodePrimMultiFn fn);

/*
 * Attach (or change) the object identity of an already-registered prim. The
 * interpreter calls this while walking a loaded object's Prims table so that
 * PcodePrims_Find can resolve the `0xffff - i` value from bytecode. Returns
 * PCODE_PRIM_OK, or PCODE_PRIM_ERR_STATE if `name` is unknown or `nativeId`
 * (>= 0) is already bound to a different prim.
 */
int PcodePrims_BindIdentity(const char *name, int nativeId);

/* First prim whose bound identity == nativeIdentity, or NULL. A negative
 * identity never matches (unbound prims are -1). */
PcodePrim *PcodePrims_Find(int nativeIdentity);

/* First prim whose name == `name` (CASE-SENSITIVE), or NULL. NULL name -> NULL. */
PcodePrim *PcodePrims_FindByName(const char *name);

/* Number of registered prims. */
int PcodePrims_Count(void);

/* ------------------------------------------------------------------ */
/* Invoke helper                                                       */
/* ------------------------------------------------------------------ */

/*
 * Null-safe dispatch: returns PCODE_PRIM_ERR_STATE if `prim` or its fn is NULL
 * (so a missing prim faults the same way an unregistered one does), otherwise
 * forwards to prim->fn(vm, args, argc, ret).
 */
int PcodePrim_Call(const PcodePrim *prim, PcodeVm *vm, const PcodeValue *args,
                   int argc, PcodeValue *ret);

/*
 * Null-safe multi-value dispatch: returns PCODE_PRIM_ERR_STATE if `prim` is NULL or
 * is not a multi-value prim (its multifn is NULL), otherwise forwards to
 * prim->multifn(vm, args, argc). The multi prim pushes its own results; there is no
 * `ret`.
 */
int PcodePrim_MultiCall(const PcodePrim *prim, PcodeVm *vm,
                        const PcodeValue *args, int argc);

/* ------------------------------------------------------------------ */
/* Log sink seam                                                       */
/* ------------------------------------------------------------------ */

/*
 * The printing prims emit through this sink. It defaults to PAL_Log; the engine
 * can redirect it (e.g. to the console ring) and tests install a capture sink.
 * Passing NULL restores PAL_Log. The sink must not modify `msg`.
 */
void PcodePrims_SetLogSink(void (*sink)(const char *msg));

/* ------------------------------------------------------------------ */
/* Keyed-value provider seam (entity-bound prims)                      */
/* ------------------------------------------------------------------ */

/*
 * The keyed-value prims (keyValue) read the SELF entity's world-actor index from
 * selfEntity + 0x134 (PINNED member, entity.h ENTITY_O_KV_INDEX) and resolve a
 * key name to a value through this host callback. The keyed-value table lives in
 * the loaded map (Map_FindKey / KV_IndexForWorldActorKey / KV_FloatForKey), which
 * a self-contained prim cannot reach, so the engine (or a test harness that owns
 * the map) installs the provider — the same injection pattern as the log sink.
 *
 * `kvIndex` is the world-actor index read from the entity (>= 0). `key` is the
 * resolved key text. On a hit the provider returns 1 and writes *outFloat (the
 * retail KV_FloatForKey value, i.e. the stored string parsed as a float); on a
 * miss (key absent) it returns 0 and the prim falls back to its default argument.
 * The provider must not modify `key`. Passing fn = NULL clears the provider, after
 * which the keyed-value prims always take the default path (matching retail's
 * "key not found" branch) rather than faulting.
 */
typedef int (*PcodePrimKvFloatFn)(void *user, int kvIndex, const char *key,
                                  float *outFloat);
void PcodePrims_SetKvFloatProvider(PcodePrimKvFloatFn fn, void *user);

/*
 * The `keyValueFor` prim reads the keyed-value index of an entity OTHER than self:
 * it resolves the target entity's world-actor index from the VM's entity pool
 * (vm->entityPoolBase + entityIndex*444 + 0x134, the same member keyValue reads on
 * SELF) and then resolves the key through the SAME kvIndex-keyed provider above.
 * No separate seam is needed: the entity is identified by the kvIndex read from the
 * pool, which is exactly what the provider is keyed by.
 */

/*
 * The `manyKeyValuesFor` prim (0x4535b0) enumerates EVERY keyed-value pair whose
 * key matches, pushing one float per match and then the count as an int. Retail
 * drives that with a KV_FindKey loop (KV_FindKey @ 0x4971a0 returns the next key
 * index >= a cursor whose key matches case-insensitively, or -1; KV_FloatForKey @
 * 0x497230 parses that pair's value as a float). A self-contained prim cannot reach
 * the map's keyed-value table, so the engine installs this provider — the same
 * injection pattern as the KV float provider.
 *
 * `kvIndex` is the world-actor index read from the entity (>= 0). `key` is the
 * resolved key text. The provider writes the float value of every matching pair into
 * `outFloats` (at most `maxOut` of them, in map order) and sets `*outCount` to how
 * many it wrote. It must not write past `outFloats[maxOut - 1]`. Returns 0 on
 * success. Passing fn = NULL clears the provider, after which `manyKeyValuesFor`
 * finds zero matches and pushes only the count 0 (the same "no matches" shape as a
 * key that simply does not repeat).
 */
typedef int (*PcodePrimKvFindFn)(void *user, int kvIndex, const char *key,
                                 float *outFloats, int maxOut, int *outCount);
void PcodePrims_SetKvFindProvider(PcodePrimKvFindFn fn, void *user);

/*
 * The `keyNormalFor` prim (0x453400) reads an entity's `normal` keyed-value — a
 * string of three space-separated floats ("%f %f %f") — and pushes the three floats,
 * or 0,0,1 when the key is absent. Retail finds the key with KV_IndexForWorldActorKey
 * (0x497130, first case-insensitive match) and parses the value with sscanf "%f %f
 * %f". A self-contained prim cannot reach the map's keyed-value table nor parse a
 * float string portably, so the engine installs this provider: given the entity's
 * `kvIndex` and the key text it fills `out[0..2]` with the three floats IN STRING
 * ORDER (out[0] = first %f) and returns 1 when the key is present, or returns 0 when
 * it is absent (leaving `out` untouched). Passing fn = NULL clears the provider,
 * after which `keyNormalFor` always takes the absent path (0,0,1).
 */
typedef int (*PcodePrimKvNormalFn)(void *user, int kvIndex, const char *key,
                                   float out[3]);
void PcodePrims_SetKvNormalProvider(PcodePrimKvNormalFn fn, void *user);

/*
 * The `keyString` (0x453a40) / `keyStringFor` (0x453b10) prims resolve a keyed
 * value to a STRING ID rather than a float. Retail does it in two steps
 * (decomp tnp_decompiled.c:74641 / 74690):
 *   1. KV_IndexForWorldActorKey(kvIndex, key) (0x497130) finds the first
 *      case-insensitive pair whose key matches and returns its index, or -1.
 *   2. KV_StringIdForKey(kvIndex, keyIndex) (0x4972b0) reads that pair's VALUE
 *      text out of the map's kvpairs pool and interns it against the CURRENT
 *      OBJECT'S string table: FUN_00459d70 scans DAT_0052e5e4 (the "PC_Strings"
 *      array PC_LoadObject builds from the loaded object, decomp 75992) with
 *      __strcmpi and returns the matching index, or 0 when the value text is not
 *      in that table. The prim pushes that index with tag 3 (string).
 *
 * So the "map string id" is NOT a separate namespace: it is an index into the
 * loaded object's string table — the same namespace as PCV_STRING_INDEX (vm.h:
 * "a raw string-table INDEX"). The map stores only raw KV text (map.h
 * MapKeyValuePair.value[32]); the id is produced by interning that text against
 * the object string table. Interning needs the object string table, which a
 * self-contained prim cannot reach, so the engine installs this provider — the
 * same injection pattern as the KV float/find/normal providers.
 *
 * `kvIndex` is the world-actor index read from the entity (>= 0). `key` is the
 * resolved key text. On a KEY HIT the provider returns 1 and writes *outStringId
 * with the interned object-string-table index (0 when the value text is absent
 * from that table — exactly retail's FUN_00459d70 miss, which is still a valid
 * id, not a key miss). On a KEY MISS (KV_IndexForWorldActorKey < 0) it returns 0
 * and the prim falls back to its default argument. Passing fn = NULL clears the
 * provider, after which every lookup is a miss and the prims always take the
 * default path (retail's "key not found" branch).
 */
typedef int (*PcodePrimKvStringIdFn)(void *user, int kvIndex, const char *key,
                                     int *outStringId);
void PcodePrims_SetKvStringIdProvider(PcodePrimKvStringIdFn fn, void *user);

/*
 * manyKeyStringsFor: every matching pair's interned string id, in map order.
 * Returns the number written (0 on a miss). The id is pushed as a FLOAT, matching
 * the retail body (tag 2), even though it is an id.
 */
typedef int (*PcodePrimKvStringFindFn)(void *user, int kvIndex, const char *key,
                                       int *outIds, int maxOut);
void PcodePrims_SetKvStringFindProvider(PcodePrimKvStringFindFn fn, void *user);

/* ------------------------------------------------------------------ */
/* Entity-destroy seam (remove prim)                                   */
/* ------------------------------------------------------------------ */

/*
 * The `remove` prim destroys the entity at a given pool index. Destroying an
 * entity is the entity lane's job (`Entity_Destroy`, entity.h), which a
 * self-contained prim may not call directly, so the engine installs this host
 * callback — the same injection pattern as the KV provider and the log sink.
 *
 * `entityIndex` is the pool slot index resolved from the prim's argument. The
 * engine's provider calls `Entity_Destroy(pool, entityIndex)` and is responsible
 * for bounds-checking it. Passing fn = NULL clears the provider, after which
 * `remove` is a no-op that still returns void success (matching retail's
 * always-returns, never-faults shape) rather than faulting, so the prim is safe to
 * register before the entity lane is wired.
 */
typedef int (*PcodePrimDestroyFn)(void *user, int entityIndex);
void PcodePrims_SetDestroyProvider(PcodePrimDestroyFn fn, void *user);

/* ------------------------------------------------------------------ */
/* Actor-grid seam (linkActor / unlinkActor prims)                     */
/* ------------------------------------------------------------------ */

/*
 * The `linkActor` (0x45ab20) / `unlinkActor` (0x45ab60) prims insert an entity
 * into / remove it from the runtime actor grid — the 256-unit cell grid whose
 * intrusive lists live in the entity at +0x1a4/+0x1a8 (actor-entity.md §2).
 * Retail resolves the entity index (float truncated to int, else int), takes the
 * entity pointer (EntityFromIndex), and calls Actor_GridLink (0x402980) or
 * Actor_GridUnlink (0x402a60); both return void and push nothing.
 *
 * Linking an entity is the entity lane's job (Entity_GridLink / Entity_GridUnlink,
 * entity.h), which a self-contained prim may not call directly, so the engine
 * installs this host callback — the same injection pattern as the destroy
 * provider. `entityIndex` is the pool slot index resolved from the prim's
 * argument; `link` is 1 for linkActor and 0 for unlinkActor. The provider owns
 * the bounds check (retail passes the index straight to EntityFromIndex). Passing
 * fn = NULL clears the provider, after which both prims are no-ops that still
 * return void success (retail's always-returns shape), so they are safe to
 * register before the grid is wired.
 */
typedef int (*PcodePrimActorGridFn)(void *user, int entityIndex, int link);
void PcodePrims_SetActorGridProvider(PcodePrimActorGridFn fn, void *user);

/* ------------------------------------------------------------------ */
/* Animation-state seam (setAnim prim)                                 */
/* ------------------------------------------------------------------ */

/*
 * The `setAnim` prim (PC_Prim_setAnim @ 0x452410) is a thin wrapper over
 * SEQ_SetNextState (0x4759a0): it resolves the entity index (arg0) and the
 * animation state (arg1) — each a float truncated to int, else an int — and calls
 * SEQ_SetNextState(entityIndex, state), which sets the entity's animation-state
 * fields (animation.md §6.1/§6.2): +0x00 previous state, +0x04 current state,
 * +0x08 start frame (animHdr[state].startFrame) and +0x0c deadline — but ONLY
 * when the new state differs from the current one (the `if (param_2 != piVar1[1])`
 * guard wraps the whole body). The SEQ registry (animHdr / the frame table) and
 * the entity pool are not reachable from this lane, so the effect runs through
 * this host callback — the same injection pattern as the destroy / actor-grid
 * providers. `entityIndex` and `state` are the resolved integer arguments; the
 * provider owns the SEQ lookup (Seq_FrameForState / Anim_StartFrameForState), the
 * level clock used for the deadline, and the bounds check. Passing fn = NULL
 * clears the provider, after which `setAnim` is a void no-op (the same
 * always-returns shape as `remove`), so it is safe to register before the SEQ /
 * entity lanes are wired.
 */
typedef int (*PcodePrimSetAnimFn)(void *user, int entityIndex, int state);
void PcodePrims_SetSetAnimProvider(PcodePrimSetAnimFn fn, void *user);

/* ------------------------------------------------------------------ */
/* Level-clock seam (spawn prim +0x64)                                 */
/* ------------------------------------------------------------------ */

/*
 * The `spawn` prim stamps the new entity's next-think field (+0x64) with the
 * level clock — retail reads the global DAT_006bc64c (seconds, animation.md §1).
 * This lane owns no clock, so the prim reads it through this caller-provided seam
 * (the engine installs PAL_Time / its level clock; a test installs a fixed value)
 * rather than inventing one. Returns the clock in seconds. Passing fn = NULL makes
 * the prim pass 0.0f to the spawn provider (PD-P18).
 */
typedef float (*PcodePrimClockFn)(void *user);
void PcodePrims_SetLevelClockProvider(PcodePrimClockFn fn, void *user);

/* ------------------------------------------------------------------ */
/* Spawn seam (spawn prim)                                             */
/* ------------------------------------------------------------------ */

/*
 * The `spawn` prim (PC_Prim_spawn @ 0x44e320) creates a new entity at the
 * spawner's origin + yaw and stamps two fields on it: +0x24 = the spawner's index
 * and +0x64 = the level clock (actor-defs.md §4, decomp 71640-71653). Creating an
 * entity is the entity lane's job (Entity_Spawn, entity.h), which a self-contained
 * prim may not call directly, so the effect runs through this host callback — the
 * same injection pattern as the destroy / actor-grid providers. `spawnerIndex` is
 * the resolved integer argument; `levelClock` is the value read from the clock
 * seam above. The provider reads the spawner's origin (+0x68/6c/70) and yaw
 * (+0xa4) from its pool, calls Entity_Spawn(pool, x, y, z, yaw, 0, 0), writes the
 * new entity's +0x24 = spawnerIndex and +0x64 = levelClock, and returns the new
 * pool index (>= 0) or a negative code on failure (Entity_Spawn returns
 * ENTITY_ERR_FULL when the pool is full). The prim pushes the returned index, or
 * -1 when it is negative — retail pushes -1 on the Actor_Create-fails branch.
 * Passing fn = NULL clears the provider, after which `spawn` pushes -1 (the
 * "could not create" result) rather than faulting.
 */
typedef int (*PcodePrimSpawnFn)(void *user, int spawnerIndex, float levelClock);
void PcodePrims_SetSpawnProvider(PcodePrimSpawnFn fn, void *user);

/*
 * The `spawnXYZ` prim (PC_Prim_spawnXYZ @ 0x44e410) is `spawn` with an explicit
 * destination instead of the spawner's own origin: it resolves the spawner index
 * (arg0, float truncated to int, else int) and three coordinate floats (arg1..arg3),
 * then calls Actor_Create(x, y, z, spawner.yaw(+0xa4), 0, 0) — the new entity takes
 * the SPANNER's yaw but the ARGUMENT's position — stamps +0x24 = spawner index and
 * +0x64 = the level clock, and pushes the new index (tag int) or -1 on failure. The
 * camera service uses it (0x11c67) to make a throwaway actor at the desired follow
 * point so `angleToActor` can read the yaw to it. Creating an entity is the entity
 * lane's job, so the effect runs through this host callback — the same injection
 * pattern as the spawn provider, but with the coordinates supplied by the script
 * rather than read from the spawner. `spawnerIndex` supplies the yaw; `x`/`y`/`z`
 * are the resolved coordinate arguments; `levelClock` is read from the level-clock
 * seam (PcodePrims_SetLevelClockProvider). The provider reads the spawner's yaw
 * (+0xa4) from its pool, calls Entity_Spawn(pool, x, y, z, yaw, 0, 0), stamps
 * +0x24/+0x64, and returns the new pool index (>= 0) or a negative code on failure.
 * The prim pushes the returned index, or -1 when it is negative (retail's
 * Actor_Create-fails value). Passing fn = NULL clears the provider, after which
 * `spawnXYZ` pushes -1 (the "could not create" result) rather than faulting.
 */
typedef int (*PcodePrimSpawnXYZFn)(void *user, int spawnerIndex, float x, float y,
                                   float z, float levelClock);
void PcodePrims_SetSpawnXYZProvider(PcodePrimSpawnXYZFn fn, void *user);

/*
 * The `findNonThinkingVisible` prim (PC_Prim_findNonThinkingVisible @ 0x46b4d0) is
 * the camera service's "camera stuck in geometry" trace (0x11582): it walks the
 * runtime actor grid around the self entity, keeps actors whose next-think field
 * (+0x64) is the -1.0f "not thinking" sentinel and whose type words (+0x54/+0x58)
 * match the two mask arguments, tests each against a horizontal/vertical view cone
 * centred on the self entity's yaw (+0xa4) and the pitch argument, and pushes the
 * NUMBER of visible actors it found (capped at the max-count argument) as an int.
 * The grid (Grid_CellRangeForSphere + the cell lists) and the view-cone visibility
 * test are the actor-grid/render lanes' job and are NOT pinned in this lane
 * (camera-pcode.md §6.4 leaves the geometry and member meanings uncharacterised),
 * so the trace runs through this host callback — the same injection pattern as the
 * other subsystem seams. The prim owns only the PINNED argument resolution and the
 * int-count return shape; the provider performs the grid walk + cone test and
 * returns the count. `selfIndex` is the resolved self entity; `maskA`/`maskB` the
 * two type masks; `minDist`/`maxDist` the distance band; `maxCount` the cap;
 * `hCone`/`vCone` the horizontal/vertical cone half-angles (radians); `pitchRef` the
 * pitch reference. Passing fn = NULL clears the provider, after which the prim
 * reports 0 visible actors (retail's "nothing found" count) rather than faulting, so
 * it is safe to register before the actor grid is wired.
 */
typedef int (*PcodePrimVisibleFn)(void *user, int selfIndex, int maskA, int maskB,
                                  float minDist, float maxDist, int maxCount,
                                  float hCone, float vCone, float pitchRef);
void PcodePrims_SetVisibleProvider(PcodePrimVisibleFn fn, void *user);

/*
 * runService self/service seam. The prim resolves arg0 as the self index and
 * passes arg1's resolved string; the host runs the named service in the bound
 * object with that self (a nested VM run in world_script.c, preserving the
 * caller's stack and sharing globals/naturals). Passing NULL clears the
 * provider, after which runService is a void no-op.
 */
typedef int (*PcodePrimServiceFn)(void *user, PcodeVm *vm, int selfIndex,
                                  const char *serviceName);
void PcodePrims_SetServiceProvider(PcodePrimServiceFn fn, void *user);

/*
 * Player-record seam for getPlayerHandicap / setAssassinTarget /
 * getAssassinTarget. The engine maps an entity index to its player slot
 * (0..3, -1 when the entity is not a player), exactly like FUN_0044db30/
 * FUN_0044db70. The prims keep a small per-player record (handicap int,
 * assassin target int) because the retail PC record block is not in this lane.
 * NULL provider means no entity is a player (handicap 0, target -1).
 */
typedef int (*PcodePrimPlayerIndexFn)(void *user, int entityIndex);
void PcodePrims_SetPlayerProvider(PcodePrimPlayerIndexFn fn, void *user);

/* Player handicap value for getPlayerHandicap (per player index). NULL -> the
 * lane's stored record value (0 by default). */
typedef int (*PcodePrimHandicapFn)(void *user, int playerIndex);
void PcodePrims_SetHandicapProvider(PcodePrimHandicapFn fn, void *user);

/* ------------------------------------------------------------------ */
/* Random-value seam (frand prim)                                      */
/* ------------------------------------------------------------------ */

/*
 * The `frand` prim (PC_Prim_frand @ 0x451e30, decomp tnp_decompiled.c:74537) is a
 * thin wrapper over the engine RNG FUN_004aed40: it reads its scale argument
 * (float, or int widened to float), draws one unsigned integer from the RNG, and
 * pushes `(float)(int)rng * (1.0f/32768.0f) * scale` as a float — i.e. a
 * pseudo-random float in [0, scale) when the RNG yields [0, 32768). The RNG's
 * seed/state is engine-owned and not pinned here, so — exactly as the level clock
 * is read through PcodePrims_SetLevelClockProvider rather than invented — the
 * random draw is read through this host callback rather than a fabricated LCG.
 * `user` is the provider's context; the provider returns the next raw unsigned
 * RNG value (the value the retail `(int)FUN_004aed40()` would have produced).
 * Passing fn = NULL clears the provider, after which `frand` draws 0 and pushes
 * 0.0f (the deterministic "no RNG wired" stand-in, the same always-returns shape
 * as spawn's no-provider path), so the prim is safe to register before the RNG is
 * wired.
 */
typedef uint32_t (*PcodePrimRandFn)(void *user);
void PcodePrims_SetRandProvider(PcodePrimRandFn fn, void *user);

/* Draw from the installed generator (0 with none). I_RAND, `frand` and the retail
 * spawn prims share ONE stream (CRT rand 0x4aed40), so they all come through here. */
uint32_t PcodePrims_Rand(void);
int      PcodePrims_HasRand(void);

/* ------------------------------------------------------------------ */
/* Subactor seam (linkSubactor / offsetSubactor prims)                 */
/* ------------------------------------------------------------------ */

/*
 * The `linkSubactor` (0x45a050) / `offsetSubactor` (0x45a170) prims attach a
 * subactor to an actor and offset a subactor's position. Retail resolves the
 * actor index (float truncated to int, else int) — and for linkSubactor the
 * subactor index the same way — then calls the entity lane's subactor routines
 * (FUN_00402f10 link / FUN_00402fe0 offset). Both return void and push nothing.
 * The subactor lists live in the entity pool, which a self-contained prim may not
 * reach, so the effect runs through this host callback — the same injection
 * pattern as the destroy / actor-grid / setAnim providers. `actorIndex` is the
 * resolved actor pool slot; `subactorIndex` is the resolved subactor slot (0 for
 * offsetSubactor, which does not take one); `dx`/`dy`/`dz` are the offset floats
 * (0 for linkSubactor, which does not take them). The provider owns the bounds
 * check (retail passes the indices straight to EntityFromIndex). Passing fn =
 * NULL clears the provider, after which both prims are void no-ops that still
 * return void success (retail's always-returns shape), so they are safe to
 * register before the subactor lists are wired.
 */
typedef int (*PcodePrimSubactorFn)(void *user, int actorIndex, int subactorIndex,
                                   float dx, float dy, float dz);
void PcodePrims_SetSubactorProvider(PcodePrimSubactorFn fn, void *user);

/* ------------------------------------------------------------------ */
/* Sound seam (playSound / forceSound / stopSound prims)               */
/* ------------------------------------------------------------------ */

/*
 * The three SOUND prims the shipped scripts actually call (tools/pcode/prims_called.py
 * over SCRIPTS.RPC + DEFAULT.RPC: playSound 129 calls, forceSound 22, stopSound 20;
 * playSoundPlayer / playSoundsOnSeq / soundIdForName are declared but never called)
 * route a positional sound effect to the audio mixer. In retail none of them calls
 * the mixer directly: each resolves the entity index (float truncated to int, else
 * int) and hands off to a net-message router — playSound and forceSound share one
 * router (net message 0x28, decomp FUN_00478fd0 @ 0x478fd0) and stopSound uses a
 * second (net message 0x29, FUN_004791d0 @ 0x4791d0) — which broadcasts the sound
 * event to every client that can hear it (audio-subsystem.md §8: pcode -> playSound
 * -> net message -> CL_StartSound -> SND_Play). The prim therefore owns only arg
 * resolution; the audible effect (and the entity's position, read from the pool) is
 * the audio lane's job, so it runs through this host callback — the same injection
 * pattern as the destroy / actor-grid / subactor / spawn providers.
 *
 * `entityIndex` is the resolved pool slot the sound is emitted AT (retail reads the
 * emitter's origin from entity + 0x68, the same origin spawn reads — the sound is
 * entity-routed, so the provider reads the position from the pool, exactly as the
 * spawn provider reads the spawner origin). `soundIndex` is the resolved integer
 * sound id the script named (retail passes it straight to the router; the provider
 * maps it to a loaded sound via Audio_LoadSound and calls Audio_Play / Audio_Stop).
 * `mode` names which script-visible prim fired, so the provider can reproduce each
 * one's distinct retail effect:
 *   - PCODE_PRIM_SOUND_PLAY  — playSound:  retail router receives +soundIndex.
 *   - PCODE_PRIM_SOUND_FORCE — forceSound: the SAME router, but retail passes
 *                               -soundIndex (decomp FUN_00451ef0 negates arg1).
 *                               The sign is now pinned: SND_Play stops the
 *                               matching channels and then falls through to
 *                               start the positive id, i.e. stop-then-restart
 *                               (decomp 107972-108032). The provider reproduces
 *                               retail's negation, not the prim.
 *   - PCODE_PRIM_SOUND_STOP  — stopSound:  the second router (net message 0x29),
 *                               which takes its arguments REVERSED relative to
 *                               the 0x28 router: retail calls
 *                               FUN_004791d0(soundIndex, entityIndex), so the
 *                               provider must swap this seam's
 *                               (entityIndex, soundIndex) order when reproducing
 *                               that router (decomp 74690-74705).
 * The provider owns the bounds check (retail passes the index straight to
 * EntityFromIndex). Passing fn = NULL clears the provider, after which all three
 * prims are void no-ops that still return void success (retail's always-returns
 * shape), so they are safe to register before the audio lane is wired.
 */
enum {
    PCODE_PRIM_SOUND_PLAY  = 0,   /* playSound  (net msg 0x28, +soundIndex) */
    PCODE_PRIM_SOUND_FORCE = 1,   /* forceSound (net msg 0x28, -soundIndex) */
    PCODE_PRIM_SOUND_STOP  = 2    /* stopSound  (net msg 0x29)              */
};
typedef int (*PcodePrimSoundFn)(void *user, int entityIndex, int soundIndex,
                                int mode);
void PcodePrims_SetSoundProvider(PcodePrimSoundFn fn, void *user);

/* ------------------------------------------------------------------ */
/* Unregistered-prim observer (measurement instrumentation)            */
/* ------------------------------------------------------------------ */

/*
 * Measurement seam, the prims-lane analogue of vm.h's PcodeVm_FaultProbe. The VM
 * faults PCVM_PRIM_UNREGISTERED (vm.c vm_call_prim) when a prim name has no
 * registered host fn, but records no name; this lane may not edit vm.c. So the
 * registry itself observes the miss: PcodePrims_FindByName invokes this hook with
 * the name it failed to resolve, exactly once per failed lookup. A measurement
 * harness installs it around a spawn pass to build a name->count frequency table
 * of the prims the shipped scripts actually reach but this port has not
 * registered. The hook observes only — it cannot change the lookup result, and the
 * miss still faults the VM exactly as before. NULL (the only state a shipped
 * build ever has) costs nothing. A NULL `name` is never reported.
 */
void PcodePrims_SetUnregisteredObserver(void (*obs)(const char *name));
void PcodePrims_ReportUnregistered(const char *name);

#ifdef __cplusplus
}
#endif

#endif /* TNP_PCODE_PRIMS_H */
