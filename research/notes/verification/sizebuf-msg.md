# Adversarial verification — netcode sizebuf / MSG_* primitive layer

- **Subject:** `src/engine/net/sizebuf.c/.h`, `src/engine/net/tests/sizebuf_test.c`,
  `src/engine/net/tests/Makefile` (new, untracked layer)
- **Authority:** `research/notes/analysis/netcode.md` §1.1 and §2 only; retail decomp
  `MSG_*` `0x42b680`–`0x42c25f` (exported Ghidra dump), cross-checked read-only against
  `research/bin/tnp_z_extract/tnp.exe` for signedness and conversion helpers.
- **Verifier:** `litellm/deepseek-v4.1-flash` (independent model from the drafter).
- **Date:** 2026-12-05
- **Scope:** read-only. No Ghidra workspace mutation, no vault, no git, no edits outside this file.
- **Commands run:** `make -C src/engine`; `make -C src/engine boundary`;
  `make -C src/engine/net/tests test`.

## Verdict

**CONDITIONAL PASS — not a safety failure, but not retail-faithful in five edge/error
behaviours. Do not wire the message layer on top of it until F1–F3 are fixed or explicitly
dispositioned.**

The in-domain wire format (little-endian byte/short/long/float, NUL string, raw block, and
non-negative fixed-point values that the game actually writes) matches retail. Build, boundary,
and tests are clean (20/0, Huffman still 33/0). The divergences are concentrated in the read-side
signedness, angle wrap, under-read results, discard, and malformed-string handling — exactly the
corners the tests do not cover, and several are papered over by over-broad claims in the note and
the header.

## Findings

### F1 — MEDIUM — fixed-point readers sign-extend; retail zero-extends

`Msg_ReadI8` / `Msg_ReadFrac8` / `Msg_ReadRatio8` / `Msg_ReadF16` cast the byte through
`int8_t` (`sizebuf.c:203-208,211-213`), so bytes `0x80..0xFF` decode to `-128..-1`. Retail
readers load the byte, mask `& 0xFF`, and `fildl` (zero-extend) before scaling:
`MSG_RI8 @0x42c030` (`and $0xff` at `0x42c05a`, `fildl`), `MSG_RFrac8 @0x42c0a0`
(`0x42c0e6`), `MSG_RRatio8 @0x42c100` (`0x42c146`), `MSG_RF16 @0x42bf80`
(`0x42c005`/`0x42c00a`). The writers do truncate to a signed char (`(char)`), so retail's
own writer/reader pair is asymmetric for `>=0x80`; the port "fixes" it into a symmetric signed
pair. Consequence: a port reading a retail stream that contains `0x80..0xFF` decodes a different
value than retail. In practice the four call sites are in non-negative domains (radius/height,
fraction `[0,1]`, positive scale, positive counter), so runtime impact is contained; the
`sizebuf_test.c:56,59,63,66` negative round-trips assert behaviour retail does not have.

### F2 — MEDIUM — angle writers omit `AngleNormalizeRadians`

Retail `MSG_WA @0x42b6e0` and `MSG_WA16 @0x42b730` call `AngleNormalizeRadians` before encoding
(decomp lines 36064 / 36091; `AngleNormalizeRadians @0x43fc10` reduces to `[-π, π)` via a
`2π` loop). The port encodes raw `radians` (`sizebuf.c:101,107`). For inputs at/over `+π` the
two diverge: `a = +π` normalises to `-π` in retail (byte 0), but the port emits `255` for
`MSG_WA` and `whole=255` for `MSG_WA16`, decoding back to `+π`; larger angles wrap the high bits
of `whole` in `Msg_WriteByte` and produce a wrong low-precision angle. The note §2.1 omits the
normalisation step, and the test only round-trips `0.0f` (`sizebuf_test.c:54-62`).

### F3 — MEDIUM — `Msg_ReadAngle` violates its own under-read contract

`Msg_ReadAngle` (`sizebuf.c:191-194`) reads a byte (which returns `0` on under-read) and then
applies the decode formula, returning `-π`, not `0`. Retail `MSG_RA @0x42bc00` returns
`0.0` on failure (`CON_Printf("MSG_RA: Read past buffer"); cursize=0; return 0.0`). The header
claims "readers return 0 and set underread" (`sizebuf.h:7,45`). `Msg_ReadAngle16`
returning `-π` on failure does match retail `MSG_RA16` (which applies the formula to two zero
bytes), but it also violates the blanket header claim; the claim should be narrowed. The only
under-read test is `Msg_ReadByte` (`sizebuf_test.c:50`).

