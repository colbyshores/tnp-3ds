# Audio listener live wiring — adversarial verification

- Verifier: `litellm/deepseek-v4.1-flash` (`variant: high`)
- Date: 2026-12-05
- Scope: the NEW live audio-listener publish — `src/engine/engine_frame.c`
  (`publish_audio_listener`, `phase_input`), `src/engine/audio/engine_audio.c`
  (setter, provider spawn attenuation, 10 Hz refresh), `src/engine/scene/scene.{c,h}`
  (follow-camera origin, pinned constants), against the authority in
  `research/reference/SPAWN_CAMERA_LIVE.md` and §6 of `research/notes/analysis/audio-subsystem.md`.
- Method: narrow source read, clean engine rebuild, boundary check, the audio test
  suite, and a 3-frame COMPANY run with `--trace-player`. No code or other note was
  modified; this file is the only write.

## Verdict

**PASS WITH FINDINGS** — the wiring is structurally correct and closes the old
`EngineAudio_SetListener` "no production caller" gap (F6 in `audio-integration.md`).
But the pinned live pose is **not reproduced by the current COMPANY run**:
STARTSPOT06 is wedged for the 25/64 player hull, the port relocates to STARTSPOT07,
and the resulting listener is ~113 units from the pinned eye with a pan 90 degrees
away from the pinned value. The header still says the listener is spawn-only with no
production caller.

The code formula is right for the pin it claims; the pin itself is not exercised at
runtime. Treat "the listener now sits at the pinned live eye/pan" as **unproven**, not
as a pass.

## Command results (exact)

- `make -C src/engine` → up to date, exit 0 (initial state).
- `make -C src/engine -B` → clean rebuild, exit 0.
- `make -C src/engine engine_frame.o audio/engine_audio.o -B` → no warnings, no errors.
- `make -C src/engine` → relink, exit 0.
- `make -C src/engine boundary` → `engine-object undefined symbols:` (none),
  `PAL boundary OK`, exit 0.
- `VPK="$PWD/TC/TNP.VPK" make -C src/engine/audio/tests test` → exit 0;
  fake **81 checks / 0 failures**, VPK **18 / 0**, engine audio real **108 / 0**
  (**207 checks, 0 failures**).
- `tnp_engine --vpk TNP --vpk MAPS --map 'MAPS\COMPANY.VBM' --frames 3 --trace-player`
  → exit 0; `AUD: mixer up (11025 Hz, 31 voices), entity sound provider wired`;
  `PLAYER: player_spawn rc=0 health=599 routine=35798 r=25 h=64 freeDirs=2`;
  `PLAYER: spawned at STARTSPOT07 slot 258 at 960,-712,32`;
  frames 1–3 `player (960,-712,32) v 0,0,0 yaw 180`. Log:
  `/tmp/kilo/company3_trace.log`.

## Findings

