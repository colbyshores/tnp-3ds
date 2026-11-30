# Subsystem 8 — Scripting VM (RCC pcode)

Phase 2, subsystem 8. Anchors: `PC_Interpret` = `FUN_00455a40`, `PC_LoadObject` = `FUN_004546c0`.
Evidence base: read-only snapshot `~/tools/ws/tnp_snapshot_v1/decomp/tnp_decompiled.c`, raw disassembly of
`research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`), the frozen compiler header
`research/sources/rtsource/rcc-freeze/rccobj.h`, and the two shipped object images
`unpacked/TNP/SCRIPTS.RPC` and `unpacked/TNP/DEFAULT.RPC`.

Names in `names/scripting.csv` are **proposals only** and are not applied to the Ghidra program.

---

## 0. Headline results

1. **The `.RPC` container format is fully recovered.** A parser written from `PC_LoadObject`'s cursor
   arithmetic consumes `SCRIPTS.RPC` (369 781 B) and `DEFAULT.RPC` (150 929 B) to **exactly** the last byte.
   No padding, no trailing block. §2.
2. **The shipped opcode enum matches this binary 1:1.** The interpreter's jump table has 138 targets
   (opcodes `0x00`–`0x89`) and they align index-for-index with the `I_*` enum in `rccobj.h`
   (`PCODE_INSTRUCTION_COUNT` = 139). Enum value 138, `I_CALLDAS`, is **not implemented** in this binary.
   This **narrows but does not close** the "doc 0.7 vs header 2.17" open question. The verifier found a
   binary mnemonic table at `0x5152c8` matching `rccobj.h` **137/137 at indices 0–136 with zero
   mismatches**, with 137 (`CALLAS`) and 138 (`CALLDAS`) null — so the **object format is 2.x and 0.7 is
   refuted**, but dropping the highest-valued enumerator cannot distinguish 2.17 from any header ending
   at `CALLAS`. **The interpreter revision is not pinned.** §5.
3. **The engine contains 234 named pcode primitives** bound to concrete C functions, extracted from
   `PC_RegisterPrim` call sites and inline registration blocks. **230** of the 238 primitives declared by the
   two shipped objects resolve to a registered function. §6, §7.
4. **Eight primitives are declared by the shipped objects but never registered by the engine** — they hit
   the `"PC_Parse: Primary (%s) unregistered!"` path at run time. Four are registered but never declared. §7.
5. The object header carries an `entsize` field that **disagrees with the engine**: the files declare 400
   (SCRIPTS) and 332 (DEFAULT), the engine hard-codes `0x1bc` = 444 and logs the mismatch. §2.4.

---

## 1. Module map

| Address | Proposed name | Role |
|---|---|---|
| `0x455a40` | `PC_Interpret` | the pcode interpreter, 13 300 B, 138-case switch |
| `0x4546c0` | `PC_LoadObject` | `.RPC` object image parser |
| `0x459980` | `PC_RegisterPrim` | primitive registration, **218** call sites (plus 16 inline blocks = 234 distinct) |
| `0x459910` | `PC_PrimExists` | duplicate-name predicate used at every registration site |
| `0x450e20` | `PC_RegisterCorePrims` | VM's own commands + first inline prim block |
| `0x459b30` | `PC_EntityMsgQueueHead` | per-entity pending-message list head |
| `0x42f020` | `CON_DPrintf` | debug logger carrying all `PC_*` diagnostics |

Runtime globals:

| Global | Meaning | Evidence |
|---|---|---|
| `DAT_006d4924` | value-stack block base | every opcode dereferences it |
| `DAT_006d4924[0x100]` | value-stack pointer (dword index) | `mov 0x400(%esi),%edx` |
| `DAT_006d4924[0x200 + i]` | type tag of stack slot *i* | `movl $0x3,0x200(%eax,%ecx,4)` in `I_PUSHS` |
| `DAT_006d4a68` | exec-stack block base | saved/restored by `I_SUS` |
| `DAT_0052e5d8` | head of the registered-prim linked list | written by `PC_RegisterPrim` |
| `DAT_0052e5ec` | loaded prim table (indexed by negated code value) | prim-call path |
| `DAT_0052e5f8` | current exec frame pointer | `sub %esi,%eax` frame-depth arithmetic |
| `DAT_0052e61c` / `DAT_0052e620` | `PC_PrimCmds` arena free-bytes / bump pointer | `MM_Malloc(0x4b0,"PC_PrimCmds")` |
| `DAT_00527fc0` | head of the console-command list (`"concmds"` arena) | `FUN_0042f810` |

