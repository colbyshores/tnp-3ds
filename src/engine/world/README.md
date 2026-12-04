# `src/engine/world/` — the runtime tick driver

Phase 3, C11. Lane: `world.c`, `world.h`, `tests/`. Nothing outside this
directory is edited.

This is the layer that turns the finished pcode VM, the `.RPC` object loader and
the entity pool into a running game: once per frame it walks the 512-slot pool,
binds each live entity's 444 bytes as the VM's `self`, runs that entity's pinned
script entry, and keeps sweeping when an individual script faults.

```
world.c        World_Init / World_Tick / binding + knobs
world.h        the API, the evidence, the port decisions (PD-W1..PD-W5)
tests/         Makefile.world + world_selftest.c (synthetic, asset-less)
```

## Build and test

```sh
make -C src/engine/world/tests -f Makefile.world check   # 106 checks, 0 failures
make -C src/engine/world/tests -f Makefile.world asan    # same under ASan+UBSan
make -C src/engine                                   # the engine links world.o
```

`world_selftest` needs no pack, no assets and no SDL: entities come from
`Entity_Spawn`, every script is hand-assembled bytecode from the frozen
`rccobj.h` opcode names, and the one `.RPC` object is built in memory and parsed
by the real `Object_Load`.

## The actor → script binding

### PINNED — spawn time: `actortype` KV → a Service in the loaded object

`SV_SpawnWorldActors` (`FUN_00497620`) creates the entity, runs the spawn-key
dispatch table, then calls the actortype value as a script service
(`tnp_decompiled.c:130561` sprite path, `:130598`/`:130625` polyobj path):

```c
PC_CallScriptFunction(entityIndex, <actortype KV value>);
```

`PC_CallScriptFunction` (`FUN_00459280`, decomp:82156-82183) is the whole
binding:

```c
scan DAT_0052e5e8 [0, DAT_0052e5fc) with __strcmpi   // "PC_Services" (loader, decomp:78280)
DAT_006d4a68[0x100] = *(byte *)(codeAddr + objbase); // exec SP = the routine's locals reserve
DAT_006d4924[0x100] = 0;                             // empty value stack
DAT_006d4a64        = entityIndex;                   // SELF ENTITY INDEX
PC_Interpret(codeAddr + 1 + objbase, 0);             // frame base 0
```

`DAT_006d4a64` is the self-entity index the interpreter's self-scope member
opcodes dereference — `DAT_005245d0 + (DAT_006d4a64*0x6f + member)*4`
(decomp:80124, 80382) — and the prims' `self` (`EntityFromIndex(DAT_006d4a64)`,
decomp:71595, 76868, 76980). So the concrete pair is

