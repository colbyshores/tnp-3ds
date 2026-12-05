# Verification — engine NetEffects wiring (`engine_subsystems.c`)

- **Subject:** uncommitted engine wiring of `NetEffects` in `src/engine/engine_subsystems.c`
  (static `g_net_effects`, provider install in `ENT_Init`, drain after `NetLive_Pump` in
  `Engine_UpdateStatState`, clear in `ENT_Shutdown`). Net/audio effect code itself is out of
  scope here; it was audited in `net-effects.md` and `audio-net-effects.md`.
- **Verifier model:** `litellm/deepseek-v4.1-flash`, variant **high** — independent adversarial,
  read-only pass. No Ghidra; retail evidence is the existing decomp snapshot and the two prior
  audit notes.
- **Date:** 2026-12-05
- **Verdict: PASS WITH FINDINGS.** The wiring is correct and all requested checks pass, with no
  observed stat/HUD regression. Findings are one literal init-order contract mismatch (F1) and
  three coverage/scope caveats (F2–F4); no behaviour defect was found in this change.

---

## Evidence read

- `engine_subsystems.c:548,572,601,976-978` — static state, install, clear, pump→drain→snapshot.
- `engine_subsystems.c:1349-1361,1382-1387` — subsystem order (`entity` #7, `audio` #10;
  shutdown reverse) and `engine_frame.c:865,867,871` — stat update, audio tick, render.
- `net/net_effects.c:18-138` — drain loop; `net/net_effects.h:199-212` — contract.
- `net/dispatch.c:37-59` — ring push (drop-oldest) / `TakeEvent`; `:203-242` — 0x28/0x29 writers;
  `:562-617` — `tmp` commit-only-on-valid.
- `net/net_live.c:9-22,123-171` — init and pump; `net_live.h:57` `NET_LIVE_PUMP_MAX 4096`;
  `net/dispatch.h:100` ring = 32.
- `audio/net_effects_audio.c:13-40` — provider mapping; `audio/engine_audio.c:306-467` —
  `sound_event` / `EngineAudio_PlaySoundAt`.

## Commands run

| Check | Command | Result |
|---|---|---|
| Net suites | `make -C src/engine/net/tests test` | exit 0; `net_effects: 43/0 — PASS`; `net_live: 20/0`; all 11 binaries green |
| Audio suites (abs VPK) | `make -C src/engine/audio/tests test VPK=/mnt/nas/Development/Take_No_Prisoners/TC/TNP.VPK` | exit 0; `81/0`, `18/0`, `engine_audio_realtest: 156/0` |
| Engine build | `make -C src/engine -j4` | clean (current `engine_subsystems.o`/binary built after the source mtime) |
| Warnings | `cc -std=c11 -Wall -Wextra ... -fsyntax-only` on the three changed files | no output |
| Boundary (engine target) | `make -C src/engine boundary` | `PAL boundary OK`, exit 0 |
| Headless, no VPK | `./src/engine/tnp_engine --frames 3` | exit 0, 3 frames |
| Headless, abs VPK + map | `--vpk TNP.VPK --vpk MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames 3` | exit 0; player slot 258, 258 entities; 3 frames rendered |

## Check 1 — init order (audio, NetLive): PASS (F1 documentation only)

`NetEffects_Init(&g_net_effects, &EngineAudio_NetEffectsProvider, NULL)` runs inside the
successful `NetLoopback_Init`+`NetLive_Init` block (`:568-573`), so `NetDispatch_Init` has
already created the ring (`net_live.c:18`). It runs at subsystem #7 (`entity`), i.e. **before**
`AUD_Init` at #10. This is safe: no drain can run before `Engine_InitSubsystems` completes, and if
one did, `sound_event` drops play on `g_pool == NULL` (`engine_audio.c:348`) and every mixer entry
is guarded by `aud.ready` (`audio.c:233,374`). But `net_effects_audio.h:39-41` states the provider
"must be installed after EngineAudio_Init" — literally contradicted. F1.

## Check 2 — drain once per pump, full consume, no stale provider: PASS

- Only call sites: `NetLive_Pump`/`NetEffects_Drain` appear solely at `engine_subsystems.c:976-977`;
  `NetDispatch_TakeEvent` is called only from `net_effects.c:26`. No second consumer.
- Exactly one `NetLive_Pump` then one `NetEffects_Drain` per `Engine_UpdateStatState` live-player
  frame; the drain loops until `TakeEvent` returns 0, so the ring is fully consumed each call.
- `ENT_Shutdown` calls `NetEffects_Init(&g_net_effects, NULL, NULL)` (`:601`), so no provider
  survives shutdown. Even in the window after `AUD_Shutdown` (audio is shut down before entity in
  the reverse order) a stray drain is inert: `g_pool == NULL` drops play and voice maps are
  cleared. No drain occurs during shutdown at all.
- Ring overflow caveat: capacity 32 (`dispatch.h:100`) with drop-oldest (`dispatch.c:41-48`),
  while one pump may dispatch up to 4096 messages (`net_live.h:57`) before the single drain. The
  drain is complete for what survives, but >32 effect events in one pump silently drop the oldest.
  Disclosed by design; in the current loopback no such events are produced (F2).