### F4 — LOW — under-read "poisoning" not reproduced

Every retail reader sets the remaining-count field to `0` on failure (`MSG_RA`, `MSG_RC`,
`MSG_RS`, `MSG_RL`, `MSG_RF`, `MSG_RSTR`, `MSG_RB`, `MSG_RA16`, `MSG_RF16`, `MSG_RI8`,
`MSG_RFrac8`, `MSG_RRatio8`), so after one failed read *all* subsequent reads on that message
fail. The port only sets a sticky `underread` flag and leaves `len`/`readPos` intact
(`sizebuf.c:39-47`); a later read whose bounds still fit will succeed. The cursor is correctly
not advanced (retail likewise does not advance the data pointer), but the poisoning is missing
and undisclosed. Impact is low until the layer is wired to message handlers that continue after
a failed read.

### F5 — LOW — `Msg_Discard` is destructive; retail only logs

Port `Msg_Discard` sets `len = readPos` (`sizebuf.c:27,84-85`). Decompiled `MSG_Discard
@0x42c200` only hex/char-dumps the remaining bytes and leaves `data`/`cursize` untouched; it
does not drop anything. The note §2.2 ("drops remaining bytes") is not what the binary does.
The sole retail caller does not re-read afterwards, and the port is unwired, so this is
currently benign, but the port's semantics and the note's description should be reconciled.

### F6 — LOW — unterminated string returns success

`Msg_ReadString` scans only to `len`; if no NUL is present it still NUL-terminates the
destination and returns `1` (`sizebuf.c:172-179`). Retail `MSG_RSTR @0x42be60` requires a NUL
within `maxsize` *and* within the remaining count, otherwise prints `MSG_RS: Read past buffer`,
zeroes the remaining count, and fails. The port is safer (no OOB scan) but is not a faithful
error sink for a malformed message. No test covers a string with no terminator.

### F7 — LOW — signed overflow in bounds arithmetic

`msg_reserve` / `msg_need` compute `sb->len + n` and `sb->readPos + n` as `int`
(`sizebuf.c:31,41`). Retail uses unsigned addition (`cursize + n <= (uint)maxsize`) which wraps
and therefore fails the guard. The port's signed overflow is undefined behaviour and could pass
the guard if `cap` approaches `INT_MAX`. Real buffers are small; use subtraction
(`n > cap - len`) or unsigned to remove the hazard.

### F8 — INFO — writer edge inputs silently ignored

`Msg_WriteBuf` treats `len <= 0` as a successful no-op and a non-NULL `data == NULL` as a silent
drop without setting `overflow` (`sizebuf.c:91-97`). Retail `MSG_WBUF` takes an unsigned length
(a negative int becomes huge and overflows/drops) and would fault on NULL. Safer, but not
disclosed. `Msg_WriteString(NULL)` likewise writes a single NUL where retail would fault.

### F9 — INFO — two-byte helpers can partially write

`Msg_WriteAngle16` / `Msg_WriteF16` issue two independently guarded byte writes
(`sizebuf.c:105-112,120-126`), so with exactly one byte of slack they write the first byte and
drop the second — matching retail's two independent guards, but contradicting a naive reading of
"writers drop on overflow". This partial-write case is untested.

### F10 — INFO — authority note contradicts itself on fatality

`netcode.md` §1.1 first says the overflow/under-read guards are non-fatal (drop / return 0) and
then asserts "These are fatal errors, not recoverable ones — a port must preserve that… hard
abort." The port follows the non-fatal reading, which matches the binary guards and the task
context; the contradictory sentence should be removed or scoped to the message-size-ceiling
path only.

### F11 — INFO — unwired state not disclosed in source

No non-test caller references the layer (`grep` over `src/` finds none), and `sizebuf.o` is
pulled into `tnp_engine` only by the engine Makefile's `*/*.c` wildcard. The header does not say
"unwired"; only the task context does. Harmless, but a reader of the source cannot tell.

## Verified

