# Verification — entity delta codec (`src/engine/net/entity_delta.{h,c}`)

- **Verifier model:** `litellm/deepseek-v4.1-flash`, variant **high** (independent adversarial pass).
- **Subject:** `src/engine/net/entity_delta.h`, `src/engine/net/entity_delta.c`,
  `src/engine/net/tests/entity_delta_test.c`.
- **Evidence:** `research/notes/analysis/netcode.md` §6.1–§6.5, `src/engine/entity/entity.h`.
- **Mode:** read-only. This file is the only artifact created; no Ghidra, no vault write, no
  repo edits.
- **Verdict: FAIL** — one critical wire-format bug and one high-severity delta-selection bug,
  plus several lower findings and a false "full coverage" impression.

Knowledge-base lookup: Obsidian MCP was live (`obsidian_search_notes` returned
`10-projects/take-no-prisoners/findings/*`); no note covered this codec's implementation, so the
audit is from the cited analysis notes and source. Cognee was not needed.

---

## 1. Wire order — PASS on ordering, FAIL on flag-byte payload

The write sequence in `entity_delta.c:178-220` is exactly §6.3:

`mask u32` → `index s16` → flag bytes 0..3 → origin x,y,z → roll → pitch → yaw → model s16 →
radius/height (I8 or float pair) → +0xe4 → scale x/y → frame byte → +0x14c → +0x150 → five
floats +0x178..0x188 → +0x18c s16 → +0x1b8 s16.

The reader (`entity_delta.c:238-292`) consumes in the same order. **Order: OK.**

### F1 — CRITICAL: flag bytes 1..3 are set in the mask but never written

`entity_delta.c:181-183` writes the flag-byte payload with:

```c
for (i = 0; i < 4; i++)
    if (mask & (M_FLAG_BYTE << (8 * i)))          /* <-- 8*i : wrong */
        Msg_WriteByte(sb, (int)(flags >> (8 * i)) & 0xFF);
```

`M_FLAG_BYTE` is `0x01000000`, so `M_FLAG_BYTE << (8*i)` overflows 32 bits to **0** for every
`i >= 1`. The mask is built correctly at `entity_delta.c:129-131` with `M_FLAG_BYTE << i`, and the
reader correctly tests `M_FLAG_BYTE << i` at `:251`. Therefore the writer sets mask bits
`0x02000000` / `0x04000000` / `0x08000000` but emits **no byte** for them, while the reader
expects one byte per set bit.

This is exactly the "mask/payload mismatch" the brief warns about (and the `NOT <<8*i` clause in
item 2).

Reproduction (build of the real sources in `/tmp`):

```
byte0 changed: mask=01000000 payload=1 byte  reader r=1  flags=8800005a   OK
byte1 changed: mask=02000000 payload=0 bytes reader r=0  underread=1      BROKEN
byte2 changed: mask=04000000 payload=0 bytes reader r=0  underread=1      BROKEN
```

For byte 3, preserving bit31 so it is not a remove:

```
byte3 bit25 change (0x88000000 -> 0x8A000000):
  mask=08000000 len=6 (header only)  actorflags after write=82000000  baseflags=82000000
  reader r=0 underread=1
```

Consequences:
- Any change to entity flags in bytes 1–3 produces a record the reader rejects (`underread`) or
  misparses (the next field is consumed as the missing byte).
- The one-shot bit-27 "spawned" notification (byte 3, mask `0x08000000`) is **never delivered**,
  yet the writer still clears bit 27 in actor and baseline at `entity_delta.c:223-226`, so it is
  lost permanently.
- The actor's byte 3 is additionally mutated after the mask was computed (`0x8A`→`0x82`), so the
  server baseline and the peer diverge with no retransmission.

The existing test misses this because its only flag-byte round-trip uses **byte 0**
(`entity_delta_test.c:134-146`), and its byte-3 case (`:148-157`) checks only the mask bit and
the local clear — it never reads the record back.

**Fix:** `:182` must be `mask & (M_FLAG_BYTE << i)` (matching `:131` and `:251`).

---

