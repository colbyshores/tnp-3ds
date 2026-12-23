# Verification: level start / spawn(0) / inventory destruction / liquids

Model: `litellm/deepseek-v4.1-flash` (deepseek-v4.1-flash), adversarial verifier.
Subject: `evidence/change.diff` (commits a86ef720, 77504065, d057fe77).
Read-only audit of the workspace; this is the only file created. Test builds and mutation
experiments ran in copies under `/tmp/kilo/` (outside the workspace).

## Findings

### F1. MEDIUM — `Entity_Spawn`'s pending-destroy reclaim still leaks carried actors;
        the fix covers `World_DestroyActor` but not the other original destroy path.

- File/line: `src/engine/entity/entity.c:531-544` (the
  `ENTITY_FLAG_PENDING_DESTROY` branch of `Entity_Spawn`, lines 533-539).
- Original evidence: `FUN_00401460` at `evidence/tnp_decompiled.c:219-245`, specifically
  lines 232-234: when a slot is in use with `0x02000000` (`ENTITY_FLAG_PENDING_DESTROY`,
  bit 25) it calls `FUN_00402660(slot)` (Actor_Destroy, which walks `+0x140` weapons and
  `+0x138` items recursively, `evidence/tnp_decompiled.c:1110-1156`) and then
  re-initialises the slot.
- Port evidence: the branch only does `pool->liveCount--` and calls `destroyObserver`
  (`engine_entity_gone`, `engine_subsystems.c:654-658`, wired at 674-675), which calls
  `World_ClearMessages` and `Clactors_EntityDestroyObserver`; it never calls
  `World_DestroyActor` or `destroy_carried`. `Entity_InitTimed` then `memset`s the slot
  (`entity.c:267`), erasing the `+0x140`/`+0x138` chain heads while their actors remain
  live in the pool (forever, until a level reset).
- Concrete failing input: `CorpseAI` sets the pending bit on its own actor
  (`evidence/rpc_dis evidence/SCRIPTS.RPC CorpseAI`, offsets 0x38cd-0x38db:
  `I_EXSI 47; I_PSHID 0x2000000; I_BOR; ...; I_DPSI 47`) and on a spawned temp actor
  (0x39df-0x39e9). `Skill_AdjustActors` also tests bit 25 when counting actors
  (`0x5fa-0x605`), so the path is live in shipped scripts. A corpse that still has items
  or weapons in its chains (anything `DropSelItems`/`Handi_ShouldDropItem` did not unlink;
  e.g. protected/unique items or any direct script that sets the bit) loses its slot on
  the next wrap of `Entity_Spawn` while those item actors stay live and unreachable.
  The commit message's own failure mode ("its weapons stayed in the pool for good") is
  therefore only fixed for `prim:remove`/`World_DestroyActor`, not for pending reclaim.
- Why tests miss it: `world_script_selftest.c:140-156` only calls `World_DestroyActor`;
  no test constructs `ENTITY_FLAG_PENDING_DESTROY` and calls `Entity_Spawn`. A revert of
  any fix made for this branch would stay green (none exists in the diff).

### F2. LOW — `WorldCollide_Reset` no longer resets actor link order, contrary to its
        documented contract; latent for callers that reset motion without re-initing the pool.

