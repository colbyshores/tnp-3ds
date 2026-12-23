# Verification: moving lights, glowing lightmaps, particles, sprite clipping, sound priority, liquid clock

Reviewer model: litellm/deepseek-v4.1-flash (variant high)
Status: complete (first draft written early; findings below are the verified set)

## Scope
Adversarial review of `src/engine/render/munge`, `src/engine/scene/scene.c`,
`src/engine/render/particle.c/.h` and callers (`engine_frame.c`, `engine_demo.c`,
`engine_subsystems.c`, `world_effects.c`), `src/engine/render/sprite/sprite.c`,
`src/engine/audio`, and `Scene_SetLiquidTime`, checked against
`evidence/tnp_decompiled.c` (0x486b90, 0x4a0d50, 0x491000/0x491851, 0x48bd30,
0x48bb00, 0x48d230, 0x476600, 0x476190, 0x4766e0, and the dimmer/liquid update
inside FUN_00486670 around 0x486a67).

Verdict: **not ready to sign off.** The baked-surface cache can silently drop
changing light, the glow dimmers use the wrong clock, flic/menu sounds bypass
the mixer policy and corrupt its voice bookkeeping, the 10 Hz audio refresh runs
on real time rather than game time, and particle rendering mutates the particle
simulation RNG. No out-of-bounds write was found in the new code (see below).

## Findings

### 1. DIM_GLOW dimmers freeze whenever the game is paused/menu-frozen (wrong clock)
`scene_dimmers_run` advances from `scene_anim_elapsed` (`scene.c:778-811`), which
`phase_server_update` only publishes after the `Menu_IsOpen() ||
EngineLevel_IsFrozen()` early return (`engine_frame.c:702-739`). While the menu or
a level freeze is active `scene_anim_elapsed` stops changing, so `dt == 0` and every
DIM_GLOW surface stays at its last intensity. Retail updates the dimmers inside
`FUN_00486670` from `DAT_006bc684` (the render frame time) on every rendered frame,
next to the liquid clock increment (`0x486a67` at decomp 116377-116410, 116436):
the dimmers keep swinging while the game clock is stopped and the world is still
drawn behind the menu.
Concrete failing scenario: open the menu next to a DIM_GLOW face. Retail keeps the
glow swinging; the port freezes it until the menu closes.

### 2. A transient baked surface is drawn with no dimmer or moving light
`scene_face_texels` calls `scene_relight` only when `munged == 2` (cached surface),
`scene.c:2065-2071`; when `scene_try_munge` returns 1 (transient surface: cache
array allocation failed, `scene_munge_cache_put` refused it, or the face is not in
the cache key) the surface is baked from the stored lightmap and drawn unlit.
Because `scene_relight` itself returns immediately when `s_munge_entries == NULL`
(`scene.c:885`), there is no later repair either.
Concrete failing scenario: with the cache-entry allocation refused (memory
pressure), every face draws its raw stored lightmap; a moving-light actor or
DIM_GLOW dimmer produces no change on any face, for as long as allocation fails.

### 3. Lit-surface table (`g_lit`, 512 slots) silently stops lighting new faces
Every lit (face, mip) gets one `g_lit` slot (`scene.c:325-326, 898-907`). Once 512
slots are occupied, `scene_relight` returns before `scene_face_light(face, now)`
(`scene.c:902-906`), leaving the newly baked cached surface permanently unlit.
Slots are only returned when a face's light sum becomes zero or its cache entry is
evicted. A large level viewed across several mips while a few 16-radius lights
sweep many faces, or more than 128 DIM_GLOW faces seen at all four mips, can reach
512. Concrete failing scenario: after the table fills, faces entering view under a
moving light are cached unlit and stay unlit while the light remains over them.