## 2. Mask constants — PASS

All numeric masks match the brief and §6.3:

| bit | code | value | verdict |
|---|---|---|---|
| remove | `M_REMOVE` | `0x1` | OK (triggered on `+0x11c` bit31 clear, `:121-127`) |
| flag bytes | `M_FLAG_BYTE<<i` | `0x01000000`,`0x02000000`,`0x04000000`,`0x08000000` | bits correct; emission broken (F1) |
| origin | `0x2<<i` | `0x2/0x4/0x8` | OK, epsilon at `:134` |
| roll/pitch/yaw | `0x20/0x40/0x80` | — | OK |
| model | `0x100` | — | OK |
| ownership | `0x200` | — | OK (mask-only, `:175-176`) |
| radius | `0x400` (+`0x400000`) | — | OK (`>255` either field) |
| +0xe4 | `0x800` (+`0x800000`) | — | OK (outside `[0,1]`) |
| scale xy | `0x1000` | — | OK |
| frame | `0x2000` | — | OK |
| counter | `0x4000` | — | OK |
| +0x150 | `0x200000` | — | OK |
| five floats | `M_F5<<i` = `0x10000..0x100000` | — | OK |
| +0x18c | `0x40000000` | — | OK |
| +0x1b8 | `0x20000000` | — | OK |
| precision | `0x80000000` | set iff an angle bit changed and poly (`0x8000`) | OK (`:142-143`) |

Note `M_FLAG27 == 0x08000000 == M_FLAG_BYTE << 3` (the byte-3 mask), which is why the one-shot
clear keys off the same bit (see F5).

### F2 — HIGH: origin "last sent" half of the epsilon rule is missing; sub-epsilon drift is lost

§6.3: send when `abs(a − baseline) > eps` **or** `abs(a − lastSent) > eps`. The writer compares
only actor vs `base.origin` (`:133-135`) and then **unconditionally** overwrites the whole
baseline from the actor at `:222` (`baseline_store` → `NetBaseline_FromEntity`, `:93-98`), even
when no origin bit was written. The old "last sent" origin is therefore replaced every tick by
the unsent actor origin.

Reproduction (eps = 1.0, origin advanced +0.5 per tick):

```
frame  1 origin=0.50 baseline=0.50 originbit=0
frame  2 origin=1.00 baseline=1.00 originbit=0
...
frame 10 origin=5.00 baseline=5.00 originbit=0
origin bits sent over 10 sub-epsilon steps: 0
```

A continuously moving actor whose per-tick displacement stays under the epsilon **never sends a
position update at all**, while the server's baseline silently tracks it. This is a correctness
divergence from §6.3, not merely an optimisation. The header does not disclose it.

---

## 3. Encodings — PASS (with findings)

Verified round-trip through the real writer/reader (single-record, ASan/UBSan clean):

| field | encoding | result |
|---|---|---|
| angles | `Msg_WriteAngle` / `WriteAngle16` gated by `0x80000000` | OK |
| radius/height | `I8` pair, or float pair with `0x400000` | OK |
| +0xe4 | `Frac8`, or float with `0x800000` | OK |
| scale x/y | `F16` pair | OK |
| frame | `(sub<&0x1F)<<3 \| (frame&7)` | OK on wire |
| counter | `Ratio8(...,16.0)` | OK |
| +0x18c/+0x1b8 | `Msg_WriteShort`; reader `set16` preserves upper 16 bits | OK |
| one-shot | bit 27 cleared in actor and baseline after send | present (`:223-226`), but see F5 |

`F16`, `Frac8`, `Ratio8`, `I8` inherit the sizebuf layer's documented writer/reader asymmetry
(signed truncation on write, zero-extension on read); that is a sizebuf property, outside this
slice.

### F3 — MEDIUM: baseline stores the untruncated frame/sub, causing permanent desync

The wire only carries 3 frame bits and 5 sub bits (`:212`), but `NetBaseline_FromEntity` stores
the full bytes (`:78-79`), and the writer's change test compares the full bytes (`:162-166`).
When the actor values exceed the encoded width, the client receives a truncated value while the
server baseline records the full value, so the next delta is empty and no retransmit occurs.

