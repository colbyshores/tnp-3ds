# Verification — ten added camera pcode prims + selftest

**Verifier model:** `deepseek-v4.1-flash high`
**Date:** 2026-12-08
**Subject:** the uncommitted additions to `src/engine/pcode/prims.c`,
`src/engine/pcode/prims.h`, and `src/engine/pcode/tests/prims_selftest.c` that
register and implement the camera service's ten missing primitives:

`copyFloatToInt`, `copyIntToFloat`, `cameraAngleAdjust`, `cameraAngleAdjust2`,
`angleToActor`, `dotProduct`, `crossProduct`, `findActor`, `spawnXYZ`,
`findNonThinkingVisible`.

**Verdict:** **PASS WITH FINDINGS** — all ten prims are registered with the
retail arities and reproduce the retail behavior exercised by the shipped camera
scripts. Two dormant, mismatched-tag conversion branches diverge from retail and
are encoded as passing tests (F1, F2); one systemic index-rounding difference
(F3), one floating-point association difference (F4), and two documentation
mis-statements (F5, F6) are recorded below. None changes camera behavior for the
shipped script call sites.

**Scope discipline.** This audit created exactly one file — this note. No
`src/`, `tools/`, Ghidra workspace, git object, or `/mnt/nas/Vaults` content was
modified. The working tree already contained unrelated modified/untracked
networking and HUD files; those were preserved and not reviewed here.

**Inputs.**
- Decomp: `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c` (read-only).
- Retail binary: `research/bin/tnp_z_extract/tnp.exe` (disassembled read-only).
- Script listings: `/tmp/kilo/camera/ALL_SCRIPTS.txt`, `ALL_DEFAULT.txt`.
- Prior note: `research/notes/verification/camera-pcode-service.md` (cameraCode /
  branching context), `research/notes/analysis/camera-pcode.md`.

## 1. Change scope and count arithmetic

`git diff --stat -- src/engine/pcode` reports `845 insertions(+), 3 deletions(-)`
across the three files. The only three deleted lines are selftest expectations in
`prims_selftest.c`:

```
-    CHECK(PcodePrims_Count() == 47, "Init registers exactly 47 built-ins");
-    CHECK(PcodePrims_FindByName("angleToActor") == NULL, "entity prim not registered");
-    CHECK(PcodePrims_Count() == 47, "Init is idempotent");
```

`prims.c` and `prims.h` are pure insertions; no existing prim body was edited.

Count reconciliation, generated from the tables at `HEAD` vs the working tree:

| table | HEAD | added | now |
|---|---|---|---|
| `k_builtins` (single) | 41 | +8 | 49 |
| `k_multi_builtins` (multi) | 6 | +2 | 8 |
| **total** | **47** | **+10** | **57** |

The 8 single additions are `copyFloatToInt`, `copyIntToFloat`,
`cameraAngleAdjust`, `cameraAngleAdjust2`, `angleToActor`, `dotProduct`,
`spawnXYZ`, `findNonThinkingVisible`; the 2 multi additions are `crossProduct`,
`findActor`. `47 + 10 = 57`, matching the new `PcodePrims_Count() == 57`
assertion. This is a count of **registered built-ins**, not addresses; no
address/ledger reconciliation applies to this lane.

## 2. Test evidence (all run)

| suite | command | result |
|---|---|---|
| prims | `make -f Makefile.prims check` | `406 checks, 0 failures` |
| prims ASan/UBSan | `make -f Makefile.prims asan` | `406 checks, 0 failures`, sanitizer clean |
| pcode opcodes | `make -C src/engine/pcode/tests check` | `139 opcodes`, `checks=10686 failures=0` |
| pcode values | (same) | `382 checks, 0 failures` |
| engine build | `make -C src/engine -j4` | links `tnp_engine` clean |
| boundary | `make -C src/engine boundary` | `PAL boundary OK` |
| headless | `./tnp_engine --frames 3` | 3 frames, `exit=0` |

The prims selftest covers registry semantics (count, find-by-name/identity,
duplicate/unknown refusal), the ten new prims' registration + arity, the
conversion/wrap values, `angleToActor` quadrants and zero-length, `dotProduct`,
`crossProduct` push order, `findActor` pool scan/cap, and the `spawnXYZ` /
`findNonThinkingVisible` provider seams. No real `.RPC` was bundled or scanned for
this lane.

## 3. Per-prim verification

