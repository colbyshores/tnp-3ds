# SEQ registry ownership — adversarial verification

- Verifier: litellm/deepseek-v4.1-flash (variant: high)
- Date: 2026-12-04
- Scope: NEW process-level ANIMS.SEQ ownership. Read-only review of
  `engine_subsystems.c` (SEQ/AUD wrappers, `g_subsystems` order),
  `scene/scene.c` (both render passes, removed shutdowns, gated `seq:` summary),
  `seq/seq.{c,h}` (idempotence/free), `audio/engine_audio.{c,h}` (`load_sound_table`,
  `EngineAudio_Shutdown`), scene/audio realtests, and the subsystem-order authority.
- Verdict: **SEQ ownership is correct (one production owner, no double-free), but the
  required audio test command does not build: HIGH F1.** The executed `tnp_engine`
  runs used a stale `audio/engine_audio.o`, so F1 is a source-level build break, not a
  runtime regression. No use-after-free/double-free found.

## Command results (exact)

| Command | Result |
|---|---|
| `make -C src/engine` | exit 0, linked `tnp_engine` — **only because `audio/engine_audio.o` was stale**; forcing `touch engine_audio.c && make tnp_engine` fails (F1). |
| `make -C src/engine boundary` | exit 0; `engine-object undefined symbols:` (none), `PAL boundary OK`. |
| `./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames 3` | exit 0; one `SEQ: ANIMS.SEQ registry loaded (process-owned)` at boot; **no per-frame `seq:` line**; frames `ft_ms` 0 / 412 / 24; `MM` + `RES` released at exit. |
| `--dump-frame /tmp/kilo/seqaudit.ppm` (supplementary) | exit 0; SEQ loaded at boot, freed by `Engine_ShutdownSubsystems`; PPM written; no crash. |
| `cd src/engine/scene/tests && make realtest animtest` | `scene_entity_realtest` **PASSED 64 checks, 0 failures**; `scene_anim_realtest` **PASSED 18 checks, 0 failures**; anim run emitted `seq: anims=999 sfd=464 frames=3922`. |
| `make animtest-asan` / `make asan` (supplementary) | both PASSED (18/0, 64/0); no ASan/UBSan/LeakSanitizer diagnostics. |
| `make -C src/engine/audio/tests test VPK=…/TC/TNP.VPK` | **FAILED**: `../engine_audio.c:191:39: error: 'entityIndex' undeclared`; `:192:37: error: 'loop' undeclared`; `make: *** [Makefile:67: engine_audio_realtest] Error 1`. `audio_fake_test`/`audio_vpk_test` compiled but the realtest did not. |

## Findings

| ID | Severity | Location | Finding | Evidence / fix |
|---|---|---|---|---|
| F1 | HIGH | `audio/engine_audio.c:186-205` | The per-emitter "max 3 channels per (entity, loop)" cap block is misplaced inside `EngineAudio_RefreshPositions`, where `entityIndex` and `loop` are out of scope, so `engine_audio.c` does not compile from source. The cap is also absent from `EngineAudio_SoundProvider` (only exact `(entity,sound)` dedup remains, `:348-355`). | Required audio test fails at `Makefile:67`; forced engine rebuild fails at `Makefile:56`. Move the block into `EngineAudio_SoundProvider` before `Audio_Play` (`:362`) and delete it from `RefreshPositions`. |
| F2 | MEDIUM | `audio/engine_audio.c:70,93-96` | Transient ownership is decided by `was_loaded = (Seq_SoundCount() > 0)`, not `Seq_IsLoaded()`. If the process registry is loaded but has zero sound records, audio calls `Seq_Shutdown()` and frees the engine-owned blob — a second free path under the "single owner". | Latent (retail ANIMS.SEQ has 397 sounds). Use `Seq_IsLoaded()` for the ownership test; keep `Seq_SoundCount()` only for capacity. |
| F3 | LOW | `audio/engine_audio.c:23-25,59-62`; `audio/engine_audio.h:32-34`; `scene/scene.c:1361-1363`; `scene/tests/scene_entity_realtest.c:213-216`; `scene/tests/scene_anim_realtest.c:222` | Stale comments still describe the OLD contract: "the scene brackets its own Seq_Init/Seq_Shutdown around every render pass", "loaded here if the prop pass already released it … a reload when it is not", "the render pass owns the registry", "the scene pass … shuts it down on the way out". All are now false. | Update to "engine slot 6 owns the registry; scene Seq_Init is idempotent and never shuts it down". The code is unaffected; the comments misstate ownership. |
| F4 | LOW | `scene/scene.c:865-879` | The `seq:` summary gate is `sr == SEQ_OK && !was_loaded`, i.e. only when this call performed the load. Since the engine preloads SEQ before any render, the summary **never fires in a normal engine run** (confirmed: absent from the 3-frame and dump-frame logs). It fires only on a recovery load, as in `scene_anim_realtest`. | "Only logs on the first render" is inaccurate; the diagnostic is effectively dead in production. The engine wrapper's one boot log is the real evidence of the load. |

