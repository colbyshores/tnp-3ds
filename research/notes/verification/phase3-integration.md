# Phase 3 cross-slice integration audit

**Verdict:** PASS WITH FINDINGS (final tight check, 2026-12-04; INT-03 remains partial by design)

- **Date:** 2026-12-04
- **HEAD:** `bf7c83da2a55babc125895c2e3ac70bb30374685`
- **Auditor:** `litellm/deepseek-v4.1-flash` (adversarial verifier; `variant: high`)
- **Scope:** cross-slice seams at HEAD only: engine lifecycle, subsystem init/teardown,
  map/entity/player spawn handoff, input/menu/frame ordering, audio/HUD/trace hooks, and
  the `--dump-frame` / `--menu` / `+command` CLI paths. Per-slice correctness and prior
  audit reports were not used as evidence.
- **Authoritative build:** clean HEAD export at `/tmp/kilo/tnp_head`; runtime with SDL dummy
  video/audio drivers and `TC/TNP.VPK`, `TC/MAPS.VPK`, `MAPS\COMPANY.VBM`.
- **Report rule:** this is the only file created or edited by this audit.

## Summary

Five integration findings are reported: two Medium, three Low. Four additional items are
disclosed limitations already stated by the owning headers/source, not new defects. The
clean HEAD build and PAL boundary check pass, and the tested init-failure and teardown paths
unwind in reverse order without crashes.

| ID | Severity | Finding |
| --- | --- | --- |
| INT-01 | Medium | A missing optional `SCRIPTS.RPC` suppresses world-entity and player spawn, despite `PC_Init` documenting the missing object as non-fatal. |
| INT-02 | Medium | Menu `START` stores a skill and closes the menu, but no production path consumes `Engine_MenuSkill()`; the world was already running before the menu. |
| INT-03 | Low | The menu is an overlay, not a gate: `World_Tick` and subsystem updates continue while the menu is open. |
| INT-04 | Low | `--follow` help promises `pitch = -atan2(height,boom)`, but `Scene_FollowCamera` always writes the fixed `-65` degree retail tilt. |
| INT-05 | Low | `--dump-frame` ignores `--menu` and `+commands`; a requested menu dump contains only the world view. |
| INT-06 | Info | `--fov` is accepted and logged, but the projection path ignores it (disclosed in `scene.h`). |
| INT-07 | Info | Audio listener remains at the pinned spawn pose; no production player/camera update calls it (disclosed in `engine_audio.h`). |
| INT-08 | Info | Live HUD ammo/armor values are placeholders, and `--dump-frame --hud` uses stand-ins (disclosed in `hud.c`). |
| INT-09 | Info | `Trace_Frame` emits a synthetic record rather than sampling live entities (disclosed in `trace.h`). |

## Findings

### INT-01 — Medium — Missing `SCRIPTS.RPC` removes the player, not just scripting

`PC_Init` logs the missing object as non-fatal and records `World_SetObject(..., NULL)`:

- `src/engine/engine_subsystems.c:509` — “a missing object is non-fatal”
- `src/engine/engine_subsystems.c:529` — logs `SCRIPTS.RPC not found ... entity tick has no object`
- `src/engine/engine_subsystems.c:557` — clears the world object

But `Engine_SpawnWorldEntities` returns before **both** entity spawning and the player spawn:

- `src/engine/engine_subsystems.c:701` — `if (!g_world_up || g_map == NULL || g_scripts_rpc == NULL) return 0;`
- `src/engine/engine_subsystems.c:743` — `Engine_SpawnPlayerEntity()` is inside the gated body

Observed with the map pack only (no `TNP.VPK`):

```
INFO: PC: SCRIPTS.RPC not found in the mounted packs; entity tick has no object
INFO: world: 0 entities bound
```

There is no `PLAYER:` line. With both packs the same command logs `258 entities bound` and
spawns the player at slot 258. The entity pool and player are engine-owned, not script-owned,
so the missing-script contract and the spawn dependency disagree. The engine still boots and
renders the map, so this is not a crash; it is a functional gap for any supported partial
installation or diagnostic pack set. If “non-fatal” is intended to mean “boots with no
gameplay,” the player omission should be stated explicitly; otherwise spawn should be gated
only on the map/world.

