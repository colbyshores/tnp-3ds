# Phase 2 Textures & Colour Audit — Independent Verification

**Auditor:** verifier agent (adversarial pass). **Date:** 2026-11-30.
**Target:** `research/notes/analysis/textures.md` (613 lines, 12 sections); `research/notes/names/textures.csv` (14 rows, 3 `V`).
**Baseline:** `types/texture.md`, `formats/tex.md`, `analysis/renderer.md` + `verification/renderer-audit.md` (authoritative `MungeTexture` corrections), `analysis/map-geometry.md` §8, `types/engine-types.h`.
**Evidence:** `~/tools/ws/tnp_snapshot_v1/decomp/` (read-only; cited `L<lineno>`, fixup sites `@0x…`); capstone disassembly of `research/bin/tnp_z_extract/tnp.exe` (ImageBase `0x400000`, SHA-256 `1b67aba5…af92b`); an independent VPK/RLE/`.TEX` reader and VBM parser in `/tmp/kilo/tex/`. No workspace, vault, or git mutation.

**Verdict key:** `U` upheld · `P` partially upheld · `R` refuted · `I` insufficient.

**Result.** Headline questions 1–9: **3 upheld (1, 5, 8) · 6 partial (2, 3, 4, 6, 7, 9) · 0 refuted outright.**
31 audited sub-claims: **21 U · 2 P · 8 R.** The `.TEX` tiling claim is **true: 1033/1033**.
Two renderer-audit corrections are **regressed** by this note (§6.6 RNG scroll; §6.6/CSV padding amount), and two port-facing
numbers are wrong (surface dimension law; surface-cache zone size). The three requested cross-note corrections are all **correct**.

---

## 1. Verdict table

