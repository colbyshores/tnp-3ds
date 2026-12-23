# Verification: actor grid at birth, unlink lifetime, and brushesDone at dt 0

Model: `litellm/deepseek-v4.1-flash` (`deepseek-v4.1-flash`).
Mode: adversarial code verification, read-only in the workspace (only this file was
created). Build/test scratch was done in `/tmp/kilo` only.

Subject: `evidence/change.diff` for `grid-birth`:
- `WorldEffects_OnSpawn` from the pool spawn observer (`0x401370` tail `0x402980`).
- `unlinkActor` lasting until the actor is linked again (`S.unlinkedAt` vs
  `EntityPool.linkedAt`).
- `brushesDone` only reacting to ticks with `dt > 0`.

Specification used: `evidence/tnp_decompiled.c` (`0x401370`, `0x401460`, `0x402980`,
`0x402a60`, `0x402b80`, `0x462920`, `0x46f1b0`, `0x473b00`, `0x474b10`, prims and
subactor paths) and `evidence/SCRIPTS.RPC` via `evidence/rpc_dis`.

## Findings

### F1 (MEDIUM, parity — pre-existing grid model, made explicit by OnSpawn): BLOCK_GRID set after linking is treated as an unlink, which retail never does

- Code: `src/engine/world/world_effects.c:188-194` (`grid_flag` clears
  `ENTITY_FLAG_GRID_LINKED` in its `else` arm whenever `ENTITY_FLAG_BLOCK_GRID`
  (0x10000) is set), invoked for every live actor each tick at
  `world_effects.c:258`; `world_effects.c:197-209` (`grid_set` also clears
  `scriptUnlinked` for `linkActor` even when BLOCK_GRID made it leave the flag
  clear); `world_effects.c:213-224` (`WorldEffects_OnSpawn` now links at birth).
- Spec: retail `FUN_00402980` (`tnp_decompiled.c:1240-1287`) tests
  `(flags & 0x14000) == 0` only at entry; it is the *only* place BLOCK_GRID is
  consulted. Nothing clears 0x4000 or splices the actor out of its cell when bit
  0x10000 is later set. The only other unlink is `FUN_00402a60`, called by scripts
  (`unlinkActor`) and by the mover at `tnp_decompiled.c:89444` (then relink is
  skipped at the `0x10000` test at `89577`). Load restore `0x473b00`
  (`101910-101950`) and carried-actor recreate `0x474b10` (`102633-102666`) also
  only consult the saved 0x4000 bit.
- Concrete failing input: an actor is linked at birth (new OnSpawn) at a valid
  cell; a script then does `+0x11c |= 0x10000` without `unlinkActor`.
  `SCRIPTS.RPC`:
  - `PsychoExplode @0x27a7e-0x27a8d`: `flags |= 0x10000`, `flags &= ~1`; no
    `unlinkActor`. Called from `PsychoAI` on health<=0 (`@0x27d11-0x27d12`,
    `@0x27d22-0x27d23`, `@0x27e59-0x27e5a`) on a monster actor that is normally
    solid (bit 0x4); the mask `-2` clears bit 0, not 0x4, so the actor stays
    solid. In the port its grid bit is removed on the next `WorldEffects_Tick`,
    so other movers/brushes no longer see it; retail leaves it in the cell list
    until it next moves.
  - `CorpseDecay @0x3e00-0x3e0c`: `flags |= 0x10000`, `flags &= ~1`; no
    `unlinkActor` here. This one is weaker as an example: `PlayerGenericAI
    @0xac4e-0xac55` calls it only after health `+0x3b <= 0`, and the death path
    (`KillCreature @0x331b`) normally already unlinked the actor; flag that as
    context, not a proven first-unlink case.
  - `MakeLaserHitG @0x1eead-0x1ebc` / `MakeLaserBounceG @0x1ee42-0x1ee4d` /
    `MakeRNetExplode @0x1b0b5-0x1b0c2`: `(flags & ~5) | 0x10000`; again no
    `unlinkActor`, but these clear the solid bit so their collision impact is
    small.
  In the port, the next `WorldEffects_Tick` clears 0x4000, so `actor_in_way`
  (`src/engine/world/world_collide.c:535-539`) and `brush_meets`
  (`world_collide.c:1818`) stop seeing the actor (solid bit still set for
  PsychoExplode and possibly CorpseDecay). Retail keeps flag 0x4000 and the cell-list entry
  until the actor next runs `0x462920`, which unlinks at `89444` and then
  refuses to relink because of bit `0x10000`.
  Second half: `unlinkActor` while BLOCK_GRID is set, then clearing BLOCK_GRID
  without moving: `grid_set(0)` sets `scriptUnlinked=1`; clearing 0x10000 leaves
  `scriptUnlinked=1` so the actor stays out (matches retail). But `linkActor`
  on a BLOCK_GRID actor sets `scriptUnlinked=0` (`world_effects.c:207`) while
  `grid_flag` leaves the flag clear; when the script later clears 0x10000, the
  next upkeep links the actor with no move, whereas retail keeps 0x4000 clear
  until a move calls `0x402980`.