`FUN_0042f810` is the **console-command** binder (`"concmds"` arena, 20-byte records, case-insensitive
`__strcmpi`), *not* the pcode prim binder — only 2 of 235 RPC prim names appear in its registry. The two
registries are distinct and must not be conflated.

---

## 2. `.RPC` object image format

All offsets little-endian. Verified by exact-length parse of both shipped images.

### 2.1 Header (0x14 bytes)

```
+0x00  char magic[8]        NUL-padded
+0x08  u32  versionMajor
+0x0c  u32  versionMinor
+0x10  u32  infoOffset      -> start of the table region
```

`SCRIPTS.RPC`: version **2.17**, `infoOffset = 0x4ef4b`, size 369 781.
`DEFAULT.RPC`: version **2.1**, size 150 929.

### 2.2 Table region (read sequentially from `infoOffset`)

```
u32  serviceCount
service[serviceCount]
u32  routineCount
routine[routineCount]
u32  primCount
prim[primCount]
u32  natCount
nat[natCount]
u32  entsize
u32  globalCount
u32  stringCount
u32  stringOffset[stringCount]     blob-relative offsets of NUL-terminated strings
```

Record layouts (all names are inline NUL-terminated strings; `strlen` excludes the NUL):

| Record | Layout | Advance |
|---|---|---|
| `service` / `routine` | `name\0` `u32 codeAddr` `u16 field` | `strlen + 7` |
| `prim` | `name\0` `u16 primId` `u8 argCount` | `strlen + 4` |
| `nat` | `name\0` `u8 type` | `strlen + 2` |

`primId` is stored as `0x10000 - k` for the *k*-th primitive (i.e. it decodes to a negative number,
−1 … −235 in `SCRIPTS.RPC`). The interpreter maps a negative code value `v` to table byte offset
`(-1 - v) * 0x10`.

### 2.3 Contents of the shipped images

| | SCRIPTS.RPC | DEFAULT.RPC |
|---|---|---|
| version | 2.17 | 2.1 |
| services | 345 | 215 |
| routines | 1 242 | 446 |
| prims | 235 | 139 |
| nats | 51 | 30 |
| `entsize` | 400 | 332 |
| globals | 143 | 24 |
| strings | 2 325 | 807 |

`nat` type values observed: **1, 2, 3** only. Cross-checked against the interpreter's type tags (§4) and
against the semantics of the names (`a_Gravity`, `a_jumpheight` = 2 = float; `rule_*`, `AMsg` = 1 = int;
`gString1..4`, `name` = 3 = string).

The string table is dominated by script-level identifiers: source file names (`scriptdef.h`,
`outrage.sh`, `items.sh`, `weapons.sh`, `aiheader.s`, `skill.s`, `handicap.s`, `monsterutil.s`,
`sharedutil.s`), actor class names (`Growler`, `Zombie`, `BeretGreen`, `MechKnightGold`, `Cultist`, …),
item/weapon ids (`i_medical_kit`, `w_gauss_gun`, …) and message names (`target`, `destroy`, `dropcompanion`).
This is the strongest available evidence for the script source tree's shape.

### 2.4 The `entsize` disagreement