| id | sev | file:line | claim | evidence | fix |
|----|-----|-----------|-------|----------|-----|
| ALV-1 | MEDIUM | `engine_frame.c:113-141`; `engine_subsystems.c:766-768,835-897`; `scene.h:100-103,144-145` | The live listener reproduces the pinned camera eye `(960,-824,432.457)` and pan `-pi`. | The run spawns at **STARTSPOT07** `(960,-712,32)`, yaw `180`, because STARTSPOT06 has 0 free directions for the player hull and the port picks the spot with the most free directions. `publish_audio_listener` then gives eye `(960,-712,416.457)` (`32 + 384.457`) and pan `180deg - 90deg = +90deg`. Pinned eye is 112 in `+y` and 16 in `-z` away (**113.1 units**); pinned pan `-180deg` vs live `+90deg` is a **270deg mod 360 (=90deg) difference**. The formula `a[0] - pi/2` is correct for the pin, but the pin is never visited. | Either run the acceptance on a spawn that lands on the pinned pose, or state that the listener tracks the port's actual (relocated) spawn and is not the pinned camera. Do not claim the pinned eye/pan from this run. |
| ALV-2 | LOW | `audio/engine_audio.h:42-45`; `engine_frame.c:242` | "The listener is fixed at the pinned COMPANY spawn pose … `EngineAudio_SetListener` has no production caller; spatialisation is spawn-only." | Stale. `phase_input` calls `publish_audio_listener()` every normal gameplay frame (`engine_frame.c:238-242`), and that function calls `EngineAudio_SetListener` (`139-140`). The disclosure names a condition this change removed. | Rewrite the disclosure to the live lifecycle, and note the console/menu early-returns and the no-live-player hold (ALV-4/ALV-5). |
| ALV-3 | LOW | `engine_frame.c:242,519-522`; `world/world_motion.c:199`; `audio/engine_audio.c:243-268` | "The 10 Hz refresh uses the current listener pose." | Publish runs at the end of `phase_input`, **before** `phase_server_update`/`World_Tick`; `world_motion_apply` commits the new origin in the tick (`world_motion.c:199`). The 10 Hz refresh runs from `Engine_UpdateSubsystems` after the tick (`engine_frame.c:521-522`), so on a moving frame it pairs a **post-tick emitter origin** with a **pre-tick listener origin**. Yaw is current; origin is one tick old. Unobservable in this run (`v=0`, no emitters moving). | Accept and document the one-tick offset, or publish the listener after the tick (and accept the inverse offset for sounds started in the tick), or re-publish before the refresh. Do not call the pre-tick origin "current". |
| ALV-4 | LOW | `engine_frame.c:126-127,371-376`; `audio/engine_audio.c:151-157` | No-live-player is handled. | `publish_audio_listener` returns without touching the listener on `slot < 0`/`!Entity_IsLive`; `phase_render` falls back to `SCENE_SPAWN_*` (pinned SP06). If the player is destroyed, audio keeps the last live pose while the camera snaps to SP06. Init's default is the pinned pose (`engine_audio.c:187-189`), so a boot with no world is consistent, but a post-death frame is not. | On the no-live path, re-set the listener to the same static fallback (or a declared hold-last-pose policy) so audio and render agree. |
| ALV-5 | LOW | `engine_frame.c:183-205,242,267`; `engine_subsystems.c:713-715` | Menu/console modes are safe. | Console open returns from `phase_input` before `publish_audio_listener`, but `phase_server_update` gates only on `Menu_IsOpen` (`engine_frame.c:267`), so the world still ticks. `engine_player_pre_motion` declines to steer while the console is open (`713-715`), but gravity and scripts can still move the player, changing the render camera (read fresh each `phase_render`) while the listener stays frozen. Menu is safe because the tick is gated. Not exercised in the 3-frame run. | Publish the listener on the console path too (or gate the world tick), so the audio pose follows the same pose the camera renders. |
| ALV-6 | INFO | `engine_frame.c:113-115` | The live player yaw is `-pi/2`. | `SPAWN_CAMERA_LIVE.md` reads the player actor yaw as `-1.5646363 rad = -89.64deg`, not exactly `-90deg`; `pan = yaw - pi/2` is therefore a **0.36deg approximation** at the measured pin. The port uses the roll key `-90` exactly, so the residual is in the comment/derivation, not the code arithmetic. | Quote the measured yaw, or state that `-pi/2` is the nominal roll-key value. |

## Verified

- **Production caller exists**: `publish_audio_listener` is called at the end of the
  normal gameplay input path, after `Input_Frame` (`engine_frame.c:238-242`). This is
  the wiring F6 asked for.
- **Eye = follow-camera origin**: `rig` uses the live player origin, `boom = 0`,
  `height = 384.457` (`engine_frame.c:132-138`; `scene.h:144-145`), and
  `Scene_FollowCamera` sets `origin[0..1] = player x/y`, `origin[2] = player z + height`
  (`scene.c:151-156`). At the pinned spawn (z 48) this equals `432.457`; at the actual
  spawn (z 32) it equals `416.457`.
