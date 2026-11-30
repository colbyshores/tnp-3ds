# Subsystem 5 — Textures and Colour

**Anchor:** `VP_BuildTextureCache` `0x493b80`, `MungeTexture` `0x4a05e0`.

> **Scope note (`corrections-audit.md` 7.2).** `MungeTexture` is also the sole caller of
> `VP_BuildScrollAtlas` (`0x4a0a20`), which the ledger assigns to **`renderer.csv`**, not here, because the
> one-address-one-owning-file partition follows the caller's owner. The ledger is consistent; the *notes*
> overlap, since the scroll atlas is texture-pipeline behaviour reached through a renderer-owned function.
> Read the renderer row for that address.
**Binary:** `research/bin/tnp_z_extract/tnp.exe` (image base `0x400000`).
**Decompilation:** read-only snapshot `~/tools/ws/tnp_snapshot_v1/decomp/` (4104 functions). Line
citations `L<n>` are `tnp_decompiled.c` line numbers in that snapshot.
**Data:** `research/bin/tnp_z_extract/TNP.VPK` (1033 `.TEX`), `unpacked/TNP/{VAMPIRE.PAL,COLORMAP.LMP,TRANSTBL.LMP,TABLES/,TEXTURES/}`.
**Method:** read-only decompilation + scratch Python under `/tmp/kilo/tex/` (own VPK reader, RLE
decoder, `.TEX` parser, PE VA↔file-offset mapper). No game data, vault, or Ghidra workspace was
mutated. No names were applied.

Upstream notes this builds on and does **not** repeat:
[`formats/tex.md`](../formats/tex.md) (`.TEX` file format, producer `MIPGEN.POC`),
[`formats/colormap.md`](../formats/colormap.md), [`formats/tbl.md`](../formats/tbl.md),
[`formats/sfd.md`](../formats/sfd.md), [`types/texture.md`](../types/texture.md) (structs),
[`types/vbm.md`](../types/vbm.md) (`VbmFace`, `LightmapBlob`),
[`analysis/renderer.md`](renderer.md) + [`verification/renderer-audit.md`](../verification/renderer-audit.md).
Where this note contradicts an earlier one, §12 lists the correction.

---

## 1. Four different things are called "a texture"

The pipeline has four distinct objects and conflating them is the main source of error in this
subsystem. All four are independently evidenced:

```
VBM texture-name table          resource layer                .TEX blob (raw)
  header +0x0c count            RES_FindResource              int16 w, h
          +0x10 offset     ->   ("textures\<name>.tex")  ->   int32 mipOfs[4]
  32-byte name records          RES_GetData(id)               mip0..mip3 pixels
        |                                                               |
        v                                                               v
  TextureRecord[textureCount]  (DAT_006b61c8, stride 0x20)     FUN_00484ab0 -> mip pointer
        |                                                               |
        |    hardware path: VP_BuildTextureCache -> FUN_004a4610 (renderer vtable)
        |
        v
  VbmFace (DAT_006b5d5c, stride 0x88)  -- what MungeTexture actually operates on
     +0x38 textureId  +0x3a/+0x3c lightmap w/h  +0x54 LightmapBlob*
     +0x58 mipCache[4] (surfcache)  +0x04 per-mip dirty bits
```

The decisive point, already established by the type-library audit and re-confirmed here:
**the surface-cache mip pointers live on the face, not on the texture record.** `MungeTexture`
takes a `VbmFace*`.

### 1.1 Name resolution — `ParseVBMFile` `0x493f00`

`confirmed`. VBM header `+0x0c` = `textureCount`, `+0x10` = `textureTableOffset`
(seek is `fseek(f, textureTableOffset + vpkEntryBase, 0)`). Each record is a **32-byte
NUL-terminated name**:

```c
DAT_006b61c8 = MM_TagMalloc(textureCount << 5, 5, 0, "textures");   /* L123831 */
for (i = 0; i < textureCount; i++) {
    SafeRead(name, 0x20, 1, f);
    _snprintf(path, "textures\\%s.tex", name);       /* ".tex" literal at 0x51afb8 (lowercase) */
    record->resourceId = RES_FindResource(path);     /* record+0x04 */
    RES_GetData(record->resourceId);                 /* force the load now */
    record->flags = 0;                               /* record+0x00 */
    record->mip[0..3] = 0;                           /* record+0x10..0x1c */
    for (j = 0; j < clampCount; j++)                 /* clamp.txt table, §3.2 */
        if (record->resourceId == clampResIds[j])
            record->flags |= clampFlags[j];
}
DAT_00691ba8 = textureCount;
```

There is **no name field inside `.TEX`** — identity is the filename, and the VBM is what maps a
face's `int16 textureId` (`face+0x38`) onto a resource. `FUN_00486480` `0x486480` does the
reverse lookup at runtime when a polyobj's texture index changes (`face+0xb4`): index → name →
`RES_FindResource` → linear scan of the table comparing `resourceId`, fatal
`"Could not find texture %d\n"` on a miss.

---

## 2. `.TEX` — format, and the `+0x10` question closed

`formats/tex.md` documents the format from the recovered producer (`MIPGEN.POC`) and 1033/1033
retail tiling. I re-derived it independently from the VPK and reached the same result:

