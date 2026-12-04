# Audio-integration slice — adversarial verification

- Verifier: litellm/deepseek-v4.1-flash (variant: high)
- Date: 2026-12-04
- Scope: NEW audio-integration slice — `src/engine/audio/engine_audio.{c,h}`, provider hooks in
  `audio.c`, `AUD_*` wiring in `engine_subsystems.c`, Makefile boundary allowlist, audio realtest,
  decomp authority (SND_Play / CL_*Sound / PC_*Sound / SEQ loader / SND_Register).
- Note: `audio/tests/engine_audio_realtest.c` was rewritten on disk during this audit (listener
  origin/(100,0,0) → (60,80)). Findings below are against the **current** file and the executed run.

## Verdict

**PASS WITH FINDINGS** — builds, links, boundary passes, tests and the 3-frame run all pass, but the
forceSound semantics are wrong vs the decomp body (F1) and the test enshrines that wrong result.

## Command results (exact)

- `make -C src/engine` → up to date, exit 0.
- `make -C src/engine boundary` → `engine-object undefined symbols:` (none), `PAL boundary OK`, exit 0.
- `make -C src/engine/audio/tests test VPK=…/TNP.VPK` → fake **81 checks/0 fail**, vpk **18/0**,
  realtest **23/0** = **122 checks, 0 failures**; exit 0.
- `tnp_engine --vpk TNP --vpk MAPS --map 'MAPS\COMPANY.VBM' --frames 3` → exit 0; AUD mixer up,
  258 entities bound, frames 1–3 t_ms=0/16/32.

## Findings

| id | sev | file:line | claim | evidence | fix |
|----|-----|-----------|-------|----------|-----|
| F1 | HIGH | `audio/engine_audio.c:140-151`; `audio/tests/engine_audio_realtest.c:107-113` | forceSound(positive) is treated as a pure STOP (returns 0, no voice). | `PC_Prim_forceSound` negates (`decomp:74624`), CL_StartSound calls `SND_Play` with it (`24483`). SND_Play's negative branch stops matching channels (`107972-107990`), then **falls through**: `param_2 = uVar6` (`107991`), `SND_AllocChannel(param_2)` (`108022`), `DS_Play(param_2,…)` (`108032`). Retail forceSound = stop-then-restart, not stop-only. | On FORCE, after stopping matches of `-soundIndex`, play it (restart); test must expect one active voice, not zero. |
| F2 | MEDIUM | `audio/engine_audio.c:131-132` | STOP is dropped for a dead/out-of-range entity because the liveness gate precedes mode handling. | Retail `SND_StopInstanceByChannel` keys on the stored actor id and does not require the entity to be alive (`108079`). A looping sound on a destroyed entity is never stopped (orphan until process exit). | Handle `PCODE_PRIM_SOUND_STOP` before `Entity_IsLive`; validate only index range, stop by stored id. |
| F3 | MEDIUM | `audio/engine_audio.c:78-88`; `scene/scene.c:638,764` | SEQ registry is process-wide/non-refcounted: audio holds it, the scene frees it at the end of every render pass, and `EngineAudio_Shutdown` frees a registry the scene owns. | `Seq_Init/Seq_Shutdown` bracket each scene render (`scene.c:638/764`); provider lazily re-inits (`engine_audio.c:153-156`). No use-after-free (synchronous) but per-event reload thrash and inverted ownership. | Refcount SEQ or make exactly one owner; audio should not call `Seq_Shutdown` if it does not own it. |
| F4 | LOW | `audio/engine_audio.c:34,69,78-79,153-156` | `g_seq_failed` latch permanently disables sound after one failed `Seq_Init`. | Guard is `Seq_SoundCount()==0 && !g_seq_failed`; after a failure it is never retried, even if the pack later becomes usable. | Retry (drop latch, or reset on resource/zone remount); keep failure logging. |
| F5 | LOW | `audio/engine_audio.c:143-147` | STOP maps **any** negative sound to stop-all. | Retail `SND_StopInstanceByChannel` treats only `param_2 == -1` as all (`108079`); other negatives compare literally. | Use `-1` only for stop-all; pass other negatives through as the sound id. |
| F6 | LOW | `audio/engine_audio.c:16-20,64-68` | Listener eye/pan are frozen at the spawn pose; no production caller of `EngineAudio_SetListener`. | Grep: only `EngineAudio_Init` and the realtest call it. Retail eye (`0x6b8090/94/98`) is the moving camera; header claims "reproduces SND_Play". | Wire camera-eye update per frame; until then label spatialisation spawn-only. |
| F7 | LOW | `audio/engine_audio.c:118-151` | No `snd_active` config gate. | Retail `SND_Play` returns immediately when `_DAT_0068e5cc == 0` (`107950`). | Read the audio-enabled cvar and early-out. |
| F8 | INFO | `Makefile:63-64` | Boundary allowlist gains `Audio_` and `EngineAudio_`. | 14 undefined engine-internal symbols (`Audio_*` from audio.c, `EngineAudio_*` from engine_audio.c) are the only ones matched; `EngineAudio_` is *not* covered by `Engine_`. `PAL_`/`SDL_` remain outside, so real platform calls still fail. Residual risk: any future `Audio_*` platform symbol is masked. | Resolve U against defined objects, or narrow to `EngineAudio_`+an explicit audio.o symbol set. |
| F9 | INFO | `audio/tests/engine_audio_realtest.c:88-93` | Attenuation assertion is partly tautological (same function both sides); Manhattan is now genuinely distinguished (`140 ≠ 100`). | It verifies wiring of distance/priority, not the retail law. Missing: out-of-range/negative sound index, NULL pool, negative entity, loop/instances. | Add independent expected values and the missing edge cases. |

