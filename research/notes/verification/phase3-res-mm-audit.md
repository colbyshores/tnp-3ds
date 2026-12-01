# Phase 3 — RES / MM Zone Adversarial Audit

**Verifier:** `litellm/deepseek-v4.1-flash` (task-pinned; this is the fallback model, not the
preferred `glm-5.3-flash-nvidia`).
**Date:** 2026-12-01
**Scope:** `src/engine/zone/`, `src/engine/resource/`, the shared `src/asset/` VPK codec they
depend on, the subsystem table wiring, the comparison harness, and the two retail packs in `TC/`.
**Method:** source review plus the authorized builds/tests and independent real-pack comparisons
below. No Ghidra, no `git`, no writes outside this one file, no access to `/mnt/nas/Vaults`.

**Independence note:** the task-supplied summary was treated as a hypothesis, not evidence. The
five-entry and one-entry byte comparisons were re-run by this verifier, and all claimed test
results were re-confirmed. The allocator's scan and purge logic was re-derived from `zone.c`
rather than accepted from `research/notes/analysis/zone-allocator.md`.

---

## 1. Evidence actually executed

| Check | Command | Result |
|---|---|---|
| Zone tests | `make -C src/engine/zone test` | `zone tests: 172 checks, 0 failures.` |
| Engine build | `make -C src/engine` | links `tnp_engine` |
| PAL boundary | `make -C src/engine boundary` | `engine-object undefined symbols:` (empty), `PAL boundary OK` |
| Resource test build | `cd src/engine/resource/tests && make` | `Nothing to be done for 'all'.` |
| TNP.VPK compare | `VPK=TC/TNP.VPK VPKTOOL=... ./check_vs_vpktool.sh` | 5/5 entries byte-identical |
| MAPS.VPK compare | `VPK=TC/MAPS.VPK NAMES='MAPS\COMPANY.VBM' ...` | 1/1 entry byte-identical (2,711,547 B) |
| Symbol audit | `nm -u` on `zone.o`, `resource.o` | `PAL_*` + `__stack_chk_fail` only; resource additionally only `vpk_*` |

Entries compared in `TNP.VPK`: `ANIMS.SEQ`, `DEFAULT.RPC`, `DEFAULT.TEX`, `CONSOLE.SFD`,
`TEXTURES\ACID01.TEX` (explicit stored and RLE-compressed cases). `MAPS.VPK`: `MAPS\COMPANY.VBM`.
All payloads came from the retail packs, so this is external evidence, not a port-vs-port test.

**Not executed, therefore not claimed:** the ILP32 `make layout32` target (out of the authorized
command set). Layout verdicts below are source-level only.

---

## 2. Per-item verdicts

`U` = uphold, `P` = partial, `R` = reject.

