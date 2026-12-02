# `src/engine/tex` — the engine TEX subsystem

Loads a `.TEX` mip texture and the three shared colour tables. It is the
reimplementation of the texture/colour layer documented in
[`research/notes/analysis/textures.md`](../../../research/notes/analysis/textures.md)
with the on-disk format confirmed in
[`research/notes/formats/tex.md`](../../../research/notes/formats/tex.md).

It does not render, does not munge, and does not build the surface cache. The
surface-cache mips, the per-face dirty bits, `MungeTexture`'s lightmap decode /
dimmer jitter / dynamic lights, the hardware upload path, mip/LOD selection, the
tint `.TBL` tables and gamma are all renderer-lane behaviour that this lane must
not invent; they are listed under **Gaps** below.

I/O goes through `Resource_LoadFile`, memory through `Zone_Alloc` /
`Zone_TagAlloc` / `Zone_Free`, diagnostics through `PAL_Log`. No stdio, no
`malloc`, no libc calls — `make -C src/engine boundary` proves it on the linked
object.

## API (`tex.h`)

```c
/* colour tables (global, loaded once) */
tex_result Tex_Init(void);                 /* load PAL + COLORMAP + TRANSTBL   */
void       Tex_Shutdown(void);
int        Tex_ColorTablesLoaded(void);
const uint8_t *Tex_Palette(void);          /* 768 B  (256 RGB triples)         */
const uint8_t *Tex_Colormap(void);         /* 16384 B (64 rows x 256)          */
const uint8_t *Tex_ColormapRow(int row);   /* row in [0,63]                    */
const uint8_t *Tex_ColormapRowForLight(int light); /* (0xff-light)>>2 law      */
const uint8_t *Tex_TransTBL(void);         /* 65536 B (256x256 blend LUT)      */
size_t     Tex_PaletteSize(void);
size_t     Tex_ColormapSize(void);
size_t     Tex_TransTBLSize(void);

/* per-texture */
Tex  *Tex_Load(const char *name);          /* resolve, validate, store 4 mips  */
void  Tex_Free(Tex *tex);
tex_result Tex_GetMips(const Tex *tex, TexMip out[4]); /* pointers + sizes     */
int   Tex_Width(const Tex *);
int   Tex_Height(const Tex *);
size_t Tex_MipSize(const Tex *, int level);
const TexHeader *Tex_Header(const Tex *);
const char *Tex_Name(const Tex *);
size_t Tex_BytesAllocated(const Tex *);
const char *Tex_StatusText(tex_result);
const char *Tex_LastError(void);
```

`Tex_Load` and `Tex_Init` need a current zone (`Zone_Create` + `Zone_SetCurrent`)
and a mounted pack (`Resource_Init`). `Tex_Load` takes a name, not a path, and
the resource layer normalises it, so `textures/acid01.tex` and
`TEXTURES\\ACID01.TEX` are the same texture.

## What the format actually is

`.TEX` is exactly one 8-bit indexed texture with a 4-level mip chain and a
20-byte header `rmiptex_t { int16 width; int16 height; int32 mipOfs[4]; }`
(formats/tex.md §1.1, producer `MIPGEN.POC:32-37`). No magic, no version, no
name, no flags, no palette, no trailer. The texture's identity is its **filename**
(the VPK index name), not anything stored in the file.

The four mips are raw `w_i × h_i` bytes at `blob + mipOfs[i]`, with
`w_i = w >> i`, `h_i = h >> i`. The tiling law that holds for all 1033 shipped
retail `.TEX` (formats/tex.md §5) is what `Tex_Load` validates:

- `mipOfs[0] == 20`
- `mipOfs[i+1] == mipOfs[i] + size_i`
- `mipOfs[3] + size_3 == filesize` (no trailer)

**The mips are raw once the VPK layer is decoded.** An earlier draft of
`formats/tex.md` claimed `MungeTexture` decodes a per-mip RLE sub-encoding; that
was refuted (`verification/textures-audit.md`, textures.md §2.2 / §10 item 1) —
the byte-run codec decodes VBM *lightmaps* at `face+0x54`, never `.TEX` pixels.
`Tex_Load` therefore copies the decoded blob verbatim and points the mips into
it; there is no second decode.

The `+0x10` open question in `types/texture.md` is closed: `+0x10` is
`mipOfs[3]`, and all four offsets are read at runtime by `VP_GetFaceMipPixels`
0x484ab0 (textures.md §2.1). The 64×64 `DEFAULT.TEX` is the engine's fallback
texture; it is not a special parse path and flows through `Tex_Load` like any
other `.TEX`.

## Colour tables

There is no embedded palette in any `.TEX`; every texture, sprite and lightmap
resolves through one shared `VAMPIRE.PAL` (768 B, 256 RGB triples, no header).
`Tex_Init` loads the three tables the engine loads at video init (textures.md §3):

| table | on disk | kept | role |
|---|---:|---:|---|
| `VAMPIRE.PAL` | 768 | 768 | the single shared palette |
| `COLORMAP.LMP` | 16,640 | **16,384** | 65×256 rows; only rows 0–63 are addressable, row 64 is dead |
| `TRANSTBL.LMP` | 65,536 | 65,536 | 256×256 two-source blend LUT (`DAT_006b7e50`) |

The colormap row law (textures.md §3.1, confirmed at two identical sites) is
`row = (0xff − light) >> 2`: 256 light levels collapse to 64 rows, light `0xff`
→ row 0, light `0x00..0x03` → row 63. `Tex_ColormapRowForLight` applies it. Row 0
is a remap, not an identity row. The renderer's "colormap row per object" is
`Tex_ColormapRow` / `Tex_ColormapRowForLight`.

## Ownership and lifetime