## Verified

- **Origin/listener/pan**: origin from `Entity_GetOrigin` (entity +0x68); eye = spawn constants
  `SCENE_SPAWN (960,-824,48) + FOLLOW_HEIGHT 384.457 = 432.457`, pan yaw `-π` = `0x6b8088`
  (`scene.h:99-102,144`; SPAWN_CAMERA_LIVE.md).
- **Metric/attenuation/pan law**: Manhattan `|dx|+|dy|+|dz|` (audio §6); `0.5+0.1·priority`,
  `pow(d,1.039437)`, `-8000→-10000` pre-clamp and final clamp (`audio.c:331-347`); pan gate `d²≥2304`,
  `cos(atan2(dy,dx)-yaw)*1000` (`audio.c:350-362`). Test distinguishes 140 vs 100 (real).
- **SEQ params / priority / instances / loop**: `SND_Register` arg order pinned by loader
  (`decomp:106894`, `108092-108165`); `seq.c:178-180` preserves priority/instanceCount/flags(bit0).
- **Dedup**: provider checks `(entity,sound)` before play (`engine_audio.c:171-178`) matching SND_Play
  (`107975-107980`).
- **stopSound(-1)**: stop-all matches `SND_StopInstanceByChannel`'s `param_2 == -1` (`108079`),
  reached via `FUN_004791d0`/CL_StopSound (`74698-74701`, `24511`).
- **Lifecycle**: AUD is slot 10 after ENT slot 7; pool installed after `EngineAudio_Init` succeeds;
  provider installed only on success; update hook in the audio row (`engine_subsystems.c:558-571,602`);
  `AUD_Shutdown` clears provider before mixer.
- **Safety**: `Entity_ConstAt` rejects NULL pool and slot outside `[0,ENTITY_MAX_SLOTS)`
  (`entity.c:730-735`); sound index bounded by `Seq_SoundCount`/`Seq_SoundParams`; voice maps sized
  `MAX+1` and indices bounded; `Seq_SoundPath` is cap-checked and NUL-terminates (`seq.c:364-381`).
- **Build/link/boundary**: `engine_audio.c` is in `SRCS */*.c`, `engine_audio.o` in `OBJS`; all
  `EngineAudio_*` are `T` in `tnp_engine`; boundary reports no violations.
