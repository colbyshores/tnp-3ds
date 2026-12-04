# Audio Mixer & Sound Prims — Adversarial Verification

- **Verifier:** `litellm/deepseek-v4.1-flash` (variant: high)
- **Date:** 2026-12-04
- **Scope:** `src/engine/audio/audio.c`, `audio.h`, `tests/audio_fake_test.c` + `tests/Makefile`, `src/engine/pcode/prims.c` sound section (1422–1505), `prims.h:500-555`, `src/pal/desktop/pal_audio.c`, `pal.h` Audio decls, decomp 74559–74730, `audio-subsystem.md` §6.
- **Verdict:** PASS WITH FINDINGS

Findings are ordered by severity. No BLOCKER found in `audio.c` itself; the one
substantive memory-safety issue is in the PAL seam (`pal_audio.c`).

## Findings

| id | severity | file:line | claim | evidence | fix |
|----|----------|-----------|-------|----------|-----|
| F1 | MAJOR | pal_audio.c:64-102, 142-143, 160-170, 174-184 | Slot PCM and per-instance state may be mutated from the caller while the SDL mixer callback reads them. | `audio_mixer` runs on the SDL audio thread and reads `sl->pcm[v->pos]` (79) / `inst[].active,centibels,pan`; `PAL_Audio_LoadSound`/`FreeSound`/`Shutdown` call `free(slot.pcm)` and `memset(inst)` with no `SDL_LockAudioDevice`. A free during playback is a use-after-free; the field writes are data races (C11 UB). | Wrap all mixer-visible mutation (`LoadSound`, `FreeSound`, `Shutdown`, `SetVolume`, `SetPan`, master) in `SDL_LockAudioDevice`/`Unlock`, and stop/deactivate instances before freeing PCM. |
| F2 | MINOR | audio.c:244-258 | `Audio_Unload` frees the sound while voices may still be active. | It marks engine voices `active=0` but never calls `PAL_Audio_Stop`; it relies on `PAL_Audio_FreeSound`, which frees PCM but leaves `inst[].active` set (pal_audio.c:174-184). Correct only because `pcm` is later NULL (callback skips) and reload memsets `inst`. | Call `PAL_Audio_Stop(vc->sound, vc->instance)` for each matching voice before `PAL_Audio_FreeSound`. |
| F3 | MINOR | pal_audio.c:119-128 + audio.c:424-438 | Header calls the layer "headless-safe". | No-device path (`SDL_OpenAudioDevice` fails) and non-SDL2 builds never run the mixer callback, so `PAL_Audio_IsPlaying` keeps returning the sticky `active` flag; `Audio_Update` never reaps and the 31-voice pool exhausts permanently after 31 plays. | In no-device mode, mark instances non-playing after start (or reap by elapsed time), or have `Audio_Update` bound voice lifetime. |
| F4 | MINOR | audio.h:13-21 vs audio.c:313-330, 388-394 | Header says §6 spatialisation is reproduced. | §6 requires a **Manhattan** (`|dx|+|dy|+|dz|`) distance metric; `Audio_AttenuationCentibels` applies `pow(distance,…)` to a caller-supplied scalar and `Audio_PlayAt` passes its `distance` argument straight through. The metric is never computed in this lane. | Either compute Manhattan distance in `Audio_PlayAt` from dx/dy(/dz) or state that the caller must supply Manhattan distance. |
| F5 | MINOR | audio.h:226-229 | "This is the only path that reclaims non-looping voices." | `Audio_Stop` (403-406), `Audio_StopSound` (416-419) and `Audio_Unload` (250-255) also free voices. Only true for *automatic* completion reaping. | Say "only automatic completion path". |
| F6 | INFO | prims.c:1476, 1487-1490 vs decomp 74690-74705 | stopSound is described only as "the second router (net msg 0x29)". | Decomp: play/force call `FUN_00478fd0(entityOrigin, soundIndex, entityIndex)`; stopSound calls `FUN_004791d0(soundIndex, entityIndex)` — **reversed** order. The uniform seam `(entityIndex, soundIndex, mode)` forces the provider to swap for stop. | Document the stop router's `(sound, entity)` order in `prims.h`. |
| F7 | INFO | prims.c:1465-1470 | Negative-entity skip. | Retail calls `EntityFromIndex(negative)`; this prim drops the call when `entityIndex < 0` (documented PD-P21 / audit F6 deviation). | None required; documented deviation. |
| F8 | INFO | audio.c:163-199 | Registration is by name. | `audio_register` never rejects duplicate names; two `Audio_RegisterPcm` calls with the same name allocate two slots and `Audio_FindSound` returns the first. | Add a duplicate-name guard or document last-wins/first-wins. |
| F9 | INFO | audio.c:125-126 | "avoiding size_t overflow on a huge declared size." | `(uint32_t)(len - body)` truncates for `len-body > 4 GiB`, clamping `dataLen` below the true payload. This **under-reads**, it does not create an OOB read. | Compare in `size_t`/`uint64_t` instead of casting to `uint32_t`. |

