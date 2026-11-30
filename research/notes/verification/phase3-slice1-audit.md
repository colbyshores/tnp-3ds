# Phase 3 slice 1 — independent audit: assets, parity, PAL

**Verifier model:** `litellm/deepseek-v4.1-flash`
**Date:** 2026-11-30
**Role:** adversarial verifier (attempt to refute, not to agree).
**Scope:** the first Phase 3 slice — `tools/assets` (VPK/RLE/`.SEQ`/`.RPC` validators and repack),
`tools/parity` (trace schema, comparator, asset checks), and `src/pal` (RNG, x87 FPU bracket, file I/O).
**Mode:** read-only. No live Ghidra workspace, no `decomp/tnp_decompiled.c`, no writes to
`/mnt/nas/Vaults`, no `git`, no `retrokit`. Only the three permitted test commands were run.
This audit writes exactly one deliverable file: this one.

**Rule applied:** a claim is *upheld* only if the evidence supports it **as written**. A correct
conclusion reached by a wrong mechanism, or stated with an unsupported rationale, is *partial* or
*refuted*. Contradictions between Phase 2 notes are reported as contested, not silently resolved.

**Evidence used:**
`research/notes/analysis/scripting.md`, `animation.md`, `netcode.md`, `physics-collision.md`,
`actor-entity.md`, `renderer.md`; `research/notes/verification/animation-audit.md` and
`netcode-audit.md`; the shipped retail `unpacked/TNP/{DEFAULT,SCRIPTS}.RPC`,
`unpacked/TNP/ANIMS.SEQ`, and compressed entries in `TC/TNP.VPK` / `TC/MAPS.VPK`; the Phase 3
source under `tools/assets/`, `tools/parity/`, `src/pal/`; and `research/sources/vpacksrc/VPACK.CPP`
for codec behaviour. Binary semantics not independently re-derived are attributed to the Phase 2
note that states them.

---

## 0. Verdict table

Legend: **U** upheld · **P** partial · **R** refuted · **N/V** not verified by the permitted evidence.

| # | Claim / behaviour | Verdict | Decisive evidence |
|--:|---|---|---|
| 1 | Both shipped `.RPC` files parse exactly to EOF with the Phase 2 table layout | **U** | full sequential parse, §1 |
| 2 | `tools/parity` residual `14,492` / `39,840` B means the tail is "unpinned" | **R** | residual is routines+prims+nats+tail; §1 |
| 3 | Service/routine `name\0`+u32+u16, prim `name\0`+u16+u8, nat `name\0`+u8, then `entsize`/globals/strings/offsets | **U** | exact EOF on both files; `scripting.md` §2.2 |
| 4 | 999 ascending animation starts tile all 3,922 frames | **U** | independent parse; §2 |
| 5 | Every frame is visited exactly once across the 999 chains | **U** | independent traversal; §2 |
| 6 | Retail has 207 rings and 792 one-shots | **R** | structural 207/792; runtime `next < 1` gives **206 loops / 793 one-shots** |
| 7 | "Chains are not disjoint" (DESIGN §5.1, parity comment) | **R** | full traversal shows a partition: no frame visited twice |
| 8 | `formats.c` `.SEQ` validator classifies chains and proves partition | **P** | counts frame 0 as a ring; never marks visited frames; no coverage check |
| 9 | `asset_checks.py` `.SEQ` check proves chain partition | **P** | proves only start-interval tiling; its "not disjoint" comment is false |
| 10 | RLE decoder matches the shipped data | **U** | all 1,184 compressed entries decode; no trailing bytes |
| 11 | Original RLE required the terminator to be the final stored byte | **R** | original tests output completion, not input EOF; §3 |
| 12 | `vpktool repack --keep-title` is byte-exact | **N/V** | statically consistent, but only synthetic tests were permitted; §4 |
| 13 | `PAL_Rand`/`PAL_Srand` reproduce the MSVC CRT LCG | **U** | `0x343FD`/`0x269EC3`, `(state>>16)&0x7FFF`; §5 |
| 14 | `PAL_FpuBeginRender` sets 24-bit/chop | **R** | expression truncates to a no-op on `0x037F`; §5 |
| 15 | `PAL_FpuEndRender` restores the original's 64-bit/nearest mode | **P** | restores the saved word, not the original's fixed mode |
| 16 | The PAL exposes usable file writing | **R** | `PAL_FS_Open` is `O_RDONLY`; no writable/create entry point; §5 |
| 17 | Trace `fpu_cw = 0x27F` means 64-bit/nearest | **R** | raw x87 `0x27F` is 53-bit/nearest; `0x37F` is 64-bit; §6 |
| 18 | Trace `frame` comes from `actor+0x130` and `model` from `actor+0x08` | **P** (model label R; frame source contested) | `+0x08` is the frame/class union, `+0x130` is actor kind; the wire source is unresolved; §6 |
| 19 | The only `rand()` consumer Phase 2 found is `.SEQ` jitter | **R** | `PH_SendStepEvent 0x460d80` also calls `FUN_004aed40`; §6 |
| 20 | Trace `health` and `entsize` descriptions are precise | **P** | `health` is `+0xec`; `entsize` is logged, not asserted; §6 |
| 21 | Permitted tests pass | **U** (limited) | assets 157/157, parity 7/7, PAL target up to date; §7 |