### 4. Flic/menu sounds bypass `snd_active` mute and the voice allocator
`engine_flic.c:sound_play` (`engine_flic.c:323-331`) calls `Audio_Play` directly.
It never checks `EngineAudio_SetActive` (the `snd_active` cvar gate), and it allocates
a voice without `make_room`/priority. Retail routes these through `SND_Play`
(`0x4766e0`), whose first check is `if (snd_active == 0) return;` (decomp 104342),
and then through `SND_AllocChannel`.
Concrete failing scenarios: (a) set `snd_active 0`, trigger a queued menu/intro sound:
retail is silent, the port still plays it; (b) with 31 engine voices busy, a queued
menu sound gets `AUDIO_ERR_NOVOICE` and is dropped, whereas retail allocates a voice
(preempting a priority-10 sound or using the channel-31 fallback).

### 5. Untracked menu/flic voices have priority 0 and break priority preemption
Voices started through `Audio_Play` outside `sound_event` never populate
`g_voice_priority`/`g_voice_entity`; their entries keep priority 0 (`engine_audio.c:59-65`).
`make_room` (`engine_audio.c:305-318`) looks for the first channel with priority 10,
otherwise channel 31, then compares `g_voice_priority[v] <= priority`. An untracked
voice is never priority 10, so it is skipped by the victim scan; if it is the channel
31 fallback its priority 0 is treated as more important than every real sound and
`make_room` always refuses to evict it.
Concrete failing scenario: all 31 voices are active, channel 31 holds a queued menu
sound, and the other 30 are priority 1-9 engine sounds with no priority 10. A new
priority-1 sound (e.g. the player's own weapon) is dropped by the port; in retail
the same channel holds its real SoundRecord priority (say 2-9) and would be preempted.
If the menu sound's real priority is 10 and it sits on a lower channel, retail would
pick it as victim while the port never considers it.

### 6. Stale engine voice maps after an external stop/reuse can stop or steer the wrong sound
`EngineAudio_Update` reconciles `g_voice_*` only once per 10 Hz and only after
`Audio_Update` (`engine_audio.c:248-273`). `EngineDemo_Stop` (`engine_demo.c:127-132,
490`), `Audio_StopSound`, and flic/menu `Audio_Play` call the mixer directly. A voice
freed this way keeps its old `g_voice_entity`/`g_voice_sound`/`g_voice_priority`
until the next refresh.
Concrete failing scenarios: (a) an engine sound finishes or `sounds_stop` frees its
voice, and within 0.1 s a queued menu sound reuses that voice; before the next
`EngineAudio_Update`, `sound_event` `stopSound(entity, -1)` calls `stop_exact` /
`stop_all_for`, sees the stale mapping, and stops the menu sound. (b) If the reused
voice plays the same sound handle, `Audio_VoiceSound(v) == g_voice_handle[v]` still
holds at the next refresh, so the stale mapping survives and `RefreshPositions`
rewrites the menu sound's volume/pan from the old entity's position.

### 7. Positional audio refresh runs on real time, not the game clock
Retail's `SND_Update` (`0x476390`) is rate-limited by game time `DAT_006bc64c`
(audio-subsystem.md §2/§6: gate `_DAT_0068e60c <= DAT_006bc64c`, then set
`DAT_006bc64c + 0.1`). `EngineAudio_Update` uses `PAL_Time_Seconds()` real time
(`engine_audio.c:252-261`).
Concrete failing scenario: freeze the game with the menu open while sounds play.
The port keeps reaping finished voices and rewriting volume/pan every 0.1 s; retail's
game clock is stopped, so its rate limiter never fires and channels stay allocated
until play resumes. The voice pool therefore has different occupancy/reuse behaviour
after a pause (and in demo playback where game time is the recording clock).

### 8. Particle drawing advances the particle simulation RNG, so visibility changes motion
`Ren_ParticleDrawAll` calls `color()` once per scanned span (`particle.c:1144`), and
`color()` calls `unit()`/`byte()` -> `Ren_ParticleRand` for styles 0x0d, 0x0f, 0x11,
0x1b, 0x1e, 0x21, 0x27, 0x29, 0x2a, 0x2c. `Ren_ParticleThink` uses the same
`pool->seed` for movement and emitters (`particle.c:248, 300`, `Ren_ParticleRand`).
`draw()` returns before the scanline loop when a particle is behind the eye, off
screen, or rejected by `zNeed`, so the number of RNG draws depends on the camera and
occlusion.
Concrete failing scenario: two runs with the same recorded inputs and seed, one
slightly turning the camera for one frame so a 0x2c/0x22 particle is off screen: the
next frame's `Ren_ParticleThink` consumes different random values for those particles,
so their positions and any spawned effects diverge. The header's claim that "a picture
cannot change a fight" does not hold even within the particle system's own state.

### 9. Liquid clock jumps backwards after a demo returns to live rendering
`phase_render` owns a function-static `float liquid` that only advances while
`phase_render` runs (`engine_frame.c:935-937`). Demo playback returns before
`phase_render` and instead calls `Scene_SetLiquidTime(D.clock)` with the demo clock
(`engine_demo.c:265`), while `D.clock` starts at 0 on every `client_reset`.
When the demo stops and a live frame renders again, `phase_render` overwrites the
liquid clock with its old static value (plus one frame), which is earlier than the
demo clock just shown.
Concrete failing scenario: play a game for a minute, return to the menu, let a
queued/attract demo play for any time, then start a level: LIQUID.TXT faces jump
back to the pre-demo phase instead of continuing from the last displayed phase.
Retail's single `DAT_006b82a4` in `FUN_00486670` is monotonic for the process.

## Checked and NOT found to fail (for the falsification list)
- **Lights: actor filter, radius, level, colour, 16-light cap.** Matches 0x486b90:
  in-use + flag 0x20000, software skips 0x100000 (coloured), radius from the
  quantised byte*16 (`& 0xff0`), stops at 16 qualifying actors in slot order.
  Light-through-wall behaviour also matches retail (AABB + plane distance only; no
  occlusion test). Faces of brushes/polyobjs are skipped as retail leaves them dark.
- **Glow rates.** 2.0, 1.25, 0.75, 0.4, 0.2 match the constants at 0x484480; triangle
  swing 0..1 with edge clamp and sign flip matches the update in FUN_00486670.
- **Particle pool geometry, emit reuse on full pool, lifetime/aging, thinker scan.**
  2048x0x2c records, free-list reuse of the active head without changing the count
  (matching 0x48bb00), life decrement/free at <=0, 64 thinker slots, fixed lifetimes
  and the unmodified default branch all match; `dt` 0.001/0.1 do not divide by zero
  or loop forever. Out-of-range effect ids are narrowed to a byte and unknown ids
  fall through safely (`REN_PARTICLE_CASE_UNPINNED`); script route masks type/sub.
- **Particle lifecycle.** `Engine_SwapMap` (level change and save load through
  `swap_map`/`enter_level`) and `EngineDemo_Stop` call `Ren_ParticleInit`; demo level
  changes go through `EngineLevel_LoadForDemo` -> `Engine_SwapMap`. Natural demo end
  requests quit.
- **Particle draw order and Z.** Particles are drawn between solid actors and deferred
  blended actors/shadows, test `z < zbuf`, write Z on every written pixel, use one
  colour per span and the retail size/blend classes.
- **Sprite near/screen clipper.** With 0..4 corners behind the near plane, clipping a
  quad yields at most 5 vertices; four rectangle half-planes can add at most one each,
  so at most 9 < `SPR_MAX_CLIP` (16). The `m >= SPR_MAX_CLIP` early returns are
  unreachable for this input. Screen-space scan clamps to the clip rect; texel
  lookups clamp before integer conversion.
- **Sound priority ties / loops / -1 stop.** `make_room` uses `<=` (tie refuses
  preemption), searches first priority-10 then channel 31, matching 0x476600.
  Loop reach bypasses the 8000 check unless priority is 10, matching 0x476190.
  Negative sound indices are normalised before indexing; `-1` on the SND_Play path
  stops sound #1 (matching the corrected 0x4766e0 `param_2 == -1` quirk), while the
  explicit stop primitive stops all. `Audio_Stop`/`Audio_Unload`/`Audio_Update` are
  idempotent on an already-freed voice; no double-free found in `audio.c`.
- **Memory/OOB in new code.** Checked `Munge_BakeCells` stack arrays (index <=
  su-1 <= 255 in 257-entry arrays), `Munge_AddLight` sample bounds, `buildSurface`
  (max area *8, `moved` at +max area, `need <= max`), cache entry indexing, the
  `spr_draw_*` scanline row/Z pointers, and audio static tables. No concrete
  out-of-bounds write found.

## What I did NOT verify
- I did not compile or run the tree/tests, nor compare against a retail capture or
  recorded demo; all conclusions are from source and `evidence/tnp_decompiled.c`.
- I did not verify the D3D coloured-light path (0x100000) or the D3D particle drawer
  (0x48ca50); neither is ported.
- I did not verify every one of the ~49 particle effect cases against 0x4878f0
  one-by-one, nor the exact float-to-int scaling used to derive retail's random byte
  (`FUN_0043e510` sites in the decomp are ambiguous); `byte()` may still differ in
  rounding/scale from retail even though its range matches.
- The dimmer update symbol at 0x486430 was not present in the decompiled file; I
  checked the inlined update inside FUN_00486670 and the rate constants at 0x484480
  only. DIM_FLASH/DIM_FLICKER/DIM_FLASHRANDOM are not ported (reportedly absent from
  shipped maps).
- I did not verify the exact `FUN_004af5c0` reach formula (only the port's
  `pow(distance, snd_pow) > 8000` placement relative to 0x476190), nor the PAL audio
  backend's instance/free semantics.
- I did not audit `Munge_LightmapDecode`/map-loader validation or the zone allocator
  for malformed-map OOB; only the new render/audio code paths.

## Resolution

By the drafter of the code (Claude Opus 5.6), 2026-12-23. Not yet verified by a second model.

| Finding | Verdict | Evidence | Change | Test |
|---|---|---|---|---|
| 1, glow stands still | Real, small: the port draws the world while the game stands only behind the choice of an exit | 0x486670 moves dimmers and liquids together | Both follow one clock now, `Scene_RunPictures`, called with every picture | `scene_light_realtest`: the game's clock stands, the glow goes on |
| 2, transient surface without changing light | Real, only when the memory for the cache itself has run out | `scene_munge_cache_put` refuses nothing else that ships | None; said in the comment | |
| 3, table of 512 lit surfaces | Not reached | Highest use on the recorded route, 31260 frames in 15 levels: 126. The glowing faces alone cannot fill it: 103 in GENERATE at 4 mips are 412 | A line in the log if it ever happens | |
| 4, menu and movie sounds | (a) real: `snd_active 0` did not silence them. (b) Real, but retail does it differently from what the finding says: with emitter -1 `SND_Play` takes channel 0 and never asks the allocator | 0x4766e0: `param_1 < 0` leaves the channel at 0 | `EngineAudio_PlayPlain`, `Audio_PlayPlain`: channel 0, behind the `snd_active` gate | `audio_fake_test`: plays with 31 voices busy and takes none |
| 5, their priority 0 | Real; gone with 4 | They have no voice in 1..31 any more | as 4 | as 4 |
| 6, stale voice entries | Real; gone with 4 | `Audio_Play` has no caller left but `sound_event`, which writes the entry of the voice it gets; every other reader checks that the voice is active | as 4 | |
| 7, refresh on real time | No change | `SND_Update` does not run at all while retail is paused, and pausing stops the positioned sounds (0x476090). While the game runs both clocks agree. Freeing a finished voice during a pause is not audible | None | |
| 8, drawing takes random numbers | Same as retail, which draws every random number in the program from one generator, the colours included (0x48cfc0 calls 0x4aed40) | | The comment says so now. The simulation's numbers are separate | |
| 9, liquids jump back after a recording | Real | Two clocks wrote the same time | One clock that only goes forward, see 1 | |

Found while checking: effects 0x2c and 0x2e. `0x43e790` negates a vector, it does not normalise it;
0x2e is a ball that falls in on itself. Fixed, `render_fx_selftest`.
