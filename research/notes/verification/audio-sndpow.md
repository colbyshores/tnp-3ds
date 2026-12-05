# Verification — `snd_pow` audio seam

**Verifier:** independent adversarial pass (read-only)
**Model:** `litellm/deepseek-v4.1-flash` (standard adversarial verifier; not the drafter)
**Date:** 2026-12-04
**Scope (read-only):**
- `src/engine/audio/engine_audio.c` — `g_snd_pow`, setter/getter, `EngineAudio_Init`,
  spawn attenuation, 10 Hz refresh attenuation
- `src/engine/audio/engine_audio.h` — exponent contract, clamp bounds, NOT MODELLED
- `src/engine/audio/audio.h` — `AUDIO_SND_POW_DEFAULT`
- `src/engine/audio/audio.c` — `Audio_AttenuationCentibels`, `Audio_PlayAt` default path
- `src/engine/audio/tests/engine_audio_realtest.c` — new `snd_pow` block and refresh block
- `src/engine/engine_subsystems.c` — `con_cb_snd_pow`, `Console_AddVariable("snd_pow", …)`
- `src/engine/console/console.c` — `Console_AddVariable`, `Console_SetFloat`, float parser
- `research/notes/analysis/audio-subsystem.md` §3, §6, §11
- `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c` 107935–108090 (`SND_Play` cap branch only)
- `src/engine/entity/entity.h` — entity-pool flag word (negative control for the cap flag)

**Verdict: CHANGES REQUESTED — LOW severity.** The seam itself is correct: finite clamps,
non-finite rejection, init reset, cvar wiring, and both attenuation call sites all behave as
documented, and all tests pass. The blocking issue is narrower: the pinned retail default
`0x3f851eb8` is the float **1.04**, not the literal **1.039437** the port ships, and one
pre-existing test oracle (`-119`) plus two comments certify the wrong value. This is a
one-line constant correction plus coupled test/doc updates, not a redesign.

---

## Findings

### F1 — LOW (fidelity; must fix before "retail-accurate") — default constant does not match its own pinned bits
The authority cites `snd_pow` default as `1.039437` **and** `0x3f851eb8` (§6 line 298,
§11 line 544; `audio-audit.md` H18/S49; `names/audio.csv:2`). Those are not the same number.
IEEE-754 single-precision `0x3f851eb8` is exactly `1.0399999618530273` (`1.04f`); the literal
`1.039437f` is bit pattern `0x3f850c46`. The port ships the decimal:

- `src/engine/audio/audio.h:120` — `#define AUDIO_SND_POW_DEFAULT 1.039437f`
- `src/engine/audio/engine_audio.h:82` — repeats `(1.039437)`
- Live query confirms the wrong value: `snd_pow = 1.03944 [0.10, 4.00]`.

The hex is the direct disassembly immediate (`dis:0x47602a-0x476039`, per `audio-audit.md`);
the decimal is a derived conversion and is the likely error. `1.04f` is bit-exact
(`0x3f851eb8`). Impact is audibly tiny (the default exponent is 0.05% low: ≤1 centibel at
d=100, ≈6 centibels at d=1000), but it is a measurable fidelity divergence and it is
currently locked in by a test oracle (F2). Fix: change the constant to `1.04f`, update both
comments, and correct §6/§11/ledger decimal. If the coordinator wants certainty first, re-read
the four bytes at `0x47602a-0x476039` once — that single immediate settles decimal-vs-hex.

### F2 — LOW (wrong oracle, coupled to F1) — refresh test asserts `-119`, retail bits give `-120`
`engine_audio_realtest.c:187` asserts `d=100, priority 5 -> -119`. With the port's current
constant that is arithmetically right (`100^1.039437 ≈ 119.915 -> 119`). With the pinned
`0x3f851eb8` (`1.04`) it is `100^1.04 ≈ 120.226 -> 120`. So the test currently certifies the
wrong default and would fail the correct one. After F1, change this literal to `-120` (the
`d=20 -> -22` and `d=140 -> -170` literals are unchanged by the fix). Note this corrects the
"Literals are correct" claim in `audio-cap-refresh.md:161`, which computed with `1.039437`
without checking it against `0x3f851eb8`.

### F3 — LOW (test rigor) — NaN/INF "rejected (value unchanged)" cannot distinguish rejection from clamp-to-max
`engine_audio_realtest.c:236-241` sets `1e9f` (clamps to `MAX`) and then `NAN`/`INFINITY`,
asserting the value stays `MAX`. Because the preceding value is already `MAX`, an
implementation that assigned `MAX` to non-finite input (instead of rejecting it) would pass
identically. The setter is correct by inspection (`engine_audio.c:147-156`), so this is a
test-quality gap, not a code defect. Set a mid value (e.g. `2.0f`) before the NaN/INF probes
and assert it is retained, so "unchanged" is actually proven.

