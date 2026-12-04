# Subsystem — the pcode MESSAGE PUMP (`PC_RunEntityMessages`)

Phase 3, C11. Lane: this note (findings) + `src/engine/world/` + the one
`engine_frame.c` hookup + tests. What the entity tick runs **per frame**, the
message-queue layout, and the handler-entry resolution.

Evidence base: read-only decomp export `~/tools/ws/tnp_analysis/decomp/`
(`tnp_decompiled.c`, `functions.csv`, `calls.txt`, `fixups.txt`,
`memory_blocks.txt`). Cross-refs: `analysis/actor-entity.md` §3/§7 (open
question 6 — the queue record layout, now resolved here), `analysis/entity-members.md`
(the `4*m` member rule and the self index `DAT_006d4a64`), `analysis/actor-defs.md`
§4 (spawn flow), `analysis/scripting.md`, `analysis/animation.md` (the
`.SEQ` frame events that *produce* messages).

> **Knowledge-base check (mandatory).** Obsidian `search_notes` for
> "PC_RunEntityMessages entity message pump queue" returned only unrelated
> projects (Forsaken networking, Wave Race 64 RSP/audio pumps); nothing under
> `10-projects/`, `30-architecture/patterns/` or `50-tooling/` covers the
> Vampire entity message pump. All findings here are derived from the binary.
> (Cognee not queried; the Obsidian result is an authoritative empty for this
> slug.)

Grades: **PINNED** = code-evidenced (function@addr + decompiled line). **OPEN** =
not established. A guessed offset is never presented as fact.

---

## 0. Headline

1. **The per-frame driver is `Actor_TickEntities` (`FUN_00402b80`), called from
   `VP_Frame` in the `SV_Update` region** (decomp:116276, immediately after
   `SV_RunServerThink`). For each in-use entity whose `entity+0x60 > 0` it calls
   `PC_RunEntityMessages(entityPtr, slotIndex)`; if that returns 0 the rest of
   that entity's per-frame work (animation / collider recompute) is skipped
   (decomp:1393-1397).
2. **The message-queue layout is now PINNED** (it was open question 6 of
   `actor-entity.md`). Records are 24 bytes (`0x18`) in a global pool at
   `DAT_0052b5d8`; the record is `{int32 type; int32 f1; int32 f2; int32 f3;
   int32 f4; int32 next}` and the per-entity list is a head/tail index pair into
   that pool. See §2.
3. **The handler-entry resolution is OPEN.** With no suspended coroutine the pump
   enters the interpreter at the engine-resident pcode stub `DAT_005154f8`
   (`PC_Interpret(&DAT_005154f8, 0)`, decomp:82372). That stub reads the message
   id and its four args from the pcode argument globals and resolves the handler
   to run. **Its bytes live in the executable's `.data` section, not in the
   read-only decomp export**, so the message-id → handler-entryPc mapping cannot
   be recovered from the available evidence. See §4.
4. **Consequence for the port:** the *queue* is pinned but the *dispatch* is not,
   so the per-frame entry is still not derivable from data. The port runs a
   caller-set per-entity entry (the pinned spawn-time `actortype` service) and
   documents the pump as the open item — it does **not** fabricate a dispatch.

---

## 1. The per-frame call site (PINNED)

`VP_Frame` (`FUN_00480a10`) → `Actor_TickEntities` (`FUN_00402b80`, 1 caller,
`calls.txt:5013`). The relevant body (decomp:1390-1426):

```c
uVar7 = 0; iVar6 = DAT_005245d0;            /* entity array base, slot 0 */
do {
  if ((*(uint *)(iVar6 + 0x11c) & 0x80000000) != 0) {   /* in use */
    if (0 < *(int *)(iVar6 + 0x60)) {                   /* has a script / pending msgs */
      uVar5 = PC_RunEntityMessages(iVar6, uVar7);       /* the pump */
      if ((char)uVar5 == '\0') goto LAB_00402cde;       /* pump said "skip the rest" */
    }
    if ((*(uint *)(iVar6 + 0x11c) & 0x8000) == 0) {     /* not a polyobj */
      if (*(int *)(iVar6 + 0x130) < 5) SEQ_AdvanceAnimation(iVar6);
      else { /* collider radius recompute */ }
    }
  }
LAB_00402cde:
  uVar7++; iVar6 += 0x1bc;                              /* next entity (stride 444) */
} while (uVar7 < 0x200);                                /* 512 slots */
```

