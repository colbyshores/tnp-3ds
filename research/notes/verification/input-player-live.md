# Adversarial verification — input / player entity / live camera

- Verifier: `litellm/deepseek-v4.1-flash` (variant: high)
- Date: 2026-12-04
- Scope: `src/engine/input/*`, player section of `engine_subsystems.c`,
  `engine_frame.c` input/render/trace, `engine_main.c` `--window`/`--trace-player`,
  `config/config.*`, `pal/desktop/pal_video.c` `PAL_Video_Show`.
- Mode: read-only. Ghidra untouched; `/mnt/nas/Vaults` untouched.
- Verdict: **PASS WITH FINDINGS** (functional seam works end-to-end; several latent
  correctness/robustness defects and one non-asserting test).

## Command results (exact)

- `make -C src/engine/input/tests test` → `8 checks, 0 failures` (exit 0). All 8 lines `ok`.
- `make -C src/engine` → `Nothing to be done for 'all'.` (exit 0).
- `make -C src/engine boundary` → `engine-object undefined symbols:` (empty list),
  `PAL boundary OK` (exit 0).
- `./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM' --window --frames 2`
  → exit 0; `R: video 320x200 (window shown)`; `PLAYER: spawned at startspot slot 258 at 960,-824,48`;
  `world: 258 entities bound`; frames 1–2 `faces 0/5266`. (DISPLAY=:1 already present; no X started/stopped.)
- Same without `--window`, plus `--trace-player` → `R: video 320x200 (hidden; pass --window to show)`,
  `player (960,-824,48) v 0,0,0 yaw -90` on both frames.

## Findings

| ID | Sev | Location | Finding |
|----|-----|----------|---------|
| E1 | **Medium** | `input/tests/input_selftest.c:88-91` | The "bad player slots are ignored" case is `check(1, ...)` — an unconditional pass. `Input_Frame(&pool,-1,…)` / `(…, ENTITY_MAX_SLOTS+5, …)` are called but nothing about them is asserted. The no-crash claim is real only because a crash would abort before the print, not because the check can fail. |
| A1 | **Medium** | `input/input.c:138-150` | Diagonal movement is not normalised: `fwd` and `strafe` are each ±1, so W+D gives `sqrt(2)*speed` (≈283 at walk) versus 200 cardinal. No test covers diagonals. |
| A2/B1 | **Medium (latent)** | `entity/entity.c:482,687`; `scene/scene.c:149,156`; `input/input.c:131,148` | Angle-unit split: `Entity_Spawn`/`Entity_SetAngles` store yaw raw (degrees; scene + selftest assume degrees), but the spawn-key `"angle"` handler stores `DegToRad`. `Engine_FindPlayerSlot` may designate a KV-spawned world actor; input/camera would then read radians as degrees. Not triggered on COMPANY (dedicated player at slot 258), but fragile. |
| B2 | **Medium (latent)** | `engine_subsystems.c:551-586` | `Engine_FindPlayerSlot` compares Manhattan distance to the hard-coded `SCENE_SPAWN_*` (COMPANY) constants, not the map's actual `STARTSPOT06`. It can pick an arbitrary nearby prop, or nothing, on other maps. On COMPANY the constants equal STARTSPOT06 (960,-824,48), so the live run is correct. |
| B3 | **Low-Med** | `engine_subsystems.c:608-634`; `physics/physics.c:884-889` | The "boxed on all four sides" unstick guard needs all four ±8 probes to hit at distance `<0.05`. The sweep skips resting/away contacts and is unreliable when the origin is *inside* a brush (the exact failure it guards). A single-face obstruction correctly returns "not blocked", so the fallback is rarely/never reached. |
| A3 | **Low** | `input/input.c:116-136` | Mouse dx/dy are only cleared on the success path. If the player is absent/dead, `Input_Frame` returns before the reset, so mouse motion accumulates and is applied as a burst when a player becomes live. |
| A4 | **Low** | `input/input.c:132-141` | LEFT/RIGHT arrows do double duty (turn and strafe). Pure arrow turning always strafes; the comment calls this "usable" but it is an awkward control compromise. |
| A5 | **Low** | `input/input.c:87-91`; `pal/desktop/pal_input.c:87-95` | `PAL_Input_Init` always returns `PAL_OK` (it ignores `SDL_InitSubSystem` failure), so the "input device unavailable; control disabled" branch in `Input_Init` is dead code. Headless init always "succeeds". |
| B4 | **Low** | `engine_subsystems.c:549,726,758-761` | `g_player_slot` is cached once and never revalidated. If the player entity is destroyed, `Input_Frame`/`phase_render` correctly fall back via `Entity_IsLive`, but if the slot is reused the new entity silently becomes the player. |
| F1 | **Low** | `engine_frame.c:118-120` | Comment still says the camera is "the pinned third-person follow rig tracking the COMPANY spawn"; the code (153-174) tracks the live player and only falls back to the spawn. |
| F2 | **Info** | `engine_main.c:450-451` | `--trace-player` usage line is duplicated. |
| D1/F3 | **Info** | `engine_subsystems.c:374-380,411-414` | `PAL_Video_Show(1)` runs in R_Init (subsystem 4) before the palette upload in TEX_Init (subsystem 5). Benign: no present occurs until after all init, but the window exists un-paletted for a moment. |
| E2 | **Info** | `/tmp/kilo/*_before.png` | `e_before/e_after` are pixel-identical (`compare -metric AE` = 0); only `a` (34,406 px) and `g` (27,447 px) differ. Input capture/evidence repeatability is 2/3, not 3/3. |