Entity stride: `PC_ENTITY_SIZE_BYTES = 444 = 0x1bc` (`vm.h:50`), matching retail's
`0x37800 / 512 = 0x1bc` actor array; the selftest builds two-slot pools of that
stride.

- **`cameraAngleAdjust` (0x46ce90) / `cameraAngleAdjust2` (0x46cf20)** — wrap
  `[-pi/2, 3pi/2)` and `[-pi, pi)` respectively. Port loop and half-open bounds
  match; selftest checks `270deg -> -90deg` and `180deg -> -180deg` plus interior
  points. **Exact.**
- **`copyFloatToInt` (0x45a330)** — float-tag input: retail `fildl`-free path
  just pushes the float's raw word via `push_int` (0x455940 stores a raw dword);
  port returns `args[0].v.i`, i.e. the raw slot word. **Matches for the camera's
  float-tag `nat[1]` call (0x11617).** See F1 for the int-tag branch.
- **`copyIntToFloat` (0x45a370)** — int-tag input: retail `push_float` (0x455900
  `flds`/`fstps` round-trips the raw dword) → float slot keeps the int's bits;
  port returns the raw slot word. **Matches for the camera's int-tag state-word
  calls (0x11645/0x11cd1), giving a bit-exact float→int→float round trip with
  `copyFloatToInt`.** See F2 for the float-tag branch.
- **`angleToActor` (0x46cc60)** — resolves both indices, reads `+0x68/+0x6c`,
  `len = sqrt(dx^2+dy^2)`, `len >= 0.001` gate, `acos(dx/len)` folded to
  `[0,2pi)` when `dy < 0`. Port reproduces the branch structure and quadrant
  results; see F4 for precision/clamp notes.
- **`dotProduct` (0x45c080)** — six float args (ints widened numerically via
  `fildl`, matching `arg_as_float`), one float result. Values match on the
  selftest lattice vectors; see F4 for association.
- **`crossProduct` (0x45c110)** — pushes `z, y, x` of `u x v`, matching retail's
  three `push_float` calls. Port formulas: `a4*a0 - a3*a1` (z), `a3*a2 - a5*a0`
  (y), `a5*a1 - a4*a2` (x) — **correct and in retail order.** See F5 for the
  comment labels only.
- **`findActor` (0x44efc0)** — scans `0..selfPoolCount-1` on stride 444, active
  flag `0x80000000` at `+0x11c`, type words at `+0x54`/`+0x58`, no self
  exclusion, caps at `0x7e = 126` and pushes the count as int. All confirmed
  against the retail body and decomp. **Matches** for bound entities.
- **`spawnXYZ` (0x44e410)** — resolves spawner index + three coordinates, calls
  the host spawn seam with the level clock, returns the new index or `-1`; the
  seam is responsible for the spawner's `+0xa4` yaw, `+0x24` parent, and `+0x64`
  clock stamps (PD-P24). Provider-present path and `-1` fallbacks covered by the
  selftest.
- **`findNonThinkingVisible` (0x46b4d0)** — nine-argument order/types taken from
  the retail prologue: `self, maskA, maskB, minDist, maxDist, maxCount, hCone,
  vCone, pitchRef`; returns a count as int, through the visibility seam (PD-P25).
  Arg order/types verified; actor-grid/cone walk is correctly left to the seam.

Camera wiring evidence (`ALL_SCRIPTS.txt`): `cameraCode` is `nat[16]`
(`SCRIPTS.RPC`), with exactly one occurrence at `0x11552`; the literal at
`0x11554` branches to `0x115b4` in the camera service. Call-site arities match
the registered arities for all ten prims. No `cameraCode` string exists in the
decomp or unpacked configs, so the camera service is entered through the RPC
natural table, consistent with the prior `camera-pcode-service.md` note.

## 4. Findings

### F1 (P2, dormant) — `copyFloatToInt` int-tag branch is not retail

Retail 0x45a330, `tag != 2` path:

```
45a34f: mov  0x8(%esp),%eax
45a353: fildl (%eax)          ; int -> x87
45a355: fstps 0x8(%esp)       ; store (float)x bit pattern
45a359: mov  0x8(%esp),%ecx
45a35d: push %ecx
45a35e: call 0x455940         ; push_int(raw dword)
```

`push_int` (0x455940) stores its raw dword argument unchanged and sets tag 1. So
for an **int-tag** input `x`, retail returns the *bit pattern of `(float)x`*
tagged INT: e.g. `x = 706` → INT `0x44308000` (`1,144,029,184`), not `706`.
The port returns `x` (`ret->v.i = args[0].v.i`).