- **Pan derivation**: `panYaw = a[0] - pi/2` (`engine_frame.c:139-140`), radians,
  stored verbatim (`engine_audio.c:151-157`), consumed by
  `Audio_PanFromOffset(dx, dy, g_listener_yaw)` (`engine_audio.c:214-236`,
  `audio.c:350-362`). At the pin's nominal `yaw = -pi/2` this gives `-pi`, matching the
  authority; the sign and units are correct.
- **Init default is the pin**: `SCENE_SPAWN_X/Y/Z + SCENE_FOLLOW_HEIGHT_DEFAULT`
  = `(960,-824,432.457)` and `ENGINE_AUDIO_SPAWN_PAN_YAW = -pi`
  (`engine_audio.c:187-189`; `engine_audio.h:109-111`). This is the only place the
  pinned values are realized at runtime.
- **Provider spawn path reads the stored listener**: `SND_Play`-time attenuation/pan
  use `g_listener_*` against the live emitter origin (`engine_audio.c:419-431`).
- **10 Hz refresh**: gate is `now - g_last_refresh < 0.1` (`engine_audio.c:243-249`);
  `RefreshPositions` recomputes from the stored listener and the live emitter origin
  and skips dead emitters (`214-236`). The audio row update is `EngineAudio_Update`
  (`engine_subsystems.c:1278`), called from `Engine_UpdateSubsystems`
  (`engine_frame.c:522`).
- **Safety**: NULL pool and non-live player are guarded before any entity access
  (`engine_frame.c:126-127`); `Entity_ConstAt` bounds the slot.
- **Build/link/boundary/tests/run** all pass as listed above.

## Not verified

- **Pinned eye/pan at runtime**: impossible in this build's COMPANY spawn (ALV-1).
  The acceptance numbers were not observed in any frame.
- **Dynamic tracking while moving**: the run holds `v=0,0,0` at STARTSPOT07 for all
  three frames (wedge/relocation), so listener-per-frame updating under motion is not
  exercised live.
- **Pan/attenuation values in logs**: the engine run prints no listener or pan trace;
  the runtime values are source-derived, not measured.
- **Player death / removal**: no death path runs; ALV-4 is source-only.
- **Menu/console transitions**: not driven in this run; ALV-5 is source-only.
- **Audible output**: the mixer initialises, but no sound is started in the run and the
  device output was not checked.

## Overstated

- `engine_audio.h:42-45` (ALV-2) is the clearest overstatement: the change removed the
  "no production caller / spawn-only" condition but left the sentence in place.
- `engine_frame.c:113-116` says the listener "tracks a moving player with that
  documented offset" and that the player yaw is `-pi/2`. Only one pose is pinned
  (`yaw -1.5646363`, pan `-pi`), the port's live spawn is elsewhere entirely, and the
  measured yaw is not exactly `-pi/2` (ALV-6). The offset is a calibrated nominal, not
  a demonstrated invariant over movement.
- `engine_frame.c:242` before `World_Tick` plus the 10 Hz refresh after `World_Tick`
  means "the refresh uses the current listener pose" is true for yaw but not for
  origin (ALV-3).

## Listener fixes re-verification

- Verifier: `litellm/deepseek-v4.1-flash` (`variant: high`)
- Date: 2026-12-05
- Scope: narrow re-read of `src/engine/engine_frame.c` (`publish_audio_listener` and
  its call sites) and the listener disclosure in `src/engine/audio/engine_audio.h`;
  plus the build/boundary/audio-test/3-frame run. No other source was read for this
  pass and no other file was edited.

### Command results (exact)

- `make -C src/engine` → up to date, exit 0.
- `make -C src/engine engine_frame.o -B` → no warnings, no errors; relink exit 0.
- `make -C src/engine boundary` → `engine-object undefined symbols:` (none),
  `PAL boundary OK`, exit 0.