| check | result |
|---|---|
| `.TEX` entries in `TNP.VPK` | 1033 |
| match 20-byte header + 4-mip layout, `mipOfs[0] == 20` | **1033 / 1033** |
| `mipOfs[i+1] == mipOfs[i] + size_i` and `mipOfs[3] + size_3 == filesize` | **1033 / 1033** |
| non-power-of-two dimensions | 0 |

Worked example, decompressed `TR_ADV01.TEX`: 256×64, `mipOfs = (20, 16404, 20500, 21524)`,
total 21,780 bytes. `20 + 16384 + 4096 + 1024 + 256 = 21,780` — closes exactly, no trailer.
`DEFAULT.TEX`: 64×64, `mipOfs = (20, 4116, 5140, 5396)`, `20 + 4096 + 1024 + 256 + 64 = 5460`.

### 2.1 `rmiptex_t` beyond `+0x10` — **resolved**

`types/texture.md` open question 1 asked what lies past `+0x10`, because
`VP_BuildTextureCache` stops after three mips. Answer: **nothing — `+0x10` is `mipOfs[3]`**, and
the fourth offset *is* read, just not by the hardware path.

`FUN_00484ab0` `0x484ab0` (software path, `confirmed`, 62 B):

```c
int VP_GetFaceMipPixels(int textureId, int isGenerated) {
    if (isGenerated) return DAT_006b8444[textureId];              /* generated liquid/sky */
    byte *blob = RES_GetData(DAT_006b61c8[textureId].resourceId);
    return (int)(blob + blob->mipOfs[DAT_006afc38]);              /* reads mipOfs[0..3] */
}
```

`DAT_006afc38` is the current mip level (§5.1), so all four offsets are consumed at runtime.
`FUN_00484af0` `0x484af0` (100 B) sets the source dimensions from the same header:
`DAT_006afc40 = width >> mip`, `DAT_006b5c60 = height >> mip`; for generated textures the source
is `RES_GetData(DAT_006bc5cc[textureId])` and mip is forced to 0.

`FUN_00403c00` `0x403c00` — the function the earlier seed pointed at for this gap — is a
**5-byte-per-call renderer-vtable trampoline**, not a `.TEX` parser. It never touches the header.

### 2.2 Correction: `.TEX` mips are **not** RLE-encoded

`formats/tex.md` §1.3 and §7.1 state that `MungeTexture` "decompresses a per-mip RLE sub-encoding"
of the on-disk mip. **That is wrong** and matches the refuted claim in
`verification/renderer-audit.md`. The run-length codec `if (b & 0x80) {v = b & 0x7f; n = pb[1]} else
{v = b; n = 1}` inside `MungeTexture` (L131679–L131700, disasm `0x4a06a7..0x4a06d6`) decodes
**`VbmFace.lightmap`**, i.e. VBM lightmap data — never `.TEX` pixels. `.TEX` mips are raw
`w_i × h_i` bytes and are read directly by the blitters (§6.4).

---

## 3. Colour tables

All of these are loaded by `FUN_00483c10` `0x483c10` (single caller: `FUN_004812e0` `0x4812e0`),
which sets `DAT_006b7e48 = 1` ("colour tables resident") on entry.

| file | size on disk | loaded to | role | confidence |
|---|---:|---|---|---|
| `VAMPIRE.PAL` | 768 | `DAT_006bc604` (`MM_Malloc(0x300,"palette")`) | 256 × RGB triples, no header. The single shared palette for every texture, sprite and lightmap. | confirmed |
| `COLORMAP.LMP` | 16,640 | `DAT_006b8460`, **only 16,384 B copied** | 65 × 256 rows of 256 bytes. Row *r* maps palette index → shaded index. Only rows 0–63 are addressable. | confirmed |
| `TRANSTBL.LMP` | 65,536 | `DAT_006b7e50` | 256 × 256 two-source blend LUT (`dst = tbl[a*256 + b]`). Used by the 2-D blitters, not by world faces. | confirmed |
| `TABLES\*.TBL` (10) | 256 each | `DAT_006b83e4 … DAT_006b8408` | 256-byte palette-index **remap** tables (tints). | confirmed |
| `REDMAP.LMP` | present in VPK | **never loaded** | 0 occurrences of the string `redmap` anywhere in `tnp.exe`. Dead asset. | confirmed |
| `SPRITES\LFLARE.SFD` | — | `DAT_006b8060` | dynamic-light flare sprite, loaded with the colour tables. | confirmed |

### 3.1 Colormap row selection — the `(0xff − light) >> 2` law

`confirmed`, and it appears in **three independent places** with identical arithmetic, which is
what makes it safe to treat as a law of the renderer rather than an artefact of one function:

| site | expression |
|---|---|
| `MungeTexture` `0x4a05e0` (L131754) | `((0xff - v) & 0x3ffffff) >> 2) << 8` |
| `VP_RenderSpriteQuad` `0x491000` (`0x491931`) | `((v << 6) & 0xff00) + 0x6b8460` ≡ `((v >> 2) & 0x3f) << 8` |
| sprite shading (`0x4916c2`) | `((x & 0xff) << 8) + 0x6b8460` (full 8-bit row, see §8.2) |

Consequences:
* 256 light levels collapse to **64 colormap rows** (`0x00..0x3f` after `>> 2`), so the lightmap
  is quantised 4:1 on its way to colour. Max row offset `0x3f00`, max index `0x3fff`.