**Deliverable verdicts**

| Deliverable | Verdict | Why |
|---|---|---|
| `tools/parity` trace format + comparator | **P — not ready for determinism use** | selftest passes, but the ENTITY `model` label is wrong, the `frame` source is contested, and the FPU pin is wrong; RPC warning rationale is false; SEQ check is weaker than its text |
| `tools/assets` codecs + validators | **P** | correct on shipped RLE/RPC data; `.SEQ` validator misclassifies and does not prove partition; repack is unverified here |
| `src/pal` | **P/R** | RNG is correct; FPU bracket does not implement its contract; write path is unreachable |
| Phase 3 documentation (`DESIGN.md`, assets `README.md`) | **P/R** | contains the refuted `0x27F`, "chains not disjoint", and "RPC tail unpinned" claims |

---

## 1. `.RPC` — Phase 2's exact-EOF claim is upheld; the parity warning is false

Sequential parse from `infoOffset` (at object `+0x10`) using `scripting.md` §2.2:

| file | size | after services | after routines | after prims | after nats | tail (`entsize` / globals / strings) | computed EOF |
|---|---:|---:|---:|---:|---:|---:|---:|
| `DEFAULT.RPC` | 150,929 | 136,437 | 144,994 | 147,286 | 147,689 | 332 / 24 / 807 | **150,929** |
| `SCRIPTS.RPC` | 369,781 | 329,941 | 355,611 | 359,780 | 360,469 | 400 / 143 / 2,325 | **369,781** |

The string-offset table is `4 * stringCount` bytes, so the tails are `12 + 3,228 = 3,240` B
(DEFAULT) and `12 + 9,300 = 9,312` B (SCRIPTS). Both land exactly on EOF. The layouts are pinned in
`scripting.md:84-124`; the three advance rules there (`strlen+7`, `strlen+4`, `strlen+2`) reproduce
the counts in `scripting.md:113-124`.

The parity parser stops after Services and reports the remainder:

- `tools/parity/parity/asset_checks.py:306-309` says the later record shapes are "not fully pinned
  by Phase 2" and the walk-to-EOF assertion is a WARN.
- `asset_checks.py:374-381` emits `service walk stops {residual} B short of EOF ... record shapes are
  not pinned by Phase 2. Not a failure.` with observed `14,492` / `39,840`.

That rationale is **refuted**. The residual is not an unknown tail: it is exactly the sum of the
Routines, Prims, Nats, and the `entsize`/globals/strings block, all of which the Phase 2 note pins
and both files satisfy. The checker should parse all five sub-tables and assert EOF; a WARN here
hides a real failure mode (a parser that stops early on a corrupt table would still look healthy).

The service counts themselves are consistent: 215 (`DEFAULT`) and 345 (`SCRIPTS`), matching
`DESIGN.md:197-198`.

---

## 2. `.SEQ` — partition is upheld; the 207/792 count and the "non-disjoint" claim are refuted

Independent traversal of retail `ANIMS.SEQ`:

- 999 distinct animation starts; 3,922 frame records.
- Every frame is visited exactly once across the 999 chains: zero orphans, zero sharing.
- Structural shape: **792** chains end at `next == -1`; **207** chains are rings (return to their
  start), of which three are self-links at frames **0, 1582, 3316**.