`PC_LoadObject` calls `FUN_00438d10(1, "entsize is %d, actual is %d\n", file_entsize, 0x1bc)`. The shipped
objects declare 400 and 332; the engine's pcode addressing arithmetic uses 111 dwords = **444** bytes.
The value is therefore **logged, not used** — the engine always strides by 444. Interpretation: the
compiler's `establish entity` block declared 100 dwords for SCRIPTS and 83 for DEFAULT, while the engine's
`Entity` has grown to 111 dwords. The last 11 dword slots (`+0x190`…`+0x1bb`) are engine-private and not
addressable by script member offsets. This is consistent with the engine-only fields found in
`analysis/actor-entity.md` (`+0x19c`, `+0x1a0`, `+0x1a4`, `+0x1a8`, `+0x1b0`).

**Consequence for a reimplementation:** do not trust `entsize`; the entity stride is a fixed 444.

---

## 3. Interpreter structure

`PC_Interpret` reads a byte opcode, bounds it against `0x89`, and jumps through a 138-entry table at
`0x458e30`. Register allocation across the loop:

| Register | Role |
|---|---|
| `ebp` | code pointer (advances by the opcode's immediate width) |
| `esi` | value-stack block base (`DAT_006d4924`) |
| `0x400(%esi)` | value-stack pointer, a **dword index**, not a byte offset |
| `(%esi,%edx,4)` | value slot *edx* |
| `0x200(%esi,%edx,4)` | type tag of slot *edx* |
| `ebx` | scratch, also carries the type tag for push-style opcodes |

Two shared epilogues: `0x457e9d` (fetch next opcode) and `0x45881c` (post-primitive-call resume).

---

## 4. Value stack and type tags

A stack slot is a dword value plus a parallel dword type tag at `+0x200` dwords from the value array.
Observed tag constants:

| Tag | Type | Evidence |
|---|---|---|
| 1 | int | `I_PSHIB`/`I_PSHIW` path; `countActors` pushes `1` with an integer result |
| 2 | float | `I_ADD` sets `ebx = 2` for the promoted result; arithmetic handlers branch on `cmpl $0x2,0x200(...)`; every prim tests `*types == 2` before `Math_FloatToInt` |
| 3 | string | `I_PUSHS` writes `movl $0x3,0x200(...)` with a u16 string-table index as the value |

Tag values for *code* and *entity* are **not yet pinned**. `I_PUSHC` writes the tag from `%edx`, which is
set earlier in the handler and was not traced to a constant. Prims do not distinguish entity arguments
from float arguments: they test `type == 2` and reinterpret the converted integer as an entity index.

**Stack capacity:** **128 slots** — corrected by `verification/scripting-entity-audit.md`. An earlier
draft derived 257 from reading the `I_SUS` save size as a dword count; the save region is a byte count
(see §6, `0x810` bytes), and the usable value-stack depth is 128.

---

## 5. Opcode table

The dispatch is `cmp $0x89` + jump table, giving 138 handlers at indices 0…137. The frozen header
`rccobj.h` lists 139 `I_*` enumerators (0…138). Index alignment was verified at several independent points:

| Index | Enum | Handler | Verified behaviour |
|---|---|---|---|
| 0 | `I_NOP` | `0x458822` | no stack effect |
| 1 | `I_PSHIB` | `0x455b26` | `movsbl 0x0(%ebp)`, `inc %ebp`, push → 1-byte immediate |
| 2 | `I_PSHIW` | `0x455b39` | `movswl 0x0(%ebp)`, +2 bytes |
| 5 | `I_PUSHS` | `0x455bcf` | `mov 0x0(%ebp),%dx`, `add $0x2,%ebp`, tag 3 |
| 11 | `I_DIV` | `0x455e3f` | pops two operands **with their type tags** into `ebx/esi` and `edx/edi`, then branches into the shared float-call machinery at `0x455e99`/`0x455f31`; the integer path uses `idiv` |
| 135 | `I_RAND` | `0x455a9f` | `Math_IntToFloat` → `idiv` by the argument → bounded result; matches the header's `i1 * i2` |
| 121 | `I_JTAB` | — | reads a jump table from the code stream |
| 134 | `I_PUSHZ` | `0x455b02` | `movl $0x0,(%esi,%edx,4)` |
| 136 | `I_PUSHN1` | `0x455b14` | `movl $0xffffffff,(%esi,%edx,4)` |
| 137 | `I_CALLAS` | `0x458528` | pops entity + code, enters shared call machinery |

Machine classification of all 138 handler bodies (`/tmp/kilo/opclass.json`) reproduces the immediate width
documented in `rccobj.h` for every opcode the header annotates with an immediate:

| Group | Header annotation | Observed `ebp` advance |
|---|---|---|
| `I_PSHIB` | `*[i_1]` | 1 |
| `I_PSHIW`, `I_PUSHS` | `*[i_2]` / `*[s_2]` | 2 |
| `I_PSHID`, `I_PUSHF`, `I_PUSHC` | `*[i_4]` / `*[f_4]` / `*[c_4]` | 4 |
| `I_JEQ`…`I_JGE` | `*[a_2]` | 2 |
| `I_EXN*`, `I_EXG*`, `I_EXL*`, `I_EXM*`, `I_EXS*` | `*[v_1]` / `*[m_1]` | 1 |
| `I_DPN*`, `I_DPG*`, `I_DPL*`, `I_DPM*`, `I_DPS*` | `*[v_1]` / `*[m_1]` | 1 |
| `I_ALT*`, `I_INC*`, `I_DEC*` | `*[v_1]` | 1 |
| `I_DJNZ` | `*[v_1 a_2]` | 3 |
| `I_JTAB` | jump table | reads a table from the stream |
| `I_CALLD` | `*[c_4]` | 6 (`c_4` + `u_1` frame args) |

The `I_EXM*` / `I_EXS*` / `I_DPM*` / `I_DPS*` handlers are the only ones that dereference the entity array
base `DAT_005245d0`, which is what ties the opcode space to the entity layout.

**Not yet verified:** per-opcode *net stack depth change*. The header documents the intended effect
(`d1 d2 * d3` etc.) and the handlers are consistent with it, but the automated push/pop counter was not
reliable across shared epilogues, so stack effects are recorded as **inherited from the header (G)**, not
independently confirmed (V).

**`I_CALLDAS` (138)** has no handler; the dispatch's `cmp $0x89` bound excludes it. Any object emitting it
would take the default path.

---

## 6. Primitive registry and calling convention

`PC_RegisterPrim(name, fnptr)` allocates a 12-byte record from the `"PC_PrimCmds"` arena
(`MM_Malloc(0x4b0, "PC_PrimCmds")`, bump pointer `DAT_0052e620`, remaining bytes `DAT_0052e61c`) and
prepends it to the list at `DAT_0052e5d8`:

```
+0x00  char *name
+0x04  void *fn
+0x08  record *next
```

Binding is **lazy**. On the first call to a given primitive, `PC_Interpret` walks `DAT_0052e5d8`, compares
the registered name against the loaded table's name (byte-wise, two characters per iteration — i.e.
**case-sensitive**), and caches the function pointer into the loaded record at `+0x04`. If nothing matches
it prints `"PC_Parse: Primary (%s) unregistered!\n"`.

