# Verification: is the sentinel-RLE codec in `src/asset/vpk.c` independent of `original/VPACK.CPP`?

Reviewed by: **litellm/deepseek-v4.1-flash, variant high** (adversarial verifier; no source edited).
Date: 2026-12-23. Scope: technical text/behaviour comparison, not legal advice.

## Verdict

**Yes, the codec in `src/asset/vpk.c` is an independent expression of the format.** I found no
copied protected expression from `original/VPACK.CPP` (and no copied original text in the notes, docs
or tests listed below). Every similarity I could find is either a constant/step forced by the on-disk
stream format, or a semantic rule that the format-compatible byte stream requires. The control-flow
structure, decomposition, data flow, variable names, comments, idioms and literal expressions are
different from the original in all four codec functions.

One qualification: this is a comparison of the text present in this tree. The original directory here
contains only `VPACK.CPP`; the "headers which state no licence" mentioned in the brief are **not
present**, so I could not inspect them. `VPACK.CPP` itself carries no licence header, only the banner
string `Version 2.2 (c) 1997 Raven Software Corp.` (`original/VPACK.CPP:934`).

## Files compared

- New: `src/asset/vpk.c:74-222` (codec), declarations in `src/asset/vpk.h:128-153`.
- Original: `original/VPACK.CPP:736-765` (`ChooseSentinel`), `:770-863` (`Compress`), `:865-912`
  (`Decompress`).
- Previous port for contrast: `old/vpk.c:73-197` (and its gate is absent; old is close in expression
  to the original).
- Size gate: not in `src/asset/vpk.c`; it lives at `tools/assets/src/vpk.c:373-382`.
- Prose/tests checked: `research/notes/formats/rle-codec.md`, `src/asset/README.md`,
  `tools/assets/README.md`, `tools/assets/FIXES.md`, `src/asset/tests/test_asset.c`,
  `tools/assets/tests/test_core.c`, `tools/assets/tests/test_author.c`,
  `tools/assets/tests/run_asset_tests.sh`.

## What the format forces, and what an author was free to choose

Forced by the byte format / shipped-stream compatibility (not protectable expression by themselves):

- Prefix: byte 0 is the escape group `0..7`; byte 1 is `01`; bytes 2..5 are the uncompressed size as
  a little-endian 32-bit unsigned value; tokens start at offset 6. The smallest stream is 7 bytes.
- Group split: `base = 32*g`; a token byte `t` is a run iff `t` lies in `base..base+31`, with copy
  count `t-base`, followed by one value byte; otherwise `t` is a literal. A data byte in the escape
  group cannot be a literal and is emitted as a run (including count 1). Maximum count is 31.
- Terminator byte `0x97` follows the tokens once the declared output size has been produced; the
  decoder is output-driven, so bytes after `0x97` are ignored. A run may overshoot the declared size
  and is rejected; runs of zero copies are accepted.
- Encoder policy needed to reproduce the shipped bytes (documented in `rle-codec.md`): choose the
  least-used group, lowest index on ties; split data into maximal equal-byte pieces of at most 31;
  emit runs for pieces of 2..31 and literals for non-escape pieces of 1; emit the `00 00` lead-in
  when the group is 0 and the data starts with a non-`00` byte; emit `0x97` at the end.
- Compression allowlist `.SFD`/`.TEX` and the "strictly more than one quarter saved" gate, if
  byte-exact repack is the goal.

Free choices (the new code goes its own way):

- How to decompose the codec into functions and whether size query shares the decode body.
- Loop shape: output-cursor loop with token-at-a-time `if/else` (original) vs. output countdown with
  batched literals and one run per round (new).
- Run test: `(input[n] >> 5) == sentinel` and `input[n] & 31` (original) vs. `byte - base < 32`
  (new).
- Compressor state machine (`repCount`/`repVal`) vs. maximal-piece scan.
- Bounds/safety checks, use of `memset`, the four-store short-run path, capacity accounting, and
  variable names.
- How the lead-in is produced: emergent from `repVal = 0` in the original state machine vs. an
  explicit `if (group == 0 && *in != 0)` branch in the new compressor.
- Size-gate arithmetic (percent expression vs. 64-bit cross-multiplication).

## Function-by-function

### `vpk_rle_choose_sentinel` — independent (semantics forced; expression independent)

Original (summarised, exact fragments):