- Engine semantics (`animation.md:285`: `if (next < 1) break;`) treat both `-1` and `0` as
  termination. Therefore the runtime classification is **793 one-shots / 206 loops**: frame 0's
  self-link terminates, while 1582 and 3316 are genuine loops.

The analysis note already states the runtime split correctly (`animation.md:38-41`: 793 terminate,
206 loop, 3 self-loop at their start). The tools do not.

### 2.1 `formats.c` validator

`tools/assets/src/formats.c:459-475` walks from each start until `cur == -1 || cur == start`, then:

```c
if (cur == start) rings++; else terminated++;
```

For start 0, `next == 0` breaks immediately, so it increments `rings` and prints 207 rings / 792
terminated (comment at `formats.c:459-463`). That is the structural count, not the engine's
classification. More importantly, the walk uses no `visited[]` and never sums chain lengths, so it
cannot detect two chains overlapping or a frame that no chain reaches. The PASS therefore does not
establish the "999 chains partition 3,922 frames" property that the note and README rely on.

### 2.2 Parity check

`tools/parity/parity/asset_checks.py:220-289` proves the *start-interval* tiling: starts strictly
ascending, `[start_i, start_{i+1})` covers all frames, `starts[0] == 0`. That much is true and
matches the independent parse.

It does **not** prove visitation partition: `covered` is computed from `starts`, not from traversing
`next` links, and the chain loop at `asset_checks.py:269-280` only counts runaways. Its comment at
`asset_checks.py:231-234` says "Chains themselves are NOT disjoint — a chain may run past the next
animation's start." That is false for retail: if a chain ran past the next start, the next chain's
start frame would be visited twice, contradicting the exact-once traversal. The same false claim is
in `DESIGN.md:348-355` ("chains are not disjoint ... chains themselves run past the next animation's
start"), together with the wrong recommendation that a validator treating chains as disjoint "fails
on good data."

The parity success message also says "all 999 chains terminate (next == -1 or a singleton
self-link)" (`asset_checks.py:286-289`). Rings returning to a non-zero start are not termination;
the message conflates structural closure with the engine's `next < 1` termination test. The
`DESIGN.md:332` row ("all chains terminate") has the same problem.

---

## 3. RLE — data-compatible, but stricter than the original and wrongly justified

Original `CCompressor::Decompress` (`VPACK.CPP:865-910`) loops **while the output pointer is before
`sptr + oSize`**, then checks:

```c
if ((input[n] != 0x97) || (ptr != (sptr + oSize))) return 0;
```

It does **not** test that `n + 1 == iSize`. Trailing bytes after the terminator are ignored. The port
(`tools/assets/src/vpk.c:104-128`) adds:

```c
if (n + 1 != inlen) return -1;
```

