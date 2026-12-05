# Verification — audio/net §7 sound effects (shared provider + PlaySoundAt)

- **Subject:** uncommitted `engine_audio.c/.h`, `audio/net_effects_audio.c/.h`,
  `net/net_effects.h/.c`, `audio/tests/engine_audio_realtest.c`,
  `net/tests/net_effects_test.c`, and the two test Makefiles.
- **Verifier model:** `litellm/deepseek-v4.1-flash`, variant **high** — independent
  adversarial, read-only pass. No Ghidra mutation; retail evidence is the existing
  decomp snapshot and the in-tree notes.
- **Verdict: PASS WITH FINDINGS.** All five requested checks pass and every claim
  reproduces. No behavior defect was found in the audited change; the findings are
  test-fidelity/scope caveats and one pre-existing, out-of-scope boundary-script drift.

---

## Commands run (all from the repo root)

| Check | Command | Result |
|---|---|---|
| Audio suites | `make -C src/engine/audio/tests test VPK=/mnt/nas/Development/Take_No_Prisoners/TC/TNP.VPK` | `audio_fake_test` 81/0, `audio_vpk_test` 18/0, `engine_audio_realtest` **156 checks, 0 failures**, exit 0 |
| Net suites | `make -C src/engine/net/tests test` | 11 binaries all green; `net_effects tests: 43 checks, 0 failures`, exit 0 |
| Engine build/run | `make -C src/engine -j4 && ./tnp_engine --frames 3` | build clean; run exits 0, 3 frames |
| PAL boundary | `make -C src/engine boundary` | `PAL boundary OK`, exit 0 |
| ASan+UBSan | `cc -fsanitize=address,undefined ... net_effects_test` and the full `engine_audio_realtest` link | 43/0 and 156/0, both exit 0 (`detect_leaks=0`; SDL/PAL leak noise excluded) |

Absolute VPK used throughout: `/mnt/nas/Development/Take_No_Prisoners/TC/TNP.VPK`.

## Check 1 — shared refactor preserves pcode behavior: PASS

`git diff` plus `git show HEAD:src/engine/audio/engine_audio.c` compared line-for-line.
The pcode body moved verbatim into `sound_event(...)` (`engine_audio.c:306-454`); the only
new logic is the origin source (`:353-363`). `EngineAudio_SoundProvider` is now a wrapper
passing `NULL` (`:456-461`), which selects the original `Entity_GetOrigin` branch.

Every pcode semantic is present unchanged and ordered identically:
STOP-before-`g_active`/liveness and literal `-1` stop-all (`:321-327`); `g_active` mute
(`:329-330`); FORCE `INT_MIN` rejection then negation (`:335-339`); post-force `INT_MIN`
guard (`:340-341`); negative-id `stop_exact` then fall-through with `restart=1` (`:342-346`);
`Entity_IsLive`/`Entity_ConstAt` liveness gate (`:348-352`); lazy SEQ table load and range
check (`:365-371`); SEQ name/priority/instances/loop parameters (`:372-389`); positive-path
dedup keyed on `(emitter,sound)` (`:397-404`); loop-flag per-emitter cap (`:413-433`); the
shared Manhattan attenuation plus pan call (`:435-444`). The existing `EngineAudio_SoundProvider`
regression block still runs (`engine_audio_realtest.c:118-260`), so negatives/FORCE/stop/-1/
cap are exercised through the unchanged entry point.

## Check 2 — PlaySoundAt wire position, no leak into refresh, stop semantics: PASS

`pos != NULL` copies `pos[0..2]` into `origin` and nothing else changes (`:353-363`); the
`dx/dy/dz/distance` used for spawn attenuation/pan are computed from that `origin`
(`:435-444`). The position is not stored: voice bookkeeping records only
`(entity,sound,priority,loop,handle)` (`:445-451`), and `EngineAudio_RefreshPositions`
re-reads `Entity_GetOrigin` (`:214-241`). So the wire origin seeds the spawn only and the
next refresh supersedes it.

STOP returns at `:321-327` before `pos` is ever read, so `worldPos` is ignored; `sound==-1`
stops every channel of the emitter and other ids compare literally, including for a dead
emitter (stop runs before the liveness gate). Test discrimination is real: wire (60,80) from
listener (0,0,0) asserts **-170 cB / pan 600** and explicitly asserts `!= -22` and `!= 0`;
after `EngineAudio_RefreshPositions()` the same voice is **-22 cB / pan 0** (entity origin
(10,10), inside the 48-unit centre zone). STOP frees the voice; dead-emitter play is dropped
while STOP still stops its channel (`engine_audio_realtest.c:404-...`).

