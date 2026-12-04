# Phase 3 pcode VM — independent adversarial audit

**Reviewer model:** `litellm/deepseek-v4.1-flash` (the provenance header requested for this pass).
**Verdict key:** `P` = pass on the code as written; `R` = correction required; `U` = cannot be established from the permitted files.
**Scope (hard limit honoured):** read only `src/engine/pcode/vm.c`, `src/engine/pcode/values.c`,
`src/engine/pcode/vm.h`, and `src/engine/pcode/opcodes.h`. No decompile, no other notes, no tests, no git.
Consequence: `opcodes.c` was **not** read, so `Pcode_DecodeOne()` and `Pcode_JumpTarget()` are taken
only as the `opcodes.h` contract describes them. The claimed check counts (545 vm / 376 values) are
therefore **`U`** — the suites are out of scope and were not observed.

---

## Verdict summary

| # | Area | Verdict |
|---|---|---|
| 1 | Stack safety (overflow / underflow / `sp` range, POP widths) | **P** (internally safe; one hardening caveat) |
| 2 | Branch correctness / DJNZ retail semantics | **R** — branch plumbing P, DJNZ is a documented guess, not retail |
| 3 | Dispatch advance / values errors become faults | **R** — unresolved-string compare crashes instead of faulting |
| 4 | values.c arithmetic / overflow / CVFI / div-mod-zero | **P** for UB-safety; **R** for CVFI ambient-rounding and float-MOD-zero definition |
| 5 | PUSHS / PUSHC raw index/offset handling | **R** — confirmed latent invalid-pointer crash |
| 6 | UB sweep (signed overflow, shift, alignment, int16 jump) | **R** — no signed/shift UB; one invalid-pointer deref UB via item 5 |

---

## Findings

### F1 — HIGH: unresolved `PUSHS` index reaches `strcmp()` and crashes (items 3, 5, 6)

`PC_OP_PUSHS` stores a raw 16-bit string **index** in the union's `code` slot
(`vm.c:553-556`, constructor `vm.c:337-344`). `PcodeValue`'s union is 8 bytes on LP64; `pc_value()`
zeroes it, so `v.s` becomes the fabricated pointer `0x00000000_0000<index>`. Index 0 reads as `NULL`;
any index ≥ 1 reads as a non-NULL invalid pointer.

`values.c` then treats tag `PCV_STRING` as an already-resolved `const char *`:

- `Pcode_ValueCompare` → `strcmp(a.v.s, b.v.s)` at `values.c:447`, guarded only against `NULL`
  (`values.c:444-446`), never against an unresolved index.
- `pcv_truthy` → `v.v.s != NULL` at `values.c:212` (semantic error, not a crash).

The `vm.c` header argues this cannot happen — "every path that pushes a string index also needs
variable access or a call, both of which fault in this stage" (`vm.c:45-56`). **That claim is false.**
`PUSHS` is a directly executable push opcode and `TEQ/TNE/TLT/...` are directly executable compares.
A bytecode stream `PUSHS 1; PUSHS 2; TEQ` runs entirely in this stage and calls
`strcmp((char *)0x1, (char *)0x2)` → invalid read → process crash.

This is the one genuine UB/OOB in the reviewed files. It also means item 3's "values.c errors are
turned into faults, not crashes" is not met for this path.

### F2 — MEDIUM: DJNZ does not implement retail semantics (item 2)

`PC_OP_DJNZ` (`vm.c:785-804`) peeks the top int, decrements it in unsigned wrap (no UB — good), stores
it back, and branches while the result is non-zero. `PD-V3` (`vm.c:57-65`) admits the operand is a
**variable index** (`rccobj.h` token `*[v_1 a_2]`) and that the TOS decrement is this stage's brief, not
retail. So the retail-fidelity question is answered honestly: **it is a guess / brief override, not
`PC_Interpret` semantics.** Two consequences to record: (a) retail decrements local `v_1`, not TOS;
(b) the port rewrites TOS, which retail does not. Safe, but not retail.

### F3 — MEDIUM: CVFI rounding depends on the ambient FP rounding mode (item 4)

`values.c:527` uses `(int32_t)lrintf(in.v.f)`. `lrintf` honours the current `FE_*` rounding mode; the
claimed "round to nearest, ties to even" (`PD1`, `values.c:80-90`) is only true while the caller leaves
the mode at default. A host that set `FE_UPWARD`/`FE_TOWARDZERO` (e.g. a future render bracket, exactly
the scenario `values.c:67-77` describes in retail) silently changes CVFI results. The stated contract is
therefore not enforced. Range/NaN handling itself is sound: the `[PCODE_CVFI_LO, PCODE_CVFI_HI]` test at
`values.c:523-525` rejects NaN (all comparisons false) and out-of-range to `INT32_MIN` before the cast,
so no out-of-range float→int UB occurs.

