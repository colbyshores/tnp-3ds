# Verification — look-down pitch / view-angle bridge (camera tilt + slew)

**Verifier model:** `litellm/deepseek-v4.1-flash` (variant `high`)
**Date:** 2026-12-05
**Subject (workspace, uncommitted):** `src/engine/camera/camera.c`, `src/engine/camera/camera.h`,
`src/engine/camera/tests/camera_test.c`, `src/engine/engine_frame.c`.
**Cross-checked against:** `research/notes/analysis/camera.md`, `camera-pcode.md`,
`research/notes/verification/camera-wiring.md`, `camera-position.md`,
`research/notes/analysis/projection.md`, and the read-only decomp export
`~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c` (no Ghidra, no writes to it).
**Verdict:** **PASS WITH FINDINGS** — the code compiles clean, the unit suite is 67/67, the
engine boundary is intact, and a headless 3-frame run exits 0 with the position and the
rendered pitch unchanged. Functionally the change is a **no-op today** (default tilt 25 →
port pitch −65 = the pre-existing `Scene_FollowCamera` calibration). The defect is in the
**evidence, not the arithmetic**: the "§6.1 BRIDGE TRACED / pinned" framing is not supported,
the two selectors it cites are the wrong quantities (input/command state, not player-pitch
sign; `DAT_004ed450`, not the `CameraTilt` cvar), the proportional slew is the native
*debug-rig* law (the shipping path is COPY_ONLY), and **every** decomp line citation in the
change is wrong — several of them reverting a fix already recorded in `camera-wiring.md` F6.
If the acceptance criterion is "the claims must be accurate", this is a FAIL; if it is "ships
without a functional/visual/position regression", it is PASS WITH FINDINGS as stated.

**Method.** Read the four changed files and their diffs; read the exported decompilation
read-only and re-derived the view forward from `R_BeginWorldFrame`; walked the
`CL_UpdateConsolePlayerCamera` control flow and the `DAT_004ed444`/`DAT_004ed450` writers;
re-derived the port's `Scene_Camera` forward and the `tilt−90` mapping; ran the camera unit
suite, a compile of both changed units with the engine flags, the `make boundary` check, and
a headless `--frames 3 --trace-player` run. The only file created or modified is this note.

---

## 0. Direct answers to the audit questions

1. **Retail pitch flow / convention.** For the **native debug rig** the flow is real, but it is
   *input-driven*, not pitch-sign-driven: base `DAT_004ed450 ∈ {0,25}` (looktoggle) plus
   `{+7,0,−10}` selected by `DAT_004ed444 = {aimup, aimcenter, aimdown}`, converted to
   radians, slewed **proportionally** at π/2 into `DAT_004ed44c`, written to the client record
   `pfVar9[4]` (+0x10) **only when `iVar1+0x1c & 4`**, then copied to the view pitch
   `DAT_006b811c`. The convention the change states — `forward_z = −cos(pitch)` from
   straight-down, `port_pitch_deg = tilt_deg − 90` — **is correct** (re-derived below, §2).
   But this whole block is **not the shipping path**: it is skipped when
   `_DAT_006e958c == 0 || _DAT_006e8d0c != 0` (decomp 19245 `goto LAB_004152a5`), and the
   shipping path is COPY_ONLY (`19311–19317`). So "reproduces the retail pitch flow" holds
   only for the native rig, only ignoring the outer gate, and only if the write gate is set.
2. **Does it reproduce look-down, or is it a no-op? Is it honest?** It does **not** reproduce
   look-down in any new sense. The port has no live pitch source (`angles[1]` is never
   modified by input; only yaw is), so tilt holds at 25 → port pitch −65, which is exactly
   what `Scene_FollowCamera` already produced. The `+7/−10` branch is dead. The change is
   honest about *that* ("no visual change", "no-live-pitch case", residual (b)), but it is
   **not** honest about the evidence: it upgrades a previously-labelled "empirical
   calibration" into "traced/pinned" when the entity→client-record hop (§6.1) is still open.
3. **Preset `+7/0/−10`, slew semantics, tests.** The preset values are the pcode-pinned ones
   (`camera-pcode.md` §3) and the proportional slew reproduces `FUN_00414ff0` byte-for-byte.
   But the *selector* the change documents (player pitch sign on `DAT_004ed444`) is the
   **pcode** rule, not `FUN_00414ff0`'s (which selects by aim command / analog look axis).
   The tests discriminate the sign branches and proportional-vs-constant-rate **for the
   implemented helper**, but they cannot validate the retail attribution because they encode
   the same assumption (see §3, H1).
