# Adversarial verification: `tools/playthrough` and its evidence

Reviewed by model **litellm/deepseek-v4.1-flash**, variant **high**.
Subject: `tools/playthrough/{bot.c,nav.c,play.py,README.md,plans/}`, the script hook in
`src/engine/engine_script.{c,h}`, brush sweep order in `src/engine/world/world_collide.c`,
and the 20-unit near clip in `src/engine/render` and `src/engine/scene`.
Evidence inspected: `evidence/tnp_decompiled.c`, `evidence/SCRIPTS.RPC`/`evidence/rpc_dis`,
`research/notes/analysis/` (physics-collision, projection, renderer), source and tests.
Method: read-only source/decompiled review. No source file was edited; this is the only file
created. No engine or bot was built or run (see "Not verified").

Claim under test: a recorded key script plays the game from the main menu through 18 level
entries (COMPANY to GENERATE), and the plain engine replays it.

## Verdict

- Main claim ("plain engine replays the recorded keys, same simulation") is **plausible and not
  falsified by code inspection**, on the narrow reading that "plain engine" means the same
  binary run with `--script` (fixed 30 Hz step, no bot). Key delivery and ordering in replay
  match the bot's calls. The 18-level run itself is **not evidenced in this tree** and was not
  run here.
- Sub-claims (1) "only through `Engine_HandleKey`" and (3) "`--script` allows nothing a player
  at a keyboard could not do": **falsified**.
- Sub-claim (4) "last linked first / slot order stands in for link order": **falsified in
  general for brushes (moving/relinked and cell-major order), for actors (wrong direction and
  slot order), and it is inconsistent inside the port (`sweep()` descending vs
  `trace_vertical()` ascending; `world_query.c` descending actors vs `world_collide.c`
  ascending actors)**.
- Sub-claim (5) "near clip 20 units everywhere": **confirmed for world faces, brushes,
  general sprites and particles**; two qualifications below (weapon/overlay sprite reject vs
  clip; unused `VIEW_NEAR_Z = 4`).
- Sub-claim (6) README stronger than evidence: **several claims unsupported or overstated**.

---

## Findings

### F1 — `--script` can mutate game state and files without any key press
- **Severity:** High (falsifies sub-claim 3 and the "nothing but key presses" proof premise)
- **File:line:** `src/engine/engine_script.c:181-188` (`cmd`, `warp`), `src/engine/engine_script.c:198-212` (`state`, `list`, `shot`), `src/engine/engine_script.h:5-12`; `tools/playthrough/README.md:4-5,17-18,29-31`
- **Evidence:** `EngineScript_Input` executes `Console_StuffCmd(arg, 0)` for `cmd` and calls
  `Entity_SetOrigin` / `Entity_SetFloat(yaw)` for `warp`, neither through `Engine_HandleKey`.
  `EngineScript_Present` writes a PPM file for `shot` and logs for `state`/`list`. The header
  documents all of these directives. The README's proof check is only a manual `cut` on the
  route file; neither `play.py` nor the engine rejects `cmd`/`warp` lines.
  `EngineScript_Active()` is also set merely by loading a script (`engine_script.c:60`), which
  changes flic enablement (`engine_flic.c:179`), and `--script` sets a fixed 1/30 step
  (`engine_main.c:601`) and clears `user_settings` (`config.c:268`), so the hook changes
  simulation boundary conditions even with no driver installed.
- **Concrete failing scenario:** Add `100 warp 0 0 0` or `100 cmd map GENERATE` to a route
  file and run the README's replay command: the engine teleports the player or loads a map
  without any key event. A route can "reach GENERATE" without playing through the levels.
  Alternatively, a `--script` recording made with `--shots` contains `shot` lines
  (`bot.c:588,770`), contradicting "only `down`/`up`".
- **Fix:** Make the route replay path accept only `down`/`up` (and optionally `state` for
  logging) and fail on `cmd`/`warp`/`shot`; move `cmd`/`warp` behind a separate debug flag
  or remove them; state explicitly in the README that `--script` also fixes the 30 Hz step,
  suppresses movies and does not load user settings, so the replay is not a human keyboard
  session.

### F2 — The bot writes engine state and files outside `Engine_HandleKey`
- **Severity:** Medium (falsifies the literal claim (1); no simulation write found during
  normal route frames)