So the per-frame contract is: **in-use AND `entity+0x60 > 0` ⇒ run the pump.**
`entity+0x60` is the per-entity gate (see §3). The animation driver
`SEQ_AdvanceAnimation` runs *after* the pump for the same entity, which is why
`.SEQ` frame events (queued by `SEQ_AdvanceAnimation`/`SEQ_PlaySounds` via
`PC_QueueEntityMessage`) are delivered on the *next* frame's pump.

---

## 2. The message queue (PINNED)

### 2.1 The record (stride `0x18` = 6 dwords)

Confirmed three independent ways — the producer `PC_QueueEntityMessage`
(`FUN_00459ba0`, decomp:82758-82763), the consumer `PC_RunEntityMessages`
(decomp:82364-82368), and the save/load `PC_GetPCsav` (`FUN_00454d00`, which
`fread`s the pool as `0x18 × 0x200`, decomp:78543):

| Off | Field | Producer write | Consumer read (→ pcode global) |
|---|---|---|---|
| `+0x00` | **type** (message id, "Amsg") | `param_2` (decomp:82758) | `_DAT_006d494c` (decomp:82364) |
| `+0x04` | **f1** | `param_3` (82759) | `_DAT_006d49cc` (82365) |
| `+0x08` | **f2** | `param_4` (82760) | `_DAT_006d498c` (82366) |
| `+0x0c` | **f3** | `param_5` (82761) | `_DAT_006d4a4c` (82367) |
| `+0x10` | **f4** | `param_6` (82762) | `DAT_006d4a0c` (82368) |
| `+0x14` | **next** (pool index, `-1` = end) | `0xffffffff` (82763) | link walk (82331, 82410) |

`DAT_0052b5ec == DAT_0052b5d8 + 0x14`, i.e. the `next` field of record 0; the
walk indexes it as `&DAT_0052b5ec + i*0x18` (decomp:82331, 82425, 82770).

### 2.2 The pool

- Base `DAT_0052b5d8`, stride `0x18`, **slot 0 is the empty sentinel** (its `type`
  is `0`, and the drain loop treats `*(int*)record == 0` as "no message",
  decomp:82349). Live message slots are `1..0x1FF` (512, `PC_GetPCsav` reads
  `0x200` records).
- `PC_QueueEntityMessage` appends at the per-entity tail and refuses when the
  entity is not in use, when `entity+0x60 == 0`, or when ≥ `0x200` are already
  pending (decomp:82747-82757). It does **not** touch `entity+0x60`.

### 2.3 The per-entity list head / cursor

| Entity off | Field | Evidence |
|---|---|---|
| `+0x120` | list-handle / flags dword. **bit 0** = has a `PCsav` block (kept after resume, decomp:82392); **bit 1** = auto-think (queue msg `0x2e` each frame, decomp:82318-82319); **bit 15** (`0x8000`) = use the static list at `DAT_00515500` instead of the per-entity cursor (decomp:82318, 82323, 82344) | `actor-entity.md` §3 (bit 0), this note (bits 1, 15) |
| `+0x1ac` | int16 **head** index into the pool (pop cursor) | decomp:82324, 82398, 82707 |
| `+0x1ae` | int16 **tail** index into the pool (append point) | decomp:82333, 82765-82771 |
| `+0x60` | per-entity pump gate (see §3) | decomp:82361, 82415, 82747 |
| `+0x64` | float **next-think** time (the think gate, §3) | decomp:82350-82359 |
| `+0x1b0` | `PCsav` coroutine pointer (`0` = none) | decomp:82369, 82375 |

`PC_EntityMsgQueueHead` (`FUN_00459b30`, decomp:82701-82721) is the standalone
pop-from-head used by `Actor_Destroy`'s drain loop — same `+0x1ac` cursor, same
`next` walk — which is how `actor-entity.md` first saw the list without the
record layout.

