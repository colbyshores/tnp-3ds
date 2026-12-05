# Verification — follow-camera POSITION wiring (`engine_frame` → `camera` → render/audio)

**Verifier model:** `litellm/deepseek-v4.1-flash` (variant high)
**Date:** 2026-12-05
**Subject (workspace, not committed):** `src/engine/engine_frame.c` (follow step / caller / cache / render /
listener), `src/engine/camera/camera.c`, `src/engine/camera/camera.h`,
`src/engine/camera/tests/camera_test.c`, `src/engine/scene/scene.c`/`scene.h`,
`src/engine/engine_subsystems.c`; cross-checked against `research/notes/analysis/camera-pcode.md`,
`camera.md`, `physics-collision.md`, `research/notes/verification/camera-pcode.md`,
`camera-position.md`, and the read-only export
`~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`.
**Verdict:** **PASS WITH FINDINGS** — the shipping follow position is genuinely wired: the player's post-tick
pose drives the recovered §7 spring once per frame, the result is cached and used by *both* the renderer and the
audio listener, and the service/caller integrate exactly once. The port is **not retail-phase-faithful**: it
consumes the service's new velocity in the same frame, while retail's actor tick consumes it on the next frame.
The visible consequence is a bounded one-frame lead (exactly `player_v * dt` on an XY snap; one spring step
otherwise). One **Low** documentation defect in `heightAdjust`, one **Low** set of wrong decomp citations in the
bridge disclosure, and test / robustness gaps remain. No functional desync of pan/culling/listener was found.

**Method.** Read the live wiring and tests; read the exported decompilation read-only (no Ghidra, no writes);
walked the retail `VP_Frame` order and the angle bridge directly in that export; ran the camera tests, the
engine boundary check, and an order simulation of the test loop vs the engine loop. The only file created or
modified is this note. `camera-position.md` is cited where it already settled a module-level point; this note is
about the later **engine wiring**.

---

## 0. Direct answers to the audit questions

1. **Is the caller integration exactly once, with sane seed/no-player resets?** Yes. `camera_follow_step`
   (`engine_frame.c:147-204`) calls `Camera_Follow` once (`:192`) and then advances `pos += vel*dt` on all three
   axes once (`:196-198`). The service writes position only on a snap and velocity otherwise (`camera.c:66-100`),
   so the caller does exactly one integration per frame (the snap's copied velocity is integrated once; retail's
   actor tick does the same next frame). First live player seeds from `Scene_FollowCamera` (`:168-181`); no live
   player clears `g_cam_follow_ready` and `g_cam_origin_ready` (`:156-160`).
2. **Are the disclosed bridge citations correct, and does `self[52]` "DOES reach" the view?** The substantive
   axis mapping is confirmed, but the **line citations are wrong** and the "DOES reach the view mirror" wording is
   **overstated**. See F6 and §6. Actual mapping: entity pitch `+0xa8` ← dest `+0xd0` at rate `+0xc4`; entity roll
   `+0xac` ← dest `+0xd4` at rate `+0xc8` (200 decimal); entity yaw `+0xa4` ← dest `+0xd8` at rate `+0xcc`
   (`Actor_MoveToPositionThink`, decomp body `100991-101105`). The pcode destination reaches the entity angle, but
   the entity→client-record (`camRec+0x10/+0x0c`) copy that the view reads is still the unresolved link.
3. **Is `momentumMax = 300` actually pinned?** The value is pinned: `0x43960000` = 300.0 registers `a_momentummax`
   at decomp line **99** (`CON_AddVariable(&DAT_006e9600,"a_momentummax",0x43960000,0)`), and the same literal is
   `PHYS_PH_SLOPESLIDE_DEFAULT` (`physics.h:256`). There is **no separate startup write** changing it. The
   `nat[12] → a_momentummax` name binding is asserted in `camera-pcode.md` §2 and was not re-derived here; the
   prior module audit called the `nat[12]` default "not pinned", so the engine closure rests on that binding.
   The comment's citation "decomp 97" is wrong (99) — see F6.
4. **Do the camera tests cover the caller constant and frame order?** **No.** Test 15 passes `300.0f` directly and
   the test binary links only `camera.c` (`tests/Makefile`), so mutating `FRAME_CAMERA_MOMENTUM_MAX` is not
   detected. Test 14 advances the player *after* the camera, the inverse of the engine order; an order simulation
   gives final `camera.x − player.x = 0` for the test order and `5.0` (`v*dt`) for the engine order. See F3.