- Evidence looked at: `world_effects.c` grid_flag/grid_set/grid_upkeep, decomp
  `0x402980`, `0x402a60`, `0x462920`, `0x473b00`, `0x474b10`, `rpc_dis` output
  for the scripts above (`-all` scan for `0x10000` stores to member 0x47).
- Severity: MEDIUM for parity; note this is a pre-existing limitation of the
  flag-only grid (`grid_flag`), not introduced by the diff, but the diff's
  OnSpawn makes "in the grid from birth" true only for the first frame for
  these script paths and does not fix the later divergence.

### F2 (MEDIUM/LOW, pre-existing interaction with OnSpawn): warped/carried actors that the save had unlinked are re-linked by the next Tick

- Code: `src/engine/engine_level.c:470-489` `actor_recreate`: `Entity_Spawn` now
  fires `WorldEffects_OnSpawn` (`entity.c:551-556`, `engine_subsystems.c:659-663`)
  which sets `scriptUnlinked[slot]=0`, `wasLive=1`, `lastPos=at`; then
  `*e = a->e` overwrites the whole entity, including the saved `+0x11c` flag word
  (possibly 0x4000 clear, e.g. inventory items/weapons left unlinked by
  `ITM_MakeInvent`/`ITM_MakeRespawnable`/`ITM_DropItem`'s trailing
  `unlinkActor`). `actor_recreate` never calls `grid_set` or re-syncs S to the
  copied flags.
- Spec: `FUN_00474b10` (`tnp_decompiled.c:102633-102666`) creates the actor,
  immediately `FUN_00402a60` unlinks it, copies all 0x6f dwords including flags,
  writes the new origin, and then **only if the copied flags still have 0x4000**
  clears 0x4000 and calls `0x402980` to relink. A saved-unlinked carried actor
  stays out in retail.
- Concrete failing input: carry a weapon/item that is unlinked (e.g. after
  `ITM_MakeInvent @0x36b9a-0x36c69`, which ends with `unlinkActor`; or a dropped
  item after `ITM_DropItem @0x3490e`) across `WARPTO`. `actor_recreate` spawns
  the item (OnSpawn sets `scriptUnlinked=0`), copies its 0x4000-clear flags;
  then `do_warp`'s `respawn_take` → `save_take` calls `WorldEffects_Tick(0.0f)`
  (`engine_level.c:252-257`), whose `grid_upkeep` sees `scriptUnlinked==0`
  (`world_effects.c:253-258`) and `grid_flag`s the item into the grid. The
  carried item now has 0x4000 set (and is treated as a grid member by
  `world_collide.c:535/1818` if solid), while retail leaves it out.
  Also affects `player_restore`'s camera slot: `EngineCamera_Spawn` calls
  `Entity_Spawn` at the player position (`engine_camera.c:86`) and then
  `player_restore` overwrites the slot with `was[g->camera]`; a saved camera
  with 0x4000 clear would likewise be linked at the next Tick. (Saved camera is
  normally linked, so this subcase is unverified for real saves.)
- Mitigation/attribution: before the diff, `S.scriptUnlinked` for fresh slots was
  also 0 from `WorldEffects_Install`'s memset, so the same relink already
  happened in the port for clean slots; the new OnSpawn guarantees
  `scriptUnlinked=0` even when the reused slot previously held a script-unlinked
  actor, closing off the one accidental way it could have stayed out. So this is
  a pre-existing gap that the change does not fix (and slightly entrenches).
