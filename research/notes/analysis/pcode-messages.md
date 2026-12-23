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
3. **The handler is `entity+0x60`** (resolved; it was open when this note was first
   written). With no suspended coroutine the pump enters the interpreter at the stub
   `DAT_005154f8`, which holds `I_CALLD <dword at +1>; I_END`. The pump writes
   `entity+0x60` into that dword first. So `+0x60` is the code address of the actor's
   routine, every message goes to that one routine, and the routine itself tests the
   message id. There is no table from message id to handler. See §4.
4. **The port does the same** since 2026-12-22 (commit `3e7e29a`):
   `src/engine/world/world_msg.{c,h}`. See §5.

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

## 4. The dispatch stub `DAT_005154f8` (resolved)

This was the open question of the first version. Read from the image
(`research/bin/tnp_z_extract/tnp.exe`, file offset = VA - 0x4eb000 + 0xe9e00):

```
0x5154f8  7b 00 00 00 00   I_CALLD <operand>       operand at 0x5154f9
0x5154fd  7e               I_END
0x515500  20 00 00 00  ..  the static message: type 0x20, all four arguments 0
```

`0x7b` and `0x7e` are `I_CALLD` and `I_END` in the opcode table
(`src/engine/pcode/opcodes.c`). Before each run the pump stores `entity+0x60` in the
operand (decomp:82361) and starts the interpreter there (decomp:82372). `entity+0x60`
is therefore the code address of the actor's routine. Scripts store it themselves, for
example `Camera`: `I_PUSHC &CameraThink; I_DPSC 18` (member 0x18 = offset 0x60).

The message id and its four arguments reach the script as console variables:
`DAT_006d494c/9cc/98c/a4c/a0c` are the value fields of `AMsg` and `AMsgParm1` to `4`,
registered at decomp:71834-71838, and `SCRIPTS.RPC` declares naturals with these names.

When `entity+0x120 & 0x8000` is set the static message at `0x515500` is handled first,
before the actor's own queue.

---

## 5. What the port does now

`src/engine/world/world_msg.{c,h}` ports the queue, the pump with its think timing, the
coroutines and the naturals; tests in `tests/world_msg_selftest.c`, audit in
`verification/message-pump.md`. The first version of this section said that the port had no
queue; that was true until 2026-12-22.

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
| Stub body `I_CALLD <entity+0x60>; I_END` | **PINNED** | bytes at 0x5154f8 (§4) |
| `entity+0x60` = code address of the actor's routine | **PINNED** | operand of that `I_CALLD`; values below 0x14 are not routines (82415) |
