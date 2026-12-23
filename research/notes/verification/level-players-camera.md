# Verification: level, players, camera

Reviewed by: litellm/deepseek-v4.1-flash (variant high)
Subject: src/engine/world/world_level.c, world_players.c, src/engine/engine_level.c, engine_players.c, engine_camera.c, engine_script.c
Evidence: evidence/tnp_decompiled.c (cited by decomp line/address), evidence/SCRIPTS.RPC via evidence/rpc_dis, research/notes/analysis/{camera,camera-pcode,scripting,pcode-messages,actor-entity,netcode,loader-validation}.md

Status: FINAL (read-only review; no source was edited)

## Verdict

**Not clean — 2 high/medium correctness defects and several medium/low defects; most core behaviour is faithful.**

What I could confirm against retail/decomp:
- Actor filter 0x497ae0 (world_level.c:76-97) matches FUN_00497ae0 for all `netgame_NoAllow*` keys, the `NOCOOP` alias, `NOSKILL` digit strings (0..3), `netgame_isCompetitive`, the `fromlevel=start` scan, the same-level arrival reset, and applying `fromlevel` only to startspot actors. `wa_has` correctly requires ONE pair to match both key and value (0x497ea0).
- Startspot collection (world_level.c:108-122) matches the 0x32 cap and last `roll`/`angle` wins, radians with 0.017453292f. `World_PickStartSpot` (265-281) matches 0x497fb0's low-byte modulo + linear probe + reset-when-all-used. `PcodePrims_Rand` is backed by `script_rand` (world_script.c:19-31, LCG 0x343fd/0x269ec3, masked 0x7fff) installed by `World_InstallScriptSpawn` at level hook, so the startspot RNG is live during WARPTO/newgame.
- WARPTO ordering (engine_level.c:758-804) matches 0x474090 in the load-bearing order: capture player + 3 x 32 item/weapon/subactor chains (selected re-found by +0x58 type), outrageLeaveLevelCallback before capture, destroy flag-0x4000000 player trees, save the departed level, load target save, destroy restored target players, recreate carried player at a startspot, copy globals, run common_post/level_post, snapshot respawn. `reload` saves/restores a respawn snapshot; `map` resets globals/PDD and saves.
- LevelSave carries entities, cursor/liveCount, message pool, suspended processes, face flags/textures; player table reset (world_players.c:53-66) matches FUN_00479460 (entity/camera -1, scores zeroed, identity/powers/flags kept). `P_SpawnPlayer`/0x47d390 release state (`&~0xa0 | 4`, `0x120 &= ~0x4000`, owner `-1` for player 0) is correctly applied in player_adopt (engine_level.c:490-503); player_spawn is only run for a newly created actor.
- Camera arg convention matches 0x415330/0x4151f disassembly: AMsgParm1 = player+0x9c flag bits, AMsgParm2 = bit 28 of the cmd word, AMsgParm3 = cmd bits, AMsgParm4 = height; SCRIPTS.RPC declares AMsgParm1..4 as float, so bit-pattern transport via `bits_to_float` is valid. `CameraUpdatePosition` really writes entity yaw = target.yaw - pi/2 (0x11b02-0x11b0c) and pitch destination 0xd0 = Tilt (0x11af1-0x11b00), with 0xc4..0xcc slew rates consumed by world_motion.c `turn()`; EngineCamera_View's `yaw+90 / pitch-90` (engine_camera.c:133-135) is therefore correct, including the degenerate branch in 0x415330.
- `Engine_PlayersLevelAvailable` VBM parse offsets (0x14/0x18, 64-byte pairs) matches the VBM header; VPK lookup is case-insensitive so file lookup itself is fine.

## Findings

