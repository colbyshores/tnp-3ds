# Verification: table square root (evidence/table_sqrt.patch)

Model: deepseek-v4.1-flash (litellm/deepseek-v4.1-flash)

Status: complete. File was created with this header before reading any evidence/source.
Scope: adversarial read-only review of evidence/table_sqrt.patch, evidence/sqrt_all.c,
evidence/tnp_decompiled.c (grep/selected ranges), src/engine/pcode/prims.c,
src/engine/pcode/prims_internal.h, src/engine/pcode/tests/prims_selftest.c, and
evidence/SCRIPTS.RPC via evidence/rpc_dis. No build/test binary was run (would create
additional files); numeric checks were done independently in Python with IEEE float32
conversion and the decompiled arithmetic.

---

## Findings

### F1 (MEDIUM) Pcode_TableSqrt is not 0x46d100 for zero/negative/infinity/NaN
`src/engine/pcode/prims.c:895-896` (also `evidence/table_sqrt.patch:15-16`).

The port branches on `if (!(x > 0.0f))` and returns `0.0f` for zero and `sqrtf(x)` for
negative/NaN. The original raw helper 0x46d100 has no such branch; it always indexes the
table and adds the shifted exponent (`evidence/tnp_decompiled.c:96114-96120`).
Concrete input/output comparison (I built the table as 0x46d090 specifies and evaluated
both expressions in float32):

| input bits | value | original 0x46d100 | Pcode_TableSqrt |
|---|---|---|---|
| `00000000` | +0.0 | `1fb504f3` = 7.66646695e-20 | `00000000` = 0.0 |
| `80000000` | -0.0 | `5fb504f3` = 2.60876352e+19 | `00000000` = 0.0 |
| `bf800000` | -1.0 | `ff800000` = -inf | NaN |
| `c0800000` | -4.0 | `00000000` = 0.0 | NaN |
| `7f800000` | +inf | `5f800000` = 2^64 (1.84467441e19) | `7f800000` = +inf |
| `ff800000` | -inf | `1f800000` = 5.42101086e-20 | NaN |
| `7fc00000` | qNaN | `5f9cc471` = 2.2592556e19 | NaN |

For the script primitive 0x45a640, zero is special-cased before the call
(`evidence/tnp_decompiled.c:81065-81068`), so sqrt(0) matches the port's 0.0. However,
0x45a640 does not reject negative/inf/NaN; it passes them to 0x46d100 and returns the
values above. The comment at `src/engine/pcode/prims.c:906-907` calls negative
"undefined in retail", but on this target the original arithmetic is deterministic and
the port's NaN is a behavioural difference.

More importantly, the other three original callers (F2) call 0x46d100 directly with a
squared distance and do not have the 0x45a640 zero check. For them, input 0.0 produces
7.666e-20 in retail versus 0.0 from Pcode_TableSqrt; the downstream divisions would be
by zero/NaN instead of by a tiny nonzero value. Those callers are not ported today, so
this is latent rather than a current script-sqrt failure, but the exported helper in
`src/engine/pcode/prims_internal.h:25-26` says it is the 0x46d100 root and would be
reused in exactly that way. Suggested fix if faithfulness to 0x46d100 is intended: keep
the zero/negative special-casing in `prim_sqrt` (the 0x45a640 wrapper), not in
`Pcode_TableSqrt`, or make TableSqrt implement the raw bit arithmetic for all inputs.

### F2 (LOW) Denormal inputs differ from the original
`src/engine/pcode/prims.c:897-900` (`evidence/table_sqrt.patch:17-20`);
`evidence/sqrt_all.c:9` itself reports 508 denormal differences.

After masking the low 16 bits, a subnormal can become zero or a different subnormal,
whereas the original table arithmetic produces a different tiny value. Concrete inputs:
`0x00010000` (9.18355e-41): original `1fb5b99e` = 7.69635596e-20, port `1e3504f3` =
9.58308369e-21. `0x007f0000` (1.16631e-38): original `1fff7fe0` = 1.08208252e-19,
port `1ffeff7f` = 1.07995867e-19. `0x00008000`: original 7.66646695e-20, port 0.0.
This does not affect normal positive values; it contradicts any blanket claim that the
port reproduces 0x46d100 for all finite positive floats.

### F3 (LOW) Evidence coverage is overstated; special signs/values are untested
`evidence/sqrt_all.c:9` loops `h=1; h<0x7f80`, i.e. positive finite high halves only.
Actual count is 32,639 high halves x 4 = 130,556 inputs, not 65,280 high halves
(32,512 are positive normals, 127 are denormal high halves; 130,048 normal inputs).
Both functions depend only on the upper 16 bits, so sampling four low-16 values is
sufficient *for each tested high half*, but the program omits:
- `h=0` high half (zero and the 65,536 subnormals whose high half is 0);
- all negative-sign high halves (0x8000..0xff7f);
- infinity/NaN high halves (0x7f80..0x7fff and 0xff80..0xffff).
Thus "0 differences for normal numbers" is true only for the positive-normal subset
(which is the intended gameplay domain), not for every bit pattern.

