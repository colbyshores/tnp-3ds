# Phase 2 Map-Geometry Audit — Independent Verification

**Auditor:** verifier agent (adversarial pass). **Date:** 2026-11-30.
**Target:** `research/notes/analysis/map-geometry.md` (509 lines, 13 sections), `research/notes/names/map.csv` (43 rows).
**Baseline:** `formats/vbm.md`, `analysis/loader-validation.md`, `types/engine-types.h`.
**Method:** read-only. Primary evidence `~/tools/ws/tnp_snapshot_v1/decomp/` — `tnp_decompiled.c`
(cited `L<lineno>`), `fixups.txt` (machine reference sites, cited `@0x…`), `functions.csv`,
`strings.txt`. Where the decompiler's pointer/FP arithmetic was ambiguous, byte-level truth was taken
from a capstone disassembly of `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`,
ImageBase 0x400000, `.text` RVA→file `+0x400`). Scratch: `/tmp/kilo/`.

**Verdict split:** **17 upheld, 4 partially upheld, 2 refuted, 1 resolved** across the headline claims,
plus **13 documented sub-corrections** (§4) — three of which change a port's record layout or free
path. **The collision headline survives; the 20-byte record field table does not.**

---

## 1. Verdict table

| # | Claim (§) | Evidence (quoted, VA / line) | Verdict |
|---|---|---|---|
| C1 | Collision never touches the BSP; `BSPnodes` refs are parser+renderer only (§0.2,§10) | fixups `006b5d94`: `ParseVBMFile` ×3 (@0x4953bc,0x4953ec,0x496424); renderer `FUN_00482a70/482b30/482d50/482ee0/483000/483390/483ac0` ×7. No ref in `0x45e–0x46e` | **upheld** |
| C2 | “exactly 13 references (5 parser, 8 renderer)” (§10) | 13 is the **decompiled-text** count (L113919…125108). Machine fixup sites = **10 (3 parser + 7 renderer funcs)**; parser also reaches nodes via locals `puVar16`/`local_798` | **partial** — direction right, count is a text artifact |
| C3 | Cell size = 256 world units (§5.2,§5.3) | `(face+8 − DAT_006b5dc0) * 0.00390625` = 1/256 (@0x496ad0); same in `Grid_CellRangeForSphere` (@0x46dc00) | **upheld** |
| C4 | Cell record stride = 20 B (`0x14`) (§5.1) | `n*0x14` carve; pointer walk `ecx-8 / ecx-0xc / +0x14` (@0x496cd0, 0x496fbc–0x49706a) | **upheld** |
| C5 | Records Z-sorted ascending (§5.1) | insert sorted by `(maxs.z@0x1c+mins.z@0x10)*0.5` (@0x496ad0); forward-pass assert `midZ > prev+0.001` (`0x4e5518`=−0.001) @0x496f04 | **upheld** |
| C6 | Record field table: `+0x04` mins.z, `+0x08` maxs.z, `+0x0c` highest floor Z, `+0x10` lowest **ceiling** Z (§5.1) | machine stores: `+0x04`=running **max(maxs.z)**, `+0x08`=running **min(mins.z)**, `+0x0c`=descending **floor** acc, `+0x10`=ascending **floor** acc (@0x496fbc `[edi-8]`, 0x496fc3 `[edi]`, 0x497062 `[ecx-8]`, 0x497065 `[ecx]`). Both acc gates `planeZ > +0.001` (`0x4e5520`). Ceiling is a **per-cell flag** (`DAT_006b5da4`, set when `planeZ < −0.001`) | **REFUTED** (3 of 4 rows wrong) |
| C7 | Precomputed running floor/ceiling Z exists at load (§0.2) | Running **floor** values precomputed to `+0x0c`/`+0x10`; **no per-record ceiling** — ceiling is the one-byte `vp_FaceGridHasCeiling` cell flag | **partial** |
| C8 | `Grid_BisectByZ` binary-searches the column (§5.3) | hand-rolled binary search, stride `0x14`, key `+0x0c` (@0x463a84–0x463abe); early-out `rec[0].+0x0c < z → −1` | **upheld** (return semantics imprecise, §4.7) |
| C9 | Records precomputed at load, not per-frame (§5.1) | `BuildFaceCellGrid` runs once from `SV_SpawnServer`/`CL_LoadLevel` after `VP_LoadMap` (@0x479460 L~145, @0x416fa0 L133-134) | **upheld** |
| P2 | `collDataOffset`(+104) dead; collision geometry **is** the face array (§0.3,§10) | header read is exactly `FUN_004ad130(&local_710,0x68,1,f)` = 104 B (@0x493f00 L123813); +104 is `local_6a8` (a `VPK_LookupFile` out-param), never the header. Collision cluster reads `DAT_006b5d5c` (faces) + grids + polyobjs; no separate blob | **upheld** |
| P3a | Every VBM section = `MM_TagMalloc(...,5,...)` (§0.1,§9) | all 22 `MM_TagMalloc` in `ParseVBMFile` pass tag 5; `BuildFaceCellGrid` 5 tag-5 allocs | **upheld for sections** (see P3b) |
| P3b | Single `MM_FreeTags(5,5)` releases the level (§0.1,§9) | `FUN_004702c0` → `FUN_00440570(5,5)`. **But** transient buffers are CRT-heap, not tag-5: 2×20000 B read buffers (`FUN_004ae680`, freed L125289-125290) and `DAT_006b5d78` heads array + 12 B list nodes (`FUN_004ae680`, freed by `BuildFaceCellGrid` via `FUN_004ae730`; **not** the zone tag-5 allocator) | **partial** |
| P3c | Surface-cache tag = 13 (§9) | `FUN_004a05c0` → `FUN_004405c0(DAT_006920c8,0xd,0xd)`; alloc `MM_TagMallocFromZone(DAT_006920c8,…,0xd,…,"surfcache")` L131695 | **upheld** |
| P3d | Resource demotion tag = 12 (§9) | `FUN_004702c0`: `if (+0x40==1){ clear +0x3c/+0x40; MM_ChangeTag(*(+0x38),0xc) }`; `MM_ChangeTag` writes ptr−0x24, requires owner≥0x100 for tag>9 | **upheld** |
| P4 | `VP_GetPolyFromActor` takes a runtime **entity**, `entity+0x08`=polyobj index (§0.4,§4) | `if (… *(int*)(param_1+8)<0 … DAT_006b5d9c<=*(int*)(param_1+8)) Fatal("VP_GetPolyFromActor…"); return DAT_006b5dc8 + *(int*)(param_1+8)*0xec;` (@0x484b60) | **upheld** |
| P4b | Actor grid `DAT_005245d8` and face grid `DAT_006b5dac` are distinct (§0.4,§4) | distinct globals; builders differ — `DAT_005245d8 = MM_Malloc(rows*cols*4,"a_polygrid")` in `FUN_00401000`; `DAT_006b5dac = MM_TagMalloc(rows*cols*4,5,"vp_FaceCellGrid")` in `BuildFaceCellGrid` | **upheld** (but a **third** grid omitted — see §4.8) |
| P4c | Traversal idiom genuinely shared (§4) | both branch off `Grid_CellRangeForSphere` + `cell=y*cols+x`, then per-cell candidate iteration → collide leaf. Structures differ: linked list of entity ptrs vs contiguous 20 B records | **partial** (shape shared, data structures not interchangeable) |
| P5 | `InitializePolyobjData` rebases+pre-rotates brush geometry **at load** (§0.4,§7) | `FUN_00498200`: subtracts `param_1[1..3]` (actor origin) from every vertex/surface-origin/uv/normal (L~126700), then builds sin/cos matrix from `angle/pitch/yaw` KVs (×0.017453293) and rotates in place (L126841–126940). Called from `SV_SpawnWorldActors` during load | **upheld** |
| P6a | Per-face lightmaps staged through `buildsurface`, consumed by `MungeTexture` (§8.1) | `MungeTexture` references `DAT_006b5d7c` ×10 (fixups @0x4a06c4…0x4a09c9); loader RLE per-face via `ftell/seek` (`FUN_004af200`/`FUN_004af3b0`) | **upheld** |
| P6b | 48-byte dimmer records (§8.2) | `MM_TagMalloc(local_6b8*0x30,…,"vbm_dimmers")`; `ptr = base + idx*0x30`; name read = 32 B at +0x08 | **upheld** (name field is 0x20, §4.5) |
| P6c | `VP_DimmerSetIntensity` ORs `0xf0000000` into face flags (§8.2) | `*(uint*)(iVar3+4) |= 0xf0000000` over `DAT_006b5d58[dimmer+0..count)` (@0x4a1260) | **upheld** |
| P6d | `DIM_InitLightStyles` resolves **13** light styles (§8.2) | function issues exactly **12** `FUN_004a1100("DIM_…")` calls; `strings.txt` holds exactly 12 `DIM_` names | **REFUTED** (12, not 13) |
| P6e | `colormap.lmp` consumed renderer-side in `R_InitMaterials` (§8.3) | `FUN_00483c10`: `FUN_00470090("colormap.lmp",&local_d4)` then `0x1000`-dword copy → `DAT_006b8460` (=64×256 ramp) | **upheld** |
| P7 | `buildsurface` element count unresolved; `DAT_006b5d80` is BSP count (§2 fn,§12) | `DAT_006b5d7c = MM_TagMalloc(local_77c*8,…); DAT_006b5d80 = local_6d0;` (L124545-124547). `local_77c = max(samplesU×samplesV)` over faces with a lightmap (L124391, gate `(flags&0x40000)==0`) | **resolved** (§3) |