4. **Position regression.** None. The change adds only pitch state; the position spring,
   cache, and integrator are untouched. Runtime camera origin is still `player.z + 384`
   (§5). No regression observed.
5. **Tests / build / boundary / runtime.** All pass: 67/67 unit checks, both changed units
   compile with `-Wall -Wextra` and no warnings, `make boundary` → `PAL boundary OK`,
   `--frames 3 --trace-player` → exit 0 with `tilt_deg 25 view_pitch_deg -65` on every frame.

---

## 1. Findings

Severity: **High** = stated criterion/headline false or materially misattributed; **Moderate**
= claim/coverage wrong enough to mislead integration; **Low** = citation/disclosure error with
no effect on the shipped arithmetic.

| # | Sev | Location | Finding |
|---|-----|----------|---------|
| **H1** | **High** | `camera.c:102-119`, `camera.h:126-129`, `engine_frame.c:29-31,234-243` | **Selector conflation.** `Camera_LookDownTiltDeg` selects `+7/0/−10` by **player entity pitch sign** (`a[1]`, `+0xa8`) and documents that as `FUN_00414ff0`'s "pitch-sign mode `DAT_004ed444`". But `DAT_004ed444` is written by **aim up / aim down / aim center** command bits (`decomp 52451/52458/52465`) and by the **analog look axis** with thresholds (`52512/52517/52522`), i.e. **look-input direction**, not the player's current pitch. `camera.md` §3/§4 says so explicitly ("aimup/aimcenter/aimdown"). The `+7/−10 by target pitch sign` rule is the **pcode** camera (`camera-pcode.md` §3, `0x1169c–0x116be`), not this native function. The arithmetic is pcode-correct; the cited mechanism is the wrong one. |
| **H2** | **High** | `camera.c:104`, `camera.h:128-130,231`, `engine_frame.c:29` | **`DAT_004ed450` is not `CameraTilt`.** `52484/52489` set `DAT_004ed450` to `0` or `0x19 = 25` from the **look-toggle input bits**, and `52489` is a hardcoded literal, not a cvar read. `CameraTilt` is `DAT_006bc6a0` (default 25, clamp [0,25], no native reader — `camera.md` §5/§6). The change calls `DAT_004ed450` "the CameraTilt value"; `camera.h:129-131` itself correctly calls `CameraTilt` the pcode cvar. The 25 values coincide; the identities do not. |
| **H3** | **High** | `camera.h:25-34,226-253`, `engine_frame.c:27-49` | **"§6.1 BRIDGE TRACED / pinned" is unsupported.** The tilt+slew block is **gated**: `19245` skips to `LAB_004152a5` unless `_DAT_006e958c != 0 && _DAT_006e8d0c == 0`; the native write `pfVar9[4] = DAT_004ed44c` (`19309`) additionally requires `iVar1+0x1c & 4` (`19303`). Shipping (`cl_ClientSideCamera == 0`) is COPY_ONLY (`19311–19317`): `DAT_006b811c = pfVar9[4]`, and the writer of `pfVar9[4]` is precisely the untraced entity→client-record hop. Applying the tilt unconditionally (`engine_frame.c:642`) reuses the native **debug-rig** view path, not the shipping one. `camera-pcode.md` §6.1/§7 explicitly gate wiring on resolving that hop; the old header called −65 "an empirical calibration, not a pcode-pinned view pitch" and the new text contradicts that without closing §6.1. |
| **H4** | **High** | `camera.c:102-104,121-123`, `camera.h:231-241`, `engine_frame.c:27-44` | **All decomp line citations are wrong, and this regresses `camera-wiring.md` F6.** Actual export: `FUN_00414ff0` starts **19198** (not 19119); mode/tilt **19255–19266** (not 19167–19179); slew **19268–19277** (not 19180–19189); `pfVar9[4]` write **19309** (not 19221); `DAT_006b811c` copy **19316**, yaw **19317** (not 19228/19229); the cited range `19119–19231` does not even contain the write/handoff. `R_BeginWorldFrame` fsin/fcos is **120092–120093** (not 115796). `FUN_0046f1b0` body **100981**, per-axis slew **101019–101073** (not 97714–97735). The cited ranges land on unrelated code: 19167–19189 = `P_RemovePlayerByIndex`, 97714–97735 = `PC_Prim_findVisibleActorsAtPitch`, 115796 = the `pddweap.txt` loader. `camera-wiring.md` F6 had already corrected the handoff to `19315–19317` / `100972`. |
| **H5** | **Moderate** | `camera.c:121-140`, `camera.h:138-141`, `engine_frame.c:163-165` | **Slew-law caveat.** `Camera_AngleSlew` faithfully matches `FUN_00414ff0` (`fVar5=(target−current)*1.5707964; fVar4=fVar5*dt+current;` snap on cross, `19268–19277`). But the shipping-relevant entity-angle slew `FUN_0046f1b0` is **constant velocity per axis** (`sign*dt*rate`, `101019–101073`), not proportional. If §6.1 lands with view pitch = entity `+0xa8`, the shipping law is constant-rate and this port would be using the native-debug law. Unobservable today (target constant), but the header's "the view uses this proportional slew" is a choice, not a demonstrated shipping law. |
| **L1** | **Low** | `camera.h:243-249`; `camera.md` §5 | **Convention is right; `camera.md` §5 is wrong.** `R_BeginWorldFrame` (`120092–120113`) applies pitch to the y–z plane (`d4=−sin, d8=cos`) with `w = −R2`, giving `forward_z = −cos(pitch)`; matching the port's `forward_z = sin(port_pitch)` yields `port_pitch = tilt − 90`. So the change's convention claim is **correct**. But p=0 is therefore *straight down* and p=25 is 65° below horizontal (**steep**), contradicting `camera.md` §5's "small angles … near-horizontal camera" and its use of that as proof the native rig ≠ shipping. The note should be corrected; the change should not inherit the "near-horizontal" wording. |
| **L2** | **Low** | `engine_frame.c:236-239,246-252` | **First-frame snap is not a "one-frame lead".** Retail starts `DAT_004ed44c = 0` and slews to the target at π/2 (≈0.28 s from 0 to 25°); the port snaps on frame 1. Nil today because the eye was already −65 and there is no live pitch, but the "same disclosed one-frame lead as the position spring (camera-wiring.md F1)" justification is inaccurate — and F1 (position-order) was already fixed by the pre-existing "retail order" block (`engine_frame.c:216–224`), so that citation is stale. |