5. **Does the origin override desync pan/culling/listener?** No. Only `cam.origin` is replaced
   (`engine_frame.c:558-563`); yaw/pitch/roll and FOV come from `Scene_FollowCamera` and are untouched. Culling and
   projection use the same `camPos` (`scene.c:1584,1632,1644`). The listener uses the cached origin
   (`engine_frame.c:287-291`) and the entity-yaw-derived pan, the same yaw source as the render yaw
   (`scene.c:156`; `rig.playerYawDeg = entity yaw` at `engine_frame.c:128`). The listener's nominal `−π/2`
   pan offset is the existing calibrated convention (the spawn fallback is `FRAME_PAN_PI` for spawn yaw `−90°`),
   not a new desync. See §7.

---

## 1. What is wired (positive result)

1. **Called once per frame, after the world tick.** `Engine_Frame` runs `phase_demo_cmds` … `phase_server_update`
   (`World_Tick` at `engine_frame.c:447`), then `camera_follow_step()` at `:726`, then `phase_render` at `:741`.
   The follow step reads the player's post-tick origin and velocity (`:172-183`).
2. **The follow formula is the sanctioned §7 position subset.** Desired XY = player XY; desired Z =
   `player.z + 384` (floor-clamped to `player.z + height + 128`, capped at `999999`); Z rate 5 / slew
   `{1200,2400}` with `speed < momentumMax/2`; XY rate 7.5; XY snap when `d < 2*radius`; strict `>`/`<` reach
   snaps (audit L2); XY snap copies target position **and** velocity (audit L1); Z snap writes position and zeroes
   velocity. See `camera.c:24-100`, `camera.h:36-72`.
3. **Correct entity fields.** `t.height = Entity_GetFloat(e, 56)` (`+0xe0`) and
   `t.radius = Entity_GetFloat(e, 55)` (`+0xdc`) match `entity.h:230-231` and `world_motion.c:51-52`.
4. **Seed and reset are sane.** First live player seeds from the calibrated overhead pose (`:168-181`); no live
   player invalidates the cache (`:156-160`). The renderer falls back to the same scene pose when the cache is not
   ready.
5. **The cached origin is the rendered eye and the audio listener origin.** `phase_render` builds the view with
   `Scene_FollowCamera` and overrides only `cam.origin` with `g_cam_origin` (`:558-563`) before
   `Engine_SyncClactors`. The listener is published post-tick from the same cache (`:278-294`). There is no
   second camera origin path.
6. **No double integration.** `Camera_Follow` computes velocity and writes position only on a snap
   (`camera.c:24-100`); `camera_follow_step` advances `pos += vel*dt` once (`engine_frame.c:196-198`). That is one
   integration per frame. The pcode service does not integrate non-snap Z (the `newz` is only used for the snap
   test; `camera-pcode.md` §4.2).
7. **`momentumMax = 300.0f`** (`engine_frame.c:102`) is `0x43960000`; registration at decomp line 99; corroborated
   by `physics-audit.md` and `physics.h:256`.
8. **Boundary.** `make -C src/engine boundary` → `PAL boundary OK`; the camera object imports only
   `atan2f cosf sinf sqrtf` (`camera-position.md` §5).

---

## 2. Findings

