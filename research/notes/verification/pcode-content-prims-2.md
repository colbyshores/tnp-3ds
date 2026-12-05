# Adversarial verification — pcode content prims, slice 2

**Auditor:** adversarial verifier (`litellm/deepseek-v4.1-flash`, `variant: high`), read-only.
**Date:** 2026-12-05.
**Subject:** coordinator-authored `findActorNamed`, `findAllActorsNamed`, `moveActor`, their
registrations, the `I_CALLAS` clamp + alternate-self path, and the accompanying tests.
**Scope read:** `src/engine/pcode/prims.c` (prims + registrations), `src/engine/pcode/tests/prims_selftest.c`
(named-query / move block), `src/engine/pcode/vm.c` (CALLAS region, `vm_enter_frame`/`vm_leave_frame`,
`PcodeVm_SetSelf`, member-clamp comments), plus `engine_frame.c`/`scene.c` for the follow-camera claim and
`entity.h`/`prims.h` for the grid seam.
**Authority:** `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c` at `findActorNamed` 72320-72362,
`findAllActorsNamed` 72363-72410, `moveActor` 97467-97510, `FUN_00401560` 259-295, and the `I_CALLAS`
case 0x89 block ~81104-81182 (only the ranges needed for these claims).
**Method:** decomp body vs C body, checking direction (who saves what), boundary (`<`/`<=`/`0x1ff`),
tag values, and lifetime. No writes outside this file; no git; no vault/Ghidra; no `make -C src/engine`.

## Commands run

```
make -C src/engine/pcode/tests -f Makefile.prims && ./prims_selftest
    -> prims_selftest: 333 checks, 0 failures
make -C src/engine/pcode/tests -f Makefile.vm && ./vm_selftest
    -> pcode vm: 1253 checks, 0 failures; VM SELFTEST PASS
make -C src/engine/world/tests -f Makefile.world check
    -> world_selftest: 268 checks, 0 failures; world_motiontest PASS;
       world_script_selftest: 13 checks, 0 failures; PASS
```

`Makefile.prims` reported "Nothing to be done for 'all'"; the binary mtime (18:20:28) is newer than both
`prims.c` (18:20:19) and `prims_selftest.c` (18:20:27), so the run used current sources.

## Verdict

**PASS WITH FINDINGS.** The three prims match retail for the normal numeric-argument path, the `I_CALLAS`
clamp and caller-self save/restore order are correct, and all three required suites pass. No blocking
defect in the COMPANY path. The findings below are one latent save/restore memory-safety hole (V1,
not observable on the production `SetSelf` path today) and several low-severity fidelity/robustness gaps,
mostly around non-numeric argument tags and thin test coverage.

---

## Findings

### V1 — [Medium, latent] `I_CALLAS` does not save/restore `selfPoolCount`
`PcodeFrame` carries `selfEntity`, `selfPoolBase`, `selfIndex` but **not** `selfPoolCount`
(`vm.h:148-154`; saved at `vm.c:859-863`, restored at `vm.c:895-897`). `PcodeVm_SetSelf` always sets
`selfPoolCount = PC_ENTITY_MAX_SLOTS` (512) (`vm.c:1683`), while the `SetSelfEntity` shim forces
`selfPoolCount = 1` (`vm.c:1695`). A `CALLAS` into a shim-bound caller therefore leaves
`selfPoolCount = 512` after `I_RET` restores only the three frame fields.
Consequence: subsequent `findActorNamed`/`findAllActorsNamed` scan 512 slots over what may be a
one-slot pool → out-of-bounds read. Not observable on the production path (`world.c:108` uses
`PcodeVm_SetSelf`, count 512), so this is latent, not a live regression. It is exactly the
save/restore completeness the slice claims to guarantee, so it should either save `selfPoolCount` in
`PcodeFrame` or have `vm_leave_frame` recompute it from `selfEntity`/`selfPoolBase`.