### F4 (LOW) Stale summary comment still says libm, not the LUT
`src/engine/pcode/prims.c:24` still reads `sqrt ... sqrt (libm, not the LUT) -> float`,
contradicting the new implementation at `src/engine/pcode/prims.c:891-920`. Documentation
only; no runtime effect.

### F5 (LOW) Three other 0x46d100 callers are not ported
`src/engine/pcode/prims.c:2689-2735` (k_builtins) registers only `sqrt`; grep over
`src/` finds no `leadTarget`, `leadTargetShotGun`, or `checkClearShotGun` implementation
or registration. The original registers/binds all four (`evidence/tnp_decompiled.c:81854,
81877-81879`). Thus the port does not use the table root in three of the four retail
callers because those primitives are absent; only `prim_sqrt` uses it. This is an
existing coverage gap, not caused by this patch, but it means the patch does not give
table-root parity for all original call sites.

---

## Answers to the four questions

### 1. Fidelity of orig(), port(), and coverage in evidence/sqrt_all.c

- `orig()` (`evidence/sqrt_all.c:7`) is a faithful transcription of 0x46d100
  (`evidence/tnp_decompiled.c:96114-96120`) for 32-bit two's-complement arithmetic:
  `s = p + 0xc0800000`, index = `(((p & 0x7fffff) | (s & 0x800000)) >> 16) & 0xff`,
  `t = (int32_t)(s & 0xff000000) >> 1`, result `tab[index] + t + 0x3f800000` modulo
  2^32. Precedence matches the decompiled expression (`+` before `&` before `|`; cast
  then `>> 1`). Caveat: signed right shift of a negative `int32_t` is
  implementation-defined in C11; on the x86/GCC target it is arithmetic, matching the
  decompiled `(int) >> 1`. If compiled on a compiler with logical signed shift, `orig()`
  would differ on negative-high-byte `s` cases.
- Table initialization (`evidence/sqrt_all.c:8`) matches 0x46d090
  (`evidence/tnp_decompiled.c:96086-96106`): 128 entries from high half `0x3f80+i`,
  128 from `0x4000+i`, each `(float)sqrt(value)` mantissa bits `& 0x7fffff`. Using
  `(float)sqrt((double)f)` instead of a float sqrt gives the same mantissas for these
  256 table arguments (and the 0-difference normal run exercises every table index).
  Address mapping matches: first half at `0x6d3f00`, second at `0x6d4100`.
- `port()` (`evidence/sqrt_all.c:5`) is semantically identical to `Pcode_TableSqrt`
  (`src/engine/pcode/prims.c:891-901`): same `!(x > 0.0f)` branch, same zero result,
  same `sqrtf` fallback, same `0xffff0000` mask, same final `sqrtf`.
- Coverage: both functions truly ignore the low 16 bits (for `orig()`, the addend has
  low 16 bits zero and the index/t calculation only uses bits 16..31), so four lower
  halves are sufficient per upper half. But the test covers only positive finite
  `h=1..0x7f7f`; it does not cover `h=0`, negative sign, infinity, or NaN. For positive
  normals the coverage is complete modulo low16; it is not "every case" overall (F3).

### 2. The four callers and port usage

Original xrefs from `evidence/tnp_decompiled.c`:
- `0x45a640` at `81070` -> registered `"sqrt"` (`81854`); arity 1. Port has `prim_sqrt`
  at `src/engine/pcode/prims.c:909-921`, registered at `2696`, and it calls
  `Pcode_TableSqrt` at `920`.
- `0x45c2f0` at `82780` -> registered `"leadTarget"` (`81877`), arity 2
  (`research/notes/names/scripting.csv:162`).
- `0x45c4b0` at `82881` -> registered `"leadTargetShotGun"` (`81878`), arity 7
  (`scripting.csv:163`).
- `0x45c700` at `82976` -> registered `"checkClearShotGun"` (`81879`), arity 7
  (`scripting.csv:39`).

The port uses the table root in `sqrt` only. `leadTarget`, `leadTargetShotGun`, and
`checkClearShotGun` are not implemented or registered in the port (no matches in
`src/`; k_builtins at `prims.c:2689-2735`), so it does not use the table root in those
three. `Pcode_TableSqrt` has no callers besides `prim_sqrt` (`grep` over `src/`: only
declaration `prims_internal.h:26`, definition `prims.c:891`, call `prims.c:920`).
Other `sqrtf` sites in `prims.c:2430` (angleToActor) and `prims.c:2492` (normalize),
plus `prims_query.c`/`prims_player.c`, correspond to non-table CRT `SQRT` uses in the
decompiled original (e.g. `FUN_0045bee0`/normalize at `tnp_decompiled.c:82443-82480`);
the decompiled file has only two direct table references (0x6d3f00/0x6d4100 at
`96096/96117`) and only four 0x46d100 callers, so no other original pcode place should
use the table root.

### 3. Zero, negative, infinity, NaN, and shipped scripts