- `VPK="$PWD/TC/TNP.VPK" make -C src/engine/audio/tests test` → exit 0;
  fake **81 / 0**, VPK **18 / 0**, engine audio real **108 / 0**
  (**207 checks, 0 failures**).
- `./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map
  'MAPS\COMPANY.VBM' --frames 3 --trace-player` → exit 0; same spawn as before:
  `STARTSPOT07 slot 258 at 960,-712,32`, frames 1–3 `v 0,0,0 yaw 180`;
  `AUD: mixer up`. Log: `/tmp/kilo/company3_trace_fixed.log`.
  Reproducibility note: `--vpk TNP` fails from the repo root (`RES: cannot open
  pack: TNP`); the packs must be given as `TC/TNP.VPK` / `TC/MAPS.VPK` (or run from
  `TC/`). The earlier paragraph's abbreviated command was not reproducible verbatim.

### Status

| id | status | basis |
|----|--------|-------|
| ALV-1 | **FIXED** | `engine_audio.h:42-48` now states the truth: the listener tracks the follow camera (`eye = player origin + pinned height`, `panYaw = playerYaw - pi/2`), the pinned S06 pose is the init default and formula calibration, the actual spawn may be relocated (S06 wedged), and the listener follows the relocated pose. The code does exactly that (`engine_frame.c:133-147`). The run still spawns at STARTSPOT07 and the listener is therefore `(960,-712,416.457)` / pan `+90deg`, which is now the *disclosed* behaviour rather than a claim of the pinned pose. Accurate. |
| ALV-2 | **FIXED** | The "no production caller / spawn-only" sentence is gone from `engine_audio.h:42-48`; the replacement describes the live per-frame publish and the no-live reset. The actual lifecycle is `phase_input` (normal: `engine_frame.c:250`; console: `193`) plus the unconditional post-tick publish at `534`, calling `EngineAudio_SetListener` (`139-147`). Accurate. |
| ALV-3 | **FIXED** | `publish_audio_listener` now runs again at `engine_frame.c:531-534`, after `phase_server_update` (`529`) and before `Engine_UpdateSubsystems` (`536`, which calls `EngineAudio_Update`). The 10 Hz refresh therefore reads the **post-tick** player/listener origin and post-tick emitter origins; the pre-tick publish still covers sounds started inside `World_Tick`. Residual one-tick relationship is described below. |
| ALV-4 | **FIXED** | The no-live branch (`engine_frame.c:126-132`) now calls `EngineAudio_SetListener(SCENE_SPAWN_X, SCENE_SPAWN_Y, SCENE_SPAWN_Z + SCENE_FOLLOW_HEIGHT_DEFAULT, -pi)`, which matches `phase_render`'s fallback (`380-384`) and the fallback pan (`yaw -90deg - 90deg = -pi`). A destroyed/absent player no longer leaves the death pose in audio while the camera snaps to S06. |
| ALV-5 | **FIXED** | The console branch publishes the listener at `engine_frame.c:193` before returning (`190-193`), and the world still ticks under the console (`phase_server_update` gates only on `Menu_IsOpen`, `275`); the post-tick publish at `534` then picks up any origin change. Falling/script-steered movement under the console is now covered. |
| ALV-6 | **FIXED** | `engine_frame.c:140-141` now quotes the measured live yaw `-1.5646363 rad (-89.64 deg)` and labels `-pi/2` the nominal roll-key value. Residual doc nit (R2 below), not a functional defect. |

### New-defect checks

- **Double publish semantics**: `publish_audio_listener` has no state beyond calling
  `EngineAudio_SetListener` (a four-float store). Calling it twice per frame is
  idempotent when the pose is unchanged and intentionally superseding when the tick
  moved the player. No ownership, logging, allocation, or event side effect is
  duplicated. The only cost is a second `Scene_FollowCamera` computation, which is
  negligible. **No defect.**