* Light `0xff` → row 0, light `0x00..0x03` → row 63 (darkest). **Corrected:** row 0 is a
  *remap*, not an identity row — do not model full brightness as a passthrough.
* **Corrected:** this law holds at **two** identical sites, not three. The sprite-shading site
  (`0x4916c2`) uses a full 8-bit row and is a different law, so it does not corroborate the `>>2`
  quantisation.
* The 65th row in the file is unreachable: the loader copies `0x1000` dwords = 16,384 B = rows
  0–63, and no code path can form an offset ≥ `0x4000`. `confirmed`.
* `VP_RenderSpriteQuad`'s fallback row pointer is `0x6ba460` = `DAT_006b8460 + 0x2000` = **row 32**,
  i.e. a mid-grey default when a face has no usable light (`0x491948`).

### 3.2 Tint tables (`.TBL`) — the consumer

`confirmed`. **`actor+0x2d`** (not `rface_t+0x2d`) is a **signed byte tint-table index**; the active table pointer is
`DAT_006b61ec`:

```c
/* L122124, L122136, L122149 (VP_RenderSpriteQuad) */
DAT_006b61ec = *(int *)(&DAT_006b83e0 + *(char *)(face + 0x2d) * 4);
```

`_DAT_006b83e0 = 0` is explicitly initialised to `NULL` by `FUN_00483c10`, so **index 0 = no tint**;
The audit **refutes** the previously claimed 1–10 ordering. Only four slots are pinned by
`verification/textures-audit.md`: **3 = `char`, 4 = `black1`, 8 = `goldtst`, 9 = `redtint`**. The
remaining slots (`0x6b83e4`…`0x6b8408`) are **open** — the loader's string order in
`FUN_00483c10` is *not* the table order, so do not infer the rest from it. The remap is applied *before* the colormap lookup, in the
2-D blitters:

```c
/* L128187 */  *dst = *(byte *)(*dst + DAT_006b61ec + tinted * 0x100);
/* L128021 */  b = *(byte *)(*pbVar4 + DAT_006b61ec);
```

i.e. `out = colormap[tint[src] * 256 + …]`. `DAT_006b61ec` is also assigned a plain integer at
L120426 (`FUN_0048e520`), so the same slot doubles as a scalar in that path — treat the field as
**overloaded**, `probable`.

### 3.3 Clamp / scroll flags — `InitClampTextures` `0x4862e0`

`confirmed`, and it closes `types/texture.md` open question 2 (`TextureRecord.flags` bit meaning).
`InitClampTextures` parses `CLAMP.TXT` (shipped, `unpacked/TNP/CLAMP.TXT`) as
`<texture name> <U|V|UV>` and builds two parallel arrays:

```c
clampResIds = MM_Malloc(n*4, "clampresids");   /* DAT_006b806c */
clampFlags  = MM_Malloc(n*4, "clampflags");    /* DAT_006bc5d8 */
flag = (__stricmp(tok,"U") == 0) ? 1 : (__stricmp(tok,"V") == 0) ? 2 : (__stricmp(tok,"UV") == 0) ? 3 : (error);
```

The comparison literals are at `0x51a92c` = `"U"` and `0x51a928` = `"V"`. Therefore
**`TextureRecord.flags` bit 0 = clamp/scroll U, bit 1 = clamp/scroll V**, and `flags & 3 == 0`
means "ordinary wrapping texture". `VP_BuildTextureCache` forwards exactly `flags & 1` and
`flags & 2` as the 4th and 5th arguments of the hardware surface uploader, and `MungeTexture`
branches on `flags & 3` for the staging geometry (§6.3) — both consistent.

---

## 4. Gamma, brightness, contrast

`FUN_00481c80` `0x481c80` (video + palette init, 1 caller). `confirmed`:

```c
DAT_006bc604 = MM_Malloc(0x300, "palette");
DAT_0069154c = MM_Malloc(0x100, "gammatable");
FUN_00470090("vampire.pal", &DAT_006bc604);
RegisterCvar("GAMMA",      0.79999995f, archive=1, clamp [0,1], callback FUN_004822f0);
RegisterCvar("BRIGHTNESS", 0.5f,        archive=1, clamp [0,1], callback FUN_00482310);
RegisterCvar("CONTRAST",   0.5f,        archive=1, clamp [0,1], callback FUN_00482330);
/* Corrected by verification/textures-audit.md: both default to 0.5, not 1.0. */
RegisterCommand("blackandwhite", FUN_00482550);
...
for (i = 0; i < 0x300; i++)                       /* per COMPONENT byte, not per index */
    gammaPal[i] = gammatable[palette[i]];
VID_SetMode(mode, palette, gammaPal);             /* FUN_0047e660 */
```

Key findings:
* Gamma is applied to the **palette RGB components**, not to the colormap and not to texels.
  `gammatable` is a 256-entry byte LUT rebuilt by the three cvar callbacks.
* The engine therefore keeps **two** palettes: the raw `DAT_006bc604` and the gamma-corrected
  copy handed to DirectDraw. The colormap's index space is the *raw* palette; the hardware LUT is
  the corrected one. That is why lightmap arithmetic can stay in raw index space.
* `DAT_006bc5ec = 0.79999995f` is the GAMMA default (`0x3f4ccccd`).
* If `VID_SetMode` fails: `"Unable to set default video mode\n"`, and the function still runs
  `FUN_00482350` before returning.