Original 0x46d100 vs port values are in F1. Summary for the script primitive 0x45a640:
- Zero (+0/-0): original checks `fVar1 == 0.0` and pushes 0.0 (`81065-81068`); port
  returns 0.0. Match. (Raw 0x46d100 does not match, as F1 shows.)
- Negative: original calls 0x46d100 and produces deterministic weird values, e.g. -1 ->
  -inf, -4 -> 0.0; port returns NaN from `sqrtf`. Difference.
- +inf: original returns 2^64 (`0x5f800000`); port returns +inf. Difference.
- -inf: original returns 5.42e-20 (`0x1f800000`); port returns NaN. Difference.
- NaN (qNaN `0x7fc00000`): original returns 2.259e19 (`0x5f9cc471`); port returns NaN.
  Difference.

Can shipped SCRIPTS.RPC pass them? I scanned all 49 `prim:sqrt` call sites with
`evidence/rpc_dis SCRIPTS.RPC -all`:
- Zero: yes in principle at the many vector-length call sites (`dx*dx + dy*dy...`),
  e.g. `PlayerControl @0x78c5`, `CreatureThrow @0x15c5`, `WallShakeThink @0x13862`, when
  components coincide. Original script wrapper and port both return 0, so no divergence.
  `River_RockStart` explicitly guards `local10 <= 0` before its two sqrt calls
  (`0x41190-0x41191`, `0x41261-0x41262`).
- Negative: practically all call sites are sums of squares (nonnegative); the only
  non-sum call is `SpawnWallShake @0x137c7`, which takes actor field `0x3a`. Its callers
  shown in SCRIPTS.RPC set that field to positive literals 500 (`ILabs_CryoTankExplode
  @0x42dd2`) or 10000 (`Zoo_PlayerTrainControl @0x3f73c`, `Zoo_AITrainControl @0x3fa55`);
  no negative literal found. Whether level data or other code can make field `0x3a`
  negative was not established (unverified).
- Infinity/NaN: no literal inf/NaN exists at the 49 call sites; they could arise only
  from prior arithmetic overflow/NaN propagating into the sum-of-squares operands or
  field `0x3a`. I did not prove no shipped path can overflow/NaN (unverified), but normal
  finite game values cannot reach infinity by squaring unless magnitudes exceed about
  1.8e19.

### 4. Would the selftest fail with the exact root?

Yes. Computed float32 values:
- `tests/prims_selftest.c:595-597`: input 4835751.0f (`0x4a93934e`) masks to
  `0x4a930000` = 4816896.0; table-root result is 2194.7429199 (check expects
  2194.7428f +/- 1e-3; passes by 0.00012). Exact dot root sqrt(4835751) is
  2199.0341797f, which differs by 4.2913 > 1e-3 -> FAIL.
- `tests/prims_selftest.c:598-600`: input 1.0e-3f (`0x3a83126f`) masks to `0x3a830000`
  = 0.0009994506836; table-root result is 0.03161409125 (check expects 0.0316141f
  +/- 1e-6; passes by 7.45e-9). Exact root is 0.03162277490f, differing by
  8.676e-6 > 1e-6 -> FAIL.
The old checks (0, 9, 16) have zero low mantissa bits and pass with either root.

---

## Checked and found right

- `Pcode_TableSqrt` positive-normal expression (`prims.c:897-900`) implements the same
  operation as 0x46d100/0x46d090 for all positive normals: clearing the low 16 bits
  leaves the top 7 mantissa bits and exponent, and `sqrtf` reproduces the table lookup
  plus exponent shift. Confirmed by the 0-difference normal run in `sqrt_all.c`
  (positive normals, 130,048 samples modulo low16).
- `orig()` table mapping and arithmetic match the decompiled original as described in
  Q1; `port()` matches `Pcode_TableSqrt` exactly.
- `prim_sqrt` argument handling (`prims.c:909-921`) keeps the existing arity/type error
  behaviour and float return tag; string arg still returns `PCODE_PRIM_ERR_ARG`
  (`prims_selftest.c:601-603`).
- The selftest is genuinely discriminating for the table root vs exact libm root
  (Q4), and the new expected values match the port's arithmetic within tolerances.
- `Pcode_TableSqrt` is used nowhere else in the port; other pcode `sqrtf` calls are not
  original 0x46d100 callers.
- `prims_internal.h:25-26` declaration is consistent with the definition and includes
  are present (`prims.c:188` includes string.h for memcpy; math.h for sqrtf).

## Resolution (author, after the audit)

A first audit of this change ran into its time limit without a result and is not counted.

| Finding | Result |
|---|---|
| F1 to F3 zero, negative, infinite, NaN, denormal | No change, now said at the function: the same bit for bit for every normal number above 0 (130048 inputs, 0 differ). The script primitive handles 0 as the original does. |
| F4 old comment | **Fixed**. |
| F5 `leadTarget`, `leadTargetShotGun`, `checkClearShotGun` | Not in the port. The shipped scripts name them and never call them. |
