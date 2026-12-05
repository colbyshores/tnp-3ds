# Verification — NetEffects consumer seam (`net_effects.h/.c`)

- **Subject:** `src/engine/net/net_effects.h`, `src/engine/net/net_effects.c`,
  `src/engine/net/tests/net_effects_test.c`, and the `net_effects_test` target in
  `src/engine/net/tests/Makefile`.
- **Verifier model:** `litellm/deepseek-v4.1-flash` — independent adversarial verifier pass,
  read-only (no Ghidra; all retail evidence is from the existing decomp snapshot).
- **Scope:** the uncommitted NetEffects seam only. The uncommitted camera/render changes are
  out of scope and were not reviewed.
- **Verdict: PASS WITH FINDINGS.** The code is a correct, bounded decoder/router with no engine
  calls or allocation, and all requested checks pass. One residual rationale in the header is
  materially inaccurate and should be corrected before another lane builds on it (finding F1).
  Two low-severity test-coverage gaps are noted (F2, F3). No behavior defect was found.

---

## Evidence used

- `src/engine/net/net_effects.c` (all 138 lines) and `src/engine/net/net_effects.h` (all 197 lines).
- `src/engine/net/dispatch.c:38-63` (ring push/take), `src/engine/net/dispatch.h:100,113-120`
  (`NET_DISPATCH_EVENT_RING 32`, `NetEvent` field bounds), and each dispatcher writer block.
- `src/engine/net/tests/net_effects_test.c` (all test cases) and the Makefile target
  (`src/engine/net/tests/Makefile:7,28-29,51`).
- Retail decomp `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`:
  - `CL_StartSound FUN_0041aef0` at 24167-24194: reads 3 ids then 3 position shorts and calls
    `FUN_004766e0((short)uVar2, (short)uVar1, &pos)` — second arg is first-read id.
  - `SND_Play FUN_004766e0` at 104268+: `param_1` = emitter, `param_2` = sound index; gates
    `param_1 < 0x200` and uses `param_1*0xb0 + DAT_005253cc`; loop flag from `DAT_006c1aa4 +
    |sound|*0x48 + 3`, then `DS_Play(param_2, ...)`.
  - `CL_StopSound FUN_0041afb0` at 24201-24222: `FUN_00476a50((short)uVar2, (short)uVar1)`.
  - `FUN_00476a50` at 104435+: `sound == -1` stops every channel of the emitter.
  - `TEXT 0x2e` arm at 23831-23851: channel 1 = centerprint + `FUN_0041f340`; channel 2 =
    centerprint + `FUN_0041f400`; channel 4 = `FUN_0041f340` only; else = centerprint.
  - `FUN_00421150` at 28588+: 5-slot centerprint ring, `strncpy` 0x17; `FUN_0041f340` at
    26897+: 50-slot ring, 0x1e-byte cap; `FUN_0041f400` at 26937+: 50-slot chunked print.
  - `FUN_00487860` at 117025: particle trailing-block classifier exactly `1 / 0 / 2`.

## Checks run

| Check | Command | Result |
|---|---|---|
| Net effects tests | `make -C src/engine/net/tests test` | `net_effects tests: 32 checks, 0 failures — PASS`; all net suites green (`net_live: 20 checks, 0 failures`) |
| Engine build | `make -C src/engine` | links `tnp_engine` cleanly |
| Engine run | `./tnp_engine --frames 3` | exit 0, 3 frames |
| PAL boundary | `make -C src/engine boundary` | `PAL boundary OK` |
| ASan + UBSan | `cc -fsanitize=address,undefined ...` on the same test sources | `32 checks, 0 failures`, exit 0 |
| Object symbols | `nm -u src/engine/net/net_effects.o` | only `NetDispatch_TakeEvent` and `__stack_chk_fail` |
| Warnings | `cc -Wall -Wextra ...` on seam + test | no warnings, exit 0 |

## Verified correct

- **Routing completeness:** all ten `NET_EVENT_*` types have an arm; the `default` arm consumes
  unknown types without invoking anything (`net_effects.c:33-134`). Every provider slot is optional.
- **Ring semantics:** `NetEffects_Drain` uses `NetDispatch_TakeEvent` oldest-first; `push_event`
  drops the oldest at capacity (`dispatch.c:38-49`, `:51-57`). The test's `RING+3` burst verifies
  the first surviving payload is the 4th pushed, which discriminates exactly three drops.