- **Stale listener on player loss**: the no-live branch resets to the same pose
  `phase_render` uses (`126-132` vs `380-384`), and the pan `-pi` is the fallback
  yaw's calibrated pan. **No defect** (source-verified only; no death path runs).
- **Console path**: publishes pre-tick (`193`) and again post-tick (`534`); the
  console does not gate `World_Tick`, so this covers the previously frozen case.
  **No defect.**
- **Menu gate**: `phase_input` returns at `243` without a pre-tick publish, but
  `phase_server_update` returns at `275` (no tick), and the unconditional post-tick
  publish at `534` re-stores the frozen live pose (or the pinned fallback if no
  player). `phase_render` draws only the menu while it is open (`347-354`). The
  listener cannot go stale relative to a rendered world pose. **No defect.**
- **Post-tick publish placement**: `534` is after `phase_server_update` (`529`) and
  immediately before `Engine_UpdateSubsystems` (`536`), matching the stated fix.

### Residual relationships / not verified

- **R1 (INFO)**: the no-live reset duplicates the calibration pan as a literal
  `-3.14159265358979f` (`engine_frame.c:130`) instead of sharing
  `ENGINE_AUDIO_SPAWN_PAN_YAW` (private to `engine_audio.c`) or deriving
  `SCENE_SPAWN_YAW_DEG - 90`. The values are equal today; this is a two-source-of-
  truth maintenance risk only.
- **R2 (INFO)**: the function header still opens with "the player yaw is -pi/2"
  (`engine_frame.c:113-114`) before the precise measured/nominal note at `140-141`.
  The measured value is now present as the fix required, but the earlier sentence
  remains an unqualified nominal.
- **Residual one-tick (ALV-3)**: a voice started inside `World_Tick` is spatialised
  against the pre-tick listener and the pre-motion emitter origin (internally
  consistent), and keeps that pose until the next 10 Hz refresh (≤100 ms), which then
  re-pairs it with the post-tick listener and post-tick emitter origin. This is the
  intended pre-tick/post-tick split; it is a refresh-quantisation snap, not a
  listener/emitter time mismatch at refresh time. It is unobservable in this run
  (`v=0`, no sounds started).
- **Subsystem-order assumption**: the post-tick publish is immediately before
  `Engine_UpdateSubsystems`, so it is post-tick; whether any audio-row-before update
  inside that chain moves the player was not re-read in this narrow pass.
- **Runtime coverage**: the 3-frame run still holds `v=0,0,0` at STARTSPOT07, starts
  no sounds, and has no death/console/menu transition. The new publish placements and
  the no-live reset are source-verified, not exercised live. The existing audio tests
  do not call `publish_audio_listener` or `EngineAudio_Update`.

### Verdict

**PASS** — all six findings are addressed in the source and the disclosures are now
accurate for the observed relocated spawn. No new functional defect was found in the
double publish, no-live reset, console path, or menu gate. Residual items are INFO
(R1, R2) plus the documented one-tick refresh quantisation, and the live-motion,
death, and console paths remain untested at runtime.


## Coordinator correction (2026-12-05, after spawn verification)

ALV-1's premise ("STARTSPOT06 is wedged for the 25/64 hull") was a coplanar
top-edge artifact in the sweep, not real geometry. `phys_swept_entry` now treats
a touching/parallel contact at `g0 == 0` as non-entering, and the spawn keeps the
valid single-player startspot STARTSPOT06 (`fromlevel=start`, not
`netgame=nosingle`); the relocation rule is gone. Live W at S06 now moves the
player (960,-824,48) -> (960,-898,48), so the listener is exercised at the pinned
eye (960,-824,432.457) and pan -pi. The ALV-1 finding is superseded; see
`spawn-placement.md` and the physics tangency fix.
