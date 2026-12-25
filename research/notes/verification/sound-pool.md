# Sound pool verification (N3DS effects)

Reviewed by: deepseek-v4.1-flash (litellm/deepseek-v4.1-flash), adversarial verifier.
Scope: `evidence/change.diff` — `pal_n3ds_audio.c`, `audio.c`, `pal.h`, desktop/fake stubs.
No builds run.

## Findings

### 1. HIGH — Voice clamp disables the engine's priority preemption
`src/engine/audio/engine_audio.c:309` (with `src/engine/audio/audio.c:364`, `src/pal/n3ds/pal_n3ds_audio.c:266`)
`make_room()` returns immediately while `Audio_ActiveVoices() < AUDIO_MAX_VOICES` (31). On N3DS `aud.maxVoices` is clamped to `PAL_Audio_Voices()` = 20, and `Audio_ActiveVoices()` counts only 1..maxVoices, so the count can never reach 31 and `make_room()` never preempts. A full 20-voice pool now makes `Audio_Play` return `AUDIO_ERR_NOVOICE` (`audio.c:443-446`) and `sound_event` silently drops the new sound (`engine_audio.c:469-482`) instead of stopping a low-priority/background voice. This defeats the stated purpose of adding `PAL_Audio_Voices()` ("so that its rule which one gives way decides").
Failing case: 20 active effects on Old 3DS, a 21st high-priority sound plays; `Audio_ActiveVoices()==20 < 31`, `make_room` does nothing, `Audio_Play` returns NOVOICE, sound is lost, and no background voice is evicted.
Fix: have `make_room()` use the real limit (e.g. `Audio_MaxVoices()`/`PAL_Audio_Voices()`) for both the early-out and the scan bound; add a fake-PAL test with `g_voices = 20`.

### 2. MEDIUM — Pool exhaustion / fragmentation refuses effects while channels are free
`src/pal/n3ds/pal_n3ds_audio.c:169-202`, `:315`, `:281`
The pool is 1 MiB and only `silent()` slots can be evicted. Playing loops can never be evicted, so they pin regions. (a) Channel exhaustion is not the limit: 7 loops of the largest clip (133 KB) occupy ~931 KB with ~117 KB left; any further 133 KB effect fails `place()` forever even though 13 of 20 effect channels are free (`a.refused++`). (b) Fragmentation: a loop in the middle splits the pool; e.g. loops at 0 and ~750 KB plus a freed 200 KB gap between them: a 250 KB effect finds neither gap (200 KB, ~160 KB) and fails despite ~365 KB free; evicting all silent slots cannot coalesce across a playing loop.
Failing case: two long-lived looping effects with a silent one-shot between them; stop the one-shot, then play a clip larger than either hole but smaller than the total free space — `place()` evicts every silent slot, returns 0, and the effect is refused permanently.
Fix: place from the tail / best-fit, and allow relocation (settled memmove) of silent placed slots to coalesce free space; at minimum document and surface a distinct "pool full" result rather than folding it into `a.refused`/NOINSTANCE.

### 3. MEDIUM — Global 10 ms `settle()` stalls the game thread, even when overwriting unrelated memory
`src/pal/n3ds/pal_n3ds_audio.c:145-149`, `:183`, `:160-166`, `:212-213`
`settle()` waits until `now - a.hushed >= 10 ms`, and `place()` calls it on every gap placement. `a.hushed` is a single global time updated by `out()` from whichever slot was just released, not the region about to be overwritten. `let_go()` (FreeSound or LoadSound of a playing/recently stopped slot) updates `a.hushed` immediately, so the very next placement anywhere in the pool sleeps up to 10 ms (five 2 ms `svcSleepThread`s, which commonly overshoot on Old 3DS).
Failing case: sound A at offset 900 KB is freed at T via `PAL_Audio_FreeSound`; at T+1 ms a small sound is placed into an old gap at offset 0; `settle()` waits ~9 ms although A's region is untouched. Also fires after every stop-then-evict and every reload of a playing slot; at 60 Hz one 10 ms stall is ~0.6 of a frame, on the game thread.
Fix: track a "safe to overwrite until" tick per region, or record the range(s) of recently stopped/evicted slots and only settle when `[from, from+len)` overlaps one; skip `settle()` when the gap is disjoint. (The wait itself is needed only for the first frame after `ndspChnWaveBufClear`, not every placement in the window.)

