# RCC / pcode — Raven C Compiler scripting VM

**Status:** `confirmed` instruction set and object format (recovered compiler source + docs), and `confirmed` against shipped data — see `validation.md`. ~~`hypothesis` that TNP uses this exact opcode dispatch until matched against `tnp.exe`'s pcode interpreter.~~ **RESOLVED 2026-11-29 — `confirmed`:** the interpreter is `PC_Interpret` = `FUN_00455a40` in `research/bin/tnp_z_extract/tnp.exe` and the object loader is `PC_LoadObject` = `FUN_004546c0`; opcode order, operand sizes and the full `JmpTbl` sub-dispatch match `rccobj.h`. Evidence: `research/notes/analysis/loader-validation.md` §6.
**Primary sources:** `research/sources/rtsource/rcc-freeze/rccobj.h`, `CommonTypes.h`, `doc/rcc.txt`, `doc/rccobj.txt`.
**Lineage:** same scripting VM family as MageSlayer / Vampire engine (`rcc.txt:273` imports `mageslay.h`).

## Object (`.o`) file format (`doc/rccobj.txt:1-31`)

```
'RCC-OBJ',0            (8 bytes magic)
major version (4)      doc says 0; rccobj.h OBJECT_MAJOR_VERSION = 2
minor version (4)      doc says 7; rccobj.h OBJECT_MINOR_VERSION = 17
info table offset (4)
... pcode ...
... string heap ...
```

Info table: service table (`count`, then per service `name\0` + `pcode address`), then string table (`count`, then per string a 4-byte address into the string heap) (`doc/rccobj.txt:13-31`).

> **CORRECTED by shipped data (`validation.md`):** the 0.7 doc layout is **incomplete**. In the shipped `.RPC` objects every service and string record carries an **extra undocumented 2-byte field** after the 4-byte address, and there are additional **name-keyed sub-tables** the 0.7 doc omits entirely. Do not write a reader from `doc/rccobj.txt` — derive it from `DEFAULT.RPC` / `SCRIPTS.RPC`.

> **RESOLVED version discrepancy:** the shipped objects confirm `rccobj.h` (major 2), not the doc. `DEFAULT.RPC` = **2.1**, `SCRIPTS.RPC` = **2.17** — two pcode minor versions ship in one game, so a loader must accept a **range**, not a single version. The `"RCC-OBJ\0"` magic also appears in `tnp.exe` at file offset `1,134,264` (`0x114458`).
>
> **2026-11-29 — version gate confirmed at the loader** (`PC_LoadObject` = `FUN_004546c0`; `loader-validation.md` §6.2). The magic is compared against the `"RCC-OBJ\0"` literal (`DAT_005160b8`) → `"Not a valid pcode object file."` Then: `*(int*)(obj+8) != 2` → **hard error** `"Old object file (x.y) != (2,17)"`; `*(int*)(obj+0xc) != 0x11` (17) → **warning only**. So the engine's real rule is *major must be exactly 2, minor 17 preferred but non-fatal* — which is exactly why `DEFAULT.RPC` (2.1) loads with a warning while `SCRIPTS.RPC` (2.17) is exact. The "accept a range" wording above should be read as: **major is not ranged, only minor is tolerated.**

> **2026-11-29 — info table confirmed and expanded** (`PC_LoadObject` = `FUN_004546c0`; `loader-validation.md` §6.2). The info table begins at `obj+0x10`. The loader parses **six** name-keyed sub-tables — **Services, Routines, Prims, Nats, Globals, Strings** — not just the service + string pair the 0.7 doc describes. Each **service/routine record** is `name\0` + **4-byte pcode address** + **2-byte field** (the undocumented field flagged above — its *presence and width* are now confirmed at the loader; its *meaning* is still unknown, see Open questions). In-memory record stride is **0x10**. **CORRECTED 2026-12-03 (`object_selftest`):** the loader only **debug-prints** the object's entity size (observed 332 / 400), it does **not** assert 444. The earlier 'asserts 0x1bc=444' was over-read; 444 is the runtime `Entity` size, not a pcode-object check.

## Value types (`rccobj.h:206-214`)

`VTYPE_VOID, VTYPE_INT, VTYPE_FLOAT, VTYPE_STRING, VTYPE_CODE, VTYPE_ENTITY`.

