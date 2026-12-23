# Phase 3 slice 1 — fixes

Scope: `tools/assets/` only. Source of the defects:
`research/notes/verification/phase3-slice1-audit.md` (verifier
`litellm/deepseek-v4.1-flash`), items 6/7/8 (§2, P1 #5, P2 #12), 11 (§3, P1 #7)
and 12 (§4, P2 #10).

Baseline before the changes: `make test` → `157 checks, 0 failures`.
After: `167 checks, 0 failures`.

---

## Defect 1 — `.SEQ` validator misclassified chains and did not prove partition

**Audit finding (P, §2.1, P1 #5).** `seq_validate` walked each chain until
`cur == -1 || cur == start` and then counted `cur == start` as a ring. That is a
structural census, not the engine's classification: frame 0 self-links, and the
frame driver's test is `if (next < 1) break;` (`analysis/animation.md:285`), so
`0` terminates just like `-1`. The walk also kept no `visited[]` and never summed
chain lengths, so the PASS could not detect two chains overlapping or a frame no
chain reaches.

**Fix** (`src/formats.c`, `seq_validate`):

- The walk now starts at the animation's own start frame and marks every frame it
  touches in a `calloc`'d `visited` set sized `precacheCount`.
- A frame already marked fails immediately: *"frame N is reached by anim M and by
  an earlier chain: the 999 chains do not partition the 3922 frame records"*.
  This also subsumes the old `steps > pcCount` runaway bound, so that check is
  gone — a rho-shaped tail revisits a frame instead of spinning to the bound.
- Classification follows the runtime test: terminal `next < 1` → one-shot;
  returning to the chain's own start (necessarily `>= 1`) → loop.
- After all chains, every frame still unmarked fails: *"frame N is reached by none
  of the 999 animations (K of 3922 frames covered)"*. Because a double visit
  already failed, full coverage proves **exactly once**.
- Failures after the allocation route through a new `SFAIL` macro to a shared
  cleanup label that frees the set (same pattern as `VFAIL` in `vbm_validate`).

**Verification** — retail `unpacked/TNP/ANIMS.SEQ` (123,444 B) and the same entry
read out of `TC/TNP.VPK`:

```
$ vpktool validate-dir unpacked/TNP -e SEQ -v
       ANIMS.SEQ   PASS v4, 397 sounds, 464 sfd sheets, 3922 frame records, 999
                   animations (793 one-shot, 206 looping), partition 3922/3922
                   frames visited exactly once, longest chain 22,
                   name pools 4160/3336/21768
SEQ             1        1        0

$ vpktool validate TC/TNP.VPK -e SEQ -v
       ANIMS.SEQ   PASS v4, 397 sounds, 464 sfd sheets, 3922 frame records, 999
                   animations (793 one-shot, 206 looping), partition 3922/3922
                   frames visited exactly once, longest chain 22,
                   name pools 4160/3336/21768
SEQ             1        1        0
```

**All 3,922 frames are visited exactly once across the 999 chains** — no orphans,
no sharing. The runtime split is **206 loops / 793 one-shots**, matching
`analysis/animation.md:38-41`; the structural 207/792 is no longer reported.

New unit tests (`tests/test_core.c`, `t_seq`) pin each half of the proof with a
parameterised builder `build_seq_frames(nexts, pcCount, starts, animCount)`:

| test | expectation |
| --- | --- |
| 4 frames chained 0→1→2→3→−1 | pass, message contains `partition 4/4 frames visited exactly once` |
| same, but `pc[0].next = −1` | fail — frames 1..3 are orphans |
| two animations both starting at frame 0 | fail — frame shared by two chains |
| 1 frame, `next = 0`, start 0 | pass, `1 one-shot, 0 looping` (frame-0 self-link is a one-shot) |
| frames `{−1, 1}`, starts `{0, 1}` | pass, `1 one-shot, 1 looping` (self-link at frame ≥ 1 is a loop) |

---

## Defect 2 — RLE justification was wrong (behaviour kept, rationale corrected)

> Later: the codec this entry speaks of was replaced by one written from
> `research/notes/formats/rle-codec.md`. The behaviour below still holds.

**Audit finding (R, §3, P1 #7).** The comment on `vpk_rle_decompress` claimed the
original "rejected unless the input pointer had landed exactly on `sptr + oSize`,
so the terminator must be the last stored byte", and the code enforced it with
`if (n + 1 != inlen) return -1;`. The original is output-driven:
its last test asks for `0x97` at the input cursor and for a complete output.

Both operands describe the **output** stream; `iSize` is never compared against
the input cursor, so trailing bytes after `0x97` are ignored. The comment had
swapped the output pointer for the input pointer.

**What was done.** The stricter rule *could* reject a pack the original accepts,
so per the brief it was **relaxed to output-driven**: `if (n + 1 != inlen)
return -1;` is deleted, and the terminator test keeps only the in-bounds guard
`if (n >= inlen) return -1;` (a safe strengthening — the original reads
`input[n]` there without a bounds check) plus `in[n] == 0x97`. The comment now
states the original's actual test and says explicitly that trailing bytes are
ignored, not rejected. `src/vpk.h`'s provenance note records the same. The
overshoot guard `o + cnt > oSize` is kept and its comment reworded to say
*output* pointer, since the audit upheld that one as an acceptable strengthening.

**Behaviour on shipped data is unchanged**, verified two ways:

1. Direct scan of every compressed entry, replaying the decoder's input cursor to
   locate the terminator:

   ```
   TC/TNP.VPK:  1184 compressed entries, 0 with bytes after 0x97, 0 failed
   TC/MAPS.VPK:    0 compressed entries, 0 with bytes after 0x97, 0 failed
   TOTAL entries with trailing bytes after the terminator: 0
   ```

2. Indirect: repack decompresses and re-encodes every entry, so any trailing bytes
   would be dropped and `cmp` would fail. Both archives are byte-exact (below),
   which independently confirms no entry carries them.

The unit test that asserted the old rejection was inverted to assert acceptance,
plus a payload-equality check and a two-trailing-byte case:

```
trailing byte after the terminator  -> decompress == 16, payload unchanged
two trailing bytes                  -> decompress == 16
```

The truncation cases (`decompress(bad, i) == -1` for every `i` below the full
length) still all reject, because the in-loop `n >= inlen` guard is untouched.

---

## Defect 3 — repack byte-exactness was unverified

**Audit finding (N/V, §4, P2 #10).** The README asserted byte-exact repack, but
only synthetic tests had been run. Permission was granted to run the shipped
archives.

**Verification** (outputs written to `/tmp/kilo`, nothing in the repo):

```
$ ./build/vpktool repack --keep-title TC/TNP.VPK  /tmp/kilo/TNP.out.vpk
repacked 2169 entries from TC/TNP.VPK into /tmp/kilo/TNP.out.vpk (verbatim title, SFD/TEX gate compression), 0 failed

$ ./build/vpktool repack --keep-title TC/MAPS.VPK /tmp/kilo/MAPS.out.vpk
repacked 23 entries from TC/MAPS.VPK into /tmp/kilo/MAPS.out.vpk (verbatim title, SFD/TEX gate compression), 0 failed

$ cmp /tmp/kilo/TNP.out.vpk TC/TNP.VPK
$                                    # no output, exit 0

$ cmp /tmp/kilo/MAPS.out.vpk TC/MAPS.VPK
$                                    # no output, exit 0
```

Sizes match exactly (31,272,814 and 48,112,350 B) and `cmp` reports **no differing
byte in either archive**. The claim is now empirical, not static.

**The 11-byte dismissal.** Re-running without `--keep-title` and diffing the bytes:

```
$ vpktool repack TC/TNP.VPK /tmp/kilo/TNP.notitle.vpk && cmp -l /tmp/kilo/TNP.notitle.vpk TC/TNP.VPK
      11   0 144      13   0 330      14   0 370      15   0 144
      18   0   1      21   0 263      22   0 172      23   0 367
      24   0 277      33   0  54      34   0 137
$ vpktool repack TC/MAPS.VPK /tmp/kilo/MAPS.notitle.vpk && cmp -l /tmp/kilo/MAPS.notitle.vpk TC/MAPS.VPK
   (byte-for-byte the same 11 lines)
```

Exactly 11 differing bytes per archive, at 1-based offsets 11, 13, 14, 15, 18, 21,
22, 23, 24, 33, 34 — i.e. 0-based 10, 12, 13, 14, 17, 20, 21, 22, 23, 32, 33. Every
one is `< 34`, so all sit inside the 34-byte title field, and the repacked byte is
`0x00` in every case (the writer zero-pads after the title NUL). The two archives'
title fields are byte-identical to each other:

```
$ cmp -n 34 TC/TNP.VPK TC/MAPS.VPK && echo IDENTICAL
IDENTICAL
$ xxd -s 10 -l 24 TC/TNP.VPK      # residue, title[10..33]
0000000a: 6400 d8f8 6400 0001 0000 b37a f7bf 0000  d...d......z....
0000001a: 0000 0000 0000 2c5f                      ......,_
$ xxd -s 10 -l 24 TC/MAPS.VPK     # identical
```

**The dismissal is correct**: the differing bytes are the same residue in both
packs, and `--keep-title` reproduces it verbatim. One caveat worth recording: the
audit's further inference that "the two packs were written by one run of the
original tool" is not established by this evidence. Identical residue is
consistent with a single run, but a deterministic stack contents or a header
copied between the two writes would look the same. The README now states the
verified facts and flags that inference as unproven.

---

## Full suite after the changes

```
$ cd tools/assets && make test
167 checks, 0 failures

$ tests/run_asset_tests.sh TC/TNP.VPK TC/MAPS.VPK
== ../../TC/TNP.VPK
  info                       ok (2169 entries)
  index padding              none
  validate                   1686 pass, 0 fail
  repack byte-identical      yes
  extract                    2169 files (extracted 2169 entries (decompressed), 0 failed)
  validate-dir               1686 pass, 0 fail
  get 'ANIMS.SEQ'            123444 bytes
== ../../TC/MAPS.VPK
  info                       ok (23 entries)
  index padding              none
  validate                   23 pass, 0 fail
  repack byte-identical      yes
  extract                    23 files (extracted 23 entries (decompressed), 0 failed)
  validate-dir               23 pass, 0 fail
  get 'MAPS\BAMC.VBM'        2602097 bytes
run_asset_tests: all checks passed on 2 archive(s)
```

ASan/UBSan (`-fsanitize=address,undefined -fno-omit-frame-pointer`, built into
`/tmp/kilo/asan`, `ASAN_OPTIONS=detect_leaks=1`): unit tests 167/167, plus
`validate` on both archives, `validate-dir` on `unpacked/TNP`, `extract`, and
`repack --keep-title` on both archives — all with no ASan or UBSan report and no
leak, and both sanitizer-built repacks were `cmp`-clean against the originals.
Compiler output is warning-free under
`-std=c11 -Wall -Wextra -Wpedantic -Wshadow` at both `-O2` and `-O1`.

## Files changed

| file | change |
| --- | --- |
| `src/formats.c` | `.SEQ` visited-set partition proof; runtime `next < 1` classification; new `SFAIL` cleanup macro |
| `src/vpk.c` | dropped the input-EOF terminator rule; corrected both codec comments |
| `src/vpk.h` | provenance note now states the terminator test is output-driven |
| `tests/test_core.c` | terminator test inverted to the original's behaviour; 5 new `.SEQ` partition/classification tests; parameterised SEQ builder |
| `README.md` | corrected the SEQ census and partition wording, the RLE rationale, and the repack claim (now with the measured `cmp` result); check count 157 → 167 |
| `FIXES.md` | this file |

No asset is bundled and no asset path is compiled in; every path used above is a
command-line argument.
