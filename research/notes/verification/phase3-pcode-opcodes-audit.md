# Adversarial verification — Phase 3 pcode opcode table + decoder

**Subject:** `src/engine/pcode/opcodes.c`, `src/engine/pcode/opcodes.h`,
`src/engine/pcode/README.md`
**Reviewer model (provenance):** `litellm/deepseek-v4.1-flash`
**Date:** 2026-12-03
**Scope discipline:** only the three files above were read. The 6 MB
`tnp_decompiled.c`, `rccobj.h`, `research/notes/formats/rcc-pcode.md`, the
selftest, and all other notes/tests were **not** read. This is therefore a
code-only, internal-consistency review; claims whose evidence lives in the
decompiler dump or in `rccobj.h` are marked **U** (unverifiable in scope), not
confirmed.

**Verdict legend:** **P** = the claim is supported by the in-scope code;
**U** = cannot be decided from the three allowed files; **R** = the claim is
contradicted or the code/comment is defective.

---

## Item 1 — table is 139 rows, operand sizes match the cited token

**Verdict: P** (table structure and token→width mapping), **U** for
"`RCCInstruction_t` order" and for the `[I]`-only widths, whose sources are out
of scope.

Mechanical count of the initializer (parsed from `opcodes.c:28-169`): **139
rows**, indices 0..138, `PCODE_OPCODE_COUNT` = 139 (`opcodes.h:72`). No duplicate
or missing slot. Every row's comment was parsed and its `*[x_n]` token summed:

- 136 rows: assigned width equals the token suffix exactly
  (`i_1`→1, `i_2`→2, `i_4`→4, `f_4`→4, `s_2`→2, `c_4`→4, `a_2`→2, `v_1`→1,
  `m_1`→1, `u_1`→1, `[v_1 a_2]`→3).
- `I_EXSE` (`opcodes.c:88`): token is `*[m_]` with the width **omitted**. The
  code assigns 1 and explicitly says the width comes from `[I]`, not the token.
  Not invented, but not token-derived either — disclosed exception.
- `I_JTAB` (`opcodes.c:150`): no token; sentinel `PCODE_OPERAND_VARIABLE`.
  Disclosed variable exception.
- `I_CALLDAS` (`opcodes.c:167`): token `*[c_4]` → 4, disclosed `[I]`-absent
  exception.

No row has an invented size (no silent uncited width). Spot-checks that pass:
`I_PSHIB` 1↔`i_1` (:30), `I_PUSHF` 4↔`f_4` (:33), `I_JTAB` variable (:150),
`I_JEQ` 2↔`a_2` (:48), `I_EXNI` 1↔`v_1` (:64), `I_EXMS` 1↔`m_1` (:81),
`I_POPD` 1↔`u_1` (:141), `I_JMP` 2↔`a_2` (:146), `I_DJNZ` 3↔`v_1 a_2` (:149),
`I_CALLD` 4↔`c_4` (:152), `I_RET` 1↔`u_1` (:153), `I_CALLDAS` 4↔`c_4` (:167).

Caveat: row **order** is asserted (`opcodes.h:109`, `opcodes.c:5-10`) but is only
checkable against `rccobj.h`, which is out of scope. The table is internally
consistent with itself; it is not independent proof of enum order.

---

## Item 2 — `Pcode_DecodeOne` bounds and nextPc

**Verdict: P** (no reachable OOB, every non-NULL return fills `out`).

`opcodes.c:426-502`:

- `code == NULL || out == NULL` → `PCODE_DECODE_NULL_ARG` (:433-435); `out` is
  intentionally not written, matching the header contract (`opcodes.h:190`).
- `pc >= len` → `PC_OOB`, `out` filled with `nextPc = pc` (:444-447). `len == 0`
  is handled because `pc >= 0` is always true then.
- `opcode >= 139` → `UNKNOWN_OPCODE`, `out` filled (:451-454).
- Fixed operand: `if ((size_t)n > len - 1u - pc)` (:493). Since `pc < len` was
  already established, `len - 1u - pc` is non-negative and cannot underflow.
  This correctly rejects the last-byte case and leaves `nextPc = pc+1+n <= len`.
- Variable path: `pc+1` is safe for `pc < len`; the walk immediately returns
  `TRUNCATED` if `pc+1 == len`.
- All five failure paths inside the variable branch return with `*out = instr`.

The only theoretical arithmetic hazard is `pc + 1 + n` at `SIZE_MAX`, unreachable
because `pc < len <= SIZE_MAX` and the `n > len-1-pc` test rejects it. No
practical overflow/OOB.

