# Subsystem — the pcode MESSAGE-DISPATCH stub (`DAT_005154f8`)

Phase 3, raw-image recovery. Lane: this note (findings) + `tools/pcode/` (new
extractor). I did **not** edit `src/engine/*` or any other note, and did not run
`git`.

This closes the one OPEN hop of `analysis/pcode-messages.md` §4: the message-id →
handler-entry resolution that the decompile export could not show because the
stub's bytes live in the executable's `.data`, which Ghidra never decompiles.

Evidence base:
- **Raw PE** `research/bin/tnp_z_extract/tnp.exe` (canonical retail, 1,310,208 B,
  image base `0x400000`). All byte claims are read from the on-disk image via the
  PE section table, not the decompile export.
- Read-only decomp export `~/tools/ws/tnp_analysis/decomp/` (`tnp_decompiled.c`,
  `memory_blocks.txt`) for the *callers* of the stub and the interpreter.
- `research/sources/rtsource/rcc-freeze/rccobj.h` (the 139-opcode
  `RCCInstruction_t` enum + operand legend).
- Cross-refs: `analysis/pcode-messages.md` (the pump, the queue, §4 the open hop),
  `formats/rcc-pcode.md` (opcode/object format), `analysis/loader-validation.md`
  §6 (`PC_Interpret` = `FUN_00455a40`).

> **Knowledge-base check (mandatory).** Obsidian `search_notes` for
> "pcode message dispatch stub DAT_005154f8 entity handler" returned only
> unrelated projects (Wave Race 64 RSP/audio opcode pumps, generic
> "census-the-dispatcher-before-the-handler" patterns); nothing under
> `10-projects/`, `30-architecture/patterns/` or `50-tooling/` covers the Vampire
> entity message dispatch. All findings here are derived from the binary.
> (Cognee not queried; the Obsidian result is an authoritative empty for this
> slug, matching `pcode-messages.md`.)

Grades: **PINNED** = byte- or code-evidenced (file offset / VA / decomp line
cited). **OPEN** = not established. A guessed offset is never presented as fact.

---

## 0. Headline

