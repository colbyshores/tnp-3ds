# Analysis — pcode natural scope, routine entry, and argument passing

Lane: what `I_EXN* / I_DPN* / I_ALTNA / I_INC* / I_DEC*` operate on (natural, "N", scope), and how a
pcode routine receives arguments — so `src/engine/pcode/vm.c` implements the retail storage model
instead of a guessed one.

Evidence base: read-only Ghidra snapshot `~/tools/ws/tnp_analysis/decomp/` (`tnp_decompiled.c`,
`functions.csv`), retail sources `research/sources/rtsource/rcc-freeze/doc/rcc.txt` and
`.../doc/rccobj.txt`, and the port's own `src/engine/pcode/{vm.c,vm.h,opcodes.c}` +
`tests/vm_selftest.c`. Key functions: `PC_Interpret` @ `0x455a40` (size 13293, `functions.csv:1378`,
decomp starts at `tnp_decompiled.c:79280`) and `PC_CreateObjectVars` @ `0x459a60`
(`functions.csv:1388`, decomp line 82636).

> **Knowledge-base check (mandatory).** Queried through the live MCP servers, not the disk fallback.
> Obsidian MCP `search_notes`: "pcode CALL routine locals naturals Nats scope" and
> "PC_Interpret exec stack locals frame RET naturals read only natural" (scoped to
> `10-projects/take-no-prisoners`) returned **no note covering the pcode calling convention or natural
> scope** — nearest hits are `findings/phase2-complete.md` (opcode-table match milestone) and
> `findings/naming-verification-lessons.md`. Nothing under `30-architecture/patterns/` applies.
> Cognee MCP: endpoint live (`initialize` 200, `tools/list` → `remember, recall, forget, search_tools,
> call_tool`), but `recall` returned an upstream `409 Conflict` from `cognee-api`, so the graph search
> is **degraded, not checked** — this note has had no Cognee pass. Nothing found to re-derive; all
> findings below are from the binary.

Grades: **PINNED** = code-evidenced (function@addr + decompiled line). **DOC** = shipped documentation.
**OPEN** = not established. **PORT** = a deliberate port decision, not a retail fact.

---

## 0. Headline

> *Out of date since 2026-12-22:* naturals are bound to console variables by name
> (`src/engine/world/world_msg.h`, commit `3e7e29a`). The rest of this paragraph is history.
>
> **PORT-DECISION-N (audit):** the port currently models N with a *private* `nats[]`
> array (`PC_NATS_MAX`) in `PcodeVm`, **not** the runtime console-variable natural block
> below. The pinned retail mechanism is the `CON_AddVariable`-backed naturals
> (`DAT_0052e5f0`), which requires the console-variable runtime the port has not built yet.
> N semantics match (float-backed value at `+0xc`); the *storage* is a port stand-in until
> the console layer exists. Do not read the note below as "the port addresses the object's
> Nats table" — it does not.

1. **N scope is the current object's natural-variable table, not a call frame.** Every N opcode indexes
   `DAT_0052e5f0 + n*0x10` — a 16-byte record per natural — and reads/writes the value at
   `*(record+8) + 0xc`. Nothing in any N case touches `param_2` (the locals base) or the frame arena.
   The earlier reading "N = call-frame / argument area" is **wrong**. (§5)
2. **Naturals are console variables.** `PC_CreateObjectVars` allocates the block with
   `MM_Malloc(0x24, "unnatural")` and registers it through `CON_AddVariable` /
   `CON_AddStringVariable`, or adopts an existing console-variable entry by case-insensitive name
   match. That is why retail naturals are **float-backed** (`*(float *)(block+0xc)`) and why
   `rcc.txt` calls them engine-provided data. (§5)