| Item | Verdict | Evidence / reason |
|---|---|---|
| A1 Faithfulness to pinned spec (sizes, split thresholds, header) | **P** | `ZONE_HEADER_SIZE`/`ZONE_BLOCK_SIZE` reproduce `(user + header + 4 + 7) & ~7` (`zone.h:100-105`); the 0x28 block header is `sizeof(ZoneBlock)` on ILP32 and 0x38 on LP64 (`zone.h:117-140`). Alloc split is `slack > 0x40`, shrink split `slack > 0x3f` (`zone.c:697`, `zone.c:809`). Upheld. But the scan/purge cursor sequence is **not** the note's pseudocode and the note is internally inconsistent (see A8). Cannot be called faithful. |
| A2 Bidirectional coalescing + invariant | **U** | `zone_free_block` merges backward when `prev` is free and forward when `next` is free, then re-links; the `prev->tag == FREE` branch is load-bearing because the footer lives at `block + size - 4` and a freed `next` is only reachable through `prev->next` (`zone.c:535-591`). `Zone_CheckHeap` enforces `block + size == next` and "two consecutive free blocks" (`zone.c:969-985`). Tests exercise both neighbours (`test_zone.c:514-565`, `test_zone.c:661-700`). |
| A3 Fatal double-free / corruption checks | **U** | Double free, free of an interior pointer, `free(NULL)`, `reserve` after use, and purgable-without-owner all reach `zone_fatal` (`zone.c:539-547`, `zone.c:751-780`, `zone.c:493-505`, `zone.c:709-714`). Tests force each path. |
| A4 Owner-slot nulling | **U** | Every freed block nulls a plausible owner slot (`(uintptr_t) > 0x100` guard) and clears the tag; verified by `test_purge` (`zone.c:570-573`). The owner slot is part of the block header, not an external table. |
| A5 Reserve / shrink semantics | **P** | Shrink splits when `slack > 0x3f` and never coalesces, matching the asymmetry (`zone.c:797-820`); reserve is a documented PD-4 redesign with a one-whole-free-block guard (`zone.c:479-519`) and is tested. But `Zone_Reserve` does not re-check `rounded < zone_min_size()`, so `zone_round` overflow reaches `zone_init` with size 0 (D1), and `totalSize` is `uint32_t` (D3). |
| A6 Tag semantics (purgable > 9, owner required, level tags) | **U** | `ZONE_TAG_PURGABLE 10`, `RESOURCE 12`, `SURFACE 13`, `PERMANENT 1`; purgable allocations require an owner slot; `Zone_TagFree`/`ChangeTag` match the census (`zone.h:57-82`, `zone.c:709-714`, `zone.c:825-866`). |
| A7 Size-overflow and large-zone hygiene | **R** | No overflow guard on the size formula in alloc/shrink, and no >4 GiB guard in `zone_init`; two concrete corruptions are reachable through the public API (D1, D2). |
| A8 Scan / purge cursor fidelity to the note | **P** | The port uses `last = restart->next; rover = last->next` in the purge branch, while the note's §4.2 prints `p = last->next` and then tests `last->tag` (`zone.c:656-661` vs `zone-allocator.md` §4.2). The note's `else if` chain and final test (`last->tag != 0 || last->size >= need → break`) would break on an allocated `last`; taken literally it allocates over a non-free block. The note is garbled, so neither fidelity nor a runtime defect can be asserted from it. **However**, the port's own `end` wrap pointer is a real liveness bug (D5). |
| B1 Mount / lookup on real packs | **U** | Header and index parse via libasset; `dirLen / 18` rejects trailing bytes; duplicate names are `FORMAT`; lookups are case-insensitive; `Resource_Init` failure shuts down cleanly (`resource.c:149-230`). Ran on `TC/TNP.VPK` and `TC/MAPS.VPK`. |
| B2 Stored and RLE read paths | **U** | `storedlen > ulen` is rejected; output capacity is capped; RLE size is queried before allocating; stored payloads are read directly into the caller buffer (`resource.c:236-337`). All six real entries matched `vpktool` byte-for-byte. |
| B3 Is the comparison real? | **U** | Yes. Three packs/two commands independently reproduced. The harness itself has an argument bug (D7), but the env-`VPK` + env-`NAMES` form used here is sound. |
| B4 No duplicate codec | **U** | The engine does not re-parse the VPK header/index; it uses `vpk_archive_parse/find/entry_uncompressed_size/rle_decompressed_size/decode_entry`. The stored path is a single `PAL_FS_Read`, not a second decoder (`resource.c:275-334`). |
| B5 Buffer order / bounds / PAL use | **U** | No unbounded `memcpy`/`strcpy`; staged size is capped; `PAL_Mem_*`/`PAL_FS_*` only; no `malloc`/`open` (`resource.c`, `nm -u`). The zero-length compressed entry is an error-code nit (D6), not a bounds bug. |
| C1 PAL boundary claim | **U** | The claim is correctly scoped to **engine objects**; the binary legitimately pulls SDL through `libpal.a` (`src/engine/Makefile:9-15`, `:59-64`). The allowlist also admits `Resource_*`/`Zone_*`/`vpk_*` intra-project symbols, which is intended. |
| C2 Subsystem wiring | **P** | `RES_Init`/`MM_Init` are honest stubs and the table entries are present (`engine_subsystems.c:82-87`, `:140-142`); the README discloses the wiring as incomplete. Usable as a slice, not the final integration. |
| C3 Test adequacy | **U** | 172/0 zone checks cover the four documented assertions, purge partiality, reserve, owner slots, tag free, shrink, layout offsets; resource comparisons cover stored and RLE on two real packs. Gaps are listed in §5 and are refinements, not a basis to reject. |