```
frame=8: mask=2000 reader frame=0  server baseline frame=8
         next delta mask=0  (client stuck at 0)
sub=40 : mask=2000 reader sub=8    server baseline sub=40
```

This is reachable: `+0x130` is only "value pinned, meaning UNKNOWN" in `entity.h`, and the
sub-index is documented as a byte in §6.2. Either the baseline must store the masked values or
the encoder must reject out-of-range inputs.

### F5 — LOW: one-shot clear is over-broad

`:223` tests `mask & 0x08000000`, i.e. "flag byte 3 changed", not "bit 27 changed". Any byte-3
difference (e.g. bit 25 `PENDING_DESTROY`, or bit 24) clears bit 27 in actor and baseline. With
F1 also present, the actor's byte 3 changes after the mask was computed while the peer receives
nothing.

---

## 4. Reader mirror / defaults / asymmetry — PASS WITH FINDINGS

- Remove defaults: `remove_defaults` (`:100-107`) zeroes the 444 bytes then sets
  `+0xe4 = 0.5`, `+0x124 = +0x128 = 1`, `+0x1b8 = -1`. Matches the brief. The ambiguous
  "scale 2,2" default is not applied and is disclosed.
- `0x8000` rejection: `:243-244` returns `-1` before any payload decode. Correct and disclosed.
- Underread: `:240-241` after header, `:293-294` after payload. A truncated packet returns `0`.

### F4 — MEDIUM: mask `0x10` (velocity reader asymmetry) is not consumed; undisclosed

`M_VELOCITY 0x10` is defined (`:29`) but is never handled on either side. §6.4 says the **reader**
consumes 3 × `MSG_RS` for 0x10 (and stores baseline[6..8]); no writer emits it. A hand-built or
retail-peer record with 0x10 makes the reader skip 6 payload bytes and misparse:

```
mask 0x10|0x80, payload = 3 shorts (1,2,3) + yaw byte 200
reader r=1  yaw=-3.117  readPos=7  trailing=6
```

The yaw is decoded from the velocity low byte and the record is left misaligned. This is not in
the header's DEFERRED list, so the "reader mirrors the writer" contract holds only for fields the
port's writer emits — the §6.4 asymmetry is silently dropped.

### F6 — LOW: partial mutation on underread

Fields are applied as they are read; the underread is detected only at the end (`:293`). A
truncated yaw record leaves the destination's yaw set to the failure default `0`. The return code
is correct; the entity is not rolled back. Acceptable only if documented as streaming behaviour.

### F7 — LOW: `*outIndex` written before the `0x8000` rejection

`:242` sets `*outIndex` before the `:243` rejection, so a caller still receives an index for a
record rejected with `-1`. Harmless currently, but callers must not use the index on `-1`.

### Remove with trailing bytes

A remove record returns immediately after the 6-byte header (`:245-248`), leaving any extra bytes
in the buffer. Because the §6.1 framing has **no per-record length** (mask-driven only), those
bytes are by definition the next record; leaving them is correct, not a leak. The suite does not
test this.

---

## 5. Test coverage — FAIL (not "each mask/encoding and a full round-trip")

`make -C src/engine/net/tests test`: **huffman 33, sizebuf 27, transport 42, reliable 37,
entity_delta 27 checks, 0 failures.**

The entity-delta suite covers: mask 0, yaw angle8, polyobj angle16, origin x below/above epsilon,
float radius, float scale-z, frame packing, flag byte 0, byte-3 mask + local bit-27 clear,
`+0x18c`/`+0x1b8`, ownership, remove, 0x8000 rejection.

**Not covered (each is a hole that hid a finding above):**
- flag bytes **1, 2, 3** payload round-trip (would have caught F1);
- a multi-field record (two flag bytes + origin + angle16) full round-trip;
- origin y/z; pitch; roll; model s16;
- I8 radius path; Frac8 +0xe4 path; F16 scale x/y; Ratio8 counter; +0x150; five floats;
- velocity mask 0x10 (F4);
- sub-epsilon cumulative drift (F2) and frame/sub truncation (F3);
- truncated/underread packet (F6);
- index 0 / 511 / -1 (all three actually round-trip correctly — verified externally);
- remove with trailing payload.