3. **Arguments are LOCALS, moved by the CALL itself.** The two bytes *at* the target code address are
   `[0] = dwords of locals to reserve`, `[1] = argc`; the CALL copies the top `argc` value-stack
   dwords into the callee's `locals[0..argc)` (deepest = `locals[0]` = leftmost arg), pops them, and
   starts the callee at `target + 2`. A callee reads args with `I_EXL*`, never `I_EXN*`. (§1–§2)
4. **The entry frame consumes no header.** `PC_Interpret(uint *param_1, uint param_2)` starts
   executing at `param_1` immediately and takes its locals base from `param_2`; only a *called*
   routine carries the 2-byte header. Tests that put a header at the entry point execute it as
   opcodes. (§4)
5. **Retail keeps frames and locals in one arena.** `DAT_006d4a68` is a 0x101-dword array whose
   `[0x100]` slot is the index; a call pushes `[entity][returnPc][localsBase]` then advances the
   index by the header's reserve, and locals are addressed as `DAT_006d4a68[operand + param_2]`.
   `I_RET` subtracts its one-byte operand (the released locals) and then pops the triple. (§3)
6. **Retail bounds-checks neither N nor L indexes** — `n*0x10` and `operand + param_2` are used raw.
   Every bound in the port is port-imposed. (§5, §8)
7. **Read-only enforcement exists only on the deposit path.** `I_DPN*` tests the console flag and
   refuses; `I_ALTNA` and `I_INC*/I_DEC*` write the same `block+0xc` with no test at all. The port
   mirrors this asymmetry rather than tidying it. (§6)

---

## 1. PINNED — routine entry header and frame setup

`PC_Interpret` case `0x7b` = `I_CALLD` (`tnp_decompiled.c:80922`) loads the 4-byte target and falls
into the shared call epilogue `LAB_00458597` (`tnp_decompiled.c:81116`); case `0x7a` = `I_CALL`
(`:80917`) pops a CODE value and joins the same path. The code-value branch (`:81180`–`:81202`):

```c
DAT_006d4a68[DAT_006d4a68[0x100]] = DAT_006d4a64;  DAT_006d4a68[0x100]++;  /* saved self   */
DAT_006d4a64 = uVar15;                                                     /* == unchanged */
DAT_006d4a68[DAT_006d4a68[0x100]] = (int)puVar16 - DAT_0052e5f8;  ...++;   /* saved pc     */
DAT_006d4a68[DAT_006d4a68[0x100]] = param_2;                    ...++;     /* saved locals base */
pbVar23 = (byte *)(uVar19 + DAT_0052e5f8);         /* target code address  */
param_2 = DAT_006d4a68[0x100];                     /* NEW locals base      */
DAT_006d4a68[0x100] = *pbVar23 + param_2;          /* += header[0] reserve */
uVar15  = pbVar23[1];                              /* header[1] = argc     */
puVar16 = pbVar23 + 2;                             /* callee pc = target+2 */
```

So the header is **two bytes**, both unsigned, at the address the CALL names. `rccobj.txt:40-48`
describes the same two fields as DWORDs (**DOC**, contradicted by the shipped interpreter — see §7).

Retail validates the target against the code buffer (`target < 0x14` at `:81157`, or
`target > codeSize - headerSize` at `:81172` → `Sys_Log("PC_Parse: Invalid call address (%d) in routine %s")`,
`:81256`); the port's equivalent is `target + 2 > len` → `PCVM_CALL_TARGET_OOB`.

## 2. PINNED — the argument move

Immediately after the frame push (`tnp_decompiled.c:81194`–`:81201`):

```c
if (uVar15 != 0) {                                   /* argc */
  puVar12 = DAT_006d4924 + (DAT_006d4924[0x100] - uVar15);  /* value stack, top argc */
  puVar17 = DAT_006d4a68 + param_2;                         /* callee locals[0]      */
  for (uVar19 = uVar15; uVar19; uVar19--) *puVar17++ = *puVar12++;
  DAT_006d4924[0x100] -= uVar15;                            /* pop them              */
}
```

Consequences, all pinned by that loop:

* The caller pushes args **left to right**, then the code value (`I_CALL`) or issues `I_CALLD`; the
  code value is popped as the target and is never an argument.
* The **deepest** of the `argc` values becomes `locals[0]`, i.e. the leftmost parameter.
* Arguments are **gone from the value stack** before the callee's first instruction executes. A
  routine's return value is a fresh push, not a leftover argument.
* Retail copies raw dwords: retail locals carry **no type tag** (unlike the value stack, whose tags
  live at `DAT_006d4924[sp + 0x80]`). `I_EXLI`/`I_EXLF` re-interpret the same dword, which is why a
  type mismatch on an L read is undetectable in retail. The port copies a whole `PcodeValue`, so the
  port *can* and does fault on L type mismatch (PORT, §8).
* `argc` is not validated against the reserve or the stack depth: `argc > sp` copies from below the
  stack base, and `argc > reserve` writes past the callee's window into the next frame's saved state.
  The port faults instead (§8).

## 3. PINNED — locals arena, `I_RET`, and the frame/locals interleave

Locals are slots in the **same arena as the saved frames**, `DAT_006d4a68` (0x101 dwords, index at
`[0x100]`; the whole array is copied to a `PCsav` block by the suspend path, case `0x7d`,
`tnp_decompiled.c:80939`). Every L access is `DAT_006d4a68[operand + param_2]` — extracts at
`:80043`–`:80061`, deposits at `:80309`–`:80326`, `I_INCL` at `:80643`, `I_DECL` at `:80667`.
`I_DJNZ` (case `0x78`, `:80808`) uses the same `operand + param_2` form, so its counter is a local.

`I_RET` = case `0x7c` (`tnp_decompiled.c:80926`):

```c
DAT_006d4a68[0x100] -= *(byte *)puVar16;   /* release the routine's locals slots */
DAT_006d4a68[0x100] -= 1;  param_2   = DAT_006d4a68[DAT_006d4a68[0x100]];  /* locals base */
DAT_006d4a68[0x100] -= 1;  puVar16    = DAT_006d4a68[DAT_006d4a68[0x100]] + DAT_0052e5f8; /* pc */
DAT_006d4a68[0x100] -= 1;  DAT_006d4a64 = DAT_006d4a68[DAT_006d4a68[0x100]];  /* self */
if (self out of range) DAT_006d4a64 = 0;
```

A call therefore costs `3 + reserve` arena slots and `RET`'s one-byte operand must release exactly
the reserve the header declared, or the pops land on the wrong slots. The value stack is untouched by
`RET`: whatever the callee left on it is the caller's result (**DOC** `rccobj.txt` agrees).

## 4. PINNED — the entry frame takes no header

`PC_Interpret`'s prologue (`tnp_decompiled.c:79313`–`:79315`) is
`FUN_00401360(); local_48 = 19999; puVar12 = DAT_006d4924;` then the dispatch loop begins at
`param_1` with `param_2` already set. There is **no header read at entry**: the engine supplies the
initial locals base (and the initial frame-arena index it implies) when it starts a routine. The port
models this as `PcodeVm_Execute(vm, code, len, start)` starting at `start` with `localsBase = 0` and
an undeclared window (§8). Practical consequence for tests and for any future compiler: only
**called** addresses carry the 2-byte header; a self-recursive routine must be entered through a
`CALL`, not as the entry point.

`local_48 = 19999` is an instruction budget for one `PC_Interpret` call; running out prints
`"PC_Parse: Runaway Loop in routine %s"` (`:81244`). Out of scope here, recorded as OPEN (§10).

## 5. PINNED — the Nats table

Record base `DAT_0052e5f0` (current script context's natural-variable table; `DAT_0052e5f8` is the
code base, `DAT_0052e5e0`/`DAT_0052e600` the line table and its count). Record size `0x10`:

| offset | content | evidence |
| --- | --- | --- |
| `+0x0` | name pointer (NUL-terminated; `strlen` scan + `__strcmpi`) | `PC_CreateObjectVars` `:82657`–`:82664`, `:82684` |
| `+0x4` | type; `3` = string | `:82673` (`== 3` → `CON_AddStringVariable`) |
| `+0x8` | var-block pointer, `0` = not yet created | `:82672` (fresh), `:82687` (adopted), and every N case's lazy-create test |
| `+0xc` | created/adopted flag | `:82670` |

Block (`*(record+8)`), `MM_Malloc(0x24, "unnatural")` at `:82671` or a shared console-variable entry
adopted by case-insensitive name match at `:82684`–`:82687`:

| offset | content | evidence |
| --- | --- | --- |
| `+0xc` | the **value**, stored as a float dword | `I_EXNF` `:79981`; `I_DPN*` `:80175`–`:80181`; `I_ALTNA` `:80417`; `I_INC*` `:80630`, `I_DEC*` `:80654` |
| `+0x18` | console flag word; bit `8` = **read-only** | `:80173`, `:80196` |

Representative cases (opcode numbers match `src/engine/pcode/opcodes.c` exactly):

* `I_EXNI` `0x23` (`:79963`): lazy-create, then `CRT_FloatToInteger()` on the stored float — an
  integer extract of a natural is a **conversion**, because the storage is float.
* `I_EXNF` `0x24` (`:79973`): `*(uint *)(*(DAT_0052e5f0 + 8 + n*0x10) + 0xc)`.
* `I_DPNI` `0x3c` (with `0x3d`, `0x3f`, `0x40` sharing the body, `:80160`): pop first (`:80171`), then
  test the read-only bit (`:80173`), then store — as a float unless the stack tag is already float.
* `I_DPNS` `0x3e` (`:80188`): string deposit; if the stored value is `0.0` it assigns a fresh id from
  `DAT_0052e608` (a string-interning counter, `:80197`) — recorded, not implemented (§10).
* `I_ALTNA` `0x55` (`:80406`) and `I_INCN` `0x61` / `I_DECN` `0x64` (`:80622`, `:80646`): read
  `block+0xc` as float, add, write back. **No read-only test.**
* No N case bounds-checks `n`: `n*0x10` is applied to `DAT_0052e5f0` raw, so an out-of-range index
  reads whatever follows the table. The table's own length is not visible in these cases (OPEN, §10).

`rcc.txt:65-69` (**DOC**) — naturals are declared in script but *provided* by the engine — is exactly
what `PC_CreateObjectVars` does: the script names them, the engine allocates and console-registers
them, and an existing console variable of the same name is adopted instead of a fresh block.

## 6. PINNED — read-only is deposit-only