**Deliverable verdicts (required vocabulary):**

- **MM zone allocator: `usable-with-fixes`.** The core allocator is faithful and well-tested, but
  has an API-level size-overflow corruption pair (D1/D2) and a reachable inline-purge hang (D5).
- **RES resource layer: `usable-with-fixes`.** Byte-exact on both retail packs, PAL-only, and
  bounded; the residual issues are a zero-length compressed-entry misreport (D6) and unwired
  initialization (C2). "Fixes" here are small.
- **Integration status: partial, honestly disclosed.** Not rework.

---

## 3. Memory-safety / liveness defects (confirmed by code trace)

| # | Defect | Location | Trigger | Consequence |
|---|---|---|---|---|
| D1 | `Zone_Reserve` accepts a `rounded == 0` overflow | `zone.c:483-489`, `:500-517` | `size` in `[SIZE_MAX-6, SIZE_MAX]` so `zone_round(size) == 0` | Guard `rounded >= totalSize` and `totalSize - rounded < min` both pass; `room = totalSize`; `child = parent + totalSize` is one past the arena; `zone_init(child, 0)` writes the child descriptor, sentinel, and a footer at an underflowed offset (`first->size = 0 - 0x30`) — out-of-bounds write / segfault. |
| D2 | `ZONE_BLOCK_SIZE` overflow in alloc and shrink | `zone.h:100-105`; `zone.c:641`, `:685-704`, `:797-820` | `size = SIZE_MAX-0x42` (LP64) makes `need == 0` (analogous ILP32 value `0xFFFFFFCD`) | `slack = alloc->size`; split sets `tail = (ZoneBlock *) alloc`, then `tail->prev = alloc` (self), `alloc->next = tail` (self), `alloc->size = 0`; footer/owner writes land in the previous block. `Zone_Shrink` with the same size makes `tail == block` and rewrites the block over itself. |
| D3 | `zone_init` narrows a >4 GiB arena to `uint32_t` | `zone.c:431`, `:458-471` (caller `:458`) | `Zone_Create(name, size)` with `size > 0xFFFFFFFF` | `totalSize` and `first->size` truncate; the zone silently exposes a small first block while the PAL allocation is larger. `Zone_CheckHeap` uses the truncated `totalSize` as its limit, and reserve arithmetic inherits it. Silent wrong-size, not immediate corruption. |
| D4 | `Zone_CheckHeap` dereferences an untrusted `block->size` before bounding it | `zone.c:965-981` (footer read at `:968`) | any heap whose block header `size` was corrupted | `zone_footer_of(block)` computes `block + size - 4` from the corrupt size and reads there before the `block + size == next` test. A validator meant to report corruption can instead read out of bounds or segfault. |
| D5 | Inline-purge scan can free the fixed `end` wrap pointer, then never terminate | `zone.c:634-635`, `:642-646`, `:651-661`, `:681-682` | cursor block `S` (allocated) whose `prev` `A` is free, with a purgable block `P` immediately before `A`, and a request larger than `P+A` | Scan wraps, purges `P`; `zone_free_block(P)` merges `P` with `A`, so the saved `end == A` becomes interior. `rover` cycles the chain but can never equal the stale `end`; the allocation hangs instead of returning `NULL`. |
| D6 | Zero-length compressed entry allocates 0 bytes | `resource.c:288-289` | a compressed entry with `storedlen == 0` (or consumed `read_all`) | `PAL_Mem_Alloc(0)` may return NULL → reported as `RESOURCE_ERR_MEMORY` instead of the format error. If it returns non-NULL, the RLE size query on 0 bytes rejects it as `FORMAT`. Error-code classification only. |
| D7 | Comparison harness mis-parses `VPK=path ./check ENTRY...` | `src/engine/resource/tests/check_vs_vpktool.sh:20-22` | env `VPK` set and a positional entry name supplied | `VPK=$1` overwrites the env pack path with the first entry name, so the documented mixed form reads the wrong file. The env-`VPK` + env-`NAMES` form (no positionals) used here is unaffected. |

