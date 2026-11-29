# SFD — Vampire Sprite Frame Definition

**Status:** `confirmed` — format validated three independent ways: (1) recovered **producer** source `mtools/SPRCLIP.POC` (the tool that writes `.SFD`), (2) the **consumer** loader/blitters in `tnp.exe`, and (3) byte-exact tiling of **all 650 shipped `.SFD` files** (0 failures).
**Producer source:** `research/sources/mtools/SPRCLIP.POC` — *SprClip*, an Autodesk Animator (".ani pro") plugin that "Clips graphics from a flic to a sprite file" (`research/sources/mtools/TOOLS.DOC`, Vampire Tools table). The tool's own save dialog string is *"Create VAMPIRE Sprite Frame Definition File"* (`SPRCLIP.POC:88`).
**Consumer evidence:** `research/bin/tnp_z_extract/tnp.exe` (image base `0x400000`), decompiled at `~/tools/ws/tnp_analysis/decomp/`. Key functions: `FUN_00438f10` (font/anim frame lookup, `dr_draw.c`), `FUN_00434510` / `FUN_00435ac0` (sprite blitters), `FUN_0046f6f0`/`FUN_0046fa80`/`FUN_0046fcb0` (resource manager + RLE).
**Provenance:** `mtools` (see `research/notes/sources.md`); `rtsource` for the shared RLE scheme (`formats/vpk.md`).
**Method:** throwaway Python under `/tmp/kilo/` (VPK reader + RLE decoder reused from `formats/vpk.md` §1.4 + SFD parser). All game data read-only.

---

## 0. What `.SFD` is (content class — evidence, not guesswork)

`.SFD` is the Vampire engine's **universal 8-bit indexed bitmap / sprite container**: a flat array of independently-sized, tightly-cropped pixel frames ("anims"), each with an anchor (origin) point. It is **not** a single image and **not** sound/geometry.

Evidence for the content class:

| Hypothesis | Test | Result |
|---|---|---|
| Sprite/figure graphics | `SPRITES\*.SFD` (CROC=58 frames, BOT=55, MASTER=91) parse as multi-frame indexed art; blitter skips index 0 as transparent | **confirmed** |
| UI / HUD bitmaps | `STATBAR\icon{enrg,heat,exp,impc}.SFD`, `STATBAR\pieces.sfd`, `STATBAR\samapdot.sfd` (5 frames 5×5) | **confirmed** |
| Font / glyph sheets | `FONTS\{hlthfnt,itemfnt,wepnfnt,pdfntred,…}.SFD`; `FONTS\HLTHFNT.SFD` = 10 frames of 6×7 (digits 0–9); `FUN_00438f10` indexes frames by `char − firstChar` | **confirmed** |
| Minimap images | `STATBAR\MAPS\{zoo,mall1,…}.SFD` = 1–2 frames ~187×116 | **confirmed** |
| Full-screen images | `CONSOLE.SFD` = 1 frame 320×200, 0% transparent, 61 distinct indices (opaque console bg); `queuepic 10 sprites\title` | **confirmed** |
| Sound data | payload is 8-bit indices into `VAMPIRE.PAL`, not PCM; sound ships as `.WAV` | **contradicted** |
| Geometry/models | no vertex/normal data; geometry ships in `.VBM`/`.SEQ` | **contradicted** |

