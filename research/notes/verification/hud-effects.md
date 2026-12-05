# Verification — HUD non-sound effects + combined NetEffects provider

- **Subject:** the uncommitted HUD lane (`src/engine/hud/hud_effects.h/.c`,
  `src/engine/hud/tests/hud_effects_test.c`, tests `Makefile`) and the
  `engine_subsystems.c` change that combines it with the audio provider in
  `AUD_Init`. The pre-existing audio/net effects implementations are out of scope;
  they were audited in `net-effects.md` and `audio-net-effects.md`.
- **Verifier model:** `litellm/deepseek-v4.1-flash`, variant **high** — independent,
  adversarial, read-only pass. No Ghidra. Retail evidence is the read-only snapshot
  `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`. Build artifacts only; no
  tracked file was modified and no other note was written.
- **Date:** 2026-12-05
- **Verdict: PASS WITH FINDINGS.** All requested checks pass and the routing /
  capacity / provider logic matches the pinned retail arms. Findings F1–F4 are one
  documentation/contract mismatch, one forward-looking lifecycle gap, one
  undisclosed read-side seam, and one coverage gap; no behaviour defect was found.

---

## Evidence read

- `hud_effects.h:11-46` — pin/seam claims; `:47-52` — remaining slots NULL.
- `hud_effects.c:38,71,103,136,157,193,201,213` — rings, router, reset, store,
  provider table.
- `engine_subsystems.c:977` — sole drain; `:1068-1097` — `AUD_Init` combination,
  `EngineAudio_Init` failure return, `AUD_Shutdown` clear.
- `engine_subsystems.c:398` + `engine_main.c:734,774` — every `Map_Load` caller
  (boot `MAP_Init`; two dump tools). No runtime changelevel path anywhere in `src`.
- `net/net_effects.h/.c` — provider contract and drain; `net/dispatch.c:501,554` —
  TRANSITION/CANCELTRANS store-only disclosure; `:358-359` — transition table not ported.
- `audio/net_effects_audio.h:39-41` — "must be installed after `EngineAudio_Init`".
- `audio/engine_audio.c:184-200,273-297,348` — init/failure state, stop helpers,
  play-time `g_pool == NULL` drop; `audio/audio.c:414-418` — `Audio_Stop` readiness guard.
- `hud/tests/hud_effects_test.c` — 27 runtime checks (the 28th `check(` token is the
  helper definition).

Retail decomp: TEXT `tnp_decompiled.c:23838-23851`; TRANSITION `:23853-23884`;
NEWLEVEL `:23885+`; centerprint `FUN_00421150` (28591, 5 slots, `strncpy 0x17`);
chat `FUN_0041f340` (26900, `mod 0x32`, cap `0x1e`); alt `FUN_0041f400` (26940).

## Commands run

| Check | Command | Result |
|---|---|---|
| HUD suites | `make -C src/engine/hud/tests check` | exit 0; `hud_selftest PASSED (0 failures)`, `hud_player: 13/0`, `hud_effects: 27/0 — PASS` |
| Net suites | `make -C src/engine/net/tests test` | exit 0; 11 binaries green; `net_effects: 43/0 — PASS`, `net_live: 20/0` |
| Audio suites | `make -C src/engine/audio/tests test VPK=/mnt/nas/Development/Take_No_Prisoners/TC/TNP.VPK` | exit 0; `81/0`, `18/0`, `engine_audio_realtest: 156/0` |
| Changed-file compile | `make -C src/engine -B engine_subsystems.o hud/hud_effects.o` | exit 0; **no warnings** under `-Wall -Wextra` |
| Engine build | `make -C src/engine -j4` | relinked `tnp_engine` after the forced objects |
| Boundary | `make -C src/engine boundary` | `PAL boundary OK`, exit 0 (`Hud_` already allowlisted) |
| Headless, no data | `./src/engine/tnp_engine --frames 3` | exit 0; 3 frames; `AUD: mixer up ... entity sound provider wired` |
| Headless, VPK + map | `--vpk TNP.VPK --vpk MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames 3` | exit 0; 3 frames; `drawn=5266 textured=5266`, 2 packs released |

## Check 1 — TEXT routing: PASS (pinned)

Retail reads time/flags/channel/text and dispatches `1 -> centerprint+chat`,
`2 -> centerprint+alt`, `4 -> chat`, else `-> centerprint`. `Hud_Effects_RouteText`
(`hud_effects.c:136-155`) is a literal switch on the same values, and
`NET_TEXT_CHANNEL_*` are the wire constants. Channel 0 and unknown values both take
the default arm. Null text is routed as `""` (`fx_copy`), matching the test expectation.
The 27 HUD checks cover all four arms and the else arm.