### 2.4 The `PCsav` coroutine record (PINNED, `0x810` bytes)

Allocated `MM_TagMalloc(0x810, "PCsav")` (decomp:78556), read back on resume
(decomp:82375-82390):

| Off | Field |
|---|---|
| `+0x00` | saved PC (object-base-relative) |
| `+0x04` | saved frame base |
| `+0x08` | `0x101` dwords — exec/locals stack (`DAT_006d4a68`) |
| `+0x40c` | `0x101` dwords — value stack (`DAT_006d4924`) |

Resume: `PC_Interpret(PCsav[0] + objbase, PCsav[1])` after copying both stacks
back (decomp:82378-82390). If after the resume `entity+0x120 & 1 == 0` the block
is `MM_Free`'d and `entity+0x1b0` cleared (decomp:82392-82394). This is the
coroutine think model; the port's VM stops `I_SUS`/`I_DLY` with `PCVM_SUSPEND`
and does not yet produce a `PCsav`.

---

## 3. The pump body, step by step (PINNED)

`PC_RunEntityMessages(char *entity, uint slot)` (decomp:82291-82503):

1. `local_4 = 10000` — a hard iteration guard on the drain loop (decomp:82317,
   82362-82363).
2. If `entity+0x120 & 2`: `PC_QueueEntityMessage(entity, 0x2e, clock, -1.0f,
   -1.0f, -1.0f)` — the auto-think message, arg1 = level clock `DAT_006bc64c`
   (decomp:82318-82320).
3. `DAT_006d4a64 = slot` — set the self-entity index (the same global the member
   opcodes dereference, `entity-members.md` §0).
4. Resolve the head record from `entity+0x120` bit 15 / the `+0x1ac` cursor
   (decomp:82322-82345).
5. Drain loop, per record:
   - If `record.type == 0` (queue empty): apply the **think gate** — if
     `entity+0x64 < 0` stop; if `clock < entity+0x64` stop (decomp:82350-82359).
     This is the pump's "not due yet" rule, not a proven per-frame gate for a
     caller-set entry (see `world.h` PD-W4).
   - `_DAT_005154f9 = entity+0x60` (decomp:82361).
   - Copy the five record fields into the argument globals (§2.1).
   - If `entity+0x1b0 == 0`: exec SP = 0, value SP = 0,
     `PC_Interpret(&DAT_005154f8, 0)` — **the dispatch stub** (§4).
     Else: restore `PCsav` and resume (§2.4).
   - Re-test `entity+0x11c & 0x80000000`; if the entity died, bail (decomp:82397).
   - Advance the cursor to the next record (decomp:82398-82414).
6. On the "no delay" error path it prints
   `"No delay for Actor (%s) with:\n  Amsg %d\n  id %d\n  ip %s\n  myfunc %s\n..."`
   (decomp:82499) — the only place the message id (`Amsg`) and the entity's
   string name (`+0x1c`) are printed together, which is what ties the record's
   `type` field to the "Amsg" name.

---

## 4. The OPEN hop — the dispatch stub `DAT_005154f8`

**OPEN.** When an entity has no suspended coroutine, the pump runs the handler by
entering the interpreter at `&DAT_005154f8` (decomp:82372), with the message id
in `DAT_006d494c` and the four args in `DAT_006d49cc/98c/a4c/a0c`, plus
`DAT_005154f9 = entity+0x60`. The stub is the thing that turns a message id into
the code that actually runs.

What is established about it:

- It is **engine-resident pcode in `.data`**, not in `.text`. `memory_blocks.txt`
  puts `0x005154f8` inside `.data` (`0x004eb000..0x006ea90b`); `.text` ends at
  `0x004e39ff`. Ghidra decompiles code, so the stub's bytes are **not present in
  the read-only decomp export** — `grep` of `tnp_decompiled.c` finds only the
  three *references* (`&DAT_005154f8`, `_DAT_005154f9`, `&DAT_00515500`), never a
  body.