## Check 3 — net provider field order and sound-only slots: PASS

`dispatch.c:203-242` reads 5 shorts / 2 shorts and pushes them verbatim; `Msg_ReadShort`
sign-extends (`sizebuf.c:154-162`), so a negative wire sound index survives. `net_effects.c:34-53`
maps `soundIndex = i[0]`, `emitterIndex = i[1]`, `pos = i[2..4]`. `net_effects_audio.c:13-33`
then calls exactly:

- `0x28` -> `EngineAudio_PlaySoundAt(i[1], i[0], PCODE_PRIM_SOUND_PLAY, i[2..4])`
- `0x29` -> `EngineAudio_PlaySoundAt(i[1], i[0], PCODE_PRIM_SOUND_STOP, NULL)`

`EngineAudio_NetEffectsProvider` uses designated initializers with only `.sound_start` and
`.sound_stop`; every other slot is zero (NULL) by C initialization (`:35-40`). Passing PLAY
(not FORCE) is correct: the wire value is already the signed value retail handed `SND_Play`,
so a negative index takes the internal stop-then-restart branch exactly once (tested: wire
`-1` leaves the other channel and restarts sound 1).

## Check 4 — tests discriminate wire-vs-entity and cover pcode regression: PASS

- Wire-vs-entity: the `-170`/`600` vs `!= -22`/`!= 0` pair, plus the post-refresh `-22`/`0`,
  cannot pass if PlaySoundAt reads the entity origin or if the wire origin persisted.
- End-to-end: real `0x28` through `NetDispatch_ServerToClient` + `NetEffects_Drain` starts a
  voice at `-170` (not the entity-origin `-22`), with repeat-dedup, negative-index restart,
  `0x29` single and `-1` all-channel stop, non-sound consume, and dead-emitter drop/stop.
- Pcode regression: the original `EngineAudio_SoundProvider` block is intact and part of the
  156 checks (negatives/FORCE/0/`-2`/`-1`/cap/loop).
- Net seam: 43 checks include `SOUND_ONLY` slot-layout routing, TEXT pass-through at channels
  2/4/0, and `ctx` sentinel delivery — the prior verifier's F2 gaps are now covered.

## Check 5 — suites green, sanitizers: PASS

See the table. ASan/UBSan builds of both the seam test and the full realtest (audio + entity
pool + SEQ + resource + mixer + net sources) run to 0 failures with no sanitizer diagnostic.
No compiler warnings appeared in the engine or test builds under `-Wall -Wextra`.

---

## Findings

### F1 (informational; pre-existing, outside this change)

`src/asset/tests/check_engine_boundary.sh` **fails**: its `engine_allow` regex admits only
`Engine_|PAL_|vpk_`, while the multi-object engine legitimately has undefined internal
symbols (`Anim_*`, `Audio_*`, `Entity_*`, `Zone_*`, libc, …). It is not modified by this
change and fails on subsystems unrelated to audio/net. The claim's boundary check is satisfied
by the engine target (`make -C src/engine boundary` -> `PAL boundary OK`); this standalone
script is stale and should not be cited as green.

### F2 (low; test fidelity)

The "10 Hz refresh" behavior is verified by calling `EngineAudio_RefreshPositions()` directly,
not through `EngineAudio_Update`'s 0.1 s gate. The origin-supersede behavior is proven; the
cadence itself is pre-existing and not re-tested here. No action required for this change.

### F3 (low; disclosed residual)

The `i[1] -> entity index` identity is asserted by `net_effects.h:106-113` but only exercised
in tests by spawning the entity at that index. A CLACTORS render-array misalignment would not
be caught by these tests; this is the already-disclosed CLACTORS-alignment residual, not a new
defect.

### Residuals confirmed, correctly disclosed

Wire-vs-entity origin (spawn uses wire, refresh uses entity) is stated in `engine_audio.h` and
`net_effects.h`; non-live emitters are dropped (tested); the emitter index convention is
flagged as coordinator-owned. No undisclosed behavioral gap was found.

## Note on the prior `net-effects.md`

This change resolves the earlier verifier's F1: `net_effects.h:77-95` now names
`EngineAudio_SoundProvider` / `EngineAudio_PlaySoundAt` and the wire-vs-entity and emitter-index
conventions instead of claiming the SEQ mapping is unavailable. F2's TEXT-channel and `ctx`
gaps are also now tested. No contradiction between the two audit files.