- **Test integrity**: REALT links real `engine_audio.c/audio.c/entity.c/seq.c/resource.c` + libpal.a
  + libasset.a (no mocks); `check()` fails non-zero and the recipe propagates it.

## Not verified (out of allowed scope)

- `Audio_Play`/voice allocation internals, instance-count behaviour, actual loop playback.
- Live camera update (not implemented) and the retail `SND_Update` 10 Hz refresh / per-emitter cap
  (not modelled, disclosed).
- `FUN_004af5c0` distance internals (relied on audio §6 Manhattan).
- Whether any shipped script actually calls `forceSound(positive)` on COMPANY (runtime impact of F1).
- Thread/concurrency safety (code is single-threaded by construction).

## Overstated / incorrect comments

- `engine_audio.h:10-11,19-20`, `engine_audio.c:102-103,138-139`: "negative index means STOP" —
  the body stops **then plays**; it is a restart. This is the root of F1.
- `realtest.c:12,107-113`: "forceSound's negation (positive id -> STOP)" — asserts the wrong retail
  behaviour, so the test currently masks F1.
- `pcode/prims.h:528-531`: "downstream meaning of that sign is not pinned (§14 Q3)" — the SND_Play
  fall-through pins it (restart).
- `engine_audio.h:10` "reproduces SND_Play" is broader than the implementation (frozen listener, no
  concurrency cap, no 10 Hz refresh); the latter two are disclosed at `engine_audio.h:26-27`.

## Final

Verdict: **PASS WITH FINDINGS**. Findings: F1 HIGH; F2,F3 MEDIUM; F4,F5,F6,F7 LOW; F8,F9 INFO.

## Integration post-fix verification

- Re-audit 2026-12-04 by litellm/deepseek-v4.1-flash (high). Read only the changed regions plus
  `FUN_00478fd0` to confirm the forceSound → msg 0x28 → SND_Play chain.
- Commands: `make -C src/engine` up to date, exit 0; `make boundary` → `PAL boundary OK`, 0
  violations; `make … test VPK=…` → fake 81/0, vpk 18/0, realtest **35/0** = **134 checks, 0
  failures**; engine run → exit 0, `AUD: mixer up (11025 Hz, 31 voices), entity sound provider
  wired`, 258 entities, 3 frames.

| finding | status | evidence |
|---|---|---|
| F1 forceSound restart | **FIXED** | `engine_audio.c:218-224`: FORCE negates; a negative id `stop_exact`s then restores the positive id with `restart=1`; dedup is skipped (`265-272`). Header `19-25`, prims.h `526-533`, test `113-124` expects a restarted voice. Chain: forceSound negates (`74624`) → `FUN_00478fd0` sends msg 0x28 with `-sound` (`109961-109975`) → SND_Play negative stops (`107972-107990`), then falls through to `SND_AllocChannel`/`DS_Play` (`107991/108022/108032`). |
| F2 dead-emitter stop | **FIXED** | STOP handled at `204-213` **before** the liveness gate at `226`; stops key on stored ids (`163-185`); test `147-156`. |
| F3 SEQ ownership | **FIXED** | records copied into audio arrays (`36-38`, `77-85`); transient `Seq_Init/Shutdown` only when `was_loaded==0` (`67-71`, `87-90`); `EngineAudio_Shutdown` no longer calls `Seq_Shutdown` (`142-149`); provider reloads only if `g_snd_count==0` (`233-237`) → no per-event reload, no double free. |
| F4 retry latch | **FIXED** | no latch; `g_snd_count==0` retries (`233-236`). Residual INFO: retry is unthrottled per event if SEQ is permanently absent. |
| F5 stop-all scope | **FIXED** | only `soundIndex==-1` → `stop_all_for` (`207-213`); `-2` compares literally; test `131-134`. |
| F6 spawn listener | **CONFIRMED (disclosed)** | header `36-39` accurately states spawn-fixed/no production caller; grep confirms `EngineAudio_SetListener` has no caller outside init/test. Not implemented, by design. |
| F7 snd_active gate | **FIXED (mechanism)** | `SetActive` `121-124`, gate `201-202`, test `141-145`; cvar still unwired (`engine_audio.h:42-43`) — see F12. |
| F8 allowlist | **ACCEPTED** | allowlist unchanged; comment `13-18` documents `Audio_*`/`EngineAudio_*` as engine-internal while `PAL_`/`SDL_` stay caught. |
| F9 test quality | **FIXED** | literal `-170` (`96-99`), Euclidean `-119` (`98-99`), restart (`113-124`), dead-emitter stop (`147-156`), invalid inputs (`158-165`); 35 checks. |

