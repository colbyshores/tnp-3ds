# Verification — camera view-angle wiring, second attempt (constant-rate slew)

**Verifier model:** `litellm/deepseek-v4.1-flash` (variant `high`)
**Date:** 2026-12-05
**Subject (workspace, uncommitted):** `src/engine/camera/camera.c`,
`src/engine/camera/camera.h`, `src/engine/camera/tests/camera_test.c`,
`src/engine/engine_frame.c`.
**Cross-checked against:** `research/notes/verification/camera-escalation.md` (snapshot-v2
line refs), `research/notes/verification/camera-angles.md` (§2 tilt-90 derivation and the
prior H1–H5 findings), `research/notes/analysis/camera-pcode.md` (§2–§3, §7),
`research/notes/verification/camera-wiring.md`, and the read-only decomp export
`/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c` (no Ghidra; never written).
**Verdict:** **PASS WITH FINDINGS** — keep, but correct the disclosures and the stale tracker.
Functionally this is still a **no-op** (default tilt 25 → view pitch −65 = the pre-existing
`Scene_FollowCamera` calibration), it compiles clean, the boundary holds, and a headless run is
unchanged. Unlike the reverted first attempt, the **arithmetic and every decomp citation now
check out**: the constant-rate law is `FUN_0046f1b0` (not the debug rig's proportional law),
the selector is the pcode player-pitch sign (not the native aim command), and the tilt base is
`CameraTilt` (not `DAT_004ed450`). What is still missing is the **shipping lifecycle**: the
port synthesizes an equivalent camera-entity angle and overrides `cam.pitchDeg` directly; it
does not spawn the camera actor or run the entity-delta → CLACTORS → COPY_ONLY transport. That
gap is partly disclosed, not fully.

---

## 0. Direct answers to the audit questions

1. **Does it port/trace the shipping camera-actor lifecycle, or is it the rejected native/
   debug tilt re-applied unconditionally?**
   Neither extreme. It does **not** port the lifecycle: there is no separate camera actor, no
   `CameraUpdatePosition` service run, no `SV_WriteEntityDelta`/`CL_ReadEntityDelta`, no
   CLACTORS write, no `cl_ClientSideCamera` gate. `camera_angle_step()` reads the **player's**
   pitch/yaw, slews a standalone `CameraAngleState` with `FUN_0046f1b0`'s constant-rate law,
   and pushes `entity pitch − 90` straight into `cam.pitchDeg` (`engine_frame.c:250-292,
   679-680`). It also is **not** the rejected debug tilt: the rejected attempt used the native
   `FUN_00414ff0` proportional law `(target−cur)*1.5707964`, `DAT_004ed444`/`DAT_004ed450`
   selectors, and wrong line numbers. The new code uses the pcode tilt value and the shipping
   constant-rate law. So it is the **correct law + correct pcode tilt, applied unconditionally
   to a synthesized camera-entity proxy**, with the transport omitted.
2. **Is it a no-op, are the tests meaningful, what could regress?**
   Yes, a no-op in the current engine: `input.c` writes only yaw, so player pitch is always 0,
   tilt holds at 25, and view pitch holds at −65 = the previous calibration. The helper tests
   genuinely discriminate the slew sign/arrival/crossing and the tilt-90 arithmetic (mutation
   table in §4), but the "engine wiring" test mirrors `camera_angle_step` instead of calling it,
   so the engine glue is **not** covered. No position regression; order is the one soft spot
   (see H3).
3. **Position / order / listener / FOV.**
   Position: untouched by the angle step; the headless origin is still `(960,−824,432)`. Order:
   retail calls `FUN_0046f1b0` in the **actor tick** (snapshot line 1419), i.e. before the
   camera service; the port calls `camera_angle_step()` **after** `camera_follow_step()` and
   computes the destination from the *same* frame's player angles, so any transient leads retail
   by one frame (dormant while the destination is constant). Listener: not touched (pitch is not
   consumed by the audio listener). FOV/projection: not touched (only `cam.pitchDeg` is
   overridden; `cam.fovDeg` and the projection are unchanged).
4. **Keep or revert?**
   **Keep** (this note). It fixes every evidence defect that justified the first revert, is a
   runtime no-op, and is now correctly attributed. Revert only if the project refuses to carry
   angle scaffolding until the actor/delta pipeline is ported. Required before merge: reword the
   header's "ports … that hop" claim to state the actor/delta transport is not ported (H1),
   delete the stale "position only" sentence (H2), and update the tracker (H5) which still says
   this lane is blocked/reverted.
5. **Checks.** Camera suite rebuilt from source: **98 checks, 0 failures**. `make -B -C
   src/engine`: **rc=0, 0 warnings**. `make -C src/engine boundary`: **PAL boundary OK**.
   Headless `--frames 3 --trace-player`: **exit 0**, every frame `tilt_deg 25 view_pitch_deg
   −65`, origin unchanged. `git diff --check`: clean. Details in §5.

Severity: **High** = stated criterion false or materially misattributed; **Moderate** =
claim/coverage wrong enough to mislead integration; **Low** = citation/disclosure/label with no
effect on the shipped arithmetic.

---

## 1. Findings

| # | Sev | Location | Finding |
|---|-----|----------|---------|
| **H1** | **Moderate** | `camera.h:25-37, 210-258`; `engine_frame.c:18-52` | **"Ports … that hop" overstates scope.** The pinned hop is transport: camera entity `+0xa8/+0xa4` → entity delta (mask `0x40`/`0x80`) → CLACTORS `+0x10/+0x0c` → `CL_UpdateConsolePlayerCamera` COPY_ONLY. The port implements **none** of that; it synthesizes a `CameraAngleState` from the player entity and writes `cam.pitchDeg` directly. The text says "the port applies the pitch half of that hop" (accurate: the *value*), but "ports the smallest pinned **native equivalent of that hop**" reads as if the transport is ported. `camera-escalation.md` explicitly says "what remains unported is the local camera-actor/entity-delta pipeline plus the full pcode branch/mode semantics" — the new code does not change that. Reword to: the port computes an equivalent camera-entity angle and bypasses the transport; the actor/delta/CLACTORS pipeline is not modelled. |
| **H2** | **Low** | `camera.h:21-25` | **Stale contradiction.** Lines 22–23 still say "The view ANGLES stay the existing calibrated source (Scene_FollowCamera); this module still produces position only," immediately followed by `SCOPE — POSITION + VIEW ANGLE` (line 25). The first sentence is now false for the pitch path. Delete or rewrite lines 21–23. |
| **H3** | **Low/Moderate** | `engine_frame.c:850-853` vs snapshot line 1419 | **Phase lead, undisclosed for angles.** Retail calls `FUN_0046f1b0` inside the actor tick (snapshot line 1419) *before* the camera service writes the next destinations; the port runs `camera_angle_step()` after `camera_follow_step()` and computes destinations from the current frame's player angles. During any destination transient the port is one frame early. Unobservable today (player pitch ≡ 0, destination constant) and the position lane has the same known phase residual, but the angle comment does not disclose it. |
| **H4** | **Moderate (test gap)** | `camera_test.c:563-596`; `camera/tests/Makefile:33` | **Engine wiring test is self-confirming.** Test 20 "mirrors camera_angle_step" by re-running the seed + `Camera_AnglesUpdate` + `Camera_ViewPitchDeg` in the test; it does not link or call `engine_frame.c`. The Makefile links only `camera.c`. So the engine's seed, `dt` clamp, `g_cam_angle_ready` gating, `a[0]/a[1]` selection, phase order, and `cam.pitchDeg` handoff are unprotected. Deleting the `cam.pitchDeg = g_cam_view_pitch_deg` override, swapping yaw/pitch, or calling the step before the follow would still pass 98/98. This matches the `camera-escalation.md` A2 class of gap; the labels "engine look-up/look-down" are especially misleading because the engine never reaches them (pitch ≡ 0). |
| **H5** | **Low** | `docs/PHASE3-TRACKER.md:44,52` | **Tracker stale.** Row 44 says the view-angle bridge is "blocked … Unverified angle wiring reverted" and row 52 says the actor/delta pipeline is unported. The working tree now carries angle wiring. Update the tracker when (if) this is committed, and state that the pipeline is still unported (H1). |
| **L1** | **Low** | `camera.c:157-160`; `engine_frame.c:277-289` | **Dead yaw state.** `Camera_AnglesUpdate` slews `st->yawRad`/`yawRate` toward `playerYaw − π/2`, but nothing consumes `st->yawRad`: `Camera_ViewPitchDeg` uses pitch only, the renderer keeps `Scene_FollowCamera`'s player yaw, and the frame trace prints only tilt/view-pitch. The comment says the yaw is "maintained for state/trace", but it is not traced. Either trace it or drop it to avoid a future integrator consuming the wrong (retail-offset) yaw. |
| **L2** | **Low** | `camera.c:284` | **Magic constant vs macro.** The seed hardcodes `1.5707963267948966f` while `Camera_AnglesUpdate` uses `CAMERA_PI * 0.5f`. They round to the same float today, so the "destination unchanged" re-arm test is not tripped, but it is fragile if `CAMERA_PI`'s definition changes. Use `CAMERA_PI * 0.5f` in the seed. |
| **L3** | **Low** | `camera_test.c:497-502` | **Idle-boundary test gap.** The idle test uses rate `0.0005` and cannot distinguish `0.001` from `0.01`; a mutation `0.001 → 0.01` passed 98/98. Add a rate between `0.001` and `0.01` (e.g. `0.005`) to pin the threshold. |
| **L4** | **Low** | `camera.h:213-215` | **"native" is overloaded.** The hop is the *pcode service + native `FUN_0046f1b0` + delta transport*; calling the whole thing "the smallest pinned native equivalent" blurs the pcode (script) vs native (engine) sides. Minor wording; fold into H1. |

No High finding. The three High findings of the first attempt are all resolved:
- **Old H1 (selector):** now `playerPitchRad` from `Entity_GetAngles` `a[1]` (`entity.c:350-358`
  returns `{yaw, pitch, roll}`), which is exactly pcode `target.member[42]`
  (`camera-pcode.md` §3, `0x11691-0x116be`: `Tilt = CameraTilt + {+7 if >0, −10 if <0, 0}`).
- **Old H2 (`DAT_004ed450`):** now `CAMERA_TILT_DEFAULT_DEG` = `CameraTilt` cvar
  (`camera.md` §5/§6, default 25, clamp [0,25]).
- **Old H4 (citations):** every cited snapshot-v2 line re-checked below is correct.
- **Old H5 (proportional law):** now the constant-rate `FUN_0046f1b0` law.

---

## 2. Evidence re-checked against snapshot_v2

All read-only from `/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`.

**`FUN_0046f1b0` (constant-rate entity-angle slew), lines 97676-97785.** Verified:
- idle gate `0.001 < ABS(rate)` per axis (lines 97684-97686);
- arrival snap `ABS(dest−cur) < 0.01 && rate-active` → copy dest bits + `rate=0`
  (pitch lines 97688-97696; yaw 97710-97718);
- direction `cur <= dest ? +1 : −1` (lines 97720-97724);
- step `dir * DAT_006bc684 * rate + cur` (line 97725);
- crossing snap when the new value's sign-vs-dest differs from the start sign
  (`iVar4 != iVar5`, lines 97727-97739).
`Camera_AngleSlewAxis` (`camera.c:125-155`) reproduces this exactly for the pitch axis,
including `cur <= dest` (the test's "exact landing, rate retained" then "arrival snaps next
frame" is faithful). It omits only roll, which is disclosed.

**`SV_WriteEntityDelta`, lines 107387-107416.** `+0xa8` pitch compared and written under mask
`0x40` (line 107387); `+0xa4` yaw under mask `0x80` (lines 107402-107405). Matches the draft's
range.

**`CL_ReadEntityDelta`, lines 24761-24791.** `mask & 0x40` → `pfVar9[4]` (lines 24761-24768),
`mask & 0x80` → `pfVar9[3]` (lines 24770-24779). Matches.

**`CL_UpdateConsolePlayerCamera`, gate and COPY_ONLY.** Outer gate at line 19157
(`(_DAT_006e958c == 0.0 || _DAT_006e8d0c != 0.0) goto LAB_004152a5`); at `LAB_004152a5`
(line 19223) it copies `DAT_006b811c = pfVar9[4]` (pitch, line 19227) and
`DAT_006b8088 = pfVar9[3]` (yaw, line 19228). The draft's "19223-19229" is accurate; the
escalation's "19221-19229" was two lines early on the start. The native debug-rig write
`pfVar9[4] = DAT_004ed44c` is inside the gated branch (line ~19215), confirming the port does
not use it.

**pcode tilt and branch (`camera-pcode.md` §2-§3).** `Tilt = CameraTilt + {+7,−10,0}` by
`target.member[42]` sign (`0x11691-0x116be`); `nat[2] != 0` branch writes `self[52]=Tilt`,
`self[54]=playerYaw−π/2`, `self[49..51]={π/2, π/2, 3π/2}`. The port's destinations and rates
match (`camera.c:165-183`, `camera.h:246-259`). The `nat[2]` selector itself is not implemented
and is disclosed.

**Tilt-90 convention.** Re-derived in `camera-angles.md` §2 from the retail view matrix
(`forward_z = −cos(p)` vs the port's `sin(q)` ⇒ `q = p − 90`), so `Camera_ViewPitchDeg`
(`camera.c:118-121`) and the 25 → −65 default are sound. This is a port-convention translation,
not a value the delta transport pins; the header's "tilt-90 mapping" is fine, the "hop"
phrasing is H1.

---

## 3. Functional behaviour / regression surface

- **No-op today.** `input.c` writes only the yaw component. With player pitch 0,
  `Camera_LookDownTiltDeg` returns `CameraTilt` (25), the seed sets entity pitch to 25°, and
  `Camera_ViewPitchDeg` returns `−65`, identical to `Scene_FollowCamera`'s
  `−(90 − SCENE_TILT_DEG)` (`scene.c:160`). The `+7/−10` path is unreachable.
- **Position:** `camera_angle_step()` reads pool/slot/angles only; it never touches
  `g_cam_origin`, `Camera_Follow`, or the integrator. Headless origin unchanged.
- **Render:** only `cam.pitchDeg` is replaced (`engine_frame.c:679-680`), and only when
  `g_cam_angle_ready`; `cam.yawDeg`, `cam.rollDeg`, `cam.fovDeg`, and the projection are
  untouched (`scene.c:1582-1601` consumes them independently). If the player is lost the flag
  drops and the calibrated `Scene_FollowCamera` pitch resumes.
- **Listener:** `publish_audio_listener` uses the camera origin, not pitch; unaffected.
- **Order:** see H3 — the angle step runs after the position follow, whereas retail's
  `FUN_0046f1b0` runs in the actor tick before the service. Dormant with a constant
  destination.
- **First frame:** the seed sets angles to their destinations (no startup slew), matching the
  position spring's calibrated seed; `dt` is clamped identically to `camera_follow_step`
  (`!(dt>=0)→0`, `>0.1→0.1`), so the escalation's old A1 wording no longer applies.

---

## 4. Test discrimination (mutation run in `/tmp`, repo untouched)

The suite was rebuilt from the working-tree source; then each mutation was applied to a
`/tmp` copy of `camera.c` and linked against the real `camera_test.c`.

| mutation | result |
|---|---|
| baseline | 98 checks, 0 failures |
| `+7` → `+8` | 4 failures — caught |
| step `dir*dt*rate` → `dir*dt*rate*2` | 6 failures — caught |
| `cur<=dest?1:-1` sign inverted | 11 failures — caught |
| `tilt−90` → `tilt+90` | 9 failures — caught |
| arrival `0.01` → `0.001` | 3 failures — caught |
| idle `0.001` → `0.01` | **0 failures — not caught (L3)** |

The helper math is well covered. What the suite cannot catch is the engine glue (H4): it never
compiles or calls `engine_frame.c`, and test 20 re-implements the wiring. A caller-level test
(tight tolerance on the seeded first frame, and a mutation-proof handoff) is still needed.

---

## 5. Commands run and outputs

```
# camera suite, rebuilt from source
$ cd src/engine/camera/tests && make -B && ./camera_test
  -> 98 checks, 0 failures

# engine, forced full rebuild
$ make -B -C src/engine
  -> rc=0, warnings=0

# boundary
$ make -C src/engine boundary
  -> engine-object undefined symbols:
     PAL boundary OK

# headless runtime (built from the working tree)
$ ./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK \
      --map 'MAPS\COMPANY.VBM' --frames 3 --trace-player
  -> exit 0
  frame 1 t_ms=0   ft_ms=0   player (960,-824,48) v 0,0,0 yaw -90
                               cam (960,-824,432) tilt_deg 25 view_pitch_deg -65
  frame 2 t_ms=399 ft_ms=399 (same player/cam/tilt/view pitch)
  frame 3 t_ms=427 ft_ms=27  (same player/cam/tilt/view pitch)

$ git diff --check
  -> rc=0
```

Only this note was created. No workspace file was modified; no Ghidra workspace was touched;
the unrelated uncommitted audio/net changes in the tree were left alone.

---

## 6. Required corrections before merge

1. **H1:** reword `camera.h:31-33` and `engine_frame.c:24-34` so they do not imply the
   actor/entity-delta/CLACTORS transport is ported. Say the port computes an equivalent
   camera-entity angle from the player and overrides `cam.pitchDeg`; the pipeline is unported.
2. **H2:** delete/rewrite `camera.h:21-23` ("position only").
3. **H4:** change test 20 to call the real `camera_angle_step` (or a thin extracted seed +
   handoff) so the engine glue is exercised; drop the misleading "engine look-up/look-down"
   labels or make them clearly helper-level.
4. **H5:** update `docs/PHASE3-TRACKER.md` rows 44 and 52 to match the working tree, keeping
   the "actor/delta pipeline unported" residual.
5. **L1/L2/L3:** decide whether to trace the yaw state, use `CAMERA_PI * 0.5f` in the seed, and
   add an idle boundary case. These are polish, not blockers.

With H1/H2 and the tracker update applied, this change is a defensible no-op scaffold: the
shipping constant-rate slew and pcode tilt value are correct and now correctly cited, and the
remaining gap (the local camera-actor/entity-delta lifecycle and the `nat[2]` mode bit) is a
known, disclosed residual rather than a misattribution.
