# Phase 3 — Animation Clock Audit (adversarial)

**Subject:** `src/engine/anim/anim.c` + `src/engine/anim/anim.h` (animation clock only)
**Reviewer model:** `litellm/deepseek-v4.1-flash` (provenance: header states this model; verifier is a
different model from the drafter, which buys independence, not superiority)
**Date:** 2026-12-03
**Scope discipline:** read only the two files above. No decompile, tests, notes, or `.SEQ` data were read.
**Grade key:** P = passes as specified · U = passes core, unverified/edge defect · R = wrong.

## What the code actually does

`Anim_ClassifyChain` (`anim.c:25-72`) walks `next` from a start frame, summing
`anim_duration` (0 for `d<=0`/NaN, `anim.c:17-23`), and exits on `next==start`
(ring, checked first) or `next<1` (terminal), else bounded by `steps > maxFrames`.
`Anim_FrameAtFrom` (`anim.c:74-125`) classifies once, then re-walks from the start
with `eff`, accumulating each frame's duration and breaking when `eff < acc`
(`anim.c:106`), i.e. the half-open interval `[acc_before, acc_after)`. Rings are
pre-wrapped with `fmodf(eff, total)` only when `total > 0` (`anim.c:95-96`).

---

## Item verdicts

### 1. Duration accumulation / half-open boundary / off-by-one at t=0, t=period — **P**

- The break is `if (eff < acc) break;` after `acc += d` (`anim.c:105-107`). A frame is
  therefore shown for `[acc_before, acc_after)`. At `eff == acc` the test is false and the
  walk advances, so the exact frame end goes to the **next** frame — matches the stated
  `<=` deadline (`eff >= deadline` advances).
- `t = 0`: `eff = 0`, first positive-duration frame has `acc > 0`, `0 < acc` is true → frame 0.
  A leading `duration == 0` frame contributes `acc == 0`, `0 < 0` is false → skipped, so the
  first *visible* frame is returned. Correct for an empty `[0,0)` interval.
- `t == period` (ring): handled by `fmodf` → `0`, then the same `t=0` path. Correct.
- Boundary caveat: the comparison is single-precision float; for long chains with large
  accumulated `acc`, a boundary within one ULP of `acc` can flip either way (see item 2).

### 2. RING: loopPeriod sum, exact multiple, negative, very large elapsed — **P (finite) / U (non-finite, precision)**

- `total` is the sum over the full walk that returns to start; because `acc +=` happens
  *before* the ring test (`anim.c:50` then `:59`), the last frame before the wrap is included.
  So `total` is the whole cycle's duration. **Correct.**
- Exact multiple: `fmodf(k*total, total) == 0` (IEEE remainder is exact for representable
  operands) → `eff = 0` → start of the cycle (first positive-duration frame after any
  leading zero frames). Matches "map to frame 0". **Correct.**
- Negative elapsed: `if (!(eff > 0.0f)) eff = 0.0f;` (`anim.c:93-94`) clamps, it does not
  wrap; negative time is treated as t0. This is a behaviour choice, not a wrap; consistent
  with the header's t0 convention.
- **Defect (U), `anim.c:95-96`:** `+INFINITY` elapsed passes `eff > 0`, then
  `fmodf(+inf, total) = NaN`. There is no NaN re-check after the fmod. All subsequent
  `eff < acc` comparisons are false, so the walk runs to the ring/terminal/maxFrames break
  and returns an arbitrary (usually last) frame instead of frame 0. Not infinite/OOB, but wrong.
  Same happens only for `+inf`; `NaN` input is already folded to 0 at `anim.c:93`.
- **Precision (U):** `elapsedSeconds` and `acc`/`total` are `float`. For large elapsed the
  float *value itself* has already lost sub-frame resolution before this code sees it, and
  `acc` summation rounds; exact-boundary behaviour degrades gracefully but is not exact.
  Not a logic bug, worth documenting or moving the API to `double`.

### 3. Self-link ring-of-1, period 0, all-zero durations — **P**