### F4 — LOW/MEDIUM: `pcv_clear()` does not zero the whole union (item 4)

`pcv_clear` sets `tag` and `v.i` only (`values.c:179-183`); on LP64 the union's upper 4 bytes are left
indeterminate. This contradicts the explicit invariant documented at `vm.c:305-311` ("every constructor
starts from a zeroed union") and at `values.c:11-13` ("*out is set to a PCV_VOID zero value"). The
result is copied verbatim into the stack slot by `vm_push` (`vm.c:369-371`). Not currently a crash
(int/float consumers read only the low 4 bytes), but it is a latent determinism defect and a direct
inconsistency with the module's own documented contract.

### F5 — LOW: float `MOD` by zero is silent NaN while int `MOD` by zero faults (item 4)

`values.c:321-324` calls `fmodf(a,b)` with no zero guard; `fmodf(x, 0.0f)` returns NaN and raises a
domain error, while the int path returns `PCODE_VALUE_ERR_MODZERO` (`values.c:311-313`). Both avoid C UB
(the int guards correctly cover divisor 0 **and** `INT32_MIN % -1` at `values.c:314-318`), but the two
modes are inconsistent and the float case is not "defined" as a VM outcome. Note: `DIV`, by contrast, is
float division for all inputs (`values.c:301-303`) and guards only the raw-bit-zero divisor
(`values.c:292-299`), with `-0.0f` explicitly not caught (`PD2`) — defined, no UB.

### F6 — LOW: entry `sp` is trusted; negative `sp` would write out of bounds (item 1)

`vm_push` checks only `sp >= PC_STACK_MAX` (`vm.c:365`) and `vm_pop` only `sp <= 0` (`vm.c:377`).
Internal execution cannot drive `sp` out of `0..256`, but `PcodeVm_Execute` never validates
`0 <= vm->sp <= PC_STACK_MAX` on entry (nor `PcodeVm_Init`-edness). An uninitialised or externally
corrupted `PcodeVm` with negative `sp` makes `vm_push` write `vm->stack[negative]` — OOB. This is
defence-in-depth only (the API contract is `PcodeVm_Init` first), hence LOW.

### F7 — NOTE: jump-target OOB is caught by the *next* decode, not by `vm_branch` (item 2)

Every taken branch goes through `vm_branch()` → `Pcode_JumpTarget()` (`vm.c:415-427`, macro
`vm.c:486-494`); no ad-hoc offset math exists in `vm.c` — **P** on that point. But `vm.c` assigns
`pc = target` and does **not** re-check `target < len`; safety relies entirely on the next
`Pcode_DecodeOne` rejecting an OOB `pc` (`vm.c:521-524`). That is memory-safe (decode rejects
`pc >= len` per `opcodes.h:184-186`), but if `Pcode_JumpTarget` reports OK for an out-of-range target the
fault will surface as `PCVM_DECODE`, not the intended `PCVM_JUMP_TARGET_OOB`. The `opcodes.h` contract
for `Pcode_JumpTarget` (`opcodes.h:223-231`) promises only that `*targetOut` is "an index into the same
buffer"; it does not document rejecting an OOB target, so the `PC_OOB → PCVM_JUMP_TARGET_OOB` mapping at
`vm.c:420-422` may never fire for a bad target. Behaviour should be verified in `opcodes.c` by whoever
owns that lane; within this review's scope the OOB read is nevertheless prevented by the decoder.

### F8 — NOTE: int16 jump truncation not reviewable here (item 6)

`vm.c` performs no jump-offset arithmetic and no `int16` narrowing: offsets are assembled in
`opcodes.c`. Within the permitted files there is **no** signed-overflow, shift-by-≥-width, or unaligned
access UB: `pc_rd16/pc_rd32` shift unsigned subwords by 8/16/24 (`vm.c:279-290`), `i32_sar` keeps
`k` in `1..31` and avoids negative-`>>` (`values.c:228-240`), `SHL` masks `k & 0x1f`
(`values.c:402`), and all `+/-/*/neg` use the unsigned-wrap helpers (`values.c:274-280`, `338`).

---

## Item-by-item answers

1. **Stack safety — P.** `vm_push` caps at `PC_STACK_MAX` (256) before writing; `vm_pop`/`vm_peek_top`
   reject `sp <= 0`; `vm_drop` composes the guarded pop, so a too-large `POP` count stops at underflow
   instead of indexing `-1`. `POP1..POP8` map to exactly `1..8` (`vm.c:651-657`). `POP` (`vm.c:659-675`)
   validates the count is a non-negative int before dropping; `POPD` uses the immediate byte
   (`vm.c:677-682`), bounded 0..255. `XCHG`/`DUPX` guard `sp < 2` (`vm.c:698-702`, `711-715`). No
   internal path can leave `sp` outside `0..256`. Caveat F6 (trusted entry `sp`).
2. **Branch correctness — R.** All taken branches use `PCVM_BRANCH_TAKEN()`/`Pcode_JumpTarget()`; none
   does local offset math (**P**). `pc` is not re-checked after assignment, but the next decode
   bounds-checks it (safe; F7). DJNZ semantics are a documented guess, not retail (F2).
3. **Dispatch — R.** Every explicit path sets `pc` and `continue`s or jumps to `finished`; SUS/DLY and
   ABORT use a `goto` macro so there is no fall-through into each other; `default` faults. The loop
   cannot spin without the 1e6 cap (`vm.c:516`, `836-837`). But values errors are **not** uniformly
   faults: unresolved-string compare crashes in `strcmp` before it can return an error (F1).
4. **values.c — P for UB / R for definition.** Int add/sub/mul/neg wrap in unsigned space; `%` guards
   zero and `INT32_MIN % -1`; there is no integer `/` (DIV is float), so no integer-divide UB. CVFI
   range/NaN is safe but ambient-rounding-dependent (F3); `pcv_clear` leaves union bytes indeterminate
   (F4); float MOD by zero is a silent NaN (F5). Mixed promotion is consistent: arith promotes on any
   float via `pcv_as_float`, and compare uses the same helper for the float arm (`values.c:266-272`,
   `479-487`).
5. **PUSHS/PUSHC — R.** `PUSHS` carries a raw index in `v.code` and `PUSHC` a raw offset in `v.code`;
   `PUSHC`/`PCV_CODE` is rejected by arith/compare/logical as a type error (safe). `PUSHS`/`PCV_STRING`
   is **not** safe: the unresolved index is later read as `v.s` and dereferenced by `strcmp` (F1).
6. **UB — R.** No signed-overflow/shift/alignment UB was found in the reviewed files. The only UB is the
   invalid-pointer `strcmp` in F1; `pcv_bits`/union reuse is implementation-defined punning, not UB on the
   intended toolchain (`values.c:199-204`).

---

## Numbered corrections (highest first)

1. **Block unresolved strings from the value layer (F1).** In this stage, either make `PUSHS` fault as
   unimplemented, or have `Pcode_ValueCompare`/`pcv_truthy` distinguish "raw index" from "resolved
   string" (e.g. a resolution flag or a dedicated tag) and return `PCODE_VALUE_ERR_TYPE` for the former.
   Never pass an unresolved `PCV_STRING` to `strcmp`. The PD-V2 invariant at `vm.c:45-56` is currently
   unenforceable because both states share tag `PCV_STRING`; fix the representation, not just the comment.
2. **Make `pcv_clear` zero the whole union** (`values.c:179-183`), e.g. `memset(out, 0, sizeof *out);`
   then set `tag = PCV_VOID`, to restore the documented constructor invariant.
3. **Pin CVFI independent of ambient rounding** (`values.c:527`): either require/assert `FE_TONEAREST`,
   or use a mode-independent nearest-even conversion, so the stated PD1 contract actually holds.
4. **Define float `MOD` by zero** (`values.c:321-324`) consistently with the int path — fault like
   `PCODE_VALUE_ERR_MODZERO`, or explicitly document "returns NaN" as the VM outcome.
5. **Re-check the branch target in `vm.c`** after `pc = target` (`vm.c:493`) and map `target >= len` to
   `PCVM_JUMP_TARGET_OOB`, rather than depending on the next decode to surface it as `PCVM_DECODE`.
   Confirm in `opcodes.c` whether `Pcode_JumpTarget` already rejects OOB targets (not checkable here).
6. **Validate entry `sp`** in `PcodeVm_Execute` (`0 <= vm->sp <= PC_STACK_MAX`) and optionally in
   `vm_push`/`vm_pop`, so a non-`PcodeVm_Init` caller cannot cause an OOB write via negative `sp`.
7. **Mark DJNZ as a known non-retail deviation** in the shippable docs (or implement the `v_1` variable
   decrement in the variable stage) and state that the port writes the decremented value back to TOS,
   which retail does not do.
8. **Replace `(int32_t)pc_rd32(...)` (`vm.c:544`) and the `v.v.i` union read in `pcv_bits`
   (`values.c:199-204`) with `memcpy`** to remove implementation-defined conversions/punning (not UB,
   but the file already prefers exact byte assembly elsewhere).
9. **Verify the claimed check counts** (545 vm / 376 values) against the test sources in a separate,
   in-scope pass; they are `U` here because tests were excluded.