### INT-02 — Medium — Menu START has no production consumer

`phase_input` handles `MENU_ACT_START`, stores the selected skill, and closes the menu:

- `src/engine/engine_frame.c:88` — `g_menu_skill = Menu_Skill();`
- `src/engine/engine_frame.c:89` — `MENU: single-player start requested; skill stored`
- `src/engine/engine_frame.c:380` — `int Engine_MenuSkill(void) { return g_menu_skill; }`

`Engine_MenuSkill()` has no production caller in the engine. World setup, entity binding, and
player spawn all happen during `Engine_InitSubsystems`, before `+commands` and before the frame
loop (`src/engine/engine_subsystems.c:694` and surrounding startup in `engine_main.c`). The
menu is opt-in (`config/config.c:188` sets `start_menu = 0`), so the shipping no-argument path
does not expose this; `--menu` does.

Result: selecting a skill logs and dismisses the menu, but the simulation already exists and
no game-start transition occurs. If menu-driven start is part of Phase 3 acceptance, this is a
missing integration seam; if it is intentionally parked, the menu header should say so.

### INT-03 — Low — Menu does not gate world or subsystem updates

The render/input phases consult `Menu_IsOpen()` (`src/engine/engine_frame.c:73`,
`src/engine/engine_frame.c:188`), but the server phase does not: `World_Tick` runs
unconditionally at `src/engine/engine_frame.c:119`, and `Engine_UpdateSubsystems()` runs at
`src/engine/engine_frame.c:361` before the menu render. This matches INT-02's “world already
running” behavior: the menu is a visual overlay over a live server/audio loop, not a pause or
boot gate. It is low severity because `--menu` is diagnostic/opt-in, but it should be a
deliberate decision, not an accident of ordering.

### INT-04 — Low — `--follow` pitch help contradicts the implementation

`eng_usage` says the follow rig aims at the player with
`pitch = -atan2(height,boom)` (`src/engine/engine_main.c:463`). `Scene_FollowCamera` instead
always writes the pinned retail tilt:

- `src/engine/scene/scene.h:80` — `pitch = -(90 - SCENE_TILT_DEG)` (fixed calibrated tilt)
- `src/engine/scene/scene.c:160` — `out->pitchDeg = -(90.0f - SCENE_TILT_DEG);`

Observed:

```
--follow 100 50
INFO: dump-frame: follow rig boom=100.00 height=50.00 ... pitch=-65.00 ...
```

The aiming formula for those values is about `-26.57` degrees. Eye placement does use the
supplied boom/height, but pitch does not, so non-default `--follow` dumps look past the tracked
player. This is a CLI/documentation seam rather than a live-render defect: the live rig uses the
default pinned pose, and `scene.h` explicitly says the fixed tilt is intentional. Either the
help text should stop promising the formula or `Scene_FollowCamera` should compute pitch when
explicit boom/height are supplied.

### INT-05 — Low — `--dump-frame` ignores `--menu` and `+commands`

The dump path renders one world view and exits before the interactive frame loop and before
`+command` processing. Observed with both `--menu` and `--dump-frame`:

```
INFO: dump-frame: entity pool attached, 258 entities bound
INFO: dump-frame: facesDrawn=5266 distinctColors=... palette=VAMPIRE.PAL
```

There is no menu in the PPM and no `MENU:`/command output. `--menu` on its own does open the
menu, and `--dump-frame --hud` does draw the HUD, so the omission is specific to menu/command
overlays. Low severity for a one-frame diagnostic path, but the behavior is undocumented in the
usage text.

## Disclosed limitations (not scored as defects)

- **INT-06 `--fov`:** accepted and logged, but `Proj_Face` uses the fixed focal and ignores
  `View_SetCamera` FOV; `scene.h:132` states this explicitly. The usage text still says it
  applies to the projection; the header is the authority.
- **INT-07 audio listener:** `EngineAudio_Init` sets the listener once from the pinned spawn
  pose; there is no live player/camera listener update. `engine_audio.h` discloses this.
- **INT-08 HUD:** live ammo/armor are hardcoded placeholders; `--dump-frame --hud` uses fixed
  stand-in values. The HUD source documents the placeholder state.
