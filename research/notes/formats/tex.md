# TEX — Vampire MIP Texture

**Status:** `confirmed` — format validated three independent ways: (1) recovered **producer** source `mtools/MIPGEN.POC` (the tool that writes `.tex`), (2) **byte-exact tiling of all 1033 shipped retail `.tex`** (0 failures) plus all 247 demo `.tex`, and (3) a **cross-build byte-identity** check (demo `default.tex` == RLE-decompressed retail `DEFAULT.TEX`).
**Producer source:** `research/sources/mtools/MIPGEN.POC` — *MipGen* v1.5, an Autodesk Animator (".ani pro") plugin that "Clips graphics to a Texture file" (`research/sources/mtools/TOOLS.DOC`, Vampire Tools table). Its save dialog string is *"Create VAMPIRE Textures (MIPGEN v1.5)"* (`MIPGEN.POC:210`).
**Consumer evidence:** `research/bin/tnp_z_extract/tnp.exe` (image base `0x400000`), decompiled at `~/tools/ws/tnp_analysis/decomp/`. Texture name template `"textures\%s.tex"` at VA `0x00515f40`; runtime texture record consumed by `MungeTexture` (`0x004a05e0`).
**Provenance:** `mtools` (see `research/notes/sources.md`); `validation.md` §5.1 first identified the `rmiptex_t` shape.
**Method:** throwaway Python under `/tmp/kilo/` (VPK reader + RLE decoder from `formats/vpk.md` §1.4 + TEX parser). All game data read-only.

---

## 0. What `.tex` is (content class — evidence, not guesswork)

A `.tex` file is **exactly one** 8-bit indexed world/sprite texture with a 4-level mip chain. It is **not** an archive of many textures: MIPGEN writes one `.tex` per animation frame (`MIPGEN.POC:225-245`, one `fwrite(miptex_t)+fwrite(mipdata)` per frame), and the retail census is 1033 files each holding a single `miptex_t` header + 4 mips that tile to EOF.

**There is no name field and no flags field in the file.** The texture's identity is its **filename** (the VPK index name / `textures\<name>.tex`), which MIPGEN derives from text drawn inside the source flic frame (`GetFilenameFromFlic`, `MIPGEN.POC:434-471`; max 8 chars, spaces→underscores). This matches `VPK2WAD.TXT` ("MIP textures have no embedded name") and the consumer, which builds the path from a name string (`"textures\%s.tex"`, `tnp.exe` `0x00453dc0`/`0x004a05e0` callers).

**There is no embedded palette.** MIPGEN reads the palette from the source flic (`GetScreenColorMap`, `MIPGEN.POC:562`) and writes it only into the optional `.pcx` sidecar (`WritePCXfile`, `:165-172`), never into the `.tex`. Texture pixels are 8-bit indices resolved through the single shared `VAMPIRE.PAL` (768 B, `validation.md` §5.6), same as `.SFD`.

---

## 1. File layout

```
[ miptex_t header (20 B) ][ mip0 (w·h) ][ mip1 (w/2·h/2) ][ mip2 (w/4·h/4) ][ mip3 (w/8·h/8) ]
```

No magic, no version, no trailer, no name, no flags. All integers little-endian (x86 host). The whole file is described by the 20-byte header; mip 3's last byte is the last byte of the file (verified 1033/1033 retail, 247/247 demo).

Written by `MIPGEN.POC`: `fwrite(&MIPTexture, sizeof(miptex_t), 1, fp)` then `fwrite(MIPBuffer, 1, size, fp)` (`:238-239`), where `size = (normalSize*85)>>6` (`:342`) = `w·h·(1 + 1/4 + 1/16 + 1/64)`.

### 1.1 Header — `miptex_t` (20 bytes)

`MIPGEN.POC:32-37` defines `miptex_t { short width; short height; int textureOffsets[4]; }`. (`validation.md` §5.1 calls the same shape `rmiptex_t` from `vr_defs.h:104-109`.)

| Off | Size | Type | Field | Evidence |
|----:|-----:|------|-------|----------|
| 0 | 2 | `int16` | `width` — mip 0 width in pixels (power of two) | `MIPGEN.POC:317` `MIPTexture.width = width`; power-of-2 enforced `:290-301`. **Corrected:** the runtime record's `+0x3a` is *not* this field — runtime `+0x3a/+0x3c` are the per-face **lightmap** dimensions (see `analysis/textures.md`), and `tnp_decompiled.c:126912` is `InitializePolyobjData`, not `MungeTexture`. |
| 2 | 2 | `int16` | `height` — mip 0 height in pixels (power of two) | `MIPGEN.POC:318`; power-of-2 enforced `:303-314`. Same correction as above: runtime `+0x3c` is the lightmap height, not this field. |
| 4 | 4 | `int32` | `texOfs[0]` — byte offset to mip 0 (always `20`) | `MIPGEN.POC:319` `textureOffsets[0] = sizeof(miptex_t)`; observed `20` in 1033/1033 |
| 8 | 4 | `int32` | `texOfs[1]` — offset to mip 1 = `texOfs[0] + w·h` | `MIPGEN.POC:320-321` `+normalSize` |
| 12 | 4 | `int32` | `texOfs[2]` — offset to mip 2 = `texOfs[1] + (w·h)/4` | `MIPGEN.POC:322-323` `+(normalSize>>2)` |
| 16 | 4 | `int32` | `texOfs[3]` — offset to mip 3 = `texOfs[2] + (w·h)/16` | `MIPGEN.POC:324-325` `+(normalSize>>4)` |