The byte-3 test (`:148-157`) asserts only the mask bit and the local clear; it never reads the
buffer, which is precisely why the missing payload went unnoticed.

Adversarial packets actually tried:
- **two flag bytes + origin + angle16** → writer emitted only one flag byte; reader returned `0`
  (F1). With the fix it would round-trip.
- **remove + 2 junk bytes + a valid next record** → first read consumes 6 bytes and returns 1;
  second read interprets the junk as the next mask and (here) rejects on the leaked `0x8000`
  bit. Trailing bytes are intentional given the zero-length record.
- **index 0 / 511 / -1** → all decode correctly (`0`, `511`, `-1` via `ReadShort` sign
  extension).

---

## 6. Disclosures — PASS with two omissions

All five declared deferrals are genuinely not implemented (none is falsely claimed):

| disclosure | code reality |
|---|---|
| 0x8000 rejected | `:243-244` returns `-1` |
| yaw-discard branch omitted | no cvar branch; yaw always to `+0xa4` (`:263`) |
| ownership only via `is_own` | `:175-176`; no `+0x24` owner resolution |
| remove "scale 2,2" omitted | not applied in `remove_defaults` |
| frame source caller-selected | `use_realtime_frame`/`realtime` params (`:162,210`) |

**Omitted/disclosed-but-incomplete:** the §6.4 `0x10` vocabulary asymmetry (F4) and the
baseline/`lastSent` epsilon rule (F2) are not mentioned at all.

---

## 7. Command results

| command | result |
|---|---|
| `make -C src/engine/net/tests test` | all 5 binaries pass: 33 / 27 / 42 / 37 / 27 checks, **0 failures** |
| `make -C src/engine boundary` | `PAL boundary OK` |
| ASan+UBSan build of `entity_delta_test` | 27 checks, 0 failures, **no sanitizer reports** |
| ASan+UBSan build of adversarial harness | no sanitizer reports; exposed F1–F4 |

---

## Findings summary

| id | severity | location | issue |
|---|---|---|---|
| F1 | **CRITICAL** | `entity_delta.c:182` | flag-byte payload loop uses `<<8*i`; bytes 1–3 set in mask but never written; reader underreads/misparses; bit-27 notification lost forever |
| F2 | **HIGH** | `entity_delta.c:133-135, 222` | no `lastSent` origin; baseline absorbs unsent sub-epsilon origin → slow actors never send position |
| F3 | MEDIUM | `entity_delta.c:78-79, 162-166, 212` | baseline stores untruncated frame/sub while wire truncates → permanent client/server desync |
| F4 | MEDIUM | `entity_delta.c:29` (unused), reader `:238-292` | mask `0x10` (§6.4 velocity) not consumed; hand-built peer packet misparses; undisclosed |
| F5 | LOW | `entity_delta.c:223` | one-shot bit-27 clear keyed on byte-3 mask, fires on unrelated byte-3 changes |
| F6 | LOW | `entity_delta.c:293` | truncated packet leaves entity partially mutated (no rollback) |
| F7 | LOW | `entity_delta.c:242` | `*outIndex` set before `0x8000` rejection |
| F8 | — | `entity_delta_test.c` | coverage is partial; no multi-field/round-trip of bytes 1–3, velocity, drift, truncation, underread, index extremes |

**Recommendation:** do not build on this slice as-is. Fix F1 (one-character-class change) and add
the missing round-trip tests for all four flag bytes and a multi-field record, which would have
caught it; then re-verify. F2 also needs a decision on maintaining a separate last-sent origin.

---

# Re-verify (2026-12-05 UTC) — updated tree, fixes F1–F8