- **INT-09 trace:** `Trace_Frame` emits a synthetic position/velocity record derived from tick
  counters, not live entity state. `trace.h` documents the scaffold status.

## Passing seams verified

1. **Clean HEAD build:** `make -C /tmp/kilo/tnp_head/src/engine clean && make -C ...` exited 0
   with no warnings.
2. **PAL boundary:** `make -C /tmp/kilo/tnp_head/src/engine boundary` printed
   `PAL boundary OK` and exited 0. The shared worktree also passed this check at final recheck.
3. **Failure unwinds:** a missing VPK and an invalid map both exited 1 after unwinding the
   initialized subsystems; a `--frames 1` run with no VPK or map exited 0. No crash, double
   shutdown, or use-after-free was observed.
4. **Shutdown order:** menu font blob (`Resource_LoadFile` in `Text_FontLoad`) is released by
   `Text_FontFree` during menu shutdown, which precedes resource shutdown. Texture and map
   teardown flush the scene munge cache before backing resources are released; the flush is
   idempotent (`scene_munge_cache_free` clears its pointers).
5. **Command/frame ordering:** `+cmd` executes after subsystem init and before the frame loop;
   `+menu` toggles the menu before frame 1; `+quit` suppresses frame execution. `+wait`
   continuation runs from the console update after the world tick.
6. **Full-pack live path:** 258 entities bound, player spawned at slot 258, textured render
   reported 5,266 drawn faces and sprites; `--menu` reports `faces 0/0` while open and resumes
   world rendering after closing.

## Test matrix (clean HEAD export)

| Test | Result |
| --- | --- |
| Full packs, `--frames 1` | 258 bound, player slot 258, 5,266 faces, textured, 3 sprites, exit 0 |
| `--menu --frames 2` | menu frames `faces 0/0`, no scene render, exit 0 |
| `--menu '+menu; wait; echo closed'` | `closed` then normal world frames, exit 0 |
| Map pack only, `--frames 1` | `0 entities bound`, no `PLAYER:` line, 5,266 fallback-texture faces, exit 0 |
| `--frames 5 +quit` | no frame log lines, exit 0 |
| Missing VPK | resource init failure, reverse unwind, exit 1 |
| Invalid map | map init failure, reverse unwind, exit 1 |
| No VPK/map, `--frames 1` | exit 0 |
| `--dump-frame --menu` | world-only PPM (5,266 faces), no menu overlay |
| `--dump-frame --follow 100 50` | eye uses boom/height, `pitch=-65.00` (formula would be ≈`-26.57`) |

## Shared-worktree contamination note

The audit initially ran in the shared worktree. A `make -C src/engine` there failed while
concurrent untracked files (`src/engine/world/world_script.c` and related headers, not present
at HEAD) were mid-edit and referenced a private entity symbol. Later the untracked source
changed, and `make` reported `Nothing to be done for 'all'`. Those shared-tree results are not
HEAD evidence and are not used above. All authoritative builds and runtime results come from
the clean export at `/tmp/kilo/tnp_head`. The shared worktree was not modified by this audit.

## Residual risk / coordinator questions

- Is a map-only/missing-`SCRIPTS.RPC` boot expected to retain the player (INT-01), or is “boots
  without gameplay” the intended non-fatal contract?
- Is menu-driven game start in Phase 3 scope (INT-02/INT-03), or explicitly parked?
- Should the CLI help be corrected for `--follow` pitch and `--fov`, or should the diagnostics
  implement the advertised behavior (INT-04/INT-06)?

## Evidence excerpts

```
$ ./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames 1
INFO: world: 258 entities bound
INFO: PLAYER: spawned at entity slot 258
INFO: frame 1: t_ms=0 faces=5266 distinct=... texMapped=... textured=... sprites=3
```

```
$ ./src/engine/tnp_engine --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames 1
INFO: PC: SCRIPTS.RPC not found in the mounted packs; entity tick has no object
INFO: world: 0 entities bound
INFO: frame 1: t_ms=0 faces=5266 ... sprites=0
```

```
$ ./src/engine/tnp_engine --vpk ... --map ... --follow 100 50 --dump-frame /tmp/kilo/follow.ppm
INFO: dump-frame: follow rig boom=100.00 height=50.00 ... eye=960.00,-724.00,98.00 pitch=-65.00 fov=0.00 deg
```