Loaded prim record (stride `0x10`, table `DAT_0052e5ec`):

```
+0x00  char *name        (points into the object's string blob)
+0x04  void *fn          (0 until lazily bound)
+0x08  u16 primId        (negative id from the file)
+0x0a  u8  argCount      (from the file)
+0x0c  u32 callCount     (incremented after every successful call)
```

Call site (`0x45874f`…`0x45878b`):

```c
argc   = prim->argCount;
sp    -= argc;
prim->fn(argc, &values[sp], &tags[sp]);   /* cdecl, 3 args */
prim->callCount++;
```

Prims write their result by **pushing onto the value stack themselves**, e.g. `countActors`:

```c
values[sp] = result;  tags[sp] = 1;  sp += 1;
```

so the callee owns stack discipline, not the interpreter.

**Naming convention used in `names/scripting.csv`.** Primitive entries are proposed as `PC_Prim_<engine name>`
(for example `PC_Prim_spawn` for `FUN_0044ed40`-style bindings of the script name `spawn`). The bare engine
name is deliberately prefixed because names such as `spawn`, `remove`, `jump`, `normalize` and `transition`
are too generic to serve as global symbols alongside the existing `VP_`/`RES_`/`R_`/`CL_`/`SV_` prefixes.
These rows carry confidence **V**: the evidence is an explicit, unique, machine-readable
`PC_RegisterPrim("<name>", <fn>)` binding (or an equivalent inline `{ .name, .fn }` store into the
`PC_PrimCmds` arena), which is a stronger anchor than the embedded log strings the spec normally requires.
The prefix itself is our construction; the `<name>` suffix and the address pairing are the engine's own.