- `next == startFrame` is tested before `next < 1` (`anim.c:59-68`), so a frame that links to
  its own start is `ANIM_CHAIN_RING` with `total = d`. Ring length 1 is correct.
- `total == 0` (all durations 0, or a lone 0-duration self-link): the guard
  `kind == RING && total > 0.0f` (`anim.c:95`) **skips** `fmodf` entirely. There is **no
  divide-by-zero** (`fmodf` by 0 would be NaN, but it is never called).
- The walk then does `acc += 0`, `eff < 0` is false (for `eff>=0`), and `next == startFrame`
  breaks (`anim.c:109`). It holds the frame. No infinite loop. Holding is the only sensible
  answer when no frame has positive duration.
- No `fmodf`-by-zero and no unbounded loop exists on any of these paths.

### 4. Malformed bounding (foreign cycle, zero-size steps, OOB) — **P (safety) / U (strict bound)**

- `maxFrames < 1` is clamped to 1 (`anim.c:35-36`, `:85-86`), so the loop cannot be disabled.
- Foreign cycle (a cycle not containing `startFrame`): `next` never equals start and never
  `< 1`, so `steps` grows until the bound trips → `ANIM_CHAIN_MALFORMED`. Bounded.
- Zero-size steps: a `duration == 0` frame only adds 0; progress is by `cur = next`/`steps++`,
  independent of duration, so zero durations cannot stall the loop. A zero-duration *cycle*
  is still a cycle and is caught by the step bound. Bounded.
- OOB: every index read goes through `provider` (`anim.c:47`, `:99`, `:115`); the registry
  provider is `Seq_FrameAt`, which is assumed to reject out-of-range indices (returns 0 →
  `MALFORMED`/hold). The clock never indexes memory itself, so no OOB **given the provider
  contract**. A custom provider that does not range-check would OOB, but that violates the
  documented `Anim_FrameProvider` contract (`anim.h:91-97`).
- **Strictness defect (U):** the bound is `steps > maxFrames` (`anim.c:45`) with `steps`
  incremented *after* the read (`anim.c:70`). At loop entry `steps` equals the number of
  advances already done, so the check admits `steps == maxFrames` and the loop performs up
  to **`maxFrames + 1` provider reads** (views `maxFrames + 1` frames). Similarly the walk's
  `if (steps >= maxFrames) break;` (`anim.c:113`) sits after the initial start read, so it
  views up to `maxFrames + 1` frames. Safe only because the provider bounds the index; the
  name `maxFrames` is off by one relative to "frame-table size". No infinite loop.

### 5. Out-of-range / stale return, null, state<0 — **U**

- Never infinite/OOB in the clock itself. `cur` and `f` stay in sync: `f` is only replaced
  after a successful `provider` (`anim.c:115-118`), and `sfdFrameIndexOut` is read from that
  same `f` (`anim.c:123`). So on a successful return the index belongs to the returned frame.
- **Stale out-params:** on every `return 0` path (`anim.c:83-84`, `:90`, `:100`) the out
  parameters are not written/cleared. A caller that ignores the `0` return reads whatever was
  previously in `*frameIndexOut`/`*sfdFrameIndexOut`. Header does say to check the return, but
  clearing to `-1` at entry would make misuse fail loudly.
- **`state < 0`:** `Anim_StartFrameForState` does not test `state` itself; it delegates to
  `Seq_FrameForState(state, &start)` (`anim.c:157`). Whether a negative state is rejected is
  a `seq` contract, not verified here (seq.h was out of scope). The header promises
  `0 if ... the state is bad` (`anim.h:133`); that promise currently depends on `seq`.
- **`sfdFrameIndex` range:** `f.sfdFrameIndex` is propagated verbatim (`anim.c:123`). It is a
  `.SFD` index stored in the `.SEQ` record, not a frame-table index; this file does not bound
  it. A corrupt/foreign record can therefore yield an out-of-range `.SFD` index. That is
  data-trust (seq lane), not clock arithmetic, but the question "does it ever return an
  out-of-range sfdFrameIndex" is answered: **yes, if the record field is out of range.**