- **File:line:** `tools/playthrough/bot.c:218` (`fail()` calls `Engine_RequestQuit`),
  `bot.c:698` (`raise(SIGTRAP)` for `--trap`), `bot.c:719` (`Engine_RequestQuit` after PLAN
  DONE), `bot.c:588,770` (writes `shot` directives into the record), `bot.c:790,800-801`
  (record file write); `tools/playthrough/README.md:29-31`;
  `src/engine/engine_frame.c:1450-1451` (`g_quit_requested`)
- **Evidence:** `Engine_RequestQuit()` sets `g_quit_requested`; `--trap` raises `SIGTRAP`;
  `--shots` emits `%d shot ...` lines that `EngineScript_Present` executes. No writes to an
  entity, cvar, console, or random state were found in `bot.c`/`nav.c` (reads use
  `Entity_ConstAt`, `Entity_Get*`, `Nav_*` writes only bot-owned globals), and the record
  file itself is necessarily written. `Engine_RequestQuit` ends the run only after
  `PLAN DONE` (or on failure), so it does not change the recorded simulation frames.
- **Concrete failing scenario:** `--trap 100` stops the process with `SIGTRAP`; a debugger
  can then write the player's health through `g_trap_health`. More simply, the README's "acts
  through `Engine_HandleKey` alone" is literally false for `Engine_RequestQuit`, and
  `--shots` produces a record that is not an ordinary key-only script.
- **Fix:** Document the allowed control actions, make the proof record reject `shot` lines,
  and do not describe the bot as acting "through `Engine_HandleKey` alone" without the
  control/termination qualification. Consider terminating by a script directive instead of
  a direct engine call, or document it as harness control only.

### F3 — Actor order in `sweep()` and `trace_vertical()` is wrong
- **Severity:** High (claim 4: actors as well as brushes)
- **File:line:** `src/engine/world/world_collide.c:1119-1127` (actors ascending slot in
  `sweep()`), `world_collide.c:1175-1185` (actors ascending slot in `trace_vertical()`),
  `world_collide.c:17-21` (PD-WC1 admits slot order), `world_collide.c:600-621` (lists
  built in ascending slot order); compare `src/engine/world/world_query.c:23-25` (PD-WQ2
  says descending slot/most recently linked first)
- **Evidence:** Retail `FUN_0045fec0` walks actor cell lists with
  `for (i = cell_head; i; i = *(int *)(i + 0x1a8))`
  (`evidence/tnp_decompiled.c:87925-87945`), and `FUN_00402980` inserts at the cell head
  (`evidence/tnp_decompiled.c:1240-1286`, `cell_head` written at 1268-1282). Moving actors are
  unlinked/relinked (`FUN_00402a60`, evidence 1288-1345; `FUN_00402980` called on moves).
  Thus retail order is cell-list head first (most recently linked), not a global slot scan.
  The port's own `world_query.c` documents descending slot order as the approximation for
  this, but `world_collide.c` uses **ascending** slot order.
- **Concrete failing scenario:** An actor stands on two solid actors (or a sweep hits two
  actor cylinders at the same distance): `floor_actor`/`sweep_actor` overwrites the result
  as each candidate is visited, so the port's last visitor is the highest slot, while retail's
  last visitor in the cell list is the oldest-linked actor (typically the lowest slot if
  actors were linked in slot order at spawn). The reported `wall.owner`, touch/event messages
  (`0x11`/`0x14`), and whether the actor rides/stands on the correct actor differ. Also, an
  actor moved across a cell is unlinked and re-inserted at the head in retail; the port's slot
  order never changes.
- **Fix:** Maintain per-cell intrusive actor order with head insertion, unlink on cell exit,
  and relink on move (mirror `FUN_00402980`/`FUN_00402a60`), or at minimum iterate actors in
  descending slot order consistently in `sweep()`/`trace_vertical()` and state the limitation.
  Add a test with two overlapping solid actors and check the chosen owner/messages.

