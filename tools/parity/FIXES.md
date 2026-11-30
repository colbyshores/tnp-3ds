# Phase 3 slice 1 — defect fixes

Lane: `tools/parity/` only. Source: `research/notes/verification/phase3-slice1-audit.md`
(adversarial verifier `litellm/deepseek-v4.1-flash`), re-verified by the coordinator.
Python 3 stdlib only; no assets bundled.

## Headline answers

- **`.RPC` EOF deltas after the fix:** `DEFAULT.RPC` delta **0** (ends at 150,929 = filesize),
  `SCRIPTS.RPC` delta **0** (ends at 369,781 = filesize). The "unpinned tail" WARN is gone;
  a short walk is now a hard FAIL.
- **`.SEQ` partition check:** now traverses every chain and visits **all 3,922 frames exactly
  once** across the 999 chains (0 orphans, 0 shared). Runtime classification **206 loops /
  793 one-shots**.
- **Corrected FPU word labels:** `0x037F` = 64-bit/nearest, `0x027F` = **53-bit**/nearest,
  `0x0C7F` = 24-bit/chop. The trace records the raw word and decodes PC (bits 8-9) / RC
  (bits 10-11) instead of asserting a fixed label.

---

## Defect 1 — `.RPC` "unpinned tail" WARN was false (highest priority)

**Was:** `check_rpc` parsed only the Services sub-table and reported the residual
(14,492 B / 39,840 B) as an "unpinned tail" WARN, claiming the later record shapes were not
pinned by Phase 2.

**Fix (`parity/asset_checks.py`):** extended the parser to consume the full layout from
`scripting.md` §2.2 — services (`name\0`+u32+u16), routines (`name\0`+u32+u16), prims
(`name\0`+u16+u8), nats (`name\0`+u8), then `entsize`/`globalCount`/`stringCount` (u32 each)
and the `4 * stringCount` string-offset table. `globalCount` is a count, not a stored table.
The check now **FAILs** if the full parse does not land on EOF (and on any implausible
sub-table count). Removed the dead `RPC_SUBTABLES` constant.

**New output (`make assets ASSETS=../../unpacked/TNP --check rpc`):**
```
PASS DEFAULT.RPC  full info-table walk lands exactly on EOF (150929 B, delta 0):
  services=215@136437 routines=446@144994 prims=139@147286 nats=30@147689,
  tail entsize=332 globals=24 strings=807 (+3228 B offset table)
PASS SCRIPTS.RPC  full info-table walk lands exactly on EOF (369781 B, delta 0):
  services=345@329941 routines=1242@355611 prims=235@359780 nats=51@360469,
  tail entsize=400 globals=143 strings=2325 (+9300 B offset table)
```
The only remaining RPC WARN is the legitimate `DEFAULT.RPC` minor 1 (the engine warns too).

Docs: `DESIGN.md` §4.4 (tail no longer a WARN gap), §5 table row, §9 limitations;
`README.md` "what runs" row and WARN list.

---

## Defect 2 — `0x27F` mislabelled 64-bit

**Was:** `DESIGN.md` §3 header table and §6.3, and `comparator.py`, asserted `0x27F` =
64-bit/nearest. Raw x87 PC bits 8-9 make `0x27F` **53-bit**; `0x37F` is 64-bit/nearest;
`0x0C7F` is 24-bit/chop.

**Fix:**
- `parity/trace_format.py`: added `decode_fpu_cw()` / `fpu_cw_label()` that decode PC from
  bits 8-9 and RC from bits 10-11 of the **raw** word; `info()` now prints the decoded label;
  the header default is `0x037F` (64-bit/nearest) with a comment.
- `parity/comparator.py`: the `fpu_cw` header-mismatch message and the "controls agree" line
  now print decoded labels via `fpu_cw_label()` instead of the fixed `0x27F = 64-bit` text.
- `DESIGN.md` §3 header row and §6.3 corrected; noted that the MSVC `_control87` abstract
  masks must not be handed to `fldcw`.

