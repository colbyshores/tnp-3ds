# Verification — camera view-angle CLACTORS transport

**Verifier model:** `litellm/deepseek-v4.1-flash` (variant: high)
**Date:** 2026-12-05
**Verdict:** **KEEP WITH DISCLOSURE** — no functional regression found; the transport is
real (the renderer consumes the CLACTORS record, not a disguised direct write), but it is a
single-player loopback, not a pinned retail record-index route. Tighten the "WIRED (PINNED)"
wording and close the production-glue observability gap before treating the transport as
complete. Revert is not warranted on the current evidence.
**Scope:** read-only source/diff audit, builds/tests, a 3-frame headless trace, and one
out-of-tree mutation build. **No Ghidra.** Only this note was written.

## Executive result — direct answers

1. **CLACTORS angle offsets/stride are correct.** `+0x0c` yaw, `+0x10` pitch, `0xb0`
   stride, 512 slots, with compile-time size asserts. `Clactors_SyncAll()` (the normal
   per-frame sync) does **not** overwrite the angle fields.
2. **The transport is real, not a disguised direct write.** `camera_actor_step()` writes
   pitch/yaw into the CLACTORS record; `phase_render()` reads the pitch back out of that
   record. An out-of-tree mutation that deletes only the record write changes the rendered
   face count (5266 → 5812/5809) even though the trace still prints `view_pitch_deg -65`.
   That is direct evidence the renderer depends on the record, and evidence the trace does
   **not** observe the transport.
3. **Yaw is transported but not consumed.** Pitch is the only angle the port's view reads
   back; the rendered yaw remains `Scene_FollowCamera`'s player yaw. The record yaw is a
   state mirror with no current consumer.
4. **The write/read index is the console player slot, not a camera-actor slot.** The port
   has no separate camera entity; it reuses `Engine_FindPlayerSlot()` for both the write and
   the read. The retail camera-entity-index → console-player-index routing is unresolved.
   This is a single-player loopback approximation, correctly disclosed in the detailed
   section but contradicted by the "WIRED (PINNED)" summary.
5. **Tests:** camera 105/0, transport 40/0, clactors 66/0, clactors_entity 22/0, render
   103/0; engine boundary OK; headless trace OK. The transport test does **not** link the
   production `engine_frame.c` glue, so it cannot catch a wiring regression. It also emits
   one `-Wunused-function` warning.
6. **No position/listener/FOV regression observed.** Camera origin remains
   `(960,-824,432)`, tilt `25`, view pitch `-65` on all three trace frames; yaw/FOV are
   unchanged by construction. The change is behaviourally a no-op in the default level case
   and only moves if a live player pitch source is added.

## A. Offsets, stride, and accessor bounds — PASS

`src/engine/clactors/clactors.h:84,87,99,105,110`:

- `CLACTORS_STRIDE_BYTES 0xb0`, `CLACTORS_MAX_SLOTS 512`
- `CLACTORS_O_YAW 0x0c`, `CLACTORS_O_PITCH 0x10`, `CLACTORS_O_ROLL 0x14`

`_Static_assert` enforces the record size and the `0x16000` total
(`clactors.h:161,163`). Accessors are `Clactors_SetAnglePitch` / `GetAnglePitch` /
`SetAngleYaw` / `GetAngleYaw` (`clactors.c:179-206`); each setter/read goes through the
slot-bounds predicate at `clactors.c:48` (`slot >= 0 && slot < CLACTORS_MAX_SLOTS`), and the
getters return `0.0f` for an invalid slot. Writes use the 32-bit little-endian helpers, so
the float bit pattern lands at `+0x10`/`+0x0c` exactly.

The normal per-frame sync path (`Clactors_SyncAll` → per-slot sync in
`clactors_entity.c`) writes flags/model-handle/link state only; it does not touch the angle
fields. `src/engine/clactors/tests/clactors_test.c` covers the offset constants, the
round-trip, aliasing against the adjacent roll word, and the invalid-slot bounds; 66 checks,
0 failures.

**Result:** VERIFIED correct.

## B. Transport is real, not a direct write — PASS (with a trace caveat)

Write side: `camera_actor_step()` at `src/engine/engine_frame.c:270-325` computes the
synthesized camera-actor angles, then at `:315-319` writes

```
Clactors_SetAnglePitch(cl, slot, g_cam_angle.pitchRad);
Clactors_SetAngleYaw  (cl, slot, g_cam_angle.yawRad);
```