- File/line: `src/engine/world/world_collide.c:690-695` (reset now only clears `L` and
  `g_worldFaces`), `src/engine/world/world_collide.h:159-162` ("Forget everything
  remembered about the map and the pool"), and `src/engine/entity/entity.c:489-496`
  (`linkedAt`/`linkClock` are now only cleared by `EntityPool_Init`).
- Concrete failing input: spawn/link actors A then B (so `linkedAt[A] < linkedAt[B]`),
  call `World_SetMotion(&w, &map, NULL)` or `World_DisableMotion` then `World_SetMotion`
  without `EntityPool_Init`; `WorldCollide_ActorKey` still orders by the stale stamps
  instead of slot order. Before this diff `WorldCollide_Reset` zeroed `g_linkedAt` and
  `g_linkClock`, so the order reverted. All shipped level-swap paths call
  `EntityPool_Init` (`engine_subsystems.c:1307`, `entity.c:489`), so I did not find a
  production interleaving; tests also call `EntityPool_Init` in `reset()`/`start()`, so the
  existing suite does not notice. Severity LOW (contract regression, unverified for any
  external caller).

### F3. LOW — "no such spawner" test does not exercise the host spawn provider.

- File/line: `src/engine/world/tests/world_script_selftest.c:135-136` vs
  `src/engine/pcode/prims.c:1657-1662`.
- Evidence: `prim_spawn` rejects `spawnerIndex < 0` before invoking `g_spawn_fn`
  (`arg_as_index(...) == 0 && spawnerIndex >= 0 && g_spawn_fn != NULL`). Therefore
  `call("spawn", 0, 1, a)` with `a[0].v.i = -1` returns `-1` without ever reaching
  `World_ScriptSpawn`; the test passes even if `World_ScriptSpawn`'s `spawner == NULL`
  guard is deleted, and does not cover an in-range dead slot other than 0 or an index
  `>= 512`. The first new spawn(0) check is real (verified below); this second one only
  asserts pre-existing prim behaviour.

### F4. LOW — `moveActor` grid test does not assert the unlink call or its order.

- File/line: `src/engine/pcode/tests/prims_selftest.c:2213-2214` vs
  `src/engine/pcode/prims.c:2233-2251`.
- Evidence: the test records only `g_grid_calls` and the last `index`/`link`, checking
  `g_grid_calls == 2 && g_grid_last_index == 1 && g_grid_last_link == 1`. Calling the
  provider twice with `link = 1`, or linking before writing the origin and linking again,
  would still pass; it never asserts the first call was `link = 0` or that unlink preceded
  the origin store. The source code itself is correct (`prim_move_actor` calls provider
  with 0 before the write and 1 after). This is a test-strength gap only.

## Checked and found right

### 1. spawn(0) / class 0 / pool full

- Original `spawn` primitive `FUN_0044e320` (`tnp_decompiled.c:69515-69552`) does not test
  the spawner for liveness: it resolves the spawner with `FUN_00401310` =
  `DAT_005245d0 + param_1 * 0x1bc` (`tnp_decompiled.c:123-126`), reads origin `+0x68/6c/70`
  and yaw `+0xa4` from that record, calls `FUN_00401460`, stores the spawner index at `+0x24`
  and the level clock at `+0x64`, and draws/discards one CRT `rand` (`0x4aed40`).
  So "class 0" is simply actor index 0; a free zeroed slot 0 produces an actor at
  (0,0,0) yaw 0, and a live slot 0 would be used as the template. The new
  `World_ScriptSpawn` (`world_script.c:255-289`) matches for in-range indices: it reads
  slot 0 through `Entity_At` with no `Entity_IsLive` requirement, spawns at its origin/yaw,
  sets `+0x24` and `+0x64`, and calls `script_rand` once. Out-of-range indices are
  rejected by `Entity_At`/`prim_spawn` (original has no bounds check and would read
  outside the pool; safe hardening).
- Level services really do `push 0; call spawn`: `proving_post` 0x46be6-0x46bed,
  `generate_post` 0x46cea-0x46cf1, `company_post` 0x465f0-0x465f7, `mission_post`
  0x46790-0x46797 (`evidence/rpc_dis evidence/SCRIPTS.RPC <name>`). The port runs
  `common_post` and `<level>_post` with self slot 0 (`world_level.c:172-183,297-300`) and
  starts the pool cursor at 1 (`world_level.c:206`), matching `FUN_00401460`'s
  advance-before-test (`tnp_decompiled.c:219-224`), so slot 0 is normally free.
- Pool full: original `FUN_00401460` calls `FUN_0047f190("Ran out of actors\n")`
  (`tnp_decompiled.c:240-242`), and `FUN_0047f190` shows a fatal-error box followed by
  `FUN_004ad930(1)` (`tnp_decompiled.c:110674-110702`) = process exit; its following
  `goto LAB_004014fa` is normally unreachable. The port's `Entity_Spawn` returns
  `ENTITY_ERR_FULL` (`entity.c:559-560`) and `prim_spawn` converts any negative to `-1`
  (`prims.c:1664`) — pre-existing, documented PD-E2 (`entity.h:48-49`), not introduced by
  this diff. Note that on the port's full path a script that stores the `-1` result into a
  member goes through `vm_entity_member`, which clamps out-of-range indices to slot 0
  (`vm.c:1251-1268`); retail exits before that can happen. I did not change or test this
  (not part of the diff).
- Original level loads zero the actor pool via `FUN_00401000` (called by level restore
  0x472500 at `tnp_decompiled.c:101176` and reload 0x4727c0 at 101279), matching
  `EntityPool_Init` on swap; slot 0 really is zero-initialised at each level start.

### 2. Destroying inventory, recursion, sharing, saves, level change

- Original `FUN_00402660` (`tnp_decompiled.c:1110-1234`): pending/PCSAV cleanup, drain own
  message queue, walk `+0x140` weapon chain (inactive item -> parent chain = -1 + log +
  break, else cut parent to child's next, cut child's field to -1, recurse), then `+0x138`
  item chain identically, then subactors `+0x148` (drain messages, grid-unlink, clear
  `+0x11c`, no recursive inventory destroy), grid-list removal for polyobj flag `0x8000`,
  `FUN_00402a60`, clear `+0x11c`/`+0x120`, decrement live count.
- Port `World_DestroyActor`/`destroy_carried` (`world_level.c:26-57`) matches that chain
  order and semantics: weapons then items; cuts the parent link before recursion; cuts the
  child's same-chain field before `World_DestroyActor`; dead or self child ends the chain
  with `-1` and a log; recursion covers nested chains; only actors in the chains go, so an
  item unlinked/handed to another actor survives. A shared item destroyed by the first
  owner's chain leaves the second owner's pointer dead, and its later destroy hits the
  inactive-item branch and truncates that chain, as in the original. A chain cycle made of
  live actors can re-enter an already-live actor exactly as in the original (port
  `World_DestroyActor` re-checks `Entity_IsLive`, so `Entity_Destroy` is idempotent while
  the hook/clear can run twice); I found no shipped script constructing a cross-chain cycle
  (unverified for malformed script data).
- Items "dropped on death": script drop path `DropSelItems -> ITM_DropItem -> RemoveInvItem`
  (`evidence/rpc_dis evidence/SCRIPTS.RPC DropSelItems/ITM_DropItem/RemoveInvItem`)
  unlinks the item from the chain and calls `prim:remove` on the old item actor before
  `dupspawn` creates the world drop, so the dropped copy is not in the dying actor's chain
  and the new recursive destroy does not eat it. `CorpseAI` calls `DropSelItems` before
  setting the pending bit (0x3904/0x393d vs 0x38cf), and `ITM_DropItem` itself calls
  `prim:unlinkActor` on the drop. This path matches original ordering (original
  `FUN_00402660` is also what `prim:remove` 0x44ed10 invokes).
- Original destroy call sites of `FUN_00402660` (all ten from the decompiled file):
  0x401460 (pending reclaim — **missing in port, F1**), 0x402660 recursion (port
  `destroy_carried`), 0x414f50 and 0x44d8c0 and 0x44dd00 (P_RemovePlayer paths), 0x44ed10
  (`prim:remove` -> port `engine_destroy_entity` -> `World_DestroyActor`,
  `engine_subsystems.c:643-649`), 0x463100 (a flags2 `+0x120 & 0x01000000` sweep; I found
  no port equivalent — unverified whether this console/cleanup handler is modelled),
  0x473b00 (post-load camera destroy -> port `save_apply` line 346 uses
  `World_DestroyActor`), 0x474090 (WARPTO `FL_PLAYER` sweep -> port `destroy_players` ->
  `destroy_tree` -> `World_DestroyActor`, `engine_level.c:411-438,819,832`), 0x497620
  (filtered polyobj -> `world_level.c:285` uses `World_DestroyActor`). The port's
  `WorldEffects_OnDestroy` also destroys subactors via `Entity_Destroy` (`world_effects.c:1395-1405`),
  which matches the original's non-recursive subactor loop (0x402660 lines 1157-1176).
- Player at level change: `do_warp` captures player + items/weapons/subactors first
  (`carry_capture`, `engine_level.c:385-406`), then `destroy_players` (`destroy_tree`,
  `engine_level.c:411-438`, called at 819) clears every list before `World_DestroyActor`,
  so the new recursion cannot destroy carried items before `carry_recreate`; entering the
  target destroys any saved players first (line 832) then recreates. Saving copies raw
  pool slots including chain fields (`save_take`, `engine_level.c:241-276`) and restores
  them (`save_apply`, 305-350), so inventory survives saves; `save_apply`'s camera destroy
  now goes through `World_DestroyActor`, matching 0x473b00.
- Original also calls `FUN_00402660` in P_RemovePlayer paths 0x414f50/0x44d8c0/0x44dd00;
  the port's `EngineLevel_LeaveGame` (`engine_level.c:693-701`) only sets `disconnected`
  and leaves actors alive (no destroy call), so there is no inventory leak there, but the
  player-removal destroy itself is not modelled (pre-existing gap, not introduced here).

### 3. Other `*_Init` early returns when no `--map` / 4. Loading a save from the menu

- `MAP_Init` (`engine_subsystems.c:417-436`) is the only subsystem `*_Init` conditioned on
  `c->map_name`. After this diff it installs `Map_SetFaceFlagsHook(Tex_LiquidFaceFlags)`
  unconditionally (line 423). The only other step skipped by the early return is
  `World_LevelNameFromPath(c->map_name, g_level_name)` (line 433); every menu/load path
  sets `g_level_name` in `Engine_SwapMap` (`engine_subsystems.c:1305-1322`) before
  `Engine_SpawnWorldEntities`/`World_SpawnLevelEx`: `do_map` -> `swap_map` -> `Engine_SwapMap`,
  and menu save load `do_load` -> `game_install` -> `enter_level` -> `swap_map` ->
  `Engine_SwapMap`. No missing level-name setup found.
- Other init early returns are unrelated to `--map`: `RES_Init` no pack (`vpk_count==0`),
  `TEX_Init` no pack or color-table failure, `PC_Init` no pack/no SCRIPTS.RPC, `R_Init`
  video failure, `AUD_Init` mixer failure, `CON_Init`/`MNU_Init` none. They behave the same
  for `--map` and menu paths.
- Loading a save from the menu goes through `do_load` -> `save_apply`; map loading happens
  in `Engine_SwapMap` after `MAP_Shutdown`, and the face-flags hook set in `MAP_Init` is
  process-global and not cleared by `MAP_Shutdown`, so menu-loaded maps get liquids too.
  (The hook also stays installed after `Engine_ShutdownSubsystems`; harmless, and the new
  test relies on `Map_Load` after shutdown/init seeing it.)
- `Tex_LiquidFaceFlags` (`tex/liquid.c:184-217`) implements the original per-face lookup
  against the LIQUID.TXT residual list (`tnp_decompiled.c:124409-124420`, table loaded at
  `114786-114810`), setting flag 8 and damage bits. Original loader applies it on every
  `ParseVBMFile`, so moving the hook out of the `--map` branch matches retail.

### 5. Tests can fail (mutation checks actually run in `/tmp/kilo/verify`, not workspace)

Baseline: no-pack suites passed (`run_tests.sh`: anim, asset, boundary, camera, clactors,
console, input, menu, net, pal, parity, pcode-object, pcode-prims, project, render, trace,
zone; `entity` synthetic 160 checks; `world_msg_selftest` 35; `world_motiontest` PASS;
`world_collide_selftest` PASS; `world_script_selftest` 27 checks). `pcode-values`/
`pcode-vm`/`world` failed only compiling because `rccobj.h`/RCCDIR is absent in this
isolated copy; `world` individual targets not needing RCC were run manually as above.
Pack-requiring suites (`entity`, `levels`, etc.) could not run (no TC packs).

Reverting each fix in the `/tmp` copy and rebuilding the affected harness:

| Fix reverted | Result |
|---|---|
| `World_ScriptSpawn` liveness guard restored (`if (!Entity_IsLive(...)) return -1`) | `world_script_selftest` 27 checks, **1 failure**: "spawn(0) by a level service: slot 0 is free" (line 134) |
| `destroy_carried` calls removed from `World_DestroyActor` | `world_script_selftest` 27 checks, **6 failures** (lines 150/151/155: carried actors stay live, counts wrong) |
| `Entity_GridCell` reverted to truncation-toward-zero | `entity_selftest` synthetic 160 checks, **1 failure**: "x=-10 is outside the grid" (line 673); the 255.9 check alone would not have caught it |
| `Entity_Linked(pool, slot)` removed from `Entity_Spawn` | `prims_query_selftest` 609 checks, **2 failures**: "a new actor is first at once" and "two spawned in one tick" (lines 628-645 path) |
| `prim_move_actor` actor-grid provider calls removed | `prims_selftest` 420 checks, **1 failure**: "moveActor takes the actor out of the grid and links it again" (line 2213); `prims_query_selftest` also **1 failure**: "the tick leaves that alone" |
| `WorldCollide_BrushFirst` returns `1` instead of `a != b` | `world_collide_selftest` **2 failures**: "a brush is not before itself" (line 1351) |
| `MAP_Init` hook move reverted | Not runnable here (no packs); by inspection the new `engine_level_selftest.c:614-629` would count 0 liquid faces on NUCLEAR (hook otherwise NULL until `MAP_Init` with `--map`) and fail `liquid == 45`. No other test asserts liquid marking through `MAP_Init`. |

Test-strength notes separately recorded as F3/F4; also the inventory test does not kill the
`item == slot` guard (removing it still terminates because the chain field is overwritten
with -1 before recursion) and does not test `Entity_Spawn` pending reclaim (F1).

### Other observed differences (not counted as defects)

- Log text on a dead chain entry is `"inventory: inactive item"` in the port
  (`world_level.c:38`) vs `"weapon inv: inactive item\n"` / `"item inv: inactive item\n"`
  in the original (`tnp_decompiled.c:1136,1149`).
- Order in `World_DestroyActor`: the port destroys chains before
  `World_ClearMessages`; original drains the actor's own message queue first
  (`tnp_decompiled.c:1125-1130`) and clears `+0x1b0` at entry. No script runs during the
  interval, so I found no observable effect, but it is a sequencing difference.
- `Entity_GridCell` now rejects NaN (`entity.c:811-812`); original computes through
  floor/`__ftol` and would convert NaN via implementation-defined integer conversion. The
  port comment calls this out deliberately; finite values match floor semantics.
- `entity.h:695-696` (in the `Actor_GridLink` header comment) still describes the old
  truncation-toward-zero cell formula while the implementation and tests now use floor;
  documentation stale only.

## Evidence reviewed

- `evidence/change.diff`; `evidence/tnp_decompiled.c` functions 0x401310, 0x401370,
  0x401460, 0x402660, 0x402980, 0x402a60, 0x414f50, 0x43e510, 0x44d8c0, 0x44dd00,
  0x44e320, 0x44ed10, 0x463100, 0x473b00, 0x474090, 0x497620, 0x4ad270, 0x7f190,
  plus parse-face liquid loop at 124409-124420 and liquid load at 114786-114810.
- `evidence/rpc_dis evidence/SCRIPTS.RPC` disassembly of `common_pre/post`,
  `default_pre/post`, all `<level>_pre/post` helpers (spawn calls), `proving_post`,
  `generate_post`, `company_post`, `mission_post`, `CorpseAI`, `Skill_AdjustActors`,
  `DropSelItems`, `ITM_DropItem`, `RemoveInvItem`, `RemoveAtNoMessage`, `KillCreature`.
- Source: `world_script.c`, `world_level.c`, `world_effects.c`, `world_collide.c`,
  `world_query.c`, `world_motion.c`, `entity/entity.c/.h`, `pcode/prims.c`, `vm.c`,
  `engine_subsystems.c`, `engine_level.c`, `engine_camera.c`, `map/map.c`, `tex/liquid.c`,
  and all test files touched by the diff (lines cited above).
- `research/notes/analysis/map-geometry.md` §5.2 (0x496ad0 grid insert using
  `FUN_004ad270`/`FUN_0043e510`) and `research/notes/names/DEDUP.md` (0x43e510 = `__ftol`,
  0x4aed40 = `rand`), corroborating the floor and rand calls.

## Resolution (coordinator, after the audit)

| Finding | Result |
|---|---|
| F1 | **Fixed**: `Entity_Spawn` destroys a pending actor through `EntityPool.reclaim`, which the engine sets to `World_DestroyActor` (0x401460 calls 0x402660). The new check in `world_script_selftest` fails without it. Twelve scripted runs are unchanged, so no pending actor with inventory was reclaimed in them. |
| F2 | Comment corrected: the link order is the pool's, and every level starts that afresh. |
| F3 | No change: the check is about the script call, which is what scripts see. |
| F4 | **Fixed**: the test asserts out, then in. |
| 0x463100 | Still not modelled: no direct caller in the decompiled code; it compares two command arguments and then sweeps actors with a bit in +0x120. Who registers it was not traced. |
| Player removal (0x414f50, 0x44d8c0, 0x44dd00) | Known gap, belongs to multiplayer. |
| `entity.h` cell formula | Comment corrected. |
