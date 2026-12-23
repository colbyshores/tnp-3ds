# Analysis — pcode service entry, the CALL target base, and the COMPANY stack-underflow

Lane: pin the real `SCRIPTS.RPC` service-entry convention and fix the real COMPANY spawn
stack-underflows in the C11 pcode VM (`src/engine/pcode/vm.c`). The lane touched
`src/engine/pcode/vm.c`, `src/engine/pcode/vm.h` (no API change needed), and
`src/engine/pcode/tests/vm_selftest.c`.

Evidence base: read-only Ghidra snapshot `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`
(`PC_CallScriptFunction` @ decomp line 82156, `PC_Interpret` @ `0x455a40`), the shipped
`unpacked/TNP/SCRIPTS.RPC` bytes, the port's `src/engine/pcode/{vm.c,vm.h,object.c,object.h}`,
and the real-map harnesses `src/engine/world/tests/world_realtest.c` and the per-actor fault
reporter `/tmp/kilo/entry_report.c`. Disassembly used the 139-opcode table from
`tools/pcode/pcode_extract.py` via `/tmp/kilo/rpc_dis.py`.

> **Knowledge-base check (mandatory).** Queried through the live MCP servers, not the disk
> fallback. Obsidian MCP `search_notes`: "pcode CALL target object-relative code address
> stack-underflow entry frame locals reserve" and "PC_CallScriptFunction PC_Interpret codeAddr
> + 1 service entry exec SP" (scoped to `10-projects/take-no-prisoners`) returned **no note
> covering the service-entry convention or the CALL-target base** — nearest hits are
> `findings/naming-verification-lessons.md`, `findings/phase2-complete.md`,
> `findings/phase3-slice1.md`, none of which is about this. Nothing under
> `30-architecture/patterns/` applies. Cognee MCP: endpoint live over JSON-RPC (`initialize`
> 200, `tools/list` → `remember, recall, forget, search_tools, call_tool`), but `recall`
> returned only SSE keepalive pings and no answer within 45 s, so the graph search is
> **degraded, not checked** — this note has had no usable Cognee pass. Nothing found to
> re-derive; all findings below are from the binary and the shipped bytes.

Grades: **PINNED** = code-evidenced (function@addr + decompiled line, or shipped byte).
**DOC** = shipped documentation. **OPEN** = not established. **PORT** = a deliberate port
decision, not a retail fact.

---

## 0. Headline

> **The COMPANY stack-underflow was NOT the entry frame.** The entry PC mapping
> (`codeAddr + 1`) and the entry locals/self setup were already correct. The underflow came
> from the **CALL/CALLD target base**: CALL operands are object-**base**-relative code
> addresses, but the VM runs the object's *code region* (`object->code = blob + 0x14`) and was
> indexing the raw object-relative target straight into that buffer — reading each callee's
> 2-byte entry header **0x14 bytes too far into the blob**. The garbage `[reserve][argc]` gave
> `argc > sp`, which the frame-entry check reports as `PCVM_STACK_UNDERFLOW`.
>
> Fixing the target base took COMPANY stack-underflow from **166/258 to 0/258**. The 169 faults
> that disappeared (166 underflow + 3 locals-window-overflow) now run to completion of their
> prologue and fault later on **unregistered prims** (53 → 221) and one more type-error
> (34 → 35). The totals reconcile exactly: `166 + 3 = 168 + 1 = 169`.

---

## 1. Service entry — `PC_CallScriptFunction` (PINNED)

`PC_CallScriptFunction` (decomp `tnp_decompiled.c:82156`) does, in order:

1. reads the **1-byte header at `codeAddr`** and stores it as the entry frame's locals-reserve
   count (the engine's entry exec SP);
2. sets the value-stack SP to **0** (each top-level service call starts with an empty value
   stack);
3. sets the global self `DAT_006d4a64` (= `I_SELF`) to the entity;
4. calls `PC_Interpret(codeAddr + 1 + objectBase, 0)` — i.e. **enter at `codeAddr + 1`**, the
   byte after the 1-byte header, with frame base 0.

Consequences pinned for the port:

- **The 1-byte service header is the locals reserve**, not an opcode and not a self-push slot.
  The entry frame's locals window is that byte.
- **Self is global, not pre-pushed.** `I_SELF` reads `DAT_006d4a64`; nothing is pushed onto the
  value stack at entry. The port already models this via `PcodeVm_SetSelfEntity` / `I_SELF`.
- **Entry value-stack SP = 0.** `PcodeVm_Execute` resets `vm->sp = 0` (already present).
- **Entry at `codeAddr + 1`.** `world.c:world_resolve_entry` reproduces this exactly:
  `entryPc = (Object_CodeAt(codeAddr) - object->code) + 1`, `code = object->code`,
  `len = object->codeSize`.

Observed service headers on `SCRIPTS.RPC` (disassembled with the 139-opcode table):

| service            | codeAddr  | header byte | note                                  |
|--------------------|-----------|-------------|---------------------------------------|
| `def_sprite`       | `0x13b5e` | `00`        | body is push/deposit pairs            |
| `CompanyScript`    | `0x37f8d` | `02`        | pushes a code ptr, `I_DPSC 24`, uses local 0 |
| `Button`           | `0x127c4` | `04`        | uses local 3                          |

---

## 2. CALL / CALLD header — the +1 vs +2 discrepancy (PINNED)

A routine's entry header is **2 bytes**, not 1:

- `entry[0]` = locals dwords to reserve,
- `entry[1]` = args to move off the value stack into `locals[0..argc)`,
- body = `target + 2`.

This is `PC_Interpret` `LAB_00458597`, and it is **distinct from the 1-byte service header**.
Confirmed on a real routine target `0x12783`: bytes `01 00` (`reserve=1, argc=0`) then the body.
So the discrepancy is real and intentional: **service entry skips 1 byte (locals reserve);
CALL skips 2 bytes (`[reserve][argc]`)**. The port keeps CALL at +2 (`vm_enter_frame`) and the
service entry at +1 (`world.c`); both are now documented at their call sites.

---

## 3. The bug — CALL target base vs code-buffer base (PINNED)

`Object_CodeAt(o, addr)` maps an object-relative address to `blob + addr`, and code addresses
(including CALL/CALLD operands) are **object-base-relative** — the same `+ objectBase` the
retail `PC_Interpret` call adds. But the VM is handed `code = object->code = blob + 0x14`
(`OBJECT_HEADER_SIZE`), so the buffer index of object-relative address `A` is `A - 0x14`, not
`A`. `vm_enter_frame` used `A` directly:

```
reserve = code[target];      /* was code[object-relative addr] — reads blob[addr + 0x14] */
argc    = code[target + 1];
```

`def_sprite` trace (the smoking gun): its entry runs a balanced push/deposit prologue with
`sp = 0`, then `I_CALLD` to target `0x15b96`. The VM read `reserve=117, argc=26` at
`blob[0x15b96 + 0x14] = blob[0x15baa]`; the **real** header at `blob[0x15b96]` is `00 00`.
`argc=26 > sp=0` → `PCVM_STACK_UNDERFLOW`. Every service whose prologue calls a routine hit
this, which is why 166/258 COMPANY actors underflowed.

The selftest never caught it because its call tests pass a **raw `Asm` buffer** with call
targets assembled as **buffer indices** (codeBase 0), so `target == index` and the off-by-0x14
never appeared.

---

## 4. The fix (PORT)

Two changes in `src/engine/pcode/vm.c`, both in the VM (no caller/`world.c` change):

1. **CALL-target translation.** `PcodeVm_Execute` computes the code buffer's object-relative
   base once:
   ```c
   size_t codeBase = 0;
   if (vm->object != NULL && code >= vm->object->blob &&
       code < vm->object->blob + vm->object->blobSize) {
       codeBase = (size_t)(code - vm->object->blob);   /* 0x14 for a bound object */
   }
   ```
   and threads it into `vm_enter_frame`, which now reads the header at
   `hidx = target - codeBase` (with `target < codeBase` → `PCVM_CALL_TARGET_OOB`). For a bound
   object `codeBase = 0x14`; for a raw buffer (selftest) it stays 0, so the existing call tests
   are unchanged. This is the actual underflow fix.

2. **Entry locals window from the header byte.** `PcodeVm_Execute` now sets
   `vm->localCount = (codeBase != 0 && entryPc >= 1) ? code[entryPc - 1] : 0;` — the service's
   1-byte locals reserve, which `world.c` leaves immediately before the body at
   `code[entryPc - 1]`. A raw buffer (codeBase 0) has no header and keeps the default window.
   This matches §1 and sizes the entry window to the declared reserve instead of the default 4.

The `+1` (service) / `+2` (CALL) header widths are kept distinct and now carry explicit comments
at `vm_enter_frame` and the entry block.

Regression test: `test_call_object_relative_target` in `vm_selftest.c` builds a synthetic
`RCC-OBJ` whose code region holds a service that `I_CALLD`s a routine at an **object-relative**
address, runs it with `code = o->code` (codeBase 0x14) exactly as `world.c` does, and asserts the
result (42). With the fix it passes; reintroducing the raw-index bug makes it fail with
`call-target-out-of-range`. `vm_selftest` is 1076 checks / 0 failures, clean under ASan/UBSan.

---

## 5. Before / after — COMPANY spawn fault breakdown

`/tmp/kilo/entry_report.c` runs `World_RunActorType` per actor over the real `MAPS\COMPANY.VBM`
and tallies the VM's own fault code.

| fault code            | before | after |
|-----------------------|:------:|:-----:|
| stack-underflow       |  166   | **0** |
| locals-window-overflow|   3    |   0   |
| prim-unregistered     |  53    |  221  |
| type-error            |  34    |  35   |
| process-suspend       |   2    |   2   |
| clean-stop            |   0    |   0   |
| **total actors**      | **258**| **258**|

The official `world_realtest` is unchanged at the batch level (258 actors, 36 entities with
`entity+0x60` set after services, no crash) — the underflow fix changes *which* fault code each
actor hits, not the batch totals. The dominant remaining blocker is **prim-unregistered (221)**:
the port has not registered most host natives yet, so services now run past their prologue and
fault at the first unregistered prim. That is a separate (prims-registration) lane, not the
entry/CALL lane.

*Since then:* all 136 primitives that `SCRIPTS.RPC` calls exist, and the shipped levels run without a
script fault (`docs/CONFORMANCE.md`, Scripts and VM). `world_realtest` still shows faults, because it does
not install what the engine provides.

---

## 6. OPEN / not established

- **type-error = 35** after the fix: not individually traced. Plausibly services reaching a
  prim/opcode whose port type handling differs, or a consequence of the entry-window change
  (34 → 35 is one actor). Not chased here — out of the entry/CALL lane.
- **prim-unregistered = 221**: expected given the port's prim registry coverage; not an entry
  bug.