`nextPc` is valid (== `pc`) on the error paths, which is the documented "point at
the failing pc" behaviour, not a bogus continuation.

---

## Item 3 — `I_JTAB` record walk: bounded, terminating, self-relative table

**Verdict: P** for termination/bounds/record widths/self-relative base;
**P with a gap** for the out-of-line invariant (see correction 6).

`pcode_walk_jtab` (`opcodes.c:249-374`):

- Bounded: `at >= len` → `TRUNCATED` (:266-269); every record read is preceded
  by `at + width <= len` (:276-279). All reads in the switch stay inside
  `[at, at+width)` (`EQx` at +2/+3/+5, `RANGE`/`TABLE` through +9..+10).
- Terminating: all widths returned by `Pcode_JumpTabRecordBytes` are >= 1
  (`:198-214`), and `at = rec.nextAddr` advances each iteration; `JT_END`
  (width 1) breaks. No zero-width cycle, no infinite loop. Work is O(len).
- `JT_DEFAULT` (width -1) aborts as `UNPINNED_JUMP_TABLE` (:272-275) — it does
  not silently use the interpreter's 1-byte error advance.
- `JT_TABLE` body: `body = at + 9 + offset` (:335), i.e. the **address of the
  field at record+9** plus the signed 16-bit offset, which is exactly the
  claimed self-relative convention. Body is bounds-checked both ways:
  `body >= 0` and `body + entries*2 <= len`, plus `hi >= lo` (:330-340).
- `entries * 2` uses `int64_t` (:334, :336-337), so the byte-count multiply is
  not done in 32 bits.

Gap: validation is only vs absolute `[0,len)`. A `JT_TABLE` offset that lands the
body **inside its own record header or inside the record chain** (e.g. offset
`-9` → `body == at`) is accepted, although the README calls the body
"out-of-line" (`README.md:100-109`). That is not an OOB, but the stated
invariant is not enforced.

Theoretical only: `at + width` (:276), `body + entries*2` (:337, :344) are bare
`size_t`/`int64_t` adds; they can wrap only for `len` within 11 of `SIZE_MAX`.
Not reachable on real buffers; noted under correction 5.

---

## Item 4 — `I_CALLDAS` honestly flagged

**Verdict: P**, with a caller-obligation caveat.

- Table: 4 bytes citing `*[c_4]` (`opcodes.c:167`), matching the header's
  `[H]` size.
- `Pcode_DecodeOne` sets `PCODE_FLAG_UNIMPLEMENTED` (`opcodes.c:457-459`).
- `Pcode_IsImplemented(138)` returns 0; all other in-range opcodes return 1
  (`opcodes.c:396-403`).
- Header documents the no-case-138 status (`opcodes.h:31-34`, `:93-94`).

Caveat: `Pcode_DecodeOne` still returns `PCODE_DECODE_OK` with a normal 5-byte
`nextPc` for opcode 138. It is not "silent" only if callers check the flag; a
flag-oblivious linear scanner will treat it as a real instruction, which the
retail VM does not. A dedicated result code (or a documented hard requirement to
inspect flags) would close this.

---

## Item 5 — jump-target arithmetic overflow / OOB

**Verdict: P** for the normal path; theoretical unchecked wrap noted.

`Pcode_JumpTarget` (`opcodes.c:595-619`):

- Rejects non-branch opcodes and `operandBytes < 2` (:605-607).
- `field = pc + 1 + operandBytes - 2` (:608); for `I_JEQ..I_JGE` (ob=2) this is
  `pc+1`, for `I_DJNZ` (ob=3) `pc+2`, matching the header and README §4.
- OOB is caught: `field + 2 > len` → `OPERAND_OOB` (:609-611), and the resulting
  `target` is checked `0 <= target < len` → `PC_OOB` (:613-616). So a branch that
  lands outside the buffer is **caught**, not returned.
- `off` is sign-extended from `pcode_rd16` via `int16_t` (:612), and `target` is
  computed in `int64_t` (:613), so the usual 16-bit addition does not overflow.

Gap: `pc` is not validated (`pc < len`) before the field arithmetic. If a caller
passes `pc == SIZE_MAX` (which `Pcode_DecodeOne` would have rejected), `pc+1`
wraps to 0 and `field+2 <= len` can pass, aliasing `code[0]`. This is caller
misuse, not reachable through `DecodeOne`, but the public API does not defend it.

---

## Item 6 — "11607/3652/641 consecutive instructions, zero unknown"

**Verdict: R** (as stated).