- `provider == NULL` returns 0 (`anim.c:83`); `maxFrames` clamp prevents a disabled bound.

---

## Infinite-loop / divide-by-zero / OOB summary

| Hazard | Found? | Location / reason |
|---|---|---|
| Infinite loop | **No** | `steps` bound at `anim.c:45` and `anim.c:113`; progress independent of duration |
| Divide-by-zero / `fmodf(_,0)` | **No** | guarded by `total > 0.0f` at `anim.c:95`; period 0 skips fmod |
| Out-of-bounds read | **No** (given provider contract) | all reads via `provider`; `Seq_FrameAt` validates |
| NaN from `fmodf` | **Yes, `+inf` elapsed** | `anim.c:96`; `fmodf(+inf, total)=NaN`, no post-check |
| Out-of-range `.SFD` index | **Possible** (corrupt record) | `anim.c:123`, field passed through unvalidated |

## Numbered correction list (concrete)

1. **`anim.c:96` — non-finite elapsed.** After `eff = fmodf(eff, total);` add
   `if (!(eff >= 0.0f)) eff = 0.0f;` (catches NaN from `+inf`) or reject/skip `fmod` when
   `!isfinite(eff)`. Without it, `elapsedSeconds = +INFINITY` returns a wrapped-to-last frame.
2. **`anim.c:45` — bound is `maxFrames+1`.** Change to check `if (steps >= maxFrames)` *before*
   the `provider` read, or increment `steps` before the test, so a walk reads at most
   `maxFrames` records exactly as documented.
3. **`anim.c:113` — same off-by-one in the walk.** The `steps >= maxFrames` check after the
   initial read means `maxFrames+1` frames are viewed; either document `maxFrames` as
   "advances" or count the initial frame so the total is `maxFrames`.
4. **`anim.c:157` — `state < 0`.** Add an explicit `if (state < 0) return 0;` (or validate
   against the registry's animation count) instead of relying on `Seq_FrameForState`, so the
   header's "bad state → 0" promise is owned by this file.
5. **`anim.c:83-90`, `:100` — stale out-params on failure.** Set
   `*frameIndexOut = -1; *sfdFrameIndexOut = -1;` (when non-NULL) at function entry, so a
   `return 0` from unreadable start cannot leave a caller reading stale indices.
6. **`anim.c:123` — `.SFD` index unchecked.** Either bound `f.sfdFrameIndex` against the SFD
   frame count and clamp/reject, or state explicitly in the header that `.SFD` index
   validation is the seq lane's responsibility (given corrupt data it is propagated).
7. **`anim.c:80,92,102,105` — float precision.** Accumulate `acc`/`total` and take
   `elapsedSeconds` as `double` (use `fmod`, not `fmodf`) if sub-frame accuracy at large
   elapsed matters; at minimum document that very large elapsed loses resolution in the
   `float` input before this function is entered.
8. **Performance/robustness (optional).** `Anim_StartFrameForState` runs `Anim_ClassifyChain`
   per content-match (`anim.c:161-175`), potentially `O(n·maxFrames)`; and full-record
   equality (`anim.c:128-139`) can match content-duplicate frames, so the chosen start is a
   heuristic. The header itself names the clean fix (`Seq_StartFrameForState`, port
   decision 4, `anim.h:47-52`); prefer that over the scan.

## Bottom line

The clock's core arithmetic is sound: half-open intervals, correct ring period, exact-multiple
and negative handling, ring-of-1, and period-0 are all safe — no infinite loop, no
divide-by-zero, no OOB under the provider contract. The actionable issues are the `+inf`
elapsed → NaN path (`anim.c:96`), the `maxFrames+1` off-by-one (`anim.c:45`, `:113`),
unvalidated `state<0`/stale out-params/`.SFD` index (`anim.c:157`, `:83-90`, `:123`), and
float precision for large elapsed.