### 4. MEDIUM (robustness/correctness) — Loop eviction relies on NDSP never reporting DONE for a looping wavebuf
`src/pal/n3ds/pal_n3ds_audio.c:124-133`, `:151-158`
`silent()`/`heard()` treat a voice as finished solely when `effect[c].status == NDSP_WBUF_DONE`. A looping voice is protected only by the assumption that the DSP never sets DONE on a looping buffer while it wraps. If it does (or a looping buffer is marked DONE at end of the first pass), `silent()` returns true, `place()` evicts the slot, and the chip continues reading the overwritten pool memory: audible corruption of the live loop, not just a missed stop.
Failing case: one looping effect in a full pool; DSP marks its wavebuf DONE after one pass; next `PAL_Audio_Play` treats it as silent, evicts it, and copies the new clip over its samples while the loop keeps playing.
Fix: in `heard()` (or `silent()`), treat `a.effect[c].looping` as still playing until the voice is cleared (`quiet` zeroes `v->channel`); add the check explicitly instead of depending on frame-loop semantics.

### 5. LOW — Play failure reason is lost; engine reports "all instances busy"
`src/engine/audio/audio.c:449-450`, `:471`; `src/pal/n3ds/pal_n3ds_audio.c:315`
`PAL_Audio_Play` returns `PAL_ERROR` for no free channel, all instances busy, and pool placement failure; `Audio_Play` maps all to `AUDIO_ERR_NOINSTANCE` ("all instances busy", `audio.c:633`), and `sound_event` drops the sound. Pool exhaustion therefore looks like a per-sound instance clash, misleading callers/logs and preventing a pool-aware fallback (e.g. retrying a smaller sound).
Fix: add a PAL result or out-param for "no pool space" and map it separately; at least do not count engine-level drops as instance-busy.

### 6. LOW — Init failure path calls `linearFree(NULL)`
`src/pal/n3ds/pal_n3ds_audio.c:229-232`
If `linearAlloc(POOL)` fails (`a.pool == NULL`), the cleanup calls `linearFree(a.pool)` unconditionally; `free(NULL)` is defined, `linearFree(NULL)` is not guaranteed to be by libctru. Also `linearAlloc` is attempted even when `calloc` already failed.
Failing case: linear heap exhausted; `a.pool == NULL`; recovery path crashes instead of returning `PAL_ERROR` cleanly.
Fix: `if (a.pool != NULL) linearFree(a.pool);` and skip the allocation when `a.slot == NULL`.

### 7. LOW — Stale/inaccurate voice documentation
`src/pal/n3ds/pal_n3ds_audio.c:31`, `src/pal/pal.h:386`
The comment still says "the engine itself has 31 voices", and `PAL_Audio_Voices()` is documented as "how many effects this machine can play at once" while N3DS returns 20, not 21: the engine's reserved voice 0 consumes the 21st hardware channel (`Audio_PlayPlain`). Callers relying on the header's wording would under-count total channels. Fix the comment to state `total effect channels = PAL_Audio_Voices() + 1` and that voice 0 takes the last one.

## Checked and not found broken

- Gap search / alignment: every `at` stays 32-byte aligned; `from = (to + len + 31) & ~31` cannot exceed `POOL` (POOL is a multiple of 32), so `to - from` never wraps unsigned and gaps never overlap. `len` is capped at `0xfffff < POOL`.
- `order[]`: sorted by `at` invariant holds; max `placed` is 450 and insertion only happens for a slot not already in `order`, so `placed <= 449` on insert; the 0-length `memmove` at the tail forms only one-past-end pointers.
- Reload under the same slot number: `let_go()` stops all instances, removes from `order`, records `stopped`, and `memset`s the slot; the next `place()` re-copies under `settle()`.
- Explicit loop stop/eviction through `quiet()`/`let_go()` works; natural DONE is safe (no chip read remains).
- `Shutdown` clears channels 3..23, sleeps 10 ms, then frees pool/heap, and `dsp_down()` respects music/movie/track holders; `Init` resets `placed/moved/refused`, `used`, and allocates fresh slot/pool.
- `PAL_Audio_Voices()` arithmetic is correct for N3DS: 20 engine voices (1..20) + voice 0 = 21 hardware channels = `CHANNELS`; the bug is the consumer in finding 1.

Verdict: NOT READY — fix finding 1 (voice-count consumer) before merge; findings 2-4 should be addressed or explicitly accepted with a rationale.

## Resolution (after the review)

| | |
|---|---|
| 1 | Fixed: the rule which sound gives way counts to the machine's number of voices; tested with 20 |
| 2 | Accepted: it takes several of the largest effects as loops at the same time. The game's log counts what was refused |
| 3 | Accepted: at most 10 ms, and only when something that was stopped within the last 10 ms has just lost its place |
| 4 | Fixed: a loop is never taken for finished |
| 5 | Accepted |
| 6 | Not so: libctru looks the address up and finds nothing for NULL |
| 7 | Fixed |