### F1 — HIGH: restored and carried actors keep stale actor-grid links; no relink after save_apply / actor_recreate
- **Files:** `src/engine/engine_level.c:305-342` (`save_apply`), `:465-487` (`actor_recreate`); port grid representation `src/engine/entity/entity.c:941-1032`.
- **Evidence:** Retail `FUN_00473b00` (decomp 101892-101928) walks every slot: polyobjs get `InitializeServerPolyobjData`, cameras are destroyed, and then EVERY entity with `+0x11c & 0x4000` has that bit cleared and is re-inserted with `Actor_GridLink` (0x402980) on the freshly loaded map. Retail `FUN_00474b10` (decomp 102633-102660) calls `Actor_GridUnlink` on the freshly spawned slot before copying, then if the copied flags carry 0x4000 clears it and calls `Actor_GridLink`. The port's `save_apply` only does polyobj init and camera destroy; `actor_recreate` does `*e = a->e` and never clears/relinks. `Entity_GridLink` refuses to link when `ENTITY_FLAG_GRID_LINKED` (0x4000) is already set (entity.c:1014).
- **Failing scenario:** WARPTO from COMPANY to a previously visited PRISON (restored via save_apply), or WARPTO carrying the local player/items/subactors. Each restored entity still has `+0x11c` bit 14 set and `+0x1a4/+0x1a8` slot links from the OLD map's grid state. The new WorldEffects grid was rebuilt when the pool was empty (world_effects.c:1420 install `grid_upkeep`, 1335 tick) and does not contain those restored links. Before the next `WorldEffects_Tick`/grid_upkeep, any script query on the actor grid (`linkActor`/`cb_grid_link`, findActors/visible providers) sees an inconsistent or stale chain; if a restored slot index now belongs to a different entity, grid walks can traverse the wrong actor. `World_Effects` eventually self-heals via `grid_upkeep` -> `grid_rebuild`, but not before the first script/motion pass, and `actor_recreate` can leave a carried, already-flagged actor out of the grid on frame 0.
- **Fix:** After `save_apply` and after `actor_recreate`, reproduce 0x473b00/0x474b10: for every live entity with `ENTITY_FLAG_GRID_LINKED`, clear the bit and re-link through the live `EntityGrid`/WorldEffects API (or call a new `WorldEffects_RebuildActorGrid()`), and in `actor_recreate` unlink the fresh slot before `*e = a->e` then relink from the copied flag.

### F2 — HIGH/MEDIUM: loading a saved level still spawns every map actor and runs all spawn services
- **Files:** `src/engine/engine_level.c:726-743` (`enter_level`), `src/engine/world/world_level.c:151-262` (`World_SpawnLevelEx`).
- **Evidence:** Retail `FUN_00472500`/`FUN_004727c0` set `_DAT_006c174c = 3` before calling `FUN_00479460` (decomp 101167, 101270). In `SV_SpawnWorldActors` 0x497620 both the sprite branch (decomp 125970-125975: `if ((DAT_006c174c & 1) == 0)`) and the polyobj branch (decomp 126007: `if ((DAT_0068e6a4 != '\0') && ((DAT_006c174c & 1) == 0))`) skip Actor_Create and all actortype/polyobj service calls. Startspot scanning is NOT under that bit, so spots are still collected. The port passes only `WORLD_SPAWN_NO_POST` when `save != NULL`; `World_SpawnLevelEx` ignores flags for the spawn loop and always spawns + runs services for every world actor.
- **Failing scenario:** A map actor's service (e.g. a level script, item, or polyobj constructor) posts messages to slot 0, writes globals/naturals, stuffs a console command, starts a cutscene/audio, or allocates coroutines. On WARPTO back into that level's memory save, the port executes every one of those constructors again before `save_apply` overwrites only `slots`, `msg.pool`, `msg.co` and faces — globals/nats/console/audio side effects are NOT rolled back, so duplicated state accumulates each return; near the 512-actor limit the throwaway spawn pass can also exhaust the pool and skip the save restoration's intended state.
- **Fix:** Add a `WORLD_SPAWN_NO_ACTORS` flag (retail `0x6c174c & 1`): in `World_SpawnLevelEx`, still run `common_pre/<level>_pre` and still scan startspot actors, but skip `Entity_Spawn`/keys/polyobj/type services for all world actors. Have `enter_level` pass `WORLD_SPAWN_NO_POST | WORLD_SPAWN_NO_ACTORS` when `save != NULL`.