### F4 — Brush order is not link order for moving/relinked brushes, nor cell-major
- **Severity:** High (claim 4: static AND moving brushes)
- **File:line:** `src/engine/world/world_collide.c:1098-1116` (sweep brushes descending
  slot), `world_collide.c:1150-1172` (trace_vertical brushes **ascending** slot),
  `world_collide.c:592-624` (lists built by slot scan); tests
  `src/engine/world/tests/world_collide_selftest.c:640-662`
- **Evidence:** Retail `FUN_0045fec0` walks cells in nested row/column loops and within
  each cell walks the linked list head first (`evidence/tnp_decompiled.c:87702-87780`,
  brush loop at ~87720-87767). `FUN_004022f0` inserts a brush at the cell head when it newly
  enters a cell, unlinks it from cells it leaves, and leaves the existing node in retained
  cells (`evidence/tnp_decompiled.c:939-1140`, insertion at ~1068-1080, unlink at
  ~1090-1110); it is called on polyobj updates (`115498`, `127094`, `115479-115500`). A
  moving brush therefore changes link order (new cells see it first), and after a save/load
  the link order is rebuilt by the restore path (port: `save_apply` plus
  `WorldEffects_InitPolyobj` over slots, `engine_level.c:304-350`), which is not the same
  as "last slot first". Even for static brushes, retail is cell-major; a brush spanning
  several cells can be visited multiple times and the order across cells is the grid order,
  not global reverse slot order.
- **Concrete failing scenario:** A door/lift polyobj moves into a new cell and is inserted
  at the head of that cell's list in retail; the port continues to visit it by slot number.
  A trigger brush laid over the brush (the DOME exit-gate case at
  `world_collide_selftest.c:640-662`) is met in a different order than retail predicts,
  changing whether the trigger is recorded before a solid hit shortens `m->wall.dist`
  (`sweep_brush`, `world_collide.c:905-935`) and the order/count of touch records. The
  selftest only assigns slot 1 after slot 0; it does not model `FUN_004022f0` link order.
  `trace_vertical()` uses ascending slot order, so it disagrees with `sweep()` even under
  the port's own assumption.
- **Fix:** Implement per-cell brush lists with head insertion and relink-on-cell-change as
  in `FUN_004022f0`/`FUN_00402a60`, including on save/load, or explicitly restrict the
  claim to static single-cell brushes. Make all sweeps (`sweep`, `trace_vertical`) use the
  same real order. Rewrite the selftest to exercise a moving/relinked brush and a
  multi-cell trigger rather than assuming slot order is link order. Also align
  `world_query.c`'s `wq_sweep` polyobj loop (ascending slot) with whatever model is chosen.

### F5 — Fixed time step, skipped movies and user-settings suppression are not player-accessible
- **Severity:** Medium (claim 3: time step, menus, skipped movies)
- **File:line:** `src/engine/engine_main.c:596-602` (`Engine_SetFixedStep(1/30)`),
  `src/engine/engine_frame.c:1354-1359` (forced `frame_time`/`total_time`),
  `src/engine/engine_flic.c:177-180` (movies disabled when `EngineScript_Active()`),
  `src/engine/config/config.c:268` (`user_settings = !scripted && ...`),
  `src/engine/engine_subsystems.c:2259-2263` (`Userdef_Load` skipped),
  `src/engine/engine_subsystems.c:1786-1790` (repeat suppression in `Engine_HandleKey`)
- **Evidence:** `--script` unconditionally sets a fixed 1/30 s frame time and total-time
  increment; interactive play uses wall-clock `frame_time` (clamped) and does not force
  `total_time`. `enabled()` is false in script runs unless `--flics`, so all cut scenes are
  skipped and queued commands run without the movie blocking frames
  (`engine_flic.h:9-15`, `engine_flic.c:621`). `user_settings=0` skips `Userdef_Load`,
  changes config/binding availability, and is set for `tnp_engine --menu --script` even
  though the menu is open. Script key events are injected directly each frame; interactive
  key events come through the PAL/SDL repeat path, and `Engine_HandleKey` discards repeated
  non-arrow/backspace presses (`engine_subsystems.c:1786-1790`). The recorded script is
  therefore a 30 Hz frame-exact timeline that a keyboard player at a variable frame rate,
  watching movies, cannot reproduce.
