# Verification — per-emitter audio cap and 10 Hz positional refresh

**Verifier:** independent adversarial pass (read-only)
**Model:** `litellm/deepseek-v4.1-flash` (standard adversarial verifier; not the drafter)
**Date:** 2026-12-04
**Scope (read-only):**
- `src/engine/audio/engine_audio.c` (full, 376 lines)
- `src/engine/audio/engine_audio.h` (contract + NOT MODELLED)
- `src/engine/audio/audio.c` (`Audio_SetVoiceAt`, `Audio_VoiceCentibels/Pan`,
  `Audio_SetVoiceAt` clamps, `Audio_Play`/`Audio_Update` interaction)
- `src/engine/audio/audio.h` (`Audio_SetVoiceAt` / `Audio_Voice*` declarations)
- `src/engine/audio/tests/engine_audio_realtest.c` (cap and refresh blocks)
- `research/notes/analysis/audio-subsystem.md` §3, §4, §6
- `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c` 107935–108090 (`SND_Play`,
  `SND_StopInstanceByChannel`; `SND_Update` not in this range and not disassembled here)

**Verdict: CHANGES REQUESTED.** The net cap *count* (keep 2 matching voices, then
start the new one → 3) is correct and the refresh math/cadence is correct, but the
cap's **selection of which voice to evict is inverted relative to retail** (F1), and
the new test **codifies that inversion** (F2). These are behavioural, not cosmetic.
The remaining items are low-severity disclosure/cadence gaps.

---

## Evidence

- Cap authority: `SND_Play` decomp 107992–108004. Matching = same actor (`piVar5[-1]`)
  **and** same loop flag (`uVar3 == sound[*piVar5].loop&1`). The running counter is
  incremented per match and the channel is stopped only when `2 < uVar6`, i.e. the
  **3rd, 4th, … matching channel in channel-index scan order** are stopped; the first
  two matching slots survive, then `SND_AllocChannel` + `DS_Play` starts the new one
  (108022–108036). Effective cap = 3 (the `0x04000000` actor-flag branch raises it to
  5 stops / 6 kept, 108006–108019; not modelled, disclosed).
- Port cap: `engine_audio.c:334-355`. It counts active `(entity, loop)` voices and
  while `count >= 3` stops the voice with the **lowest `g_voice_seq`** (oldest play),
  clears it, and re-scans.
- Refresh authority: audio §6 (Manhattan distance, `-(0.5+0.1*priority)*pow(d,snd_pow)`,
  `-8000→-10000` pre-clamp, planar pan ≥48 units with `cos(atan2(dy,dx)-yaw)*1000`,
  10 Hz `SND_Update` gate `next <= game_time`, emitter re-read from CLACTORS, freeze
  when the emitter flag clears).
- Port refresh: `engine_audio.c:167-213`; clamp seam `audio.c:494-510`.

---

## Findings

### F1 — MEDIUM — cap evicts the wrong voice (oldest-play, not 3rd-by-channel-index)
The port keeps the **two newest** voices (by `g_voice_seq`) and stops the **oldest
play**. Retail keeps the **two lowest channel-index slots** and stops the 3rd+
matching slot in channel order. The number kept (2) is identical, but the survivor
set is not. In the contiguous case (exactly how the test runs: sounds 0→voice 1,
1→voice 2, 2→voice 3) `oldest seq == sound 0`, which is precisely the voice retail
**keeps** and the port **stops**. The port then also reuses the freed low slot for the
new sound, while retail frees the high slot. `SND_AllocChannel` is documented as
"oldest *slot*, not oldest *sound*" (§4) for the priority victim, reinforcing that
retail's ordering is slot/index order, not play time.
- Code: `engine_audio.c:336-355`; authority decomp 107996–108002.