### F3 — MEDIUM: `World_PickStartSpot` never marks "no startspots" as a successful origin like retail; pcode `startSpot` sees failure
- **Files:** `src/engine/world/world_level.c:265-281`; provider `src/engine/engine_players.c:290-298`.
- **Evidence:** `FUN_00497fb0` (decomp 126391-126431) when `DAT_006919a0 < 1` logs `"Map has no startspots: using default\n"`, zeroes the spot, sets `DAT_006919a0 = 1`, then proceeds to return `&DAT_006b5de0` (origin). The port returns 0 for count 0, so `cb_startspot` returns false and `arrival_spot` treats the map as falling back to raw actor scanning.
- **Failing scenario:** A map without a `startspot` actor: a script calling the `startSpot` prim gets 0/failure (and any code branching on success takes the failure path) whereas retail returns success at (0,0,0,0); the return count also differs from retail's post-mutation count of 1.
- **Fix:** In `World_PickStartSpot`, when `g_spot_count < 1`, log the default message, zero `*out`, set `g_spot_count = 1` with the zero spot data (or otherwise return success semantics matching 0x497fb0) while keeping the port's separate PD-EL8 arrival fallback for WARPTO. If the port intentionally keeps a different contract for `World_PickStartSpot`, adjust `cb_startspot` to return true with the zero spot and document the deviation.