- **Concrete failing scenario:** A route presses a key during the frames where a level-opening
  movie would be on screen. In the script run the movie is skipped, the key reaches the game
  immediately, and the fixed step advances the simulation 1/30 s per frame; in a normal
  `--menu` game the movie stands still and consumes the key (`Engine_FlicKey`), and the
  frame cadence is wall-clock. The same `down`/`up` frames do not correspond to the same
  game time or menu state.
- **Fix:** Do not claim `--script` is equivalent to a player at a keyboard. Either add a
  replay mode that uses the real clock and plays movies (with `--flics` and user settings),
  or explicitly document the fixed-step/no-movie/no-userdef contract and why the route is
  still valid.

### F6 — Near clip: 20 units is right for faces/brushes/sprites/particles, with two caveats
- **Severity:** Low–Medium (claim 5; core value is confirmed, edge cases/API differ)
- **File:line:** `src/engine/render/r3d.h:50-56` (`REN_NEAR_W 20.0f`),
  `src/engine/render/project/project.c:275,329-338` (rejects/clips at `PROJ_NEAR_W`),
  `src/engine/render/project/project.h:94-95`,
  `src/engine/render/world/world.c:165` (cull plane offset `1.0f - REN_NEAR_W`),
  `src/engine/render/sprite/sprite.c:383,463-495,925` (clip at `SPRITE_NEAR_W`),
  `src/engine/render/particle.c:487` and `particle_color.c:142` (`w > 20`),
  `src/engine/render/view/view.h:50-53` (`VIEW_NEAR_Z 4.0f`),
  `src/engine/render/view/view.c:134,172` (`View_Setup` uses `VIEW_NEAR_Z`)
- **Evidence:** Retail `FUN_004856b0` builds the fifth view plane at 20 units
  (`evidence/tnp_decompiled.c:115900-115925`: `_DAT_006b818c = fVar5 - -20.0`), and
  `FUN_0048fc10` clips polygons against that plane; `FUN_0048f250` (R_TransformPoly) is
  used for world faces and sprites. Particles gate `20.0 < w` (`evidence:
  119286`, `119620`: `if (local_10 <= 20.0) return`). Port faces/brushes go through
  `Proj_Face` (`scene.c:2937,2944` and `1845`) and clip at 20; sprites clip at 20; particle
  view gates at 20. World culling is conservative (plane at 19 units), not a render clip.
  Caveat A: retail's first-person/overlay sprite routine `FUN_0049fe30` rejects the **whole**
  quad if **any** of its five points has `w < 20` or `w == 20`
  (`evidence/tnp_decompiled.c:131360-131370`), whereas the port's generic
  `Sprite_DrawQuad` clips at 20 and draws the remaining part (`sprite.c:925-944`). If the
  port's weapon/overlay view is ported through `Sprite_DrawQuad`, a near-camera overlay will
  be partially drawn instead of rejected. (No weapon-overlay call site was found in the
  render/scene sources inspected; verify this path separately.)
  Caveat B: `VIEW_NEAR_Z = 4.0` is used by `View_Setup`/`View_CullSphere` and by the
  frustum planes, while actual raster clipping is 20. No current caller of
  `View_CullSphere` was found outside tests, and scene's own box test uses the eye plane
  (`scene_box_hidden`, `scene.c:1599-1630`), so this is currently a dead/inconsistent API
  constant, not a pixel bug; any future culling through `View_CullSphere` would use 4.
- **Concrete failing scenario:** A large billboard or weapon overlay straddles depth 20:
  the port draws the far portion after clipping; retail's `FUN_0049fe30` draws nothing for
  the overlay. A future `View_CullSphere` caller would treat 4–20 units as inside the
  frustum (conservative but inconsistent with the documented 20-unit near clip).
- **Fix:** Add a rejection test for the weapon/overlay path matching `FUN_0049fe30`'s
  five-point `w > 20` gate, or document that the overlay is not ported. Change
  `VIEW_NEAR_Z` to 20 where the render view is meant to be the retail near plane, or
  clearly separate "view utility near" from `REN_NEAR_W`.