- **Colour tables** are permanent zone blocks (`Zone_Alloc`, tags `"palette"`,
  `"colormap"`, `"transtbl"`). They stay live for the session (PHASE2-FINDINGS §4
  "Baked lighting": the 64×256 colormap stays live for sprites) and are released
  by `Tex_Shutdown`.
- **Per-texture pixels** are one purgable zone block (`Zone_TagAlloc` with
  `ZONE_TAG_PURGABLE` and `&tex->pixels` as the owner slot, per `zone.h`). The
  whole decoded blob lives in that block and the four mips are sub-ranges of it.
  The handle itself is a permanent block, so it outlives the purgable pixels and
  the owner slot is never dangling: if the zone purges the pixels the slot is
  nulled, `Tex_GetMips` returns `TEX_ERR_MEMORY`, and `Tex_Free` frees only the
  handle.

## Port decisions

| PD | Decision |
|---|---|
| 1 | The whole blob is copied into one purgable block and the mips point into it, rather than four per-mip blocks. This keeps the raw bytes exactly as on disk (`blob + mipOfs[i]`) and makes `Tex_Free` a single free. The retail raw-blob path is tag 12 (`ZONE_TAG_RESOURCE`) and the surface path tag 13 (`ZONE_TAG_SURFACE`); the task specified "tag it PURGABLE", so the block uses `ZONE_TAG_PURGABLE` (10) — the generic purgable tag, which is what the zone's purge/owner-slot rules key on. The coordinator can retag to 12/13 when wiring the resource/surface caches. |
| 2 | The port validates every dimension, offset and the full tiling chain against the blob length before allocating, because a negative `int32` mip offset becomes a huge `size_t` the moment it is cast. This is hardening, not fidelity — the original trusted the producer — and it is what makes a corrupt `.TEX` a load error instead of a crash. |
| 3 | A mip whose halved dimension reaches 0 is rejected, not clamped. The smallest shipped texture is 8×8 (`RED.TEX` → mip3 1×1), so the shift chain never reaches 0 on retail data (formats/tex.md §7 OQ3); a header that would produce a 0-sized mip is malformed. |
| 4 | `COLORMAP.LMP` is 16,640 B on disk but only 16,384 B (rows 0–63) are kept, matching the engine (textures.md §3.1, §10 item 10). `Tex_Init` logs a one-line note when bytes are dropped. |
| 5 | The colour tables are loaded as global singletons, not per-texture, because the format has no per-texture palette (formats/tex.md §0). `Tex_Init` is idempotent. |
| 6 | `Tex_GetMips` is pure: it returns the stored pointers and sizes and touches no renderer state. A purged texture reports `TEX_ERR_MEMORY` so the caller reloads; the port does not silently re-load inside an accessor. |

## Gaps — what the notes leave unpinned (deliberately not invented)

- **Cache eviction policy.** textures.md §5.1 is explicit: surfaces are lazily
  allocated and freed only by tag, with **no LRU and no per-surface eviction**.
  There is no pinned eviction rule for the raw `.TEX` blob either, so this lane
  keeps the minimal surface: a purgable block the zone may reclaim under pressure,
  with no policy of its own. The coordinator owns when blobs are dropped.
- **Surface cache / `MungeTexture`.** The per-face surface-cache mips
  (`face+0x58`), the dirty bits (`face+0x04` bits 28–31), the lightmap decode,
  dimmer jitter, dynamic-light raster, and the row-delta coding are renderer-lane
  behaviour reached through `MungeTexture` 0x4a05e0 (owned by `renderer.csv`).
  Not here.
- **Hardware upload.** `VP_BuildTextureCache` 0x493b80 uploads only 3 mips and
  zeroes the 4th slot (textures.md §7); the software path reads all 4. This lane
  stores all 4 raw mips and leaves the upload decision to the renderer.
- **Tint `.TBL` tables.** Only slots 3/4/8/9 are pinned (textures.md §3.2); the
  rest of the table order is open, so no tint API is exposed.
- **Gamma / brightness / contrast.** The gammatable formula is "a 256-byte LUT
  rebuilt from three cvars", not the formula (textures.md §12 OQ6). Not modelled.
- **`transtbl.lmp` symmetry** (textures.md §12 OQ1) is untested; this lane exposes
  the raw table and does not assume it is symmetric.

## Building and testing

```
make -C src/engine                 # tex.c is part of tnp_engine; `make boundary` checks the PAL seam
make -C src/engine/tex/tests       # standalone build of the validation harness
make -C src/engine/tex/tests check VPK=/path/to/TC/TNP.VPK
```

`tex_selftest` takes the pack as an argument — nothing is bundled
(`PROJECT-SPEC.md` §0.3). It enumerates the pack's own index through the shared
slice-1 codec, loads every `.TEX` through `Tex_Load`, loads the colour tables
through `Tex_Init`, and checks per texture:

- 4 mip levels present, each with a non-NULL pointer
- each mip's byte count equals `(w>>i)*(h>>i)` at its level
- `mipOfs[0] == 20` and `Tex_BytesAllocated == 20 + Σ mip sizes` (no trailer)
- every texel is a valid palette index (0..255), with the palette resident
- `Zone_CheckHeap` is clean after load and after `Tex_Free`, and the zone's free
  bytes return exactly to their pre-load value — which catches a leaked or
  double-freed block

and once for the colour tables:

- palette 768 B, colormap 64×256 == 16384 B, transtbl 65536 B
- the colormap row law (light `0xff` → row 0, light `0x00` → row 63) and that
  rows outside `[0,63]` are rejected

Against `TC/TNP.VPK` (2169 entries, 1033 of them `.TEX`) the result is
**1033/1033 loaded and validated, ALL OK**, with the colormap reported at
**16384 bytes (64×256)**. That is complete coverage of the shipped textures.