- Evidence looked at: `engine_level.c` actor_recreate, do_warp/respawn_take,
  save_take; `world_effects.c:213-260`; decomp `0x474b10`; script callers of
  `unlinkActor` and `ITM_MakeInvent`/`ITM_DropItem`.

### F3 (LOW, new code, not reachable from `engine_frame.c` today): `brushesDone` can be reset to false by a `dt<=0` `World_Tick` after a positive one, allowing two brush moves in one frame

- Code: `src/engine/world/world_effects.c:1472-1477` `brushes_hook` sets
  `S.brushesDone = dt > 0.0f` (so a `World_Tick(w, 0.0)` clears a `1` left by a
  preceding `World_Tick(w, 0.25)`); `world_effects.c:1484-1491` `WorldEffects_Tick`
  sees `!S.brushesDone` and calls `brushes_move(dt)` for the positive `dt`.
- Concrete failing call sequence:
  1. `World_Tick(w, 0.25f)` → `brushes_hook` → `brushes_move(0.25)` moves a door
     once, sets `brushesDone=1`.
  2. `World_Tick(w, 0.0f)` → `brushes_move(0.0)` moves nothing (the `dt > 0`
     gate inside `brushes_move` at `world_effects.c:1465-1467`), but resets
     `brushesDone=0`.
  3. `WorldEffects_Tick(w, 0.25f)` → `!brushesDone` so `brushes_move(0.25)`
     moves the same door a second time for the same frame.
  The intended sequence `World_Tick(0.25); WorldEffects_Tick(0.0);
  WorldEffects_Tick(0.25)` now correctly moves once (verified by the added test),
  but the symmetric positive-then-zero `World_Tick` pair breaks it.
- Reachability: `engine_frame.c` calls `World_Tick` once and
  `WorldEffects_Tick` once per frame in the same block, and menu/frozen skips
  both; no current product caller issues a second `dt==0` `World_Tick`. Port API
  tests/tools could. Severity LOW; flag as verified code-level edge, not an
  observed engine-frame failure.
- Evidence: `world_effects.c:1442-1491`; `prims_query_selftest.c:708-721` new
  test covers only the zero-between-positive sequence.

### F4 (LOW, test coverage / new tests): added tests assert the isolated helpers but not the engine wiring, and asset-dependent suites could not be run here

- `src/engine/pcode/tests/prims_query_selftest.c:710` installs a local `born`
  callback that directly calls `WorldEffects_OnSpawn(slot)`
  (`prims_query_selftest.c:678`) instead of going through
  `engine_entity_born` (`engine_subsystems.c:659-663`) and
  `EntityPool_SetEventCallbacks` in `ENT_Init`/`Engine_SwapMap`
  (`engine_subsystems.c:679-680`, `1314-1315`). The callback is removed at
  `prims_query_selftest.c:734`. So the production observer wiring is only
  exercised by tests that need the retail packs.
- `engine_level_selftest.c:632-640` (`born_in_grid`) and
  `save_selftest.c:52` / `engine_level_selftest.c:53` (added
  `WorldEffects_Tick(1.0f/60.0f)` in `frames()`) could not be executed in this
  workspace: `world` suite build failed needing `research/sources/rtsource` /
  `rccobj` and the TC maps; only `prims_query_selftest` (622 checks) and
  `prims_motion_selftest` were built/run (both pass; see "Verified right").
- Potential failure to verify in `born_in_grid`: if `Engine_FindPlayerSlot()`
  returns -1, `gf(p, 0x68)` is called with -1 (`engine_level_selftest.c:636`,
  `Entity_At` yields NULL) before the `s >= 0` guard; the guard exists only for
  the spawn result. In normal flow after `Engine_SpawnWorldEntities` the player
  exists, so this is a test-robustness note, not an observed failure.

## Verified right (checked and found consistent with the spec / tests)

- Phase order: `World_Tick` runs all slot scripts, then `world->brushFn` (brushes),
  then all movers in slot order (`src/engine/world/world.c:405-439`), and
  `WorldEffects_Tick` follows with subactors + upkeep; this matches the retail
  loop order in `FUN_00402b80` (`tnp_decompiled.c:1344-1460`: scripts, polyobj
  movers, actor movers, subactors). So an actor linked at creation by OnSpawn is
  met by the same phase (script queries, brushes, movers) in the same order as
  `0x401370 → 0x402980` makes it in retail. Checked projects spawned in script
  pass vs. brushes/movers; no phase-order mismatch created by the change.
