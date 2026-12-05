# Huffman codec (first netcode slice) — adversarial verification

**Verifier model:** `litellm/deepseek-v4.1-flash` (`variant: high`), read-only.
**Subject:** `src/engine/net/huffman.c` / `huffman.h` + `src/engine/net/tests/`.
**Date:** 2026-12-05.
**Authority:** `research/notes/analysis/netcode.md` §3 only; decomp
`~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c` (`NET_HuffAssign` 62777, `NET_HuffBuild`
62810, `NET_Decode` 62908, `NET_Encode` 62974, `NET_BitSet` 37051, `NET_BitTest` 37077);
raw PE `/tmp/kilo/tnp_ref/full/tnp.exe` (image base `0x400000`).
**Scope:** table, tree build, wire format, tests, integration/UB. No vault/Ghidra/git.

---

## Verdict

**CHANGES REQUIRED.** The ported codec is *functionally* faithful: the frequency table is
bit-exact, the tree build/tie-break/child order/assign semantics match the decomp, and the
compressed wire stream reproduces the **executed-retail** known-answer vector. It is built,
linked and boundary-clean. **However, it is not safe at its own API boundary:** the encoder
writes past `cap` before checking it (`F1`, OOB write, High), and the decoder underflows a
`size_t` on short/malformed streams and reads past the input (`F2`, OOB read, High). The test
suite reports 26/0 but **never exercises the compressed path at all** (`F3`, Medium): every
positive round-trip is the stored `0xFF` branch, so the core coder is effectively untested.

| ID | Severity | One-line |
|----|----------|----------|
| F1 | **High** | `Huffman_Encode` packs bits *before* the `cap` check → OOB write when `inLen+1 <= cap < packedLen`; also returns `-1` instead of storing. |
| F2 | **High** | `Huffman_Decode` `totalBits = inLen*8 - pad - 8` underflows `size_t` for short/malformed streams → OOB read / crash (retail clamps with signed math). |
| F3 | **Medium** | Tests never run the compressed encoder/decoder; all 6 round-trips are stored; no known-answer vector, no short-stream/cap-edge/empty tests. |
| F4 | **Low** | Empty input diverges: port `Encode(len 0)` returns 0; retail emits a 1-byte `0xFF` stored packet. |
| F5 | **Info** | Unwired status is true (0 callers) but not disclosed in-tree; no doc overstates wiring. |
| F6 | **Info** | Port zeroes pad bits; retail leaves them uninitialized. Decode unaffected; naive byte-compare vs retail will differ in pad bits only. |

---

## Findings

### F1 — High — encoder OOB write before the capacity check
`src/engine/net/huffman.c:173-185`

```
if (cap < inLen + 1) return -1;     // 173
memset(out, 0, cap);                // 175
for (...) bit_set(out + 1, bitpos++, ...);   // 176-182  <-- writes here
outLen = (bitpos + 7) / 8 + 1;      // 183
if (outLen > cap) return -1;        // 184      <-- check is too late
```

`cap < inLen+1` is rejected early, but the packed length can exceed `inLen+1` (max codeword
10 bits ⇒ packed ≈ 1.25·inLen+1). For `inLen+1 <= cap < packedLen` the bit-packing loop has
already written `out[cap .. packedLen-1]` before line 184 returns `-1`.

- Repro (ASan): `in = 0x60 × 200`, `cap = 201` (the natural `inLen+1` sizing) →
  `AddressSanitizer: heap-buffer-overflow ... bit_set huffman.c:155` at `out[201]`.
  `huffman.c:155` is `buf[bit >> 3] |= mask` — a read-modify-write, so this is an OOB
  **write** (reported as the read half first).
- This window is precisely the codec's own fallback case: when `packedLen >= inLen+1` the
  correct result is the stored packet (which fits `cap`). The code instead overflows and
  returns `-1` (line 184) rather than falling through to the stored branch at 187.
- Not exercised by tests (`cap=4096` for all positive cases).

### F2 — High — decoder `size_t` underflow on short/malformed streams
`src/engine/net/huffman.c:209-214`

```
if (in[0] > inLen * 8u) return -1;                 // 209  insufficient
totalBits = inLen * 8u - (size_t)in[0] - 8u;       // 211  underflows
...
node = bit_test(in + 1, bitpos++) ? ...            // 214  OOB read
```