## Verified

- `audio.c` voice/PAL-slot mapping: engine voices 1..`maxVoices` (channel 0 reserved), PAL instance index stored per voice; no aliasing or out-of-range indexing (`voices[32]`, `maxVoices<=31`, loops `1..maxVoices`).
- No use-after-free in `audio.c`: `PAL_Audio_LoadSound` copies (`malloc`+`memcpy`, pal_audio.c:160-163) before `Resource_Free(buf)` at audio.c:240; the parser's `dataOffset` is an offset, never dereferenced after free.
- WAV parser OOB claim **disproved**: `len>=12` gate; `RIFF`/`WAVE`; `pos+8<=len`; `body=pos+8<=len`; declared size clamped to `len-body`; `fmt ` fields only read when `csz>=16` (so `body+16<=len`); odd chunks padded; `data`-before-`fmt` accepted via independent flags; missing `fmt`/`data` and zero-length `data` rejected. No reachable OOB read.
- Prims: arity 2 enforced (`argc != 2 -> PCODE_PRIM_ERR_ARG`) and registry declares 2; arg order entity=arg0, sound=arg1 matches decomp; `tag==2 -> float-to-int` rule matches decomp (via `arg_as_index`, see not-verified); forceSound sign handled by provider per `prims.h`; negative sound index forwarded; negative entity skipped per PD-P21; NULL provider is a void no-op; **no prim calls the mixer directly** (only `g_sound_fn`).
- Test integrity: Makefile link line `audio_fake_test.c $(AUDIO)/audio.c -lm` really compiles `audio.c` against the fake PAL stubs; `CHECK` increments `failures` and `main` returns `failures ? 1 : 0`, so assertions can fail.
- `make -C src/engine/audio/tests test VPK=…`: **audio_fake_test 81 checks / 0 failures; audio_vpk_test 18 checks / 0 failures**.
- `make -C src/engine boundary`: **PASS** ("engine-object undefined symbols:" then "PAL boundary OK").

## Not Verified

- `arg_as_index` body (outside the allowed 120-line sound window): cannot confirm int/float tag acceptance or whether negative ints are accepted, so the exact retail `tag==2 else raw-int` equivalence is unconfirmed.
- The host sound provider (not read): cannot confirm forceSound negation or the stopSound `(sound, entity)` swap are actually implemented downstream.
- `-Wall -Wextra` clean build (no forced `make clean` rebuild performed).
- `audio_vpk_test` internals (out of scope; only its counts were collected).
- Real SDL-device concurrency (no device in the test env); F1 is reasoned from code, not reproduced.

## Overstated Comments

- `audio.h:226-229` — "only path that reclaims non-looping voices" (see F5).
- `audio.h:39-40` — "every entry point … returns a NOTREADY-style code": query functions return `NOTFOUND`, and `Stop/StopSound/Update/Shutdown/SetMaster` return `void`.
- `audio.h:13-21` / `audio.c:18-22` — attenuation "law reproduced" without stating the Manhattan distance metric the law assumes (see F4).
- `pal_audio.c:11-13` — claims the engine supplies "Manhattan attenuation"; `audio.c` has no Manhattan computation (see F4).

## Post-fix verification

Verified 2026-12-04 against the changed regions only. Build: `src/pal` up to date;
`audio_fake_test` **81 checks / 0 failures**; `audio_vpk_test` **18 checks / 0
failures**; `src/engine boundary` **PASS**.

| id | status | evidence | notes |
|----|--------|----------|-------|
| F1 | FIXED | `pal_audio.c:55-72` lock helpers; `LoadSound` lock 190-198; `FreeSound` 206-215; `Play` 225/235/239; `Stop` 250-253; `SetVolume` 265-267; `SetPan` 279-281; `IsPlaying` 297-299; `SetMaster` 307-309; `Shutdown` pauses+closes before freeing 158-171. | Old PCM is now freed only inside the lock (191-192); Shutdown stops the callback (`SDL_PauseAudioDevice`+`SDL_CloseAudioDevice`) before the free loop. Lock is balanced on every return path; no nested locking (engine calls SetVolume/SetPan only after `PAL_Audio_Play` has unlocked), so no deadlock. Residual read race → F10. |
| F2 | FIXED | `audio.c:256-266` — `PAL_Audio_Stop(aud.voices[v].sound, aud.voices[v].instance)` is called before `PAL_Audio_FreeSound(sound)` (265). | Stale PAL instance handles are stopped before the PCM is released. |
| F3 | STILL OPEN | `pal_audio.c:292-300` (`IsPlaying` returns 0 when `!has_device`); `audio.c:435-445` reaps without `PAL_Audio_Stop`. | The engine voice pool now reaps, but the PAL instance is left `active=1`; a default single-instance clip therefore plays once in headless and then returns `AUDIO_ERR_NOINSTANCE`. Residual tracked as F12. |
| F4 | FIXED | `audio.h:18-22` ("`d` is the caller-supplied Manhattan distance … does not compute the metric"); `audio.h:215-217` (`distance` MUST already be Manhattan; no `dz` in this API). | Accurately scopes what the lane does. |
| F5 | FIXED | `audio.h:225-231` — "only *automatic completion* path … Audio_Stop, Audio_StopSound and Audio_Unload also free voices explicitly." | Matches `audio.c` behaviour. |
| F6 | FIXED | `prims.h:532-538` — documents `FUN_004791d0(soundIndex, entityIndex)` reversed vs the 0x28 router and instructs the provider to swap the seam's `(entityIndex, soundIndex)` order. | Matches decomp 74690-74705 (stopSound calls `FUN_004791d0(sound, entity)`). |
| F7 | N/A | `prims.c:1490-1492` still skips `entityIndex < 0`; documented PD-P21. | Was INFO; no fix required. |
| F8 | FIXED | `audio.c:180-183` — `Audio_FindSound(name)` guard returns the existing slot; `audio.h:180-184` documents first-registration-wins. | Differing PCM silently ignored → F11. |
| F9 | FIXED | `audio.c:125-128` — comparison now `(size_t)csz > len - body`; the `(uint32_t)(len - body)` cast executes only when `len-body < csz <= UINT32_MAX`, so it is lossless. | No >4 GiB under-read remains; still no OOB read. |