### F7 — README claims are not backed by artifacts in this tree
- **Severity:** Medium (claim 6)
- **File:line:** `tools/playthrough/README.md:4-5,13-20,24-31,60-67`
- **Evidence:** No `route.keys`, run logs, PPMs, or `.keys` files exist in the tree
  (`find` found none); there is no git repository (environment reports "not a git repo"), so
  "recorded on commit 1a48511" cannot be checked. The README gives `--frames N` with no
  actual N, no hashes/build id, and no logs showing `LEVEL: entered NAME` for the 18 entries.
  The "health 504 at worst", "17 min 22 s", and "also reach GENERATE ... on the build that
  tests the brush linked last first" statements have no route/log to reproduce them, and the
  brush-order change they appeal to is not retail-faithful for actors/moving brushes (F3/F4).
  Also, the initial level from the menu is logged as `LEVEL: started COMPANY`
  (`engine_level.c:872` via `do_map`), not `LEVEL: entered` (`engine_level.c:843`), so the
  README's suggested check does not literally report COMPANY as `entered`; the run should log
  one `started` plus 17 `entered` names (for 18 levels), not 18 `entered`.
  Minor: "Three of these legs only pass through" then lists four names (MISSION, PROVING,
  ZOO, TRANSIT), and "shares no code with the engine's movers" (`nav.c` includes
  `world/world_collide.h:8` and uses `WC_O_STEP`/entity offsets, though not mover functions).
  `play.py:39-43,55-56` also passes a relative plan path unchanged while running the bot with
  `cwd=out`; a plan given as an existing relative path fails to open (`--plan` cannot read it)
  unless it is a bare name resolved under `plans/`.
- **Concrete failing scenario:** A reader cannot reproduce the asserted run from the
  repository: no key file exists to feed to `tnp_engine`, no `--frames` value is given, and
  the commit hash is unverifiable. Passing `./my.plan` to `play.py` from the repo root makes
  the bot fail with rc 2 because `cwd=out` and the path is relative.
- **Fix:** Commit the recorded `route.keys` (and run logs with the `LEVEL:` lines and frame
  count), or reword the README to say the run is not included and state exact commands.
  Change the check to accept `LEVEL: started COMPANY` or mention it. Make `play.py` pass
  `os.path.abspath(plan)` after resolving the plan path.

---

## What I did / did not verify

**Verified by reading:** script hook directives and frame ordering; bot call sites and
writes; deterministic step and flic/config behavior under `--script`; retail cell-list
insertion/relink in `FUN_004022f0`, `FUN_00402980`, `FUN_00402a60`, and the brush/actor
loops in `FUN_0045fec0`, `FUN_00460430`; near-plane constant and clip calls for world faces,
brushes, sprites and particles; the selftest assertions and README claims against present
artifacts.

**Not verified / not done:**
- Did not build the engine/bot or run any replay; no VPK, maps, or route keys are present.
  Therefore the actual 18-level playthrough, determinism ("runs repeat exactly"), health
  numbers, frame count `N`, and whether the keys still reach GENERATE are unverified.
- Did not verify whether a replay contains a different simulation due to uninitialized
  state, audio/real-clock side effects, menu timing, or platform-dependent renderer/float
  behavior; only code-level determinism (fixed step, fixed RNG seed default, no bot writes)
  was checked.
- Did not verify the newgame menu key sequence against the real menu implementation beyond
  noting `Single Player` is the first item; did not test plans or `play.py` end to end.
- Did not empirically test retail link order at level load or after save/load; findings are
  from `FUN_004022f0`/`FUN_00402980` head insertion and the save/restore paths.
- Did not audit `evidence/SCRIPTS.RPC`/`evidence/rpc_dis` or `research/notes/analysis/*`
  exhaustively; they were used only for cross-checking the cited routines.
- Did not verify the weapon/overlay rendering path in the port (only the retail
  `FUN_0049fe30` five-point reject behavior and absence of an obvious call site in the
  inspected render/scene files).
- Did not verify `--trap`, `--shots`, `--prefix` edge cases by execution; noted code-level
  behavior only. Did not verify all 22 plan files step-by-step against bot's parser.
- Did not verify `README` claims about the unplayed levels (SEWER, RIVER, MALL, CATHEDRA,
  PROVING gauntlet, endings); they are explicitly marked open/untested by the README itself.

## Resolution

By the drafter of `engine_script.c` (Claude Opus 5.6), 2026-12-23, for F1 and F5 only.