`DEFAULT.TEX` first 20 bytes: `40 00 40 00 14 00 00 00 14 10 00 00 14 14 00 00 14 15 00 00` = `w=0x40=64, h=64, texOfs=(0x14=20, 0x1014=4116, 0x1414=5140, 0x1514=5396)`.

### 1.2 Mip chain

Four mips, mip 0 is **full size**; each subsequent mip halves both dimensions (quarter the bytes). Mip *i* is `w_i × h_i` bytes of row-major 8-bit indices at `texOfs[i]`:

| mip | width | height | bytes | offset |
|----:|------:|-------:|------:|--------|
| 0 | `w` | `h` | `w·h` | `texOfs[0]` = 20 |
| 1 | `w/2` | `h/2` | `w·h/4` | `texOfs[1]` |
| 2 | `w/4` | `h/4` | `w·h/16` | `texOfs[2]` |
| 3 | `w/8` | `h/8` | `w·h/64` | `texOfs[3]` |

Verified in **1033/1033** retail and **247/247** demo files: `texOfs[0]==20`, `texOfs[i+1]==texOfs[i]+size_i`, and `texOfs[3]+size_3 == filesize`. Mip 1..3 are produced by 2×2 box-average downsample that skips transparent index 0 and never emits index 0 for a non-empty block (`Scale`, `MIPGEN.POC:351-426`).

### 1.3 Pixel semantics

- 8-bit palette index per pixel; index **0 = transparent** (`TRANSPARENT_COLOR 0`, `MIPGEN.POC:17`; `Scale` avoids producing 0 for non-empty blocks, `:411-414`).
- Colors resolve through the shared `VAMPIRE.PAL`; no per-texture palette.
- The runtime `MungeTexture` (`0x004a05e0`) converts the raw mip into a render-format surface and applies the active tint/colormap. **Corrected by `verification/textures-audit.md`: there is no per-mip RLE sub-encoding** — `.TEX` mips are raw once the VPK layer is decoded, and the byte-run codec decodes **VBM lightmaps at `face+0x54`**, not texture mips. The on-disk mip bytes are the source form and are read directly.

---

## 2. Interpretation rule (how a consumer walks the file)

1. Read `int16 width`, `int16 height` at offset 0.
2. Read `int32 texOfs[4]` at offset 4.
3. For mip *i* (0..3): seek `texOfs[i]`, read `(w>>i)·(h>>i)` bytes of indexed pixels, row-major, stride = `w>>i`.
4. Resolve each byte through `VAMPIRE.PAL`; treat 0 as transparent.
5. The texture's **name is the filename**, not stored in the file.

---

## 3. Consumer-side binary notes (`tnp.exe`, image base `0x400000`)

| Address (VA) | Role | Note |
|---|---|---|
| `0x00515f40` | `"textures\%s.tex"` name template | built by the texture precache/loaders (`0x00453dc0`, `0x004a05e0` callers) |
| `0x0046f6f0` | resource lookup by name | returns resource id for the `.tex` blob |
| `0x004a05e0` `MungeTexture` | runtime texture → render surface | reads the mip-offset table at `+0x54` and the mip cache at `+0x58`; applies tint (`DAT_006b61ec`) and colormap. **Corrected:** `+0x3a/+0x3c` are per-face lightmap dims, not texture width/height, and there is no per-mip RLE pass here |
| `0x004862e0` `InitClampTextures` | reads `CLAMP.TXT` | marks textures U/V-clamped (see `minor-formats.md`) |

The raw `miptex_t` → runtime-struct parse happens in the resource→surfcache path upstream of `MungeTexture`; the producer source + 1033/1033 tiling + demo/retail byte-identity are the decisive confirmations.

---

## 4. Sample table (real shipped retail files, parsed)

`c` = VPK `compresstype` (1=RLE, 0=stored); `ulen` = decompressed bytes; `mipsizes` = `[m0,m1,m2,m3]`; `ok` = full tiling check (`texOfs[0]==20` ∧ chain ∧ `texOfs[3]+m3==ulen`).