New findings:

- **F10 MEDIUM, introduced by the restart path** — `engine_audio.c:218-224,238-240`:
  `soundIndex==INT_MIN` hits signed-negation UB (wraps to `INT_MIN`); the `>= g_snd_count` bound does
  not reject a negative, so `g_snd_params[INT_MIN]` is an out-of-bounds read (crash). `arg_as_index`
  passes full 32-bit values (`prims.c:585-588`); retail truncates to `short` on the 0x28 wire
  (`FUN_00478fd0`). Reject ids `< -1` for the restart form (or use 64-bit/unsigned) and test it.
- **F11 INFO** — `engine_audio.c:45-55`: `copy_name` silently truncates names >15 to 15. Retail max
  is 9, so no current impact; `path[64]` is ample (7+15+4). Add an assert/log if longer names are legal.
- **F12 LOW** — `engine_audio.c:201-202`: the `g_active` gate precedes the STOP block, so with
  snd_active=0 a `stopSound` is dropped; retail's `SND_StopInstanceByChannel` has no snd_active check
  (`108065-108085`). Move the gate after STOP; cover an inactive stop. Looping voices otherwise persist.
- Checked, no defect: name/path buffer sizes, positive sound-index bound, voice-map reaping
  (`151-159`), duplicate-stop guard (`169-171`), Seq ownership. No regressions observed.

Final verdict: **PASS WITH FINDINGS**. F1–F7 and F9 **FIXED**; F8 **ACCEPTED**; F10 MEDIUM, F12 LOW,
F11 INFO remain.

## Final residual verification

- F10 **FIXED** — `engine_audio.c:225-228` rejects `INT_MIN` before the FORCE negation; `230-231`
  rejects it again before any other negation; the index guard is `soundIndex < 0 ||
  >= g_snd_count` (`250`). No `-INT_MIN` is evaluated. Tests cover PLAY and FORCE `INT_MIN`
  (`realtest.c:168-171`). Requester-supplied ASan+UBSan run (`/tmp/kilo/eag_asan`,
  `detect_leaks=0`, `halt_on_error=1`): **40 checks / 0 failures**, no diagnostics (not re-run here).
- F12 **FIXED** — STOP is handled at `211-217`, before the `g_active` gate at `219-220`; comment
  `207-210` documents the retail asymmetry. Test plays, mutes, stops, and asserts the voice is
  cleared (`142-152`); normal PLAY is still dropped while muted (`146-147`).
- F11 **FIXED** — `EAG_NAME_MAX` is 32 (`27`); `copy_name` returns a truncation flag (`46-57`);
  `load_sound_table` logs at most once per load (`67,82-83,90-91`). Retail max is 9 and
  `path[64]` holds 7+31+4, so retail data is never truncated.
- New-defect check: negatives other than `INT_MIN` still stop-then-restart unchanged (`232-236`);
  `-1`/`-2` STOP semantics unchanged; the truncation log is per load, not per event; buffer math is
  safe; the redundant final `< 0` check is harmless. No new defect found.
- Commands: `make boundary` → `PAL boundary OK`, exit 0; `make … test VPK=…` → fake 81/0, vpk 18/0,
  realtest 40/0 = **139 checks, 0 failures**, exit 0.

Final verdict: **PASS**. F1–F7 and F9–F12 **FIXED**; F8 **ACCEPTED** as documented design; no
residual defect.