**Decode check:**
```
0x037f -> 0x037f (64-bit, round-to-nearest)
0x027f -> 0x027f (53-bit, round-to-nearest)
0x0c7f -> 0x0c7f (24-bit, chop)
```

---

## Defect 3 — trace schema labels

**Fix (`DESIGN.md` §3 ENTITY record + META):**
- `model`: **no longer sourced from `actor+0x08`**. `+0x08` is the frame/class union (polyobj
  index vs animation-sequence index, gated by flag `0x8000`, `actor-entity.md`), not a model
  index. Marked **unresolved** — no confirmed model field; the dumper must not sample `+0x08`
  as `model`.
- `frame`: marked **contested**. `netcode.md:378,411` reads `actor+0x130` for the wire frame,
  but `animation.md:252` documents `+0x130` as actor kind and `+0x08` as the current frame.
  The conflict is disclosed; the source is not asserted.
- `health`: stated as `actor+0xec` (`actor-entity.md:97`).
- `entsize`: header row now states it is **logged, not asserted** by `PC_LoadObject`.
- `rng_calls`: the "only `rand()` consumer is `.SEQ` jitter" claim is corrected to list **both**
  consumers — the `.SEQ` state-start jitter and `PH_SendStepEvent` (`0x460d80` →
  `FUN_004aed40`, `physics-collision.md:603`). The same correction is applied to the
  comparator's `rng_calls` mismatch message in `parity/comparator.py`.

---

## Defect 4 — `.SEQ` check weaker than its text

**Was:** the check proved only ascending start-interval tiling; its "chains are not disjoint"
comment was false (full traversal shows a partition).

**Fix (`parity/asset_checks.py`):** added a visited-frame set. Traversing every chain from its
start with the engine's termination test (`next < 1`, so `-1` and `0` both stop) and stopping
when a chain returns to its own start, the check now asserts each of the 3,922 frames is
visited **exactly once** (0 orphans, 0 shared) — that is the partition proof. The runtime
classification is reported as **206 loops / 793 one-shots** (structural self-link count is
207, including the frame-0 case the engine treats as termination). The false "not disjoint"
comment is corrected in code and in `DESIGN.md` §5.1 finding #2 and §5 table row.

**New output (`--check seq`):**
```
PASS ANIMS.SEQ  all 3922 frames visited exactly once across the 999 chains
  (0 orphans, 0 shared): the chains partition the frame table
PASS ANIMS.SEQ  runtime classification: 206 loops / 793 one-shots (engine test
  `next < 1`); 3 structural self-link(s) at [0, 1582, 3316]
```

---

## Test runs after the fixes

```
$ cd tools/parity && make selftest
[PASS] selftest       7 result(s)  PASS=7
TOTAL  PASS=7  FAIL=0  WARN=0  SKIP=0

$ make assets ASSETS=../../TC          # retail VPK archives (clean corpus)
[WARN] dem   PASS=3 WARN=3     (body framing unpinned — by design)
[SKIP] rle   PASS=1 SKIP=1
[WARN] rpc   PASS=5 WARN=1     (DEFAULT.RPC minor 1 — engine warns too)
[PASS] seq   PASS=4
[PASS] sfd   PASS=1
[PASS] tex   PASS=1
[PASS] vbm   PASS=1
[PASS] vpk   PASS=6
TOTAL  PASS=22  FAIL=0  WARN=4  SKIP=1

$ make assets ASSETS=../../unpacked/TNP --check rpc --check seq
[WARN] rpc   PASS=5 WARN=1     (DEFAULT.RPC minor 1)
[PASS] seq   PASS=4
TOTAL  PASS=9  FAIL=0  WARN=1  SKIP=0
```

Note: pointing the full suite at `unpacked/TNP` still FAILs `.TEX`/`.SFD` because that tree
holds undecompressed RLE blobs; the suite diagnoses them as such (DESIGN.md §5.2), which is
the documented negative behaviour, not a regression. The clean corpus is `TC/`.
