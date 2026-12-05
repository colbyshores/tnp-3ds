# Verification — escalated camera position / angle-revert audit

**Verifier model:** minimax-m3.1-flash-nvidia (reviewed)  
**Verdict:** **PASS WITH FINDINGS**  
**Scope:** read-only source and decompile audit; no Ghidra. Decompile read from `/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`. Line references to analysis-export lines 19309-19317 are also given as snapshot-v2 equivalents where they differ.

## Executive result

- **Committed position wiring is behaviorally correct:** previous-frame velocity is integrated before `Camera_Follow`, the service does not integrate non-snap positions, XY/Z snap semantics are strict, the camera angle/FOV path is unchanged, and the post-tick audio listener uses the rendered camera origin.
- **The angle attempt was correctly reverted.** No attempted angle helper/state/trace remains; shipping remains COPY_ONLY and the native proportional tilt rig remains unused.
- **Focused angle trace found the previously “untraced” retail transport hop.** The shipping camera actor's entity pitch/yaw reach its CLACTORS record through the entity-delta writer/reader. This corrects the residual wording in `camera-angles.md` and `docs/PHASE3-TRACKER.md`; it does not itself add the still-unported angle behavior.
- Two test/robustness findings remain: the suite does **not** discriminate retail phase order, and the caller maps zero/negative `dt` to `0.1`, not to zero.

## A. Committed camera position wiring

### Phase and integration order — PASS

Retail `VP_Frame` (`FUN_00480a10 @ 0x480a10`, snapshot-v2 lines 112212-112218) orders:

1. actor tick (`FUN_00402b80 @ 0x402b80`, line 112212),
2. camera update (`FUN_00415330 @ 0x415330`, line 112215),
3. server entity update (line 112218).

The port preserves the relevant order: world/player tick at `src/engine/engine_frame.c:462-473`, then camera step at `src/engine/engine_frame.c:751`. `camera_follow_step` integrates the **previous** velocity at `src/engine/engine_frame.c:196-202`, then calls `Camera_Follow` at `src/engine/engine_frame.c:204`; the newly computed velocity is therefore not integrated until the next frame. This matches the retail actor-tick/service order and does not introduce same-frame double integration.

`Camera_Follow` writes position only on XY snap and Z overshoot/undershoot snap (`src/engine/camera/camera.c:65-102`); non-snap position is left to the one caller integration. Reintroducing the old non-snap Z write in a temporary copy produced **4 failures**, so that regression is discriminating.

### Snap semantics — PASS

- XY uses strict `d < radius * 2`, writes target XY, and copies target velocity (`src/engine/camera/camera.c:80-102`).
- Z uses strict overshoot/undershoot comparisons, writes `desiredZ`, and zeros `vz` (`src/engine/camera/camera.c:65-78`).
- Temporary inclusive-snap mutations each produced **2 failures**. Boundary equality remains non-snap.

### `dt` clamp — PASS WITH FINDING

The upper clamp is `0.1 s` at `src/engine/engine_frame.c:151-154`, and the headless 403 ms frame remained stable.

**Finding A1 (Low):** `!(dt > 0.0f) || dt > 0.1f` maps zero and negative `dt` to `0.1`, although the comment describes a spike clamp. The engine's first frame has `ft_ms=0`, so it advances the camera by 100 ms. `Camera_Follow`'s unit-level `dt==0` guarantee is not the caller behavior because the clamp is in `engine_frame.c`.

### `momentumMax` — PASS

`CAMERA_MOMENTUM_MAX_DEFAULT` is `300.0f` (`src/engine/camera/camera.h:112-115`); IEEE-754 bits are `0x43960000`. The caller passes that macro (`src/engine/engine_frame.c:196-202`), and the threshold is `speed < momentumMax * 0.5`. The retail registration is `a_momentummax`, analysis-export decomp line 99 (snapshot-v2 line 97). The test boundary is discriminating: 149 selects slow slew and 150 selects fast slew (`src/engine/camera/tests/camera_test.c:389-405`); a temporary `300 -> 600` mutation failed.

### Angles, FOV, and listener — PASS

- The fixed scene camera remains yaw/pitch/roll `-65/0/0` with FOV 0 (`src/engine/scene/scene.c:147-165`, `src/engine/scene/scene.h:78-85,139-146`). The render phase overrides only origin (`src/engine/engine_frame.c:557-590`); angles and FOV are unchanged.
- The post-tick listener publishes the same `g_cam_origin` used by render (`src/engine/engine_frame.c:751-766`). The pre-tick listener still uses the previous cached origin (`src/engine/engine_frame.c:444-454`), a disclosed one-frame timing residual rather than an origin mismatch.

### Test quality — PASS WITH FINDING

Clean camera test: **52 checks, 0 failures**.

Temporary mutation results:

| mutation | result |
|---|---|
| same-frame service, then integrate | **52/0 — not caught** |
| reintroduce non-snap Z write | 4 failures — caught |
| inclusive Z snap | 2 failures — caught |
| inclusive XY snap | 2 failures — caught |
| `momentumMax 300 -> 600` | 1 failure — caught |