```
$ make -C src/engine boundary
engine-object undefined symbols:
PAL boundary OK
```

## Re-verification — spawn-provider slice (2026-12-04, shared worktree)

**Scope:** the current shared worktree at `/mnt/nas/Development/Take_No_Prisoners`, which now
includes the untracked spawn providers in `src/engine/world/world_script.{c,h}` and the related
engine changes. This is not the clean-HEAD export used by the original audit above. The binary
was current (`built Dec 4 2026 15:16:44`); `make -C src/engine` exited 0 with
`Nothing to be done for 'all'`. No source file was edited for this re-verification; this report
is the only workspace edit. Re-verifier: `litellm/deepseek-v4.1-flash` (`variant: high`).

**Verdict:** PASS WITH FINDINGS. Every requested build, boundary, selftest, and runtime command
exited 0. The `spawn` prim and its host provider match the pinned PD-P18 / `0x44e320` shape. The
remaining open items are the still-unwired menu `START` consumer (INT-02), the intentional
subsystem-service half of INT-03, and two documentation/count-wording mismatches (INT-10,
INT-11).

### Status of prior findings

| ID | Status | Basis in the current shared worktree |
| --- | --- | --- |
| INT-01 | **RESOLVED** | `Engine_SpawnWorldEntities` is now gated only on the world being up and the map being non-NULL (`engine_subsystems.c:705-711`). Map-only boot logs 258 spawned entities and a `PLAYER:` line without `SCRIPTS.RPC`. |
| INT-02 | **OPEN** | `Engine_MenuSkill()` still has no production caller. The only writer is `engine_frame.c:88`; the only definition is `engine_frame.c:386`, and the declaration in `engine_frame.h:27` has no caller. `START` still stores a skill and closes the menu without starting or reconfiguring the world. |
| INT-03 | **PARTIAL** | `phase_server_update()` now returns before `World_Tick` when `Menu_IsOpen()` (`engine_frame.c:119-122`), so the simulation is gated. `Engine_UpdateSubsystems()` still runs unconditionally at `engine_frame.c:367`; this is intentional for the console frame ring and audio, so the “subsystem updates continue” half remains by design rather than as an overlay accident. |
| INT-04 | **RESOLVED (documentation)** | The help text now says the pitch is the fixed retail tilt `-65.0` and explicitly “not -atan2(height,boom)” (`engine_main.c:459-463`). `Scene_FollowCamera` still writes the fixed tilt (`scene.c:160`), so the CLI and implementation now agree. |
| INT-05 | **RESOLVED (documentation)** | The usage text now states that `--menu` and `+commands` are not applied to `--dump-frame` (`engine_main.c:480-481`). The dump behavior is unchanged, but the omission is no longer undocumented. |

INT-06 through INT-09 were not re-scored; they remain disclosed limitations in their owning
headers and are unaffected by the spawn-provider slice.

### New findings

| ID | Severity | Finding |
| --- | --- | --- |
| INT-10 | Low | `Engine_SpawnWorldEntities`'s public contract is stale in `engine_subsystems.h:125-127`: it still says “No-op unless a map is loaded AND SCRIPTS.RPC is bound” and “Returns the number of entities whose entry was bound.” The implementation now requires only the world and map, returns the created entity count, and binds actortype opportunistically. The comment at `engine_main.c:963` repeats the old “No-op without a map or SCRIPTS.RPC” contract. The map-only run above directly contradicts both. This is the old INT-01 contract left behind in comments after the functional fix. |
| INT-11 | Info | The dump path still calls the `Engine_SpawnWorldEntities` result `bound` and logs “entities bound” (`engine_main.c:807` and `818-820`), while the live path calls the same value `spawned` and logs “entities spawned” (`engine_main.c:966`). The return value is the created count, not a binding count; only the dump wording is stale. |

### Spawn-provider conformance (PD-P18 vs decomp `0x44e320`)

The decompiled prim at `tnp_decompiled.c:71624-71655` resolves one spawner index, calls
`Actor_Create(spawner+0x68, +0x6c, +0x70, +0xa4, 0, 0)`, writes `spawned+0x24 =
spawnerIndex` and `spawned+0x64 = DAT_006bc64c`, and pushes the new index or `-1` on the
creation-failure branch. The port matches the pinned shape:

- Argument resolution: float-tagged argument is truncated, otherwise read as int; a negative
  result is rejected (`prims.c:1566-1574`).
- Host spawn: reads the spawner origin and yaw, calls `Entity_Spawn` with yaw only and zero
  pitch/roll, stamps `ENTITY_O_SPAWNER` (0x24) and `ENTITY_O_NEXT_THINK` (0x64), and returns the
  slot or a negative code (`world_script.c:39-80`).
- Failure: a negative provider result is converted to `-1` with the pinned int tag
  (`prims.c:1576-1580`).
- Lifecycle: `ENT_Init` installs both providers after the pool/world are up; `ENT_Shutdown`
  clears both before the pool/world state goes away (`engine_subsystems.c:491,504`).

Documented, non-pinned extensions and safety choices:

- **KV/actortype inheritance.** The provider copies the spawner's world-actor KV index to the
  new entity and binds the spawner's `actortype` when a map/world is present
  (`world_script.c:68-77`). The pinned decomp prim only creates and stamps; it does not copy
  key-values. This is explicitly documented as a port convention in `world_script.h:10-18`.
  It is observable through `keyValueFor`/actortype behavior on spawned actors, but it is not a
  regression against PD-P18.
- **Dead/negative spawner guard.** The port requires `Entity_IsLive` and returns `-1` for a
  dead or negative spawner (`world_script.c:49-53`); the raw decomp has no explicit liveness
  check before `Actor_Create`. The guard is a safety choice and is asserted by the selftest.
- **Clock sampling order.** The prim samples the clock before calling the host provider
  (`prims.c:1572-1574`); the decomp reads `DAT_006bc64c` after successful `Actor_Create`.
  `World_ScriptClock` returns the frame-static `Engine_TotalTime`, so no runtime difference was
  observed; a caller-supplied clock with side effects would see the different order.

### Edge-case behavior

| Case | Behavior | Coverage |
| --- | --- | --- |
| Dead spawner | `Entity_IsLive` false, provider returns `-1`, prim pushes `-1` | `world_script_selftest` check |
| Negative / out-of-range spawner | Same guard, returns `-1` | `world_script_selftest` check |
| Pool full | `Entity_Spawn` returns `ENTITY_ERR_FULL` (`-2`), provider propagates `-2`, prim maps it to `-1` | Temporary `/tmp/kilo/spawn_edge.c` harness: provider returned `-2`; not in the 13-check selftest |
| NULL pool | Provider returns `-1` before touching the spawner | Temporary harness: `-1` |
| NULL map/world | Entity is still created and stamped; KV inheritance still applies if the spawner has a KV index, but actortype/map lookup is skipped | `world_script_selftest` installs `(NULL,NULL,&pool)` and passes the stamp/KV checks |
| Actortype binding failure | Return is ignored; the entity remains spawned and the spawn counter increments | Selftest stub returns `-1` and the spawn checks still pass |

### Command results

| Check | Result |
| --- | --- |
| `make -C src/engine` | exit 0; `Nothing to be done for 'all'`; binary already built at `Dec 4 2026 15:16:44` |
| `make -C src/engine boundary` | exit 0; `PAL boundary OK` |
| `make -C src/engine/world/tests -f Makefile.world check` | exit 0; `world_selftest` 268 checks / 0 failures; mover motion `PASS`; `world_script_selftest` 13 checks / 0 failures |
| Full packs, `--frames 2` | exit 0; 258 entities spawned, player at slot 258; 5,266 textured faces and 3 sprites |
| Map pack only, `--frames 1` | exit 0; `SCRIPTS.RPC not found`; still 258 spawned and player at slot 258; 5,266 fallback-texture faces |
| Full packs, `--menu --frames 2` | exit 0; 258 spawned; both frames report `faces 0/0` while the menu is open |
| Full packs, `--frames 3 '+menu; wait; echo toggled'` | exit 0; `toggled` is printed after the server phase while the menu is open; all three frames report `faces 0/0`. The sequence opens the menu and never sends a second toggle, so the menu remains open; this confirms the console frame ring runs under the menu, not that the world resumes. |
| Temporary edge harness (`/tmp/kilo/spawn_edge.c`) | exit 0; pool-full provider result `-2`; null-pool provider result `-1` |