---

## 2. The collision finding

**It survives.** World collision walks the face array through a 256-unit 2-D cell grid; it never
reads the BSP. But three details in the note are wrong and one is imprecise.

### 2.1 BSP reference inventory (C1/C2)
- Machine fixup sites for `DAT_006b5d94` = **10**: 3 in `ParseVBMFile` (@0x4953bc write, 0x4953ec,
  0x496424) and 7 renderer functions `0x482a70, 0x482b30, 0x482d50, 0x482ee0, 0x483000, 0x483390,
  0x483ac0` (one site each). The decompiled text shows 13 because the parser keeps local aliases
  (`puVar16`, `local_798`) and the alloc/zero/read of the array expansion is split across textual uses.
- “13 references / 5 parser / 8 renderer” matches the **text**, not the binary. Reword to: *“10 machine
  reference sites: 3 in the loader, 7 in renderer functions 0x482a70–0x483ac0”*.
- Zero collision-cluster (`0x45e…–0x46e…`) references. Renderer use confirmed: `FUN_00482b30`
  reads `DAT_006b5d94 + idx*0x5c + 0x2c` (4 corner vectors) and frustum-clips against `DAT_006b8180`.

### 2.2 Grid geometry (C3/C4/C5/C9) — **correct**
`Grid_InsertFace` (@0x496ad0) transforms `(mins.x,maxs.x,mins.y,maxs.y)` by `−origin` × `1/256`
(`0.00390625`), clamps to `[0,cols−1]×[0,rows−1]`, and inserts into the per-cell doubly-linked list
`DAT_006b5d78[y*cols+x]` sorted by mid-Z. `BuildFaceCellGrid` (@0x496cd0) then packs 20 B
(`n*0x14`) Z-ordered records into a rolling 20000 B `vp_FaceCell` arena (tag 5), asserting ascending
mid-Z (`"BuildFaceCellGrid: verifymidZ failure"` @0x51b080). Cell = 256 units.