## Verified (evidence read)

- Key map and units are internally consistent for the port player: W/UP = +fwd, S/DOWN = −fwd,
  D/RIGHT = +strafe, A/LEFT = −strafe; yaw radians only for trig; angles remain degrees.
- Frame-time clamp `[0, 0.1]` is applied before turn/strafe (`input.c:124-125`); first frame `dt=0` is safe.
- Z velocity is preserved (`vel[2]` passed through), pitch/roll untouched; no uninitialised state
  (`g_key`, `g_mouse_*`, `g_trace` are static/zeroed; outputs guarded by NULL checks).
- Handlers registered in `Input_Init`, cleared in `Input_Shutdown`; `g_inited` guards grab/shutdown.
- Ordering is correct: `phase_input` sets velocity, then `World_Tick` applies it, then `phase_render`
  reads the post-tick origin — camera sees this frame's movement.
- Camera tracks live player each frame, with `SCENE_SPAWN_*` fallback when no live player (verified in log).
- `--window` is value-less in both `Config_Load` and `Engine_Main` and does not consume the next argv;
  default `show_window=0`; `PAL_Video_Show` no-ops when `vid.window == NULL`.
- `PAL_Video_GetFramebuffer` aliases the SDL surface (`vid.pixels = s->pixels`), so the window blit shows
  the rendered frame; palette is applied to that surface.
- Player spawn checks `Entity_Spawn < 0`; pool has room (258 world + 1 = 259 of 512 slots).
- Test links the real `input.c` and real `entity.c` EntityPool; 7 of 8 checks can fail.
- End-to-end movement is corroborated, not merely unit-level: `/tmp/kilo/live10.log` shows
  `(960,-812,48) v 0,165,0 yaw -90` (S at yaw −90 → +Y), and `live11.log`/`live13.log` show
  `960→948/956` with `v≈-165 X` (A/left strafe). These match the code's math and the screenshot diffs.

## Not verified

- Collision/slide behaviour of the player under input (no motion test in `input_selftest`).
- Unstick path (`player_spot_blocked`/`player_find_free_spot`) — never observed firing; logic only.
- Spawn finder/slot-reuse after `Entity_Destroy` (not exercised).
- Window rendering by this audit's own run (screenshots supplied, not re-captured; no input injected).
- Non-COMPANY maps (hard-coded `SCENE_SPAWN_*` and STARTSPOT06 assumptions).

## Overstated comments

- `engine_frame.c:118-120` — "pinned … tracking the COMPANY spawn" is stale; it tracks the live player.
- `engine_subsystems.c:545-548` — "nearest the map's STARTSPOT06 spawn" is actually nearest the
  hard-coded `SCENE_SPAWN_*` constants.
- `input/input.c:143-144` — "keep the turn rate small so both are usable" understates that arrow keys
  always mix turning and strafing.

## Input fixes verification

- Verifier: `litellm/deepseek-v4.1-flash` (variant: high), 2026-12-04. Files re-read: the
  changed regions only. No edits beyond this append.

### Commands (exact re-run)