The prims.c comment (lines ~2211–2223) asserts "both branches reduce to copy the
raw slot bits" and "int->float->int round trip is identity"; that rationale
misreads the decompiler's `(int)(float)` rendering — the binary stores the
**float bits**, it does not convert back. The selftest line "copyFloatToInt(int)
is identity" therefore validates the port against itself, not retail.

Impact: the camera calls `copyFloatToInt(nat[1])` with a float-tag natural, which
hits the **matching** float branch. No shipped script exercises the int-tag
branch. Latent only. If a script ever passes an int, the bit result differs.

### F2 (P2, dormant) — `copyIntToFloat` float-tag branch rounds, port truncates

Retail 0x45a370, `tag == 2` path:

```
45a37d: flds (%ecx)
45a37f: call 0x43e510         ; FUN_0043e510: fistpll -> int, low dword in eax
45a384: push %eax
45a385: call 0x455900         ; push_float(raw dword)
```

`FUN_0043e510` begins with `fistpll 0x4f0f4c`, i.e. x87 convert-to-int using the
current rounding mode (nearest-even by default), **not** truncation. `push_float`
(0x455900) `flds`s the dword as a float and `fstps` stores it back, so it stores
the int **dword bits** into a float slot (it does not numerically widen). Net:
retail returns `bitcast_int(round_nearest(f))`; the port returns
`bitcast_int(trunc(f))`. For `f = 3.7`: retail slot bits `0x00000004`, port
`0x00000003` (both denormal, both nonsensical as floats, but bit-different).

The selftest "copyIntToFloat(float) truncates then reinterprets" asserts `3.0f`
bits; retail yields `4`. Again the test encodes the port's convention, not
retail. Impact: the camera calls `copyIntToFloat` on an int-tag state word, which
hits the **matching** int branch (bit-exact). No shipped fractional-float call
site. Latent only.

### F3 (P3, systemic) — index arguments truncate; retail rounds

`arg_as_index` truncates a float-tag argument toward zero. Retail's shared
index/conversion helper `FUN_0043e510` uses `fistpll` (round-to-nearest-even).
This affects every float-tag index argument, including the new prims' `findActor`
masks, `spawnXYZ` spawner index, `findNonThinkingVisible` self/masks/maxCount, and
`angleToActor` a/b, plus pre-existing index prims. All shipped camera call sites
pass integer-valued naturals/floats, for which truncation and rounding agree
exactly. Differs only for fractional index arguments, which no shipped script
passes. Latent, low risk.

### F4 (P3, benign) — floating-point precision in `dotProduct` and `angleToActor`

- `dotProduct`: the port accumulates `a0*a3 + a1*a4 + a2*a5` (left-assoc
  `(x+y)+z`). The retail x87 body accumulates the three products in a different
  association (the `faddp` order combines the `y`/`z` products first, then adds
  `x`). Results can differ by sub-ULP rounding for adversarial magnitudes; they
  are exact for the selftest lattice vectors and for normal camera geometry.
- `angleToActor`: the port uses `acosf` and clamps `dx/len` to `[-1, 1]`; retail
  uses the CRT double `acos` with no clamp, and gates on double `0.001` vs the
  port's `0.001f`. The clamp only changes the result in the rounding case where
  `|dx/len|` marginally exceeds 1 (retail would produce NaN, port saturates to
  `0`/`pi`); the threshold difference is ~1e-9. Both are safety deviations on
  degenerate geometry, not behavioral changes for the throwaway camera actor.

### F5 (P4, documentation) — `crossProduct` comment component labels swapped

The push formulas and push order (`z, y, x`) are correct and match retail, but
the inline comments mislabel push2 as `(x)` and push3 as `(y)` (they are `y` and
`x`), and the header bullet writes push1 as `az*by - ay*bx` when push1 is
`ax*by - ay*bx`. Code is unaffected; comments only.

### F6 (P4, documentation/test-validity) — conversion comments and tests state non-retail semantics

The prims.c header (lines ~123–124) and the `combine`/selftest expectations
describe `copyFloatToInt` as a pure raw copy and `copyIntToFloat` as
"truncation", neither of which is what 0x45a330/0x45a370 do on the mismatched-tag
branches (F1, F2). Recommend either (a) documenting these as explicit PD
deviations on the dormant branches, or (b) fixing the branches and the tests to
retail. Not a shipping blocker because the camera uses the matched, bit-exact
branches.