### 2.3 **The 20-byte record field table is wrong** (C6/C7)
Byte-level store map (capstone, `BuildFaceCellGrid`):

| rec+ | note says | **actual** | store site |
|---|---|---|---|
| 0x00 | face ptr | face ptr | 0x496f32 `[edi-0x10]` |
| 0x04 | mins.z | **running max(face→maxs.z)** (descending pass) | 0x497062 `[ecx-8]` |
| 0x08 | maxs.z | **running min(face→mins.z)** (ascending pass) | 0x496fbc `[edi-8]` |
| 0x0c | running highest floor Z | **descending floor accumulator** (gate `planeZ>+0.001`) — the bisect key | 0x497065 `[ecx]` |
| 0x10 | running lowest **ceiling** Z | **ascending floor accumulator** (gate `planeZ>+0.001`) | 0x496fc3 `[edi]` |

The ceiling is **not** a per-record field: it is the one-byte `vp_FaceGridHasCeiling` cell array
(`DAT_006b5da4`), set when `planeZ < −0.001` (@0x496fb0). A port that copies the note's table will
read `+0x04/+0x08` as the face's own mins/maxs (they are column-envelope accumulators) and will look
for a ceiling Z at `+0x10` (it is a floor value). **Fix before the port touches the grid.**

### 2.4 `Grid_BisectByZ` (C8)
Real hand-rolled binary search over the `0x14`-stride records keyed on `+0x0c` (@0x463a84–0x463abe).
Early outs: `count==0 → −1`; `rec[0].+0x0c < z → −1`; `z < rec[last].+0x0c → count−1`. It converges
on the **descending-crossing bracket** (the caller then walks *down* colliding until `record+0x08`
exceeds `z+reach`), not exactly “the highest index with `rec[+0x0c] ≥ z`”. The note's “−1 if its first
record is already **above** z” is inverted — the condition is `rec[0].+0x0c < z` (topmost
running-floor below the query).