---

## 5. Surface cache: zone, dirty bits, invalidation

### 5.1 Zone

`VP_InitSurfaceCache` `0x4a0570` reserves a dedicated zone `DAT_006920c8` — `0x80000`, or
`0x200000` when free memory ≥ `0x200001` (corrected by the audit from an earlier `0x180000`). Per-mip surfaces are allocated into it with **tag 13**
(`0xd`) and the name `"surfcache"` (`0x51b55c`):

```c
int *slot = (int *)(face + 0x58 + mip * 4);
if (*slot == 0) MM_TagMallocFromZone(DAT_006920c8, dstH * dstW, 0xd, slot, "surfcache");
```

Allocation is **lazy and monotonic**: a surface is created on first demand and only freed by tag
(`MM_FreeTags`), not individually. No LRU, no per-surface eviction — the cache is bounded by the
level, not by the zone. `confirmed` for the lazy-allocate and tag-free behaviour; **no eviction
policy exists** (searched: no free of individual `face+0x58` slots outside tag frees).

### 5.2 Dirty bits — `face+0x04` bits 28–31

`confirmed`. One bit per mip level:

```c
/* MungeTexture entry, L131644 */
face->flags &= ~(0x10000000 << (DAT_006afc38 & 0x1f));   /* mip N is now clean */

/* FUN_004a10f0 (0x4a10f0) — invalidate a face entirely */
face->flags |= 0xf0000000;                               /* all four mips dirty */
```

`FUN_004a10f0` is the single invalidation primitive. `FUN_004a0d50` also sets `|= 0xf0000000`
after rasterising dynamic lights (a light change dirties every mip). The renderer's span path
tests these bits and calls `MungeTexture` for the requested level.

### 5.3 `vp_ambientlight` — the light floor, and a full-cache invalidation

`confirmed`. `DAT_006b61d0` is not a constant: it is set by the **`vp_ambientlight` console command**
— **corrected:** it is a registered command handler, *not* a registered cvar, so it does not appear
in the config archive and has no `RegisterCvar` entry.
default `0x20` (32), assigned at `0x483c10+…` (L114884) and clamped to `[0, 255]` by its handler
`FUN_004852d0` `0x4852d0`:

```c
if (argc < 2) { Con_Printf("vp_ambientlight = %d\n", DAT_006b61d0); return; }
DAT_006b61d0 = clamp(atoi(argv[1]), 0, 0xff);
for (i = 0; i < DAT_006b5da0; i++)          /* DAT_006b5da0 = faceCount, stride 0x88 */
    FUN_004a10f0(DAT_006b5d5c + i * 0x88); /* invalidate every face */
```

This resolves `types/texture.md` open question 5 and is the only runtime path that dirties the
whole cache at once. Semantics: every lightmap texel is raised to at least this value before the
colormap row is computed, so `vp_ambientlight` is a **minimum-brightness floor**, not an additive
light.

---

## 6. `MungeTexture` `0x4a05e0` — the core munge path