### V2 — [Low] `moveActor` ignores `arg_as_float` failure → uninitialized origin
`prims.c:2151-2154` declares `float o[3];` then `(void)arg_as_float(...)`. `arg_as_float`
(`prims.c:581-586`) succeeds only for `PCV_INT`/`PCV_FLOAT`; for `PCV_ENTITY`/`PCV_STRING`/`PCV_CODE`
it returns nonzero and leaves `o[i]` uninitialized, which is then `memcpy`'d into +0x68/6c/70.
Retail's `PC_Prim_moveActor` (decomp 97467-97510) has an `else` branch for **every** non-float tag that
does `(float)(int)param_2[i]`, i.e. it interprets the raw 32-bit slot as int. Divergence + UB read of
uninitialized stack. Reachable only if a script passes a non-numeric coordinate; low impact.

### V3 — [Low] named-find arg uses `arg_as_index`'s non-numeric mapping
`findActorNamed`/`findAllActorsNamed` do `(void)arg_as_index(&args[0], &name)` with `name = -1`
(`prims.c:2065,2071,2094,2099`). `arg_as_index` maps any non-{int,float} tag to `-1`
(`prims.c:613-614`). Retail's decomp does `if (tag==2) FloatToInteger else iVar1 = *param_2`, i.e. a
non-float argument is read as a raw signed int, not `-1`. Only non-numeric name arguments diverge;
normal int/float ids match. The `argc != 1` guard is stricter than retail (retail has no arity check)
but faults safely.

### V4 — [Low] `moveActor` out-of-range index is silently dropped
`prims.c:2148-2150` returns `PCODE_PRIM_OK` (no write) when `idx < 0 || idx >= selfPoolCount`.
Retail `FUN_00401560` (decomp 259-295) computes `DAT_005245d0 + param_1*0x1bc` with **no** bounds
check and would write out of bounds for a bad index. The port is safer, but this is a behavioural
divergence and should be recorded; it is not noted in the function comment.

### V5 — [Low] `moveActor` skips the actor-grid seam and mislabels the gap
Retail `FUN_00401560` calls `Actor_GridUnlink` (when live) and `Actor_GridLink` unconditionally
(decomp 272, 293). The port has a grid seam (`PcodePrims_SetActorGridProvider`,
`g_actor_grid_fn`, `prims.c:326-334`) used by `linkActor`/`unlinkActor`, but `moveActor` never calls it.
Today this is harmless: no engine caller installs the provider (only `prims.c`/`prims.h` and the tests
reference it), and both `findActorsInRange` and `findActorsInRangeNoGrid` dispatch to the same linear
scan (`prims.c:2228-2229`), so no in-tree query reads the grid. The comment (`prims.c:2130-2134`)
calls the omitted effects "world/renderer"; the grid is an entity-lane spatial index, so the disclosure
is directionally right but imprecise. If the provider is ever wired, this omission becomes observable.

### V6 — [Info] pool scan bound is `selfPoolCount`, not retail's fixed `0x200`
Both named finders loop `i < vm->selfPoolCount` (`prims.c:2074,2102`). Retail scans a fixed 0..511
(`findActorNamed` breaks after `0x1ff < i`; `findAllActorsNamed` loops `while (iVar3 < 0x200)`).
Equivalent under `PcodeVm_SetSelf` (count 512), but the `SetSelfEntity` shim sets count 1, so the shim
scans one slot where retail scans 512. The comments say "scan the pool" without disclosing the shim
difference. (V1 is the return-trip hazard of the same field.)

### V7 — [Low] Test coverage is thinner than the checks imply
The new block (`prims_selftest.c:2107-2149`) genuinely can fail (`CHECK` increments `failures`; `main`
returns nonzero), but it exercises only the happy path:
- `findActorNamed`: one live non-self match and one miss. It does **not** distinguish the live-bit or
  self-exclusion filters — entity 0 is live and self, and the searched id is 7, so removing either
  filter still returns entity 1. Searching id 0 (entity 0 is self with name 0) would test
  self-exclusion; it is absent. Multiple matches and float args are untested.
- `findAllActorsNamed`: one match only. No multi-match ordering, zero-match (count 0), self-exclusion,
  or stack-overflow case.
- `moveActor`: float coordinates only; no int→float coercion, no camera-branch (`+0x11c & 0x4000000`),
  no out-of-range index, no preservation of unrelated `+0x11c`/`+0x120` bits.