- **NULL/partial providers:** a NULL provider drains and discards; a NULL callback skips that event
  but still consumes it; NULL `fx`/`d` return 0. All three are tested
  (`net_effects_test.c:430-450`).
- **Field bounds:** `NetEvent.i[5]`, `f[7]`, `text[]`, `raw[0x48]` bound every read. PARTICLE reads
  `i[4]`/`f[6]` at the extreme; WELCOME/PLAYERINFO read `i[0..1]`; all writers were checked against
  those bounds — no OOB path.
- **Sound split:** `i[0]` = sound index, `i[1]` = emitter, `i[2..4]` = position, matching
  `SND_Play(i[1], i[0], pos)`. `Msg_ReadShort` sign-extends (`sizebuf.c:154-162`); the `-200`
  position test confirms the float widening preserves sign.
- **TEXT/particle provenance:** the routing table, ring sizes, and the particle `0/1/2` classifier
  match the decompile exactly. The seam forwards the raw channel; it does not implement HUD routing.
- **Pure seam:** no engine/PAL calls, no allocation; stack temporaries only; callbacks are clearly
  documented as non-reentrant and non-retaining.

## Findings

### F1 (medium — documentation/coordination; not a code defect)

`net_effects.h:76-92` says the SEQ sound-record table "is not exposed as a reusable
soundIndex -> handle function" and that "the net lane cannot turn the wire sound index into an
Audio handle without inventing that mapping." That is inaccurate:

- `EngineAudio_SoundProvider` is a **public, committed** function
  (`src/engine/audio/engine_audio.h:145-148`, `.c`), already wired for the pcode path. It maps the
  SEQ sound index to name/priority/instances/loop and calls the mixer.
- The genuine blockers for reusing it here are different: (a) it takes `entityIndex` and reads the
  origin from the entity pool (`Entity_GetOrigin`) instead of accepting the wire position
  `i[2..4]`; and (b) the 0x28 emitter `i[1]` is the CLACTORS/render-record index (`param_1*0xb0 +
  DAT_005253cc`), which `engine_audio.h` explicitly says is **not** the entity pool and whose
  slot mapping is not pinned.
- The correct statement is: the soundIndex→audio mapping **does exist** in
  `EngineAudio_SoundProvider`, but it is pcode-shaped (entity-origin, mode argument, entity-index
  convention). A net adapter must first decide the CLACTORS-slot ↔ entity-slot mapping and either
  pass the wire origin through a new parameterized entry or deliberately ignore it. That is a
  concrete next hop, not an invented mapping.

Risk if left: the next implementer may re-derive the SEQ mapping (explicitly forbidden by the
knowledge-base/pre-apply policy) or conclude the hop is impossible. Reword the residual to cite
the emitter-index convention and wire-vs-pool origin, and name `EngineAudio_SoundProvider` as the
reusable mapping to adapt. The deferral itself is still correct; no default audio provider was
shipped.

### F2 (low — test coverage)

- TEXT is exercised only at channel 1. Because the seam forwards `channel` raw, this does not
  verify the documented channel table, and a future routing provider would have no regression
  anchor for channels 2/4/else. Add pass-through assertions for 2 and 4 (and a `flags`/`time`
  preservation check).
- `ctx` is always NULL in the tests; the contract that `ctx` reaches every callback is untested.
  A sentinel-context assertion would pin it.
- The post-overflow check `cap_ss.soundIndex != 0` (`net_effects_test.c:421-426`) is weak because
  the last callback is the newest event. The strong "first surviving is the 4th pushed" check is
  present, so this is cosmetic, not a hole.

### F3 (informational — label provenance)

The TEXT constants name channels 1/4 "chat" and 2 "alt." The **routing calls** are pinned, but the
semantic labels are inferred from `FUN_0041f340`'s 50-slot/30-char ring and `FUN_0041f400`'s
chunked 50-slot ring; neither function is independently named in the decomp. Because the seam
forwards the raw channel and ships no default text provider, no behavior depends on the labels.
Either mark them as interpretive in the comment or cite the naming evidence.

## Residual review

The seam honestly discloses: NULL callbacks skip-but-consume, NULL provider drains/discards, no
early-stop signal, stack-temporary payloads, and non-reentrancy. It ships **no** audio or text
provider and invents no mapping. The only inaccurate residual is F1's claim that the SEQ mapping is
unavailable. Everything else needed to wire a provider later is carried raw on the event.