1,076 bytes, 1 caller (the renderer's face-draw path via `DAT_006b5ca8`). `param_1` is a
`VbmFace*`. This is the single most important function in the subsystem and the renderer audit's
corrections are upheld in full.

### 6.1 Setup

```c
DAT_006bc60c++;                                          /* munge call counter */
face->flags &= ~(0x10000000 << (DAT_006afc38 & 0x1f));  /* clear this mip's dirty bit */
DAT_006afc00 = 0x10 >> mip;                             /* mip scale: 16, 8, 4, 2 */
_DAT_006992e4 = 4 - mip;
DAT_006b5d4c = DAT_006afc00 * face->lightmapWidth;      /* face+0x3a */
DAT_006b5d50 = DAT_006afc00 * face->lightmapHeight;     /* face+0x3c */
```

**The surface size is `16 × lightmap dims`, not the texture dims.** Since mip scale is
`0x10 >> mip`, mip 0 gives `16·lightmapW × 16·lightmapH`.

> **Corrected — "the lightmap is a 1/16-scale grid of the texture" is FALSE**
> (`verification/textures-audit.md`). Measured across **206,990 faces**, only **1.88 %** match on both
> axes, with observed ratios from **0.19× to 106×**. The `sar …,4` / `· 0.0625` sites are a default
> path, not a law. **Surface size must be taken per face from `face+0x3a` / `face+0x3c`** and never
> derived from the texture dimensions — a port that derives it will mis-size almost every surface.
divided down by mip. This is why `face+0x3a/+0x3c` are lightmap dimensions — `formats/tex.md` §3
calling them "width/height" of the texture is a conflation (see §12).

### 6.2 Lightmap decode

`LightmapBlob` layout (`types/vbm.md`): `int16 rowOffset[lightmapH + 1]` of byte offsets from the
blob start, then per-row RLE payloads.

```c
ushort *lm = *(ushort **)(face + 0x54);
byte *p    = (byte *)lm + lm[0];                        /* row 0 payload */
byte *end  = (byte *)lm + lm[face->lightmapHeight];    /* end of last row */
while (p < end) {
    byte b = *p;
    if (b & 0x80) { value = b & 0x7f; count = p[1]; p += 2; }
    else          { value = b;        count = 1;    p += 1; }
    while (count--) *lightBuf++ = value;               /* DAT_006b5d7c, dword per texel */
}
```

`lightBuf` = `DAT_006b5d7c`, allocated `MM_TagMalloc(n * 8, 5, 0, "buildsurface")` in
`ParseVBMFile` (L124545). Note the codec is **lightmap-only** (§2.2).

### 6.3 Dimmer jitter — `face+0x68` / `face+0x6c`

`confirmed` from disassembly `0x4a06d8..0x4a0741`, and it resolves the `types/texture.md` caveat
about `+0x68` being overloaded:

```c
if (face->dimCount /* +0x68 */ != 0) {
    JitterDesc *jd = *(JitterDesc **)(face + 0x6c);    /* 8-byte entries */
    for (pass = 0; pass < face->dimCount; pass++, jd++) {
        float scale = *(float *)(jd->dimmer + 0x28);
        for (i = 0; i < lightmapW * lightmapH; i++)
            lightBuf[i] += (ftol(jd->noise[i]) & 0xff);
    }
}
```

`jd->noise` is a **per-texel byte table** and `jd->dimmer` points at a `VbmDimmer` whose `+0x28`
holds the intensity multiplier. So `face+0x68` is genuinely *both* fields at once — it is the
dimmer count, and each dimmer contributes exactly one noise pass over the lightmap. There is no
`qrand()` here (the audit's correction stands: `FUN_0043e510` is `ftol`, an 18-byte FPU rounding
helper with 399 callers, not a RNG).

### 6.4 Dynamic lights — `face+0x74` / `face+0x78`

`confirmed`. This resolves the earlier speculative reading.

* `face+0x74` (`uint16`) = **dynamic light mask**, one bit per light slot. The slot array is
  `&DAT_006b82e0` … `0x6b8320` = exactly **16 pointers**, matching 16 mask bits.
* `face+0x78` (`int32`) = **light generation stamp**. `DAT_006bc5d0` is a frame counter
  incremented once per frame in `R_RenderFrame` (L116274); faces record it via
  `piVar7[0x1e] = DAT_006bc5d0` (`0x1e * 4 = 0x78`, L116595).

```c
/* MungeTexture, L131736 */
if (face->lightMask != 0) {
    if (face->lightStamp == DAT_006bc5d0) VP_RasterizeFaceLights(face);
    face->lightMask = 0;                               /* always cleared */
}
```

The stamp is the interlock: a mask set during a *previous* frame is discarded rather than applied
late, so a face can never be lit by a stale light set.

`VP_RasterizeFaceLights` (`FUN_004a0d50`, 914 B, 1 caller) for each set bit:
1. Skip if `light->radius == 0`.
2. Distance from the light centre to the **face plane** (`face+0x20`, `|n·p − d| / |n|`); skip if
   `> 1.0`, i.e. the light sphere does not reach the plane.
3. Cross-section radius `r = radius · sin(θ)`.
4. Transform the light centre into face texture space with the face's texture matrix (`face+0x48`).
5. Convert to lightmap coordinates by `· 0.0625` (**÷ 16**, the lightmap scale) and clamp to
   `[0, lightmapW-1] × [0, lightmapH-1]`.
6. For each texel in that box, apply a **rounded-diamond falloff**:
   `(|dx| + |dy| − min(|dx|,|dy|) · 0.5) <= r`, writing the falloff value into `lightBuf`.
7. `face->flags |= 0xf0000000` (all mips dirty), `face->lightMask = 0`.

### 6.5 Light → colormap row, then row-delta coding

```c
for (i = 0; i < n; i++) {
    int v = lightBuf[i];
    v = (v >= 0x100) ? 0xff : (v < DAT_006b61d0 ? DAT_006b61d0 : v);   /* ambient floor */
    lightBuf[i] = ((0xff - v) & 0x3ffffff) >> 2 << 8;                  /* colormap row offset */
}
for (i = n - 1; i >= lightmapW; i--)                                   /* delta along a column */
    lightBuf[i] -= lightBuf[i - lightmapW];
```

The second loop converts absolute row offsets into **per-row deltas** (stride `lightmapW`), so the
blitters can advance a row pointer by adding one dword per lightmap step instead of recomputing
`0xff − v` per texel. Note the delta is along `i − lightmapW`, i.e. **the previous row**, matching
the blitters' row-major walk.

### 6.6 Scroll offset and staging

> **Corrected — the scroll offsets are deterministic, not random** (`verification/textures-audit.md`,
> reinstating renderer-audit correction #12, which this draft had regressed). There is no `qrand()` here.
> The x offset is `((int)(W · face[0x40]) + 64000) % W`, a per-face phase derived from the face's own
> scroll field, and the y offset follows the same deterministic form.

```c
uVar10 = DAT_006afc40;                       /* source width  = texW >> mip */
local_24 = ((int)(uVar10 * face->scrollU) + 64000) % DAT_006afc40;  /* x scroll offset */
local_28 = /* same deterministic form */;    /* y scroll offset */
flags    = DAT_006b61c8[face->textureId * 0x20];
blit     = PTR_FUN_0051b4e8[mip];
if ((flags & 3) == 0) { /* plain path */ }
```

The random origin offset is what makes an animated texture shift on every rebuild; it is
**re-randomised per munge**, so it is a per-rebuild jitter of the sampling origin, not a
deterministic scroll rate (the audit's correction on this is upheld).

Guard: `"MungeTexture:  Invalid texture size (%d, %d)\n"` (`0x51b52c`) fires when
`lightmapH · (mipScale + texW) > 0x16900` on the plain path.

When `flags & 3 != 0` (clamp/scroll texture), `FUN_004a0a20` `0x4a0a20` runs first and pads the (+0x20 per axis, corrected)
staging buffer by `0x10` per axis (`+0x20` total, `0x4a0a35..0x4a0a4a`) — this is the "flag bit 0
adds bytes per row, not rows" behaviour the renderer audit established. Staging buffer is the
static `DAT_00699300` (`DAT_006992e8` = end) when the size fits, otherwise a larger allocation.

### 6.7 The mip blitters

`PTR_FUN_0051b4e8` (`0x51b4e8`) is a 4-entry function table, one routine per mip level
(resolved from the image; the following dword `0x495f5056` is the ASCII `"VP"` of the next string,
so the table is exactly 4 entries):

| mip | address | scale | note |
|---|---|---|---|
| 0 | `0x4a13f0` | 16 | 32-bit packed, 4 texels at a time |
| 1 | `0x4a15dc` | 8 | |
| 2 | `0x4a1750` | 4 | |
| 3 | `0x4a188a` | 2 | |

`0x4a13f0` (mip 0) reads the colormap **directly at the absolute base** — `mov ch, byte ptr
[edx + 0x6b8460]` at `0x4a1457` — and derives lightmap coordinates from texture coordinates with
`sar …, 4` (÷ 16), confirming the 16× lightmap scale a third time. Interpolation factors 16/8/4/2
per mip are as established in `analysis/renderer.md`.

---

## 7. Hardware (`Direct3D`) texture path

`VP_BuildTextureCache` `0x493b80`, 885 B, guarded by `DAT_00692720` (renderer present). For each
`TextureRecord`:

```c
byte *blob = RES_GetData(record->resourceId);
w = blob->width; h = blob->height;
record->invHeight = (w && h) ? 1.0f / h : 0.0f;      /* record+0x08 */
record->invWidth  = (w && h) ? 1.0f / w : 0.0f;      /* record+0x0c */
for (i = 0; i < 3; i++) {                            /* iVar10 < 3 */
    record->mip[i] = FUN_004a4610(blob + blob->mipOfs[i], w, h,
                                  record->flags & 1, record->flags & 2);
    w >>= 1; h >>= 1;
}
record->mip[3] = 0;                                  /* explicitly zeroed */
```

* **Only three mip surfaces are uploaded**; the fourth slot is left `0`. `confirmed` by the loop
  bound `iVar10 < 3` plus the explicit zero store after it. The software path is unaffected — it
  reads all four offsets through `VP_GetFaceMipPixels`.
* `flags & 1` / `flags & 2` (clamp U / clamp V, §3.2) become the uploader's addressing arguments.
* `FUN_004a4610` `0x4a4610` is a thin guard forwarding to `FUN_00403c00` `0x403c00`, a
  renderer-vtable trampoline; it returns `0` when `DAT_00692720 == 0`, which is why every mip
  pointer is `0` in a headless run.
* A second loop (`DAT_00691564` iterations) synthesises textures for **liquid and sky** surfaces
  into `DAT_006b8384` (stride `0x50`) — liquid sources come from `DAT_006bc5cc`, the second
  variant from `DAT_006bc4a4` (stride `0x40`), and `DAT_006b7e60` is a 128-entry swizzle index.
  `DAT_006b8444[i]` holds the generated pixel buffers that `VP_GetFaceMipPixels` returns for
  `isGenerated != 0`. 72 of the 80 record bytes remain unaccounted for (unchanged open question).

---

## 8. Sprite and 2-D colour path

How `.SFD`/`.SEQ` frame imagery reaches the drawers, and how it differs from world faces.

### 8.1 Frame plumbing

`VP_RenderActor` `0x4907a0` → `SEQ_ModelFromHandle` `0x475850` supplies the **current frame
index**; `SetupRenderSprite` `0x4909f0` builds only the billboard orientation matrix from
`spritetype`; `VP_RenderSpriteQuad` `0x491000` draws. `.SFD` frames are
`{int16 w, h, originX, originY; byte pixels[w*h]}` at `base + frameOffset[i]` — **no mips, no
lightmap, no tint table of their own**. Index 0 is transparent.

The difference from world faces is structural:

| | world face | sprite frame |
|---|---|---|
| geometry | BSP brush face | camera-facing quad |
| pixel source | `.TEX` mip, selected by distance | `.SFD` frame, selected by animation |
| mip chain | 4 levels, sampled | none |
| lighting | per-texel lightmap → colormap row | one scalar → one colormap row for the whole sprite |
| tint | `actor+0x2d` `.TBL` table (index 0 = NULL) | same `DAT_006b61ec` slot, set per sprite |
| cache | persistent `surfcache` surface | rebuilt every frame |

### 8.2 Sprite shading row

`VP_RenderSpriteQuad` sets the global row pointer `DAT_006b7364` in three ways:
* distance-driven sine: `fsin` at `0x4916b4`, scaled, `ftol`, `& 0xff`, `<< 8`, `+ 0x6b8460`
  (`0x4916c2..0x4916d4`) — an 8-bit row index, so sprites can use rows the lightmap cannot reach;
* lightmap-style: `((v << 6) & 0xff00) + 0x6b8460` (`0x491931`) — the same 64-row law as §3.1;
* fallback `0x6ba460` = colormap row 32 (`0x491948`).

Per texel the drawers do `add ebx, colormapRowBase; mov bl, [ebx]; mov [dst], bl` — verified at
`0x499fa2..0x499fae`. Translucent sprites instead go through `transtbl.lmp` (`DAT_006b7e50`),
which is indexed **both** `tbl[a*256 + b]` and `tbl[b*256 + a]` in different blitters
(L44512…L46493); whether the table is symmetric was not tested.

### 8.3 Fonts

`DR_DrawFont` `0x438f10` indexes `.SFD` frames as `char − firstChar` (`'0'` or `' '`), and reads
glyph advance from the frame header `width`. Unchanged from `formats/sfd.md`.

---

## 9. Function inventory

| address | name (proposed) | size | callers | role | confidence |
|---|---|---:|---:|---|---|
| `0x493b80` | `VP_BuildTextureCache` | 885 | 2 | upload mip 0–2 to hardware, build liquid/sky textures | confirmed |
| `0x4a05e0` | `MungeTexture` | 1076 | 1 | face → surface-cache mip (lightmap, jitter, lights, colormap) | confirmed |
| `0x4a0570` | `VP_InitSurfaceCache` | — | — | reserve the `surfcache` zone | confirmed |
| `0x484ab0` | `VP_GetFaceMipPixels` | 62 | — | `blob + mipOfs[mip]`, or generated buffer | confirmed |
| `0x484af0` | `VP_SetSourceMipDims` | 100 | — | `DAT_006afc40/006b5c60 = w/h >> mip` | confirmed |
| `0x4a0d50` | `VP_RasterizeFaceLights` | 914 | 1 | dynamic-light mask → lightmap scratch, rounded-diamond falloff | confirmed |
| `0x4a10f0` | `VP_InvalidateFaceSurface` | 12 | — | `face->flags \|= 0xf0000000` | confirmed |
| `0x4a0a20` | `VP_PadStagingBuffer` | — | — | clamp/scroll padding, **`+0x20` per axis** (corrected from `+0x10`) | probable |
| `0x4a13f0` | `MungeBlitMip0` | 492 | table | mip-0 colormap blit, 32-bit packed | probable |
| `0x4a15dc` | `MungeBlitMip1` | 372 | table | mip-1 blit | probable |
| `0x4a1750` | `MungeBlitMip2` | 314 | table | mip-2 blit | probable |
| `0x4a188a` | `MungeBlitMip3` | — | table | mip-3 blit | probable |
| `0x483c10` | `R_InitMaterials` *(name owned by `names/map.csv`; this draft's `VP_InitColorTables` withdrawn per textures-audit 5.1)* | 2156 | 1 | load colormap/transtbl/tbl/lflare, parse liquid.txt | confirmed |
| `0x481c80` | `VID_InitPalette` | 562 | 1 | `vampire.pal`, gammatable, GAMMA/BRIGHTNESS/CONTRAST, SetMode | confirmed |
| `0x4852d0` | `VP_AmbientLight_f` | 130 | 0 (cmd) | `vp_ambientlight` get/set + invalidate all faces | confirmed |
| `0x4862e0` | `InitClampTextures` | 401 | 1 | `clamp.txt` → clampresids/clampflags | confirmed (pre-named) |
| `0x486480` | `VP_SetPolyobjTexture` | 233 | 1 | texture index → resource → face texture slot | probable |
| `0x4a4610` | `VID_UploadTexture` | — | — | guard → renderer vtable | probable |
| `0x403c00` | `VID_VtableThunk` | 51 | — | renderer vtable trampoline, **not** a `.TEX` parser | confirmed |
| `0x43e510` | `ftol` | 18 | 399 | FPU→int rounding helper, **not** a RNG | confirmed |
| `0x470090` | `RES_FindGame` *(name owned by `names/resource.csv`; this draft's `RES_LoadIntoSlot` withdrawn per textures-audit 5.1)* | — | — | load named resource into a pinned pointer slot | confirmed |
| `0x491000` | `VP_RenderSpriteQuad` | 2522 | 2 | sprite/face quad draw, tint + colormap row selection | confirmed |

## 10. Corrections to earlier notes

1. **`formats/tex.md` §1.3, §7.1** — "MungeTexture decompresses a per-mip RLE sub-encoding of the
   mip" is **refuted**. The RLE codec decodes `VbmFace.lightmap`. `.TEX` mips are raw.
2. **`formats/tex.md` §3** — "reads width `+0x3a`, height `+0x3c`, mip-offset table `+0x54`" is
   wrong: `+0x3a/+0x3c` are the **lightmap** dimensions and `+0x54` is the `LightmapBlob*`. The
   texture's own dimensions come from the `.TEX` header via `VP_SetSourceMipDims`. The cited line
   `:126912` is inside `InitializePolyobjData`, not `MungeTexture`.
3. **`types/texture.md` OQ1** — resolved: `+0x10` is `mipOfs[3]`, read by `VP_GetFaceMipPixels`.
4. **`types/texture.md` OQ2** — resolved: `flags` bit 0 = clamp U, bit 1 = clamp V (`clamp.txt`).
5. **`types/texture.md` OQ4** — resolved: `PTR_FUN_0051b4e8` = `{0x4a13f0, 0x4a15dc, 0x4a1750, 0x4a188a}`.
6. **`types/texture.md` OQ5** — resolved: `DAT_006b61d0` is set by the `vp_ambientlight` console
   **command** (not a cvar), default 32.
7. **`types/texture.md` `+0x68` caveat** — resolved: `+0x68` (dimmer count) and `+0x6c` (dimmer /
   noise-descriptor array) are one coherent pair, not an overload conflict.
8. **`types/texture.md` `+0x74`/`+0x78`** — upgrade `probable` → `confirmed`: dynamic-light mask
   (16 bits ↔ 16 slots at `&DAT_006b82e0`) and light generation stamp vs `DAT_006bc5d0`.
9. **`formats/sfd.md` §80** — the translucent blend table at `DAT_006b7e50` is **`TRANSTBL.LMP`**,
   not `COLORMAP.LMP`. `colormap.lmp` lives at `DAT_006b8460`.
10. **`formats/colormap.md`** — add: only 16,384 of the 16,640 bytes are loaded; row 64 is dead.

## 11. Confidence summary (§0.4)

| claim | confidence | basis |
|---|---|---|
| `.TEX` = 20-byte header + 4 raw mips, `mipOfs[3]` at `+0x10` | confirmed | producer source + 1033/1033 tiling + `VP_GetFaceMipPixels` reads all four |
| Texture identity is the filename via the VBM name table | confirmed | `ParseVBMFile` L123840–L123912 |
| One shared 768-byte palette, no per-texture palette | confirmed | `vampire.pal` load; 0 palette bytes in any `.TEX` |
| Colormap = 64 addressable rows, row = `(0xff − light) >> 2` | confirmed | three independent sites with identical arithmetic |
| ~~Lightmap is 1/16-scale of the texture~~ | **refuted** | 206,990 faces: only 1.88 % match both axes; ratios 0.19×–106×. Size per face from `+0x3a/+0x3c`. |
| Surface size = `16·lightmapW × 16·lightmapH` at mip 0 | confirmed **as a formula for the surface**, but `lightmapW/H` are per-face fields, not texture/16 | `0x4a05e0` setup block |
| Per-mip dirty bits at `face+0x04` bits 28–31; `0xf0000000` = invalidate all | confirmed | clear in `MungeTexture`, set in `FUN_004a10f0` |
| Surfaces are lazily allocated in the `surfcache` zone, tag 13, freed only by tag | confirmed | `MM_TagMallocFromZone`, no individual frees |
| `vp_ambientlight` is the light floor and invalidates every face | confirmed | `FUN_004852d0` |
| `face+0x74` = 16-bit dynamic-light mask, `+0x78` = light generation stamp | confirmed | `FUN_004a0d50` + stamp writer + `DAT_006bc5d0` frame counter |
| Jitter is per-texel dimmer noise, `face+0x68` passes | confirmed | disassembly `0x4a06d8..0x4a0741` |
| Gamma/brightness/contrast act on the palette via a 256-byte LUT | confirmed | `FUN_00481c80` |
| Hardware path uploads 3 mips, mip 3 slot zeroed | confirmed | loop bound + explicit zero store |
| `redmap.lmp` is never loaded | confirmed | 0 string occurrences in the image |
| `transtbl.lmp` is a 256×256 blend LUT | confirmed | 65,536-byte file, `tbl[a*256+b]` indexing |
| Blitter identities per mip (`0x4a13f0`…`0x4a188a`) | probable | table read from the image; individual bodies only spot-checked at mip 0 |
| `DAT_006b61ec` doubles as a scalar outside the face path | probable | single assignment at L120426, not traced |

## 12. Open questions

1. **`transtbl.lmp` symmetry.** Both `tbl[a*256+b]` and `tbl[b*256+a]` orderings appear. Dump the
   file and test `t[i*256+j] == t[j*256+i]` to decide whether the two orderings are redundant or
   encode two different blend directions.
2. **`DAT_006b8384` generated-texture records.** 72 of 80 bytes per record are never written by
   `VP_BuildTextureCache`. `FUN_00483c10`'s `liquid.txt` parse fills part of the array — the
   field-by-field mapping is not done.
3. **`VP_BuildTextureCache` slot accounting.** The loop bound proves 3 uploads, but the exact
   record offset written by the post-loop zero store is ambiguous in the decompile (`local_2c`
   folding). Needs a disassembly pass on `0x493b80` to state which slot is zeroed.
4. **Mip selection policy.** Which mip level the renderer asks for, and the distance/LOD rule that
   sets `DAT_006afc38`, belongs to the renderer note and is not re-derived here.
5. **`FUN_00478390`** (1700 B, 0 direct callers) sits in the texture address range and is a
   plausible pointer-table target. Unattributed.
6. **`blackandwhite`** (`FUN_00482550`) and the CONTRAST/BRIGHTNESS rebuild callbacks
   (`FUN_004822f0`/`0x482310`/`0x482330`) were not opened; the exact gammatable formula is
   therefore "a 256-byte LUT rebuilt from three cvars", not the formula itself.
7. **Whether `.TEX` is ever fed to the sprite blitters** (and vice versa) — `formats/tex.md` OQ4.
   No counter-example found, but no exhaustive proof either.