1. **`DAT_005154f8` is a 6-byte engine-resident pcode routine, not a table.** At
   file offset `0x1142f8` the bytes are `7b 00 00 00 00 7e`, which disassemble
   (RCC pcode) to exactly:
   ```
   0x005154f8  7b 00 00 00 00   I_CALLD  <dword @ 0x5154f9>   ; direct call, 4-byte code ptr
   0x005154fd  7e               I_END                          ; terminate the process
   ```
   `0x7b` = 123 = `I_CALLD`, `0x7e` = 126 = `I_END` (rccobj.h:166,169; matches the
   interpreter's own `case 0x7b`/`case 0x7e` bodies at decomp:80922,80965).
2. **The stub is a self-patching trampoline.** The pump writes `entity+0x60` into
   the `I_CALLD` operand dword at `0x5154f9` (file `0x1142f9`) immediately before
   each `PC_Interpret(&DAT_005154f8, 0)` (decomp:82361, 82372). Statically that
   dword is `0x00000000` (a placeholder). So the dispatch is literally
   **`call <entity+0x60>; end`** — the handler entry is the per-entity value
   `entity+0x60`, not a switch.
3. **There is no central message-id → handler table to recover.** The message id
   (`Amsg`) and the four args are passed as pcode *globals*
   (`DAT_006d494c` / `9cc` / `98c` / `a4c` / `a0c`, decomp:82364-82368); the
   routine at `entity+0x60` reads them and does its own per-message switch in
   pcode (in `SCRIPTS.RPC`). The engine binary contains no id→handler map.
4. **Consequence:** the pump's dispatch **can now be implemented** — it is a
   single per-entity entry call (`PcodeVm_Execute(entity+0x60)` after loading the
   arg globals + self index), not a fabricated table. What remains is pinning the
   *writer* of `entity+0x60` (the spawn/establish step that deposits the handler
   code pointer), which is a pcode/spawn-lane item, not a `.data` byte.

---

## 1. VA → file-offset mapping (PINNED, and sanity-checked)

PE section table (parsed from the raw image; `e_lfanew=0x80`, PE32 magic `0x10b`,
`ImageBase=0x400000`, 6 sections):

| section | VA | RawPtr | RawSize | VSize |
|---|---|---|---|---|
| `.text` | `0x00401000` | `0x00000400` | `0x000e2a00` | `0x000e2862` |
| `.rdata` | `0x004e4000` | `0x000e2e00` | `0x00007000` | `0x00006e68` |
| **`.data`** | **`0x004eb000`** | **`0x000e9e00`** | `0x00035800` | `0x001ff90c` |
| `.idata` | `0x006eb000` | `0x0011f600` | `0x00001600` | `0x0000150c` |

`.data` matches `memory_blocks.txt` (`0x004eb000..0x006ea90b`). Mapping:

```
file_off = RawPtr(.data) + (VA - 0x004eb000)
         = 0xe9e00 + (0x5154f8 - 0x4eb000) = 0xe9e00 + 0x2a4f8 = 0x1142f8
```

`0x2a4f8 < RawSize 0x35800`, so the target is in the **initialised** on-disk
region (not BSS). Two independent sanity checks of the mapping:

- The `"RCC-OBJ\0"` literal that `PC_LoadObject` compares against (`DAT_005160b8`,
  `rcc-pcode.md`) maps to file `0x114eb8` and reads back `52 43 43 2d 4f 42 4a 00`
  = `"RCC-OBJ\0"`. ✔
- `DAT_005154f4` (the loaded-object resource handle, written by
  `PC_LoadObject`'s `RES_FindGame`, decomp:78238) maps to file `0x1142f4` and
  reads `ff ff ff ff` = `-1`, the unloaded sentinel. ✔

---

## 2. The stub bytes and their extent (PINNED)

Raw dump around the stub (file `0x1142e0`..):

```
0x005154e0  28 55 51 00 20 55 51 00 18 55 51 00 00 00 00 00   (pointers + zero)
0x005154f0  00 00 00 00 ff ff ff ff 7b 00 00 00 00 7e 00 00   <- stub at +0x08
0x00515500  20 00 00 00 00 00 00 00 ...                        <- DAT_00515500 (static list head)
```

| VA | bytes | meaning |
|---|---|---|
| `0x5154f4` | `ff ff ff ff` | `DAT_005154f4` = resource handle (`-1`) — **not** part of the stub |
| `0x5154f8` | `7b` | `I_CALLD` opcode — **stub entry** (`PC_Interpret` enters here) |
| `0x5154f9` | `00 00 00 00` | `I_CALLD` operand (unaligned dword) — patched to `entity+0x60` at runtime |
| `0x5154fd` | `7e` | `I_END` — terminates the process (returns from `PC_Interpret`) |
| `0x5154fe` | `00 00` | padding (unreachable after `I_END`) |
| `0x515500` | `20 00 00 00` | `DAT_00515500` = the alternate static message-list head (a 24-byte record, `type=0x20`), a **separate** variable used when `entity+0x120 & 0x8000` (decomp:82344) |

So the stub is exactly **6 bytes** (`0x5154f8..0x5154fd`). The neighbouring-symbol
bounds in `pcode-messages.md` §4 ("a handful of bytes … one opcode whose operand
is the dword at `0x5154f9`") are confirmed: it is one `I_CALLD` plus a trailing
`I_END`, and the operand is the dword the pump fills.

---

## 3. How the dispatch resolves (PINNED)

### 3.1 The pump patches the operand, then runs the stub

`PC_RunEntityMessages` (decomp:82361-82372), per queued record, when the entity
has no suspended coroutine (`entity+0x1b0 == 0`):

```c
_DAT_005154f9 = *(undefined4 *)(entity + 0x60);   // 82361  <- patch I_CALLD operand
_DAT_006d494c = (float)*(int *)record;           // 82364  message id  (Amsg)
_DAT_006d49cc = record[+0x04];                    // 82365  arg1
_DAT_006d498c = record[+0x08];                    // 82366  arg2
_DAT_006d4a4c = record[+0x0c];                    // 82367  arg3
 DAT_006d4a0c = record[+0x10];                    // 82368  arg4
DAT_006d4a68[0x100] = 0;                          // 82370  exec-stack SP = 0
DAT_006d4924[0x100] = 0;                          // 82371  value-stack SP = 0
PC_Interpret(&DAT_005154f8, 0);                   // 82372  run the stub
```

`DAT_006d4a64 = slot` (the self-entity index) was set earlier at decomp:82321.

### 3.2 `I_CALLD` operand semantics (PINNED at the interpreter)

`PC_Interpret` `case 0x7b` (decomp:80922) loads the operand into the call-target
register and jumps to the shared call epilogue `LAB_00458597` (decomp:81116):

```c
case 0x7b:                       // I_CALLD
  uVar19 = *puVar16;             //   operand = code pointer (entity+0x60)
  puVar16  = param_1 + 5;        //   advance IP past the 4-byte operand
  goto LAB_00458597;             //   shared call epilogue
```

The epilogue (decomp:81117-81204) interprets the code pointer `uVar19`:

| `uVar19` | meaning | action |
|---|---|---|
| `< 0` | **primary** (native engine fn) | look up `DAT_0052e5d8`/`DAT_0052e5ec` table by `(-1-uVar19)*0x10`, call the native fn ptr (decomp:81117-81161) |
| `0 … 0x13` | reserved / invalid | error path ("in routine %s") (decomp:81164-81171) |
| `>= object_size` | out of range | error path (decomp:81172-81179) |
| `0x14 … object_size-1` | **routine** | `entry = uVar19 + DAT_0052e5f8` (object base); push self/return-addr/frame; new IP = `entry + 2` (2-byte routine frame: `[locals-size byte][arg-count byte]`) (decomp:81180-81204) |

Two consequences that make the engine-resident stub work even though it is
*outside* the loaded object:

- Code pointers / return addresses are **object-base-relative**: `I_RET`
  (`case 0x7c`, decomp:80931) restores `IP = saved + DAT_0052e5f8`, and the call
  epilogue stores the return address as `(int)IP - DAT_0052e5f8`. The stub at
  `0x5154f8` is far below the object base, so its saved return address is a large
  negative number — but adding the base back on `I_RET` lands exactly on the
  `I_END` at `0x5154fd`. The arithmetic is self-consistent.
- A valid handler `entity+0x60` must therefore be an object-relative routine
  address in `[0x14, object_size)` (or a negative primary index). This is the
  concrete answer to the OPEN "count vs script id" question in
  `pcode-messages.md`: **`entity+0x60` is a code pointer (script id), not a
  count.**

### 3.3 The service table (context, PINNED)

The named-service path `PC_CallScriptFunction` (decomp:82156-82182) shows the
in-memory **Services table**: base `DAT_0052e5e8`, count `DAT_0052e5fc`, record
stride `0x10` = `{name ptr @+0x00, object-relative code ptr @+0x04, 2-byte field
@+0x08, …}`. It scans by `__strcmpi` and enters
`PC_Interpret(codeptr + 1 + DAT_0052e5f8, 0)`. The message pump does **not** use
this table — it enters the stub and `I_CALLD`s `entity+0x60` directly — but the
entity's `+0x60` is the same kind of object-relative code pointer a service
record holds.

---

## 4. The message-id → handler mapping (the answer)

**There is no message-id → handler table in the binary, and none can be recovered
because none exists.** The dispatch is:

```
handler = entity + 0x60          (a code pointer: object-relative routine, or negative primary)
call handler                      (I_CALLD)
end                               (I_END)
```

The message id (`Amsg`) is delivered to that handler as the global
`DAT_006d494c` (with args in `DAT_006d49cc/98c/a4c/a0c`); the handler reads them
via the natural/global extract opcodes and switches on the id **inside its own
pcode** (in `SCRIPTS.RPC`). Different entities have different `entity+0x60`
(different `actortype` scripts), so the per-message behaviour is per-script data,
not an engine table. The auto-think message `0x2e` (queued each frame when
`entity+0x120 & 2`, decomp:82318) is just one id the handler switches on.

`entity+0x60` is **member index 24** of the entity: the interpreter's member
deposit `I_DPMI` (`case 0x4b`, decomp:80344) computes
`DAT_005245d0 + entity_index*0x1bc + member_index*4`, so byte `+0x60 = 24*4`.
That is pcode-writable (`I_DPMI 24` / `I_DPSE 24`), which is how a spawn/establish
script can deposit the entity's handler code pointer into `+0x60`.

---

## 5. What the port can do now, and what remains

**Implementable now (the dispatch is no longer OPEN).** The pump's handler-entry
resolution reduces to a per-entity entry call. A faithful port of the dispatch
hop is:

```
for each queued record (walk +0x1ac / next, §2 of pcode-messages.md):
    set self index        = slot
    set arg globals       = {DAT_006d494c=type, 9cc=f1, 98c=f2, a4c=f3, a0c=f4}
    set exec SP = 0, value SP = 0
    PcodeVm_Execute(entity + 0x60)        # == the stub's I_CALLD target
    if entity died: break
```

i.e. `id → PcodeVm_Execute entry` is **not** the right shape — it is
`entity → PcodeVm_Execute(entity+0x60)`, with the id passed as a global. No
dispatch table is fabricated.

**What remains (precise):**

1. **Pin the writer of `entity+0x60`.** No C function writes a code pointer into
   the pump entity's `+0x60` (the only `+0x60` writes in the export are
   `PH_SlideMove` @ `0x460eb0` and friends, which treat `+0x60` as a **float** on
   a struct whose `+0x1c/+0x24` are also floats — inconsistent with
   `actor-entity.md`'s int string-index/spawner-index at those offsets, so that is
   a physics/move struct, not the dispatch field). The handler code pointer is
   most likely deposited by pcode into member 24 at spawn/`establish`. **This is a
   spawn/pcode-lane task**, not a `.data` byte.
2. **`entity+0x60` dual interpretation.** The pump uses `+0x60` as a code pointer
   (PINNED by use); a physics function uses `+0x60` as a float. These cannot both
   be the same live field. Flagged for the entity-layout lane; this note does not
   resolve it and does not restate `actor-entity.md`.
3. **Message-id semantics** (what each `Amsg` value means) are per-script data in
   `SCRIPTS.RPC`, recovered by disassembling the entity scripts, not from the
   engine binary.

---

## 6. The extractor (`tools/pcode/pcode_extract.py`)

Portable Python 3, stdlib only, read-only against the binary. Parses the PE
section table, maps VA→file offset, and disassembles RCC pcode with the
`rccobj.h` operand widths (cross-checked against `PC_Interpret` for the opcodes
the stub uses). Subcommands:

```
pcode_extract.py va2off 0x5154f8     # VA -> file offset + section
pcode_extract.py dump   0x5154f8 0x40
pcode_extract.py dis    0x5154f8 4   # disassemble N instructions at a VA
pcode_extract.py stub                # decode the dispatch stub + show the patch site
```

`stub` output (verified):

```
=== message-dispatch stub @ VA 0x005154f8 (file offset 0x1142f8, section .data) ===
0x005154f8  7b 00 00 00 00 7e 00 00                         |{....~..|
disassembly:
  0x005154f8  7b 00 00 00 00   I_CALLD   -> routine @ obj+0x0 (object-relative)
  0x005154fd  7e               I_END
... the pump writes entity+0x60 into the I_CALLD operand dword at 0x5154f9
    (file 0x1142f9); statically that dword is 0x00000000 (placeholder).
```

The `I_JTAB` decoder handles `JT_END/EQB/EQW/EQD/NE/LT/GT/LE/GE/RANGE` records
per the interpreter's `case 0x79` framing (decomp:80820-80916); `JT_TABLE` is
marked `<undecoded>` rather than guessed.

---

## PINNED vs OPEN summary

| Item | Grade | Basis |
|---|---|---|
| `.data` VA→file mapping (`RawPtr 0xe9e00`, base `0x4eb000`) | **PINNED** | PE section table; RCC-OBJ literal + `DAT_005154f4=-1` checks |
| Stub bytes `7b 00 00 00 00 7e` at file `0x1142f8` | **PINNED** | raw dump |
| Stub = `I_CALLD <0x5154f9>; I_END` (6 bytes) | **PINNED** | rccobj.h + interpreter `case 0x7b/0x7e` |
| Pump patches operand with `entity+0x60` | **PINNED** | decomp:82361, 82372 |
| `I_CALLD` operand = code ptr (neg=primary, `[0x14,objsize)`=routine `+objbase`) | **PINNED** | decomp:80922, 81117-81204 |
| Return/call addresses are object-base-relative (stub outside object still returns) | **PINNED** | decomp:80931, 81183 |
| Message id + 4 args passed as globals `DAT_006d494c/9cc/98c/a4c/a0c` | **PINNED** | decomp:82364-82368, 82242-82245 |
| `entity+0x60` = member index 24 (pcode-writable) | **PINNED** | `I_DPMI` addr decomp:80344 |
| No central message-id→handler table; dispatch = `call entity+0x60` | **PINNED** | stub is 6 bytes, no switch; id is a global |
| Services table layout (`DAT_0052e5e8`, stride `0x10`) | **PINNED** | decomp:82167-82180 |
| **Writer of `entity+0x60` (spawn/establish deposit)** | **OPEN** | not in C export; likely pcode (member 24) |
| `entity+0x60` code-ptr vs physics-float field overlap | **OPEN** | `PH_SlideMove` uses `+0x60` as float; entity-layout lane |
| Per-`Amsg` behaviour semantics | **OPEN** | per-script data in `SCRIPTS.RPC` |