### F4 — MEDIUM: Direct `Entity_Destroy` calls leak message-pool/coroutine state (bypass World_ClearMessages / WorldEffects_OnDestroy)
- **Files:** `src/engine/world/world_level.c:244` (filtered polyobj), `src/engine/engine_level.c:340` (saved camera in `save_apply`), `src/engine/engine_camera.c:65` (`drop_cameras`).
- **Evidence:** `World_ClearMessages` (world_msg.c:170-188) drains the entity's `+0x1ac` queue and clears `w->msg.co[c-1].owner`; `Entity_Destroy` (entity.c:720-737) does not touch message records, PCSAV index, or WorldEffects ownership. Retail `FUN_00402660` Actor_Destroy drains the queue and clears/frees +0x1b0, and 0x473b00 destroys cameras via Actor_Destroy.
- **Failing scenario:** `save_apply` restores `w->msg.co` from the save (including the camera actor's suspended CameraThink/CameraLookThink process) and then calls `Entity_Destroy` on the restored FL_CAMERA actor at line 340, leaving `co[i].owner` pointing to that slot and its message records allocated. `process_attach` (engine_level.c:437-462) searches for a free coroutine with `for (i = 0; i < WORLD_COROUTINE_MAX && w->msg.co[i].owner != 0; i++)`, which assumes occupied slots are contiguous; repeated save/restore of a level leaks one coroutine slot and camera messages per cycle, eventually logging "no room for a carried script process" or starving `World_PostMessage`'s 511-record pool. Filtered polyobjs at world_level.c:244 can similarly leave service-posted messages un-popped for the rest of the level.
- **Fix:** Route all three destroy sites through a helper that calls `World_ClearMessages(w, slot)` and `WorldEffects_OnDestroy(slot)` before `Entity_Destroy`, or add a `WorldDismantleEntity(w, pool, slot)` API used by world_level/engine_level/engine_camera.

### F5 — MEDIUM: `map` / NewGame retry loop can spin forever when the level is unavailable
- **Files:** `src/engine/engine_level.c:865-868` (disconnected -> NewGame), `:807-812` (`do_map` early return), `:969-973` (`EngineLevel_NewGame` fallback to current level name).
- **Evidence:** `EngineLevel_Frame` calls `EngineLevel_NewGame()` whenever `L.disconnected && !Menu_IsOpen()`. `do_map` returns before clearing `L.disconnected` or reopening the menu when `EnginePlayers_LevelAvailable(name)` is false; `EngineLevel_NewGame` falls back to `Engine_LevelName()` only if FIRST_LEVEL unavailable, and on a fresh boot that name may be `""`.
- **Failing scenario:** Start with the pack missing `MAPS\COMPANY.VBM` (or rule_netgame mode where COMPANY's flags fail `LevelAvailable`), run `DISCONNECT`/`endingflics`/`queuedemoloop`, and close the menu. Every frame `disconnected && !Menu_IsOpen()` re-requests `MAP` with an unavailable name; `do_map` logs "Not a valid map" and returns; `L.disconnected` stays 1 and the menu stays closed. No level change ever completes and the engine spins one failing map request per frame.
- **Fix:** On `do_map`/`do_warp` rejection when `L.disconnected` is set, clear/re-open the menu (or set a terminal idle state) and stop re-requesting; have `EngineLevel_NewGame` verify availability and log/choose a valid fallback instead of requesting an empty/current-unavailable name.

### F6 — LOW/MEDIUM: `EngineLevel_OfferChoice` accepts level index 0 (`""`), offering an unresolvable exit
- **Files:** `src/engine/engine_level.c:902-915`, `:233-239`, `:236-238`; `src/engine/world/world_players.c:137-140`.
- **Evidence:** `World_LevelName(0)` is `""` (non-NULL), so `OfferChoice`'s `World_LevelName(levels[i]) != NULL` check admits 0. `text_show` displays `World_LevelTitle(0)` = "San Antonio" for it. `EngineLevel_Accept` builds `REQ_WARP` with `target=""`; `do_warp` fails `EnginePlayers_LevelAvailable("")` and logs "Not a valid map" (engine_level.c:767-770).
- **Failing scenario:** A script passing 0 among offered transition levels presents "San Antonio"; selecting it accepts the exit, clears the exit UI/state in `EngineLevel_Frame` (`L.state = RUNNING`, `L.request = NONE`), and silently discards the transition at the next frame. The player leaves the exit prompt without changing levels.
- **Fix:** Exclude level 0 (or any name that is empty/unavailable) from `OfferChoice` (require `World_LevelName(n) && World_LevelName(n)[0]`), or validate `EnginePlayers_LevelAvailable` at offer/accept time and cancel otherwise.

### F7 — LOW: `EngineLevel_Cancel` / `text_show` choice selection uses unchecked `L.selected` against `L.choices`
- **Files:** `src/engine/engine_level.c:233-239`, `:902-915`, `:949-952`.
- **Evidence:** `EngineLevel_OfferChoice` sets `L.choices` from valid indices and `L.selected = L.choices - 1`. If a later `OfferChoice` is called with count>0 but all names invalid, it returns after `L.choices = 0` without changing `L.selected`/state; if state was already `ENGINE_LEVEL_CHOICE`, `EngineLevel_Selected` returns `L.choice[L.selected]` with stale index while `L.choices==0`, and `EngineLevel_Select` does `% L.choices` (division by zero) if called from `EngineLevel_MenuAction` (state still CHOICE).
- **Failing scenario:** A script re-offers an invalid/empty level list while the exit prompt is already open: `L.choices` becomes 0 but state stays `CHOICE`; pressing up/down reaches `EngineLevel_Select` -> `((L.selected + delta) % 0 ...)` -> integer divide-by-zero crash. (Even a direct `EngineLevel_OfferChoice` on first entry with all-invalid levels returns leaving state `RUNNING`, which is safe; the bug is the second call / state mismatch path.)
- **Fix:** In `EngineLevel_OfferChoice`, if no choices survive, reset `L.state` to RUNNING (or preserve the previous valid list) and clamp/clear `L.selected`; guard `EngineLevel_Select` with `if (L.choices <= 0) return;`.

### F8 — LOW: `World_LevelNameFromPath` does not uppercase and truncates at the first '.'; `EngineLevel_SameName`/`World_LevelForName` already case-fold so naming anomalies are only in service naming/truncation
- **Files:** `src/engine/world/world_level.c:283-293`, `src/engine/engine_level.c:158-165`, `src/engine/engine_subsystems.c:1254-1276`.
- **Evidence:** `Engine_SwapMap` builds `MAPS\<level>.VBM` and then `World_LevelNameFromPath(path, g_level_name)` stops at the first `.` and copies raw case. All WARPTO/map callers uppercase via `copy_name`, so the tested paths are consistent; but a direct `Engine_SwapMap` call (e.g. engine_demo.c:417 `Engine_SwapMap(D.map)`, or a future console path) with a mixed-case name produces lowercase `g_level_name`. Then `World_SpawnLevelEx` runs `run_level_service(w, level, "_pre", "default_pre")` and service lookup for `<level>_pre` / `<level>_post` uses the raw name; `Object_FindService` is case-insensitive in SCRIPTS.RPC only if the loader helper is, otherwise those level services are skipped. A level name containing a dot (e.g. custom `FOO.BAR`) also maps to `FOO`, colliding with another map.
- **Failing scenario:** A custom/mixed-case map loaded by direct `Engine_SwapMap("maps\\company.vbm")` gets `g_level_name="company"`; if service lookup is case-sensitive in the port's object layer, `company_pre` is not found and `default_pre` runs instead; `World_LevelForName`/title lookup still works case-insensitively, masking the mismatch. Level names with an internal dot are silently truncated.
- **Fix:** Uppercase in `World_LevelNameFromPath` (matching retail names) and document/handle dots by stripping only the known `.VBM` suffix rather than the first `.`; or normalize `g_level_name` in `Engine_SwapMap`.

### F9 — LOW: stale/dead documentation claims in engine_frame.c about the camera service
- **File:** `src/engine/engine_frame.c:36-67` vs `src/engine/pcode/prims.c:122-130,2658-2665`.
- **Evidence:** The header claims `CameraUpdatePosition` "cannot be executed in the port ... faults on unregistered prims" and that the camera actor's angles are produced by the synthesized source instead. `prims.c` now registers `copyFloatToInt`, `copyIntToFloat`, `cameraAngleAdjust`, `cameraAngleAdjust2`, `findNonThinkingVisible` and `findActorsInRange`, and `engine_camera.c:96-120` runs the real service every frame. Also `engine_frame.c:1231-1238` gates the synthesized `camera_follow_step`/`camera_actor_step` on `EngineCamera_Slot() < 0`; with SCRIPTS.RPC loaded, `EngineCamera_Spawn` always creates a camera actor so the synthesized path is dead, which is correct only if the real service truly succeeds.
- **Failing scenario:** A script-provider regression or a map where the service faults leaves `EngineCamera_Frame` returning early (`rc != 0`), `g_height`/flags unread, and because `EngineCamera_Slot() >= 0` the synthesized fallback never runs — the camera stays at the spawn origin/zero angles with no fallback, contrary to the documented degraded path.
- **Fix:** Update the header to the current state (or keep the synthesized fallback reachable when `CameraUpdatePosition` returns an error: track a `g_service_ok` flag and fall back to `camera_follow_step/camera_actor_step` when the service fails).

### F10 — LOW: `World_QueryService` ignores `World_RunService` failure beyond a missing natural; returns 0 rather than the caller's `a1` if AMsgParm1 is undeclared
- **File:** `src/engine/world/world_level.c:53-66`.
- **Evidence:** Comment claims "A missing service leaves AMsgParm1 = a1, which retail then returns." If the service exists but the object declares no `AMsgParm1` natural (or `World_GetNatural` fails), `r` stays 0 instead of `a1`. Retail `FUN_0047de10` writes the global `_DAT_006d49cc` directly before calling `FUN_00459280(0,...)`, so a missing serviced still returns the written value, and a service fault should not erase it; the port's natural lookup can fail silently if the object differs (DEFAULT.RPC vs SCRIPTS.RPC or malformed RPC).
- **Failing scenario:** Run `World_SpawnLevelEx` against an object lacking `AMsgParm*` naturals (e.g. a stripped/failed SCRIPTS.RPC load): `World_QueryService` returns 0 for all `netgame_NoAllow*`/`netgame_isCompetitive` queries instead of echoing `mode`, making `f.competitive=0` and filters appear enabled/disabled wrongly; `skill`/`mode` reads also default silently.
- **Fix:** Return `a1` when `World_SetNatural("AMsgParm1")`/`World_GetNatural` fails, and/or make `World_QueryService` log the missing-natural condition.

### F11 — LOW: `engine_script.c` directive parser silently mangles overlong operator/line tokens and `shot` accepts negative stride
- **Files:** `src/engine/engine_script.c:55-72` (128-byte line, 8-byte op), `:137-149` (`stride > 1024` check only).
- **Evidence:** In `EngineScript_Load`, when an op token exceeds 7 bytes, the loop stops advancing `q` at the limit, then `while (*q == ' ')` fails to skip the token remainder, so `arg` receives the leftover op characters instead of the argument. Lines longer than 127 bytes are truncated before parsing `arg` with no warning. `EngineScript_Present`'s shot branch checks `stride > 1024` but not `stride <= 0` or `h <= 0`; negative stride would make `row + 3*x` and `px[y*stride+x]` index before the buffers.
- **Failing scenario:** A test script `1 cmd a_really_long_console_command` loads op `"cmd"` fine, but an op with >7 chars (e.g. `queuecommand` under a longer alias) or an overlong line puts garbage into `arg` and executes the wrong command/shot path; a PAL framebuffer reporting a negative/zero stride in `shot` causes out-of-bounds reads/writes.
- **Fix:** Reject/truncate lines with a warning, advance `q` past the whole op token even when truncated, and guard `shot` with `stride <= 0 || h <= 0 || stride > 1024 || px == NULL`.

### F12 — LOW: `EnginePlayers_LevelAvailable` seen-cache is case-sensitive and can be filled by casing duplicates
- **File:** `src/engine/engine_players.c:149-196`.
- **Evidence:** File lookup itself is case-insensitive (`vpk_archive_find` normalizes), but `seen[].name` is compared with `strcmp` (line 164) and stored with the original case. 29 slots (`WORLD_LEVEL_COUNT + 8`). Repeated mixed-case calls (`"company"`, `"COMPANY"`, `"Company"`, ...) create duplicate entries until the table is full; after that no lookups are cached and old entries remain.
- **Failing scenario:** A script or console repeatedly queries mixed-case map names; after 29 distinct spellings of valid maps, every later `EnginePlayers_LevelAvailable` re-reads the VBM from the pack (and duplicate cached entries never hit), adding avoidable I/O; results remain correct, so this is low severity.
- **Fix:** Normalize the cache key to uppercase (or compare case-insensitively) and reuse an existing entry regardless of case.

### F13 — LOW: `destroy_tree` depth cap silently leaves nested carried chains alive; `carry_free` counts only initialized list entries (safe today because PAL_Mem_Alloc zeroes)
- **File:** `src/engine/engine_level.c:404-425` (`depth > 4` return), `:365-376`, `:771-803`; `src/pal/desktop/pal_mem.c:5-9`.
- **Evidence:** `destroy_tree` returns when `depth > 4`, leaving deeper weapon/subactor chains live and potentially still flagged FL_PLAYER indirectly; `Carried` is obtained with `PAL_Mem_Alloc` (calloc/zero-filled per contract), which is why `present`/`count[]` are zero when capture is skipped; if the allocator contract ever regresses to non-zeroing, `do_warp` reads garbage `c->present` and `count[]` in `carry_free`/`carry_recreate`. Also `carried` count is not explicitly zeroed after allocation.
- **Failing scenario:** A map/script constructs a player inventory chain deeper than 4 levels across item/weapon/subactor edges; WARPTO destroys the first 4 levels and leaves the rest alive with stale owner/chain pointers, then `save_take` serializes them as live entities in the departed level; `carry_capture` may also miss/free wrong slots on a non-zeroing allocator. Under the shipped zeroing PAL this is latent, not observed in the tested path.
- **Fix:** Guard cycles by a visited bitmap or slot-count/mark array instead of a depth limit; explicitly `memset(c,0,sizeof *c)` after allocation and always initialize `count[]` in `carry_capture` (zero them before the loop).

## Documented claims not implemented / contradicted

1. **engine_frame.c header camera claim** — claims `CameraUpdatePosition` cannot execute and the synthesized source is the shipping path; current code registers the missing prims and always calls the service, and `EngineCamera_Slot() < 0` makes the synthesized path unreachable when scripts are loaded (F9). The "port has no live player-pitch source" note remains true (`publish_player_commands` zeroes `p_CmdPitchDelta`; `Input_Frame` routes mouse motion into `p_CmdAngleDelta`, never pitch), so camera look-up/down is absent.
2. **PD-EL1 "Saves ... one per visited level"** — the `L.saves[WORLD_LEVEL_COUNT + 8]` pool (29 slots) can accept maps outside the 21-entry `World_LevelNames` table (console `map`/`WARPTO` with custom VBM: `EnginePlayers_LevelAvailable` only checks VBM flags), and when full `save_slot` returns NULL so `do_warp` silently skips saving the departed level (engine_level.c:782-789); no eviction/log. Low severity, but the "one per visited level" guarantee is not enforced.
3. **`EngineLevel_State`/`EngineLevel_Selected` robustness** — `EngineLevel_Selected` can return a stale index when `choices == 0` after a failed re-offer (F7); the header says it returns the currently selected choice or -1.
4. **PD-EL8 / startspots** — the port's `arrival_spot` fallback is implemented, but `World_PickStartSpot`'s no-spot behavior differs from 0x497fb0 (F3), and its RNG depends on the level hook being installed; the selftest exercises only the in-level paths.

## What I did NOT verify

- Did not build or run any tests/selftests (read-only constraint; no source edits). All findings are static against decomp/SCRIPTS.RPC and source.
- Did not execute the pcode `Camera`, `CameraUpdatePosition`, `player_spawn`, `PlayerThink`, level `_pre/_post` or exit routines live; whether the current VM actually completes `CameraUpdatePosition` without faults (and what its return/nat values are) is inferred from the disassembly and registered-prim table, not run.
- Did not verify every branch of the 2675-byte WARPTO 0x474090 / 699-byte load-save / reload decomp (e.g. the full `gameinfo`/`respinfo` client-data path, netgame multiple-player carry loops, pcode `FUN_00454c70` global-vs-natural scope beyond the header layout).
- Did not verify physics `PhysGrids` zone ownership against all allocators beyond reading `Physics.c` `phys_build_grid`/`Phys_FreeGrids`: `grids_release` manually `Zone_Free`s counts/cells/cell arrays and then `Phys_FreeGrids` only zeroes; no double-free was observed, but I did not run the zone allocator under repeated level swap/failure.
- Did not verify save/restore across a *failed* `Map_Load` (the dangling `g_world.map` after `MAP_Shutdown`/`Map_Free` noted above is latent; no code path observed dereferencing it while frozen/menu-open, and I did not test it).
- Did not verify audio/MDS playback or PAL synth, PDD page UI beyond `cb_download`/reset, all 21 map tables' title strings against the binary, or VBM files with malformed `kvCount`/`faceCount` (Map_Load validation is in the map lane, not reviewed here).
- Did not verify the multi-player/network (`netId`, teams, 33-player loops) paths: the port implements one local player record (PD-EP1), so retail's 33-record loops in 0x474090/0x497620 and the `netgame_*` server gates (`_DAT_006c188c`) are not exercised; in particular the port spawns and filters non-poly actors unconditionally (world_level.c:193), whereas retail gates actor creation on `_DAT_006c188c != 0.0` at 0x497620:125970 and on `DAT_0068e6a4` in the filter; I did not establish `_DAT_006c188c`'s normal value from the decomp, so I did not raise this as a finding.
- Did not verify `engine_script.c` against actual PAL framebuffer dimensions or `--script` runs; only static bounds checks were reviewed.
- Did not verify `input.h` `INPUT_CMD_*` bit values against the `PlayerThink` script's actual tests, only against the `FUN_0043d520` flag-setter bits; a mismatch between port constants and script expectations would show up only at runtime.

---

## Resolution (coordinator, 2026-12-22)

| Finding | Outcome |
|---|---|
| F1 | Partly refuted: the grid is rebuilt from flags before each use, so stale links are never followed. The real defect, actors a script had unlinked being relinked after a load, is fixed |
| F2 | Fixed: returning to a saved level no longer runs the spawn services (341 script runs, now 14) |
| F4 | Fixed: all destroys go through `World_DestroyActor`, before the slot is freed |
| F5, F6, F7, F8, F10, F11, F12, F13 | F11: open. The others fixed |
| F3 | Documented deviation (retail places the player at the origin, in solid space) |
| F9 | Open (comment in `engine_frame.c`) |

Missed by this audit, found by comparing with a retail recording: `World_QueryService` read `AMsgParm1`
where retail reads `AMsg` (0x47de48), so single-player levels spawned multiplayer-only actors.

### Resolution, continued (Claude Opus 5.6, 2026-12-23)

| Finding | Outcome |
|---|---|
| F9 | Fixed: the head of `engine_frame.c` describes the scripted camera. It also says that the old formula does not take over when the camera service faults |
| F11 | Fixed: a directive that is too long or unknown, or a line that is too long, is reported and left out whole; `shot` needs a framebuffer with a positive size. Tested in `engine_frame_selftest.c` |