| file | c | ulen | w×h | texOfs | mipsizes | ok |
|---|--:|--:|---|---|---|:--:|
| `DEFAULT.TEX` | 1 | 5,460 | 64×64 | (20, 4116, 5140, 5396) | [4096,1024,256,64] | ✓ |
| `TEXTURES\A.TEX` | 1 | 1,380 | 32×32 | (20, 1044, 1300, 1364) | [1024,256,64,16] | ✓ |
| `TEXTURES\ACID01.TEX` | 1 | 21,780 | 128×128 | (20, 16404, 20500, 21524) | [16384,4096,1024,256] | ✓ |
| `TEXTURES\AG02.TEX` | 0 | 5,460 | 64×64 | (20, 4116, 5140, 5396) | [4096,1024,256,64] | ✓ |
| `TEXTURES\ALAMO01.TEX` | 0 | 87,060 | 256×256 | (20, 65556, 81940, 86036) | [65536,16384,4096,1024] | ✓ |
| `TEXTURES\AG01.TEX` | 1 | 5,460 | 64×64 | (20, 4116, 5140, 5396) | [4096,1024,256,64] | ✓ |
| `TEXTURES\ACID02.TEX` | 1 | 21,780 | 128×128 | (20, 16404, 20500, 21524) | [16384,4096,1024,256] | ✓ |
| `TEXTURES\ACID03.TEX` | 1 | 21,780 | 128×128 | (20, 16404, 20500, 21524) | [16384,4096,1024,256] | ✓ |
| `TEXTURES\ACID04.TEX` | 1 | 21,780 | 128×128 | (20, 16404, 20500, 21524) | [16384,4096,1024,256] | ✓ |
| `TEXTURES\AG03.TEX` | 1 | 5,460 | 64×64 | (20, 4116, 5140, 5396) | [4096,1024,256,64] | ✓ |

Cross-build identity: demo `default.tex` (5,460 B, uncompressed) sha256 `ef3c87b3…` == RLE-decompressed retail `DEFAULT.TEX` — byte-identical.

---

## 5. Census (all 1033 retail `.tex`, decompressed)

| Metric | Value |
|---|---|
| Files | 1033 (590 RLE-compressed, 443 stored) — matches `validation.md` §0 |
| Full tiling (`texOfs[0]==20` ∧ chain ∧ last+size==EOF) | **1033/1033** |
| Non-power-of-two dimensions | 0 |
| `(w,h)` histogram (top) | 64×64 ×341, 128×128 ×323, 256×128 ×82, 32×32 ×74, 128×64 ×66, 256×64 ×46, 64×128 ×21, 64×32 ×19, 256×256 ×17, 16×16 ×10 |
| Header size | 20 B (no name/flags/palette) |
| Mip levels | 4 (mip 0 full size) |
| Demo corroboration | 247/247 demo `.tex` conform; `default.tex` byte-identical to retail |

---

## 6. Confidence per claim (§0.4)

| Claim | Confidence | Basis |
|---|---|---|
| `.tex` = one 8-bit indexed texture + 4-level mip chain | **confirmed** | producer source + 1033/1033 tiling + demo identity |
| Header `miptex_t {int16 w,h; int32 texOfs[4]}` = 20 B | **confirmed** | `MIPGEN.POC:32-37` + observed 1033/1033 |
| `texOfs[0]==20`, chain `texOfs[i+1]=texOfs[i]+size_i` | **confirmed** | `MIPGEN.POC:319-325` + 1033/1033 |
| mip 0 full size, mip i = `w/2^i × h/2^i` | **confirmed** | `MIPGEN.POC:316-325,336-339` + tiling |
| No name field (name = filename) | **confirmed** | struct has no name; `VPK2WAD.TXT`; consumer builds `textures\%s.tex` |
| No flags field | **confirmed** | struct is exactly 20 B; observed header is 20 B with no spare bytes |
| No embedded palette (shared `VAMPIRE.PAL`) | **confirmed** | palette only in `.pcx` sidecar; 0 palette bytes in `.tex` |
| Index 0 = transparent | **probable** | `TRANSPARENT_COLOR 0` + `Scale` avoids 0; per-texture transparency use in world rendering not traced |
| Mip 1..3 = 2×2 box-average downsample | **confirmed** | `MIPGEN.POC:351-426` |

---

## 7. Open questions

1. **Runtime mip sub-encoding — RESOLVED (refuted).** An earlier draft claimed `MungeTexture` decodes each on-disk mip through a byte-run sub-encoding. `verification/textures-audit.md` refutes this: **`.TEX` mips are raw** once the VPK layer is decoded, and the byte-run codec belongs to **VBM lightmap decoding at `face+0x54`**. The game never re-RLEs mips.
2. **Texture flags / surface properties.** The file has no flags, but the engine clearly distinguishes clamped (`CLAMP.TXT`), liquid (`LIQUID.TXT`), and animated (`TEX.TXT`/`TEXTURES\X`) textures via sidecar text lists, not in-file bits. Documenting that sidecar→texture binding is a separate task.
3. **Non-square mip floor — RESOLVED.** `TEXTURES\RED.TEX` is **8×8**, so mip 3 is **1×1**: the 1×1 floor *is* exercised in shipped data. The `w/8==0` case still never ships, so the shift chain needs no clamp for retail content.
4. **`.tex` vs `.sfd` consumption boundary.** `.tex` = mip-mapped world/polyobj texture; `.sfd` = non-mipped sprite/anim frames (`sfd.md`). Confirm no `.tex` is ever fed to the sprite blitters and vice-versa.