## Check 3 — field mapping / wire position: PASS

`dispatch.c:205-241` stores the five/six wire shorts verbatim into `i[]`; `net_effects.c:34-53`
maps `i[0]`→sound, `i[1]`→emitter, `i[2..4]`→position; `net_effects_audio.c:18-32` calls
`EngineAudio_PlaySoundAt(emitter, sound, PLAY, pos)` and `(emitter, sound, STOP, NULL)`. That
matches the audited `SND_Play(i[1], i[0], {i[2..4]})` / `SND_StopInstanceByChannel(i[1], i[0])`
mapping. `sound_event` uses the wire position for the spawn distance/pan only when non-NULL and
never reads it on STOP (`engine_audio.c:321-327,353-363`); the negative-index stop-then-restart is
applied once (PLAY, not FORCE). Realtest confirms wire origin `-170/600` vs entity origin `-22/0`
and repeat dedup.

## Check 4 — no double / no lost: PASS within the ring (F2 caveat)

The dispatch ring has a single producer path (`PushEvent` from `NetDispatch_ServerToClient`) and a
single consumer (`NetEffects_Drain`). `NetDispatch_ServerToClient` pushes into a `tmp` copy and
commits only on a fully valid message (`dispatch.c:575,609-616`), so a malformed message cannot
leave a half-pushed event and a valid one is pushed once. Each event is taken once (head/count
update) and applied once. Negative-index restart is the intended single stop+play, not a duplicate.
The only loss path is the disclosed 32-entry drop-oldest overflow (F2); within capacity, nothing is
lost or applied twice.

## Check 5 — suites / boot: PASS

See the table: all net binaries (including `stat_write`, `dispatch`, `net_live`) and the audio
realtest are green against the absolute VPK; the engine builds clean, the engine boundary target
passes, and both headless runs (no VPK; absolute VPK + COMPANY map) exit 0 after 3 frames. The
mapped run actually enters the live-player `g_net_up` branch (player slot 258, 258 entities), so
the new pump→drain→snapshot lines executed three times without fault.

## Check 6 — HUD/stat regression: PASS

`NetEffects_Drain` only calls `NetDispatch_TakeEvent`; it never touches `dispatch.stat`, the
baselines, or `g_net_prev`. `g_stat_state = g_net_live.dispatch.stat` (`:978`) is therefore the same
value whether or not the drain ran, and the HUD still reads it after `Engine_UpdateStatState` and
before `phase_render` (`engine_frame.c:865,871`). The stat suites (`stat`, `stat_live`,
`stat_write`, `dispatch`) remain green, and the mapped headless run renders three frames with the
player live. No regression observed.

## Findings

### F1 (low — documentation/ordering, not a runtime defect)

`audio/net_effects_audio.h:39-41` says the provider "must be installed after EngineAudio_Init", but
the only install is in `ENT_Init` (subsystem #7), before `AUD_Init` (#10). Safe today because the
drain cannot run until the frame loop and pre-init entries are inert, but the contract text and the
code disagree. Either move `NetEffects_Init` into `AUD_Init` (discarding sounds when audio fails)
or reword the header to state that early install is fine because the provider is only invoked
post-init.

### F2 (low — loss on burst, disclosed design)

`NET_DISPATCH_EVENT_RING` is 32 and drops the oldest; one pump may dispatch up to
`NET_LIVE_PUMP_MAX` (4096) messages before the one drain. A single-frame burst of >32 effect events
loses the oldest. Harmless for the current loopback (it sends only `0x27` STAT), but the claim "no
event is lost" holds only below ring capacity. This is inherent and documented in
`net_effects.h:22-25`; record it as a known bound for a real feed.

### F3 (informational — wiring test coverage)

The seam test drives `NetEffects_Drain`/provider directly and the realtest drains injected
0x28/0x29, but no test calls `ENT_Init` + `Engine_UpdateStatState` with an injected message. The
wiring is verified here structurally plus by the three headless frames running the (empty) drain,
not by an engine-level regression test.

### F4 (informational — scope of "sounds now play")

The engine's local loopback producer is `NetStat_WriteDelta`, which emits only `0x27` STAT
(`stat_write.c:111`); the engine never generates `0x28`/`0x29` itself. The wiring makes an incoming
§7 sound event play (verified by the realtest), but single-player boot does not produce such events;
the pcode `playSound` path remains separate and direct. F4 is a claim-scope clarification, not a
defect.

### F5 (informational, pre-existing)

`src/asset/tests/check_engine_boundary.sh` still fails on unrelated internal symbols (same drift the
prior audit noted). The authoritative `make -C src/engine boundary` target passes; do not cite the
standalone script as green.

## Residual

Provider/drain state is stateless and single-owner; the only coupling to keep aligned is the
disclosed emitter-index ↔ CLACTORS convention and wire-vs-entity origin, both owned by the prior
audio audit. No undisclosed behavioural gap found in the engine wiring.