| # | Sev. | Location | Finding | Decisive evidence |
|---|------|----------|---------|-------------------|
| **F1** | **Moderate** | `engine_frame.c:192-198`, `:726`, `:558-563`; retail `VP_Frame` | **Integration phase is one frame early.** The port calls the service and integrates its new velocity in the same frame; retail's actor tick integrates the camera position *before* the service, so the velocity the service computes at frame N is consumed by the actor tick at N+1. On an XY snap the port leads retail by `player_v * dt`; on non-snap frames by one spring step. Phase error, not double integration. | Retail order (decomp): `Actor_TickEntities` call at `116477`, `CAM_UpdatePosition` at `116480`, `CL_UpdateConsolePlayerCamera(0)` at `116550`, `R_RenderFrame` at `116553` (parallel render path at `116276/116279/116349/116352`). `Actor_TickEntities` is the sole caller of `PH_PhysicsStep` (decomp `1434`, `1448`), which integrates pooled entity position from velocity `+0x74..+0x7c`. The service sets velocity and writes position only on a snap; no other integrator exists between the camera update and the view copy. Port order: `World_Tick` `:447` → `camera_follow_step` `:726` → `Camera_Follow` `:192` → `pos += vel*dt` `:196-198` → `phase_render` `:741`. |
| **F2** | **Low** | `engine_frame.c:188` | **Wrong `heightAdjust` justification.** Comment says `/* aimdown adj trigger unpinned (§6.3) */`. The trigger is **V-pinned**: `player.pitch < 0 → adj = -64` (`camera-pcode.md` §3; pcode `0x1169c-0x116be`; prior audit F5). §6.3 is the §4.1 Z-hold flag sub-mode, not the pitch adj. Passing 0 is correct **now** because the port has no live pitch (probe: player `+0xa8 = 0`; input writes yaw only). Fix the comment when a pitch source exists. | `camera.h:58-60` already says the selection is V-pinned and `heightAdjust` is an input because its pitch source is the unresolved view bridge (§6.1); `engine_frame.c:188` contradicts it. |
| **F3** | **Low** | `camera_test.c:353-374`, `:381-397` | **Test 14 reverses the engine order and has coverage gaps.** It calls the camera then advances the player; the engine advances the player first. Simulation: test order final diff `0`, engine order diff `5.0` at `dt=0.05`, `v=100`, `radius=16`; the `<= 10` assertion passes either way. The Y integrator is never exercised (Y=0); the caller constant is not linked (test 15 hardcodes `300.0f`); no nonzero `heightAdjust`; no caller-level speed→slew test. | Source read + exact-loop simulation. `mak_target` velocity defaults 0; `make` links `camera_test.c camera.c` only. |
| **F4** | **Low** | `engine_frame.c:151`, `camera.c:66-100` | **Unclamped spike `dt` is a robustness risk for the XY spring** (not a proven retail mismatch). The XY non-snap update is `pos += vel*dt` with `vel ≈ 7.5*d`, an amplification of `7.5*dt`; for `dt > 2/7.5 ≈ 0.267 s` a step overshoots and may oscillate/diverged unless `d < 2*radius` catches it. | Headless observed a 381 ms second frame (no XY motion). Retail's frame-time clamp is not established, so this is a robustness residual, not a proven port-vs-retail difference. |
| **F5** | **Info / residual** | see §6 | Unpinned/secondary residuals, none a current functional failure: `target.speed` provenance; hardcoded `heightPreset = 384`; seed `384.457` vs preset `384`; view angles still fixed `-65°`; pre-tick listener stale by one frame; pcode returned state word not modeled; no runtime map-change reset. | See §6. |
| **F6** | **Low** | `engine_frame.c:31-40`, `camera.h:55`, `engine_frame.c:102`, `camera_test.c:381` | **Wrong decomp line citations in the bridge/test comments.** The bridge says the actor-angle slew is `decomp 97690-97784`, called at `1419`; actual `Actor_MoveToPositionThink @ 0046f1b0` is at `100972` (body `100991-101105`), called at `1447`. It says the view copy is `19227-19229`; actual copies are `19315-19317` (yaw `camRec+0x0c`=`pfVar9[3]`, pitch `+0x10`=`pfVar9[4]`, roll `+0x14`=`pfVar9[5]`). It cites `decomp 97` for `a_momentummax`; actual line `99`. The same "decomp 97" appears in `camera.h:55`, `engine_frame.c:102`, and the test-15 comment (`camera_test.c:381`). | Read-only decomp read. The substantive claims survive; the traceability citations do not. The `hotpath.csv` row 23 same-index axis summary is also wrong (see §6). |

---

## 3. F1 — the phase divergence in detail

### 3.1 Retail pipeline (decomp-confirmed)

`VP_Frame` runs, in order:

```
116477  Actor_TickEntities();          // Actor_MoveToPositionThink + PH_PhysicsStep (integrate pooled pos)
116480  CAM_UpdatePosition();          // CameraUpdatePosition service: sets camera vel; snap writes pos
...
116550  CL_UpdateConsolePlayerCamera(0); // copies camera pos/angles to the client view
116553  R_RenderFrame();
```

A second render path at `116276/116279/116349/116352` has the same order. `Actor_TickEntities` is the sole
caller of `PH_PhysicsStep` (`1434`, `1448`), which integrates the pooled entity position from velocity
`+0x74..+0x7c`. Therefore the camera position rendered at frame N is the position produced by the actor tick at
the **start** of frame N, i.e. it integrates the velocity the service computed at **N−1**. The service's new
velocity at N is not integrated until the actor tick at **N+1**. The service's snap position writes at N *are*
visible at N (they happen after the tick, before the view copy).

### 3.2 Port pipeline