### F4 — INFO (docs) — header still describes the cvar as unbound/expected after the coordinator wired it
`engine_audio.h:58-59` says "no retail cvar is bound to it in this lane; the coordinator
wires the cvar", and `:101` says "the coordinator is expected to [bind]". The wiring now
exists (`engine_subsystems.c:948-950`), and the setter comment (`engine_audio.c:146`) already
uses present tense. The "in this lane" qualifier is technically defensible, but the future
tense reads as stale. No behavior impact. Also flag `engine_audio.h:82` as part of F1.

---

## Verified

- **Clamp semantics (setter).** `engine_audio.c:147-156`: non-finite returns without touching
  `g_snd_pow`; finite `< 0.1f` → `0.1f`; `> 4.0f` → `4.0f`; otherwise stored. Negative and
  zero collapse to the minimum; no path assigns NaN/inf to the global.
- **Getter / init reset.** Getter returns `g_snd_pow`; `EngineAudio_Init` resets it to
  `AUDIO_SND_POW_DEFAULT` (`:171`) while initializing other audio state.
- **Both attenuation sites use the configured value.** Spawn passes `g_snd_pow` at
  `engine_audio.c:391-394`; the 10 Hz refresh passes it at `:211-214`. No hard-coded default
  remains in the provider attenuation path.
- **`Audio_PlayAt` exception is inert.** `audio.c:409` still passes the default, but
  `Audio_PlayAt` has no production caller — only `audio_fake_test.c:221`. Not a provider
  regression; worth noting only so the literal is not mistaken for a live path.