## Check 2 — capacities, caps, overflow: PASS

- Centerprint: 5 slots, 23-byte cap (`hud_effects.c:38-68`). Chat: 50 slots,
  30-byte cap (`:71-101`). Copies are bounded and explicitly NUL-terminated, so the
  stored strings are never over-read.
- Full rings overwrite the oldest and advance the head; the exposed index order stays
  oldest→newest. Tests verify count==5/50 after overflow, oldest survivor is the 3rd
  pushed, newest is the last pushed, and `strlen == cap` with a NUL at the cap.
- `time`/`flags` are stored verbatim. Retail's per-frame centerprint expiry tick is
  **not** ported, and the header says so (`hud_effects.h:23-26`): the ring is pure
  drop-oldest until a slot would expire. That is a disclosed seam, not invented
  behaviour, and no consumer depends on expiry today.

## Check 3 — ALT seam: PASS (disclosed)

Retail `FUN_0041f400` is a chunked 50×31-byte ring with write/read cursors; the
module deliberately does not recreate it. Channel 2 fires the pinned centerprint and
records `count`, last raw text (bounded at the disclosed 256-byte port cap), and flags
(`hud_effects.c:103-117`). The header labels it unpinned (`hud_effects.h:28-35`), and
the test asserts only the recorded seam, not a fabricated ring. No invented retail
values.

## Check 4 — TRANSITION / NEWLEVEL store-only: PASS, with lifecycle caveat (F2)

Retail TRANSITION copies the map and calls `CL_EndTransition(1)`; NEWLEVEL calls the
map-load path and posts a `0x44/0x4d` reply. The port stores map/args and sets a
`has_*` flag (`hud_effects.c:193-211`). This is correct for the current port: the only
`Map_Load` callers are boot `MAP_Init` (`engine_subsystems.c:398`) and the two dump
tools (`engine_main.c:734,774`); there is no runtime changelevel entry, so there is
nothing to invoke and no peer to answer. `dispatch.c` independently discloses the same
omission. F2: `Hud_Effects_Reset` has **no non-test call site**, so the rings/flags
persist for the whole process. Inert today (one boot, no reload), but a future
changelevel lane must call Reset or its "has" flags will stay set.

## Check 5 — provider combination: PASS

`AUD_Init` copies `EngineAudio_NetEffectsProvider` first, then replaces only
`text`/`transition`/`newlevel` (`engine_subsystems.c:1079-1083`). Sound callbacks are
therefore preserved and every other slot stays NULL exactly as the audio provider
left it. The combined provider is installed once, before the audio-failure return, and
is invoked by the sole drain at `:977`. `AUD_Shutdown` clears it (`:1096`).
The headless no-mixer boot still runs 3 frames and exits 0; the test suite separately
proves the audio-shaped provider still consumes sound events after the HUD slots are
added.

F1 (documentation/contract): the early install literally contradicts
`audio/net_effects_audio.h:39-41` ("must be installed after `EngineAudio_Init`"). It is
safe: no drain can run before init completes, and on init failure the voice maps are
already `-1`, `g_pool` is NULL, stop helpers match nothing, play drops at the NULL pool,
and `Audio_*` entries are readiness-guarded. But the contract comment should be
reworded (or install moved after the success branch with a second `NetEffects_Init`) so
the invariant is stated truthfully.

## Check 6 — test coverage: PASS, with one gap (F4)