with `slot = Engine_FindPlayerSlot()` (`:257`) and `cl = Engine_Clactors()` (`:314`).

Read side: `phase_render()` at `src/engine/engine_frame.c:706-717` reads the same record:

```
ClactorsArray *cl = Engine_Clactors();
if (cl != NULL && pslot >= 0)
    cam.pitchDeg = Camera_ViewPitchDeg(Clactors_GetAnglePitch(cl, pslot));
else
    cam.pitchDeg = g_cam_view_pitch_deg;   /* degraded fallback only */
```

`pslot` is `Engine_FindPlayerSlot()` (`phase_render`), i.e. the same index the write used.
The fallback is only for a missing array/invalid slot; in the normal engine path the record
read is the value applied. The old direct `cam.pitchDeg = g_cam_view_pitch_deg` is gone
except as that fallback.

**Mutation discriminator (out-of-tree, workspace untouched).** I copied `engine_frame.c` to
`/tmp/engine_frame_mut.c`, replaced the two `Clactors_SetAngle*` calls with `(void)slot;`,
compiled it with the engine's flags, and relinked against the existing objects into
`/tmp/tnp_engine_mut`.

| Build | frame 1 faces | frame 2 faces | frame 3 faces | trace `view_pitch_deg` |
|---|---|---|---|---|
| normal | 5266 | 5266 | 5266 | -65 |
| write removed | 5812 | 5809 | 5809 | -65 |

The face count changes because `phase_render` now reads a zeroed record pitch (→ −90°)
instead of the written pitch; the trace is unchanged because it prints
`g_cam_view_pitch_deg`, the source-computed value, not the record. This proves three things:
(a) the render path genuinely consumes the record; (b) the write is load-bearing; (c) the
headless trace cannot detect a transport break.

**Result:** transport VERIFIED real; the trace is NOT a transport trace (Finding F2).

## C. What is actually transported vs. synthesized

- Transported today: pitch (consumed by the view), yaw (written, not consumed).
- Synthesized: the camera-actor **angle source** (pcode `CameraUpdatePosition` is not
  executable in the port; `Camera_AnglesUpdate` reproduces the destinations/slew). This is
  disclosed and is the one legitimate synthesis.
- Not modelled: the `nat[2]` tilted-look/level mode bit, the `local3` hysteresis bits, the
  branch-dependent slew-rate values, and roll. All are disclosed in `camera.h:259-281`.

## D. Record ownership / routing — OPEN, correctly disclosed in detail

`camera_actor_step()` writes to `Engine_FindPlayerSlot()`; `phase_render()` reads
`Engine_FindPlayerSlot()`. `Engine_FindPlayerSlot()` is the port's local/console player slot
(`engine_subsystems.c:791-796,888,951`). There is no separate camera entity or camera entity
index: `CameraAngleState` is a plain struct (`camera.h:330-337`), not an entity. The port
therefore collapses the retail entity-delta hop into a direct write to the player's record.

`research/notes/analysis/camera.md` says the retail COPY_ONLY path resolves
`camRec = DAT_004ed454*0xb0 + DAT_005253cc` with `DAT_004ed454` the **console player index**,
while `CAM_Init` spawns the camera as a **separate entity**. `camera.h:274-281` records the
resulting ambiguity honestly: whether the camera actor's entity index **is** the console
player's index is not established; the port mirrors directly into the player's record as a
single-player loopback. That is the correct description, and it is **not** a pinned retail
route.

I did not resolve the retail index question (no Ghidra, and the decomp alone does not settle
it). Verdict on this point: **approximation accepted for single-player; do not describe it
as pinned.**

## E. Tests and observability — PASS WITH FINDINGS

Commands run (all from the repo):

| Suite | Command | Result |
|---|---|---|
| camera | `make -C src/engine/camera/tests` | 105 checks, 0 failures |
| camera transport | same (builds `camera_transport_test`) | 40 checks, 0 failures |
| clactors | `make -C src/engine/clactors/tests` | 66 checks, 0 failures |
| clactors entity | same (builds `clactors_entity_test`) | 22 checks, 0 failures |
| render | `make -C src/engine/render/tests` | 103 checks, 0 failures |
| engine boundary | `make -C src/engine boundary` | `PAL boundary OK`, rc 0 |
| headless | 3 frames, `TC/TNP.VPK`, `TC/MAPS.VPK`, `MAPS\COMPANY.VBM` | origin `(960,-824,432)`, tilt 25, view pitch −65, rc 0 |

`git diff --check` passed.