### F2 — MEDIUM — the cap test validates the inverted selection, not the authority
`engine_audio_realtest.c:142-159` plays sounds 0,1,2,3 and asserts
`active == 3` **and** `sound0_seen == 0` ("the oldest (sound 0) was stopped for the
4th"). The active-count assertion is correct and does exercise the production path;
the "sound 0 stopped" assertion is the opposite of retail's survivor set (F1). A
fix to align the port with retail (keep sound 0 and 1, stop sound 2) would make this
test fail. The test also never exercises loop-flag grouping: all four sounds must
share `loop==0` for `active==3` to hold, and no assertion covers a voice of the other
loop flag surviving the cap.

### F3 — LOW — reaping cadence deviates from retail's 10 Hz `SND_Update`
`EngineAudio_Update` calls `Audio_Update()` (reap) **every frame** and only the
positional refresh is gated to 10 Hz (`engine_audio.c:201-212`). Retail's rate limiter
gates the entire `SND_Update` body — completion detection *and* the emitter refresh —
to 10 Hz (audio §6). Consequence: retail's dedup/cap can still see a finished
non-looping voice as allocated for up to 0.1 s (a same-`(emitter,sound)` re-play is
dropped), whereas the port frees it next frame and may start a play retail would
drop. `audio.h` PD-refresh discloses per-call reaping generically, but the new
`engine_audio.h:71-73` wording does not disclose the split cadence.
- Code: `engine_audio.c:196-213`; authority audio §6 "Rate limiter".

### F4 — LOW — "stopping the oldest" is stated as SND_Play's rule (overstated)
`engine_audio.c:334-335` ("stopping the oldest before starting a 4th") and the test
label at line 156 present the oldest-play rule as retail behaviour. Retail stops the
3rd+ matching slot in channel-index order; it does not select by play time. This is
the comment-level symptom of F1 and should be corrected together with the code.

### F5 — LOW (latent) — provider voice map is not notified of external stop/reuse
`Audio_Stop` / `Audio_StopSound` free the mixer voice without clearing `g_voice_*`.
`EngineAudio_Update` repairs the map on the next frame, but if external code stops a
provider voice and an `Audio_Play` reuse of that slot happens before the reap pass,
`g_voice_entity/sound/priority/loop/seq` are stale while `Audio_IsVoiceActive` is
true. `EngineAudio_RefreshPositions` would then rewrite the unrelated voice's
centibels/pan from the old emitter, and the cap/dedup could count it. There is **no
production external caller today** (only `audio_vpk_test.c` uses `Audio_Play`/
`Audio_Stop` in a separate process; `engine_subsystems.c:808` installs only
`EngineAudio_Update`), so this is latent, not live.
- Code: `engine_audio.c:167-194, 241-375`; `audio.c:414-456`.

### F6 — INFO — `g_voice_seq` overflow/ULONG_MAX is not handled
`oldest_seq = ~0ul` with strict `<` means a live voice whose seq is `ULONG_MAX` is
never selected; wrap-around would misorder "oldest". With ≤3 live matching voices the
wrap needs ~2^64 plays, so this is unreachable in practice. No guard, no disclosure.

### F7 — INFO — `snd_pow` cvar not wired
Play and refresh both hardcode `AUDIO_SND_POW_DEFAULT` (`engine_audio.c:363-365,
188-192`). At the retail default this is exact; a live `snd_pow` change (the original
reads the cvar) would not be reflected. `audio.h` documents the default; the new
provider header does not list this as unmodelled.

### F8 — INFO — looping voices of a destroyed emitter are never reclaimed
A loop voice whose entity is destroyed and that never receives `stopSound` keeps
playing and stays active forever (`Audio_Update` sees a looping buffer as playing).
The cap cannot reclaim it: new plays for that entity are gated on `Entity_IsLive`
(`engine_audio.c:286`), and the cap only walks voices of the *new* entity. Retail also
only frees buffers that stopped (audio §6) and freezes emitter tracking when the
CLACTORS flag clears, so this is roughly consistent with retail, but it is absent
from the `NOT YET MODELLED / DISCLOSED` list.

---

## Verified

- **Net cap count.** Retail stops all matching channels beyond the first two then
  allocates (`2` kept + `1` new = `3`); the port's `while (count >= 3) stop one`
  loop also converges to `2` kept + `1` new = `3`. The count is correct.
- **Cap keys.** Entity and the sound-record loop flag (`params[2]&1`, read from
  `abs(soundIndex)` after negation) are the same keys retail uses; loop flag is
  snapshotted per voice and compared, equivalent to retail re-deriving it from the
  channel's sound index.
- **New voice is not self-evicted.** The cap loop runs before `Audio_Play`
  (`engine_audio.c:336-366`); the newly started voice is not in `count`.
- **Cap terminates.** Each iteration either breaks (`count < 3`) or clears one
  matching voice (`clear_voice_map` sets entity `-1`), so count strictly falls; no
  infinite loop.
- **Restart/negative id interaction.** `stop_exact` runs first, dedup is skipped
  (`restart=1`), then the cap runs and the sound starts — matching retail's negative
  branch, which stops then falls through and skips the positive-branch dedup.
- **Dedup placement.** Positive-path `(entity, sound)` dedup precedes the cap and is
  a no-op return, as in retail.
- **Refresh gate.** First call always refreshes (`g_last_refresh = -1.0`), then
  `now - last >= 0.1`; equivalent to retail's "at most once per 0.1 s". It uses
  monotonic `PAL_Time_Seconds`, not the retail game clock, which is a deliberate port
  choice (README maps total time to `PAL_Time_Seconds`).
- **Refresh math.** Distance is `|dx|+|dy|+|dz|`; volume uses
  `Audio_AttenuationCentibels(distance, stored priority, default snd_pow)`; pan uses
  `Audio_PanFromOffset(dx, dy, listener_yaw)` (planar, ≥2304 gate) — all match §6.
- **Dead/NULL pool.** Skipped, so the voice freezes at its last position — consistent
  with §6's freeze-when-emitter-flag-clears behaviour.
- **Clamps.** `Audio_SetVoiceAt` clamps centibels to `[-10000, 0]`, pan to
  `±1000`, and rejects not-ready/out-of-range/inactive voices before touching the PAL.
- **No PAL call on inactive voice.** Refresh pre-checks `Audio_IsVoiceActive`, and
  `Audio_SetVoiceAt` re-checks active.
- **Reap ordering.** `Audio_Update` runs before the map sweep and refresh, so reaped
  voices are not refreshed; `clear_voice_map` resets entity/sound/priority/loop/seq.
- **State reset.** `EngineAudio_Init` clears all maps, resets seq and
  `g_last_refresh`, sets listener/active; `EngineAudio_Shutdown` clears maps, pool,
  sound count.
- **Tests exercise production code.** The cap and refresh blocks drive the real
  provider → `Audio_*` → PAL seam with the real VPK, real pool and real SEQ table;
  they can fail (assertions are concrete) and clean up with `stopSound(-1)` (no voice
  leak).
- **Literals are correct.** d=100, priority 5: `-(0.5+0.5)*100^1.039437 ≈ -119.9`
  truncated toward zero = `-119`. Pan at `(0,100)`, yaw 0: `cos(atan2(100,0)) ≈ 0`
  → `0`. (The earlier play `d=140` is `≈ -170.1 → -170`, also correct.)

---

## Not verified

- The **10 Hz gate itself** is untested: the test calls `EngineAudio_RefreshPositions`
  directly and never drives `EngineAudio_Update` across a 0.1 s boundary or checks the
  first-call path.
- Freeze-on-dead-entity refresh (F8 path) is untested.
- Multi-voice refresh, priority clamping at boundaries, and loop-flag **separation**
  in the cap (a `loop==1` voice surviving a `loop==0` flood) are untested.
- The exact retail survivor set is derived from decomp 107996–108002; `SND_Update`
  itself was outside the permitted range and was not re-disassembled.
- The 6-channel actor-flag variant is not modelled (disclosed) and not verified.
- `snd_pow` live-cvar behaviour (F7) is not wired.
- Sequence overflow (F6) is untested and impractical to test.

---

## Overstated / misleading comments

1. `engine_audio.c:334-335` — "stopping the oldest before starting a 4th" is
   presented as `SND_Play`'s rule; retail stops the 3rd+ matching slot by channel
   index. (F1/F4)
2. `engine_audio_realtest.c:156` — "the oldest (sound 0) was stopped for the 4th"
   presents the port's inverted choice as the expected authority behaviour. (F2)
3. `engine_audio.h:71-73` — "Reap finished voices … the positional refresh runs at
   10 Hz inside" is true for the refresh but does not disclose that reaping is
   per-frame while retail gates reaping at 10 Hz too. (F3)
4. `engine_audio.h:36-43` `NOT YET MODELLED / DISCLOSED` is incomplete: it omits the
   eviction-order deviation (F1), the reaping-cadence split (F3), the unwired
   `snd_pow` (F7), and the unreclaimed loop voices of destroyed emitters (F8).

---

## Commands run (exact) and results

```
make -C /mnt/nas/Development/Take_No_Prisoners/src/engine
  → "Nothing to be done for 'all'."  exit 0

make -C /mnt/nas/Development/Take_No_Prisoners/src/engine/audio/tests test \
     VPK=/mnt/nas/Development/Take_No_Prisoners/TC/TNP.VPK
  → fake 81 checks, 0 failures
  → audio_vpk_test 18 checks, 0 failures
  → engine_audio_realtest 52 checks, 0 failures
  → total 151 checks, 0 failures; exit 0

make -C /mnt/nas/Development/Take_No_Prisoners/src/engine boundary
  → "engine-object undefined symbols:" / "PAL boundary OK"  exit 0
```

---

## Cap/refresh fixes re-verification

**Re-verifier:** independent adversarial pass (read-only), same model
`litellm/deepseek-v4.1-flash`, date 2026-12-04.
**Re-read:** `engine_audio.c` (Update/RefreshPositions/provider cap + `g_voice_*`
incl. `g_voice_handle`), `engine_audio.h`, `engine_audio_realtest.c` cap+refresh
blocks, `audio.c` `Audio_Update`/`Audio_VoiceSound`/`Audio_SetVoiceAt`. `SND_Play`
authority (decomp 107935–108090) unchanged from the first pass.

**Final verdict: PASS WITH MINOR FINDINGS.** F1/F2/F3/F4/F6 are fixed and
verified; F5 is partially fixed (residual, latent); F7 stands as documented. The
new dead-emitter stop (F8) introduces a small fidelity deviation and one new
overstated claim (F9). New coverage gap F10 and NULL-pool edge F11 are non-blocking.

| ID | Prev. severity | Status | Re-check |
|---|---|---|---|
| F1 | MEDIUM | **FIXED** | Cap now walks `vv = 1..31` ascending and stops every matching `(entity, loop)` voice once the running count exceeds 2 (`engine_audio.c:350-364`), then `Audio_Play` reuses the lowest free (freed) slot. Exactly retail's "keep two lowest matching channel indices + allocate new" (decomp 107996–108002). No oldest-play selection remains. |
| F2 | MEDIUM | **FIXED** | Test loads `spath[0..3]` handles after the four plays and asserts `seen[0] && seen[1] && !seen[2] && seen[3]` (`engine_audio_realtest.c:146-177`): sounds 0/1 (lowest slots) and new sound 3 survive, sound 2 (channel 3) stopped. Production path (real pool/mixer/pack), can fail, cleans up. |
| F3 | LOW | **FIXED** | `EngineAudio_Update` now early-returns unless `g_last_refresh < 0 || now - last >= 0.1`, then runs `Audio_Update()` (reap) + dead-emitter sweep + `RefreshPositions` under one gate (`engine_audio.c:196-224`). No per-frame reap. `Audio_Update()` has exactly one production caller. |
| F4 | LOW | **FIXED** | "oldest" wording removed; cap comment now states index-order, 3rd-and-later (`engine_audio.c:345-349`) and the header repeats it (`engine_audio.h:41-44`). |
| F5 | LOW (latent) | **PARTIALLY FIXED** | `g_voice_handle` + `Audio_VoiceSound(v) != g_voice_handle[v]` detects external reuse and clears the map without stopping the new owner (`engine_audio.c:210-217`). Residual: reuse by the *same* handle is not detected, and the check only runs at 10 Hz, so within one tick the cap/dedup can still misattribute a reused slot. No production external `Audio_Play`/`Audio_StopSound` caller exists, so latent only. |
| F6 | INFO | **FIXED** | `g_voice_seq` / `g_voice_seq_next` removed; no references remain (`grep` clean). |
| F7 | INFO | **OPEN (accepted)** | `snd_pow` still hardcodes `AUDIO_SND_POW_DEFAULT`; documented only at the `audio.h` layer. |
| F8 | INFO | **RESOLVED, with deviation (see F9)** | Dead emitter's provider voice now `Audio_Stop(v)` + `clear_voice_map(v)` at the 10 Hz sweep (`engine_audio.c:218-221`). Correct order (stop then clear), guarded by the reuse check. |

### New / residual findings from re-verification

**F9 — LOW — dead-emitter stop contradicts §6's "freezes, does not stop", and
the header calls it "matching SND_Update".** audio §6: "A sound whose emitter
loses that bit **freezes at its last position rather than stopping**." The port
maps `!Entity_IsLive` (which also covers pool-NULL, see F11) to an outright
`Audio_Stop` for **all** provider voices, looped and non-looped. This is a
defensible engineering choice (avoids stale-position loop audio and slot reuse),
but it is a deviation from the documented retail behaviour, not a match.
`engine_audio.h:45-46` ("Voices are reaped and re-positioned together at 10 Hz,
matching SND_Update; a destroyed emitter's looped channels are stopped there")
overstates the second clause. Verify/relabel as a disclosed port decision.

**F10 — LOW — the new 10 Hz Update paths have no test coverage.** No test calls
`EngineAudio_Update`. The refresh test calls `EngineAudio_RefreshPositions`
directly, so the gate, the moved `Audio_Update` reap, the dead-emitter stop (F8),
and the external-reuse detection (F5) are all unexercised. They can regress
silently. (The cap test is covered and correct.)

**F11 — LOW/edge — NULL pool now stops all active provider voices.** The
dead-emitter branch tests `g_pool == NULL || !Entity_IsLive(...)`. During a
scene/pool teardown that sets the pool NULL, the next 10 Hz tick will `Audio_Stop`
every active provider voice, although `engine_audio.h:59-61` only promises that
NULL makes *positive/restart events* no-ops. Usually followed by `Shutdown`, so
low risk; consider skipping (freeze) on NULL and only stopping on a non-NULL
dead entity.

### Re-verification checks passed
- Cap cannot evict the new voice: the stop sweep runs before `Audio_Play`; the
  new voice is not counted.
- Dedup still precedes the cap and returns before any stop; dedup is skipped on
  the negative/restart path, matching retail.
- Cap keys on entity + stored loop flag; different loop flags remain independent
  (3 each); count/stop uses ascending engine-voice index, matching retail.
- 10 Hz reap now matches retail's whole-`SND_Update` cadence; dedup correctly
  continues to see a finished non-looping voice as allocated until the tick.
- `clear_voice_map` clears entity/sound/priority/loop/handle together on every
  stop, eviction, reap, and dead-emitter path; Init/Shutdown reset consistently.
- `Audio_SetVoiceAt` still clamps `[-10000, 0]` / `±1000` and rejects inactive
  voices; refresh pre-checks liveness and active state, so no PAL call on a dead
  voice.
- Test literals still correct: d=100, priority 5 → `-119` (trunc toward zero);
  pan at `(0,100)`, yaw 0 → `0`; survivor set 0,1,3 matches retail index order.

### Re-run command results (exact)
```
make -C /mnt/nas/Development/Take_No_Prisoners/src/engine
  → "Nothing to be done for 'all'."  exit 0

make -C /mnt/nas/Development/Take_No_Prisoners/src/engine/audio/tests test \
     VPK=/mnt/nas/Development/Take_No_Prisoners/TC/TNP.VPK
  → fake 81 checks, 0 failures
  → audio_vpk_test 18 checks, 0 failures
  → engine_audio_realtest 56 checks, 0 failures
  → total 155 checks, 0 failures; exit 0

make -C /mnt/nas/Development/Take_No_Prisoners/src/engine boundary
  → "engine-object undefined symbols:" / "PAL boundary OK"  exit 0
```

---

## F9/F11 re-verification

**Re-verifier:** adversarial read-only pass, `litellm/deepseek-v4.1-flash`,
2026-12-04. Scope: `EngineAudio_Update`/`EngineAudio_RefreshPositions`,
`engine_audio.h` NOT MODELLED block, new freeze test.

**Final verdict: F9/F11 CLOSED (fixed); F5 unchanged (latent); F10 remains LOW.**

- **F9 — CLOSED.** The dead-emitter stop block is gone. `EngineAudio_Update`
  (`engine_audio.c:196-222`) now only reaps finished/externally-reused voices and
  calls `EngineAudio_RefreshPositions`. `RefreshPositions` skips non-live emitters
  (`engine_audio.c:178-179`), leaving the last volume/pan in place. Header
  (`engine_audio.h:45-47`) now says "A destroyed emitter's channel FREEZES at its
  last volume/pan (audio §6); the refresh skips it rather than stopping it" — no
  longer claims Update matches a stop behavior. Correct.
- **F11 — CLOSED.** `g_pool == NULL` only makes `RefreshPositions` skip
  (line 178); no stop path exists, so NULL no longer silences active voices.
- **F5 — UNCHANGED / latent.** `Audio_VoiceSound(v) != g_voice_handle[v]`
  (`engine_audio.c:216`) still detects external reuse and clears the map without
  stopping the new owner. Same-handle reuse remains undetectable, and detection
  still only runs at the 10 Hz tick. No production external caller; documented
  latent status stands.
- **Freeze test — real and production-path.** `engine_audio_realtest.c:217-232`:
  spawns an emitter, plays sound 0, records `cb0`/`pan0`, `Entity_Destroy`, calls
  the production `EngineAudio_RefreshPositions`, asserts cb/pan unchanged, then
  `stop(-1)` asserts the channel clears (`Audio_ActiveVoices()==0`). It can fail:
  removing the liveness skip would recompute from a freed/zeroed entity and break
  the cb/pan assertion; the explicit-stop check also guards clearing. It does
  **not** invoke `EngineAudio_Update`, so the "Update does not stop" half is
  code-inspected, not directly asserted — consistent with F10.
- **F10 — remains LOW.** No test drives `EngineAudio_Update`, so the 10 Hz
  gate + `Audio_Update` reap path still has no dedicated test. Freeze test covers
  the refresh skip only. Accept as LOW on the live-run/no-crash evidence.
- **Nit (non-blocking):** `engine_audio.h:77-79` reads "Reap finished voices …
  Called once per frame … the positional refresh runs at 10 Hz inside", which can
  imply reaping is per-frame. The `.c` comment (`:201-205`) is explicit that the
  whole block is once-per-10 Hz; tighten the header if touched again.

**Re-run (exact):**
```
make -C /mnt/nas/Development/Take_No_Prisoners/src/engine
  → "Nothing to be done for 'all'."  exit 0

make -C .../src/engine/audio/tests test VPK=.../TC/TNP.VPK
  → fake 81 checks, 0 failures
  → audio_vpk_test 18 checks, 0 failures
  → engine_audio_realtest 60 checks, 0 failures (freeze test: 4 checks)
  → total 159 checks, 0 failures; exit 0

make -C .../src/engine boundary
  → "engine-object undefined symbols:" / "PAL boundary OK"  exit 0
```

## Coordinator correction (2026-12-05)

`AUDIO_SND_POW_DEFAULT` is now **1.04f**, bit-exact with the pinned `0x3f851eb8` (the prior `1.039437f` was a decimal-conversion slip). The d=100, priority-5 literal in this note is therefore **-120** (not -119); the current realtest uses -120. See `audio-sndpow.md`.
