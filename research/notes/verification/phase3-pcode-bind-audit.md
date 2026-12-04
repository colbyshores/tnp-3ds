# Phase 3 — VM↔object binding audit (string resolution + prim dispatch)

**Reviewer:** independent adversarial verifier
**Model:** `litellm/deepseek-v4.1-flash`
**Date:** 2026-12-04
**Scope (read only):** `src/engine/pcode/vm.c` (`PcodeVm_BindObject`, `I_PUSHS`, `I_CALL`/`I_CALLD`, `vm_call_prim`, `vm_slot`, stack helpers), `src/engine/pcode/vm.h`, `src/engine/pcode/prims.h`, `src/engine/pcode/object.h` (declarations/contract for `Object_String`, `Object_*Count`, prim record layout). No decompile, no tests, no other notes. No `git`.

**Verdict legend:** **P** = pass (matches the claimed contract), **U** = unverifiable within the allowed read set, **R** = reject / defect.

## Summary verdict

| # | Item | Verdict |
|---|------|---------|
| 1 | Identity decode `index = -1 - v` | **P** (arithmetic); **U** for the emitted 32-bit width, which is a bytecode property not visible in these files |
| 2 | Bounds (prim index, arity-before-pop) | **P** |
| 3 | Argument order (`args[0]` = first pushed) | **P** |
| 4 | String resolution (`Object_String`, lifetime, out-of-range) | **P** (bounds is the object.h contract; `object.c` body out of scope → sub-note **U**) |
| 5 | `globalCount` clamp / `bind(NULL)` reset / var bound | **P** (one non-blocking edge note) |
| 6 | OOB/UB, frame-stack preservation on prim path | **P** |

No wrong identity decode, no reversed argument order, and no out-of-bounds access were found in the reviewed paths.

---

## Item 1 — Identity decode (highest risk)

Code: `vm.c:727`

```c
index = (uint32_t)(-(codeValue + 1));      /* codeValue < 0 */
```

This is exactly `index = -1 - v` for `v = codeValue`.

Worked example using the object's stored identity (`field2 = 0xffff - i`, `object.h:52`, `object.h:57-68`):

- `i = 0`: identity `0xffff`. As signed 16-bit that is `-1`. `v = -1` → `-1 - (-1) = 0`. Table index **0**. ✔
- `i = 1`: identity `0xfffe`. As signed 16-bit that is `-2`. `v = -2` → `-1 - (-2) = 1`. Table index **1**. ✔
- General: `sign_extend16(0xffff - i) = (0xffff - i) - 0x10000 = -(i + 1)`. Therefore `-1 - v = -1 + (i+1) = i`. ✔

`-(i+1)` (the width the header says the compiler pins, `vm.c:94-98`) satisfies the identical algebra, so the decode is correct for **both** defensible encodings (sign-extended 16-bit identity, or literal `-(i+1)`). No off-by-one and no sign-extension mistake in the decode itself.

Overflow/UB: `codeValue + 1` then negation is safe even for `INT32_MIN` (`INT32_MIN + 1` is representable; its negation is `INT32_MAX`). An `INT32_MIN` target yields index `2147483647`, which the `index >= primCount` check rejects (`vm.c:729`). ✔

**Residual risk (U, not a code defect):** the `cv < 0` branch selector at `vm.c:1393` / `vm.c:1412` only fires if the bytecode actually stores the identity in a *negative* 32-bit form. If a compiler emitted `0xffff - i` zero-extended as a positive 32-bit `0x0000FFFF`, it would be taken as a code address (`vm.c:1400`, `vm.c:1419`), not a prim. That is a bytecode-format assumption; it cannot be confirmed from the permitted files. The decode is defensible as written and matches the stated contract.

Also related: the code derives the table index by *position* but never cross-checks that the entry's `field2` equals `0xffff - index` before trusting its name (`vm.c:733-734`). See correction 1.

## Item 2 — Bounds

- Prim index is checked **before** indexing the prim table: `vm.c:729` (`prims == NULL || index >= primCount`), assignment at `vm.c:733`. ✔
- `argc` is validated (`vm.c:740-743`) and the value-stack depth is checked **before any pop**: `vm.c:744-747` (`vm->sp < argc` → `PCVM_STACK_UNDERFLOW`). The pop loop at `vm.c:748-752` therefore cannot half-mutate the stack on underflow. ✔
- `argc` comes from `entry->aux` (`uint8_t`, `object.h:245`), so `0..255`; the `argc < 0 || argc > PC_STACK_MAX` test is a harmless over-check. `args[PC_STACK_MAX]` is sized for the maximum. ✔

## Item 3 — Argument order

Pop loop (`vm.c:748-752`) pops the top of stack first and writes it into `args[argc-1]`, ... down to `args[0]`, so `args[0]` is the deepest / first-pushed / first-source-order argument, matching `prims.h:113-114`. ✔

Concretely: stack bottom→top `a0, a1, a2` gives `i=2`→`args[2]=a2` (top), `i=1`→`a1`, `i=0`→`a0`. No operand swap. ✔ (Only the prose "deepest first" is loose—the code pops shallowest-first but stores descending; the resulting array is correct.)