> **2026-11-29 — `confirmed` at the interpreter** (`PC_Interpret` = `FUN_00455a40`; `loader-validation.md` §6.1). The VM's value stack is the global `DAT_006d4924`, with the **stack pointer at index `0x100`** and **per-slot type tags at index `+0x80`**. Tags observed in the dispatch: `1 = int`, `2 = float`, `3 = string`, `4 = code` — matching the `VTYPE_*` ordering (`VTYPE_VOID=0 … VTYPE_ENTITY=5`). A second stack, `DAT_006d4a68`, holds the exec/locals frame.

## Instruction set (`rccobj.h:15-186`, `RCCInstruction_t`)

Stack machine. Operand-size legend (`rccobj.h:17-26`): `i` int, `u` uint, `f` float, `s` string index, `c` code ptr, `e` entity, `a` address, `v` var index, `m` entity member index.

Representative opcodes (full enum in `rccobj.h`):
- Push: `I_NOP, I_PSHIB/I_PSHIW/I_PSHID` (int byte/word/dword), `I_PUSHF, I_PUSHS, I_PUSHC, I_SELF, I_PUSHZ, I_PUSHN1` (`:28-35`, `179-183`).
- Arithmetic/compare: `I_ADD..I_MOD`, `I_TEQ..I_TGE`, `I_BAND/I_LAND/I_BOR/I_LOR/I_BXOR/I_BNOT/I_LNOT/I_NEG/I_SHL/I_SHR` (`:36-62`).
- Jumps: `I_JEQ..I_JGE`, `I_JMP, I_JZ, I_JNZ, I_DJNZ, I_JGTZ/I_JGEZ/I_JLTZ/I_JLEZ, I_JTAB` (`:47-52`, `160-164`, `174-177`).
- Variable access, 5 types × {natural,global,local,member,self} × {extract `I_EX*`, deposit `I_DP*`}: e.g. `I_EXNI, I_EXGF, I_EXLE, I_EXMS, I_EXSE, I_DPGI, I_DPMF, I_DPSE` (`:64-122`).
- Compound alter: `I_ALTNA/I_ALTGA/I_ALTLA` (add), `...S` (sub), `...M` (mul), `...D` (div) (`:124-135`); inc/dec `I_INCN..I_DECL` (`:137-142`).
- Stack: `I_POP1..I_POP8, I_POP, I_POPD, I_DUP, I_XCHG, I_DUPX` (`:144-153`, `158-159`, `171`).
- Convert: `I_CVIF, I_CVFI` (`:155-156`).
- Calls: `I_CALL` (indirect), `I_CALLD` (direct), `I_CALLAS/I_CALLDAS` (call with alternate self), `I_RET` (`:165-167`, `182-183`).
- Process control: `I_SUS` (suspend), `I_END` (terminate), `I_DLY` (delay), `I_RAND`, `I_ABORT` (`:168-172`, `180`).

Terminator `PCODE_INSTRUCTION_COUNT` (`:185`).

> **2026-11-29 — opcode enum `confirmed` against the interpreter** (`PC_Interpret` = `FUN_00455a40`, ~13 KB, 5 callers; `loader-validation.md` §6.1). Dispatch is a compiler-generated **`switch((byte)*param_1)`** jump table on the opcode byte, with dense cases `0 … ~0x89` (≈137), consistent with `PCODE_INSTRUCTION_COUNT` ≈ 139. The **opcode order matches `RCCInstruction_t`** and the **operand sizes match** for the sampled head:
>
> | case | opcode | operand size (as coded) |
> |--:|---|---|
> | 0 | `I_NOP` | — |
> | 1 | `I_PSHIB` | 1 B (sign-extended) |
> | 2 | `I_PSHIW` | 2 B |
> | 3 | `I_PSHID` | 4 B |
> | 4 | `I_PUSHF` | 4 B (pushes type `float`) |
> | 5 | `I_PUSHS` | 2 B (pushes type `string`) |
> | 6 | `I_PUSHC` | 4 B (pushes type `code`) |
> | 7 | `I_SELF` | — |
> | 8 | `I_ADD` | — (int/float chosen by the type tag) |
> | 9 | `I_SUB` | — |
> | 0x7c | return (pops the exec frame) | 1 B |
> | 0x7d | `I_SUS` suspend — snapshots VM state into a `PCsav` block (0x810 B) | — |
> | 0x7f | `I_DLY` (delay opcode; **not** `I_DIV` -- `I_DIV` is `0x0b`, corrected 2026-12-04) | — |
>
> **Confidence caveat (§0.4):** the head opcodes and the complete `JmpTbl` set are `confirmed`; a per-opcode operand-size table for **all** ~137 opcodes was **not** exhaustively enumerated, so the full enum remains `probable` beyond the sampled cases above.