`World_Tick` (`engine_frame.c:447`) advances the player; then `camera_follow_step` (`:726`) runs
`Camera_Follow` (`:192`) against that player and immediately does `pos += vel*dt` (`:196-198`); then
`phase_render` (`:741`) uses the cached origin (`:558-563`). So the port's view at N uses the velocity computed
at **N**.

### 3.3 Consequence

* **XY snap frame.** The service snaps `pos = player` and copies the player velocity (L1); the port then adds
  `player_v*dt`. Retail's view at N is at the player; its copied velocity is integrated at N+1. **Port leads by
  `player_v*dt`** — 5 units at 100 u/s and 20 Hz, 1.667 at 60 Hz. The copy is not slew-clamped.
* **Non-snap frames.** The port applies the new spring velocity one frame early; steady tracking has a one-step
  lead. The Z snap zeroes `vel.z`, so the Z lead is zero on a snap; the XY spring has no equivalent zeroing.
* **No double integration.** Both pipelines integrate once per frame. The difference is *when* the new velocity is
  consumed; the service's snap is a position write, not an integration.

### 3.4 Why the test does not catch it

Test 14's loop:

```c
Camera_Follow(&c, &t, &p);          /* t.pos = current px */
c.pos.x += c.vel.x * p.dt;          /* new velocity applied */
px += 100.0f * p.dt;                /* player advances AFTER */
```

The engine does the opposite (`World_Tick` first, camera second). Simulation of the exact test loop gives final
`c.pos.x - px = 0`; the engine order gives `5.0` at the same `dt=0.05`, `v=100`, `radius=16`. The `<= 10`
assertion passes either way, so the test neither mirrors the engine nor discriminates the phase.

### 3.5 Recommendation

Either (a) **defer the integration** to match retail: at the top of the follow step, integrate the *stored*
velocity from the previous service call, publish/cache that position, then call `Camera_Follow` and store its new
velocity for the next frame (snap position writes still take effect immediately); or (b) if same-frame
integration is an accepted simplification, **disclose it** in `engine_frame.c`/`camera.h`, record the expected
`v*dt` lead, and add an assertion for it. Option (a) matches the recovered pipeline.

---

## 4. F2 — the `heightAdjust` comment

`camera-pcode.md` §3 pins the selection:

```
adj = player.pitch < 0 ? -64 : 0
```

`camera.h:58-60` (also `:147-149`) correctly says the selection is V-pinned and `heightAdjust` is an input because
its *pitch source* is the unresolved view bridge (§6.1). `engine_frame.c:188` instead says the *trigger* is
unpinned and cites §6.3 (the §4.1 Z-hold flag sub-mode). That is wrong on both counts.

Why passing 0 is nevertheless correct **now**:

* The port has no live pitch signal: `Input_Frame` updates yaw only, and the pinned spawn `STARTSPOT06` has no
  pitch key. The prior read-only gdb probe found player `+0xa8 = 0.0` at the first follow step.
* The `Scene_FollowCamera` fixed `-65°` tilt is the calibrated level-case view; it is not changed by the position
  wiring.

When a pitch source is added, compute `adj` from the player pitch and pass it; the service already supports
`{0, -64}`. Documentation/latent behavior, not a current visual error.

---

## 5. F3 — test coverage and order

* **Order.** Test 14 advances the player after the camera step; the engine advances the player before it. The
  comment "Mirrors engine_frame.c camera_follow_step" is false in the one respect that matters.
* **Y axis.** The only caller-level XY test has `y = 0` and `t.vel.y = 0`; deleting `c.pos.y += c.vel.y*dt` is not
  detected.
* **Caller constant.** Test 15 passes `300.0f` directly; it does not compile or link `FRAME_CAMERA_MOMENTUM_MAX`,
  so mutating the caller's constant (e.g. to 304) would still pass.
* **`adj`.** No test passes a nonzero `heightAdjust`.
* **`target.speed`.** The caller computes 3D `|v|` (`engine_frame.c:184`); no caller-level test checks the
  speed-to-slew selection against a velocity vector.

The service-level suite is strong (51 checks, 0 failures in this session; mutations removing X integration fail 2,
removing Y integration fails 0, removing Z integration in test 14 fails 0, changing the `0.5f` slew factor to
`0.49f` fails 2). The gaps above are the caller wiring, not the recovered service math.

---

## 6. F6 — decomp citations, axis mapping, and the "DOES reach" claim

Read-only `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`:

* **`a_momentummax` registration:** line **99**, `CON_AddVariable(&DAT_006e9600,"a_momentummax",0x43960000,0)`.
  The "decomp 97" citations in `camera.h:55`, `engine_frame.c:102`, and the test-15 comment are wrong.
