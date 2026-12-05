# Verification — `src/engine/camera` follow-camera position port

**Verifier model:** `deepseek-v4.1-flash high` (litellm/deepseek-v4.1-flash, variant high)
**Date:** 2026-12-05
**Subject (untracked):** `src/engine/camera/camera.h`, `camera.c`, `tests/camera_test.c`, `tests/Makefile`
**Verdict:** **FAIL** — the port is clean and its build/test suite is green, but two of the stated verification criteria are false: the module **is** compiled and linked into `tnp_engine`, and the headline "faithful asymmetry" (service integrates Z) is **not** what the bytecode does. Two claimed audit corrections (L1, L2) are not discriminated by any test. The remaining position math is correct.

**Method / inputs.** Re-read `research/notes/analysis/camera-pcode.md` and `research/notes/verification/camera-pcode.md`; independently walked the shipping service listing `/tmp/kilo/camera/CUP.txt` (`CameraUpdatePosition`, body `0x11520..0x11cdd`); built and ran the module's tests; ran fault-injection mutations; inspected the engine build and symbol table. `tnp_decompiled.c` was not present, so no decompiler cross-check was possible (same limitation as the prior audit).

**Evidence notation.** `0xADDR` = pcode instruction in `CUP.txt`. `camera.h:N` / `camera.c:N` / `camera_test.c:N` = line numbers. Severity: **High** = stated criterion or headline false; **Moderate** = claim/coverage wrong enough to mislead integration; **Low** = citation/disclosure error with no effect on the pinned arithmetic.

---

## 1. Findings

| # | Sev. | Location | Finding | Decisive evidence |
|---|---|---|---|---|
| **F1** | **High** | `camera.h:11-14`; subject premise "not wired" | The module **is** compiled and linked into `tnp_engine`. The source-level claim "no entity/scene/engine dependency" is true, but the build-level claim that it is standalone/unwired is false. | `src/engine/Makefile` builds `SRCS := $(wildcard */*.c)`; `OBJS` contains `camera/camera.o`. `make -n -B` emits `cc ... -c camera/camera.c -o camera/camera.o` and links `camera/camera.o` into `tnp_engine`. `nm tnp_engine` shows `0000000000011725 T Camera_Follow` and `00000000000116e3 t cam_clamp`. See §2. |
| **F2** | **High** | `camera.h:60-68`; `camera.c:78` | The "FAITHFUL ASYMMETRY (V)" claim is false: the service **does not** integrate Z in the non-snap case. `self[28]` is written only on the two snap branches; the non-snap paths leave it untouched. The note's §4.2 agrees; only §7's port recipe (`cam.z += vz*dt`) folds the engine's integration. The header admits the service/engine interaction "is not characterised" (line 66-68) — which is incompatible with grading it **V** and with "reproduces exactly that service-side math" (line 13). | `0x11be4` stores `newz` in `local[5]`. The only `self[28]` stores in the service are `0x11bf5` and `0x11c06`, both inside the snap branches; non-snap jumps `0x11bfa` and `0x11c0b` skip them. `camera.c:78` adds a non-snap `cam->pos.z = newz`. See §3. |
| **F3** | Moderate | `camera_test.c`; audit L1 | Audit correction L1 ("XY velocity is copied unconditionally, outside the `local3&8` position gate") is **not** protected by any test. Mutating the snap block to write bogus velocities leaves the suite at **39 checks, 0 failures**. | `mk_target` hardcodes `t.vel.* = 0` (`camera_test.c:58`), so the copy is untestable; no test inspects `cam.vel.x/.y` after an XY snap. Mutation result §4. |
| **F4** | Moderate | `camera_test.c:188-189`; audit L2 | Audit correction L2 ("Z snap is strict `>`/`<`") is **not** protected. Mutating the port to `>=`/`<=` leaves the suite at **39 checks, 0 failures**. The explanatory comment is also mathematically wrong (see F7). | Mutation result §4. The only XY threshold test (`camera_test.c:254-258`) does exercise strictness, but the Z strictness is untested. |
| **F5** | Low | `camera.h:48-50` | The pitch→`adj` selection is misclassified as part of the unresolved view bridge (§6.1). It is pinned by the verified note in §3 (`0x1169c-0x116be`: `member[42] < 0 → adj = -64`). Exposing `adj` as an input is defensible; the stated reason is not. | Note §3; `0x1169c-0x116be`. |
| **F6** | Low | `camera.h:30-31` | Constant source addresses are off: 384 is pushed at `0x1167a` (not `0x11672`); 256 at `0x1168a` (not `0x11686`). `0x11672` is an immediate byte of the 128 push; `0x11686` is the `BAND`. | Listing `0x11668-0x1168f`. |
| **F7** | Low | `camera_test.c:188-189` | Comment says an exact landing "is not representable for rate 5 (needs dt=0.2 exactly)". The cited case is slew-clamped, and exact landings are constructible (e.g. `cam.z=200`, `target.z=0`, `dt=0.2` → `desired=384`, `dropped=5*184*0.2=184` exactly → `newz=384.0`), where strict vs non-strict snap diverge. | Arithmetic; see §4. |
| **F8** | Low | `camera.h:13`, `:60` | "reproduces exactly that service-side math" and "FAITHFUL ASYMMETRY (V)" overstate what the code does relative to the bytecode; the disclosures elsewhere (`:66-68`) partly contradict the headline. Folded into F2. | §3. |