---

## 2. Convention re-derivation (confirms L1, supports the tilt−90 mapping)

`VP_InitBoxBounds(A,B,out)` computes `out = A*B` (row of A · column of B; read from the body
at 54076–54107). `R_BeginWorldFrame` builds `R = A_pitch * A_yaw * A_roll` and sets the view
`w`-row to `−(R row 2)` (`120104–120113`). With yaw = roll = 0 and the pitch sub-matrix
`[[cos, sin], [−sin, cos]]` on rows/cols 1,2 (`120094–120097`), `R row 2 = (0, −sin p, cos p)`,
so `w = (0, sin p, −cos p)` and **`forward_z = −cos(p)`**. The port (`render/view/view.c:104`,
`render/view/README.md:70`) uses `forward = (cos q cos y, cos q sin y, sin q)`, i.e.
`forward_z = sin(q)`. Setting `sin(q) = −cos(p)` gives the principal `q = p − 90`; the
horizontal magnitudes also agree (`|cos q| = |sin p|`), with the known yaw-convention offset
(pre-existing, not introduced here). Therefore **`port_pitch_deg = tilt_deg − 90` is the
correct vertical mapping**, and default 25 → −65 is consistent. This part of the change is
sound.

---

## 3. Why the tests pass without validating the claim

- The suite is **67/67** and genuinely discriminates the implemented helper: sign branches
  (`>0`, `<0`, `==0`, tiny ±), `default 25 → −65`, one proportional step
  `target*rate*dt`, cross-snap, and convergence (`camera_test.c` sections 16–17).
- But the tests assert the **header's own premise** — that tilt is chosen by `playerPitchRad`
  sign and that the view uses the proportional slew. They cannot catch H1 (the native selector
  is input/command state), H3 (the block is gated / not the shipping path), or H5 (shipping
  slew is constant-rate). A passing suite here is self-consistency, not fidelity.
- No test exercises the engine wiring (`g_cam_pitch_rad` snap/hold, `cam.pitchDeg` handoff) or
  the `+7/−10` branch through `camera_follow_step`; the runtime trace (§5) is the only
  end-to-end evidence and it only ever shows the 25 → −65 case.