| Finding | Outcome |
|---|---|
| F1 | `cmd` and `warp` stay, as test features. **Added `--keys-only`**, beside `--script`: the engine exits with 2 before it starts unless the file holds only `down` and `up` lines with known keys (blank lines and `#` comments aside), and with a `+command`, `--demo-follow` or `--playdemo`. It logs "KEYS: the script holds N key events and nothing else". Tested with 15 files and on the command line |
| F5 | Accepted. `engine_script.h` lists what a scripted run does differently: 1/30 s steps, no movies, no saved settings or bindings, no key repeat. A real-clock replay was not added |

## Resolution (F3, F4)

By the drafter of `world_collide.c` (Claude Opus 5.6), 2026-12-23. Checked against the listing.
Tests: `world_collide_selftest.c` ("order of visiting"), `prims_query_selftest.c`
(`test_link_order`), `prims_motion_selftest.c` (`test_cells`). "Old tree" = fails on 7eda2cc's code.
Not yet verified by a second model.

What the order decides in retail:

| Loop | What the order changes |
|---|---|
| Sweep, brushes (0x45fec0) | Which triggers are touched: a solid hit shortens the sweep, a trigger does not. Of equal hits the last one counts |
| Sweep, actors (0x45f7b0) | Equal distances only: `t < limit` is strict, the first one counts |
| Down/up, brushes and the actors overhead (0x460430, 0x460820) | Equal distances only, the first one counts (whom one rides, whom the messages go to). No touches are recorded |
| Down, actors (0x45f9c0) | The floor itself: every actor within reach replaces the one before, so the last one met is stood on |
| A brush pushing (0x467650, 0x467c20) | Who is pushed, linked again and reported first: the last one met, since the chain is LIFO |
| Sight and `clearLineOfMotion` (0x463bd0, 0x45fec0) | Equal distances only |
| Finders and range prims | The order of the list a script gets, and who is in it when the count is capped |
| `checkPosition` (0x45fb00) | Nothing, it answers yes or no |

| Finding | Verdict | Evidence | Change | Test |
|---|---|---|---|---|
| F3 | Real for the floor; for the sweep only at equal distances. "`sweep_actor` overwrites the result as each candidate is visited" is **wrong** | 0x45f7b0 and 0x45f9c0 as above. Every mover is linked again on every move, also inside its cell (89445, 89533), and so is everybody a brush pushes (92568 to 92577) | Each actor has a time of linking (`WorldCollide_Linked`), set by a move, a push, `linkActor`, a spawn and a script's placing. The order (row, column, last linked first) is looked up only where two actors compete; nothing is sorted otherwise. Used by the mover, the pushes and `world_query.c` | Two crates underfoot, two actors in one place, two pushed at once, finders after moves: 8 + 9 checks fail on the old tree |
| F3, "at minimum descending slots" | **Refuted** as sufficient | The cells go first, row by row, and a move changes the order within a cell | See above | "in two cells", "once that has moved" |
| F4 | Real | 0x4022f0 as described | The brush cells of the physics grid now are retail's lists, back to front: a brush enters at the head, keeps its place in cells it stays in, and removing one no longer swaps the others. Sweep, down, up and the query loops all go by them, first cell first | A brush that moves, reaches into a second cell and comes back; two level brushes; a trigger in the second of a gate's cells only (retail meets the gate first and does **not** set it off): 2 + 4 checks fail on the old tree |
| F4, "visited multiple times" | **Refuted** | Each brush is marked with the trace's number (0x6cea60) and visited once, in its first cell | None | |
| F4, "after a load not last slot first" | **Refuted** for retail, right for the port | 0x473b00 goes up through the slots and links everybody at the head, so the highest slot comes first in every cell | The port left the brushes where the level start had put them. Setting a brush up (0x498e00, on a spawn and on a load) now files it anew | "as after a load, in slot order" |

Cost, COMPANY, the first 400 frames of a scripted walk, instructions counted by callgrind: motion
-2.2 %, effects +1.4 %, whole program -0.4 %. `--profile` over 955 frames shows no difference beyond its
own scatter (three runs each, 1.87 to 2.09 ms against 1.93 to 1.97). Not measured on a 3DS. The old
walks on six maps end in the same places. `routes/company_generate.keys` still reaches GENERATE:
the same 19 level starts, 31260 frames, no script fault.