D5 is a code-trace finding; its reproduction sketch above was not compiled into a test because that
would exceed the authorized command set. D1/D2 are exact-arithmetic findings, not guesses.

---

## 4. Ranked corrections

1. **Fix the purge-scan wrap point (D5).** Do not terminate on a block pointer that coalescing can
   absorb. Use a sentinel/lap counter or recompute `end` after every inline free; also make the
   purge branch re-check the merged size before continuing. Highest consequence: a normal-size
   zone can hang under fragmentation, and a hang is worse than a clean OOM.
2. **Guard the size arithmetic in `Zone_Reserve`, `Zone_Alloc`, and `Zone_Shrink` (D1/D2).**
   Reject `rounded < zone_min_size()` in reserve (the create path already does), and reject a
   wrapped `need` (`need < ZONE_MIN_BLOCK`) before the split. This converts two corruptions into
   `zone_fatal`/`NULL`. Cheap, no hot-path cost.
3. **Reject >4 GiB arenas or store `size_t` totals (D3).** `Zone_Create` should fail cleanly when
   `size > UINT32_MAX`, or the descriptor should carry a `size_t` total. Until then, document the
   4 GiB ceiling rather than silently truncating.
4. **Harden `Zone_CheckHeap` ordering (D4).** Bounds-check `block->size` (`size >= header+footer`,
   `block + size <= limit`) before computing the footer; return the "block chain left the zone"
   message instead of faulting. The checker is the last line of defence and must not share the
   corruption's failure mode.
5. **Reconcile the scan/cursor with the binary and fix the note (A8).** The note's §4.2 pseudocode
   is not executable as written. Either correct the note from a disassembly pass or explicitly
   mark the port's `last/rover` sequence as a repair, and add a test that pins the cursor after a
   partial purge adjacent to the wrap point. Do not claim byte-faithful scan order until one of
   those is done.
6. **Reconcile the backward-merge `searchHead` update.** The note retains `b->prev`; the port uses
   the merged block (`zone.c:573-578` vs the note's §4.2 `searchHead = b->prev`). The merged value
   is the only coherent choice, but the divergence should be recorded as a deliberate repair.
7. **Fix the zero-length compressed path (D6).** Treat `storedlen == 0` as `RESOURCE_ERR_FORMAT`
   before allocating, and keep `PAL_Mem_Alloc(0)` out of the error taxonomy.
8. **Fix the harness argument parse (D7).** Treat only `key=value` positionals as overrides, or
   reject positional names when `VPK` is set. The current form silently reads the wrong pack.
9. **Wire or clearly quarantine RES/MM.** Replace the stubs (`engine_subsystems.c:82-87`) or keep
   the disclosure prominent; do not let a later table edit imply initialization that does not
   happen.

---

## 5. Residual gaps (not defects)

- ILP32 layout assertions were not executed here; only source-level `_Static_assert`s.
- `Zone_CheckHeap` does not verify the last block ends at the arena end or that the sentinel's
  `prev` links back to it; it follows `next` until the sentinel. Worth adding, low priority.
- `Zone_TagFree`/`Zone_Purge` capture `next` before freeing, so when the freed block merges
  forward the loop visits the absorbed header once. It is benign today because that header's
  `next` still points to the block after the merged region and its tag is `FREE`, but it is
  fragile; a `next` that survives the merge would be safer.
- `Resource_LoadFile` re-validates `filepos/filelen` at load (`resource.c:258-271`) but not at
  mount; a corrupt index benignly returns `FORMAT` instead of being rejected earlier.

---

## 6. Provenance

- Audit written by `litellm/deepseek-v4.1-flash`. The preferred verifier
  (`litellm/glm-5.3-flash-nvidia`) was not used for this file.
- Binary-analysis notes consulted: `research/notes/analysis/zone-allocator.md`; the note's §4.2
  is itself inconsistent and is flagged rather than trusted.
- This file is the only artifact created or edited by this audit. Build products (`*.o`,
  `tnp_engine`) are outputs of the authorized commands, not source edits.