so it rejects any blob with bytes after `0x97`. A scan of all 1,184 compressed entries in
`TC/TNP.VPK` and `TC/MAPS.VPK` found no trailing bytes, so on shipped data the behaviour is
identical. But the code is not a faithful reimplementation, and the comment at `vpk.c:125-126`
("the original rejected unless the input pointer had landed exactly on `sptr + oSize`, so the
terminator must be the last stored byte") swaps the **output** pointer for the **input** pointer and
draws a conclusion the original does not support.

The early bounds check at `vpk.c:114-116` (`o + cnt > oSize`) is a safe strengthening of the original,
which writes the run and only detects overshoot at the final `ptr != sptr+oSize` test. That part is
acceptable; the final-input-byte requirement and its rationale are not.

**Verdict:** U for shipped-data compatibility; P for source fidelity; R for the comment's account of
the original.

---

## 4. Repack — statically consistent, unverified against real assets

`vpktool repack` (`tools/assets/src/vpktool.c:522-565`) preserves index order, reads each blob with
decompression enabled, and re-adds it; `--keep-title` copies the source pack's 34 raw title bytes
(`vpk.c:495-498`), avoiding the normalisation path. The compression gate is the original's integer
test (`100 - csz*100/len > 25`, `vpk.c:544-550`, matching `VPACK.CPP:420`), and the compressor's
sentinel tie-break and 31-run/escape rules match `VPACK.CPP:736-860`. The extension gate is
`SFD`/`TEX` only (`vpk.c:186-191`), matching `VPACK.CPP:374-375,411-412`.

None of that proves byte-exactness, because the gate is recomputed from the port's compressor and the
writer normalises names. The `README.md:40` claim ("Repack is byte-exact") is an empirical claim. The
permitted `make test` is explicitly "157 synthetic checks, no assets needed" (`README.md:8`,
`Makefile:36-37`); the real-asset oracle is the separate `make assets` target (`Makefile:4-5`, with
the repack round-trip in `tests/run_asset_tests.sh:87-94`), which this audit was not permitted to run.
**Verdict: N/V** — plausible on static review, not independently confirmed.

---

## 5. PAL

### 5.1 RNG — upheld

`src/pal/desktop/pal_desktop.c:129-138`:

```c
state = state * 0x343fdU + 0x269ec3U;
return (int)((state >> 16) & 0x7fffU);
```

This is the MSVC CRT LCG (`214013`, `2531011`, `(state>>16)&0x7FFF`) with the default seed 1 and a
`PAL_Srand` setter. It matches the Phase 2 RNG contract in `pal.h:125-134`.

### 5.2 x87 bracket — refuted

`src/pal/desktop/pal_video.c:266-278`:

```c
unsigned short cw = (unsigned short)((pal_saved_cw & ~0x30300) | 0x20300);
fldcw(cw);
```

The values `0x30300` / `0x20300` are MSVC `_control87` **abstract** constants: `_MCW_PC = 0x30000`,
`_PC_24 = 0x20000`, `_MCW_RC = 0x300`, `_RC_CHOP = 0x300`. `fldcw` takes the **raw** 16-bit x87
control word, where PC is bits 8–9 (`0x300`) and RC is bits 10–11 (`0xC00`). Applying the abstract
mask to the raw word and then truncating to 16 bits:

- with the normal saved word `0x037F`, the expression yields `0x037F` — **no change**;
- with `0x027F`, it yields `0x037F` — it forces 64-bit/nearest, the opposite of 24-bit/chop.

To select 24-bit/chop in the raw word: clear the PC and RC fields and set PC=00, RC=11, preserving
the exception masks, e.g. `(saved & ~0x0F00) | 0x0C00` → `0x0C7F` from a default `0x037F`. The
comment's `_MCW_PC = 0x3000` / `_PC_24 = 0x2000` / `_MCW_RC = 0x0C00` is likewise the raw-field
positions mislabelled as CRT constants, and is internally inconsistent with the `0x20300`/`0x30300`
actually used.

`PAL_FpuEndRender` restores `pal_saved_cw` (`pal_video.c:274-278`) with the comment that the original
restored 64-bit/nearest. If the entry word is the documented `0x037F`, the behaviour coincides; if the
trace pins `0x027F` (as `DESIGN.md:133,411` does), it restores 53-bit, not 64-bit. Against the
original's fixed restore, this is a partial divergence even though a "restore prior mode" contract is
defensible as an API design.

### 5.3 File write — refuted / unreachable

`PAL_FS_Open` opens with `O_RDONLY` (`src/pal/desktop/pal_fs.c:27-32`) and is documented as read-only
(`pal.h:419-423`). `PAL_FS_Write` (`pal_fs.c:70-76`) takes a `pal_file` and calls `write(2)`, but no
PAL entry point creates a writable or creatable handle: a search of `src/pal` finds no `O_WRONLY`,
`O_RDWR`, `O_CREAT`, `fopen(..., "w")`, or `PAL_FS_Create`/`PAL_FS_OpenWrite`. The header claims
(`pal.h:434-439`) that the original wrote configs and savegames as literal-path files. As specified,
that surface cannot be implemented: the only handles the PAL hands out are read-only. A config/save
path needs its own open-for-write entry point (and creation/truncation policy) before the claim is
true.

**Scope note:** audio was not part of the evidence examined in this slice and is not assessed here.

---

## 6. Trace schema and determinism claims

| Field / claim | Verdict | Finding |
|---|---|---|
| Header `fpu_cw` at 116; `0x27F` = 64-bit/nearest (`DESIGN.md:133`) | **R** | Raw x87 `0x27F` has PC=10 (**53-bit**), RC=00 (nearest). Raw `0x37F` has PC=11 (**64-bit**), RC=00. The pin must be `0x37F`, not `0x27F`. `DESIGN.md:411` repeats the error. |
| `model` u16 = `actor+0x08`, delta mask `0x100` (`DESIGN.md:178`) | **R** | `+0x08` is the class-keyed **frame/union** (polyobj index vs sequence frame), gated by `0x8000` (`animation.md:249`; `animation-audit.md` 6.2). The animation index is `+0x04` (`animation.md:248`). Neither is a "model" index. |
| `frame` i32 = `actor+0x130`, delta mask `0x2000` (`DESIGN.md:181`) | **P (contested)** | `animation.md:252,276` says `+0x130` is **actor kind**, and the tick only advances animation when `< 5`; the current frame is `+0x08`. `netcode.md:378,411` and `netcode-audit.md:377` say the wire `0x2000` payload reads `actor[+0x130]`. The two Phase 2 notes are incompatible; the trace must not present the source as settled. The `model` label above is separately refuted. |
| `health` i32, "gameplay field" (`DESIGN.md:179`) | **P** | The field is `+0xec` (`actor-entity.md:97`, corrected by audit). "Gameplay field" is not a source. |
| Header entity stride `444` "asserted by `PC_LoadObject`" (`DESIGN.md:120,134`) | **P** | `scripting.md:136-140`: the loader **logs** `entsize is %d, actual is %d` and always strides by 444; it does not assert. |
| META `rng_calls`: "the only `rand()` consumer Phase 2 found is the `.SEQ` state-start jitter" (`DESIGN.md:167-171`) | **R** | `physics-collision.md:603` records `PH_SendStepEvent 0x460d80` calling `FUN_004aed40` (`rand`). `DESIGN.md:190-194` also asserts damage uses `rand()`, contradicting its own "only" claim. A count difference can therefore be physics or damage, not only animation. |
| `flags` `+0x11c`; `x/y/z` `+0x68/6c/70`; velocity `+0x74/78/7c`; scale `+0x124/128` | **U** | Consistent with `netcode.md:376-379` and `animation.md:247-253`; the 50-byte ENTITY record arithmetic is correct. |
| `SCRIPT.service` counts 215 / 345 | **U** | Matches the exact `.RPC` parses in §1. |

The `0x100` mask at `+0x08` is a real wire field; the defect is the label/source, not the mask. The
`0x2000` mask is also real; the defect is claiming its source is the animation frame when the same
offset is documented as actor kind. These are exactly the kind of field-source errors a determinism
oracle cannot tolerate: a trace that samples kind and calls it frame will compare equal while the
actual frame diverges.

---

## 7. Tests run

Only the permitted commands were executed:

```
cd tools/assets && make test
  157 checks, 0 failures

cd tools/parity && make selftest
  [PASS] selftest  7 result(s)  PASS=7
  TOTAL PASS=7 FAIL=0 WARN=0 SKIP=0

cd src/pal && make
  make: Nothing to be done for 'all'.
```

Interpretation:

- The 157 asset checks are synthetic (`README.md:8`); they exercise validators on constructed
  buffers, not the shipped `.RPC`/`.SEQ`/VPK files. They do not cover the partition or exact-EOF
  properties independently re-derived here.
- The 7 parity checks validate the comparator's tolerance/refusal behaviour and a 30-record
  round-trip. They do not validate the ENTITY field-to-offset mapping or the FPU pin.
- The PAL target was already up to date; this is not a fresh compile. No PAL object behaviour was
  exercised beyond reading the source.
- Not run, by the slice's test restriction: `make assets`, the real-asset repack oracle, and any
  trace against the retail executable.

---

## 8. Ranked corrections

### P0 — correctness or a false claim that would invalidate the parity harness

1. **Fix the ENTITY frame/model sources before using the trace as an oracle.**
   `DESIGN.md:178-181`. Sample `+0x08` as the class-keyed frame/union (u16), `+0x04` as the animation
   state index, and `+0x130` as actor kind. Do not emit `+0x130` as `frame` until the
   `animation.md`/`netcode.md` conflict is resolved with new evidence. Add a note marking `+0x130`
   contested, with citations to `animation.md:248-252` and `netcode.md:378,411`.
2. **Correct the FPU determinism control.**
   `DESIGN.md:133,411`: pin `0x37F` (64-bit/nearest), not `0x27F`. `pal_video.c:266-273`: implement
   the bracket in raw x87 fields, e.g. `(saved & ~0x0F00) | 0x0C00` for 24-bit/chop; do not apply
   `_control87` abstract constants to `fldcw`. `pal_video.c:274-278`: either restore the original's
   fixed 64-bit/nearest or document that the PAL restores the prior word and adjust the oracle.
3. **Parse the whole `.RPC` tail and fail on a short walk.**
   `asset_checks.py:306-309,374-381`. Parse Routines, Prims, Nats, and the
   `entsize`/globals/strings block, assert the computed end equals the file size, and delete the
   "shapes are not pinned" warning. The exact arithmetic is in §1; the layouts are `scripting.md`
   §2.2.
4. **Make the write surface real or remove it.**
   `pal.h:434-439`, `pal_fs.c:27-32,70-76`. Add an open-for-write/create/truncate entry point (with
   an explicit policy for `userdef.cfg` and savegames), or delete `PAL_FS_Write` and the claim that
   the PAL supports config/save writing. As it stands the function cannot be called with a valid
   handle produced by the PAL.

### P1 — validator and documentation defects

5. **Fix the `.SEQ` validator's semantics and coverage.**
   `formats.c:459-475`. Treat `next < 1` as termination, so frame 0 is a one-shot; report 206
   loops / 793 one-shots. Add a `visited[]`/chain-length check that proves all 3,922 frames are
   visited exactly once, so a chain merge or orphan fails. Cite `animation.md:38-41,285`.
6. **Remove the "chains are not disjoint" claim.**
   `DESIGN.md:348-355` and `asset_checks.py:231-234`. The independent traversal proves a partition;
   a chain that ran past the next start would visit that start twice. Replace the claim with the
   partition/coverage statement, and fix the "all chains terminate" wording at `DESIGN.md:332` and
   `asset_checks.py:286-289` to distinguish `-1` termination from a ring.
7. **Do not attribute the final-byte RLE rule to the original.**
   `vpk.c:125-127`. Either implement the original output-completion test and ignore trailing input
   bytes, or keep the stricter rule but describe it as a port hardening, not as original behaviour.
   The comment must say output pointer, not input pointer.
8. **Fix the `rng_calls` diagnostic claim.**
   `DESIGN.md:167-171`. Enumerate `PH_SendStepEvent` (`physics-collision.md:603`) and reconcile the
   DAMAGE record's `rand()` claim (`DESIGN.md:190-194`); remove "the only consumer".
9. **Pin the remaining trace descriptions.**
   `health` → `+0xec` (`DESIGN.md:179`); `entsize` is logged, not asserted (`DESIGN.md:120,134`);
   clarify that the `.RPC` tail's `globalCount` is a count, not a separately stored record table.

### P2 — evidence and process

10. **Add a permitted real-asset repack check.**
    The byte-exact claim (`README.md:40`) needs a target that round-trips a real archive with
    `--keep-title` and compares bytes (the existing oracle is `tests/run_asset_tests.sh:87-94`,
    reachable only via `make assets`, `Makefile:4-5`). Until it runs in the permitted suite, label the
    claim "statically consistent, empirically unverified".
11. **Resolve or quarantine the `+0x130` contradiction in Phase 2.**
    `animation.md` (kind) vs `netcode.md` (frame source) cannot both be right. Add a contest marker
    to both notes and a follow-up item to dump `+0x08`, `+0x04`, `+0x130`, and `+0x170` together on a
    known entity; do not let the trace pick a winner by assertion.
12. **Report the `.SEQ` structural vs runtime counts separately.**
    The tools' "207 rings / 792 terminated" is defensible only as a structural census. The runtime
    contract is "206 loops / 793 one-shots"; print both, or print the runtime one with a note.

---

## 9. Limitations

- Binary semantics were taken from the Phase 2 notes and their audits; the only independent binary
  work here was parsing the shipped data files (`.RPC`, `.SEQ`, VPK payloads). No live Ghidra, no
  decompiled C, no disassembly was consulted in this pass.
- The retail assets were examined; the demo sibling was not. The `.SEQ` and `.RPC` counts may differ
  in the demo.
- The repack and real-asset validation were not run because the slice permitted only `make test` and
  `make selftest`; the byte-exact claim is therefore unverified, not refuted.
- `src/pal` was up to date, so `make` did not compile it; the FPU and FS findings are source-level.
- The `+0x130` conflict is reported as contested. The stronger entity-semantics evidence favours
  `+0x08` = frame and `+0x130` = kind, but the wire writer's use of `+0x130` has not been
  independently re-disassembled here, so this audit does not declare the wire semantics settled.