## Verified

- **A — one owner.** Only production free path left is `SEQ_Shutdown` wrapper (`engine_subsystems.c:446-449`, row `:804`, slot 6). No `Seq_Shutdown` remains in `scene.c` (both passes call only idempotent `Seq_Init` at `:867` and `:1377`). Remaining direct `Seq_Shutdown` callers are the engine wrapper, the gated audio transient (`engine_audio.c:96`), and tests (`anim/tests/anim_probe.c:173`, `scene_anim_realtest.c:222,332`, `scene_entity_realtest.c:440`). Dump-frame path (`engine_main.c:700,738-942`) uses the boot-loaded registry and frees it at `:940`; it does **not** rely on a scene unload. Exit 0.
- **B — shutdown order.** `Engine_ShutdownSubsystems` iterates reverse (`engine_subsystems.c:831-836`): audio (#10, idx 9) before animation (#6, idx 5) before textures (#5, idx 4) before resource (#1, idx 0). `AUD_Shutdown` only clears provider/mixer (`:756-760`); `EngineAudio_Shutdown` no longer touches SEQ (`engine_audio.c:148-155`). Final `Seq_Shutdown` runs before TEX/RES/zone teardown, while `Resource_Free` is still valid. No double-free.
- **C — failure/recovery.** `Seq_Init` returns immediately only when `g_loaded` (`seq.c:117-118`) and on failure leaves it 0; the engine wrapper returns `ENGINE_OK` and logs `"ANIMS.SEQ unavailable; animation registry stays empty"` (`engine_subsystems.c:440-444`) — it does **not** claim a load and does not cache/latch the failure. Scene calls `Seq_Init` every render, so a later usable pack would load successfully; the engine does not mask that. `seq:` summary would fire on that recovery load (see F4).
- **D — no remaining per-frame SEQ reload.** `Seq_Init` is a no-op once loaded; the 3-frame run logs exactly one SEQ load and no per-frame `seq:` line. `Sprite_Init`/`Sprite_Shutdown` do not exist/called (grep: no hits); per-draw work is `Sprite_LoadSFD`/`Sprite_Free` plus the munge cache, a separate cache concern. `EngineAudio_Shutdown` does not free SEQ.
- **E — tests / free semantics.** Normal runs: `scene_draw_sprites` loads (or no-ops), `scene_draw_entities` no-ops, teardown calls `Seq_Shutdown` once. `scene_anim_realtest` explicitly shuts down before rendering (line 222) to force a render-time load and then frees once at 332; `scene_entity_realtest` loads at 197 and frees once at 440. ASan+UBSan runs of both pass with no leak/double-free report. No test double-frees because no render path unloads.
- **F — "registry outlives the render"** (`scene.c:1506`) is now **accurate**; the wrapper's "single owner" is accurate for the engine runtime path but qualified by F2 and the gated audio transient.

## Not verified

- The required audio realtest could not execute because F1 blocks compilation, so audio-owned-copy behavior and `EngineAudio_Init`/`Shutdown` SEQ interactions were reviewed only statically and **not** runtime-confirmed on HEAD.
- `tnp_engine` 3-frame/dump results came from a binary linked against a stale `audio/engine_audio.o`; they validate the engine SEQ lifecycle but not HEAD audio source.
- The zero-sound registry scenario behind F2 (no fixture) was reasoned from code, not executed.
- Decomp authority for SND_Play was not re-read in this pass; findings are implementation/ownership scoped.

## Overstated

- `engine_subsystems.c:434-436` "so this is the single owner" — true in the normal engine boot order (SEQ loads before AUD), but the audio lane retains a gated `Seq_Shutdown` and can free the registry if `Seq_SoundCount()==0` (F2); it is not unconditionally single-owner.
- `audio/engine_audio.c:59-62` "this owns the blob only for the duration of the copy" — only true in the transient branch; in the engine path the blob is engine-owned and the comment's surrounding "scene brackets …" claim is false.
- `scene/scene.c:1361-1363` implies the prop pass still releases the registry and the entity pass reloads it; neither happens anymore.
- "the `seq:` summary now only logs on the first render" — it logs only when the registry was not already loaded, which in the engine is never (F4).

## SEQ fixes re-verification

- Verifier: litellm/deepseek-v4.1-flash (variant: high)
- Date: 2026-12-04 (re-run)
- Scope: re-check F1-F4 after fixes; build/test evidence only.

### Command results (exact)

| Command | Result |
|---|---|
| `touch src/engine/audio/engine_audio.c && make -C src/engine` | exit 0; `audio/engine_audio.c` recompiled cleanly and `tnp_engine` relinked. **F1 build break gone.** |
| `make -C src/engine/audio/tests test VPK=…/TC/TNP.VPK` | exit 0; fake **81 checks / 0 failures**, vpk **18 / 0**, engine_audio_realtest **52 / 0**. |
| `./src/engine/tnp_engine … --frames 3` | exit 0; exact boot log `INFO: SEQ: anims=999 sfd=464 frames=3922 (process-owned)`; no per-frame `seq:` line; frames `ft_ms` 0 / 393 / 23; `MM` + `RES` released. |
| `cd src/engine/scene/tests && make realtest animtest` | axis: `scene_entity_realtest` **PASSED 64 checks / 0 failures**; `scene_anim_realtest` **PASSED 18 checks / 0 failures**; anim run emitted `INFO: seq: anims=999 sfd=464 frames=3922`. |

### Per-finding status

| ID | Status | Evidence |
|---|---|---|
| F1 | **FIXED** | Cap block now in `EngineAudio_SoundProvider` before `Audio_Play` (`engine_audio.c:337-358,365`); `EngineAudio_RefreshPositions` has no `entityIndex`/`loop` references. Forced recompile + link exit 0; audio realtest 52/0 (cap checks pass). |
| F2 | **FIXED** | `was_loaded = Seq_IsLoaded()` (`engine_audio.c:78`); `Seq_SoundCount()` only used for capacity at `:83`. Engine-owned registry is no longer freed by audio. |
| F3 | **PARTIAL (LOW)** | Most comments updated (`engine_audio.c:65-69`, `scene.c:1361-1363`, `scene_entity_realtest.c:213-215`, `scene_anim_realtest.c:222`). Two stale fragments remain: `scene.c:841-842` still says the prop pass "Releases the SEQ registry before returning"; `scene_anim_realtest.c:96` still says the render pass releases the blob. Also `engine_audio.c:70` has an orphaned sentence tail ("see no ownership conflict."). Cosmetic only. |
| F4 | **FIXED** | Engine wrapper logs `SEQ: anims=… sfd=… frames=… (process-owned)` at boot (`engine_subsystems.c:442-452`), confirmed verbatim in the 3-frame run. Scene `seq:` summary is now a standalone-test diagnostic only (appears in `scene_anim_realtest`, absent from the engine run). |

### Ownership re-check

- A/B/C/E unchanged and still correct: one production free path (`engine_subsystems.c:456-459`), scene passes only idempotent `Seq_Init`, audio leaves an engine-owned registry alone, reverse-order audio-before-animation teardown, tests free exactly once (ASan-clean in the prior pass).
- No new `Seq_Shutdown` call sites introduced.

### Final verdict

**PASS — SEQ ownership re-verified.** F1, F2, F4 are fixed and demonstrated by the executed builds/tests. F3 is partial but LOW/cosmetic (two stale comments and one orphaned comment fragment); it does not affect ownership or behavior.