- Note (documentation only): `engine_level.c:251-252`'s comment ("Actors created
  since the last tick are not in the grid yet") is now stale because OnSpawn
  links at creation; the `WorldEffects_Tick(0.0f)` call there is still harmless
  and still needed for other upkeep/subactor state. Not a failure.

- `WorldEffects_OnSpawn` is wired to the real spawn observer in both places the
  pool is initialised (`engine_subsystems.c:659-663`, `679-680`, `1314-1315`),
  and `Entity_Spawn` already calls `Entity_Linked` before the observer
  (`entity.c:551-556`), so spawn-order link timestamps are preserved and the
  guard against double linking in `grid_set` matches retail `0x402980`
  (`1240-1287`) not re-linking an actor whose 0x4000 is already set.
- `0x401370` really does end with `FUN_00402980(param_1)` (`tnp_decompiled.c`
  around 200), and `0x402980` checks `(flags & 0x14000) == 0` and grid bounds
  (`1240-1287`); `WorldEffects_OnSpawn` uses the same bounds via
  `Phys_CellIndex` and links only non-BLOCK_GRID actors (`world_effects.c:188-194,
  213-224`). A newly spawned actor's `lastPos` is its spawn x/y, and
  `scriptUnlinked` is cleared, matching "in the grid at creation".
- `unlinkActor`/`linkActor` flows for ordinary actors: `grid_set` records
  `unlinkedAt = pool->linkClock` (so `linkedAt <= unlinkedAt` right after any
  unlink, including the edge where link and unlink share a clock count); the new
  `linkedAt > unlinkedAt` check at `world_effects.c:253-254` only clears
  `scriptUnlinked` after a real `Entity_Linked` and never on the equality case.
  Checked sequences: unlink then motion (motion `relink` at
  `world_motion.c:140-153` calls `Entity_Linked`), unlink then z-only fall
  (`wants_to_move` matches `0x462920` sleep branches at
  `tnp_decompiled.c:89345-89440`), unlink then `moveActor` (prim grids
  unlink/link), unlink then `linkActor`, double unlink, link-then-unlink,
  spawn/unlink/destroy/reuse-same-slot in one frame (new spawn gets a higher
  `linkedAt` than any prior `unlinkedAt` in the same pool, and OnSpawn resets
  `scriptUnlinked`), and actors spawned outside the grid then moved/linked in
  later (cell bounds re-evaluated each upkeep; no permanent stuck flag found).
