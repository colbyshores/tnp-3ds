# Phase 3 pcode variable-access audit (EX/DP/ALT/INC/DEC)

**Subject:** `src/engine/pcode/vm.c` variable-access handlers; `vm.h`; opcode order from
`src/engine/pcode/opcodes.c` (`pcodeOpcodeTable[]`, the committed `RCCInstruction_t` ordering).
**Model producing this review:** `litellm/deepseek-v4.1-flash` (as declared by the session header).
**Scope discipline:** read `vm.c`, `vm.h`, `opcodes.h`, and the `pcodeOpcodeTable[]` rows of
`opcodes.c` needed to recover opcode indices. Did not read the decompile, other notes, or tests.
**Verdict legend:** `P` = passes the check, `R` = refuted / real defect, `U` = unverifiable from the
permitted files.

## Verdict summary

| # | Check | Verdict |
|---|-------|---------|
| 1 | Arithmetic scope/type recovery (`g/5`, `g%5`, `g%3`, `g/3`) | **P** (correct for the committed table; brittle — see C3) |
| 2 | Bounds / deposit-checks-before-pop / zero count | **P** |
| 3 | Stack safety (extract/deposit/alter/inc) | **P** |
| 4 | Extract faults on mismatch; typed zero tag; string-index round-trip | **P** |
| 5 | ALT operand order (`slot OP pop()`) | **P** (no reversed path; emitter order not provable here) |
| 6 | Signed overflow / OOB / type-tag corruption | **R** (mutation of never-written non-int variables; see F1) |

## 1. Scope/type recovery — P

Ground truth from `pcodeOpcodeTable[]` (`opcodes.c:28-132`), index = 35 + row:

- `I_EXNI` = 35 … `I_EXSE` = 59 (25 entries: scopes N,G,L,M,S × types I,F,S,C,E).
- `I_DPNI` = 60 … `I_DPSE` = 84 (same 5×5 layout).
- `I_ALTNA` = 85 … `I_ALTLD` = 96 (4 ops A,S,M,D × scopes N,G,L, grouped by op).
- `I_INCN` = 97 … `I_DECL` = 102 (inc/dec × scopes N,G,L, grouped by op).

The constants at `vm.c:202-216` match those boundaries exactly, and `vm_variable_op()`
(`vm.c:723-746`) derives:

- EX: `scope=(op-35)/5`, `type=(op-35)%5` → N,G,L,M,S / I,F,S,C,E. Correct.
- DP: `scope=(op-60)/5`, `type=(op-60)%5`. Correct.
- ALT: `scope=g%3`, `altop=g/3` with `g=op-85` → op groups A,S,M,D map to
  `PC_OP_ADD+altop` = ADD,SUB,MUL,DIV (`vm.c:673`). Correct for the table order.
- INC/DEC: `scope=g%3`, `incdec=g/3` with `g=op-97`. Correct.

Spot checks by hand: 40=`I_EXGI`→(G,I); 44=`I_EXGE`→(G,E); 49=`I_EXLE`→(L,E);
65=`I_DPGI`→(G,I); 74=`I_DPLE`→(L,E); 86=`I_ALTGA`→scope G/op A;
88=`I_ALTNS`→scope N/op S; 94=`I_ALTND`→scope N/op D; 98=`I_INCG`→(G,inc);
101=`I_DECG`→(G,dec); 102=`I_DECL`→(L,dec). All agree. There is no interleaved
out-of-order opcode inside 35..102 (table is strictly contiguous), so the derivation is
not silently mis-mapping an opcode.

Residual risks, not present defects:
- The mapping is numeric and hard-coded; nothing in `vm.c` statically binds
  `PC_OP_EX_FIRST=35`/`PC_OP_INC_LAST=102` to `pcodeOpcodeTable[]` names (only the external
  selftest does). A table reorder would mis-map silently at runtime. See C3.
- ALT's `M` is assumed to be MUL (`vm.c:654` "2=mul"), inferred from the A,S,M,D order
  mirroring ADD,SUB,MUL,DIV. The permitted files do not state the letter semantics; see C4.

## 2. Bounds — P

- `vm_slot()` (`vm.c:572-591`) rejects `idx >= PC_GLOBALS_MAX` / `PC_LOCALS_MAX` and, when the
  count is non-zero, `idx >= globalCount/localCount`. Fault is `PCVM_VAR_RANGE`.
- Operand is one byte (`code[pc+1]`, max 255), so the global array bound (`256`) can never bite
  through the index alone; `globalCount` is the effective guard. The local array (`64`) is
  guarded directly at index ≥64. No OOB is reachable.
- `vm_deposit()` calls `vm_slot()` before `vm_pop()` (`vm.c:642-647`), so a bad index faults
  without consuming the stack. Confirmed.
- `globalCount == 0` / `localCount == 0` is handled as "bound only by MAX" (`vm.c:575-586`).
  Memory-safe but semantically loose: if object wiring forgets to set the counts, indexes past
  the real Globals table read/write zeroed slots instead of faulting. This is disclosed by
  PD-V15 and is an integration risk, not a defect in this handler.

## 3. Stack safety — P

- Extract: `vm_extract()` only pushes after the type/scope/slot checks succeed
  (`vm.c:611-629`); `vm_push` guards `sp >= PC_STACK_MAX` (`vm.c:435-438`).
- Deposit: one guarded `vm_pop` (`vm.c:645-647`) after bounds; underflow sets fault and does not
  write the slot.
- Alter: one guarded `vm_pop` for the RHS (`vm.c:669-671`); on arithmetic failure the slot is
  left unchanged and the fault stops the loop (`vm.c:673-676`), so no continuing imbalance.