`I_DPN*` (test at `:80173`, and the string-deposit path's twin at `:80196`):

```c
if ((*(byte *)(block + 0x18) & 8) == 0) { ...store... }
else { CON_Printf("Attempted write to Read Only Natural %s\n"); }
```

Two retail details worth naming: the **pop happens before the test** (`puVar12[0x100]--` at
`:80171`, above the branch), so a refused write still consumes the value; and the refusal is a
`CON_Printf` (`:80184`, `:80266`), not an abort — the routine keeps running. `I_ALTNA` `0x55`
(`:80406`) and `I_INC*`/`I_DEC*` `0x61`/`0x64` (`:80622`, `:80646`) write the same `block+0xc` with no
such test, so a "read-only" natural is still alterable and incrementable. The port reproduces the
asymmetry (see `vm_writable()` in `vm.c`) and `tests/vm_selftest.c` asserts it, so a future "tidy-up"
fails loudly instead of silently diverging.

## 7. DOC conflict — header width

`rccobj.txt:40-48` documents the routine entry as two **DWORD** fields (locals size, argument count).
The shipped `PC_Interpret` reads **two bytes** (`*pbVar23`, `pbVar23[1]`) and starts the body at
`target + 2`. The retail binary is the shipped artefact and pcode images are read by it, so the
**byte** form is what the port implements; the freeze docs describe an older/wider format. Recorded
rather than reconciled: no retail image has been dumped to show a routine with a >255 locals count.

## 8. PORT — how `src/engine/pcode/vm.c` maps this

| retail | port | note |
| --- | --- | --- |
| `DAT_0052e5f0` record table | `PcodeVm.nats[PC_NATS_MAX]` of `PcodeNat {PcodeValue value; uint8_t readOnly}` | typed values instead of float-only console storage |
| console flag `block+0x18 & 8` | `PcodeVm_SetNatReadOnly(vm, i, on)` | engine-side registration hook; no console layer in the port yet |
| `DAT_006d4a68` frame+locals arena, index `[0x100]` | `frames[PC_FRAME_MAX]` + `locals[PC_LOCALS_MAX]` | the port's frames are structs, so the callee's window starts at `localsBase + window` with no `+3` interleave |
| `param_2` locals base | `vm->localsBase`, `vm->localCount` | window = `localCount`, else `PC_LOCALS_PER_FRAME` (4) |
| header `[reserve, argc]` | `vm_enter_frame()` reads `code[target]`, `code[target+1]`, body at `target+2` | identical |
| arg copy + pop | same order: `locals[base+i] = stack[sp-argc+i]`, then `sp -= argc` | copies the tagged slot, not a raw dword |
| `I_RET` operand | window released from the frame record | operand parsed and ignored; the release is exact by construction |

Deliberate divergences (each is a port decision, **not** a retail claim):

1. **Faults instead of print-and-continue.** Retail logs and keeps running (`Read Only Natural`,
   `Invalid call address`, `Unknown Code`). The port sets `vm->fault` and stops, which is what makes
   the selftest able to assert anything.
2. **Nothing is consumed on a fault.** Retail's `I_DPN*` pops before the read-only test; the port
   leaves the value on the stack. Same for a CALL whose args/window don't fit.
3. **Bounds the retail engine does not have**: natural index vs `natCount` (or `PC_NATS_MAX` when
   undeclared), local index vs the frame window, `argc` vs `sp` (`PCVM_STACK_UNDERFLOW`), `argc` vs
   reserve and window vs `PC_LOCALS_MAX` (`PCVM_LOCALS_OVERFLOW`), frame depth (`PCVM_FRAME_OVERFLOW`).
   These catch malformed or hostile images; they are not retail behaviour.
4. **Typed locals.** The port's `PcodeValue` carries a tag, so L reads can fault on type mismatch;
   retail cannot.
5. **`I_EXNI` returns the stored tag** rather than converting a float, because port storage is typed.
   A float natural read with `I_EXNI` is a type fault here and a truncation in retail.

## 9. Test coverage (`src/engine/pcode/tests/vm_selftest.c`)

`make -f Makefile.vm check` and `make -f Makefile.vm asan`: **1070 checks, 0 failures** (clean under
`-Wall -Wextra` and under ASan/UBSan).

* `test_call_args` — the required end-to-end: caller pushes two ints, `I_CALLD` moves them, callee
  does `I_EXLI 0`, `I_EXLI 1`, `I_ADD`, `I_RET`; asserts the sum on the stack, the args in the
  callee's window in source order, and that the caller's window was not written.
* `test_call_args_types` (mixed float/int args keep tags), `test_call_args_indirect` (`I_CALL` with
  the code value pushed after the args), `test_call_args_nested` (two levels, each with its own args),
  `test_call_args_none` (`argc == 0` is a no-op on the value stack).
* `test_call_locals_overflow` — three negative cases, each asserting nothing was consumed: reserve
  beyond the arena, `argc > reserve`, `argc > sp`.
* `test_call_header_truncated` — target with no room for its 2-byte header → `call-target-out-of-range`.
* `test_call_frame_overflow` — self-recursive routine entered through a CALL (not at the header).
* `test_var_natural` — `I_DPNI`/`I_EXNI`, `I_DPNF`/`I_EXNF`, `I_DPNS`/`I_EXNS` round trips; N does not
  alias G or L; `I_ALTNA/I_ALTNS/I_ALTNM/I_ALTND`; `I_INCN`/`I_DECN`; read-only deposit fault and
  re-enable; the retail alter/increment asymmetry; type mismatch; deposit underflow; uninitialised
  alter; index-out-of-range and in-range-unwritten typed zero.
* `test_unimplemented` and `test_var_scope_faults` no longer list `I_EXNI`/`I_ALTNA`/`I_DPNI`/… — only
  `I_SELF`, the M/S group (no `selfEntity`), `I_JTAB`, `I_CALLAS`/`I_CALLDAS`, `I_RAND` still fault.

## 10. OPEN

1. **Natural table length.** Nothing in the N cases bounds `n`, and the count of records in the
   `DAT_0052e5f0` table was not located. `PC_CreateObjectVars` takes only the index. Where the table
   is sized (script header field? fixed 256?) is unresolved; the port's `PC_NATS_MAX`/`natCount` is a
   guess until then.
2. **Entry-frame locals base.** Which caller sets `param_2` for the first frame, and what window the
   engine gives a top-level routine, is not pinned here.
3. **String naturals.** `I_DPNS` `0x3e` interns a fresh id from `DAT_0052e608` when the stored value
   is `0.0`; the port stores the unresolved index like other string slots and does not model the
   interner.
4. **Instruction budget.** `local_48 = 19999` per `PC_Interpret` call, with the runaway-loop message;
   not modelled.
5. **`I_DJNZ` counter scope.** Case `0x78` (`:80808`) decrements `DAT_006d4a68[operand + param_2]`,
   i.e. a local — consistent with the port's L-scope treatment, but the operand's interaction with the
   header reserve (a DJNZ counter must be inside the routine's own window) was not examined.
6. **Header width in real images.** No retail routine body has been dumped to confirm every shipped
   entry fits the byte form (§7).

## 11. Verification status

Drafted by the implementing agent (same agent that edited `vm.c`), so under `AGENTS.md`'s standing
adversarial-verifier policy this note still **needs an independent pass** by a verifier subagent
(preferred `litellm/glm-5.3-flash-nvidia`, fallback `litellm/deepseek-v4.1-flash`, `variant: "high"`),
writing `research/notes/verification/pcode-calling-audit.md`. This session has no subagent-dispatch
tool available, so the pass is outstanding rather than done. No claim here should be read as
"independently validated"; every PINNED line is a direct citation of the decompilation, and the
cited line numbers are reproducible against the snapshot.

## 6. Entry-frame SP + the remaining underflow (2026-12-04)

`PC_CallScriptFunction` (decomp 82156-82180) pins the direct service call exactly:
`service.codeAddr + 1 + objectBase`, `DAT_006d4a64 = entityIndex` (self), and
**`*(DAT_006d4924 + 0x400) = 0`** (value-stack SP = 0) before `PC_Interpret(..., 0)`. So a
top-level service call starts with an **empty value stack** and a **1-byte header** at
`codeAddr` (the `+1`). `PcodeVm_Execute` now sets `vm->sp = 0` at entry to match (audit fix).

**But the real COMPANY spawn still underflows (166-170/258) with SP=0**, so the cause is NOT
the stack pointer. It is the **entry frame's locals/args**: the service body pops values it
expects from the routine header's declared reserve/args (or reads locals) but the entry frame
is given `localCount=0` and no args. The precise open question for the next slice: **what does
the 1-byte header at `codeAddr` encode (reserve count / flags?), and does the entry frame
pre-load anything (self on the stack? the object globals?) that the body pops?** Resolve by
disassembling a minimal real service's header byte + first opcodes and matching our entry state.