Valid `totalBits >= 0` requires `pad <= inLen*8 - 8`, but the guard only rejects
`pad > inLen*8`. Examples that pass the guard and underflow: `inLen=1, in[0]=1..7`;
`inLen=2, in[0]=9..16`. `totalBits` becomes ~`SIZE_MAX`, the walk reads past the input until
it faults or the node-index check trips.

- Repro (ASan): `in = {0x01, 0x00}, inLen=1` → `AddressSanitizer: stack-buffer-overflow ...
  bit_test huffman.c:162` at `in+2`.
- Retail does this in signed `int`: `iVar5 = (len*8 - pad) - 8; if (0 < iVar5) { ... }`
  (`NET_Decode` 62925-62926) — negative ⇒ loop skipped, returns 0. The port's `size_t`
  arithmetic turns "negative" into "enormous". This is the network-facing direction.
- The existing test `{0xfe,0x00}, inLen=2` only hits the `254 > 16` guard, not this path.

### F3 — Medium — the tests never exercise the compressed coder
`src/engine/net/tests/huffman_test.c:46-66`

Every positive input is stored, not Huffman-coded. Confirmed by the run output: all six
round-trip groups print `stored packet is marked 0xFF`. The reasons:
- `"etaoin shrdlu"` bytes are 10-bit codes ⇒ 1024 B input packs to ~1280 B ⇒ stored.
- `all bytes 256` and `random 1024` are incompressible ⇒ stored.
- `text-like 1/16/256` are too short to beat `inLen+1` ⇒ stored.

So the 24 round-trip checks + the 2 negative checks never enter `Huffman_Encode`'s compressed
loop or `Huffman_Decode`'s tree walk. A self-consistent reverse-bit order, a wrong tie-break,
or a wrong padding formula would all still pass. Missing:
- a **known-answer vector** (see `Verified` below — one already exists from executed retail);
- a **compressed** round-trip (e.g. `0x00 × 64`);
- short/malformed streams (`inLen=1 pad 1..7`, `inLen=2 pad 9..16`);
- the `cap = inLen+1` + incompressible case (F1);
- empty input (`inLen=0`).

### F4 — Low — empty input diverges from retail
`huffman.c:170-171` returns `0` for `inLen==0`. Retail `NET_Encode` with `len=0` skips the
loop (`iVar1=0`), computes `outLen=1`, `out[0]=0xFF`, and returns `1` (stored empty packet).
A caller cannot distinguish "encoded empty" from "no output". Wire-visible only if a
zero-length message is ever sent.

### F5 — Info — unwired, but not disclosed in-tree
`grep` shows `Huffman_*` has **no caller outside `net/tests/`**; `src/engine/net/` contains
only the codec (no transport). The object *is* compiled and linked into `tnp_engine`
(`net/huffman.o` appears in the link line). No doc claims the codec is wired, so nothing is
overstated — but there is also no in-tree "unwired" marker; the status is only implied by the
absence of callers.

### F6 — Info — pad-bit content differs from retail
The port `memset(out,0,cap)` zeroes the tail, so unused pad bits are 0. Retail sets/clears
only real code bits, leaving pad bits from the caller's stack buffer (prior audit §1.7: 19/60
packets differ only in pad bits). Decoding excludes pad bits arithmetically, so interop is
unaffected; only naive byte-for-byte comparison against a retail capture would differ.

---

## Verified

- **A. Frequency table.** Re-extracted 256 `uint32` from `/tmp/kilo/tnp_ref/full/tnp.exe`
  at VA `0x513ee0` (file offset `0x112ce0`): **0/256 mismatches** vs `freq_bits[]`
  (`huffman.c:27-60`); float sum `0.9999999547`. Match.