### New findings

| id | severity | file:line | claim | evidence | fix |
|----|----------|-----------|-------|----------|-----|
| F10 | MINOR | pal_audio.c:222-224, 248, 261, 275, 290 | Mixer-visible state reads are locked. | `Play` checks `!slots[slot].pcm` / `sl->instances`, and `Stop`/`SetVolume`/`SetPan`/`IsPlaying` range-check `sl->instances`, **before** `pal_audio_lock()`. These race `FreeSound`/`LoadSound` writes under the lock — C11 data-race UB. Stale reads stay in-bounds (`instance` is bounded by the fixed `inst[10]` array), so no OOB. | Move the pre-checks inside the lock, or cache/validate after locking. |
| F11 | INFO | audio.c:180-183 | Duplicate registration = first wins. | A second `Audio_RegisterPcm`/`Audio_LoadSound` with the same name and different PCM/instances returns the existing handle and silently ignores the new data; no diagnostic. | Document explicitly or log on a differing re-registration. |
| F12 | MINOR | pal_audio.c:218-241, 284-300 + audio.c:435-445 | Headless reaping frees the engine voice. | With `!has_device`, `PAL_Audio_Play` sets `inst[i].active=1` (228) but `IsPlaying` always returns 0 (295-296); `Audio_Update` frees the engine voice without `PAL_Audio_Stop`, so the instance stays active and the slot exhausts after `instances` plays. | In no-device mode do not leave the instance active (or have `IsPlaying` clear it), or stop the PAL instance when `Audio_Update` reaps. |

**Post-fix verdict: PASS WITH FINDINGS.** F1, F2, F4-F6, F8, F9 fixed; F3
partially fixed and still leaks PAL instances headless (F12); F10 is a residual
data race on validation reads; F11 is a documented silent-duplicate note. No
blocker, and both test targets plus the boundary check still pass.

## Residual fix verification

Re-checked 2026-12-04 against `pal_audio.c:218-320` and the `audio.c`
duplicate guard only.

| id | status | evidence |
|----|--------|----------|
| F10 | FIXED | `pal_audio.c:218-320`: `sl` is only an address; every mixer-visible read (`sl->pcm`, `sl->instances`, `sl->inst[]`) now happens **after** `pal_audio_lock()`. `Play` checks `!sl->pcm` at 229-231 after lock; `Stop` 252-258, `SetVolume` 269-275, `SetPan` 285-291, `IsPlaying` 300-316 all range-check `sl->instances` inside the lock. Every post-lock early return unlocks first (227, 239, 254, 271, 287, 302, 312). Only `aud.inited`/`slot` bounds remain pre-lock (not mixer-visible; not touched by the callback). |
| F12 | FIXED | `pal_audio.c:306-313`: when `!aud.has_device`, `IsPlaying` sets `sl->inst[instance].active = 0` and `.pos = 0` under the lock before returning 0, so the PAL instance is reusable. `audio.c` `Audio_Update` queries each active voice, clears every instance, and reaps the engine voice; the slot no longer exhausts after `instances` plays. |
| F3 | FIXED | Follows from F12: headless instances are both reported finished and made reusable. |
| F11 | FIXED | `audio.c:183-186`: duplicate name now logs `"Audio: duplicate sound name; first registration wins (requested data ignored)"` via `audio_log` → `PAL_Log`, then returns the existing handle. |

Evidence runs (host has no audio device):
- `./src/engine/audio/tests/audio_fake_test` → **81 checks, 0 failures**
- `make -C src/engine/audio/tests test VPK=…/TNP.VPK` → fake **81/0**, VPK **18/0**
- `make -C src/engine boundary` → **PAL boundary OK**

**Residual verdict: PASS.** F3, F10, F11, F12 are all closed; no open findings.