```c
dword sentCounts[8];
byte *ptr = input;
byte sentinel = 255;
...
for (i=0;i<8;i++) { sentCounts[i] = 0; }
for (i=0;i<iSize;i++,ptr++) { sentCounts[(*ptr)>>5]++; }
min = 0xFFFFFFFF;
for (i=0;i<8;i++) {
    if (sentCounts[i] < min) { min = sentCounts[i]; sentinel = i; }
}
```

New:

```c
size_t population[GROUPS] = {0};
int group, emptiest = 0;
...
while (inlen > 0) population[in[--inlen] / GROUP_SPAN]++;
for (group = 1; group < GROUPS; group++) {
    if (population[group] < population[emptiest]) emptiest = group;
}
return emptiest;
```

Side-by-side similarities: both histogram eight buckets and take the strict minimum with the lowest
index winning a tie. That is exactly the rule in `rle-codec.md` §3 ("the group with the fewest data
bytes ... the lowest number wins"); it is also the obvious implementation. The expressions differ:
reverse `while` over `in[--inlen]` and division `/ GROUP_SPAN` (32) vs. forward loop with a `ptr` and
`>> 5`; comparing to `population[emptiest]` vs. a separate `min = 0xFFFFFFFF`; `size_t` vs. `dword`
counts; `GROUP_SPAN`-named constant vs. magic `5`/`8`; helper is a free function, not a private
class method. No line, comment or identifier (other than the concept "sentinel" in the public API
name, inherited from the old port) is shared with the original.

### `vpk_rle_decompressed_size` — independent (format checks forced)

Original does this inside `Decompress` via a `writeOutput` flag:

```c
byte sentinel = input[0];
if ((sentinel > 7) || (input[1] != 1)) { return(0); }
oSize = *((dword *)&input[2]);
if (!writeOutput) { return(oSize); }
```

New splits it into its own function:

```c
if (in == NULL || inlen < PREFIX_SIZE) return VPK_ERR_REJECTED;
if (in[0] >= GROUPS || in[1] != 1) return VPK_ERR_REJECTED;
size = rd32(in + 2);
#if LONG_MAX < UINT32_MAX
    if (size > LONG_MAX) return VPK_ERR_REJECTED;
#endif
return (long)size;
```

Similarities: the group range check, the `01` marker check at offset 1, and reading an unsigned
32-bit size at offset 2 are format-forced. The expression differs: separate public function (rather
than a mode flag), explicit `inlen < 6` guard (the original reads six bytes unconditionally), byte
assembly `rd32` instead of a native `dword` cast, `>= 8` instead of `> 7`, and a `LONG_MAX` guard for
32-bit `long` hosts. No copied text.

### `vpk_rle_decompress` — independent (output-driven semantics forced; structure different)

Original:

```c
n = 6;//2 for sentinel and marker, 4 for the output size
sptr = ptr;
while (ptr < (sptr+oSize))
{
    if (n >= iSize) { return(0); }
    if ((input[n] >> 5) == sentinel)
    {
        ch = input[n+1];
        for (i=0;i<(input[n]&31);i++) { *ptr = ch; ptr++; }
        n += 2;
    }
    else { *ptr = input[n]; ptr++; n++; }
}
if ((input[n] != 0x97) || (ptr != (sptr+oSize))) { return(0); }
```

New:

```c
while (missing > 0) {
    size_t left = missing < unread ? missing : unread;
    const size_t limit = left;
    unsigned copies = GROUP_SPAN;
    uint8_t value;

    while (left > 0) {
        const uint8_t byte = *in;
        copies = byte - base;
        if (copies < GROUP_SPAN) break;
        *out++ = byte;
        in++;
        left--;
    }
    missing -= limit - left;
    unread -= limit - left;
    if (missing == 0) break;

    if (unread < 2 || copies > missing) return VPK_ERR_REJECTED;
    value = in[1];
    if (copies <= SHORT_RUN && missing >= SHORT_RUN) {
        out[0] = value; out[1] = value; out[2] = value; out[3] = value;
    } else {
        memset(out, value, copies);
    }
    out += copies;
    missing -= copies;
    unread -= 2;
    in += 2;
}
if (unread == 0 || *in != VPK_RLE_TERMINATOR) return VPK_ERR_REJECTED;
```

Similarities and why they are forced or structural only:

- `in[1] != 1`, group range 0..7, `PREFIX_SIZE = 6`, `0x97`: format constants.
- Token vs. literal decision: `byte - base < 32` is algebraically the same predicate as
  `(byte >> 5) == sentinel` for `base = 32*sentinel`; the meaning (a token in the escape group is a
  run) is format-forced. The expression is different.
- Run encoding `base + count` vs. `(sentinel << 5) + count`, and `0x97` terminator: format-forced.
- Output-driven termination (loop until the declared size is produced, then require `0x97`, allowing
  trailing bytes): documented in `rle-codec.md` §4 as observable decoder behaviour. New expresses it
  with `missing`/`unread` counters and `unread == 0 || *in != ...`; the original uses
  `ptr/sptr+oSize` and `input[n] != 0x97 || ptr != sptr+oSize`. Different control-flow structure.

Differences that show independent authorship:

- New batches consecutive literals in an inner loop, then processes at most one run per outer
  iteration; original processes one token per iteration.
- New subtracts `base` instead of shifting and masking (`& 31`).
- New rejects a run overshooting `missing` *before* writing; the original writes the whole run and
  only notices the output-pointer overshoot after the loop (a buffer overflow the new code avoids).
- New guards reading a run's value byte (`unread < 2`); the original checks only `n >= iSize` before
  a token and can read `input[n+1]` past the end on a truncated stream.
- New checks the output buffer capacity (`(size_t)size > outcap`) up front, which the original's
  API does not even take.
- New uses `memset` and a four-store fast path; the original uses a byte-at-a-time `for` loop.
- New's result convention and error return (`-1` / `VPK_ERR_REJECTED`) come from the spec/old port,
  not from the original's `return(0)`.

No comments, variable names, or literal expressions are copied (`n = 6;//2 for sentinel...` has no
counterpart in the new code; `INPUT`/`sptr`/`oSize`/`ch` do not exist there).

### `vpk_rle_compress` — independent (token policy forced by byte-exactness; flow, naming and lead-in branch new)

Original state machine:

```c
byte repCount;
byte repVal;
...
repCount = 0;
repVal = 0;
while (n < iSize)
{
    if (input[n] == repVal) {
        if (repCount == 31) {
            ptr[0] = (sentinel << 5) + 31;
            ptr[1] = repVal;
            ptr += 2;
            repCount = 0;
        }
        repCount++;
    } else {
        if ((repCount > 1) || ((repVal >> 5) == sentinel)) {
            ptr[0] = (sentinel << 5) + repCount;
            ptr[1] = repVal;
            ptr += 2;
        } else if (repCount > 0) { ptr[0] = repVal; ptr++; }
        repCount = 1;
        repVal = input[n];
    }
    n++;
}
...
ptr[0] = 0x97;
```

New maximal-piece scan:

```c
while (inlen > 0) {
    const uint8_t value = *in;
    const unsigned longest = inlen < LONGEST_RUN ? (unsigned)inlen : LONGEST_RUN;
    unsigned piece = 1;

    while (piece < longest && in[piece] == value) piece++;
    in += piece;
    inlen -= piece;

    if (piece > 1 || value - base < GROUP_SPAN) {
        if (stop - out < 2) return 0;
        *out++ = (uint8_t)(base + piece);
    } else if (out == stop) {
        return 0;
    }
    *out++ = value;
}
*out++ = VPK_RLE_TERMINATOR;
```

Similarities that the format/byte-exact requirement forces:

- Maximum count 31 (`LONGEST_RUN = GROUP_SPAN - 1` vs. `repCount == 31`).
- Rule "run token iff piece length > 1 or the value is in the escape group"
  (`piece > 1 || value - base < GROUP_SPAN` vs. `repCount > 1 || (repVal >> 5) == sentinel`).
  This is the token stream's semantic rule (a single escape-group byte must be encoded as a run of
  1), not a copied expression; the predicates are written in different algebra.