- **B. Tree build.** Line-by-line against `NET_HuffBuild`/`NET_HuffAssign`:
  - 255-merge selection and tie-break identical: `f1 <= w` then `w < f2`, `else`
    swap (`huffman.c:114-127` ≡ 62856-62867). Lower index stays `min`, later becomes
    `second`.
  - Child order and slot update identical: `left = roots[second]`, `right = roots[cur_best]`,
    `roots[cur_best] = new+1`, `roots[second] = 0` (`132-138` ≡ 62875-62884).
  - Root assign identical: left child `depth 1, code 0`; right child `depth 1, code 1`
    (`141-143` ≡ 62888-62890); single-leaf fallback `code=nbits=0` (`144-147` ≡ 62893-62894).
  - Leaf/internal representation identical (leaf `left=right=0`; internal `value=0xFF`);
    `HUFF_NODES=512` ≥ 256+255=511.
  - Independent re-simulation reproduces the prior *executed-binary* codeword table for
    bytes 0..15 exactly (0 mismatches); max depth **10** (2..10-bit code).
- **C. Wire format.**
  - Codeword order: emitted MSB→LSB into ascending stream order, bit `j` → bit `j&7` of
    byte `j>>3`. `bit_set` mask `1<<(bit&7)` matches `DAT_004efd78` = `01 02 04 08 10 20 40 80`
    (LSB-first) confirmed from the PE. Note: this is the *net* order; `netcode.md` §3.3's
    wording is imprecise (prior audit refuted its model), but the port implements the correct
    net effect and does **not** inherit the note's bit-reversal error.
  - Padding header `(8 - (bitpos&7)) & 7` is algebraically equal to retail's
    `((char)outLen + 0x1f)*8 - (char)bitpos` (both reduce to `8·ceil(bitpos/8) − bitpos`).
  - `outLen = (bitpos+7)/8 + 1` (183 ≡ 63005).
  - Stored fallback `inLen+1 <= outLen`, `out[0]=0xFF`, raw copy, returns `inLen+1`
    (187-190 ≡ 63007-63020). Condition matches.
  - Decode `totalBits = inLen*8 - pad - 8` matches retail *formula* (211 ≡ 62925); stored
    branch length `inLen-1` matches (202-206 ≡ 62947-62959). See F2 for the arithmetic-width
    divergence.
- **Retail parity (known-answer vector).** `0x01 × 100` → 64 bytes
  `04 d6 5a 6b ad b5 d6 5a 6b ad b5 d6 5a …`. The first 8 bytes are the prior audit's
  **Unicorn-executed retail** output (§1.5), and the port matches. An independent decoder
  (built from the decomp) decodes the full 64-byte stream to `100 × 0x01`. Additional
  compressed vectors matching an independent reference implementation:
  `0x00 × 64 → 17 B (pad 0)`; `0x20 × 64 → 57 B, 00 e9 74 3a 9d 4e a7 d3 …`.
- **D/E build & boundary.** `make -C src/engine` builds `net/huffman.o` and links it;
  `make -C src/engine boundary` → `PAL boundary OK` (only `memcpy`/`memset` external);
  `make -C src/engine/net/tests test` → 26 checks / 0 failures; 2-frame COMPANY run
  (`--vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames 2`) → exit 0.
- **Valid-path UB:** the compressed encode/decode paths run clean under
  `-fsanitize=address,undefined` for the vectors above; max codeword depth 10 keeps all
  shifts (`code >> k`, `k ≤ 9`) and `code*2` within `uint32_t`.

---

## Not verified

- Decoding of a **real captured retail packet** (e.g. from a live/DirectPlay session). The
  parity proof is an executed-binary KAT plus an independent re-implementation, not a full
  end-to-end received frame.
- The **inlined** decoder copy in `NETDP_Receive 0x446dc0` (the live one; `NET_Decode` has 0
  callers). The port exposes a single decoder and cannot be cross-checked against a received
  stream until the transport is wired.
- Behaviour at pathological sizes (`inLen` near `SIZE_MAX`/`INT_MAX`) — out of scope and
  unreachable with real buffers, but the `int` return / `size_t` math are not hardened.
- Thread-safety of the lazily-built static tree (`built`, `nodes`, `roots` are file-static,
  unsynchronised). Fine for the current single-threaded engine; unverified for concurrent use.

---

## Overstated

- **"round-trips in tests (26/0)"** overstates coverage: all round-trips are the stored
  `0xFF` branch; the Huffman tree encoder/decoder is never executed by the suite (F3). The
  count is accurate, the implication ("coder verified") is not.
- **`huffman.h` "Returns … -1 when the output buffer is too small"** overstates safety: in the
  `inLen+1 <= cap < packedLen` window the function overflows before returning `-1` (F1).