- **Verifier model:** `litellm/deepseek-v4.1-flash`, variant **high** (second independent pass, same subject).
- **Subject:** `entity_delta.c`, `entity_delta.h`, `tests/entity_delta_test.c` at the updated tree.
- **Mode:** read-only. Only this appended section was written; no other file edited, no Ghidra, no vault write.
- **Verdict: PASS WITH FINDINGS.** All seven code fixes are present and behave as claimed at runtime.
  The suite is discriminating for drift (F2), frame truncation (F3-frame), velocity (F4), rollback
  (F6), index publication (F7), and F1 via the bytes 1–2 round-trip. Two claims are **not** locked
  by the suite — byte-3 byte consumption (F1) and sub truncation (F3-sub) — and
  `NetBaseline_FromEntity` still stores raw frame/sub. Details and mutation evidence below.

## Fix-by-fix

| fix | code location | adversarial result |
|---|---|---|
| F1 | writer loop `M_FLAG_BYTE << i` at `:217-219`; reader `:295-301` | **PASS.** Byte 3 now consumes exactly one byte. Probe: base byte3 `0x80` → actor `0x81`, mask `0x08000000`, `len=7`, `buf[6]=0x81`, reader `readPos==len`, dst flags `0x81000000`. With bit 27: payload `0x88`, reader consumes it, dst keeps bit 27, writer clears actor+baseline. A multi-field record (flag bytes 1+2, origin, yaw, angle16) round-trips exactly. |
| F2 | `lastOrigin[3]` in header `:34`; condition `:165-170`; selective `baseline_apply` `:99-130` (origin `:103-107`); init `:72-74` | **PASS.** 0.5/tick, eps 1.0 sends at ticks 3, 6, 9 only; baseline ends at 4.5; post-send 0.5 drift does not move the baseline. The two-term OR is currently degenerate (`origin==lastOrigin` always), but the accumulate-and-send behaviour is correct. |
| F3 | compare `:196-202`; storage `:119-122`; reader `:331-335` | **PASS (frame), PASS at runtime (sub), test gap (sub).** frame 13→baseline 5, then 5 no-resend, 4 resends; frame 13 then 21 no-resend. sub 40→baseline 8, then 8 no-resend; reader receives 8. `NetBaseline_FromEntity` still stores raw frame/sub (see R1). |
| F4 | reader `:306-309` | **PASS.** 3 shorts after origins, before angles; `32767/-32768/0` land sign-correct in `base.velocity`, following yaw `0.75` decodes aligned, `readPos==len`. |
| F5 | writer `:259-262`; reader `:346-347` | **PASS.** Byte-3 send with actor bit 27 clears actor+baseline and keeps bit 24; no byte-3 send leaves bit 27 intact. The `flags & M_FLAG27` guard is logically redundant given `baseline_apply` (see R4), not harmful. |
| F6 | snapshot/alias `:285-288`; commit `:343-349` | **PASS.** Mid-payload underread (origin present, yaw missing) leaves **both** entity origin/yaw and baseline origin unchanged; short header leaves `outIndex`. Suite checks yaw; harness adds origin and baseline. |
| F7 | `:278-284` | **PASS.** `0x8000` → `-1` with `outIndex` still 99; short header → `0` with index still 99. |
| F8 | tests `:148-269` | **PASS with the two gaps above.** Drift, frame truncation, velocity, rollback, index 0/511 covered. Index `-1` is not in the suite (harness confirms it round-trips). |

## New tests are discriminating — mutation evidence

I reverted each fix in a scratch copy (`/tmp`, real sources) and ran the shipped
`entity_delta_test.c`:

| mutant | reverted behaviour | suite result |
|---|---|---|
| M1 | writer loop back to `<< (8*i)` | **2 failures**: bytes 1 and 2 mask/send; bytes 1/2 round-trip |
| M1b | skip only byte-3 emission | **0 failures** — the byte-3 test never reads the buffer |
| M2 | unconditional origin absorb | **3 failures**: both "sub-epsilon drift … leaves the baseline" checks and "accumulated drift is sent" |
| M3 | baseline stores raw frame+sub | **2 failures**: both frame-truncation checks |
| M3b | baseline stores raw **sub** only | **0 failures** — no sub-truncation test |
| M4 | disable the `tmp/btmp` alias | **12 failures**, including "underread leaves the entity untouched" |
| M5 | publish `outIndex` before `0x8000` | **1 failure**: index-publication test |
| M6 | drop `0x10` consumption | **2 failures**: velocity baseline + yaw alignment |
| M7 | drop `flags & M_FLAG27` guard | **0 failures** (and 0 in the harness — redundant) |