- Inc/dec: no stack traffic; `Pcode_ValueArith` failure faults without mutating the slot.
- `sp` stays in `[0, PC_STACK_MAX]` on every path; no underflow-to-negative or overflow.

## 4. Coerce-vs-fault and tags — P

`vm_extract()` (`vm.c:605-630`) faults `PCVM_TYPE` on any tag mismatch, with exactly two
allowances: `PCV_VOID` → `pc_typed_zero(type)` and `PCV_STRING_INDEX` in a string-declared slot →
round-trip unchanged. No int/float coercion occurs. `pc_typed_zero()` (`vm.c:556-565`) returns a
valid tag in all five cases (INT, FLOAT, STRING/NULL, CODE 0, ENTITY 0); it never writes a bad
tag. `PCV_STRING_INDEX` is copied verbatim, not resolved/dereferenced (`vm.c:622-624`).

Note (not a failure of this item): the string typed-zero is a resolved `PCV_STRING` with
`v.s == NULL`; if it ever reaches a `strcmp` in values.c it will crash. That is a downstream
cross-lane constraint, not an extract bug.

## 5. ALT operand order — P

`vm_alter()` computes `lhs = slot`, `rhs = pop()`, then
`Pcode_ValueArith(ADD|SUB|MUL|DIV, lhs, rhs, &out)` and stores `out` to the slot
(`vm.c:669-677`). There is no `pop() OP slot` path. This matches the VM's own binary convention:
the binary op pops `b` (pushed second) then `a` (pushed first) and calls `Arith(op, a, b)`
(`vm.c:869-871`). For a compound `var OP= <pushed rhs>` encoding, `slot` is the left operand, which
is the consistent choice. The actual emitter/PC_Interpret order cannot be proved from `vm.c`/`vm.h`
alone, so this is "no defect in code; encoder order unverified here."

## 6. Overflow / OOB / type-tag corruption — R

No OOB and no in-file signed arithmetic on variable paths (the only integer arithmetic on a
variable op is delegated to `Pcode_ValueArith`). But there is a real type-correctness defect for
mutation before first write, and a related deposit gap:

### F1 (R) — INC/DEC/ALT on a never-written non-int variable retag it as INT

`vm_incdec()` sets `cur = (slot->tag == PCV_VOID) ? pc_int(0) : *slot` (`vm.c:698`) and
`vm_alter()` does the same (`vm.c:672`). The INC/DEC opcodes carry **no type letter**
(`I_INCG`, `I_DECG`, …), so in the engine the type must come from the variable's declaration.
This port has no per-slot declared type, so a zero-initialized `float`/`entity`/`code` global that
is incremented before any DP (a normal `g++;` on a loader-zeroed global) is treated as int 0,
produces an INT-tagged result, and is stored back as `PCV_INT` (`vm.c:711`). A later `I_EXGF`
(or EXGE/EXGC) on that valid variable then faults `PCVM_TYPE` at `vm.c:626`. Valid bytecode
fails, and the variable's declared type is silently changed. The claim "unwritten slot = typed
zero" holds for extract but is contradicted on the mutation path.

### F2 (gap) — Deposit ignores the opcode type letter

`vm_deposit()` discards `type` (`vm.c:638`) and stores the popped value's own tag (`vm.c:648`).
A `DP<scope><type>` can therefore plant a tag that differs from the opcode's declared type, which
is exactly the state `vm_extract()` later rejects. It is memory-safe (the tag travels with the
value) and PD-V14 declares it intentional, but it means the "all 5 types" deposit implementation
is type-blind and relies entirely on the compiler emitting matching DP/EX pairs.

## Corrections (numbered, in priority order)

1. **Give slots a declared type / initialize them to typed zero.** When `globalCount`/`localCount`
   (and the object Globals table types) are wired, set each `globals[i]`/`locals[i]` to the typed
   zero for its declared type at load, or carry a parallel declared-type array. Then INC/DEC/ALT
   should use the declared type when the slot tag is `PCV_VOID` instead of `pc_int(0)`
   (`vm.c:672`, `vm.c:698`). This removes F1 for float/entity/code variables.
2. **Make deposit honour its type letter or state the invariant explicitly.** Either check/convert
   the popped value against `pc_type_tag(type)` before storing, or add an assertion/loader
   guarantee that every `DP<type>` sees a matching tag; do not leave `(void)type` (`vm.c:638`) as
   an implicit trust boundary (F2).
3. **Bind the derived ranges to the table at build time.** Add compile-time or init-time checks
   that `pcodeOpcodeTable[PC_OP_EX_FIRST].name == "I_EXNI"`, `[PC_OP_EX_LAST] == "I_EXSE"`,
   `[PC_OP_DP_FIRST] == "I_DPNI"`, `[PC_OP_ALT_FIRST] == "I_ALTNA"`,
   `[PC_OP_INC_LAST] == "I_DECL"`, and that the 5-type/3-scope strides hold. This converts a silent
   mis-map on a future table reorder into a hard failure (currently only the external selftest
   guards it).
4. **Confirm ALT's `M`.** Verify against `rccobj.h` / `PC_Interpret` that the ALT letters are
   A=ADD, S=SUB, M=MUL, D=DIV. If `M` is MOD, `PC_OP_ADD + altop` (`vm.c:673`) mis-dispatches every
   `I_ALT?M` op. Not decidable from the permitted files.
5. **Downstream guard (advisory):** ensure the `PCV_STRING` NULL produced by `pc_typed_zero(2)` is
   null-checked before any `strcmp` in the string stage; it is a legitimate zero but not a valid
   C string.