- `make -C src/engine`: builds; `nm tnp_engine` contains `Msg_*`; `sizebuf.o` is current.
- `make -C src/engine boundary`: `PAL boundary OK` (no platform symbols introduced).
- `make -C src/engine/net/tests test`: sizebuf 20/0, Huffman 33/0.
- `byte/short/long` little-endian write/read; float raw bits via `memcpy`; NUL string; raw block;
  positive-domain round-trips.
- Fixed-width overflow drops the write; `WriteString`/`WriteBuf` check the full length before
  copying (all-or-nothing) and `WriteBuf` is a dword/byte copy equivalent to retail `MSG_WBUF`.
- Readers do not advance the cursor on failure (matches retail not advancing the data pointer);
  `MSG_ReadByte/Short/Long/Float` return `0` on under-read.
- `MSG_WA16` / `MSG_RA16` formulas and unsigned byte handling match retail for in-range angles;
  `MSG_WA`/`MSG_RA` constants match for in-range inputs.
- Writer low-byte truncation matches retail's `(char)` stores for all fixed-point writers.
- `Msg_StartRead`/`Msg_Clear` cursor semantics are equivalent to retail's write/read reuse of the
  single `cursize` field; `Msg_Shuffle` no-op is a valid adaptation because port reads always use
  `base + readPos`.

## Not verified

- `trunc` vs round-to-nearest in the CRT conversion path. The writers call
  `FUN_004ad270` then `CRT_FloatToInteger @0x43e510` (`fistpll`), and `FUN_004ad270` internally
  uses `_controlfp` + `frndint` + a ±1 correction. The note's "trunc" and the port's C casts are
  consistent, but I could not conclusively prove the active x87 rounding control at the call
  sites; treat "trunc" as unconfirmed.
- Exact float-boundary equality: retail computes `MSG_WA16`/`MSG_WF16` in x87 extended
  precision (`float10`), the port in 32-bit `float`; an off-by-one byte at a rounding boundary
  is possible and untested.
- Runtime consequences of F4/F5: no wired caller exists, so no behaviour was observed.
- Whether any downstream protocol depends on the retail signedness quirks in F1 (the in-domain
  call sites suggest not).

## Overstated

- `netcode.md` §2.2 "each reader's decode formula is the exact algebraic inverse of its writer's
  encode formula" — false for `I8`/`Frac8`/`Ratio8`/`F16` at bytes `>= 0x80`: writers store a
  signed char, readers zero-extend.
- `netcode.md` §2.1 "trunc" — not independently confirmed from the binary conversion path.
- `netcode.md` §2.2 `MSG_Discard` "drops remaining bytes" — the binary only logs them.
- `sizebuf.h:7,45` "readers return 0 on under-read" — false for `Msg_ReadAngle` (`-π`) and
  `Msg_ReadAngle16` (`-π`).
- `sizebuf.h:6-8` "the wire encoding is identical" — true for the values retail actually writes,
  not for negative/out-of-range inputs or the read-side signedness.

## Sizebuf fixes re-verification

- **Verifier:** `litellm/deepseek-v4.1-flash`. **Scope:** read only `sizebuf.c`, `sizebuf.h`,
  and the changed `sizebuf_test.c`; ran the three commands. No other edits.
- **Build evidence:** `make -C src/engine` rebuilt `sizebuf.o` and relinked `tnp_engine` (mtime
  advanced; `msg_angle_norm` and `fmodf@GLIBC_2.38` present in the binary), so `-lm` is linked.
  `make -C src/engine boundary`: `PAL boundary OK`. `make -C src/engine/net/tests test`:
  sizebuf **25/0**, Huffman **33/0**.

### Status of the prior findings