## INT-02/10/11 re-verification

**Date:** 2026-12-04. **Scope:** current shared worktree; final tight check; report-only edit.
**Verdict:** PASS WITH FINDINGS — INT-03 remains PARTIAL by design; no new defects found.

### Statuses

- **INT-02 — RESOLVED.** `CON_Init` registers `RULE_SKILL` in `src/engine/engine_subsystems.c:862-866` with default `0`, bounds `[0,3]`, and `CON_FLAG_CLAMP`. `phase_input`'s START branch (`src/engine/engine_frame.c:89-97`) stores `Menu_Skill()`, formats `"RULE_SKILL %d"` into a 32-byte buffer, and calls `Console_StuffCmd(cmd, 0)`. `Menu_Activate` sets `MENU_CLOSED` before recording `MENU_ACT_START` (`src/engine/menu/menu.c:128-131`), so the same frame's `phase_server_update` sees the menu closed and runs `World_Tick`. This is a production consumer: the menu transition writes through the engine console, not a test-only getter. The cvar is not yet read by gameplay (the documented later slice); the consumer verified here is the menu-to-console path. The `Engine_MenuSkill()` accessor remains unused, but the skill selection is now consumed via the cvar.
- **INT-03 — PARTIAL (by design).** `src/engine/engine_frame.c:127-131` still states that the menu gates the world (`World_Tick` early-returns) while subsystem updates continue so the console frame ring and audio stay responsive. Confirmed by the unconditional `Engine_UpdateSubsystems` call at `src/engine/engine_frame.c:375`, after `phase_server_update` at `:374`. Intentional documented partial, not a defect.
- **INT-10 — RESOLVED.** `src/engine/engine_subsystems.h:122-128` now says the spawn is a no-op unless the world and map are up, a missing `SCRIPTS.RPC` only makes binding opportunistic, and the return is the number of entities CREATED. The matching `engine_main.c:961-964` comment agrees. No stale "requires SCRIPTS.RPC" contract remains in the spawn path.
- **INT-11 — RESOLVED.** The dump path uses the `spawned` result (`src/engine/engine_main.c:807`) and logs "entities spawned" at `:818-820`; the live path does the same at `:966`. Observed dump output: `dump-frame: entity pool attached, 258 entities spawned`.

### New-defect checks

- **Name/case/clamp:** uppercase query works; `+rule_skill 2` then `+RULE_SKILL` reports `2`; `+RULE_SKILL 99` clamps to `3`. `Console_FindVariable` uses `con_ci_eq` (`src/engine/console/console.c:223-230`); query format is `%s = %g [%.2f, %.2f]` (`:381-394`).
- **START quoting:** the formatted command is fixed numeric 0..3 in a 32-byte buffer; no user-controlled quotes or semicolons, so `Console_StuffCmd` tokenization is safe.
- **User gate 0:** intentional engine-origin write; `RULE_SKILL` is not `CON_FLAG_USER_RO`, and a command-line query through `from_user=1` succeeds. No bypass defect.
- **Header/docs:** `menu.h` and `engine_frame.h` document that the gameplay effect is a later slice; no stale “bound” claim in the spawn/dump path.

### Commands run

| Command | Result |
| --- | --- |
| `make -C src/engine` | exit 0; `Nothing to be done for 'all'`; binary current |
| `make -C src/engine boundary` | exit 0; `PAL boundary OK` |
| `--frames 1 '+RULE_SKILL 2' '+RULE_SKILL'` | exit 0; `RULE_SKILL = 2 [0.00, 3.00]` |
| Map-only `--frames 1` | exit 0; 258 entities spawned; player at slot 258; no `SCRIPTS.RPC` required |
| `make -C src/engine/world/tests -f Makefile.world check` | exit 0; 268 checks / 0 failures; mover motion PASS; 13 checks / 0 failures |
| Extra: `+rule_skill 2`, `+RULE_SKILL 99`, full-pack dump | exit 0; case-insensitive set `2`, clamp `3`, dump `258 entities spawned` |

**Final:** PASS WITH FINDINGS. The only remaining item is INT-03's documented, intentional partial gate; INT-02, INT-10, and INT-11 are resolved.
