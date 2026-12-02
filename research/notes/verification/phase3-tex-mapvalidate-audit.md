# Phase 3 audit — TEX subsystem and `Map_Validate`

**Verifier model:** `litellm/deepseek-v4.1-flash` (independent pass; not the author of the
TEX or MAP code). Per project policy the preferred verifier is
`litellm/glm-5.3-flash-nvidia`; that endpoint was not used for this pass, so this file
records the fallback model that actually produced the result.

**Scope:** `src/engine/tex/` (implementation, header, README, selftest) and
`Map_Validate` plus its negative tests. No files other than this one were written; no
Ghidra workspace or `/mnt/nas/Vaults` was touched.

**Verdict letters**
- **U** — unproven / insufficient evidence for the claim as stated.
- **P** — proven/confirmed by the evidence inspected here.
- **R** — refuted (the evidence contradicts the claim).

For "is there a bug?" items the claim is phrased positively (e.g. "the ownership path is
free of double-free/dangling"), so **P** means "no defect found", **R** means "defect
found".

**Commands run**
- `make -C src/engine/tex/tests check VPK=TC/TNP.VPK` — **fails**: `make -C` changes
  working directory, so the relative VPK is read as `src/engine/tex/tests/TC/TNP.VPK`
  (`cannot read 'TC/TNP.VPK'`). Not a product defect; invocation error.
- `make -C src/engine/tex/tests check VPK="$PWD/TC/TNP.VPK"` — **passes**:
  1033/1033 `.TEX` entries loaded and validated; colormap reported 16384 B (64×256).
- `make -C src/engine/map/tests && ./src/engine/map/tests/map_selftest TC/MAPS.VPK` —
  **passes**: 23/23 `.VBM` maps loaded and validated; all negative tests pass; the
  per-map scan reports no ordering violations.

---

## A. TEX subsystem

| # | Claim audited | Verdict | Evidence |
|---|---|---|---|
| A1 | `Tex_Load` validates the header, mip offsets and full tiling chain; no unchecked offset or integer overflow | **P** (with the power-of-two gap in BUG-7) | `tex.c:477-546`: header ≥ 20, positive dims, per-level dims non-degenerate (`tex.c:500-511`), each `mipOfs` in `[0, blobSize]` (`tex.c:513-522`), `mipOfs[0] == 20` (`tex.c:523`), chain equality `mipOfs[i+1] == mipOfs[i] + size_i` (`tex.c:528-541`), and `mipOfs[3] + size_3 == blobSize` (`tex.c:543-546`). `ofs` is rejected when negative before any `size_t` cast, and `cur` is already ≤ `blobSize` before the chain addition, so no wrap is reachable on the port's targets. Note the "size_i == (w>>i)*(h>>i)" part is definitional (the header stores no sizes); the independent constraint is that the offsets obey those derived sizes and close exactly at EOF, which the code enforces. |
| A2 | The mips are raw data, not a per-mip RLE sub-encoding | **P** | `research/notes/formats/tex.md` §1.3/§5/§7.1 and `research/notes/analysis/textures.md` §2.2/§10.1 present producer evidence and byte-exact retail tiling for raw mips; RLE belongs to VBM lightmaps/`MungeTexture`, not `.TEX`. `tex.c:569` copies the decoded blob verbatim and points mips at `blob + mipOfs[i]`. The earlier per-mip-RLE claim is refuted; the code follows the corrected evidence. |
| A3 | `COLORMAP.LMP` is 16640 B on disk, 16384 B used; 64×256; row law `(0xff-v)>>2`; palette 768 B; transtbl 65536 B | **P** on the byte facts; the 16640-byte disk size is **not enforced** (BUG-8) | `tex.h:103` defines `TEX_COLORMAP_DISK_BYTES 16640` but it is unused; `tex.c:348-349` uses `TEX_COLORMAP_BYTES` (16384) as both `minDisk` and `keep`, so a 16384-B (or any ≥16384) colormap is accepted. Static asserts at `tex.c:23` and `tex.h` pin 16384 B / palette 768 / transtbl 65536. Row law appears at the two call sites and is `(0xff - v) >> 2` with `v` clamped to 0..255 (`tex.c:384-409`); `row` is clamped to 63. The selftest run reported the shipped colormap as 16640 B on disk / 16384 used. |
| A4 | No memory bug in the ownership/free/purge path (double free, dangling, leak) | **P** (no exploitable defect found; two low-severity semantics issues, BUG-8/BUG-9) | The whole blob is one `ZONE_TAG_PURGABLE` block with `&tex->pixels` as owner slot (`tex.c:561`); `zone.h:252-267` nulls that slot on free/purge, so `Tex_Free` cannot double free after a purge. Purge nulls `tex->pixels`; `Tex_GetMips` returns `TEX_ERR_MEMORY` when it is NULL (`tex.c:602-611`) before exposing the now-dangling `mip[]` sub-pointers, and no other accessor dereferences pixels. `Tex_Load` frees the handle and the resource blob on every failure path (`tex.c:555-566`). Residual: `Tex_BytesAllocated` still returns the original `blobSize` after a purge (`tex.c:647`), and the colormap's on-disk size is under-checked (BUG-8). |

---

## B. `Map_Validate` and its tests

| # | Claim audited | Verdict | Evidence |
|---|---|---|---|
| B1a | The invariants `Map_Validate` does check are computed correctly | **P** | Face plane/texsys/vertex pointer ranges and `textureId` (`map.c:2822-2859`), stored bbox non-inversion (`map.c:2860-2866`), BSP `planeNum` / children / `numFacesSubtree` (`map.c:2877-2904`), polyobj/dimmer/actor/dim-map ranges (`map.c:2906-2960`), world union vs vertex union (`map.c:2967-3002`), and face/actor cell membership (`map.c:3024-3110`). The world union is genuinely re-derived from vertices, not echoed from the face boxes. |
| B1b | The validator covers the invariants a wrong parser would break (completeness) | **R** | It does not check per-face stored `mins/maxs` against the vertex AABB (BUG-5), the per-cell Z keys/order that `Map_BisectByZ` depends on, absence/over-inclusion, or BSP cycles (BUG-3/BUG-6). `map.h:768` calls each branch "a separate, independently-falsifiable class"; the outside-world-box branch is not (BUG-2). |
| B2 | The 7 negative tests are genuine fault injections, not circular | **P** (falsifiable, not circular) — but test 5 does not exercise what it names (BUG-2) | Tests 1–4 and 6 directly corrupt a field/pointer and are rejected by an independent comparison (`map_selftest.c:626-670`); test 7 corrupts `worldMaxs` (`map_selftest.c:671-677`). None is constructed with the detection routine. Test 5 (`map_selftest.c:657-662`) sets `vertices[0].x = 100000` and is rejected, but by the **union** check at `map.c:2994-3001`, not by the "vertex outside world box" loop at `map.c:3003-3021`; that loop is unreachable once the union equality holds, so the test's stated class is never exercised. |
| B3 | `-1` is a documented BSP leaf sentinel per `map-geometry.md` | **U** as a format rule; **P** empirically | `map-geometry.md` §10 makes the BSP renderer-only and does not pin a leaf encoding; `map.h:779-787` and `map.c:2869-2876` say so honestly. `-1` is the only negative child in all 23 shipped maps, which supports the convention but does not establish it as a format rule. The code's acceptance set `{-1} ∪ [0, bspCount)` is a reasonable empirical choice, not a spec-derived one. |
| B4 | The validator runs on all 23 maps and passes; it would fail a real defect | **P** for pass and for the injected classes; **R** for "catches the real defect below" | The run reported 23/23 loaded and validated. It fails each injected fault above. It would **not** fail a cell whose records are not Z-sorted: `map.c:3053-3073` compares only `recs[r].face == f`, ignoring `runMaxZ`/`runMinZ`/`bisectZ`/`floorAscZ` and `hasCeiling` (`map.h:444-450`), while `Map_BisectByZ` (`map.c:2691-2714`, key test at `2703-2714`) assumes descending `bisectZ`. Scrambling `bisectZ` inside one cell passes `Map_Validate` and breaks the collision lookup. The selftest does check this ordering (`map_selftest.c:323-326`), but that is the selftest, not the validator. |

---

## Bugs (file:line)

1. **[LOW] Diagnostic format specifier unsupported.** `map.c:2996-2999` formats the union
   error with `%g`, but the port's formatter only implements `%s %d %u %x %%`
   (`map.c:125-194`; unknown specifiers fall through to the literal branch at
   `map.c:191-194`). The test output shows literal
   `world [%g,%g] vs union [%g,%g]`. Same class applies to any future `%g`.
2. **[LOW/MED] Redundant, unreachable "vertex outside world box" loop and a mislabeled
   test.** Once `map.c:2994-3001` requires `umin/umax == worldMins/Maxs` within
   `MAP_VALIDATE_TOL`, no vertex can violate the condition at `map.c:3012-3013`, so
   `map.c:3003-3021` is dead. `map_selftest.c:657-662` claims to test that loop but fails
   earlier at the union check. This also contradicts `map.h:768` ("each is a separate,
   independently-falsifiable class").
3. **[MED] Cell-record invariants are not validated.** `map.c:3053-3075` checks only
   presence of `f` in the recomputed cells. It does not check: (a) `bisectZ`
   non-increasing / `runMinZ`/`runMaxZ` consistency, which `Map_BisectByZ` relies on
   (`map.c:2703-2714`); (b) `hasCeiling` consistency with the ceiling flag/planeZ
   (`map.c:860-961`); (c) **absence** — a face present in a cell its vertex AABB does not
   overlap is accepted, and a stale/extra record can satisfy the presence test.
4. **[MED] The cell oracle is not independent of the insertion mapping.**
   `map.c:3047-3052` calls the same `cell_rect` used by `grid_insert_face`
   (`map.c:796-799`, builder at `map.c:881-961`). A defect in the high-edge convention
   (`ceil(hi*scale)-1`, prior audit item 4) is applied identically on both sides and is
   therefore invisible. The oracle also reuses the loader's vertex-AABB construction
   (`map.c:2781` mirroring `map.c:1693-1710`).
5. **[LOW/MED] A single face's inflated stored bbox is masked by the global world union.**
   `map.c:2994-2995` compares only the global union. A face whose `mins/maxs` are inflated
   but still inside another face's extent passes, and the grid over-includes that face in
   cells it does not occupy. The loader derives the box from vertices
   (`map.c:1693-1710`), so the per-face equality is checkable and currently unasserted.
6. **[LOW] BSP cycles are accepted.** `map.c:2885-2898` accepts any in-range child,
   including a self/ancestor reference; a cyclic BSP passes validation. If the renderer
   traverses recursively this is a stack-overflow input. (No cycle is required to be
   rejected by the current written contract, so this is a hardening gap, not a contract
   violation.)
7. **[LOW, TEX] No power-of-two check.** `tex.c:477-511` accepts any positive `w,h` whose
   four shifted dims remain positive and whose offsets tile the blob, e.g. 12×12. The
   format notes state power-of-two as a producer invariant, and non-power-of-two textures
   may violate surface-cache/renderer assumptions. Either reject non-powers-of-two or
   document the deliberate acceptance.
8. **[LOW, TEX] On-disk colormap size not enforced.** `tex.c:348-349` passes
   `TEX_COLORMAP_BYTES` (16384) as `minDisk`, so the claimed 16640-byte on-disk size
   (`tex.h:103`, unused) is never checked; a 16384-byte or partial-row file is accepted.
   Functionally harmless because only rows 0–63 are read, but it weakens validation and
   leaves a dead constant.
9. **[LOW, TEX] `Tex_BytesAllocated` lies after a purge.** `tex.c:647` returns
   `pixelsSize` even when the zone has purged the block and `tex->pixels == NULL`; callers
   see a nonzero allocation for zero resident bytes.
10. **[LOW, hardening] Relational comparison of out-of-object pointers is UB.**
    `map.c:2845-2846` (and the plane/texsys checks) compare arbitrary pointers
    relationally; `map_selftest.c:629` constructs `m->vertices + vertexCount + 8`, which is
    pointer arithmetic past one-past and is undefined at construction. Compare
    `uintptr_t` values instead.

---

## Numbered corrections

1. Give `map_format` a real `%g`/`%f` case (or convert the diagnostic to fixed-point
   integers with `%d`), then re-run the negative tests and confirm the message is numeric
   (`map.c:125-194`, `map.c:2996-2999`).
2. Delete the unreachable `map.c:3003-3021` loop, or move it before the union comparison
   and give it a fault class only it can catch; rename `map_selftest.c:657-662` to match
   the branch that actually rejects it, and soften the `map.h:768` claim accordingly.
3. Extend `Map_Validate` to check, per cell: `bisectZ` non-increasing, `runMinZ`/`runMaxZ`
   matching the loader's running construction, `floorAscZ` monotonic, and `hasCeiling`
   consistent with `MAP_FF_*` and planeZ (`map.c:3053-3075`, layout `map.h:444-450`).
4. Add the converse cell test: for every face and every cell, the face must be absent
   from cells its recomputed AABB does not overlap (catches over-inclusion and stale
   records), in addition to the current presence test.
5. Reimplement the expected cell range in the validator with a formula written
   independently of `cell_rect`, so the high-edge convention is actually oracled
   (`map.c:3047-3052` vs `map.c:796-799`).
6. Add a per-face check that stored `mins/maxs` equals the vertex AABB within
   `MAP_VALIDATE_TOL` (`map.c:2994-2995` currently checks only the global union).
7. If the renderer traverses the BSP, add a root DFS with a visited/depth bound to reject
   cycles (`map.c:2885-2898`); otherwise record the omission explicitly in `map.h`.
8. Decide and encode the power-of-two policy in `Tex_Load` (`tex.c:477-511`); prefer
   rejecting non-powers-of-two with a diagnostic consistent with the format notes.
9. Use `TEX_COLORMAP_DISK_BYTES` (16640) as the colormap `minDisk` in `tex.c:348`, or
   delete the constant and document that only 16384 bytes are required.
10. Return 0 from `Tex_BytesAllocated` when `tex->pixels == NULL` (`tex.c:647`).
11. Convert pointer range checks to `uintptr_t` arithmetic and avoid constructing
    out-of-object pointers in the test (`map.c:2845-2846`, `map_selftest.c:629`).

---

## Per-deliverable verdicts

- **TEX subsystem — `usable-with-fixes`.** The raw-mip model, tiling validation,
  colormap law and ownership/purge path are sound and the 1033/1033 retail run is real.
  Fixes 8–10 (power-of-two policy, colormap disk size, post-purge byte count) are minor
  hardening/consistency items; none is a demonstrated crash or data corruption.
- **`Map_Validate` + negative tests — `usable-with-fixes`.** The validator is a genuine
  improvement over the tautological pre-audit checks and does reject the injected
  index/cell/world faults on all 23 shipped maps. It is not complete: fix 1 (broken `%g`
  diagnostic), 2 (dead branch + mislabeled test), and especially 3–6 (cell Z-order,
  absence, independent cell mapping, per-face bbox) are needed before it can be called a
  full parser oracle. Fix 7 (cycles) and 11 (pointer UB) are hardening.