Interpretation:
- **F2 drift test is discriminating.** M2 fails it in all three checks, including the baseline
  non-absorption assertion. This is the strongest new test.
- **F3 frame test is discriminating.** M3 fails both checks; storing the truncated value in
  `baseline_apply` is required, not just masking the comparison.
- **F1's byte-3 test is not discriminating.** It asserts only `mask & 0x08000000` and the local
  clear (`:163-172`), never `NetEntityDelta_Read`. M1b passes all 40 checks while byte 3 emits no
  payload. The generic loop *is* pinned by the bytes 1–2 read-back test (M1 fails), but the
  specific "byte 3 now consumes a byte" claim rests on this audit's external probe, not on the
  suite. Add a read-back for the byte-3 record.
- **F3's sub half is untested.** M3b passes all 40 checks; only the harness catches raw-sub
  storage. Add a sub=40 → sub=8 no-resend/read-back case (the harness case is reusable).
- **F4/F6/F7 tests are discriminating** (M5, M6, M4 fail).
- **F5's second clause is redundant**, so M7 is undetectable by construction; the meaningful
  condition (`mask & M_FLAG27`) is exercised by the suite.

## Command results (this pass)

| command | result |
|---|---|
| `make -C src/engine/net/tests test` | huffman 33, sizebuf 27, transport 42, reliable 37, entity_delta **40**, 0 failures |
| `make -C src/engine boundary` | `PAL boundary OK` |
| ASan+UBSan `entity_delta_test` | 40 checks, 0 failures, no reports |
| ASan+UBSan adversarial harness (25 checks) | **25/25 pass**, 0 failures |
| mutation runs M1–M7 | as tabled above |

## Residual observations (not regressions from F1–F8)

- **R1 — `NetBaseline_FromEntity` does not truncate frame/sub** (`:81-82`): it stores the raw
  `+0x130`/`+0x170` bytes while `baseline_apply` stores `&7`/`&0x1F`. Effect: a baseline seeded
  from an out-of-range actor (frame 13 / sub 40) emits one redundant frame record on the first
  delta, then self-corrects; no permanent desync. Mask both at `:81-82` for consistency with the
  F3 claim.
- **R2 — reader `0x10` branch position is an assumption.** Implemented after origins, before
  angles (`:306-309`). §6.4 pins consumption into `baseline[6..8]` but not the branch position
  relative to the angle fields; no writer emits it, so the test defines the order. The header's
  DEFERRED list still does not state this assumption.
- **R3 — remove/respawn baseline reuse (out of F1–F8 scope).** Writer remove (`:154-159`) zeroes
  the actor but leaves `base`; reader remove (`:289-293`) zeroes the entity but returns before
  `*ob = btmp`. If a slot is reused with the stale baseline, a respawn whose fields equal the
  pre-remove baseline produces `mask=0` and the peer's zeroed entity is never refreshed (probe:
  `mask=0`, peer yaw 0.0, server yaw 1.0). No production caller exists yet. Recommend resetting
  the baseline to the removed state (or forcing a full send) on respawn.
- **R4 — `lastOrigin` is redundant today.** `origin` and `lastOrigin` are only ever written
  together (`:103-107`, `:72-74`), so the §6.3 two-term OR collapses to one. Harmless now; they
  must diverge if `origin` ever becomes a client-predicted mirror.

**Re-verify conclusion:** no FAIL. The code fixes are correct; the only actionable items are the
two missing suite cases (byte-3 consumption, sub truncation) and the R1/R3 consistency points.
Top-level verdict remains **FAIL** for the original revision; the updated tree is **PASS WITH
FINDINGS**.