- The three files contain **no test and no assertion** for the zero-unknown
  property. `README.md:138-148` shows a `make rpc` transcript whose lines say
  `no unknown opcode`; that is printed output, not an asserted invariant. The
  selftest is out of scope and cannot be cited as evidence here.
- The numbers do not match: the README reports `11607`, `3652`, and
  `1776` (`README.md:142-147`), never `641`. The claimed third figure is
  unsupported by the in-scope docs.
- `README.md:144` even reports `38669 rejected` in the exhaustive per-pc scan;
  that is expected for arbitrary positions, but it confirms the "zero unknown"
  claim applies only to the entry-point walks and needs an explicit
  entry-run assertion to be meaningful.

No in-scope evidence that a test asserts "unknown count == 0" rather than prints
it.

---

## Defects with file:line

1. **Arithmetic inconsistency (definite):** `opcodes.c:17` says the two sources
   "agree on 137 of 139 opcodes", but `README.md:36` says **136 of 139** and the
   three exceptions listed (`I_EXSE`, `I_JTAB`, `I_CALLDAS`) force **136**.
   `opcodes.c` is wrong by one.
2. **"two disagreements" wording:** `opcodes.h:25-26` says "the two
   disagreements", while the same block and `README.md:42-46` enumerate **three**
   exceptions. Clarify "2 disagreements among the 138 dispatched opcodes;
   3 exceptions over all 139 rows."
3. **Unsupported run count:** the claimed `641` (`README.md` equivalent absent;
   `README.md:142-147` gives `1776`). Either cite the source of `641` or drop it.
4. **No asserted zero-unknown check** in scope (`README.md:138-148`,
   `README.md:175-187` describe `make rpc` output, not an assertion).
5. **Theoretical unchecked adds:** `opcodes.c:276` (`at + width`), `:337`/`:344`
   (`body + entries*2`), and `:608` (`pc + 1 + operandBytes - 2` in
   `Pcode_JumpTarget`) can wrap for adversarial near-`SIZE_MAX` inputs, letting
   the subsequent `< len` test pass. `Pcode_JumpTarget` also never checks
   `pc < len`. Not reachable via `Pcode_DecodeOne`, but the API is public.
6. **Out-of-line invariant not enforced:** `opcodes.c:330-346` accepts a
   `JT_TABLE` body that overlaps the record header or record chain (e.g.
   `body < at + 11`); only absolute `[0,len)` bounds are checked, contradicting
   `README.md:100-109`'s "out-of-line" statement.
7. **Asymmetric range validation:** `JT_TABLE` rejects `hi < lo`
   (`opcodes.c:330-333`), but `JT_RANGE` (`opcodes.c:312-317`) does not, so a
   malformed range record is reported as `OK` with `lo > hi`.
8. **`I_CALLDAS` still decodes OK:** `opcodes.c:456-459,498-501` sets the flag
   but returns `PCODE_DECODE_OK`; a flag-ignoring consumer treats 138 as real.
9. **`Pcode_WalkJumpTable` writes `*endPcOut` on failure**
   (`opcodes.c:565-568`) using the partial walk. It is defined (the walk fills
   `w` on every failure path), but the header does not promise it; set only on
   `OK` or document the partial value.

---

## Numbered correction list

1. Change `opcodes.c:17` to "136 of 139 opcodes" (or "136 agree, 3 exceptions").
2. Reword `opcodes.h:25-26` and `README.md:38-40` to distinguish
   "2 disagreements among the 138 dispatched" from "3 exceptions over 139 rows".
3. Reconcile the `641` figure with `README.md:142-147` (`11607`, `3652`,
   `1776`); cite the run or remove `641`.
4. Add a real assertion for item 6: walking each entry-point run must fail if any
   decoded `opcode >= 139` / `name == NULL` (and ideally count unknown == 0),
   not merely print "no unknown opcode".
5. Validate `pc < len` in `Pcode_JumpTarget` and use overflow-checked adds for
   `pc+1+operandBytes` and the `at+width` / `body+entries*2` bounds checks (or
   reject when `len` is within 11 of `SIZE_MAX`).
6. In the `JT_TABLE` branch, additionally reject `body < at + 11` (and any body
   overlapping the record chain, `body < endPc`) to enforce the stated
   out-of-line invariant.
7. Apply the `hi >= lo` check to `JT_RANGE`, or document why a reversed range is
   not a decode error.
8. Either return a distinct result for `I_CALLDAS` or state in the header that
   callers must test `PCODE_FLAG_UNIMPLEMENTED` before executing/trusting 138.
9. Set `*endPcOut` only on `PCODE_DECODE_OK`, or document the partial-walk value
   written on failure at `opcodes.c:565-568`.
