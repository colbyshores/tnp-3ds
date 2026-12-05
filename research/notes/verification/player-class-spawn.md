# Adversarial verification — player-class spawn slice

- Verifier: `litellm/deepseek-v4.1-flash` (variant: high)
- Date: 2026-12-05 (re-verification after fixes)
- Scope: the changed regions for PS-F1..PS-F4 — `World_SetPreMotion` /
  `world_motion.c`, `engine_player_pre_motion`, the `p_Cmd*` registration and
  publication, the spawn flag/pcsav ordering, `pc_zero_like`, and the new
  synthetic pre-motion test.
- Mode: read-only. Ghidra untouched; `/mnt/nas/Vaults` untouched. Only this
  verification note was edited.
- Verdict: **PASS WITH LOW RESIDUAL FINDINGS** — PS-F1 and PS-F2 are fixed;
  input now wins at the motion boundary, the remaining spawn-origin block is a
  geometry/spawn-placement issue rather than an input-wiring gap. PS-F3 is only
  partially fixed (one stale inline comment remains) and PS-F4 is documented.
  Two new Low items are test/defensive gaps, not regressions.

## Command results (exact)

- `make -C src/engine` → compiled and linked `tnp_engine`, exit 0.
- `make -C src/engine boundary` → `engine-object undefined symbols:` (empty),
  then `PAL boundary OK`, exit 0.
- `make -C src/engine/world/tests -f Makefile.world check` → exit 0:
  - `world_selftest: 268 checks, 0 failures`
  - `world_motiontest`: all checks passed, including
    `pre-motion hook can drive a zero-velocity mover: x=9.90000`
  - `world_script_selftest: 13 checks, 0 failures`
- `timeout 120 ./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames 3`
  → exit 0. `/tmp/kilo/player_spawn_3f_reverify.log`:
  - `PLAYER: player_spawn rc=0 health=599 routine=35798`
  - `PLAYER: spawned at startspot slot 258 at 960,-824,48`
  - `frame 3 ...` present; no `VM fault`, `unregistered`, or error lines.
  - No `PREMOT` line: this headless run held no input, so the live A-key
    evidence remains coordinator-supplied rather than reproduced here.

## Finding status

| ID | Previous severity | Status | Evidence |
|----|-------------------|--------|----------|
| PS-F1 | High | **FIXED** | Input intent is now applied by `engine_player_pre_motion` inside `world_motion_apply` after the script tick and before the PD-W7 gate/gravity/friction. `p_Cmd*` is registered and published. Coordinator live evidence `PREMOT set v=(-200.0,0.0,0.0) yaw=-1.57` confirms the hook runs; the post-tick `(-16,50,0)` is the slide projection against the spawn cubicle, not a failed input publication. The synthetic test drives a zero-velocity mover to `x=9.90000`. |
| PS-F2 | Medium | **FIXED** | Pre-service now applies only `flags \|= 0x04000000` and `spawner = -1`; after `World_RunActorType(..., "player_spawn")` the port applies `flags &= ~4; flags \|= 0xa0` and `+0x120 \|= 0x4000`. This matches retail `P_SpawnPlayer` ordering (`tnp_decompiled.c:70767-70779`). |
| PS-F3 | Low | **PARTIALLY FIXED** | The function header now correctly says entity references compare as their slot index and strings/code have no ordering against zero. The inline comment at `vm.c:762` still calls entity index 0 the "miss sentinel"; the finder miss is `-1` (`prims.c:2059-2090`) and entity 0 is the out-of-range clamp (`vm.c:35-36,1253-1265`). Behaviour is fine; the phrase is still misleading. |
| PS-F4 | Low (latent) | **FIXED / DOCUMENTED** | The spawner write now documents `-1 - playerIndex` and that the single local player is index 0, so `-1` is exact for this port. The hardcode remains latent for any future nonzero player index. |
| PS-F5 | Low (new) | **OPEN — defensive ordering** | `world_motion.c:82-88` rejects non-finite velocity before the pre-motion hook at `:90-97`. A script-written NaN/Inf therefore blocks the input override instead of letting the hook replace it. No shipped path was observed writing such a velocity; latent. |
| PS-F6 | Low (new) | **OPEN — test gap** | `world_motiontest.c:294-309` disables gravity and friction, uses a zero-velocity mover, and asserts only `x`. It does not assert Z preservation, non-player isolation, gate interaction, or the console-open bypass. The hook itself passes the intended zero-velocity case. |

## PS-F1 re-verification (input at the motion boundary)

- `World_SetMotion` installs the motion hook and `World_SetPreMotion(&g_world,
  engine_player_pre_motion)` installs the input seam (`engine_subsystems.c:923-929`).
- `world_motion_apply` reads the entity velocity, calls `preMotion`, re-reads the
  velocity, then evaluates the PD-W7 gate (`world_motion.c:82-104`). Gravity,
  friction, the ground probe, and `Phys_SlideMove` run after the gate.
- `engine_player_pre_motion` filters to the player slot and non-console input,
  reads the published input intent, rotates it by the player's current script
  yaw, writes X/Y, and preserves the existing Z (`engine_subsystems.c:710-727`).
- The `p_Cmd*` block is registered at `engine_subsystems.c:1147-1158` and
  published each normal input phase after `Input_Frame`
  (`engine_frame.c:209-210`); the console path publishes zeros
  (`engine_frame.c:154`).
- Conclusion: input wins at the motion boundary. The remaining origin block is
  the collision/slide result at the spawn cubicle, a separate geometry or
  spawn-placement problem. It is not evidence that input is still ignored.

## New-defect checks requested

- **Ordering vs gate/gravity/friction: PASS.** The hook runs before the gate and
  before gravity/friction. The synthetic zero-velocity mover proves the gate no
  longer suppresses input-driven motion.
- **Z preservation: PASS in code.** The hook reuses `vel[2]`
  (`engine_subsystems.c:724-727`); it does not zero or recompute vertical
  velocity. The synthetic test does not exercise this.
- **Non-player entities: PASS.** The world hook is global, but the engine
  callback returns unless `slot == Engine_FindPlayerSlot()`
  (`engine_subsystems.c:715-716`), so other movers are unaffected. Latent
  caveat: player identity is slot-based, so a destroyed player's slot could be
  reused and still be treated as the player until `Entity_IsLive` fails.
- **Console-open bypass: PASS for engine input.** The callback returns while
  the console UI is open; `phase_input` publishes zero `p_Cmd*` values and
  stops horizontal velocity on the opening frame
  (`engine_frame.c:152-173`). Script-driven motion can still occur after that
  frame by design ("console owns input; script may steer"), but input does not
  leak through the pre-motion hook.
- **Synthetic test: PASS for its stated case.** It verifies a zero-velocity
  mover is driven by the hook; its coverage limits are PS-F6.

## Not verified

- The live held-A `PREMOT` trace was not reproduced in this headless run; the
  coordinator-provided `(-200,0,0)` / `(-16,50,0)` evidence is accepted as
  supplied.
- The exact map brush/placement that keeps the spawn origin blocked was not
  independently traced; the velocity projection and the static 3-frame spawn
  are consistent with a geometry/spawn-placement issue, not input loss.
- The `p_Cmd*` name-to-index mapping used by `player_ai` remains open in
  `world.c`; registration and publication are confirmed, but which globals the
  routine actually consumes was not re-derived.
- Multi-player and save-game spawn paths, and slot-reuse identity after player
  destruction.