- Token bytes `base + piece` vs. `(sentinel << 5) + repCount`, the prefix layout
  (`out[0] = group; out[1] = 1; wr32(out + 2, inlen)` vs. `ptr[0] = sentinel; ptr[1] = 1;
  *((dword *)ptr) = iSize`), and `0x97` are format-forced encodings.

Differences showing independent expression:

- The original is a running-run state machine that flushes a pending run when the next byte changes;
  the new one cuts maximal pieces in an explicit scan, then emits small pieces/literals. No
  `repCount`/`repVal` state, counters or flush-on-change logic exist in the new code.
- The lead-in `00 00` is **not written by an explicit branch in the original**. It emerges because
  `repVal` starts at `0` and the flush condition sees `(0 >> 5) == sentinel` when `sentinel == 0`.
  The new code writes it deliberately:
  `if (group == 0 && *in != 0) { ... *out++ = 0; *out++ = 0; }`.
  That is a new expression of an observed property in `rle-codec.md` §3, not a copy of original
  lines (and it has its own capacity check `stop - out < 2`).
- New checks the output buffer (`stop = out + outcap - 1`) on every write and reserves the last byte
  for the terminator; original relies on a caller-computed size and writes through `ptr` without
  capacity checks, and uses a `writeOutput` flag for a size-only pass. The new API is single-pass and
  writer-side.