Pixel census over all 6730 frames (26,061,215 pixels): all 256 byte values occur (min 0, max 255) → **8-bit indexed color**; value `0` is the transparent index (50.7% of all pixels are 0, consistent with `TRANSPARENT_COLOR 0` in `SPRCLIP.POC:16` and the blitter's `if (*px != 0)` skip). Colors resolve through the single shared 256×3 palette `VAMPIRE.PAL` (768 B, `formats/validation.md` §5.6) — SFD frames carry **no** embedded palette.

> Note: the `SPRITETYPE:%d` string (`tnp.exe` VA `0x004edef0` / file `0xeccf0`) is a **client-actor render property** (`sprtype` keyvalue in the `CL_DUMP` actor dump), **not** a field of the `.SFD` file. Do not confuse it with the file format.

---

## 1. File layout

```
[ int32 frameCount ]
[ int32 frameOffset[frameCount] ]        // absolute byte offsets from start of file
[ frame 0 ][ frame 1 ] ... [ frame N-1 ] // each = spritedef_t + width*height pixel bytes
```

No magic, no version field, no trailer. The file is fully described by `frameCount` + the offset table; the last frame's pixel data ends exactly at EOF (verified 650/650). All integers little-endian (x86 host).

Written by `SPRCLIP.POC`: header stub space is reserved (`fseek(sizeof(int)+spriteCount*sizeof(int))`, `SPRCLIP.POC:96`), frames are appended (`AddSprite`, `:345-366`), then the count + offset table are seeked back to offset 0 and written (`:104-107`).

### 1.1 File header

| Off | Size | Type | Field | Evidence |
|----:|-----:|------|-------|----------|
| 0   | 4    | `int32` | `frameCount` — number of frames ("anims") | `SPRCLIP.POC:105` `fwrite(&spriteCount,sizeof(int),1)`; consumer `FUN_00438f10`: `*param_1` bounds-checks the frame index (`if (*param_1 <= idx) "Invalid anim index"`) |

Observed `frameCount` range **1..97** across 650 files (52 distinct values; 0 files with `frameCount==0`). Most common: 1 (×153), 2 (×84), 4 (×57), 16 (×52).

### 1.2 Frame offset table — `spriteofs_t[frameCount]`

| Off | Size | Type | Field | Evidence |
|----:|-----:|------|-------|----------|
| 4 + 4·i | 4 | `int32` | `frameOffset[i]` — **absolute** byte offset from file start to frame *i*'s `spritedef_t` | `SPRCLIP.POC:351` `so->filePos = ftell(SpriteFile)`; consumer `FUN_00438f10`: `psVar8 = (short*)(param_1[i+1] + (int)param_1)` (base + offset) |

Verified in **650/650** files: `frameOffset[0] == 4 + 4·frameCount` (first frame immediately follows the table, no padding), and `frameOffset[i+1] == frameOffset[i] + 8 + w_i·h_i` (records tile contiguously, no alignment gaps).

### 1.3 Frame record — `spritedef_t` + pixels

`SPRCLIP.POC:22-28` defines `spritedef_t { short width; short height; short originX; short originY; }` (8 bytes), followed by `width*height` bytes of pixel data (`AddSprite`, `:356-361`).

| Off (rel. to frame) | Size | Type | Field | Evidence |
|----:|-----:|------|-------|----------|
| 0 | 2 | `int16` | `width` — row stride in bytes | `FUN_00434510`: `*param_1` used as right-edge and per-row stride (`iVar5 += *param_1`) |
| 2 | 2 | `int16` | `height` — number of rows | `FUN_00434510`: `param_1[1]` used as bottom edge |
| 4 | 2 | `int16` | `originX` — horizontal anchor (signed) | `FUN_00434510`: `screen_x = drawX − param_1[2]` |
| 6 | 2 | `int16` | `originY` — vertical anchor (signed) | `FUN_00434510`: `screen_y = drawY − param_1[3]` |
| 8 | `width·height` | `byte[]` | indexed pixel data, row-major, top→bottom, stride = `width` | `FUN_00434510`: `pcVar6 = (char*)param_1 + row·width + col + 8` |

`width`/`height` are non-negative in all 6730 frames (max dimension 625; 217 distinct widths, 174 distinct heights). `originX`/`originY` are **signed**: 1955/6730 frames have a negative origin (anchor lies outside the cropped bitmap, e.g. `DEFAULT.SFD` 1×1 placeholder at origin −4,−3; minimap `ZOO.SFD` at −3,−4). The producer `SPRCLIP.POC` only ever emits non-negative origins (it picks an anchor on the bbox edge), so negative origins come from other authoring paths / the engine, confirming the field is a signed offset, not an unsigned bbox coordinate.

### 1.4 Pixel semantics

- 8-bit palette index per pixel; index **0 = transparent** (`TRANSPARENT_COLOR 0`, `SPRCLIP.POC:16`).
- Blitters skip index 0: opaque `FUN_00434510` `if (*px != 0) dst = px;`; translucent `FUN_00435ac0` `if (*px != 0) dst = colormap[dst·0x100 + px]` (blend via the `COLORMAP.LMP` table at `DAT_006b7e50`).
- Destination mapping: pixel `(col,row)` of frame *i* lands at screen `(drawX − originX + col, drawY − originY + row)`.

---

## 2. Interpretation rule (how a consumer walks the file)

1. Read `int32 frameCount` at offset 0.
2. Read `frameCount` `int32` offsets at offset 4. Each is an absolute byte offset to a frame record.
3. For frame *i*: seek `frameOffset[i]`; read `spritedef_t` (4×`int16` = width, height, originX, originY); read `width·height` bytes of indexed pixels (row-major, stride = width).
4. To draw frame *i* at `(drawX, drawY)`: for each pixel, skip index 0, else blit `palette[index]` to `(drawX − originX + col, drawY − originY + row)`.
5. **Frame→animation mapping is external to the file.** The `.SFD` is a flat frame array; which frame index is used for a given view/action/state is decided by the actor/script layer (the "anim index" / `SPRITETYPE` system), not stored in the file. For **fonts**, the mapping is direct: `frameIndex = char − firstChar`, where `firstChar` is `'0'` (digits-only font) or `' '` (full printable font) — see `FUN_00438f10` (`param_5` set to `'0'`/`' '`, upper bound `'9'`/`'}'`).

The game loads the (decompressed) `.SFD` bytes verbatim into memory via the resource manager and parses them in place — the in-memory blob is byte-identical to the file, so the offsets above are also the in-memory layout.

---

## 3. Consumer-side binary confirmation (`tnp.exe`, image base `0x400000`)

| Address (VA) | File off | Role | Field reads that match the layout |
|---|---|---|---|
| `0x004ed644` | `0xec444` | `"sfd"` extension string | appended by the queuepic dispatcher `FUN_00415a70` (`0x00415a70`, refs it at `0x415b08`) |
| `0x0046f6f0` | — | `RES_MAN` resource lookup by name (20 callers) | returns a resource id; `DEFAULT.` fallback |
| `0x0046fa80` | — | resource loader: open + read + (if compressed) decompress | fills the resource record with raw/decompressed bytes |
| `0x0046fcb0` | — | **RLE decompressor** | byte-identical to `CCompressor::Decompress` (`vpack.cpp:865-912`): `sentinel<8`, `input[1]==1`, `oSize=*(int*)(in+2)`, run loop from n=6, terminator `0x97` |
| `0x0046fd50` | — | return loaded data pointer (28 callers) | hands the SFD blob base to the parser |
| `0x00438f10` | — | `DR_DrawFont` / anim-frame lookup (`dr_draw.c:0xe40/0xe64`) | `*param_1` = `frameCount` (index bound); `param_1[i+1]` = `frameOffset[i]`; `*(short*)(base+off)` = `width` (glyph advance) |
| `0x00434510` | — | opaque sprite blit | `*p`=width, `p[1]`=height, `p[2]`=originX, `p[3]`=originY, pixels at `p+8`, skip index 0 |
| `0x00435ac0` | — | translucent sprite blit | same `spritedef_t` walk; blends via colormap table |

The producer (`SPRCLIP.POC`) and consumer (`FUN_00438f10` + `FUN_00434510`) agree field-for-field with the on-disk layout, and all 650 shipped files tile under that layout — this is what raises the format from `probable` to **`confirmed`**.

---

## 4. Sample table (real shipped files, parsed header values)

`c` = VPK `compresstype` (1=RLE, 0=stored); `flen` = stored bytes; `ulen` = decompressed bytes; `count` = `frameCount`; frame 0 = first frame's `(width,height,originX,originY)`.

| file | c | flen | ulen | count | frame0 (w,h,ox,oy) | class |
|---|--:|--:|--:|--:|---|---|
| `DEFAULT.SFD` | 0 | 17 | 17 | 1 | (1,1,−4,−3) | placeholder (1 transparent px) |
| `CONSOLE.SFD` | 1 | 22,726 | 64,016 | 1 | (320,200,0,0) | full-screen console bg |
| `FONTS\HLTHFNT.SFD` | 1 | 371 | 544 | 10 | (6,7,0,0) | digit glyph sheet |
| `FONTS\WEPNFNT.SFD` | 1 | 371 | 544 | 10 | (6,7,0,0) | digit glyph sheet |
| `STATBAR\SAMAPDOT.SFD` | 0 | 181 | 181 | 5 | (5,5,2,2) | HUD map-dot |
| `STATBAR\PIECES.SFD` | 0 | 151 | 151 | 5 | (5,3,0,0) | HUD pieces |
| `STATBAR\MAPS\ZOO.SFD` | 1 | 20,928 | 43,412 | 2 | (187,116,−3,−4) | minimap |
| `SPRITES\FLICKER.SFD` | 1 | 60 | 654 | 1 | (319,2,0,0) | effect strip |
| `SPRITES\CROC.SFD` | 1 | 147,132 | 358,293 | 58 | (53,132,27,42) | creature sprite |
| `SPRITES\BOT.SFD` | 1 | 164,145 | 303,353 | 55 | (86,75,43,44) | robot sprite |
| `SPRITES\MASTER.SFD` | 1 | 180,766 | 387,096 | 91 | (42,67,24,33) | sprite atlas |
| `SPRITES\SPRITES1.SFD` | 1 | 276,551 | 458,578 | 66 | (238,96,113,35) | sprite atlas |

Concrete byte dump — `DEFAULT.SFD` (17 B, stored):
```
01 00 00 00 | 08 00 00 00 | 01 00 01 00 fc ff fd ff | 00
count=1       off[0]=8       w=1 h=1 ox=-4 oy=-3       px[0]=0 (transparent)
```

---

## 5. Census (all 650 `.SFD`, both archives)

| Metric | Value |
|---|---|
| Files | 650 (594 RLE-compressed, 56 stored) — matches `validation.md` §0 |
| Total frames | 6,730 |
| Total pixels | 26,061,215 |
| `frameCount` range | 1..97 (0 files with count 0) |
| `offsets[0] == 4+4·count` | 650/650 |
| Records tile contiguously (`off[i+1]==off[i]+8+w·h`) | 650/650 |
| Last frame ends exactly at EOF | 650/650 |
| All frames' pixel data fits in file | 650/650 |
| Distinct pixel byte values | 256 (0..255) → 8-bit indexed |
| Transparent (index 0) pixels | 13,219,272 (50.7%) |
| Frames with negative origin | 1,955 / 6,730 |
| Max frame dimension | 625 |

---

## 6. Confidence per claim (§0.4)

| Claim | Confidence | Basis |
|---|---|---|
| `.SFD` = flat array of 8-bit indexed sprite frames ("Sprite Frame Definition") | **confirmed** | producer source + consumer binary + 650/650 tiling |
| Header `int32 frameCount` @0 | **confirmed** | `SPRCLIP.POC:105` + `FUN_00438f10` index bound |
| Offset table `int32[frameCount]` @4, absolute-from-start | **confirmed** | `SPRCLIP.POC:351` + `FUN_00438f10` `param_1[i+1]+base`; 650/650 |
| `spritedef_t {int16 w,h,originX,originY}` @ frame | **confirmed** | `SPRCLIP.POC:22-28` + `FUN_00434510` `p[0..3]` |
| Pixels @ frame+8, row-major, stride=width | **confirmed** | `SPRCLIP.POC:356-361` + `FUN_00434510` `+8`, `+=width` |
| Index 0 = transparent | **confirmed** | `SPRCLIP.POC:16` + blitter `if(*px!=0)` |
| origin = signed anchor subtracted from draw pos | **confirmed** | `FUN_00434510` `drawX − p[2]`; negative origins present |
| Palette = shared `VAMPIRE.PAL` (no per-frame palette) | **probable** | no palette bytes in any SFD; single 256×3 PAL ships; blitters index a global palette — exact palette-selection call path not traced |
| Frame→animation/view mapping is external (not in file) | **probable** | no per-frame metadata beyond `spritedef_t`; `SPRITETYPE`/anim-index live in actor/script layer |
| Font glyph index = `char − firstChar` | **confirmed** | `FUN_00438f10` first/last-char logic |

---

## 7. Open questions

1. **Frame→animation semantics.** How the engine maps `(sprite, view, action, frame)` to a `.SFD` frame index is not in the file. Recover the sprite/actor animation tables (the `SPRITETYPE`/`anim` layer, `dr_draw.c` callers and the `.RPC` script services) to document the view/action indexing.
2. **Palette binding.** Confirm exactly which palette is active when a given SFD is drawn (single global `VAMPIRE.PAL` vs per-context remap / the `blackandwhite` toggle seen in strings). Trace the palette pointer used by the blitters (`DAT_006b7e50` colormap / the palette table).
3. **Negative-origin authoring.** `SPRCLIP.POC` never emits negative origins; identify the other producer (in-game sprite editor / `VampEd`) that sets signed anchors, to confirm the full value semantics.
4. **`width==0`/`height==0` degenerate frames.** None observed (min dimension ≥1), but the blitter's behavior for zero-size frames is untested.
5. **`frameCount` sign.** Treated as signed `int32` (matches `SPRCLIP.POC` `int`); all observed values are small positives — no evidence of a signed/unsigned distinction being exercised.
6. **`.SFD` vs `.TEX` boundary.** Both are 8-bit indexed and share the palette, but `.TEX` is `rmiptex_t` mip-mapped world texture (`validation.md` §5.1) while `.SFD` is non-mipped sprite/anim frames; confirm no SFD is ever consumed by the texture path.