---

## 4. What is correct / passes

- `Camera_AngleSlew` matches `FUN_00414ff0`'s proportional law and its reach/cross snap
  exactly (`19268–19277`); `dt == 0` and `rate*dt ≥ 1` behave correctly.
- Preset deltas `+7 / 0 / −10` are the pcode-pinned values (`camera-pcode.md` §3) and match the
  native rig constants.
- `forward_z = −cos(pitch)` and `port_pitch = tilt − 90` (re-derived, §2).
- Default 25 → −65 equals `Scene_FollowCamera`'s `−(90 − SCENE_TILT_DEG)` (`scene.c:160`), so
  the rendered pitch is unchanged.
- Position path untouched; no regression.
- Residual (b) (no live player-pitch source, target holds) is honestly disclosed in
  `engine_frame.c:47-52` and `camera.h`.

---

## 5. Commands run (read-only checks; only this note written)

```
# unit suite
src/engine/camera/tests $ make && ./camera_test
  -> 67 checks, 0 failures

# compile the two changed units with the engine flags (objects written to /tmp)
cc -std=c11 -Wall -Wextra -Wno-unused-parameter -I. -Irender ... -c camera/camera.c
cc ... -c engine_frame.c
  -> both rc=0, no warnings

# boundary
src/engine $ make boundary
  -> PAL boundary OK
# new-object undefined set is only Engine_*/Entity_*/Scene_*/Camera_*/Console_*/Menu_*/PAL_*
#   + libc math/string (atan2f,cosf,sinf,sqrtf,memcpy,strcmp) + __stack_chk_fail

# headless runtime (existing tnp_engine is newer than the changed sources, so it contains them)
./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK \
    --map 'MAPS\COMPANY.VBM' --frames 3 --trace-player
  -> exit 0
  -> player (960,-824,48) yaw -90 ; cam (960,-824,432)
  -> frame 1/2/3: tilt_deg 25 view_pitch_deg -65
```

`cam = player.z + 384` and `view_pitch_deg = 25 − 90 = −65` confirm both "position unchanged"
and "no visual change". `+7/−10` is unreachable: `input.c` writes only `angles[0]` (yaw) and
never `angles[1]`; `tilt_deg 25` proves the live pitch is 0.

---

## 6. Required corrections before the "traced/pinned" language can stand

1. Re-label the change honestly: it applies the **native debug-rig** view convention
   (`FUN_00414ff0`), gated and default-only; the shipping §6.1 entity→client-record hop remains
   **open**. Restore the prior "empirical calibration" framing for −65 unless §6.1 is closed.
2. Fix H1/H2: either cite the **pcode** selector (`camera-pcode.md` §3, player-pitch sign) or
   implement the **native** selector (`DAT_004ed444` = aim command / analog axis,
   `DAT_004ed450` = 0/25 look-toggle). Do not call `DAT_004ed450` `CameraTilt`.
3. Fix every decomp citation to the export used here: `19198`, `19255–19266`, `19268–19277`,
   `19303`, `19309`, `19311–19317`, `120092–120093`, `100981`, `101019–101073` (and drop
   `19167–19189`, `97714–97735`, `115796`, `19221`, `19228/19229`).
4. State the gating explicitly: outer `_DAT_006e958c/_DAT_006e8d0c` and inner
   `iVar1+0x1c & 4`, and that COPY_ONLY is the shipping path.
5. Correct `camera.md` §5's "near-horizontal" angle claim (p=0 is straight down; p=25 is 65°
   below horizontal) or stop leaning on it as proof the rigs differ.

## Errata (minimax escalation, 2026-12-05)

The previously "untraced" hop is now pinned in `verification/camera-escalation.md`:
the camera actor's entity pitch/yaw (`+0xa8`/`+0xa4`) are carried by the shipping
entity delta (`SV_WriteEntityDelta` mask 0x40/0x80, `CL_ReadEntityDelta`) into the
selected CLACTORS record (`+0x10`/`+0x0c`), and `CL_UpdateConsolePlayerCamera`
(COPY_ONLY) copies those to the view. The angle residual is therefore not "writer
missing"; it is the unported local camera-actor/entity-delta pipeline and the
pcode branch/mode semantics. The revert of the angle attempt remains correct.