* **`entryPc` = `service.codeAddr + 1`** (object-base-relative; the `+1` skips the
  1-byte locals reserve, which becomes the entry frame's exec SP), and
* **`selfIndex` = the entity slot index**, passed through the global
  `DAT_006d4a64`, never as a parameter.

Confirmed against the shipped data (`unpacked/TNP/SCRIPTS.RPC`, v2.17, 345
services): `def_sprite` = service @ `0x13b5e`, `def_polyobj` @ `0x11e04`,
`GenericPolyobj` @ `0x11d7d`, `PlayerThink` @ `0x75be`, `player_spawn` @
`0xb152`, `common_pre` @ `0x465ba`. `b_gurney_pillow` is **not** a service —
`actortype` selects the service, `type` is a string the service reads from
inside (`analysis/actor-defs.md` §1.2, §4.2).

`World_BindActorType` implements exactly this rule (case-insensitive first match
via `Object_FindService`, entry at `codeAddr + 1`, whole object code region as
the window so intra-object branches land where retail puts them), and
`World_RunActorType` is the spawn-time call itself: bind + run once.

### OPEN — per frame: the entry is the message pump, not the service

The engine does **not** re-run the actor's service each frame. Its per-frame
driver is `Actor_TickEntities` (`FUN_00402b80`, 1 caller = `VP_Frame`,
decomp:1375-1426):

```c
for slot in 0..511:
  if (entity+0x11c & 0x80000000)              // in use
    if (0 < *(int *)(entity + 0x60))          // pending message count
      if (PC_RunEntityMessages(entityPtr, slot) == 0) skip the rest;
    ... animation / collider recompute ...
```

and `PC_RunEntityMessages` (`FUN_00459510`, decomp:82291-82430) enters the VM
from one of two places, neither of them the service routine:

* no suspended coroutine (`entity+0x1b0 == 0`) → `PC_Interpret(&DAT_005154f8, 0)`,
  an engine-resident dispatch stub that reads the message id and its four args
  from the pcode argument globals (`DAT_006d494c/9cc/98c/a4c/a0c`, plus
  `DAT_005154f9 = entity+0x60`);
* suspended coroutine → restore 0x101 dwords of exec stack and 0x101 of value
  stack from the `PCsav` block at `entity+0x1b0`, then
  `PC_Interpret(savedPc + objbase, savedFrameBase)`.

So `selfIndex` is pinned (always the slot index) but the per-tick `entryPc` is
not: it is either the message-dispatch stub or a per-entity saved resume point,
and the message-queue layout is unrecovered (open question 6 of
`analysis/actor-entity.md`). **What would pin it**, in order of value:

1. The message-queue record layout — 0x18-byte records in the `DAT_0052b5d8`
   pool (link at `+0x14`, `-1` = end), per-entity head at `entity+0x120` with
   bit 15 selecting a different list, per-entity cursor as the int16 pair at
   `+0x1ac/+0x1ae` (decomp:82322-82345).
2. A disassembly of the dispatch stub at `DAT_005154f8` (a handful of bytes of
   engine-resident pcode) — that gives the real per-message `entryPc`.
3. The `PCsav` resume record at `entity+0x1b0` (`{savedPc, frameBase, 0x101+0x101
   dwords}`, decomp:82375-82390) together with `I_SUS`/`I_DLY` in `vm.c`, which
   currently stop with `PCVM_SUSPEND`.

Until then the driver runs a **caller-set per-entity `entryPc`**
(`World_SetScript`), which is what the tests exercise. Running a service every
frame is a port convention, not a retail behaviour, and is labelled as such.

## Driver shape

`World_Tick(world, dt)` per slot in pool order: liveness test (the same
`+0x11c` bit 31 test `Actor_TickEntities` uses) → skip and count when unbound →
optional think gate → reset the VM's transient state and bind the slot's 444
bytes → `PcodeVm_Execute` → record the fault and continue → re-read the in-use
bit and count a self-destroy.

**One VM per tick, reused (PD-W1).** The retail engine has exactly one
interpreter with process-global state: one value stack (`DAT_006d4924`), one exec
stack (`DAT_006d4a68`), one Globals namespace and one Nats table per loaded
object (`DAT_0052e5f0`). Script globals and naturals are *module* state — they
persist across entities and frames, and `natural` is documented as engine-provided
module data (`rcc.txt:65-69`). A VM per entity would give every entity a private
copy of shared script state, i.e. a different program. So between entities the
driver clears exactly the transient state (`sp`, `fault`, `frameDepth`,
`localsBase`, `localCount`, the `locals[]` window) and **preserves `globals[]`
and `nats[]`**. The test suite asserts both halves: an entity that would steal
the previous entity's stack value faults with a stack underflow, and a global
written by entity A is visible to entity B in the same tick.

**Fault isolation.** `PcodeVm_Execute` returns a code instead of trapping, so a
fault is recorded (`stats.faults`, `slotFaults[slot]`, `lastFault`,
`lastFaultSlot`), the step-cap subset counted separately, and the sweep continues.
A script that removes its own entity is detected by re-reading the in-use bit
after the run, the same re-test retail does at decomp:82397.

**Step bound (PD-W2).** `PcodeVm_Execute` has no step-cap parameter; `vm.c` caps
one run at `PCVM_MAX_STEPS` (1 000 000) and returns `PCVM_STEP_LIMIT`, which the
driver counts as a fault (identified through `PcodeVm_FaultText`, so the numeric
code is not duplicated here). The bound the driver *can* add is a per-tick entity
budget, `World_SetEntityBudget`.

## Integration hooks needed (outside this lane)

1. **`make boundary` allowlist.** `world.o` is the first engine object that
   *references* another lane's entry points, so `make -C src/engine boundary`
   now reports 8 undefined symbols — `Entity_At`, `Entity_GetFloat`,
   `Entity_IsLive`, `Entity_VMSelf`, `PcodeVm_BindObject`, `PcodeVm_Execute`,
   `PcodeVm_FaultText`, `PcodeVm_SetSelfEntity`. None is a platform symbol; the
   regex just predates cross-lane calls. Adding `Entity_` and `PcodeVm_` to the
   allowlist in `src/engine/Makefile` clears it. (Verified: the tree is clean
   with `world/world.o` excluded.)
2. **Frame-loop call.** Nothing calls `World_Tick` yet. The hook belongs in
   `phase_server_update()` in `engine_frame.c` (the `SV_Update` marker phase,
   which is where `SV_RunServerThink`/`Actor_TickEntities` sit in the original),
   as `World_Tick(&g_world, (float)Engine_FrameTime());` — i.e. after
   `Engine_UpdateSubsystems()` and before the render phases. It needs a `World`
   instance and an `EntityPool` that the entity/map lanes own; this lane does not
   create them (PD-W5, and `EntityPool` is ~222 KB).
3. **Entry-frame locals (PD-W3).** Retail takes a service's declared locals from
   the byte at `codeAddr` and uses it as the entry exec SP. `PcodeVm_Execute`
   hardcodes the entry frame to `localCount = 0` (= `PC_LOCALS_PER_FRAME` = 4)
   and overwrites anything the driver sets, so a real `SCRIPTS.RPC` service that
   declares more than 4 entry locals faults in the port. `vm.c` should take the
   entry locals count (a parameter, or read `code[entryPc - 1]`).
4. **`World_` prefix collision.** `src/engine/render/world/world.c` already
   exports `World_CollectFaces`, `World_FaceDistance`, `World_LastStats`,
   `World_OpaqueFaces`, `World_TranslucentFaces`. No name collides with this
   lane today, but two unrelated `World` types share one prefix in one link. The
   renderer's is a face-collection world; this one is the entity/script world.
   Worth adjudicating before more `World_*` names land.