- `make -C .../src/engine/input/tests test` → **9 checks, 0 failures**.
- `make -C .../src/engine` → `Nothing to be done for 'all'.`
- `make -C .../src/engine boundary` → `PAL boundary OK`.
- `tnp_engine --vpk .../TC/TNP.VPK --vpk .../TC/MAPS.VPK --map 'MAPS\COMPANY.VBM'
  --frames 2 --trace-player` (absolute paths) → exit 0, hidden video; spawn and both frame
  lines:
  `PLAYER: spawned at startspot slot 258 at 960,-824,48`;
  `frame 1 ... player (960,-824,48) v 0,0,0 yaw -90`;
  `frame 2 ... player (960,-824,48) v 0,0,0 yaw -90`.
- Extra `--window` run (for D1): `R: video ... (window will be shown after the palette)`
  → `R: video window shown (palette applied)` → `TEX: colour tables loaded`; exit 0.

### Per-finding status

- **E1 — PASS.** `input_selftest.c:101-116` snapshots origin/velocity/angles, calls
  `Input_Frame` with `-1` and `ENTITY_MAX_SLOTS + 5`, and asserts exact equality. Suite is 9
  checks. (Origin equality is incidental to input; velocity/angles are the real assertion.)
- **A1 — PASS.** `input.c:153-157` normalizes when `fwd²+strafe² > 1`. W+D test expects
  141.42136 on each axis, i.e. |v| = 200.
- **A2/B1 — PASS.** `engine_subsystems.c:611,633` parses the degree `roll` KV and converts to
  radians once at spawn; `input.c:139-142` adds radians and uses `angles[0]` directly for trig;
  `engine_frame.c:167` converts entity radians → rig degrees; trace at `engine_frame.c:267`
  prints degrees (`57.295…`); selftest spawns at `-1.5707963268` rad and expects radian results.
  No remaining degree/radian boundary mismatch found.
- **B2 — PASS.** The `SCENE_SPAWN_*` proximity scan is gone; `Engine_FindPlayerSlot`
  (`engine_subsystems.c:551-561`) only revalidates `g_player_slot` and returns `-1` otherwise.
  Consequence (intended by B2): after destruction there is no respawn, so input stays disabled
  and the camera falls back to the pinned `SCENE_SPAWN_*` values.
- **B3 — PASS.** `grep -rn unstick src/engine/` returns nothing; spawn still works on COMPANY
  (slot 258, above).
- **A3 — PASS.** `input.c:118-121` zeroes both deltas before any early return, so a dead/no
  player does not bank mouse motion. Code-only; no dedicated test.
- **A4 — PASS with wording caveat.** Left/right are turn-only (`input.c:140-141`), A/D strafe
  (`146-147`). The summary phrase "arrows are turn-only" is imprecise: up/down still map to
  forward/back (`144-145`); the code comment correctly says "Right/left arrows".
- **A5 — ACCEPTED (dead branch).** `g_mouse_dy` is reset but never read; pitch is unused.
  Noted, not failed, per instruction.
- **F1 — PASS.** `engine_frame.c:153-154` now says it tracks the live player and falls back to
  the map spawn; matches `159-173`.
- **F2 — PASS.** Exactly one `--trace-player` usage line remains (`engine_main.c:450`).
- **D1 — PASS.** In `TEX_Init` the palette is uploaded (`engine_subsystems.c:409-410`) before
  `PAL_Video_Show(1)` (`411-413`); log order confirms show happens after palette setup and
  before the frames.

### New-defect checks

- `TEX_Init` show call: correct ordering and gated on `show_window`. Residual behavior: if
  `vpk_count == 0` or `Tex_Init()` fails, it early-returns and `--window` never shows the
  window (no palette); acceptable, but the flag silently has no effect in that case.
- `Config_Get` availability: used in `R_Init`/`TEX_Init`; the engine run reaches both, so config
  is initialized before subsystem 4/5.
- Follow rig: `Scene_FollowRig.playerYawDeg` is documented degrees (`scene/scene.h:76-77`);
  `engine_frame.c:167` supplies degrees. Correct.
- Trace yaw: degrees; live log `yaw -90` at radian spawn `-π/2`. Correct.
- Per-frame revalidation: `phase_input` calls `Input_Frame(..., Engine_FindPlayerSlot(), ...)`;
  the finder bounds/liveness-checks (`Entity_IsLive`) each call, and `Input_Frame` re-checks
  (`input.c:125`). Safe. No new blocking defect.

### Verdict

**PASS.** All listed findings are fixed as described; 9/9 selftests pass, the build/boundary
checks pass, and the exact COMPANY trace run exits 0 with a correct spawn and degree yaw. No
blocking new defect; residual notes are the intentional no-respawn fallback and the
texture-failure window case.