### Deliberate, disclosed deviations (not defects)

- PD-P22: `angleToActor` returns `0.0f` for unresolvable indices instead of
  reading a garbage entity slot. Safety only.
- PD-P23: `findActor` scans the bound pool rather than retail's fixed 512-slot
  array; the match set is identical for bound entities.
- PD-P24: `spawnXYZ` returns `-1` with no provider/non-numeric index; reads
  non-numeric coordinates as `0.0f`.
- PD-P25: `findNonThinkingVisible` returns `0` with no provider; non-numeric
  index/mask → `-1`/`0`.

These are guardrails against unbound-host reads, not behavior the shipped camera
scripts rely on.

## 5. Verdict

**PASS WITH FINDINGS.** The ten prims are correctly registered (47 → 57), match
the retail arities and the behavior the shipped camera service uses, and pass the
prims/pcode/engine/boundary/headless suites and the prims ASan/UBSan build. The
two real divergences (F1, F2) are confined to mismatched-tag conversion branches
the camera never takes; F3/F4 are sub-ULP or fractional-index edge cases; F5/F6
are comment/test-validity issues. No finding changes camera behavior.

## 6. Re-verification of F1/F2/F3 — 2026-12-08

**Verifier:** `deepseek-v4.1-flash` (`variant: high`). Read-only: no source edits, no Ghidra.

### What changed and whether it is correct

- **F1 (was P2, dormant) — FIXED.** `prim_copy_float_to_int` now does the retail
  `FUN_0045a330` shape: int-tag branch stores `(float)x` bits via
  `union{float f; int32_t i;}`, float-tag branch passes the raw slot bits through.
  Decompiled `FUN_0045a330` (`if (tag==2) push_float(*param_2) else
  push_float((float)*param_2)`) matches. Selftest asserts `copyFloatToInt(int)
  stores (float)x bits` (`f_as_i32(706.0f)`) and float-tag raw bits.
- **F2 (was P2, dormant) — FIXED.** `prim_copy_int_to_float` float-tag branch now
  uses `lrintf` (round-to-nearest, matching x87 `fistpll`/`d2i_x87` at `0x43e510`)
  with an `isnan`/`±2^31` guard yielding the 32-bit `INT_MIN` sentinel.
  Decompiled `FUN_0045a370` (`if (tag==2) push_float((int)ftol(x)) else
  push_float(raw_bits)`) matches. Selftest asserts `3.7f → 4` and the int-tag
  round trip preserves 706.
- **F3 (was P3, systemic) — FIXED.** `arg_as_index` float branch is now
  `(int)lrintf(f)` (was `(int)f` truncation), so every index prim
  (linkSubactor/findActor/spawnXYZ/angleToActor/findNonThinkingVisible/…)
  rounds like retail `FUN_0043e510`/`__ftol`. `linkSubactor` test now asserts
  `7.9f → 8`.

### Evidence run (2026-12-08, `-Wall -Wextra -Wno-unused-parameter`)

- `make -f Makefile.prims check` → `prims_selftest: 406 checks, 0 failures`.
- `make check` (opcodes + values) → pcode `checks=10686 failures=0`;
  `values_selftest: 382 checks, 0 failures`.
- `make` (engine) up to date; `make boundary` → `PAL boundary OK`;
  `./tnp_engine --frames 3` exits 0.

### Residual findings (documentation only — no behavior change)

- **F6 still open (P4).** The prims.c file header (`prims.c:123-124`) and the
  `prim_copy_int_to_float` doc block (`prims.c:2249-2253`) still call
  `copyFloatToInt` a "raw-slot bit cast to int" and `copyIntToFloat` a
  "float-truncate"/"TRUNCATED"; both now contradict the code (int⇒(float)bits;
  float⇒rounded). The `test_camera_prims` section comments
  (`prims_selftest.c:2276,2291`) repeat the stale wording although the individual
  CHECK labels are correct. Update before commit.
- **F2 nuance (dormant).** The float branch guards at 32-bit `2^31` where the
  decompiled `fistpll` forms a 64-bit value then truncates; for
  `f ∈ [2^32, 2^63)` the port's `INT_MIN` differs from retail's low dword.
  Unreachable from the camera (int state words only), not a shipped defect.

### Verdict

**PASS WITH FINDINGS (documentation).** F1/F2/F3 now match retail and are covered
by passing tests; remaining items are stale comments only.