---

## 7. Registry vs. shipped objects

234 distinct primitive names are registered by the engine. 238 distinct names are declared across the two
shipped objects.

**Declared but never registered** (these fail at run time with *Primary (…) unregistered*):

| Name | Declared in |
|---|---|
| `setFaceFlags` | SCRIPTS.RPC and DEFAULT.RPC |
| `unSetFaceFlags` | SCRIPTS.RPC and DEFAULT.RPC |
| `messageTimer` | SCRIPTS.RPC |
| `resetMessageTimers` | SCRIPTS.RPC |
| `countActorsInRangeNoOwner` | SCRIPTS.RPC |
| `goalComplete` | DEFAULT.RPC |
| `rand` | DEFAULT.RPC |
| `thrustStraffe` | DEFAULT.RPC |

Two of these are almost certainly **typos in the shipped script sources** rather than missing engine code:
the engine registers `countActorsInRangenoOwner` (lower-case *n*) where SCRIPTS.RPC declares
`countActorsInRangeNoOwner`, and DEFAULT.RPC declares `thrustStraffe` where the engine registers
`thrustStrafe`. Because lazy binding is case-sensitive, the case mismatch is a real failure, not a cosmetic
one. `thrustStraffe` and `rand` occur only in the older 2.1 image and look like stale names.

**Registered but never declared:** `dimmerCount`, `dimmerGetLightStyle`, `dimmerSetLightStyle`,
`countActorsInRangenoOwner`.

---

## 8. Suspension and the exec stack

`I_SUS` allocates **`0x810` bytes** tagged `"PCsav"` (corrected by the audit from an earlier `0x101`),
copies the value stack and the exec stack into it, and
stores the pointer at `entity + 0x1b0`; it also sets bit 0 of `entity + 0x120`. `Actor_Destroy`
(`0x402660`) clears `+0x1b0` when `+0x120 & 1`. `I_DLY` reads `entity + 0x64` as the next-think time.
Frame bookkeeping uses `DAT_0052e5f8` (frame pointer) and `DAT_0052e5f4` (frame depth); a frame is rejected
when depth `< 0x14` or when the limit in `DAT_0052e600` is reached.

The exec-frame record layout is **not yet recovered**.

---

## 9. Open questions

1. Type tags for *code* and *entity* values (only 1/2/3 are pinned).
2. Per-opcode net stack depth, independently of the header comments.
3. Exec-frame record layout and the recursion limit semantics of `DAT_0052e600`.
4. Whether the `service` vs `routine` distinction has any runtime consequence beyond the two tables — the
   `u16 field` value ranges 6…2125 and its meaning is unexplained.
5. Whether the 2.1 → 2.17 format difference is *only* content (the container parsed identically for both).
6. `FUN_004af870(name)` is called immediately before most `PC_RegisterPrim` sites; its purpose is unknown.

## 10. Corrections to earlier notes

- `research/notes/formats/rcc-pcode.md` should record that the binary implements **138** opcodes
  (0…137), not 139; `I_CALLDAS` is enumerated but unimplemented here.
- The earlier working assumption that service/routine records advance by `strlen + 7` and that prim/nat
  records are `strlen + 4` / `strlen + 2` is now **confirmed** by exact-length parse of both images.
- The `0x499`–`0x49e` function cluster previously suspected of being opcode handlers is the renderer's
  span/sprite rasteriser family and has no connection to the VM.