- New writes 32-bit size through `wr32` (endian-safe) rather than a `dword` cast; refuses empty
  input and inputs over 32 bits (`inlen > UINT32_MAX`); original would emit a zero-length stream for
  empty input.
- No shared identifiers, comments, or line structure (`repCount`, `repVal`, `writeOutput`, `n`,
  `ptr` do not appear in the new compressor).

Empirical cross-check: I compiled the new compressor and `old/vpk.c` separately and ran the same
deterministic harness over 12 data patterns × 15 lengths (1..8192) × 20 trials each (1,800 cases).
Both produced **identical compressed bytes** (`total_compressed=1559283`, hash
`e1184e48e4d6da65`). The byte stream is therefore behaviourally the same as the prior port in all
tested cases, while the source expression is not.

### Size gate — independent (semantics equivalent; expression deliberately different)

Original (`original/VPACK.CPP:384-385`, `:419-420`):

```c
if ((100-(compSize*100/(int)sFile.size)) > 25) // will we get > 25% compression?
```

New (`tools/assets/src/vpk.c:373-380`):

```c
if (allow_compress && len > 0 && vpk_ext_is_compressible(norm)) {
    ...
    if (csz > 0 && 4 * (uint64_t)csz < 3 * (uint64_t)len) {
```

The threshold's meaning (strictly more than a quarter saved) is a shipped-file compatibility rule,
described in `rle-codec.md` §5. The original's integer-percent expression is algebraically equivalent
to `4*comp < 3*size` for positive sizes (`100 - floor(100*comp/size) > 25` ⇔
`floor(100*comp/size) < 75` ⇔ `100*comp < 75*size`), so this is not a behavioural difference. The
new expression is a 64-bit cross-multiplication that avoids division by zero and overflow, and is in
a different file with different context; the note explicitly records that a naive
whole-percent rounding rule would be wrong. No text copied. There is **no size gate in
`src/asset/vpk.c`** itself.

### `vpk_ext_is_compressible` — independent (semantics forced by allowlist)

Original tests `M_IsFileExtension(sFile.name, "SFD") || ... "TEX"` twice inside `ArcScan`; new uses a
single shared helper with `strrchr(name, '.')` + `ascii_caseeq`. The `.SFD`/`.TEX` set is the format
allowlist; the helper, case folding and expression are new.

## Notes, READMEs, FIXES and tests: copied original text check

I searched the listed files for original code fragments, comments, identifiers and strings
(`repCount`, `repVal`, `ChooseSentinel`, `writeOutput`, `sptr`, `oSize`, `iSize`, `VPACK.CPP` prose
such as "output count with sentinel followed by value", "VPK Pack file...", "Complete rewrite",
"Raven Software", etc.).

- `research/notes/formats/rle-codec.md`: original prose; describes the format with worked examples.
  It explicitly says "Neither the recovered packer source nor the earlier C code was used." I cannot
  prove that process claim from text alone, but the text contains no original comments, identifiers or
  code expressions. Its terminology ("escape group", "lead-in") differs from the original's
  "sentinel"/`repVal` wording.
- `src/asset/README.md`: original prose, no original code or comments. The fragment `oSize` at
  line 50 is discussion of the old/new decoder contract, not copied code. Provenance paragraph
  states the codec is written from `rle-codec.md`.
- `tools/assets/README.md`: original prose. Codec notes describe format behaviour; no original
  comments or code.
- `tools/assets/FIXES.md`: new review notes. It names old-port/original identifiers (`sptr`, `oSize`,
  `iSize`, `CCompressor::Decompress`, `0x97`) when describing a past defect and the old stricter
  terminator rule (`if (n + 1 != inlen) return -1;`). Those are citations of the old port's bug
  analysis and behavior, not copied original source expression; no original comment block or code
  routine is reproduced.