## Jump tables (`rccobj.h:188-204`, `doc/rccobj.txt:50-65`)

`I_JTAB` is followed by a jump table of commands: `JT_END, JT_EQB/JT_EQW/JT_EQD, JT_NE, JT_LT, JT_GT, JT_LE, JT_GE, JT_RANGE, JT_TABLE, JT_DEFAULT`. Each compares the top-of-stack to immediate data; on true, IP jumps to that case's address; `JT_END` = fall-through (`doc/rccobj.txt:50-65`).

> **2026-11-29 — `confirmed` at the interpreter** (`PC_Interpret` = `FUN_00455a40`; `loader-validation.md` §6.1). `I_JTAB`'s inner `switch` has **exactly 11 cases**, numbered and ordered precisely as `rccobj.h:188-204` / `rccobj.txt:50-65` list them: `JT_END(0), JT_EQB(1), JT_EQW(2), JT_EQD(3), JT_NE(4), JT_LT(5), JT_GT(6), JT_LE(7), JT_GE(8), JT_RANGE(9), JT_TABLE(10)` — plus a C `default` that errors `"PC_MAN: Unknown opcode in JmpTbl! [%d]"`.
>
> **Open observation (do not over-read):** the interpreter's switch covers `JT_END..JT_TABLE` (0–10) only; `JT_DEFAULT` does **not** appear as its own case. `loader-validation.md` does not say what `JT_DEFAULT`'s numeric value is or how it is handled, so this is recorded as an open question rather than a contradiction of the enum.

## Routine frame (`doc/rccobj.txt:40-48`)

`I_CALL`/`I_CALLD` set IP from the operand. The routine entry frame is 2 DWORDs: [locals size to reserve on exec stack][count of args to move from expression stack into locals]. `I_RET` is followed by an immediate = exec-stack adjustment.

## Language surface (`doc/rcc.txt`)

`primary` (engine functions), `natural` (engine data), `service` (coroutine entrypoints), `routine`, `establish entity { ... }` (entity field schema), `code` pointers + `$(...)` indirect calls, multiple return values with `??` stack-top and `<-` multi-assign, `repeat`/`loop`/`until`/`switch` with `case a..b` ranges and `or` concatenation. Note `&&`/`||` do **not** short-circuit (`rcc.txt:281`); `repeat(0)` runs once (`rcc.txt:294`).

## Open questions

- ~~Locate the pcode interpreter in `tnp.exe` — search for the opcode dispatch table sized `PCODE_INSTRUCTION_COUNT` and xrefs to the `"RCC-OBJ"` string (file offset `0x114458`). This is the anchor for the AI/scripting subsystem.~~ **RESOLVED 2026-11-29:** the interpreter is **`PC_Interpret` = `FUN_00455a40`** (~13 KB, 5 callers, `switch(byte)` jump table with dense cases `0…~0x89`) and the object loader is **`PC_LoadObject` = `FUN_004546c0`** (gates on the `"RCC-OBJ\0"` literal at `DAT_005160b8`). VM state: value stack `DAT_006d4924` (sp @ index `0x100`, type tags @ `+0x80`), exec/locals frame stack `DAT_006d4a68`. Evidence: `loader-validation.md` §6.
- ~~Confirm which version TNP ships~~ **Resolved:** scripts ship as two separate `.RPC` members of `TNP.VPK` (`DEFAULT.RPC` 2.1, `SCRIPTS.RPC` 2.17, 521 KB total), not embedded in the EXE.
- Document the undocumented 2-byte per-record field and the extra name-keyed sub-tables (what do they index?).
  > **2026-11-29 — narrowed.** The sub-tables are now identified as **Services, Routines, Prims, Nats, Globals, Strings** (`PC_LoadObject` = `FUN_004546c0`), and the 2-byte field's existence and width are confirmed (record = `name\0` + 4-byte pcode address + 2-byte field, in-memory stride 0x10). **Still open:** what the 2-byte field *means* (it is read by the loader but its role was not traced) and what Prims/Nats/Globals records index. Also open: `JT_DEFAULT`'s value/handling (see Jump tables).