---

## 3. `buildsurface` element count — **resolved**

`ParseVBMFile` (@0x493f00), immediately after the face loop (L124388-124392):

```c
uVar13 = (short)samplesU * (short)samplesV;          /* lightmap texel count */
if ((uVar13 == 0) || ((faceflags & 0xe) != 0)) faceflags |= 0x40000;
if ((faceflags & 0x40000) == 0) {                    /* face HAS a lightmap */
  if (uVar13 - local_77c != 0 && (int)local_77c <= (int)uVar13) local_77c = uVar13;   /* max */
  ... SafeRead(local_714, 1, uVar13, f) ...
}
...
DAT_006b5d7c = MM_TagMalloc(local_77c * 8, 5, 0, "buildsurface");   /* L124545 */
DAT_006b5d80 = local_6d0;                                            /* L124546: BSP count! */
```

So **`buildsurface` element count = `local_77c` = the maximum lightmap area (largest `samplesU·samplesV`)
among faces that have a lightmap**, × 8 bytes/entry. It is **not** the BSP count, **not** the face count.
`DAT_006b5d80` is unambiguously the BSP node count (`MM_TagMalloc(local_6d0*0x5c,…,"BSPnodes")`, zeroed
as `DAT_006b5d80*0x17` dwords = 92 B/node). **§12 item 1 can be closed**; the §2 footnote is already
correct — §12 is stale and contradicts it.

---

## 4. Name-CSV verdicts (`names/map.csv`, 43 rows: 6 `V`, 37 `G`)

### 4.1 `V` names — 2 decisively unique, 3 rest on **shared** family asserts, 1 literal self-assert
`V` is defined by the note as “anchored by a **unique** embedded log string”. That uniqueness fails
for three of six: the assert is a copy-pasted function-name self-log shared by sibling functions.