**Finding A2 (Moderate test gap):** the engine-order test is not discriminating. Reversing service/integration order still passes because its final tolerance is 10 units. The exact simulation differs by camera `(+5,+2.5)` at the final frame. The production order is correct by source/decompile inspection, but the 52-check suite does not protect it. The suite also does not compile `engine_frame.c`, so caller-side `dt`/constant/phase regressions are outside its link graph.

### Runtime checks — PASS

- `make -C src/engine/camera/tests clean test`: **52/0**.
- `make -B -C src/engine`: pass, no compiler warnings.
- `make -C src/engine boundary`: `engine-object undefined symbols`; `PAL boundary OK`.
- Headless with `TC/TNP.VPK`, `TC/MAPS.VPK`, `MAPS\COMPANY.VBM`, `--frames 3 --trace-player`: exit 0.
  - frame 1: player `(960,-824,48)`, camera `(960,-824,432)`;
  - frame 2 (`ft_ms=403`): camera `(960,-824,432)`;
  - frame 3: camera `(960,-824,432)`.
- `git diff --check`: pass.

## B. Reverted angle attempt

### Revert — PASS

The attempted `Camera_LookDownTiltDeg` / `Camera_AngleSlew` / angle-state and angle-trace implementation is absent. The current test count is 52 rather than the attempted 67. `git diff e7bab84..HEAD` shows no camera-source angle implementation; commit `7f585ec` changed only the tracker and audit record. The linked binary contains only `Camera_Follow`; no angle helper symbol remains.

This revert was correct: the attempted code used the native client-side rig's small preset angles and proportional law, not the shipping pcode camera behavior.

### Shipping path is COPY_ONLY — PASS

`CL_UpdateConsolePlayerCamera` (`FUN_00414ff0 @ 0x414ff0`) has the outer gate at analysis-export decomp line 19245 / snapshot-v2 line 19157. With `cl_ClientSideCamera == 0`, it skips the native rig and copies the selected client record:

- analysis-export lines 19309-19317: `DAT_006b811c = pfVar9[4]` (client-record pitch), `DAT_006b8088 = pfVar9[3]` (yaw);
- snapshot-v2 equivalent: lines 19221-19229.

Thus `DAT_006b811c` is the client-record pitch copy, not the native tilt state.

### Native tilt/slew is a gated debug rig — PASS

The native selector/pitch/height rig is analysis-export lines 19255-19309 / snapshot-v2 lines 19167-19221. It is reachable only when `cl_ClientSideCamera != 0`, and its pitch write is additionally gated by the player-record flag at analysis line 19303 / snapshot line 19215. Its pitch law is proportional (`(target-current) * 1.5707964`); it is not the shipping camera law.

`FUN_0046f1b0 @ 0x46f1b0` is separate. The actor tick calls it at snapshot line 1419; its body at lines 97673-97785 slews entity `+0xa8` toward `+0xd0` and entity `+0xa4` toward `+0xd8` using a **constant-rate** step (`sign * rate * dt`), not the debug rig's proportional law.

The tilt-90 convention remains correct: the retail matrix uses `sin(pitch)`/`cos(pitch)` with the port's forward convention (snapshot lines 115796-115801), giving the recorded tilt-minus-90 mapping.

### Focused missing-writer attempt — FOUND

The previously “untraced” retail hop is now pinned end-to-end for the shipping networked path:

1. `FUN_00479c20 @ 0x479c20`, snapshot lines 106946-106951, includes the bit-30 camera actor in the server entity list when `cl_ClientSideCamera == 0`.
2. Server delta writer `FUN_0047abb0 @ 0x47abb0`, lines 107387-107416, writes entity `+0xa8` pitch under mask `0x40` and entity `+0xa4` yaw under mask `0x80`.
3. Client reader `FUN_0041b8d0 @ 0x41b8d0`, lines 24761-24791, writes those fields to the same entity-index CLACTORS record: `+0x10` from mask `0x40`, `+0xc` from mask `0x80`.
4. `FUN_00414ff0 @ 0x414ff0`, lines 19227-19229, copies `+0x10/+0xc` to view pitch/yaw.

Therefore the precise hop previously called missing is **camera entity `+0xa8/+0xa4` -> selected CLACTORS record `+0x10/+0x0c`**, carried by the shipping entity delta. `camera-angles.md` and the tracker's “writer untraced” residual are stale. What remains unported is the local camera-actor/entity-delta pipeline plus the full pcode branch/mode semantics; no angle behavior was added by this audit.

## Residual findings / limitations

1. **A2:** phase-order test is non-discriminating; add an exact/tight phase assertion and a caller-level test.
2. **A1:** decide whether nonpositive `dt` should remain zero rather than becoming `0.1`.
3. `target.speed` provenance and the retail clamp itself remain unpinned; the port's 3D velocity and 0.1 s are port decisions.
4. The `384.457` calibrated seed briefly differs from the `384` preset, and a map change does not reset follow state.
5. Update the stale “next hop unresolved” / “writer untraced” disclosures in a later authorized documentation change.