**Positive results (not findings).**
- The position arithmetic matches the bytecode except `camera.c:78`: desired XY = target XY verbatim (`0x11a56-0x11a60`), floor pad 128 clamp (`0x11a94-0x11ab3`), sentinel `min(...,999999)` (`0x11ba8-0x11bb1`), Z rate 5 / slew `{1200,2400}` with `momentumMax/2` (`0x11b8f-0x11b98`), strict Z snap (`0x11be6-0x11c09`), XY rate 7.5 (`0x11c7f-0x11c94`), XY snap `d < 2*radius` (`0x11c30-0x11c37`), unconditional XY velocity copy (L1), and sign conventions all check out.
- Standalone object undefined symbols are exactly `atan2f`, `cosf`, `sinf`, `sqrtf`; no PAL/engine imports, no data symbols, no `malloc`.
- `make boundary` prints `PAL boundary OK`.
- Test suite: **39 checks, 0 failures**.
- Formula-level mutations are caught for floor removal (3 failures), XY slew removal (3), and XY snap `<=` (4).

---

## 2. F1 reproduction — the module is in the shipping engine

```sh
cd src/engine
make -n -B | grep 'camera/camera.c'
# cc -std=c11 -Wall -Wextra ... -c camera/camera.c -o camera/camera.o
# ... engine link line ... camera/camera.o ... -o tnp_engine
make            # "Nothing to be done for 'all'" — camera.o already linked
nm tnp_engine | grep Camera_Follow
# 0000000000011725 T Camera_Follow
ls -la --time-style=full-iso tnp_engine camera/camera.c camera/camera.o
# camera.c 00:53:43 → camera.o 00:54:23 → tnp_engine 00:56:25
```

The engine Makefile was not edited; the wildcard `$(wildcard */*.c)` picked it up. So "no existing engine files were changed" is true, but "not wired / not compiled into the engine" is false. If the module was meant to stay out of the engine until reviewed, it must live outside the wildcard or be explicitly excluded.

---

## 3. F2 reproduction — service does not integrate non-snap Z

Bytecode trace of the Z spring (`CUP.txt`):

```
11be4: DPLF 47 05   ; newz -> local[5]
11be6: EXSF 38 1f   ; self[31] (vz)
11be9: JGE  0x11bfd ; vz >= 0
11bec: EXLF 2e 05   ; newz
11bee: EXLF 2e 0c   ; local[12] (desiredZ)
11bf0: JGE  0x11bfa ; newz >= desired -> no snap
11bf3: EXLF 2e 0c
11bf5: DPSF 51 1c   ; self[28] = desired   <-- only on snap
11bf7: PUSHZ
11bf8: DPSF 51 1f   ; self[31] = 0
11bfa: JMP  0x11c0b ; non-snap: self[28] untouched
11bfd: EXLF 2e 05
11bff: EXLF 2e 0c
11c01: JLE  0x11c0b ; newz <= desired -> no snap
11c04: EXLF 2e 0c
11c06: DPSF 51 1c   ; self[28] = desired   <-- only on snap
11c08: PUSHZ
11c09: DPSF 51 1f   ; self[31] = 0
11c0b: ...          ; XY section
```

There is **no** `self[28] = local[5]` anywhere. The service predicts `newz` only to decide the snap; the engine's physics integrator advances `self[28]` from `self[31]` (note line 149: "the service sets its velocity ... and the engine integrates position").

The port (`camera.c:66-78`) sets `cam->vel.z = vz`, computes `newz`, snaps on the strict conditions, and then adds:

```c
} else {
    cam->pos.z = newz;   /* camera.c:78 — not in the service */
}
```

Consequence: the returned state is a hybrid — Z is already post-engine, XY is pre-engine. Under the header's caller contract the final Z may match, but if the module is dropped into the engine's uniform integrator (F1 shows it already is linked), Z is integrated twice. The note's §7 recipe `cam.z += vz*dt` is the source of this; §4.2 and the bytecode do not support it. Grade it **PORT/§7**, not **V**, and either drop the non-snap write or make the caller contract explicit that Z must not be re-integrated.

---

## 4. Test / mutation matrix

Baseline: `cd src/engine/camera/tests && make clean && make test` → **39 checks, 0 failures**.

Mutations applied in `/tmp/kilo/cam_mut` against a copy of `camera.c`:

| Mutation | Result | Caught? |
|---|---|---|
| Strict Z snap `>`/`<` → `>=`/`<=` (L2) | 39 checks, 0 failures | **No** (F4) |
| Snap block writes bogus `vel.x/y` (L1) | 39 checks, 0 failures | **No** (F3) |
| Remove non-snap `cam->pos.z = newz` (faithful service) | 39 checks, **2 failures**: "Z spring converges toward 384", "undershoot integrates (no snap): got 0 want 60" | Yes — the suite *requires* the non-bytecode write (F2) |
| Remove XY slew clamp | 3 failures | Yes |
| XY snap `d < 2r` → `d <= 2r` | 4 failures | Yes |
| Remove floor clamp | 3 failures | Yes |

The two failing checks under the faithful-service mutation are exactly the tests that codify the added Z integration, so the suite enforces the divergence rather than detecting it. To close F3/F4: assert `cam.vel` after an XY snap with a **nonzero** `target.vel`, and add a Z case with an exact representable landing (e.g. `z=200`, `dt=0.2`, desired 384) that distinguishes strict from non-strict.

---

## 5. Boundary results

```sh
make boundary                         # PAL boundary OK
nm -u camera/camera.o                 # atan2f cosf sinf sqrtf
nm camera/camera.o                    # T Camera_Follow, t cam_clamp; no data
```

Source-level boundary is clean. The build-level boundary is not (F1): the object is in `tnp_engine`, and the engine links `-lSDL2 -lSDL2_mixer -lm`. Because `Camera_Follow` is a global `T`, it is reachable from engine code.

---

## 6. Residual disclosures — accurate vs. misstated

Accurately disclosed:
- `momentumMax` input (nat[12] default not pinned).
- `local3 & 8` gate on the XY position snap and the `local3 & 8` gate on the level-angle branch are not modelled.
- §4.1 desired-Z "hold" conditional not modelled (flags `0x800`/`8` unresolved).
- View-angle / look-down plumbing out of scope.
- Sentinel, strict snap, and L1 velocity copy are called out (but see F3/F4 for test coverage).

Misstated:
- "pitch→adj belongs to the unresolved view bridge" — it is pinned in §3 (F5).
- "service integrates Z (V)" and "reproduces exactly" — contradicted by `0x11be6-0x11c09` (F2/F8).
- Constant addresses 384/256 (F6).
- The exact-landing comment (F7).

---

## 7. Recommendation

1. Decide whether the module is intended to be in the engine. If not, move it out of `src/engine/*/` or exclude `camera/camera.c` from `OBJS`; if yes, drop the "standalone/unwired" premise and review it as engine code.
2. Remove `camera.c:78` or re-document the module as "service + Z engine integration" and make the caller contract forbid a second Z integration. This is the only arithmetic divergence from the bytecode.
3. Add the two missing tests (nonzero `target.vel` snap; exact-landing Z strictness) so L1/L2 are actually protected.
4. Fix the §3/§6.1 misclassification and the two source addresses.
5. Re-run this audit after the changes; the rest of the port can then be accepted.

---

## 8. Re-verification — 2026-12-05 (after F1–F4 fixes)

**Verifier model:** `deepseek-v4.1-flash high` (litellm/deepseek-v4.1-flash, variant high)
**Subject:** updated `src/engine/camera/` (`camera.c` 01:02, `camera.h`, `tests/camera_test.c`, `tests/Makefile`)
**Verdict:** **PASS WITH FINDINGS** — the code-level F2/F3/F4 defects are fixed and the port now matches the bytecode; one Moderate documentation defect (the public header still describes the old Z integration) and two Low citation/test-comment defects remain.