* **`Actor_MoveToPositionThink`:** header `100972` (`@ 0046f1b0`, size 922, callers 1), body `100991-101105`,
  called from `Actor_TickEntities` at `1447` (not `1419`; the `97690-97784` range is unrelated).
* **Actual axis mapping (body):**
  * entity `+0xa8` ← dest `+0xd0`, rate `+0xc4`, arrival message `0x39`;
  * entity `+0xac` ← dest `+0xd4`, rate `+0xc8` (200 decimal), message `0x3a`;
  * entity `+0xa4` ← dest `+0xd8`, rate `+0xcc`, message `0x38`.
  The function's own header comment ("origin +0xa4/+0xa8/+0xac toward +0xd0/+0xd4/+0xd8") reads same-index and is
  wrong; `research/notes/names/hotpath.csv` row 23 repeats that same-index summary and conflicts with the actual
  rotated mapping above. The pcode `self[52]` (`+0xd0`) is therefore the entity **pitch** input; `self[54]`
  (`+0xd8`) is the entity **yaw** input.
* **`CL_UpdateConsolePlayerCamera`:** copies at `19315-19317`: view yaw = `pfVar9[3]` (`camRec+0x0c`) →
  `DAT_006b8088`; view pitch = `pfVar9[4]` (`camRec+0x10`) → `DAT_006b811c`; view roll = `pfVar9[5]`
  (`camRec+0x14`) → `DAT_006b808c`. Roles confirmed by the view-matrix setup (`120086-120118`) and the audio pan
  using `DAT_006b8088` (`107732`, `107753`). The bridge's "19227-19229" citation points at the player-index scan,
  not the copy.
* **"Does `self[52]` reach the view mirror?"** The pcode destination `+0xd0` reaches the **entity** pitch `+0xa8`
  via `Actor_MoveToPositionThink`. The view reads `camRec+0x10`, and the entity→client-record
  (`+0xa8→camRec+0x10`) copy is still the unresolved link (a). So the header's "self[52] DOES reach the entity
  angle the view mirror reads" is true only up to the entity angle; the final entity→view-record copy is not
  pinned. Reword to: "the pcode destination reaches the entity pitch; the entity→view-record copy remains
  unresolved."

The rest of the bridge disclosure is accurate: the pcode pitch is `self[52]` (`+0xd0`), yaw `self[54]` (`+0xd8`),
and the view still uses `Scene_FollowCamera`'s calibrated `-65°` tilt rather than re-deriving it.

---

## 7. Desync check: pan / culling / listener / map change

* **Render origin.** Only `cam.origin` is overridden (`engine_frame.c:558-563`); `Scene_FollowCamera`'s
  yaw/pitch/roll and FOV remain (`scene.c:147-167`). No desync between position and orientation.
* **Culling/projection.** `scene.c` sets `camPos` from the override origin (`:1584`), calls
  `Proj_SetCameraOrigin(camPos)` (`:1632`), and culls with `World_CollectFaces(&view, &camPos, ...)` (`:1644`).
  The same origin is used for draw and cull.
* **Audio listener.** Post-tick publish uses `g_cam_origin` when ready (`engine_frame.c:287-291`) and the entity
  yaw for pan (`a[0] - π/2`); the render yaw is the same entity yaw (`rig.playerYawDeg` at `:128`). The `−π/2`
  pan is the existing calibrated convention (spawn fallback `FRAME_PAN_PI` for spawn yaw `−90°`), not a new
  desync. The pre-tick publish (`:278-294` fallback path / earlier tick) is one frame stale for sounds started
  inside the tick; disclosed, not a rendered-position error.
* **Map change.** No runtime map-change path exists: `MAP_Init` is a subsystem init (`engine_subsystems.c:1309`)
  run once by `Engine_InitSubsystems` (`:1324-1337`); the registered console commands are `echo`, `help`, `quit`,
  `menu`, `exec` (`:1194-1198`), and `"map"` is a subsystem name, not a command. So there is no stale-follow
  scenario today. **Residual:** `MAP_Shutdown` does not reset `g_cam_follow_ready`/`g_cam_origin`; if a runtime map
  change is added and the player slot is recreated live without a no-player frame, the spring could carry across
  maps. Reset on map load then.

---

## 8. F5 — residuals and out-of-scope disclosures