| VA | name | anchor | verdict |
|---|---|---|---|
| 0x496cd0 | `BuildFaceCellGrid` | `"BuildFaceCellGrid: verifymidZ failure"` @0x51b080, **1 site** | **V OK** |
| 0x498200 | `InitializePolyobjData` | `"…: Invalid polyobj index %d"`/`"…: NULL worldactor"` @0x51b36c/0x51b3a0, **unique** | **V OK** |
| 0x484b60 | `VP_GetPolyFromActor` | `"…: Invalid polyobj index"` @0x51a804 — shared with **0x484bb0, 0x485160** | **V over-claims uniqueness** — body matches; keep name, note anchor is family-shared |
| 0x4a1260 | `VP_DimmerSetIntensity` | `"…: Invalid dimmer #%d"` @0x51b568 — shared with **0x4a1170/0x4a11b0/0x4a11f0** | **V over-claims uniqueness** — body (writes intensity, dirties faces) matches; keep name |
| 0x4972b0 | `KV_StringIdForKey` | `"KV_StringIdForKey: bad wa/key index"` @0x51b14c/0x51b170 — shared with **0x497330** | **V OK** (literal self-name; body returns the value's interned id) — but flag the shared string |
| 0x440b50 | `MM_ChangeTag` | `"MM_ChangeTag: got a pointer without ZONEID"`/`"…owner is required…"` @0x4f15fc/0x4f1634, **unique** | **V OK** |

### 4.2 `G` that is **provable → should be `V`**
- **0x4a1360 `VP_DimmerGetIntensity`** emits its own assert `"VP_DimmerGetIntensity:  Invalid dimmer
  #%d"` @0x51b594 and returns `*(float*)(idx*0x30+0x28+DAT_006b5db0)` (the intensity). Marked `G`.
  This is the **same evidence class as the `V` `VP_DimmerSetIntensity`** (both are self-naming asserts
  shared within the dimmer family). Either promote 0x4a1360 to `V`, or downgrade 0x4a1260 — the current
  split is internally inconsistent.

### 4.3 `G` with a **false rationale** (name plausible, comment wrong)
- **0x479460 `SV_SpawnServer`** — comment: “Matches the `sv_SpawnServer` cvar string.” **There is no
  such string** in the binary. The real supports are `"Unable to spawn server:  %s\n"` (this function)
  and its position as the server level-start. Name OK as `G`; rewrite the rationale.
- **0x497620 `SV_SpawnWorldActors`** — comment: “Matches the `sv_SpawnWorldActors` cvar string.” That
  string (@0x518c9c) is referenced by **`FUN_00477b60`**, *not* by 0x497620. Name is behaviourally
  right (iterates `DAT_006b5d64` world actors), but the cited evidence belongs to another function.
  Rewrite as call-graph evidence.
- **0x463b50 `PH_InitActorPoolFace`** — the engine string `"Warning: AllocActorPoolFace: Out of faces"`
  (@0x516f7c) lives in `FUN_00463410/0x463690/0x463800`, **not** here. 0x463b50 is identified only by
  its `"ph actorpoolface"`/`"ph actorpoolface vlist"` tag strings (which prove the *module*/purpose, not
  the exact function name). `G` stands; the phrase “Tag strings name the module” is correct, so this is
  a naming-risk note, not an error.

### 4.4 `G` names with elevated risk (not provable either way)
- **0x461700 `PH_TraceHull`** — the engine's own cluster string is `"PH_CollisionFace - null face"`
  (shared by 0x45ea00/0x460eb0/0x4612c0/0x461700). 0x461700 may be the real `PH_CollisionFace`, not a
  “TraceHull”. Keep `G` but record the alternate.
- **0x4a1100 `DIM_DimmerIndexForName`** — name OK; the note's claim that it is a **binary** search
  is wrong (§4.6).

### 4.5 Tier/no-change
The remaining 31 `G` names (`VP_LoadMap`, `CL_LoadLevel`, `VP_FreeLevel`, `MM_FreeTags*`, `SURF_FreeTags`,
`Grid_InsertFace`, `Grid_CellRangeForSphere`, `Grid_BisectByZ`, `KV_*`, `SV_ActorAllowedByGameRules`,
`PH_*` leafs, `R_InitMaterials`, `DIM_InitLightStyles`, `SURF_*LightmapRect`) have no self-naming anchor
and are correctly `G`. No clearly-wrong address/name pairing found.

---

## 5. Prioritized corrections

1. **[HIGH — port-breaking]** Replace the §5.1 record table. Actual layout: `+0x00` face,
   `+0x04` running max(maxs.z), `+0x08` running min(mins.z), `+0x0c` descending **floor** accumulator
   (bisect key), `+0x10` ascending **floor** accumulator. There is **no per-record ceiling Z**; ceiling
   is the per-cell byte flag `DAT_006b5da4`. (§2.3)
2. **[HIGH — lifetime]** §9 overstates “single `MM_FreeTags(5,5)` releases the level”. The transient
   parse buffers (2×20000 B) and the `DAT_006b5d78` heads array + 12 B list nodes are **CRT-heap**
   (`FUN_004ae680`, freed by `FUN_004ae730`), not tag-5 zone blocks; the nodes/heads are freed inside
   `BuildFaceCellGrid`. A port must reproduce those explicit frees (and must not expect tag-5 to reclaim
   them if a load aborts between parse and grid build). (§2, P3b)
3. **[HIGH — count]** “13 light styles” → **12** (`DIM_InitLightStyles` has 12 `FUN_004a1100` calls).
   The time-derived random phase attaches to **`DIM_FLASHRANDOM`** (`DAT_006b82c8`/`_DAT_006b82d0`), not
   `DIM_FLICKER`, and its sign is **plus** (`0.1 + (t&0xff)·0.00390625`), not minus. (§P6d, §5.1)
4. **[MED]** `buildsurface` count: state it as `local_77c = max(samplesU·samplesV)` over lightmapped
   faces; close §12 item 1 (it contradicts the already-correct §2 footnote). (§3)
5. **[MED]** Dimmer name field is **0x20** bytes (`+0x08..+0x27`, intensity at `+0x28`), not “0x30-byte
   field”; and `DIM_DimmerIndexForName`/`VP_DimmerSetIntensity` use a **linear** byte-wise strcmp scan,
   not a binary search. (§P6b, §8.2)
6. **[MED]** BSP ref count: “13” is a decompiled-text count. Real machine refs = **10 (3 loader + 7
   renderer funcs)**. The substantive “collision never touches the BSP” is unchanged. (§2.1)
7. **[LOW]** `Grid_BisectByZ`: the “−1 if first record already above z” wording is inverted
   (`rec[0].+0x0c < z`); the return is a downward-walk bracket endpoint, not exactly “highest index with
   `rec ≥ z`”. (§2.4)
8. **[LOW]** “Two grids” is incomplete: there are **three** per-cell grids — `DAT_005245d8` = `"a_polygrid"`
   (entity/polyobj pointers), `DAT_005245d4` = `"a_actorgrid"` (entity list via `entity+0x1a8`), and
   `DAT_006b5dac` = `"vp_FaceCellGrid"`. Both actor grids are built by **`FUN_00401000`** — this also
   **closes §12 item 3** (builder located; same `rows*cols` from `DAT_006b5d98/006b5d54`). (§P4b)
9. **[LOW]** §7.9 mislabels `face+0x20` as “verts”; `+0x20` is the owned **plane** copy, `+0x28` is the
   vertex-pointer array, `+0x34` is the texsys/uv pointer. Also §7.3 “0x104 = 136 B + 32 B” is
   arithmetically wrong (0x104−0x88 = 0x7C = 124 B of side tables). (§P5)
10. **[LOW]** Trace-result `type` is at **+0x02** (`param_5[2]`), not +0x01; `+0x03` also written. (§10)
11. **[LOW]** `InitializePolyobjData` reads KVs **`angle`/`pitch`/`yaw`** (×0.017453293), not
    “angle/pitch/roll”. (§7.8)
12. **[LOW]** `Grid_CellRangeForSphere` writes `{xmin,ymin,xmax,ymax}` to `param_1[0..3]`, not
    `{xmin,xmax,ymin,ymax}`. (§5.3)
13. **[LOW]** §1.3 says client does “`BuildFaceCellGrid()` and `SV_SpawnWorldActors()`” — actual order
    (both server and client) is **`SV_SpawnWorldActors` then `BuildFaceCellGrid`**. §1.2 is correct;
    §1.3 contradicts it.

---

## 6. Unresolved / notes for the coordinator
- **`V`-label policy:** the note defines `V` as a *unique* anchor, but 3/6 `V` rows (0x484b60, 0x4a1260,
  0x4972b0) rest on asserts shared with sibling functions, while an equally-anchored `G` (0x4a1360) was
  downgraded. Decide one rule (self-naming assert vs. unique string) and apply it uniformly; the *names*
  themselves are not in doubt.
- Two CSV `G` rationales cite cvar strings that live in **other** functions (0x479460, 0x497620) — the
  names survive on call-graph evidence, but the comments should not be quoted as proof.
- Nothing in this audit touches `~/tools/ws/tnp_analysis`; all evidence was read from the read-only
  snapshot plus a static capstone decode of `tnp.exe`.