**F2 (Medium — coverage/observability):** `camera_transport_test.c` exercises the accessors
and a test-local mirror/read pair; it does **not** link `engine_frame.c`, so it cannot fail if
`camera_actor_step` stops writing or `phase_render` stops reading. The headless trace prints
`g_cam_view_pitch_deg` (`engine_frame.c:841`), the source value, so it stays `-65` under the
mutation above while the render changes. Nothing in the current suite would catch the
transport being removed. Add a production-glue test (or make the trace print the record pitch
alongside the source pitch and assert the two agree).

**F3 (Low — build hygiene):** `camera_transport_test.c:33` defines `static void check(...)`
that is unused (all assertions use `check_near`), producing
`-Wunused-function` on every build. Remove it or use it.

## F. Regression check — PASS

- Position: `camera_follow_step()` is unchanged; trace origin stays `(960,-824,432)`.
- View yaw/roll/FOV: `Scene_FollowCamera` still supplies them; only
  `cam.pitchDeg` is overridden, and only by the record read. Rendered yaw is explicitly not
  re-derived (`engine_frame.c:258-262`).
- Listener: still published from `g_cam_origin`, which is unchanged.
- Default pitch: `-65`, via the seed (`camera.c:184-195`) and the record read.
- Angle write timing: `camera_actor_step()` runs after the position follow and before
  `phase_render()` (`engine_frame.c:888-901`), and no intermediate subsystem writes the
  record's angle fields (only `Clactors_SyncAll` runs, and it does not touch them), so the
  value read back is the value written this frame.

No regression found in the default level case.

## Findings summary

| ID | Severity | Finding | Fix |
|---|---|---|---|
| F1 | Medium (doc) | Top-level "WIRED (PINNED) … entity→CLACTORS→view transport" and "the transport … is real" conflict with the detailed "NOT a pinned retail route" loopback disclosure. | Reword top-level to "mechanism pinned, record-index routing approximated/loopback"; keep the detailed text. |
| F2 | Medium (coverage) | Production glue is untested; the headless trace prints the source pitch, not the record, so a transport break is invisible. Mutation changes faces, not the trace. | Add an engine-level test/hook, or trace both source and record pitch and assert equality. |
| F3 | Low | `check()` unused in `camera_transport_test.c`. | Remove it. |
| F4 | Low | The camera angles overwrite the player record's `+0x0c/+0x10`; no current consumer reads the player's own record angles, but a future one would see camera angles. | Document the reuse, or use a dedicated camera record if one becomes available. |
| F5 | Open | Retail camera-entity-index vs console-player-index routing is unresolved. | Keep the loopback disclosure; do not call it pinned. |

## Verdict

**KEEP WITH DISCLOSURE.** The offsets/stride are correct, the accessors are bounds-safe, the
normal sync does not clobber the angles, the render path really consumes the record, and no
position/listener/yaw/FOV regression was observed. The correct disposition is to keep the
change and commit it **only with** the loopback/non-pinned wording made consistent and the
production-glue observability gap acknowledged (F1/F2). **Revert is not supported by the
evidence.** Revisit the verdict if the retail routing proves the camera index differs and the
loopback is not acceptable for single-player, or if a consumer of the player record's own
angles appears.

---

## Re-audit — committed `HEAD` `3fb15e0` (2026-12-05)

**Verifier model:** `litellm/deepseek-v4.1-flash` (variant: high)
**Scope:** read-only re-audit of commit `3fb15e070b45e6524acdf344d7b879c0b6b598d7`
("camera: transport the view angle through CLACTORS; wire the presentation gate").
Source/diff audit, the requested suites, boundary, a 3-frame headless trace, a production-gate
probe, and one out-of-tree write-removal mutation. **No Ghidra.** Only this note was written.
**Verdict:** **PASS WITH FINDINGS** — no functional regression; the claimed fixes are real
(the applied trace is no longer blind, and the engine-frame top-level disclosure now says
`WIRED (VALUE + LOOPBACK TRANSPORT)`), but the doc/test-hygiene residuals below remain.

### Direct confirmations

1. **CLACTORS angle offsets/stride still correct.** `+0x0c` yaw, `+0x10` pitch, `0xb0`
   stride, 512 slots; compile-time size asserts intact. `Clactors_SyncAll()` still does not
   touch the angle fields.
2. **The transport is still real and load-bearing.** Baseline 3-frame headless:
   `faces 5266`, origin `(960,-824,432)`, yaw `-90`, `view_pitch_deg -65`. Out-of-tree
   mutation deleting only the `Clactors_SetAnglePitch/Yaw` calls: `faces 5812/5809`,
   `view_pitch_deg -90`. The renderer consumes the record, not a direct write.