## Item 4 — String resolution

Code: `vm.c:1116-1132`.

- Bounds check: `Object_String` is contracted to return `NULL` for negative or out-of-range indices (`object.h:409-415`); the VM passes `(int32_t)index` where `index` is a 16-bit operand `0..65535` (`vm.c:1117`, `vm.c:1121`), so the negative case cannot arise and out-of-range yields `NULL`. **P by header contract**; the `object.c` implementation body is outside the permitted read set, so the literal bounds check is **U** to me.
- Lifetime: a non-`NULL` result is stored as `PCV_STRING` `v.s` and points into the borrowed blob (`vm.c:1124-1125`); the blob/object must outlive the VM by the borrow contract (`vm.h:104-111`, `object.h:91-95`). Not a freed temp. ✔
- Out-of-range: `pushed` was pre-seeded to `pc_string_index(index)` (`vm.c:1118`), so a `NULL` resolve keeps the raw `PCV_STRING_INDEX` (`vm.c:1127`); it never dereferences an integer. ✔
- Unbound: the `vm->object != NULL` guard (`vm.c:1120`) leaves the raw index untouched. ✔

## Item 5 — `globalCount`

Code: `vm.c:1021-1037`.

- Clamp: `g > PC_GLOBALS_MAX ? PC_GLOBALS_MAX : (int)g` (`vm.c:1032-1033`) is `min(Object_GlobalCount, PC_GLOBALS_MAX)`. ✔
- `bind(NULL)` resets to `0` (`vm.c:1035`). ✔
- Var access uses it: `vm_slot` faults when `globalCount > 0 && idx >= globalCount` (`vm.c:802-803`). ✔

**Edge note (non-blocking):** `0` is overloaded to mean both "unknown/unbound" and "object declares zero globals". Binding an object whose `Object_GlobalCount == 0` sets `globalCount = 0`, so the `> 0` guard disables the object-imposed bound and only the array bound `idx < PC_GLOBALS_MAX` applies (`vm.c:802`). This widens access to all 256 slots instead of none. It is unreachable for normal objects (which declare globals) but is a real corner case. See correction 3.

## Item 6 — OOB/UB and frame stack

- Every table read on the prim path is bounds-checked: `Object_Table` NULL / `index >= primCount` (`vm.c:728-732`), name lookup null-guarded by `PcodePrims_FindByName` (`prims.h:170-171`), dispatch null-guarded by `PcodePrim_Call` (`prims.h:180-186`), `argc` range- and stack-checked (`vm.c:740-747`).
- Return push is guarded by `vm_push` (`vm.c:758-761`, `vm.c:531-540`), so a return-value overflow faults rather than writing past `stack[PC_STACK_MAX]`.
- No UB in the index math (see item 1).
- Prim path does **not** touch `frameDepth`, `localsBase`, `frames[]`, `localCount`, or `selfEntity`: it neither calls `vm_enter_frame` nor `vm_leave_frame`. That is correct — a native prim owns no bytecode exec frame; only `PC_OP_CALL`/`PC_OP_CALLD` non-negative targets enter a frame (`vm.c:1400`, `vm.c:1419`). The value stack is balanced (`sp -= argc`, plus at most one return). ✔

---

## Numbered correction list (hardening; none blocking)

1. **Cross-check the derived index against the record identity.** Before resolving the name at `vm.c:733-734`, verify the table entry actually corresponds to the code value, e.g. `entry->field2 == (uint16_t)(0xffffu - index)` (equivalently the identity implied by `v`). Today a malformed or non-identity-ordered prim table, or a code value that is not exactly `-(i+1)`, silently resolves the *positionally* addressed prim by name instead of faulting. On mismatch, fault `PCVM_PRIM_UNREGISTERED`.
2. **Cross-check arity sources.** `vm_call_prim` pops `entry->aux` (`vm.c:739`) but never compares it to the registered `prim->arity` (`prims.h:125`). If the object table and the registry disagree, the host prim receives the object's argc. Either assert `prim->arity == entry->aux` (fault on mismatch) or document `entry->aux` as the single authority.
3. **Disambiguate `globalCount == 0`.** Add a bound-flag (or treat a bound object with `Object_GlobalCount == 0` as zero accessible globals) so `vm.c:802` does not fall back to the full `PC_GLOBALS_MAX` window when an object legitimately declares no globals.
4. **Confirm the indirect target tag.** `I_CALL` requires the negative identity to arrive as `PCV_CODE` (`vm.c:1389-1392`). Confirm the compiler emits prim targets via `PUSHC`; if it can emit `PSHID` (giving `PCV_INT`), either accept a negative `PCV_INT` as a prim identity here or record the restriction. `I_CALLD` is unaffected (operand read as `int32`, `vm.c:1410`).
5. **Doc wording only.** Restate "pop deepest first" as "pop top-of-stack first, store descending so `args[0]` is the deepest/first-pushed argument," matching the actual loop (`vm.c:748-752`).