- Subactors: retail `FUN_00402b80` fourth loop unlinks subactors every frame
  (`tnp_decompiled.c:1344-1520`, `FUN_00402a60` at 1358); the port keeps
  `F_SUBACTOR` out of the grid in `grid_flag` (`world_effects.c:258`) while
  still linking a newly created subactor for the frame of its birth, which
  matches creation linking before the fourth loop. `unlinkSubactor` removing
  the flag does not immediately link a still actor in retail (mover
  `0x462920` only relinks when it moves); the port's `scriptUnlinked==0` path
  can link it on the next upkeep (pre-existing, noted under F2's class of
  `grid_upkeep` first-meet linking; not introduced by the diff's new line).
- Brushes: added test covers `World_Tick(0.25)` + `Tick(0)` + `Tick(0.25)` and
  the brush moves once (verified by building/running `prims_query_selftest`,
  622 checks, 0 failures in `/tmp/kilo` copy). The added `WorldEffects_Tick` in
  `frames()` of save/level selftests does not double-move brushes because
  `World_Tick` leaves `brushesDone=1` and the positive `Tick` skips then clears
  (`world_effects.c:1472-1491`).
- Items/weapons/keys ordinary flow: `ITM_DropItem` (`dupspawn` → `moveActor` →
  flags → `unlinkActor`) leaves the dropped item out for the rest of the script
  pass; its next motion frame (`0x462920` equivalent, `world_motion.c:278-300`)
  relinks it via `Entity_Linked`+`relink`, clearing `scriptUnlinked` through the
  new `linkedAt > unlinkedAt` line; at rest the flag stays set. `TryPickup`'s
  `dupspawn` + `ITM_MakeInvent` sequence ends with the inventory copy
  `unlinkActor`'d; map items' `GenericItemInit`/`GenericWeaponInit` `linkActor`
  after an OnSpawn link is a no-op in both retail (`0x402980` guard) and port
  (`grid_set` guard). No sequence found where a freshly dropped item is
  permanently left out or a script-unlinked item is pulled back in by the new
  line while stationary.
- Save/load: `unlinked_restore` (`engine_level.c:315-350`) computes out[] from
  the saved 0x4000/SUBACTOR bits, ticks once in slot order (`0x473b00` order),
  then re-unlinks out[] with `unlinkActor`, which records `unlinkedAt = N` after
  the Tick's `linkClock`; `linkedAt(slot) <= N`, so the new comparison cannot
  clear those actors on the next tick. Verified by reading `unlinked_restore`,
  `save_apply`, `save_take`, `WorldEffects_Install`/`Uninstall`, and the
  pre-existing `test_return_grid` assertion (`engine_level_selftest.c:260-315`);
  the save/level suites themselves were not runnable here (packs/RCC missing).
- Clock edge: `Entity_Spawn`'s `Entity_Linked` increments `linkClock` before
  `WorldEffects_OnSpawn`; `grid_set(link=1)` only increments when the 0x4000 and
  0x10000 bits are clear; `linkedAt` can never exceed `linkClock`, and
  `unlinkedAt` is always set to the then-current `linkClock`; `linkedAt ==
  unlinkedAt` after a spawn-then-unlink at the first possible clock and the
  strict `>` correctly does not clear. No same-count false relink found.
- Demo playback: `play_step` copies wire slots directly (no `Entity_Spawn`),
  so OnSpawn is not involved; `WorldEffects_Tick(0)` runs `brushes_move(0)`
  (no brush motion) and `grid_upkeep` links actors each frame (existing
  behavior); `EngineDemo_Stop`'s bare `EntityPool_Init` (`engine_demo.c:496`)
  leaves S stale, but every subsequent path either uninstalls via
  `replace_map`/`MAP_Shutdown` or runs no spawn before the next install; no
  product path found that spawns while the clock/unlinkedAt are stale (only the
  test `test_no_actors_flag` does, and it restores the saved pool after).
- Collision physics tests: rebuilt `world_collide_selftest` and
  `world_motiontest` in `/tmp/kilo` scratch copy comment-only change; build OK
  (no source edits made). `prims_query_selftest` and `prims_motion_selftest`
  built and run: pass (622 checks / 0 failures for query; motion self-test
  reports OK).

## Unverified / guesses (explicitly not findings)

- Whether the exact post-`KillCreature` then `CorpseDecay` flag word leaves the
  corpse solid (0x4) is not fully traced; the CorpseDecay part of F1's impact
  depends on it. The `MakeLaser*`/`MakeRNetExplode` cases are verified to clear
  the solid bit (mask ~5); `PsychoExplode` is verified to leave bit 0x4 set.
- I could not execute `engine_level_selftest` or `save_selftest` because the TC
  packs/RCC build inputs are not present in this workspace; their new
  `WorldEffects_Tick` calls and `born_in_grid` check were reviewed statically
  only.
- The saved-camera subcase of F2 (unlinked saved camera) is a guess based on the
  code path; real saves normally have a linked camera.

## Artifacts created

- This file: `research/notes/verification/grid-birth.md`.
- Scratch build/run only under `/tmp/kilo` (not in the workspace).

## Resolution (coordinator, after the audit)

| Finding | Result |
|---|---|
| F1 | **Fixed**: the grid flag is a state now, as in retail, and no longer worked out anew each frame. Creating, linking and moving set it, `unlinkActor` and the start of a move clear it, and 0x10000 counts only when an actor is to be linked. Two new checks fail on the old code. |
| F2 | **Fixed** by the same change: a carried actor keeps the flag it was saved with. The new check passes on the old code, too: what the player carries in the tested case is kept out anyway. |
| F3 | **Fixed**: only a tick with dt > 0 sets or clears the flag. |
| F4 | The wiring is tested in `engine_level_selftest`, which the verifier could not run without the game's files; it was run here. |

The whole recorded game (67,678 frames of keys from the menu to the ending) gives the same log, line by line, before and after this change.