* **`target.speed` provenance.** `camera-pcode.md` §4.2 writes `target.speed` but does not transcribe the operand;
  the port uses `sqrt(vx²+vy²+vz²)`. `actor-entity.md:78` identifies `+0x10` as a float **speed** member; the port
  does not maintain it. The only effect is the 1200/2400 slew selection at `momentumMax/2 = 150`. Info.
* **Height preset.** The port passes `384` (`FRAME_CAMERA_HEIGHT_PRESET`, `:91`; used at `:187`); retail selects
  `{384,256,128}` from the engine flag word `slot[-5]` (`camera-pcode.md` §3). The normal-play flag bits are not
  modeled; 384 is the pinned default and the service tests cover all three presets. Residual/Info.
* **Seed 384.457 vs preset 384.** `SCENE_FOLLOW_HEIGHT_DEFAULT = 384.457` (`scene.h:145`) is the calibrated
  fallback eye offset; the follow target is `player.z + 384`. The 0.457 is a startup transient and converges.
* **View angles.** `phase_render` still uses `Scene_FollowCamera`'s player yaw + fixed `-65°` (`:558`); the pcode
  `self[52]` look-down and the entity-angle slew are not wired. The file header discloses this. The position is
  correct; the camera is not yet fully angle-faithful, which is outside this position-wiring task.
* **Returned state word.** The pcode returns `local3` (`nat[1]`), including the post-spring `local3 |= 1536` step
  (audit L7). The port does not model the returned state word; it feeds branches outside the §7 position subset.
* **Retail clock/clamp.** The retail frame-time source and any clamp are unresolved; F4 is a robustness residual,
  not a claimed port-vs-retail mismatch.

---

## 9. Verification matrix

| Check | Result |
|---|---|
| `cd src/engine/camera/tests && make test` | **51 checks, 0 failures**. |
| Mutation: remove X integration (test 14) | 2 failures (gross positional error detected; the 5-unit phase is not). |
| Mutation: remove Y integration | 0 failures (Y is zero in every test). |
| Mutation: remove Z integration from test 14 | 0 failures (Z is settled; test 12 covers service/caller Z separately). |
| Mutation: slew `0.5f` → `0.49f` | 2 failures. |
| Order simulation (`dt=0.05`, `v=100`, `radius=16`, 200 steps) | test order `diff=0.000000`; engine order `diff=5.000000`. |
| `make -C src/engine boundary` | `PAL boundary OK`. |
| Retail `VP_Frame` decomp order | `Actor_TickEntities` `116477` → `CAM_UpdatePosition` `116480` → `CL_UpdateConsolePlayerCamera(0)` `116550` → `R_RenderFrame` `116553`; `PH_PhysicsStep` calls only at `1434/1448`. |
| Angle bridge decomp | `Actor_MoveToPositionThink` `100972/100991-101105`, caller `1447`; view copy `19315-19317`; roles confirmed at `120086-120118`. |
| Momentum registration decomp | `a_momentummax` `0x43960000` at line `99`; `PHYS_PH_SLOPESLIDE_DEFAULT` at `physics.h:256`. |

**Not verified:** retail frame-time clamping; the `target.speed` operand; the engine flag word that selects
256/128; the `nat[12] → a_momentummax` name binding (asserted in `camera-pcode.md`, not re-derived here); the
entity→client-record angle copy (residual a). These are stated as limitations, not silently assumed.

---

## 10. Verdict and recommendation

**PASS WITH FINDINGS.** The follow-camera position is not a stub: the player's live post-tick pose drives the
recovered §7 spring every frame, the result is the rendered eye and the audio listener origin, and there is no
double integration. The material gap is the **integration phase**: same-frame in the port, next-frame in retail,
yielding a one-frame lead (exactly `player_v*dt` on an XY snap; 5 units at the test's 100 u/s, 20 Hz). The
`heightAdjust` comment is wrong about *why* 0 is passed (the trigger is pinned; the pitch source is not live), and
the bridge disclosure has several wrong decomp line citations and one overstated "DOES reach the view mirror"
claim. Test 14's player-after-camera order hides the phase, and the caller's Y axis, `adj`, and momentum constant
are uncovered. The unclamped spike `dt` is a robustness residual, not a proven retail divergence.

**Ship-blocking:** none for the current headless/level-case behavior. **Before trusting the camera as
retail-faithful:** defer the integration (F1) or disclose and assert the lead, fix the `heightAdjust` comment (F2),
correct the bridge/test decomp citations and reword the "DOES reach" claim (F6), correct test 14's order and add
Y/adj/constant coverage (F3), and clamp or document `p.dt` (F4).