- The neighbouring symbols bound it tightly: `DAT_005154f4` is the loaded-object
  resource handle (written by `PC_LoadObject`'s `RES_FindGame`, decomp:78238),
  `DAT_005154f9` is the dword the pump fills with `entity+0x60` before each run,
  and `DAT_00515500` is the alternate static message list head (used when
  `entity+0x120 & 0x8000`). So the stub at `0x5154f8` is a handful of bytes —
  most plausibly one opcode at `0x5154f8` whose operand is the dword at
  `0x5154f9` — not a large routine.

**What is missing to pin it:** the raw `.data` bytes at VA `0x005154f8` (and the
opcode handler in `PC_Interpret` they invoke). With those, the message-id →
handler-entryPc map is recoverable the same way the `actortype` → service map was
(`PC_CallScriptFunction`'s `__strcmpi` scan, `world.h`). Without them, the port
knows **what** is dispatched (the five record fields) and **where** dispatch
enters (the stub), but not **which handler** a given id selects.

**Where to look next:** dump the executable's `.data` at `0x005154f8..0x00515500`
and disassemble it as RCC pcode; cross-check the opcode against `PC_Interpret`'s
dispatch table. This is a raw-image task, not a decomp-export task, and is out of
this lane's read-only evidence set.

**This does not block the port's frame wiring.** The frame loop can drive a
caller-set per-entity entry (the pinned spawn-time `actortype` service) every
frame; that is the documented port convention (`world.h`), and the pump remains
the named open item.

---

## 5. What the port does now

`src/engine/world/world.c` is the tick driver. It runs a **caller-set** per-entity
entry (`World_SetScript`) or the **pinned spawn-time** `actortype` service
(`World_BindActorType`, the `PC_CallScriptFunction` rule) once per live entity
per `World_Tick`, with fault isolation. It does **not** implement the retail
message queue or the dispatch stub, because the dispatch is unpinned (§4) —
implementing the queue without the dispatch would be a fabricated handler map.

The frame hookup (`engine_frame.c`, the `SV_Update` / entity-update phase, the
same position as `Actor_TickEntities` in `VP_Frame`) calls `World_Tick(world, dt)`
each frame against a `World` whose VM is bound to `SCRIPTS.RPC`. The World and
its `EntityPool` are created by the engine's ENT subsystem and the object is
bound by the PC subsystem (`engine_subsystems.c`); the map's world-actor entities
are spawned and bound to their `actortype` services so a `--map … --frames N`
run ticks them.

### PINNED vs OPEN summary

| Item | Grade | Basis |
|---|---|---|
| Per-frame driver = `Actor_TickEntities` in `VP_Frame`/`SV_Update` | **PINNED** | decomp:116276, 1390-1426 |
| Gate: in-use AND `entity+0x60 > 0` | **PINNED** | decomp:1393-1394 |
| Queue record layout `{type,f1,f2,f3,f4,next}`, stride `0x18` | **PINNED** | decomp:82758-82763, 82364-82368, 78543 |
| Pool base `DAT_0052b5d8`, slot 0 sentinel, `next` at `+0x14` | **PINNED** | decomp:82331, 82349, 82763 |
| Per-entity head/cursor `+0x1ac`/`+0x1ae`, flags `+0x120` | **PINNED** | decomp:82322-82345, 82707-82771 |
| Think gate `entity+0x64` vs clock when queue empty | **PINNED** | decomp:82350-82359 |
| `PCsav` resume record layout (`0x810`) | **PINNED** | decomp:82375-82390, 78556-78558 |
| Auto-think message id `0x2e` carries the clock | **PINNED** | decomp:82318-82319 |
| Dispatch stub `DAT_005154f8` is `.data` pcode | **PINNED** | memory_blocks.txt, decomp:82372 |
| **message-id → handler entryPc (the stub's body)** | **OPEN** | bytes not in decomp export (§4) |
| Exact role of `entity+0x60` (count vs script id) | **OPEN** | gate `0 < +0x60` (1394, 82747), copied to `DAT_005154f9` (82361), and tested `+0x60 < 0x14` (82415) — a small id, not a queue count (`PC_QueueEntityMessage` never increments it) |