- **`huffman.h` "or -1 on a malformed/oversized stream"** overstates rejection: some malformed
  short streams are neither rejected nor safely ignored; they underflow and read OOB (F2).

---

## Reproduction artifacts (temp, not committed)

`/tmp/kilo/huffcheck/ref.py` (independent tree/encoder), `driver.c`/`valid.c`/`encov.c`/`kat.c`
(ASan/UBSan harnesses), `kat.out`. All live under `/tmp/kilo`; nothing in the repo was modified
except this report.

---

## Huffman fixes re-verification

**Verifier model:** `litellm/deepseek-v4.1-flash` (`variant: high`), read-only.
**Scope:** only `huffman.c`/`huffman.h` and the `net/tests/huffman_test.c` additions; retail
chosen-length rule (`stored when inLen+1 <= packedLen`), cap behavior, bit order/KAT, remaining OOB.
**Date:** 2026-12-05.

### Verdict

**PASS.** All five fixes are present and correct. The previously reported defects F1 (encoder OOB
write) and F2 (decoder underflow/OOB read) are closed at the API boundary; the suite now exercises
the compressed path and the retail KAT (**33 checks, 0 failures**); ASan+UBSan found no new
OOB/UB on cap-edge, short-stream, KAT, or 200k random decode streams. No new defects found.

### Fix statuses

| ID | Status | Evidence |
|----|--------|----------|
| F1 encoder OOB write | **PASS (closed)** | `huffman.c:182-194`: `bits` summed, `packedLen=(bits+7)/8+1`, `storedLen=inLen+1`, `chosen=min`; `chosen>cap` returns `-1` before any write. Stored writes `1+inLen=chosen`; packed `memset(packedLen)` + bits at `out[1..packedLen-1]`. ASan exact `cap=201` (0x60×200, stored, e=201) and `cap=150` (rejected) clean. |
| F2 decoder underflow/OOB | **PASS (closed)** | `huffman.c:223-227`: `long long total = inLen*8 - in[0] - 8`; `total<=0` → 0. Since `totalBits <= (inLen-1)*8`, all bit reads stay in `in[1..inLen-1]`. ASan all 256 pad values at `inLen=1` clean. |
| F3 test coverage | **PASS** | KAT `0x01×100 -> 04 d6 5a 6b ad b5 d6` (len 64), 0x60×200/cap201 stored, cap150 rejection, one-byte stream, empty input. `make ... test`: **33 checks, 0 failures**. |
| F4 empty input | **PASS** | Encode returns 1 with `out[0]=0xff`; stored decode of that byte returns 0. `cap=0` encode rejected. Matches retail's stored empty packet. |
| F5 unwired disclosure | **PASS** | `huffman.h:12-13` states the codec "is not wired to a transport or the sizebuf layer yet." No caller changes introduced in scope. |

### Chosen-length / bit order vs retail

- `storedLen <= packedLen` (port) is exactly retail's `inLen+1 <= packedLen` store decision; the
  returned length is `min(storedLen, packedLen)`. Matches decomp.
- Packed stream unchanged: MSB-first codewords, LSB-first byte packing, pad `= (8 - bitpos%8)%8`.
- KAT reproduces the executed-retail prefix exactly (`04 d6 5a 6b ad b5 d6 …`), with pad=4 for 500
  code bits; independent decode returns 100×0x01.
- Exact-cap sweep: caps 1..63 reject the 64-byte packed KAT; cap 64 accepts and is ASan-clean.

### Commands run

`make -C src/engine` (link OK) · `make -C src/engine boundary` (`PAL boundary OK`) ·
`make -C src/engine/net/tests test` (33/0). ASan+UBSan harness `/tmp/kilo/huffcheck/fixcheck.c`:
exact-cap edge, cap sweep, 256 one-byte pads, empty cases, 200,000 random decode streams with
exact-sized output buffers — **clean**.

### Residual notes (non-blocking)

- `Huffman_Decode` with `inLen == 0` now returns `-1` instead of retail's undefined header read;
  this is a safe port policy, not a retail-equivalence claim.
- Lengths are cast to `int` on return; overflow only above `INT_MAX` bytes, out of practical scope.