3. **The applied trace is no longer trace-blind.** `phase_render()` reads the record pitch
   back (`engine_frame.c:720`), maps with `Camera_ViewPitchDeg`, stores
   `g_cam_view_pitch_applied` (`:721-724`), and `report_frame_stats()` prints that value
   (`:849`). Under the same write-removal mutation the trace moves `-65 -> -90` while the
   source `g_cam_view_pitch_deg` stays `-65`. This is the direct evidence F2 previously
   lacked.
4. **Requested checks pass at HEAD.**
   - camera `105 checks, 0 failures`
   - camera transport `40 checks, 0 failures`
   - clactors `66 checks, 0 failures`; clactors_entity `22 checks, 0 failures`
   - render `103 checks, 0 failures`
   - engine build: up to date, RC 0
   - `make -C src/engine boundary` → `PAL boundary OK`, RC 0
   - `make -C src/pal check` → `present gate default=1 normalize=0/1 OK`, `PAL link OK`
   - 3-frame headless, dummy SDL video/audio → RC 0
5. **PAL sync call is safe on SDL, but orients the gate to `0`.** Probe of the production
   sequence: after `Ren_Init()` render `0`, PAL `1`; after `Ren_Present_SyncBlitGate()`
   render `0`, PAL `0`. `PAL_Video_Update` reads the gate and then presents through the
   same SDL blit path regardless, so both values are visually inert on SDL. However, the
   production engine never calls `Ren_Present_PushBlitGate()`, so the stored gate after the
   first present is `0` (blit), not the retail-init `1` (flip). That is harmless today but
   would be the wrong default for a future flip-capable backend until a push/menu mapping
   is wired.
6. **No position/angle/FOV/listener regression.** Origin `432`, yaw `-90`, pitch `-65`,
   faces `5266` are identical to the prior audit baseline. `camera_follow_step`, the FOV
   assignment, and `publish_audio_listener` are unchanged in this commit.

### Findings after the fixes

| ID | Severity | Status | Finding |
|---|---|---|---|
| F1 | Low (doc) | **Partially fixed** | `engine_frame.c` top-level now correctly says `WIRED (VALUE + LOOPBACK TRANSPORT)` and discloses the overwritten player angle fields. But `src/engine/camera/camera.h:29-42` still says "The view-angle hop is pinned" and "The ONLY step still synthesized is the camera entity ANGLE SOURCE", which the detailed loopback section (`:274-281`) contradicts. |
| F2 | Low (coverage) | **Partially fixed** | The trace now reports the applied value and is a usable discriminator, but nothing automates the assertion (no test parses the trace), and `camera_transport_test.c` still re-implements the glue in `mirror_to_clactors`/`copy_only_view_pitch`/`step_actor`. The Makefile comment claiming "not a re-implementation" is therefore overstated. |
| F3 | Low (build hygiene) | **Unfixed** | `camera_transport_test.c:33`'s `static void check(...)` is still unused; the build still emits `-Wunused-function`. |
| F4 | Low | Unchanged | The transport overwrites the player record's `+0x0c/+0x10`; no current consumer. Disclosed in the engine-frame header. |
| F5 | Open | Unchanged | Retail camera-entity-index → console-player-index routing unresolved; loopback is a disclosed approximation. |
| F6 | Low (doc) | **New** | `research/notes/verification/pal-present-gate.md:104-106` still says `engine_frame`/`phase_present` "only calls `PAL_Video_Update`" and "leaves the runtime gate at PAL `1`". That is now false: `phase_present` calls `Ren_Present_SyncBlitGate`, so the stored gate is `0`. Update the residual. |
| F7 | Trivial | **New** | `.gitignore` lists `src/engine/camera/tests/camera_transport_test` twice (duplicate line). |

### Verdict

**PASS WITH FINDINGS.** The commit delivers the claimed behaviour: the record write is
load-bearing, the trace now observes the applied pitch (mutation `-65 -> -90`), the headline
wording in `engine_frame.c` is corrected, and the requested suites/boundary/headless runs
pass. Remaining work is documentation consistency (`camera.h` "pinned/ONLY", stale
`pal-present-gate.md` residual), test hygiene (unused `check()`, test still mirrors glue),
and the gate-orientation residual (production sync stores `0`; no push). None is a functional
regression or a reason to revert.