| ID | Status | Evidence |
|----|--------|----------|
| F1 | **FIXED** | `Msg_ReadI8/Frac8/Ratio8/F16` now use `Msg_ReadByte` directly (`sizebuf.c:231-242`); zero-extension matches retail `& 0xff`/`fildl`. Tests assert `I8 -3 -> 253` and `F16 -1.5 -> 255.5` (`sizebuf_test.c:64,67`), both pass. |
| F2 | **FIXED (finite)** | `msg_angle_norm` applies `fmodf` to `[-π,π)` (`sizebuf.c:58-64,116-130`); `+π -> -π` test passes (`sizebuf_test.c:71-74`). Non-finite residual N2. |
| F3 | **FIXED** | `Msg_ReadAngle` pre-checks `msg_need` and returns `0.0f` (`sizebuf.c:213-219`); test at `sizebuf_test.c:75-76` passes. |
| F4 | **FIXED (normal paths)** | Failed `msg_need` sets `poisoned` and all multi-byte/angle/string reads re-check it (`sizebuf.c:45-55`); test `sizebuf_test.c:90-97` passes. Bypass residuals N1. |
| F5 | **FIXED (code/test); header stale** | `Msg_Discard` is a no-op (`sizebuf.c:32-33`); `len` unchanged test passes. But `sizebuf.h:32` still says "drop unread bytes" — N4. |
| F6 | **FIXED** | No-NUL scan sets `out[0]='\0'`, `underread`, `poisoned`, returns 0 (`sizebuf.c:198-201`); test `sizebuf_test.c:99-104` passes. Partial-buffer residual N3. |
| F7 | **FIXED** | Bounds are now subtraction-based: `n > cap - len` and `n > len - readPos` (`sizebuf.c:37,49`); no signed sum. |
| F8/F9 | **unchanged INFO** | `Msg_WriteBuf` still silently ignores `len<=0`/NULL (but with the new zero-extension readers this is still non-wire); `WA16`/`WF16` still write two independently guarded bytes. |
| F10 | **unchanged** | Note §1.1 contradiction not re-read/edited in this pass (out of the requested file scope). |
| F11 | **FIXED** | `sizebuf.h:10` now says "Not yet wired to message dispatch." |

### New defects / residuals (none blocking)

- **N1 — LOW — poison is not universal.** `Msg_ReadBuf` returns success for `len <= 0`
  before `msg_need` (`sizebuf.c:206`), and `Msg_ReadString` short-circuits on
  `out == NULL || cap < 1` before `msg_need`, setting only `underread` (`sizebuf.c:185-189`).
  So after a poison, a zero-length `ReadBuf` still returns 1, and an argument-error `ReadString`
  sets `underread` without poisoning while later reads can still succeed. This contradicts the
  header's blanket "a failed read poisons the rest" (`sizebuf.h:7-9`). Normal wire/short reads
  are all covered.
- **N2 — LOW — non-finite angle inputs.** `fmodf(NaN, 2π)` and `fmodf(±inf, 2π)` yield NaN;
  `msg_angle_norm` propagates it and the subsequent `(int)NaN`/`(int)±inf` in
  `Msg_WriteAngle`/`Angle16` is undefined behaviour. A retail `while`-loop normaliser would spin
  on `±inf`; the port terminates but with an undefined byte. Add an `isfinite` guard/clamp (or
  document that angles are always finite) and test NaN/±inf.
- **N3 — INFO — string partial output.** On the no-NUL failure path, scanned bytes remain at
  `out[1..n-1]`; only `out[0]` is zeroed (`sizebuf.c:198`), so the C string is empty but the
  caller buffer is partially modified. Test checks only `str[0]` (`sizebuf_test.c:103`).
- **N4 — INFO/DOC — stale `Msg_Discard` comment.** `sizebuf.h:32` still documents "drop unread
  bytes" although the implementation is a no-op and the test asserts `len` is unchanged. Update
  the declaration comment to "log-only in retail; no-op here."
- **N5 — INFO — test gaps.** Negative `Frac8`/`Ratio8` asymmetry, `Angle16 +π` normalisation,
  `Msg_ReadAngle16` under-read (`-π`, retail), NaN/±inf angles, and zero-length `ReadBuf` after
  poison are untested. I8/F16 zero-extension and `+π`/WA are covered.
- **N6 — INFO — poison reset.** `Msg_StartRead` does not clear `poisoned` (`sizebuf.c:30`);
  reusing a poisoned buffer for a new message requires `Msg_Clear`/`Msg_Init`. Retail also cannot
  re-read after `cursize=0` without rewriting, so this is consistent, but it is undocumented.
- **N7 — carry-over NOT VERIFIED.** `trunc` vs round-to-nearest in the CRT conversion path is
  still unresolved; the new `F16 -1.5 -> 255.5` expectation assumes truncation
  (`whole=-1`, `frac=-128 -> 0x80`).

### Re-verification verdict

**PASS WITH MINOR FINDINGS — the F1–F7 fixes hold and are build/test verified; no blocking
defect. Address N1/N2/N4 and the N5 test gaps opportunistically before the message layer relies
on poison semantics or abnormal angle inputs.** Core in-domain wire format and the corrected
retail asymmetry now match.