- **Cvar wiring.** `Console_AddVariable("snd_pow", AUDIO_SND_POW_DEFAULT,
  ENGINE_AUDIO_SND_POW_MIN, ENGINE_AUDIO_SND_POW_MAX, CON_FLAG_CLAMP, con_cb_snd_pow,
  NULL)` (`engine_subsystems.c:948-950`); callback forwards `Console_CvarValue` to the setter
  (`:867-871`). Registration default and clamp matches the setter's. `Console_AddVariable`
  does **not** invoke the callback, and audio init (#10) precedes console init (#11), so the
  startup reset and cvar default cannot diverge at boot. `Engine_InitSubsystems` runs once
  per process, so the re-init desync case is not reachable.
- **Console edge cases are safe.** The float parser accepts only decimal/exponent forms, so
  `nan` cannot be entered; overflowing exponents become `±inf`, which `Console_SetFloat`'s
  clamp maps to `MAX`/`MIN` before the setter. No cvar/engine desync path found.
- **Single-float storage has no thread/size concern.** Console callbacks and
  `EngineAudio_Update` run on the one engine loop thread; `g_snd_pow` is a naturally aligned
  `float` with no concurrent writer. No lock/atomic needed.
- **Cap-flag stop is evidence-backed, not a guess.** Decomp 107992 reads
  `*(uint *)(DAT_005253cc + 0xb0*actor + 0x28) & 0x04000000`; the branch at 108006-108019
  raises the stop threshold from 2 to 5, giving the effective 3/6 caps. `entity.h` confirms
  the entity pool (`DAT_005245d0`, stride 444) has an UNKNOWN word at `+0x28` and its flag
  word at `+0x11c` carries no `0x04000000` bit — so mapping the cap flag from the entity pool
  would be invented. Stopping at the entity-pool boundary and disclosing the CLACTORS
  render-object lane as the prerequisite is correct.
- **Tests.** The new block adds exactly 15 checks (75 − 60): default value, spawn at default
  (`-22`), setter store, refresh at exponent 2 (`-400`), default≠2, spawn at exponent 2
  (`-400`), mid-test/spawn cleanup, min clamp (0.0 and −3.0), max clamp (1e9), NaN, inf,
  restore. All but F3 are concrete and failure-sensitive; both attenuation paths are
  exercised through production code.
- **Command results.**
  - `make -C src/engine/audio/tests test VPK=…/TC/TNP.VPK` → `audio_fake_test` 81 checks,
    0 failures; `audio_vpk_test` 18 checks, 0 failures; `engine_audio_realtest` 75 checks,
    0 failures (`174` total, `0` failures).
  - `tnp_engine … --frames 1 '+snd_pow' '+snd_pow 1.5' '+snd_pow'` → exit 0;
    `snd_pow = 1.03944 [0.10, 4.00]` on the first query, `snd_pow = 1.5 [0.10, 4.00]` on the
    post-set query. (The set form itself prints nothing, so two lines for three commands is
    expected.)

## Not verified

- **Retail clamp.** §11 shows `—`; the `[0.10, 4.00]` range is a port-chosen safety seam,
  correctly disclosed as such. It is not a retail range and should not be cited as one.
- **`SND_Update`'s own refresh body / the 10 Hz gate.** The test calls
  `EngineAudio_RefreshPositions` directly; cadence-across-frame-boundary remains untested
  (same gap as `audio-cap-refresh.md`).
- **The `+0x28` CLACTORS bit-31 refresh-tracking path** remains unmodelled; only the cap bit
  was investigated here, and no render-object array field mapping was assumed.
- **NaN/INF rejection against console input.** Not reachable: parser cannot emit NaN, and inf
  is clamped before the setter. The API-level guard is verified by inspection, not by a
  distinguishing test (F3).

## Overstated / mis-stated

- `audio-cap-refresh.md:161` — "Literals are correct … `100^1.039437 ≈ -119.9` → `-119`."
  Correct only for the port's wrong constant; against the pinned `0x3f851eb8` the expected
  value is `-120` (F2).
- `engine_audio_realtest.c:236,240` — "rejected (value unchanged)" overstates what the
  assertion proves, because the prior value is already `MAX` (F3).
- `audio-subsystem.md:298,544` and `names/audio.csv:2` — pair decimal `1.039437` with hex
  `0x3f851eb8`; those disagree. Not a code defect by itself, but it is the root of F1.
- `engine_audio.h:58-59,101` — future/unbound phrasing is stale after the coordinator wiring
  (F4).

---

## snd_pow fixes re-verification

**Verifier:** same independent pass (read-only, scoped re-check)
**Model:** `litellm/deepseek-v4.1-flash`
**Date:** 2026-12-04
**Scope:** `src/engine/audio/audio.h` `AUDIO_SND_POW_DEFAULT`; `engine_audio.h` exponent docs;
`engine_audio_realtest.c` snd_pow / refresh / Euclidean-not blocks. The coordinator-reported
`audio-cap-refresh.md` correction was not independently re-read under this scope.

**Status: PASS.** F1/F2/F3 are correctly fixed, F4 is resolved, and the rebuilt suites plus
the live engine query show no new behavioural mismatch. One new INFO doc error remains (F5).

### Statuses

- **F1 — FIXED.** `audio.h:121` is `#define AUDIO_SND_POW_DEFAULT 1.04f`; `engine_audio.h:82`
  now reads "(1.04f, bits 0x3f851eb8)". `1.04f` is bit-exact (`0x3f851eb8` == 1.03999996…).
  Engine query now prints `snd_pow = 1.04 [0.10, 4.00]` (was `1.03944`).
- **F2 — FIXED.** `engine_audio_realtest.c:188` asserts `-120` for d=100/p5
  (`100^1.04 = 120.226 → 120`). The Euclidean-not check at `:104` is now a real
  discriminator: Manhattan-140 gives `-170`, Euclidean-100 would be `-120`, so `!= -120`
  passes for the right reason. d=140 (`170.598 → -170`) and d=20 (`22.546 → -22`) still
  hold, with 0.2–0.6 margins so no float boundary flip.
- **F3 — FIXED.** `:236-242` sets `1.5f` before NaN and INF and asserts both stay `1.5f`;
  rejection is now distinguishable from clamp-to-max (`MAX` = 4.0).
- **F4 — RESOLVED.** `engine_audio.h:101-102` now says "The engine binds the retail snd_pow
  cvar to this setter in CON_Init." The older "in this lane" lines remain but are
  lane-scoped and no longer contradict the disclosure. Optional cleanup only.
- **F5 — NEW, INFO (doc only).** `audio.h:120` says "(An earlier 1.039437f was a
  decimal-conversion slip: the same bits.)" This is false: `1.039437f` is `0x3f850c46`, not
  `0x3f851eb8`. It was a *different* bit pattern — that is why it was a slip. Reword to
  "did not round to these bits" or delete the parenthetical. No behavioural impact.

### Re-run evidence

- `make -C src/engine/audio/tests test VPK=…/TC/TNP.VPK` (all three binaries rebuilt):
  `audio_fake_test` 81/0, `audio_vpk_test` 18/0, `engine_audio_realtest` 75/0 — 174 checks,
  0 failures. The fake suite's default-pow expectations were reported as function-derived;
  its rebuilt 81/0 pass is consistent with that.
- Engine smoke: exit 0; first query `snd_pow = 1.04 [0.10, 4.00]`, post-set query
  `snd_pow = 1.5 [0.10, 4.00]` (the set form itself prints nothing, so two lines for three
  commands is expected).
- No stale `1.039437`/`-119` remains in the re-read realtest blocks or in the engine query.

**Verdict: PASS.** Only F5 remains (plus optional F4 wording). No further code change is
required for the slice.