The HUD suite is genuinely discriminating: it tests routing per arm, both caps and
NUL termination, both overflow/drop-oldest orders, store-only transition/newlevel, the
provider slot layout, and reset. F4: no test asserts the **actual combined**
`g_fx_provider` after the copy in `AUD_Init` (sound slots non-NULL *and* HUD slots
wired); coverage is split across the audio/net suites and the HUD layout test, with the
combination verified only by inspection. A three-line assertion (or injecting a
SOUND_START through the engine's loopback) would lock it against a future clobber.

F3 (scope): the chat ring's retail read cursor / 18-entry display window is not
modelled, and unlike centerprint expiry it is not called out in the header. Consequences
are nil while nothing draws the ring, but it should be listed next to the ALT seam so a
future HUD-draw lane does not assume the stored 50-slot order is the retail read order.

## Findings summary

| ID | Severity | Finding |
|---|---|---|
| F1 | minor / doc | Provider installed before `EngineAudio_Init`, contradicting the audio provider header; behaviour verified inert on failure. |
| F2 | minor / lifecycle | `Hud_Effects_Reset` is never called outside tests; HUD store/flags persist until process exit. Inert without a changelevel path; wire it before adding one. |
| F3 | minor / scope | Chat read cursor / 18-entry window is a storage-only seam and is not disclosed in the header (centerprint expiry is). |
| F4 | minor / coverage | No test exercises the combined engine provider; only the two halves and code inspection. |

## Verdict

**PASS WITH FINDINGS.** TEXT routing, ring capacities/caps/drop-oldest, the disclosed
ALT seam, the store-only TRANSITION/NEWLEVEL decision, and the audio+HUD provider
combination are correct for the current port. Every requested suite, the engine build,
the boundary check, and both headless runs pass. No behaviour defect was found; the
findings are documentation, lifecycle-forward, and coverage items.

---

## Re-audit — HEAD 3fb15e0 (2026-12-05)

- **Scope:** confirm the F1–F4 fixes only, re-check provider combination / drain
  cardinality, and rerun the requested suites. Read-only except this note.
- **Verifier model:** `litellm/deepseek-v4.1-flash`, variant **high** (same model;
  re-audit against the committed fixes, not a fresh drafter).
- **Verdict: PASS.** All four findings are resolved. No slot clobber and no
  double drain were found.

### F1 — resolved

`audio/net_effects_audio.h:39-42` no longer requires installation after
`EngineAudio_Init`; it now states that installing the combined provider before
`EngineAudio_Init` is safe, because no drain runs before init completes and the
audio slots are readiness-guarded when there is no mixer. This matches
`AUD_Init` (`engine_subsystems.c:1079-1083`), which combines and installs before
`EngineAudio_Init`. Behavioural safety was already established in the original
audit: init clears the voice maps to `-1`, `g_pool` is NULL on a failed/no mixer,
stop helpers then match nothing, play drops at the NULL pool, and `Audio_*` entries
are guarded by `aud.ready`.

### F2 — resolved

`AUD_Shutdown` now calls `Hud_Effects_Reset()` (`engine_subsystems.c:1094`) after
clearing the NetEffects provider and before `EngineAudio_Shutdown`. The subsystem
table's reverse shutdown (`engine_subsystems.c:1374,1397-1401`) guarantees the call
on normal teardown, so rings, alt state, and the transition/newlevel store no longer
persist past the process.

### F3 — resolved

`hud_effects.h:51-55` now discloses the chat read-side seam: the read cursor /
18-entry display window is unmodelled, and the stored 50-slot order is not
necessarily the retail read order (same class as ALT). This matches the audit
finding and the storage-only implementation.

### F4 — resolved

`Hud_Effects_CombineProvider` (`hud_effects.c:157-167`) copies `base` (or zeros when
NULL) and replaces only `text` / `transition` / `newlevel`; `AUD_Init` uses it
(`engine_subsystems.c:1079`). `hud_effects_test.c:241-253` asserts a non-NULL base's
sound slots survive with the HUD slots installed, plus the NULL-base case. The suite
is now **29/0** (was 27/0).

### No clobber / no double drain

- Combination: the helper's `*out = base` copy preserves every base slot; only the
  three HUD-owned slots are overwritten. The test checks both sound pointers, the
  three HUD pointers, and a NULL non-sound slot.
- Drain: `NetEffects_Drain` has exactly one non-test call site
  (`engine_subsystems.c:977`), inside the `Engine_UpdateStatState` call made once per
  frame (`engine_frame.c:911`). `Hud_Effects_Reset` now has exactly one non-test call
  site (`engine_subsystems.c:1094`).

### Commands (re-run at HEAD 3fb15e0)

| Check | Command | Result |
|---|---|---|
| HUD | `make -C src/engine/hud/tests check` | `hud_selftest` PASSED; `hud_player 13/0`; `hud_effects 29/0 — PASS` |
| Net | `make -C src/engine/net/tests test` | 11 binaries green; `net_effects 43/0`, `net_live 20/0` |
| Audio | `make -C src/engine/audio/tests test VPK=.../TC/TNP.VPK` | `81/0`, `18/0`, `156/0` |
| Compile | `make -C src/engine -B engine_subsystems.o hud/hud_effects.o audio/net_effects_audio.o` | exit 0, **no warnings** (`-Wall -Wextra`) |
| Engine | `make -C src/engine -j4` | relinked `tnp_engine` |
| Boundary | `make -C src/engine boundary` | `PAL boundary OK` |
| Headless | `./src/engine/tnp_engine --frames 3` | exit 0; 3 frames; mixer-up log |
| Headless + map | `--vpk TNP.VPK --vpk MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames 3` | exit 0; 3 frames; `drawn=5266 textured=5266` |

Only this note was written. The pre-existing modification to
`research/notes/verification/camera-transport.md` was left untouched.
