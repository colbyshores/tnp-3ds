# Brush-order verification (adversarial review)

Verifier model: `litellm/deepseek-v4.1-flash` (`deepseek-v4.1-flash`).

Subject: `evidence/change.diff` (commit e6dc59b, "brushes move before the actors, as in
0x402b80"). Specification: `evidence/tnp_decompiled.c` functions `FUN_00402b80`
(1344-1460), `FUN_00462920` (89310-89640), `FUN_004627e0` (89266-89310),
`FUN_0046f1b0` (97673-97810), `FUN_0046f0b0` (97607-97635), `FUN_00467c20`
(92353-93040), `FUN_00485160` (115479-115500), and `FUN_00402a60` (1288-1341).

Method: read-only review of the working tree plus a throwaway build/test copy under
`/tmp/kilo/audit_brush` (no source files in the workspace were changed other than this
note). All line numbers below are from the reviewed tree.

## Findings

### 1. HIGH — script-spawned (and first-frame) actors are unlinked from the actor grid when the new early brush pass tries to push them

Files:
- `src/engine/world/world.c:427-437` — `brushFn` now runs before the `motionFn` actor loop.
- `src/engine/world/world_effects.c:1460-1474` — `grid_upkeep()` (which is the only
  place that sets `ENTITY_FLAG_GRID_LINKED` for ordinary live actors that were not
  linked explicitly) still runs only at the end of `WorldEffects_Tick`, after
  `World_Tick` and after every actor move.
- `src/engine/entity/entity.c:515-556` — `Entity_Spawn` calls `Entity_Linked()` (timestamp
  only) but never sets `ENTITY_FLAG_GRID_LINKED`.
- `src/engine/entity/entity.h:298-301` documents that retail's `FUN_00401370` links the
  actor into the grid on creation and that the port omits that bit here.
- `src/engine/world/world_collide.c:1818-1823` — `brush_meets()` rejects any actor
  without `ENTITY_FLAG_GRID_LINKED` (`need = IN_USE | WC_F_SOLID | GRID_LINKED`).

Concrete failing input / interleaving:
1. A level script in loop 1 (or the level's initial `World_SpawnLevel` before frame 1)
   calls `Entity_Spawn` for a solid actor at `(120, -300, 0)`, radius 5, height 40 with
   velocity `(20, 0, 0)`. Slot is live, `Entity_Spawn` returned with flags
   `0x88000004` (no `0x4000`). The level's door brush is at x 0..100, y -304..-296 and
   is given velocity x = 200 and destination x = 200.
2. `World_Tick(dt = 0.25)` runs the script, then the new brush pass: `brushes_move` ->
   `poly_move` -> `WorldCollide_PushLinear`; `brush_meets` sees the spawned actor's
   missing grid bit and returns 0, so the brush does not shove it. The actor loop then
   moves the actor by its own speed (only `20 * 0.25 * 0.99 = 4.95` units) and its
   end-of-move `relink()` finally sets `ENTITY_FLAG_GRID_LINKED`.
3. Measured in a temporary probe in the throwaway copy:
   - fresh `Entity_Spawn` actor (grid bit clear): x = 120.00 before tick -> **124.95**
     after `World_Tick(0.25)` and after `WorldEffects_Tick(0.25)`; flags become
     `0x88004804` only after the actor's own move.
   - same actor with `ENTITY_FLAG_GRID_LINKED` set before the tick (what retail's
     `Actor_Init` does): **160.59** after the same tick, because the door push hits it.
4. Original: `FUN_00401370` links at spawn, so loop 2 (`FUN_00462920` for the brush)
   sees the actor and pushes it. Previous port order also masked this for moving
   spawned actors because loop 3 ran `relink()` before the old post-tick brush pass.
   With the new order that masking is gone.

Scope of impact: every script-spawned solid actor in the frame it is born, and every
level actor on the first simulated frame (because `WorldEffects_Install` calls
`grid_upkeep` before `World_SpawnLevel` has spawned anything). Moving brushes (lifts,
doors, trains, arms) will pass through such actors instead of pushing/crushing them.
This is a direct regression against the spec caused by moving the brush pass ahead of
`motionFn` without making spawn link synchronously (or running an actor-grid pass
between scripts and the brush pass).

### 2. MEDIUM — `S.brushesDone` is a one-bit "a World_Tick happened" latch, so an intervening `WorldEffects_Tick(0)` causes two brush moves (or a zero-dt tick suppresses a later positive-dt move)

Files:
- `src/engine/world/world_effects.c:1452-1458` — `brushes_hook` sets `S.brushesDone = 1`
  after moving brushes.
- `src/engine/world/world_effects.c:1460-1468` — every `WorldEffects_Tick`, including a
  `dt=0` sync, consumes the latch (`S.brushesDone = 0`) and otherwise calls
  `brushes_move(dt)` when it was 0.
- `src/engine/engine_level.c:241-254` — `save_take()` calls `WorldEffects_Tick(0.0f)`
  before snapshotting; `unlinked_restore()` also calls it at line 290.

Concrete failing interleavings (public API; no current engine call site puts these
between the two, see "Checked and found right"):
- **Double move if a save/sync is placed between the passes:**
  `World_Tick(&w, 0.25)` -> door rises to z=50 and sets `brushesDone=1`;
  `WorldEffects_Tick(0.0)` (e.g. `save_take`, or any caller syncing) skips the brush
  move and clears the latch; the frame's real `WorldEffects_Tick(0.25)` sees 0 and
  calls `brushes_move(0.25)` again -> door is at z=100 in a single simulated frame.
  With the new test door this is `z=0 -> 50 -> 50 -> 100`.
- **Suppressed move with dt=0 in `World_Tick`:**
  `World_Tick(&w, 0.0)` runs scripts and sets `brushesDone=1` (brushes move by zero);
  then `WorldEffects_Tick(0.25)` clears the latch and skips `brushes_move`, so the
  brush does not move for the positive `dt` at all.

Current engine production ordering avoids the double move (`engine_frame.c:717`
`EngineLevel_Frame()`/`save_take` runs before `World_Tick` at 731 and
`WorldEffects_Tick` at 735), so this is a latent public-API/ordering hazard rather than
a confirmed live-session failure; it is exactly the "save or load between the two"
case in the threat model and is easy to trigger from a future caller or a mid-tick
save hook.

### 3. LOW — stale comments/docs and test helpers still describe the old brush-after-actor order

Files:
- `src/engine/world/world_effects.h:21` — "WorldEffects_Tick once per frame, right after
  World_Tick, same dt"; line 60 says the same function does "Polyobj motion", although
  with effects installed polyobj motion now happens inside `World_Tick` via
  `brushFn`.
- `src/engine/world/world_collide_selftest.c:1118` — comment says "A brush pushes after
  the pass, as WorldEffects_Tick does"; the code being tested is a deliberate
  outside-pass push, but the rationale no longer matches the engine frame.
- `src/engine/tests/engine_level_selftest.c:45-54` and
  `src/engine/save/tests/save_selftest.c:44-53` — helper comments say "The per-frame
  order the engine must use", but the helper calls only `World_Tick` and never
  `WorldEffects_Tick`. With this change brushes now move in those helpers while
  subactors and `grid_upkeep` still do not, so the helpers do not mirror the engine
  and can hide order-dependent failures.

No runtime defect in the production path from these comments, but they are now
misleading and the two test helpers are further from the real frame.

### 4. LOW — the new test can fail, but it does not exercise the risky behavior the change introduces

File: `src/engine/pcode/tests/prims_query_selftest.c:665-697`.

What it does prove: with a fake `g_world.motionFn = order_probe` and no map/grids bound,
a slot lower than the door observes the door's z after an earlier `World_Tick`; the
test fails when the brush pass is moved back after the motion loop. I verified this in
the throwaway copy by swapping the two calls in `world.c`: it fails at line 690
(`1 failures`); restored, the suite reports `614 checks, 0 failures`.

What it does not test (so it would pass while each of these is wrong):
- real `World_Motion`/`WorldCollide` moving the actor in the same tick (its fake
  `order_probe` never reads the brush carry, never pushes/crushes, and never moves an
  actor);
- riding/carry: actor on a lift up/down, turning arm, or train stopping; +0x80/+0x8c
  freshness; +0x1b4 clearing/one-frame-stale carry;
- brush blocked/giving way, pushing/crushing, riding vs. pushing, or actor/brush
  destruction during the pass;
- script-before-brush ordering (there are no scripts in the test) and subactors after
  actors;
- actor-grid freshness (finding 1) or link order;
- `brushesDone` across save/load, level change, `dt=0`, fault/early return, demo
  playback or `--demo-follow`.

## Checked and found right

- **Loop order matches 0x402b80 in normal engine pairing.** `World_Tick` runs scripts
  (`world.c:401-426`), then `brushFn` (`world.c:427-431`), then actor `motionFn`
  (`world.c:432-437`); `WorldEffects_Tick` still runs subactors and `grid_upkeep` after
  (`world_effects.c:1460-1474`). Decompiled `FUN_00402b80` lines 1344-1425 is scripts,
  1433-1439 brushes (`FUN_00462920`), 1436-1457 other actors (`FUN_0046f1b0` then
  `FUN_00462920`), and 1433-1459 subactors. The port's subactor pass remains logically
  last, after actor motion.
- **Riding sees the current brush delta, not the previous frame's.** In the new order
  `poly_move` computes and stores `O_CARRY_VEL` from actual brush displacement and
  `O_TURN_DELTA` from actual rotation before returning (`world_effects.c:702-784`),
  and then the actor's `motion_step` runs `ride()` in the same tick
  (`world_motion.c:155-186`, `wants_to_move` 190-224). The spec's rider code in
  `FUN_00462920` (decomp 89400-89421) adds the brush's x/y carry (`+0x80/+0x84`, not
  z) and the turn offset (`FUN_004627e0`, 89266-89310), subtracts the brush yaw delta
  from the actor yaw, and clears `+0x1b4`. The port's `ride()` matches those operations:
  only `extra[0]`/`extra[1]` are added from brush carry, `WorldCollide_TurnOffset` is
  converted with `/dt`, and yaw is decremented by `turned[2]`. A rising brush therefore
  moves a standing rider through `WorldCollide_PushLinear` (vertical push), not through
  the ride carry; there is no double vertical move.
- **Stopping/leaving/standing cases in the common paths.** A slow/resting brush with
  no turn clears `O_CARRY_VEL`/`O_TURN_DELTA` before returning (`world_effects.c:723-730`),
  so a rider on a train that stops sees zero carry on the next actor pass. A rider that
  moves clears `+0x1b4` at the start of `ride()` (`world_motion.c:159-164`); carry is
  cleared after a successful move (`world_motion.c:291-294`, inside `motion_step`). The early return when a brush is flagged `F1_ON_GROUND` before the
  carry clear is duplicated from the spec's early sleep return (decomp 89337-89343) and
  is not introduced by this diff.
- **Faces and texture are not stale between passes.** `poly_move` runs before
  `poly_link(e, 0)` and `poly_texture(e)` in `brushes_move`
  (`world_effects.c:1436-1449`); `poly_transform` re-points/re-transforms all brush
  faces/planes/vertices and refiles the polyobj grid cell (`world_effects.c:376-480`)
  before the actor motion loop can trace them. The old post-tick `WorldEffects_Tick`
  path used the same `brushes_move` body. `WorldEffects_Tick` no longer re-links brush
  faces a second time when `brushesDone` is set, so there is no duplicate transform.
- **Script order relative to brushes is unchanged in the spec sense.** Scripts still
  run in loop 1 before brushes; a script that changes a brush origin/angle has that
  pose transformed in the brush pass before actor motion, matching 0x402b80. A brush
  observed by `find*`/trace primitives during loop 1 still sees last frame's transform,
  as in retail (scripts run before the brush pass).
- **Brush vs actor collision-list order.** `WorldCollide_PushLinear`/`_PushTurn` drop
  the mover's lists at entry and exit (`world_collide.c:2040-2060` and below), so the
  actor motion pass cannot retain a list built before the brush moved. `poly_move` links
  a moving brush with `Entity_Linked` (`world_effects.c:786-796`) before the actor
  motion loop; actors that move then relink after it, matching the original order of
  `FUN_00462920` -> `FUN_00402b80` loop 4's `FUN_402980`. This change improves brush
  link order relative to the old port order (where brushes linked after actors).
- **Destruction during the brush pass.** `brush_meets` excludes `ENTITY_FLAG_POLYOBJ`
  and requires `ENTITY_FLAG_IN_USE` (`world_collide.c:1818-1823`), so one brush cannot
  push/destroy another brush, and dead actors are ignored. Script-side
  `WorldEffects_OnDestroy` retires the brush and clears riders' `+0x1b4` before the
  brush pass; the first loop of `brushes_move` catches an owner destroyed through a raw
  `Entity_Destroy` callback-less path (`world_effects.c:1427-1435`). `shove()` and
  `push_linear` only move actors and post queued messages (`world_collide.c:1852-1880`);
  they do not run destruction during the pass.
- **Installation/uninstallation and normal flag lifecycle.** `WorldEffects_Uninstall`
  clears `brushFn` only if it still points at `brushes_hook` (`world_effects.c:1479-1485`)
  and `memset`s `S` including `brushesDone`; `WorldEffects_Install` calls uninstall
  first, sets the hook, and on `install_map` failure uninstalls again
  (`world_effects.c:1563-1573`). `World_Init` zeroes `brushFn` by `memset`
  (`world.c:91-104`). Normal engine frame `World_Tick` -> `WorldEffects_Tick` moves
  brushes exactly once; I ran `prims_query_selftest` (614 checks, 0 failures),
  `prims_motion_selftest` (308 checks, 0 failures), and `world_collide_selftest` in the
  throwaway copy.
- **Demo paths.** `EngineDemo` play mode (`engine_demo.c:243-264`) calls
  `WorldEffects_Tick(0.0f)` without calling `World_Tick`, so `brushesDone` is 0 and the
  fallback still syncs brush poses without moving them. `--demo-follow` runs the normal
  `Engine_Frame` -> `phase_server_update` path, so its `World_Tick`/`WorldEffects_Tick`
  pair consumes the latch once. `EngineDemo_Play` calls `EngineLevel_LoadForDemo` ->
  `replace_map` -> `WorldEffects_Uninstall`, clearing any prior latch.
- **Current save/load ordering does not trigger finding 2.** `EngineLevel_Frame` is
  called at `engine_frame.c:717`, before `World_Tick` at 731 and `WorldEffects_Tick` at
  735. `save_take()` (`engine_level.c:253`) and `unlinked_restore()`
  (`engine_level.c:290`) therefore run outside the window between the two passes in the
  production frame, and `EngineDemo_Stop`/level swap uninstall clears the flag. The
  defect remains an API/order invariant issue, not an observed live-session save bug.
- **`World_Tick` fault isolation still reaches the brush pass.** Script faults are
  recorded per slot and the loop continues (`world.c:413-426`), and the brush call is
  unconditional when `brushFn != NULL` (`world.c:430-431`); there is no early return
  between the script loop and the brush call.

## Resolution (coordinator, after the audit)

| Finding | Result |
|---|---|
| 1 | **Fixed**: `WorldEffects_OnSpawn`, called from the pool's spawn observer, puts a new actor into the grid at once, as the end of 0x401370 does. A brush pushes it in the same frame. In addition an `unlinkActor` now lasts exactly until the actor is linked again; before, the upkeep noticed only sideways moves, and it relinked every new actor. |
| 2 | **Fixed**: the flag is set and cleared only by ticks with dt > 0, so a sync in between neither repeats nor swallows a move. |
| 3 | **Fixed**: comments corrected; the two test helpers now call `WorldEffects_Tick`, too. |
| 4 | Partly: pushing a new actor, a sync in between and `unlinkActor` are tested now, each shown to fail without its fix. Riding, turning arms and crushing are covered by `world_collide_selftest` and `prims_motion_selftest` outside a full frame, and by the playthrough. |

Twelve scripted runs and the comparison with the three recordings give the same figures before and after the fixes.