| # | Claim (§) | Evidence (quoted, VA / line) | Verdict |
|---|---|---|---|
| C1a | 1033/1033 retail `.TEX` tile the 20-B + 4-mip layout (§2) | own decode of all 2169 VPK entries: 1033 `.TEX` (590 RLE / 443 stored) → **1033 tile, 0 fail**; `mipOfs[0]==20`, chain, `ofs[3]+size₃==EOF` all 1033 | **U** |
| C1b | `rmiptex_t +0x10` is `mipOfs[3]`, read by `VP_GetFaceMipPixels` | `0x484ae7: mov eax,[ecx+edx*4+4]` with `edx=[0x6afc38]`; `edx` can be 3 (§C1d) ⇒ `+0x10` read | **U** |
| C1c | `FUN_00403c00` is a vtable thunk, not a parser | `0x403c00: mov ecx,[0x524620] … call [eax+0x28]`; never touches a `.TEX` header | **U** |
| C1d | `DAT_006afc38` is a mip selector | every writer stores 0/1/2/3 (`0x48d9b1–0x48d9f9`); readers use `0x10>>mip`, `mipOfs[mip]`, `PTR_FUN_0051b4e8[mip]`, `4-mip` | **U** |
| C2a | Surface = `16·lmW × 16·lmH` at mip 0; alloc `dstH·dstW` | `L131689 DAT_006afc00 = 0x10>>mip`; `L131691/92 dst = scale·(face+0x3a/+0x3c)`; `L131695 MM_TagMallocFromZone(…, dstH·dstW, 0xd)` | **U** |
| C2b | 16× scale "confirmed three ways" | (i) setup above; (ii) mip-0 blitter `0x4a140e/0x4a1411 sar … ,4`; (iii) rasteriser `*0.0625` (`L132145`–`L132160`) | **U** |
| C2c | "the lightmap is a 1/16-scale grid of the texture", i.e. **lightmap = texture/16** | 206,990 real VBM faces (201,674 with a non-empty lightmap): `16·samplesU == texW` on **9.6 %**, `16·samplesV == texH` on **11.0 %**, both on **1.88 %**; ratio 0.19×–106×, median 1.00/1.25. `samplesU/V` is the face's own lightmap grid (validated: every `lmOff+samplesU·samplesV` lies inside its file, 0 overruns; several maps end exactly at EOF), not a function of the texture size | **R** |
| C3a | `(0xff−light)>>2<<8` appears **identically at three sites** | identical at two: Munge `0x4a079f sub/shl 6/and dl,0` and `0x49191f mov ecx,0xff; 0x491928 sub ecx,ebx; 0x491931 shl 6; 0x491934 and 0xff00`. Site 2 matches once the preceding `0x49191f mov ecx,0xff / 0x491928 sub ecx,ebx` is included (the note's site-2 formula omits it). Third (`0x4916c2`) is `ftol(fsin·16.0 − (−32.0)) & 0xff << 8` — a bounded brightness row, no inversion/`>>2` | **R** (2 of 3) |
| C3b | 64 of the file's 65 rows addressable | `colormap.lmp` = **16,640 = 65×256**; loader copies `0x1000` dwords = **16,384 = rows 0–63** (`0x483c41` copy loop); all row producers ≤63 | **U** |
| C3c | No code path forms an offset ≥ `0x4000` | lightmap law max 63·256+255=`0x3fff`; sine row ∈ **[16,48]** (`0x4e5458`=16.0, `0x4e5460`=−32.0); dead full-colormap drawer `0x49c7e0` clamps `cl→0x3f` (`0x49cabf`) | **U** |
| C3d | "Light `0xff` → row 0 (**identity**)" | row 0 = `00 01 03 08 0b 0c 0e 10 …` (126 distinct values) — a palette **remap**, not identity; row 64 is the all-zero row and is not copied | **R** |
| C4a | Gamma/brightness/contrast LUT is 256 bytes | `L113232 MM_Malloc(0x100,"gammatable")`; rebuilt `i<0x100` in `FUN_00482350` | **U** |
| C4b | … and never acts on the colormap | only writer of `DAT_006b8460` is the `colormap.lmp` `0x1000`-dword copy (`@0x483c41`); every `DAT_0069154c` site (fixups `0x481cd2…0x482928`) reads palette only | **U** |
| C4c | `BRIGHTNESS`/`CONTRAST` default **1.0** (§4, CSV `0x481c80`) | `FUN_0042f910(…"BRIGHTNESS",0x3f000000,1)` and `…"CONTRAST",0x3f000000,1`; `0x3f000000` = **0.5**. `GAMMA` 0x3f4ccccd = 0.8 is right | **R** |
| C5a | `+0x68`/`+0x6c` are one coherent dimmer pair, 8-B `{dimmer,noise}` | `0x4a06d8 mov ax,[ebp+0x68]; 0x4a06e1 mov edi,[ebp+0x6c]; [edi]=dimmer, [edi+4]=noise, *[dimmer+0x28], add edi,8` | **U** |
| C5b | `+0x74` = 16-bit light mask, `+0x78` = stamp vs `DAT_006bc5d0` | rasteriser tests `*(ushort*)(face+0x74) & (1<<slot)` over 16 slots `0x6b82e0–0x6b831c`; writer `mov word [piVar7+0x1d], or (1<<slot)` + `piVar7[0x1e]=DAT_006bc5d0`; Munge `cmp word [ebp+0x74],0` / `0x4a074a–0x4a0755 mov eax,[ebp+0x78]; cmp eax,[0x6bc5d0]` (fires on **equal**) | **U** |
| C5c | Agrees with corrected `rface_t` (`dimCount@68`,`dims@6c`,`mungePending@74`) | offsets/sizes agree exactly; semantic names differ (`mungePending`→`lightMask`, `owner`→`lightStamp`) and `+0x78` is `int32`, not `void*` — see §3 | **U** (naming deltas) |
| C6a | `DAT_006b61d0` = `vp_ambientlight`, default 32, clamp `[0,255]` | `0x4842be call 0x42f810("vp_ambientlight"@0x51a50c, FUN_004852d0, 1)`; `0x4842c6 mov [0x6b61d0],0x20`; handler `0x4852f9 atoi`, `0x485303–0x48531b` clamp | **U** |
| C6b | … is a **cvar** | registered by `FUN_0042f810` (allocates from the `"concmds"` pool and stores a function pointer), **not** `FUN_0042f910` (variable + default + `CON_ClampVariable`). It is a console **command**; `DAT_006b61d0` is a plain global | **R** |
| C6c | … and is the **only** whole-cache invalidation | it is the only whole-cache **dirtier**, but `flushcache` = `VP_FreeSurfaceCache` `0x4a05c0 → MM_FreeTagFromZone(zone,0xd,0xd)` frees every surface | **P** |
| C7a | `.TBL` tints selected by `face+0x2d`, index 0 = NULL | selection index/offset right (`0x491586/0x4915d0 mov al,[esi+0x2d]`; `0x491603 mov ecx,[eax*4+0x6b83e0]`; `_DAT_006b83e0=0`), but `pfVar8 = DAT_006b73b4 = param_1`, set by `VP_RenderActor` to the **actor/entity** (stride `0xb0`), **not** the VBM `rface_t` | **P** |
| C7b | `redmap.lmp` never loaded | 0 occurrences of `redmap`/`REDMAP`/`RedMap` in `tnp.exe`; absent from all 14 shipped `.TXT` lists | **U** |
| C7c | Tint order "red1, slime, black1, char, … redtint, goldtst, grblood" | loader call order in `FUN_00483c10`: `0x6b83e4` red1, `e8` slime, **`ec` char**, **`f0` black1**, `f4` red2brn, `f8` bluetst, `fc` water, **`0x6b8400` goldtst**, **`04` redtint**, `08` grblood — two swaps | **R** |
| C8a | Correction: `formats/tex.md` §1.3/§7.1 — `.TEX` mips are **not** RLE | the RLE decode at `0x4a06a7–0x4a06d6` consumes `*(ushort**)(face+0x54)` (lightmap row offsets), never `RES_GetData(textureId)`; blitters read raw mip bytes; tiling proves raw mips | **U — accept** |
| C8b | Correction: `formats/tex.md` §3 — `+0x3a/+0x3c` lightmap dims, `+0x54` `LightmapBlob*`, `:126912` not in Munge | `+0x3a/+0x3c` used as the lightmap row length / `w·h`; `+0x54` is the row-offset table; L126912 is inside `InitializePolyobjData` (`L126582`) | **U — accept** |
| C8c | Correction: `formats/sfd.md` §80 — `DAT_006b7e50` is `transtbl.lmp` | `FUN_00483c10` loads `"transtbl.lmp"` into `&DAT_006b7e50` (`@0x483c46`); `colormap.lmp` → `DAT_006b8460` | **U — accept** |
| C9a | `textures.csv` = 14 rows, 3 `V` | count and confidence column verified | **U** |
| C9b | The 3 `V` anchors name the specific function | `0x481c80` unique `vampire.pal`/`gammatable`/`Unable to set default video mode`; `0x4852d0` unique `vp_ambientlight = %d`; `0x4a10f0` one-instruction decisive body (`or dword [eax+4],0xf0000000`) | **U** |
| C9c | The 3 "dropped" addresses are proposed elsewhere | `0x483c10`→`map.csv:41 R_InitMaterials`; `0x470090`→`resource.csv:20 RES_FindGame`; `0x43e510`→`scripting.csv:17` **and** `renderer.csv:66` | **U** |
| C9d | No unresolved name collision | 4 textures rows duplicate `renderer.csv` (below), and `0x43e510` is double-proposed; §9 also re-proposes conflicting names for `0x483c10`/`0x470090` | **R** |
| S1 | Surface-cache zone = 0x80000 or **0x180000** (§5.1, `types/texture.md`) | `0x4a0595 setle; 0x4a0598 dec; 0x4a0599 and 0x180000; 0x4a059e add 0x80000` ⇒ large case = **0x200000**, not 0x180000 | **R** |

---

## 2. `.TEX` tiling re-validation — true counts (C1)

| source | unique `.TEX` | tile | fail | notes |
|---|--:|--:|--:|---|
| `TNP.VPK` (retail) | **1033** | **1033** | 0 | 590 `compresstype=1` (RLE) + 443 stored; all 590 decode with exact `oSize` and `0x97` terminator |
| `unpacked/TNP` loose tree | 1033 | 1033 | 0 | 443 stored pass directly; the 590 "fails" are the extractor writing the **still-compressed** blob — after `CCompressor_Decompress` all pass |
| `TC/TNP.VPK` | 1033 | 1033 | 0 | identical entry set |
| `TC/MAPS.VPK` | 0 | — | — | 23 `.VBM` only |

Checks applied to every file: `mipOfs[0]==20`; `mipOfs[i+1]==mipOfs[i]+(w>>i)(h>>i)`; `mipOfs[3]+(w>>3)(h>>3)==filesize`; dimensions a power of two.
Result **1033/1033 in every case, zero failures**. The note's count is accurate; the only trap is the stale compressed
loose files, which are an extraction artifact, not a format violation. The demo `.TEX` set is **not on disk**
(`tnp_demo_extract/` holds only `tnp.exe`), so `formats/tex.md`'s "247/247 demo" claim could not be re-run — it is
neither confirmed nor contradicted here.

Also verified: `TR_ADV01.TEX` 256×64 `(20,16404,20500,21524)` 21,780 B and `DEFAULT.TEX` 64×64 `(20,4116,5140,5396)` 5,460 B
match the note exactly. **`TEXTURES\RED.TEX` is 8×8 with mip 3 = 1×1**, which refutes `formats/tex.md` OQ3 ("no 1×1 floor observed").

---

## 3. `rface_t` cross-check (C5)

No structural disagreement. Offsets and sizes are identical between the note and `engine-types.h`; only names/types for the
last two dwords diverge.

| off | note | `engine-types.h` | ruling |
|---|---|---|---|
| `+0x68` | `dimCount` | `short dimCount` (abs of negative file value) | agree |
| `+0x6c` | `dims`, 8-B `{dimmer, noise}` | `void *dims`, `VbmDimRef[dimCount]`, 8 B each | agree |
| `+0x74` | `uint16 lightMask` | `short mungePending` | **same bytes/behaviour; rename to `lightMask`** |
| `+0x78` | `int32 lightStamp` | `void *owner` "compared with `DAT_006bc5d0`" | **same behaviour; retype `int32`/rename `lightStamp`** |

Consequences for the type library (not a conflict with the note — the note is ahead of the header):
- `texture_runtime_t` still carries the stale "+0x68 overload caveat" and the `owner` name; both should be removed.
- `rmiptex_t`'s comment "only `mipOfs[0..2]` are ever read" **contradicts C1b** and must be changed (mip 3 is read on the software path).

---

## 4. Rulings on the requested cross-note corrections (C8)

All three are **correct and should be applied**; none is a bad correction.
1. `formats/tex.md` §1.3/§7.1 — `.TEX` mips are **raw**, not RLE; the codec belongs to `VbmFace.lightmap`. **Accept.**
2. `formats/tex.md` §3 — `+0x3a/+0x3c` are lightmap dims, `+0x54` is `LightmapBlob*`, `:126912` is `InitializePolyobjData`. **Accept.**
3. `formats/sfd.md` §80 — `DAT_006b7e50` is `transtbl.lmp`. **Accept.**
4. (Bonus) `formats/colormap.md` "row 64 dead" — correct for the lightmap law and for the 16,384-B copy; keep the caveat that
   the file's row 0 is a remap, **not** the identity, and rows are never indexed ≥64 by live code.

---

## 5. Name-CSV audit and the `0x43e510` collision (C9)

**14 rows / 3 `V` — confirmed.** Every row's size and caller count matches `functions.csv`. All names are semantically
defensible; the `V` set is justified (two unique-string anchors + one decisive one-instruction body).

### 5.1 Collisions with other CSVs (these are real, not hypothetical)

| addr | textures.csv | other CSV | recommended |
|---|---|---|---|
| `0x484ab0` | `VP_GetFaceMipPixels` | `renderer.csv:53 R_FindSurface` | **keep textures'** — it returns a mip pixel pointer, not a surface |
| `0x484af0` | `VP_SetSourceMipDims` | `renderer.csv:54 R_TouchSurface` | **keep textures'** — "TouchSurface" is false; it sets `DAT_006afc40/0x6b5c60` |
| `0x4a0a20` | `VP_PadStagingBuffer` | `renderer.csv:39 R_BuildScrollAtlas` | **renderer's** is more accurate (builds the expanded atlas); rename to `VP_BuildScrollAtlas` |
| `0x4a0d50` | `VP_RasterizeFaceLights` | `renderer.csv:40 R_RebuildFaceLight` | either; textures' is more precise |
| `0x43e510` | — (dropped) | `scripting.csv:17 Math_FloatToInt` **and** `renderer.csv:66 d2i_x87` | see §5.2 |

Additionally, §9 of the note still proposes names that conflict with applied CSVs even though the CSV omits them:
`0x483c10` `VP_InitColorTables` vs `map.csv` `R_InitMaterials`; `0x470090` `RES_LoadIntoSlot` vs `resource.csv` `RES_FindGame`.
(For `0x470090` the note's name is the better fit — the body finds a resource, bumps its refcount, pins it and writes the
data pointer to the caller's out-param; `RES_FindGame` describes none of that. Recommend retiring `RES_FindGame` in favour
of `RES_LoadIntoSlot`/`RES_LockResource`.)

### 5.2 `0x43e510` — resolution

The function is `0x43e510: fistp qword ptr [0x4f0f4c]; mov eax,[0x4f0f4c]; mov edx,[0x4f0f50]; ret` — 18 B, 399 callers,
returns `edx:eax`. This is the **MSVC 5.0 CRT `__ftol` / `_ftol`** float→long helper, not an engine primitive.

- `d2i_x87` (`renderer.csv`) is **refuted**. Its rationale ("~20× per span in `R_PolysetDrawSpans8`", "FPU control word") is
  unsupported: the default span drawer `0x49d410` does **not** call `0x43e510`, `R_PolysetDrawSpans8` is not an established name,
  and the 399 callers span gameplay (`0x41xxxx`) as much as rendering.
- `Math_FloatToInt` (`scripting.csv`) is accurate but generic.

**Ruling:** name it **`__ftol`** and classify it as CRT/library (drop both CSV rows). If the coordinator insists on an
engine-style name, keep `Math_FloatToInt` and delete `d2i_x87`. Either way, **one** row survives, not two.

Note: **37 addresses now appear in more than one name CSV** (plus 11 duplicate rows inside `scripting.csv`), not the 18
recorded in the tracker; `0x4a05c0`/`0x4405c0` are themselves double-proposed (map vs zone). The serial application pass must
be a merge, not a concatenation.

---

## 6. Regressions of authoritative renderer-audit facts (highest priority)

1. **Scroll offsets are deterministic, not RNG.** `0x4a07e8 fild W; 0x4a07ec fmul [ebp+0x40]; 0x4a07ef fsub [0x4e5560]=−64000.0;
   0x4a07f5 ftol; 0x4a0802 div W` ⇒ `local_24 = ((int)(W·face[0x40])+64000) % W`, and `local_28` the same with `H·face[0x44]`.
   The note's `ftol(qrand()) % W/H` and the CSV row `0x484af0` "random scroll offsets" are **wrong**, and the note's claim
   "the audit's correction on this is upheld" is **false**. This matters for demo determinism.
2. **Padding is +0x20 per axis.** `L131818–131830`: bit 0 → `iVar11 += 0x20` (bytes per staging row) and `local_24 += 0x10`;
   bit 1 → `uVar14 += 0x20` (rows) and `local_28 += 0x10`. The note/CSV "+0x10 per axis (+0x20 total)" is **wrong**.
3. **No dynamic staging allocation.** The buffer is the fixed static `DAT_00699300`; `_DAT_006afc24 = H·W` and
   `DAT_006992e8 = &DAT_00699300 + that`, i.e. it ends at `0x6afc00` (`0x16900` B). The `> 0x16900` branch calls `Sys_Error`;
   there is no "otherwise a larger allocation". The guard length uses **`texH`**, not `lightmapH`.

These three are independent of the headline rulings and should be fixed before the note is used as a port spec.

---

## 7. Other refuted/partial details (lower priority)

- `§6.4` step 2: the plane-distance test divides by the **light radius** (`pfVar3[0x11]`), not `|n|`; the skip rule itself is right.
- `§6.3` pseudocode omits the `* [dimmer+0x28]` factor inside `ftol`; the prose mentions it, the code block does not.
- `§3` "All of these are loaded by `FUN_00483c10`" — `VAMPIRE.PAL` is loaded by `FUN_00481c80`, not `FUN_00483c10`.
- `§1.1` "fatal `Could not find texture %d`" — it is `Sys_Log` `FUN_0047f210` (non-fatal, 133 callers); the function continues with `-1`.
- `§9` function sizes wrong: `0x484ab0` **62** (not 45), `0x484af0` **100** (not 66), `0x4a10f0` **12** (not 10); the CSV has them right.
- `§8.2` "sprites can use rows the lightmap cannot reach" — the sine row is **[16,48]** (constants 16.0/−32.0), a subset of 0–63.
- `§3.2` `DAT_006b61ec` is not "overloaded as a scalar" at `L120426`; it is assigned the tint-table pointer (same semantics).
- Bonus, not claimed: `transtbl.lmp` is **not symmetric** (60,382/65,536 cells differ), so both `tbl[a*256+b]` and `tbl[b*256+a]`
  orderings are meaningful — this answers the note's OQ1.
- Bonus: the generated-texture record `DAT_006b8384` has surfaces at **+0x0c..** and floats at `+0x00/+0x04`, not a surface at `+0x00`
  (`types/texture.md`); the "72 of 80 bytes unaccounted" figure should be re-derived.

---

## 8. Prioritized correction list

**P0 — port-breaking / colour-fidelity**
1. Replace "lightmap = texture/16" with: *surface = `(16>>mip)·samplesU × (16>>mip)·samplesV`; `samplesU/V` is the face's own
   lightmap grid (≈ UV footprint/16), not a function of the texture dimensions.* Size surfaces per face from `face+0x3a/+0x3c`.
2. Fix the deterministic scroll law and delete "random origin"/"re-randomised per munge" (and the same in `textures.csv:3`).
3. `VP_InitSurfaceCache` large-case zone = **0x200000**, not 0x180000 (fix note and `types/texture.md`).
4. Tint index is `actor+0x2d` (actor record at `DAT_006b73b4`), not `rface_t+0x2d`; fix the index→table order
   (`3=char, 4=black1, 8=goldtst, 9=redtint`).
5. Clamp padding = **+0x20 per axis** (bit 0 = bytes/row, bit 1 = rows; scroll +0x10), not "+0x10 per axis".
6. `BRIGHTNESS`/`CONTRAST` defaults = **0.5** (`0x3f000000`), not 1.0.

**P1 — naming / structural**
7. "Three identical colormap sites" → **two**; describe `0x4916c2` as a bounded sine-brightness row [16,48]. Delete
   "row 0 = identity". Delete §8.2's "rows the lightmap cannot reach".
8. `vp_ambientlight` is a console **command**, not a cvar; qualify the uniqueness claim with `flushcache`/`VP_FreeSurfaceCache`.
9. Update `engine-types.h`: `rface_t +0x74 uint16 lightMask`, `+0x78 int32 lightStamp`; drop the `texture_runtime_t` caveat;
   fix the `rmiptex_t` "only mipOfs[0..2]" comment.
10. Resolve the 4 renderer.csv collisions and apply the `0x43e510 → __ftol` ruling; remove §9's conflicting
    `VP_InitColorTables`/`RES_LoadIntoSlot` proposals (or retire `RES_FindGame` in favour of the latter).
11. Correct §9 sizes (`0x484ab0` 62, `0x484af0` 100, `0x4a10f0` 12).

**P2 — wording/evidence**
12. `VAMPIRE.PAL` loader (`FUN_00481c80`); `Could not find texture` is non-fatal `Sys_Log`; no dynamic staging allocation;
    guard uses `texH`; jitter multiply; plane-distance divisor = light radius; `DAT_006b61ec` not a scalar; §3.2 ordering sentence.

---

## 9. Unresolved / insufficient

- `transtbl` symmetry (now answered: asymmetric), `DAT_006b8384` field map, `VP_BuildTextureCache` post-loop zero-store slot,
  mip-selection policy (`DAT_006afc38` distance rule lives in `FUN_0048d890`), `FUN_00478390`, exact gamma formula — all remain
  outside this audit and are unchanged by it.