### 8.1 Requested checks

| Check | Result | Evidence |
|---|---|---|
| (a) service-vs-integrator semantics match bytecode; no double integration | **PASS (code); FAIL (header)** | `camera.c:66-77` sets `cam->vel.z`, computes `newz`, and writes `cam->pos.z` only at lines 73/76 (the two snap branches); there is no non-snap position write. The test `step()` integrates `pos.z += vel.z*dt` only after `Camera_Follow`. Reintroducing the non-snap write fails 3 checks. **But** `camera.h:12, 61-62, 168-174, 186` still document the old `cam.pos.z += vz*dt` algorithm (R1). |
| (b) snap branches write position and zero velocity exactly | **PASS** | `camera.c:72-77`: both branches do `cam->pos.z = desiredZ; cam->vel.z = 0.0f;`, matching `0x11bf3-0x11bf9` / `0x11c04-0x11c09`. Removing the position write fails 8 checks; removing the zeroing fails 10. |
| (c) new tests are discriminating | **PASS (L1 / non-snap); FAIL (L2 strict)** | Non-snap-write mutation → 3 failures; XY target-velocity zeroing → 2 failures (`XY snap copies target vx/vy (ungated)`). Z strict→inclusive mutation → **44 checks, 0 failures** (R3). |
| (d) no callers in engine | **PASS** | `grep -rnE '\bCamera_Follow\b|#include.*camera\.h' src/engine` finds nothing outside `src/engine/camera/`; `nm tnp_engine` still shows `T Camera_Follow` (linked, uncalled). Header now discloses "compiled by the engine wildcard but has no callers yet" (line 12-13). |
| (e) remaining misgrades | **FOUND** | R1 (header contract), R2 (constant citations), R3 (Z-strictness test gap and stale comment). |

### 8.2 Findings

**R1 — Moderate — `camera.h:12, 61-62, 168-174, 186`. The public contract still describes the old algorithm.**

The code is fixed, but the header still says:
- line 12: "the recovered service writes the camera's velocity and (for Z only) integrates its position, and the engine integrates the rest";
- lines 61-62: "The recovered service integrates Z position directly (self.z += vz*dt, snap) at §4.2";
- line 168: "Z spring (rate 5, dt-integrated, snap on reach)";
- line 171: "cam.pos.z += vz * dt";
- lines 172-173: snap conditions phrased on the post-integration `cam.pos.z` (the code tests `newz`);
- line 186: "dt == 0 leaves the position unchanged (Z integration is scaled by dt...)".

This is the exact F2 misstatement, now contradicted by the implementation and by the bytecode (`self[28]` stored only at `0x11bf5`/`0x11c06`). A caller following the header would double-integrate Z (the module leaves `pos.z` unchanged; the header says the module integrates). **Fix the header before any caller uses it as the contract:** the service computes `newz` only for the snap test, writes `pos.z` only on snap, and the caller/engine integrates `pos.z += vel.z*dt` otherwise. Restate "FAITHFUL ASYMMETRY" as the real asymmetry (Z reach-snap zeroes velocity; XY proximity-snap copies target velocity), not "service integrates Z".

**R2 — Low — `camera.h:90-91`, `:33`. Preset citations still partly wrong.**

- `CAMERA_HEIGHT_384` comment says `0x11672`; the float 384 is pushed at `0x1167a` (the `0x01000000` flag test is `0x11671`).
- `CAMERA_HEIGHT_256` comment says `0x11686`; the float 256 is pushed at `0x1168a` (the `0x00004000` flag test is `0x11683`).
- The range at line 33 (`0x1167a-0x1168a`) covers 384/256 but omits 128 at `0x11668`.

`CAMERA_HEIGHT_128` (`0x11668`) is correct.

**R3 — Low — `camera_test.c:197-198`. Z strictness is still untested and the comment is false.**

The claimed "fixed point where vz=0 (not observable)" comment is **not** in the tree; lines 197-198 still say the exact landing "is not representable for rate 5 (needs dt=0.2 exactly)". That is false, and the "not observable" framing is false. `cam.z=200`, `target.z=0`, `H=384`, `dt=0.2` gives `desired=384`, `vz=920`, and `newz=200+920*0.2` which compares `== 384.0f` (verified in both variants). Under the current strict test, `Camera_Follow` leaves `pos.z=200` and `vel.z=920`; under `>=`/`<=` it writes `pos.z=384` and zeroes `vel.z`. Both are observable in a bare `Camera_Follow` call (no `step()`), so a non-brittle discriminating test is:

```c
/* c.pos.z=200, target.pos.z=0, H=384, dt=0.2 -> newz == 384 exactly */
Camera_Follow(&c, &t, &p);
check_exact(c.pos.z, 200.0f, "exact landing does not snap (strict >)");
check_exact(c.vel.z, 920.0f, "exact landing keeps vz (strict >)");
```

The inclusive mutation currently passes 44/0, so audit L2's strictness is unprotected.

### 8.3 Mutation matrix (updated tree)

| Mutation | Result | Caught? |
|---|---|---|
| Reintroduce non-snap `cam->pos.z = newz` | 44 checks, 3 failures | Yes |
| Remove `cam->pos.z = desiredZ` on snap | 44 checks, 8 failures | Yes |
| Remove `cam->vel.z = 0.0f` on snap | 44 checks, 10 failures | Yes |
| Zero the XY target-velocity copy | 44 checks, 2 failures | Yes |
| Z strict `>`/`<` → `>=`/`<=` | 44 checks, 0 failures | **No (R3)** |

Baseline: `44 checks, 0 failures`.

### 8.4 Build / boundary / callers

```
cd src/engine && make boundary      # engine-object undefined symbols: / PAL boundary OK
nm tnp_engine | grep Camera_Follow  # 0000000000011725 T Camera_Follow
# no Camera_Follow call or camera.h include outside src/engine/camera/
```

`tnp_engine` (01:02:44) is newer than `camera.o` (01:02:44) and `camera.c` (01:02:18), so the linked binary contains the updated module.

### 8.5 Disposition of the earlier findings

- **F1:** resolved as a disclosure — header now says compiled by the wildcard, no callers; verified by grep and `nm`.
- **F2:** **resolved in code** (`camera.c` no longer writes non-snap `pos.z`; snap branches match `0x11bf5`/`0x11c06`); **not resolved in the header** (R1).
- **F3:** resolved — the `(7,-3)` XY-snap test now discriminates the velocity copy (mutation fails 2 checks).
- **F4:** partially resolved — over/under snap tests retained, but Z strictness still untested (R3).
- **F5:** resolved — pitch→adj is now stated as V-pinned, caller-supplied because the pitch source is in the view bridge.
- **F6:** partially resolved — range updated, per-constant citations still off (R2).
- **F7:** not applied — the false "not representable" comment remains (R3).

**Bottom line:** the position port now matches the bytecode and does not double-integrate Z when used with the tested `step()` contract. Ship-blocking work is limited to fixing the header contract (R1); R2/R3 are cheap follow-ups.

---

## 9. Re-verification after R1–R3 fixes (2026-12-05)

**Verifier model:** `deepseek-v4.1-flash high` (litellm/deepseek-v4.1-flash, variant high)
**Scope:** confirm R1–R3 landed and no new stale claim was introduced. Read-only; only this section appended.

- **R1 — RESOLVED.** `camera.h` now describes Z as velocity-only with position writes only on the snap branches. The algorithm block uses `newz` for the snap test and states `(non-snap: caller integrates cam.pos.z += vz*dt)`. `dt == 0` text corrected to `(newz == pos, so no snap)`. Header no longer claims the service integrates Z directly; `FAITHFUL ASYMMETRY` wording matches `0x11bf5`/`0x11c06`.
- **R2 — RESOLVED.** Citations now read 384 at `0x1167a` and 256 at `0x1168a`; the preset line covers `{384,256,128}` at `0x1167a-0x1168a` with the 128 push at `0x11668`.
- **R3 — PARTIALLY RESOLVED.** The strict-equality case is present and correct: `cam.z=200`, desired 384, `dt=0.2` asserts `pos.z=200` and `vel.z=920` (inclusive would snap to 384/0). However, the claimed removal did **not** happen: `tests/camera_test.c:197-198` still says "That exact landing is not representable for rate 5 (needs dt=0.2 exactly)". That statement is now directly contradicted by the test in the same file and remains a stale/false comment.

**Checks run:** `make test` in a `/tmp` copy → **46 checks, 0 failures**; `make boundary` in `src/engine` → `PAL boundary OK`. No new stale claims found beyond the lingering `camera_test.c:197-198` note.

**Verdict: PASS WITH FINDINGS.** R1 and R2 are fully resolved; R3's test is correct but its false comment was not removed. Recommended: delete/replace the `197-198` note (or point it at the new equality test). Not ship-blocking, but the file currently contradicts itself.