- `I_CALLAS`: `vm_selftest.c:2505-2540` verifies callee sees ALT and caller is restored, and
  `2544-2557` the no-pool fault, but there is **no** test that an out-of-range alt index (e.g. 512,
  -1) clamps to 0, and none that `selfPoolCount` is restored (V1). The member clamp is tested
  (`vm_selftest.c:3523`), not the CALLAS clamp.

### V8 — [Info] stale doc comments / minor overstatement
`PcodeFrame`'s `selfEntity`/`selfPoolBase` comments still say "NULL this stage" (`vm.h:151-152`)
although the fields are now live. `prims.c:2060`/`2090` describe the scans as retail-equivalent without
the `selfPoolCount` caveat.

---

## Verified against retail

- **findActorNamed body** (`prims.c:2062-2088` vs decomp 72320-72362):
  - live bit `+0x11c & 0x80000000` — match.
  - self exclusion via `i == vm->selfIndex` == retail `iVar3 != DAT_006d4a64` — match.
  - name equality against `+0x1c` int — match.
  - pushes the index tagged 5 (`PCV_ENTITY`), miss pushes `-1` tagged 5 — match (single-`ret` prim is
    pushed by `vm_call_prim`, `vm.c:985-986`, equivalent to retail's raw push).
  - scans 0..511 under `PcodeVm_SetSelf` — match.
- **findAllActorsNamed body** (`prims.c:2092-2128` vs decomp 72363-72410):
  - same live/self/name filters — match.
  - pushes every match tagged 5, then the count **also tagged 5** — confirmed in decomp; port comment
    labels it a retail quirk and reproduces it (`prims.c:2120-2123`) — match.
  - stack pushes are bounds-checked via `PcodeVm_Push` (safer than retail's unchecked fixed stack).
- **moveActor** (`prims.c:2135-2162` vs decomp 97467-97510 + `FUN_00401560` 259-295):
  - entity arg float→int / int — match via `arg_as_index`.
  - writes origin `+0x68/6c/70` as three floats — match.
  - sets `+0x11c` bit `0x08000000` (OR, preserving other bits) — match.
  - clears `+0x120` bit `0x20000` (`& 0xfffdffff`) — match.
- **Disclosed gaps are real and, for the camera, safe:** retail also calls `Actor_GridUnlink/Link` and,
  when old `+0x11c` bit 26 is set, moves the camera entity (copy origin, `+0x11c |= 0x08000000`,
  z += 256) (decomp 259-295). The port's follow camera does **not** read a camera entity; it reads the
  player entity's origin/angles each frame (`engine_frame.c:283-305`) and derives the eye with
  `Scene_FollowCamera` (`scene.c:147`). So skipping the camera-entity update does not detach the
  port's camera. The grid gap is safe only because the grid provider is unwired (V5).
- **I_CALLAS clamp** (`vm.c:2349-2351` vs decomp ~81105-81109): retail
  `if ((int)uVar15 < 0 || 0x1ff < (int)uVar15) uVar15 = 0;` → the port's
  `altIndex < 0 || altIndex >= PC_ENTITY_MAX_SLOTS (512) → 0` is exactly equivalent. Matches the
  member-op clamp posture.
- **I_CALLAS order** (`vm.c:2352-2360` vs decomp 81180-81182): retail saves caller self to the
  saved-self stack then sets `DAT_006d4a64 = clamped index`; the port calls `vm_enter_frame` (which
  saves `selfIndex` into the callee frame) **before** `PcodeVm_SetSelf`, and `vm_leave_frame`
  restores `selfIndex`/`entityPoolBase`/`selfEntity`. Direction and ordering are correct. `I_RET`
  restoring the caller is exercised by `test_callas_alt_self`.
- **Prim-path alt-self discard** (`vm.c:2337-2343`): retail discards the popped index before the
  native call (`LAB_00458597` overwrites it); port discards too — match.
- **Registrations** (`prims.c:2212-2213,2231`): `findActorNamed` arity 1 single, `moveActor` arity 4
  single, `findAllActorsNamed` arity 1 multi — match the retail shapes (one value vs N+count).

## Not verified

- The reported **3-frame COMPANY run "logs no unregistered prims" and ~32 ms/frame** was not
  re-run (the brief forbids `make -C src/engine`, and the engine binary was not executed here). That
  measurement is taken on trust from the prior run.
- `player_spawn` / the rc=6 type fault were not reproduced; not in this slice.
- Live camera/grid behaviour under a moveActor call with the camera bit set was reasoned from source,
  not observed at runtime.
- Non-finite float coercion (`arg_as_index` guards NaN/out-of-int-range to `-1`) was not compared
  against retail's raw `FloatToInteger` garbage behaviour; the guard is intentional and safe.

## Overstated

- `prims.c:2130-2134` presents the omitted effects as complete ("world/renderer effects ... documented
  port gaps") while omitting that (a) the grid is an entity-lane spatial index and (b) the grid seam is
  currently unwired, so "safe today" is an in-tree property, not an architectural one.
- The named-finder comments imply a full retail pool scan without noting the `selfPoolCount` bound and
  its shim difference (V6, V1).
- The all-green test lines above should be read as "the asserted cases pass", not "the retail filters
  are covered": the self-exclusion and camera-branch code paths are untested (V7).

---

## Pcode named/move fixes re-verification

**Re-auditor:** adversarial verifier (`litellm/deepseek-v4.1-flash`, `variant: high`), read-only.
**Date:** 2026-12-05.
**Re-read:** only the changed regions — `vm.h` `PcodeFrame` (148-155), `vm.c` `vm_enter_frame`/`vm_leave_frame`
(859-900), `I_CALLAS` (2324-2372), `PcodeVm_SetSelf` (1669-1698); `prims.c` `arg_raw_int` +
finders + `moveActor` (2060-2185); the new assertions in `prims_selftest.c` (2107-2163).
**Method:** direction/boundary/lifetime re-check plus the four requested new-defect probes.

### Commands run

```
make -C src/engine                                  -> Nothing to be done for 'all'
                                                       (vm.o 18:38:21.687 and prims.o 18:38:21.582 are
                                                        newer than vm.c/prims.c 18:38:21.19/.20 — fresh)
make -C src/engine/pcode/tests -f Makefile.prims && ./prims_selftest
                                                    -> prims_selftest: 337 checks, 0 failures
make -C src/engine/pcode/tests -f Makefile.vm && ./vm_selftest
                                                    -> pcode vm: 1253 checks, 0 failures; PASS
make -C src/engine/world/tests -f Makefile.world check
                                                    -> world_selftest 268/0; motiontest PASS;
                                                       world_script_selftest 13/0; PASS
make -C src/engine boundary                         -> "PAL boundary OK"
```

### Status of the original findings

| ID | Status | Re-verification |
|----|--------|-----------------|
| V1 | **Resolved** | `PcodeFrame.selfPoolCount` added (`vm.h:154`), saved at `vm.c:862`, restored at `vm.c:899`. `I_CALLAS` clamps against the current count (`vm.c:2352-2353`), and after `PcodeVm_SetSelf` the caller count is re-imposed when `poolCount > 0` (`vm.c:2362-2369`). The shim count=1 can no longer be widened to 512 by a call. |
| V2 | **Resolved** | `o[3] = {0,0,0}` (`prims.c:2149`), so a failed `arg_as_float` no longer writes uninitialized stack. Int coords still coerce (test `prims_selftest.c:2155-2159`). |
| V3 | **Resolved** | New `arg_raw_int` (`prims.c:2063-2066`): float→int, else `a->v.i` (raw dword for int/entity/code). Finders use it (`2077`, `2105`); matches retail's `if (tag==2) FloatToInteger else *param_2` for the tags these prims actually receive. |
| V4 | **Accepted** | Out-of-range `moveActor` still returns `PCODE_PRIM_OK` without writing (`prims.c:2159-2160`); retail writes unchecked. Safer port choice, taken as accepted. |
| V5 | **Resolved** | `moveActor` comment now names the **ENTITY actor grid** and the **separate camera-entity** lane, and "not-yet-modelled" lanes rather than "world/renderer" (`prims.c:2130-2137`). Camera safety claim still holds: `engine_frame.c:283-305` reads the player entity directly. |
| V6 | **Still Info** | Scan bound is still `selfPoolCount` (`prims.c:2083,2111`). With the V1 fix this is now deliberate and safe (shim count is preserved and the CALLAS alt index is clamped into it), not a hazard. |
| V7 | **Partially resolved** | Added self-exclusion (`prims_selftest.c:2121-2125`), zero-match (`2136-2139`), and int-coordinate (`2155-2159`) assertions; 337 checks pass. Still absent: a multi-match `findAllActorsNamed` case and any `I_CALLAS` out-of-range-clamp / `selfPoolCount`-restore regression test (see V9). |
| V8 | **Resolved** | `PcodeFrame` field comments are now `"at CALL"` descriptions; no "NULL this stage" (`vm.h:151-154`). |

### New-defect probes (as requested)

- **Frame count restore on every RET — no defect.** `vm_enter_frame` snapshots the count per frame
  (`862`) and `vm_leave_frame` restores it per frame (`899`); ordinary CALLs save/restore the same value
  they already hold, so the added field is inert unless the callee changes self. No in-tree prim calls
  `PcodeVm_SetSelf` on the running VM (`world_script.c:63` binds a *separate* `nested` VM; `world.c:108`
  binds before execution), so a deliberate in-frame top-level rebind cannot be clobbered. Direction is
  correct.
- **`CALLAS` with `selfPoolCount == 0` / unbound — no reachable defect.** `entityPoolBase == NULL` faults
  before the clamp (`vm.c:2345-2348`). With a non-NULL pool the only reachable counts are 512
  (`PcodeVm_SetSelf`) or 1 (`SetSelfEntity`); count 0 implies a NULL pool. The `poolCount > 0` guard only
  avoids a 0→512 write in an unreachable state. No path exposes 512 slots over a 1-slot pool.
- **Nested call counts — correct by inspection.** Save happens in the callee frame before `SetSelf`;
  each RET restores that frame's count, so nesting N deep unwinds N saved counts in LIFO order. (Reasoned;
  no direct test — V9.)
- **Clamp interaction — correct.** Effective bound is `min(512, selfPoolCount)`: count 512 → 0..511
  valid (retail-equivalent); count 1 → only 0 valid, everything else (including 512) clamps to 0, then
  the count is re-imposed to 1. Matches the member-op posture and cannot widen the shim.

### Residual findings

- **V9 — [Info] V1 has no regression test.** `vm_selftest.c` still has no case that binds via
  `SetSelfEntity` (count 1), runs an in-range or clamped `CALLAS`, returns, and asserts `selfPoolCount`
  is restored; nor a direct `CALLAS` alt-index 512/−1 → 0 assertion. The fix is correct by inspection
  but unprotected against regression.
- **V10 — [Info] `arg_raw_int` float→int cast is unguarded** (`prims.c:2065`): `(int)a->v.f` is UB for
  NaN/out-of-int-range. On the x86 build this lowers to `cvttss2si` (0x80000000), mirroring retail's
  `CRT_FloatToInteger`; intentionally raw, not a blocker.
- **V11 — [Info] Non-numeric coordinate tags now write 0.0** (`moveActor` leaves `o[]=0`) where retail's
  `else` branch converts the raw dword to float. Safe, but still a fidelity divergence for
  `PCV_ENTITY`/`PCV_STRING`/`PCV_CODE` coordinates; nonsensical input only.
- **V12 — [Info] `arg_raw_int` on `PCV_STRING` reads `a->v.i` from a union whose live member is `v.s`**
  (implementation-defined pointer-bits read, truncated to int). Retail reads the 32-bit slot directly.
  Irrelevant to these prims' real argument types.
- **V13 — [Info] Test nit:** the `+0x11c`/`+0x120` bit assertion (`prims_selftest.c:2160-2161`) reads the
  snapshot taken before the int-coordinate call (`2151-2152`); the bits are already correct from the
  float call, so the assertion still holds, but it does not re-read after the int path.

### Re-verification verdict

**PASS WITH INFO.** V1-V3, V5, V8 are correctly fixed; V4 is accepted as documented; V6 is now
intentional and safe. The four requested new-defect probes (per-RET count restore, count-0/unbound
CALLAS, nested counts, clamp interaction) found no defect. All required builds/tests and the boundary
check are green (engine objects fresh; prims 337/0; vm 1253/0; world 268+13/0; boundary OK). Residual
items are informational only, chiefly that the V1 fix lacks a regression test (V9).