- `src/asset/tests/test_asset.c`: synthetic tests derived from `rle-codec.md` examples and the public
  API; no original identifiers or comments. The byte arrays are format examples, not source text.
- `tools/assets/tests/test_core.c`, `test_author.c`, `run_asset_tests.sh`: tests and shell
  orchestration; codec tests use the public API and `rle-codec.md` rules/values; no original code
  fragments. (`RLE` in `test_author.c` refers to TGA/BMP image RLE, which is unrelated to VPK.)

`old/vpk.c` is the contrast case: it copies the original's *expression* much more closely, e.g.
`unsigned repCount = 0, repVal = 0;` and the `repCount`/`repVal` flush machine
(`old/vpk.c:158-190`) and the decoder comment/loop shape
(`n = 6; /* sentinel + marker + dword size */`, `if ((in[n] >> 5) == sentinel)`,
`in[n] & 31`, `old/vpk.c:121-139`). The new file has none of those identifiers or that shape,
which is a useful control showing the rewrite really did replace the codec expression rather than
rename it.

## Attempts to break the new code (hostile inputs, sizes, overlap)

All tests were run against `src/asset/vpk.c` with
`gcc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra`; harnesses were kept in
`/tmp/kilo/rleaudit`, no source in the tree was edited.

- **Round-trip / compressor bounds:** 1,800 deterministic cases across all-zero, all-`0x41`,
  random, group-0-only, `0x97`-only, mixed group, 32-byte period, 31-byte period, sparse-`0xFF`,
  long-run-with-breaks, high-group and all-group patterns, lengths 1..8192. All round-tripped
  byte-exactly; compress at exact `clen` capacity succeeded, and `clen-1` capacity returned 0. No
  ASan/UBSan report.
- **Hostile decoder streams:** 200,000 random inputs (lengths 0..79) with mixed invalid/valid
  headers, random declared sizes and random output capacities, plus targeted cases: `inlen` 5,
  zero-size with/without terminator, `out==NULL` with size 0/1, sentinel 8, marker not 1, size
  `0xFFFFFFFF` and `0x80000000` with small output buffer, run-of-zero mid-stream, run token without
  value, overshooting run, exact-31 run, run-then-literal. All behaved as documented: rejected
  cleanly or returned the declared size, never wrote past `outcap`, no sanitizer findings.
- **32-bit sizes:** on this 64-bit build `vpk_rle_decompressed_size` returns `4294967295` for
  `00 01 FF FF FF FF` (valid size query) and `vpk_rle_decompress` rejects it when `outcap` is smaller.
  The `LONG_MAX < UINT32_MAX` guard is present for 32-bit `long` hosts but I did not run a 32-bit
  build. A size of 0 with terminator returns 0; size 0 with only 6 bytes rejects.
- **Terminator/trailing bytes:** confirmed the decoder requires `0x97` after the declared size and
  ignores trailing bytes; a truncated stream rejects under all tested truncations. This matches
  `rle-codec.md` §4 and the original's output-driven behavior (without the original's OOB read on
  truncated runs).
- **Overlapping buffers:** not supported by the API (it does not document overlap as allowed). In
  my test, decoding with `out == in` returned `-1`; `out == in+6` returned `-1` with corrupted
  output; `out == in+1` returned `-1`; compressing with `out == in` returned success and a stream
  that did not round-trip because output overwrote unread input. No memory safety violation, but
  callers must not overlap input and output. If overlap safety is desired, it should be documented or
  enforced; it is not a copied-original issue.

## What I did NOT verify

- I did not inspect original headers: none are present under `original/` (only `VPACK.CPP`), so the
  statement in the brief that headers "state no licence" could not be checked.
- I did not compile or execute `original/VPACK.CPP` (MSVC/Windows headers, `CCompressor` class); the
  behavioural comparison used a faithful reading of it plus the previous port `old/vpk.c`, which is
  textually very close to the original codec.
- I did not independently establish the historical provenance claimed by `rle-codec.md` ("neither
  the recovered packer source nor the earlier C code was used"). Text comparison cannot prove how a
  human/agent produced the new file, only that its expression is not copied from the original or the
  old port.
- I did not do a formal exhaustive verification of all 2^N streams or a 32-bit runtime build; the
  hostile testing was fuzzing plus targeted cases.
- I did not review non-codec container behaviour in depth (header/index/payload wrappers) beyond
  noting the functions above; the brief is about the RLE codec and related text.
- This is not a legal opinion; "protected expression" is used descriptively as the task requested.
