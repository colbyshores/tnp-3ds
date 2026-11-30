# Loader validation — recovered format specs vs. retail `tnp.exe`

**Target:** `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`, ImageBase `0x400000`).
**Workspace:** `~/tools/ws/tnp_analysis` (Ghidra 12.1.4, retrokit 0.2.1; 3981 functions). Decompilation read via `retrokit show` / `decomp/tnp_decompiled.c`. No `retrokit analyze` re-run.
**Date:** 2026-11-29. Confidence per PROJECT-SPEC §0.4 (`confirmed` / `probable` / `hypothesis`; verdicts `confirmed` / `contradicted` / `partially confirmed`).
**Scope:** targeted validation of six loader/subsystem functions. This file reports code-derived offsets and required spec corrections; it does **not** edit any `formats/*.md`.

Names applied this pass: see §7.

---

## 1. VBM map loader — `ParseVBMFile` @ `0x493f00`

**Verdict: `confirmed`** (header field order/meaning, face-record size formula, `bspOffset` semantics, lightmap/dim-lightmap access). One refinement: the loader reads a **104-byte** header and never consumes `collDataOffset` or `lightMapOffset`.

### 1.1 Header read and field map

The loader reads the header with one `fread` of **`0x68` = 104 bytes** into a stack buffer at `[EBP-0x710]` (`SafeRead(&local_710, 0x68, 1, f)`). Magic `'V','B','M',' '` is checked byte-by-byte (`local_710..local_70d`); `majorVersion` (`local_70c`, short @ +4) is checked `== 10`. `minorVersion` (+6) is **not** validated. Mapping of the named locals to header offsets (offset = `0x710 − local`):

| Off | Field (vbm.md) | local | code use |
|----:|---|---|---|
| 0 | `nameId[4]` `"VBM "` | `local_710..70d` | magic compare |
| 4 | `majorVersion` | `local_70c` | `!= 10` → "Invalid VBM version" |
| 6 | `minorVersion` | — | not read |
| 8 | `fileSize` | — | **not referenced** |
| 12 | `textureCount` | `local_704` | alloc `<<5` (×32); textureId bound |
| 16 | `textureNameOffset` | `local_700` | seek `+base` |
| 20 | `kvCount` | `local_6fc` | alloc `<<6` (×64) |
| 24 | `kvOffset` | `local_6f8` | seek |
| 28 | `vertexCount` | `local_6f4` | alloc ×12 |
| 32 | `vertexOffset` | `local_6f0` | seek |
| 36 | `planeCount` | `local_6ec` | alloc ×24 |
| 40 | `planeOffset` | `local_6e8` | seek |
| 44 | `faceCount` | `local_6e4` | alloc ×0x88; face loop bound |
| 48 | `lightMapOffset` | — | **not referenced** (see §1.4) |
| 52 | `faceOffset` | `local_6dc` | seek before faces |
| 56 | `textureSystemCount` | `local_6d8` | alloc ×28 |
| 60 | `textureSystemOffset` | `local_6d4` | seek |
| 64 | `bspCount` | `local_6d0` | alloc ×0x5c |
| 68 | `bspOffset` | `local_6cc` | seek before BSP nodes |
| 72 | `actorCount` | `local_6c8` | alloc ×0x1c |
| 76 | `actorOffset` | `local_6c4` | seek |
| 80 | `polyCount` | `local_6c0` | alloc ×0xec |
| 84 | `polyOffset` | `local_6bc` | seek |
| 88 | `dimmerCount` | `local_6b8` | alloc ×0x30 |
| 92 | `dimmerOffset` | `local_6b4` | seek |
| 96 | `dimMapCount` | `local_6b0` | alloc ×4 |
| 100 | `dimMapOffset` | `local_6ac` | seek |
| 104 | `collDataOffset` | — | **not read** (header read stops at 104) |

Every field's meaning is confirmed by its use (allocation stride / seek target), and the order matches `vbm.md` exactly. `base` = `local_780`, the stream offset where the VBM blob begins (from `VPK_LookupFile`); all section seeks are `field + base`.

### 1.2 Variable-length face record — formula `42 + 5·nV + 3·nV·nD` **confirmed**

The face loop (`do { … } while (n < faceCount)`) reads the on-disk record in this exact order (runtime face struct = 0x88 = 136 bytes, `puVar16` indexed as `uint*`):

| # | on-disk field | size | read call | stored at face+ |
|--:|---|--:|---|---|
| 1 | `short plane` | 2 | `SafeReadShortAsInt` | `+0x20` (plane ptr = planes+idx·6) |
| 2 | `int flags` | 4 | `SafeReadInt` | `+0x04` |
| 3 | `short textureSystem` | 2 | `SafeReadShortAsInt` | `+0x34` (texsys ptr = texsys+idx·7) |
| 4 | `short nVertices` | 2 | `SafeReadShort` | `+0x24` |
| 5 | `nV × short` vertex indices | 2·nV | loop `SafeReadShortAsInt` | vertex-ptr array @ `+0x28` |
| 6 | `nV × colorrgb(3)` vertex colors | 3·nV | loop `SafeReadColor` | `+0x2c` |
| 7 | `short -nDimmers` | 2 | `SafeReadShort` | `+0x68` (negated if <0) |
| 8 | `nV·nD × colorrgb(3)` dim colors | 3·nV·nD | loop `SafeReadColor` | `+0x70` |
| 9 | `short lightMap.texture` | 2 | `SafeReadShortAsInt` (validated `< textureCount`) | `+0x38` |
| 10 | `short samplesU` | 2 | `SafeReadShort` | `+0x3a` |
| 11 | `short samplesV` | 2 | `SafeReadShort` | `+0x3c` |
| 12 | `float originU,originV,surfaceOrigin.x,.y,.z` | 20 | 5× `SafeReadFloat` | `+0x40..0x50` |
| 13 | `int lightmapFileOffset` | 4 | `SafeReadInt` | seek key (§1.4) |

Fixed bytes = 2+4+2+2 + 2 + 2+2+2 + 20 + 4 = **42**; variable = 2·nV + 3·nV + 3·nV·nD = **5·nV + 3·nV·nD**. Total = **`42 + 5·nV + 3·nV·nD`** — exact match to the documented formula and to `validation.md` §2.2. The `-nDimmers` sign convention (negative count, negated at `+0x68`) and the dim-color size `nDimmers·nVertices·3` are confirmed at lines 592–624.

### 1.3 `bspOffset` semantics — **confirmed**

`bspOffset` (+68) is the seek target for the BSP-node array; `bspCount` (+64) nodes follow. Each node is read as **12 shorts** (`posChild,negChild,plane,numFacesSubtree,front.first/num,back.first/num,agree.first/num,disagree.first/num`) then **10 short-as-float** (`SafeReadShortAsFloat`: bbMin.xyz, bbMax.xyz, bsCenter.xyz, bsRadius) = 44 on-disk bytes, expanded to a 0x5c = 92-byte runtime node (the loader later computes per-node bounding boxes into the runtime tail). Matches `vbm.md` BSP layout.

### 1.4 Lightmap + dim-lightmap tail — **confirmed, with refinement**

The header `lightMapOffset` (+48) is **never used**. Lightmap texels are reached through the **per-face back-patched `lightmapFileOffset`** (face field 13): the loader saves `ftell` (`FUN_004af200`), seeks to `lightmapFileOffset + base`, reads `samplesU·samplesV` raw bytes (`SafeRead`), run-length-compresses them into a runtime "static map", then seeks back to the saved position. Dim-lightmaps are read the same way inside the dimMap loop: each dimMap record is `short faceIndex, short dimmerIndex, int lightMapOffset`; the loader seeks to that offset and reads `samplesU·samplesV` bytes (the referenced face's lightmap size), then halves every byte (`>>1`). So lightmap placement is entirely via back-pointers, not the header section offset.

### 1.5 Runtime struct sizes (resolves the "ptr in the game" open question in `vbm.md`)

| struct | on-disk | runtime (alloc stride) |
|---|--:|--:|
| `rplane_t` | 16 (4 float) | 24 (0x18) |
| `texture_system_t` | 24 (6 float) | 28 (0x1c) |
| `rface_t` | variable | 136 (0x88) |
| `bsp_node_t` | 44 | 92 (0x5c) |
| `actor_t` | 20 + 4·kv | 28 (0x1c) |
| `polyentity_t` | 4 | 236 (0xec) |
| `dimmer_t` | 36 | 48 (0x30) |

Runtime stores pointers where the writer stored indices (plane/texsys/vertex arrays are pointer-ized at load), exactly as `bspbin.c:60,66,72` hinted.

**Confidence:** confirmed (direct field-by-field read of the loader).

---

## 2. Resource I/O / VPK lookup — `DISK_Load` @ `0x433660`, `DISK_AllocLoad` @ `0x433720`

**Verdict: `confirmed`.** `DISK_Load`/`DISK_AllocLoad` are raw file loaders; the VPK name→bytes resolution is `VPK_LookupFile` (`FUN_00470370`) plus the resource manager (`RES_FindResource`/`RES_GetData`/`RES_LoadResource`), with the RLE decompressor `CCompressor_Decompress` (`FUN_0046fcb0`).

### 2.1 Filename → bytes in memory

1. **`DISK_AllocLoad(name, &out, flag)`** calls `VPK_LookupFile(&pathbuf, &filepos, &filelen, name)` — **name is argument 4**, verified at the call site `0x433720`: `VPK_LookupFile(local_80,&local_88,&local_84,param_1)`. On success `fopen(path,"rb")`, `fseek(filepos)`, `fread(filelen)` into a zone block (`MM_Malloc`). `DISK_Load` is the same into a caller buffer.
2. **`VPK_LookupFile` (`FUN_00470370`)** normalizes the name (`FUN_004dd130`), then scans the mounted-pack index: a **paged linear array** of **76-byte (0x4c) records** (head page `DAT_006c9fb4`, 1024 records/page, pages chained via the page header's `next` at `+0x04`; lookup is a linear inline `strcmp`, **no hash** — an earlier "chained hash table linked via `rec[1]`" description was wrong, see `verification/resource-zone-audit.md` §2). On a name match it returns `filepos = rec+0x40`, `filelen = rec+0x44`, and the owning pack's path from the pack-descriptor array `DAT_006c9fc0` (stride 0x40) indexed by `rec+0x38`.
3. **Resource-manager path** (used by `queuepic`/texture/sprite loads): `RES_FindResource(name)` (`FUN_0046f6f0`) scans the resource-id table (`DAT_006c9fb8`, stride 0x50) with a `DEFAULT.` fallback and returns a resource id; `RES_GetData(id)` (`FUN_0046fd50`) returns the loaded pointer, calling `RES_LoadResource` if not yet resident.
4. **`RES_LoadResource` (`FUN_0046fa80`)** maps the resource id → index record (via id-table `+0x44`), `fseek(filepos)`, `fread(filelen)`. If the record's `compresstype` (`rec+0x3c`) ≠ 0 it mallocs a temp, reads the compressed blob, calls `CCompressor_Decompress(temp,0,len,0)` to get the uncompressed size, allocates that size in the resource zone (tag 0xc), then `CCompressor_Decompress(temp, dst, len, 1)` to fill it; otherwise it reads `filelen` bytes straight into the buffer.

### 2.2 In-memory record layouts (code-derived)

| table | stride | fields |
|---|--:|---|
| pack descriptor `DAT_006c9fc0` | 0x40 | path/title @0, FILE* @0x3c |
| VPK index record | **0x4c (76)** | name @0, packIdx @0x38, compresstype @0x3c, filepos @0x40, filelen @0x44, **dirIndex** @0x48 (record's own dense index) |
| resource-id record | 0x50 (80) | name @0, dataPtr @0x38, indexHashId @0x44, resId @0x48, loadedSize @0x4c |

The on-disk `packindex_t` is 64 B (name[55], compresstype@55, filepos@56, filelen@60); the loader expands it to a 76-B in-memory record that adds the owning-pack index and the record's own dense directory index (desync-checked: "RES_MAN: Dir List Desynchronized").

### 2.3 RLE decompressor `CCompressor_Decompress` (`FUN_0046fcb0`) — **confirmed**

Byte-for-byte match to `vpack.cpp:865-912`: `sentinel = in[0]` with `sentinel < 8`; `in[1] == 1` marker; `oSize = *(int*)(in+2)`; if the 4th arg is 0 it returns `oSize` (size-query mode); cursor starts at **6**; a run is `(sentinel<<5)|count` followed by `value` (count = `b & 0x1f`), a literal is a byte whose high 3 bits ≠ sentinel; terminator `in[cursor] == 0x97` with output == `out+oSize`. This independently re-confirms `vpk.md` §1.4 / `validation.md` §1.4 at the binary level.

**Confidence:** confirmed.

---

## 3. Texture path — `VP_InitSurfaceCache` @ `0x4a0570`, `MungeTexture` @ `0x4a05e0`

**Verdict: `partially confirmed`** — the `rmiptex_t` on-disk layout is confirmed at the loader (`VP_BuildTextureCache`), and the runtime texture struct mirrors it; the palette binding is via the global colormap table, not a per-texture palette.

### 3.1 `rmiptex_t` on-disk read — `VP_BuildTextureCache` (`FUN_00493b80`)

For each texture record (stride 0x20 at `DAT_006b61c8`): `piVar1 = RES_GetData(rec+4)` returns the `.TEX` blob; `width = *(short*)piVar1` (**@0**), `height = *(short*)(piVar1+2)` (**@2**); then mip pointers are read from `piVar1+4, +8, +12, +16` = **`mipOfs[4]` @4**, each passed to `FUN_004a4610(blob+mipOfs[i], w, h, …)` with `w,h` halved per level (mip0 + 3 halvings = 4 mips). This confirms `rmiptex_t {short width; short height; int mipOfs[MAX_MIPS=4]}` (`vr_defs.h:104-109`) and the 64×64 `STANDARD_WIDTH/HEIGHT` default (per `validation.md` §5.1).

### 3.2 Runtime texture struct (MungeTexture `param_1`)

| off | field |
|--:|---|
| +0x38 | `short textureId` (index into `DAT_006b61c8`, stride 0x20) |
| +0x3a | `short width` |
| +0x3c | `short height` |
| +0x54 | source pixel-data pointer (the mip being munged) |
| +0x58..0x67 | **mip surface-cache pointers [4]** (runtime `mipOfs[4]` analog; lazily `MM_TagMallocFromZone(surfcache, w·h, …)`) |
| +0x68 | short (animated-texture frame count → per-frame jitter) |
| +0x74 / +0x78 | short flag / colormap-override pointer |

`VP_InitSurfaceCache` reserves the surface-cache zone via `MM_Reserve` (0x80000–0x200000 B by available memory). **Corrected per `verification/textures-audit.md`:** `MungeTexture` does **not** decode a texture-local RLE — `.TEX` mips are raw once the VPK layer is decoded, and the `value|0x80` + count byte-run codec decodes **VBM lightmaps at `face+0x54`**. It scales each texel by its lightmap into a colormap-row index (`((0xff - lightmap) & 0x3ffffff) >> 2) << 8`), and writes the palettized surface into the cache. **Palette binding:** the munge emits colormap-row indices resolved through the global colormap table (`DAT_006b8460`; `DAT_006b7e50` is `transtbl.lmp`, a separate translucency LUT) at blit time — there is **no per-texture palette**, consistent with the single shared `VAMPIRE.PAL` + `COLORMAP.LMP` model.

**Confidence:** confirmed for the on-disk `rmiptex_t` read and the runtime mip[4]/width/height fields; probable for the colormap-binding detail (the blit-time palette deref is outside these two functions).

---

## 4. Sprite path — `VP_RenderActor` @ `0x4907a0`, `SetupRenderSprite` @ `0x4909f0`

**Verdict: `confirmed`** for the `.SFD` frame header and index-0 transparency; the frame→animation/view/action indexing is **confirmed external to `.SFD`** and resolved through the SEQ layer.

### 4.1 `.SFD` frame header — **confirmed**

`DR_DrawFont` (`FUN_00438f10`, `dr_draw.c`) walks the blob exactly as `sfd.md`: `frameCount = *param_1` (index bound — "Invalid anim index"), `frameOffset[i] = param_1[i+1]`, frame record = `base + frameOffset[i]`, `width = *(short*)frame` (used as glyph advance). The blitters (`FUN_00434510` opaque, `FUN_00435ac0` translucent) read `w,h,originX,originY` at frame+0..6 and pixels at frame+8, skipping index 0 (transparent). This re-confirms `sfd.md` §1.3/§1.4 at the consumer.

### 4.2 Frame → animation/view/action indexing — **answered**

- `VP_RenderActor` reads the actor's render flags (`actor[10]`) and render-type byte (`*(char*)(actor+0xb)`, `< 5`), then resolves the actor's **model handle** `actor[9]` via `SEQ_ModelFromHandle` (`FUN_00475850`, asserts `seq_man.c:0xb1`) — i.e. the sprite's frames come from the **SEQ animation-sequence** object, not from `.SFD` metadata.
- `SetupRenderSprite` (`FUN_004909f0`) does **not** select a frame; it builds the billboard orientation matrix from `spritetype` (`*(char*)(DAT_006b73b4+0xb)`, cases 0–4 = full/vertical/floor/vector/camera-facing) and the sprite size. The actual quad render is `VP_RenderSpriteQuad` (`FUN_00491000`).
- Therefore the `.SFD` frame index is supplied by the SEQ/actor animation state (model handle → SEQ → current frame), confirming `sfd.md` §7.1's hypothesis that indexing is external to the file. For **fonts** the mapping is direct: `frameIndex = char − firstChar` (`firstChar` = `'0'` digits-only or `' '` printable; last = `'9'`/`'}'`).

**Confidence:** confirmed (frame header + indexing boundary); the per-frame selection arithmetic inside the SEQ interpreter is not traced here (out of scope).

---

## 5. Zone allocator — `MM_MallocFromZone` @ `0x440140`, `MM_Free` @ `0x440080`

**Verdict: `confirmed`** — a Quake/H2-style tagged zone allocator with purgable priorities.

### 5.1 Globals

| global | role |
|---|---|
| `DAT_00528194` | current `zone_t*` |
| `DAT_0052818c` | saved zone (for `MM_MallocFromZone` nesting) |
| `DAT_0052819c` | "needs purge" flag (set on free, consumed by `MM_Malloc`) |
| zone+0x00 | total zone size (bytes) |
| zone+0x10 | initial free-list head |
| zone+0x2c | current free-list head (first-fit search pointer) |

### 5.2 Block header — 40 bytes (0x28), user data at `block+0x28`

| off | field |
|--:|---|
| +0x00 | `size` (whole block incl. header) |
| +0x04 | `tag` (0 = free; 1..9 normal; ≥10 purgable, requires a user pointer) |
| +0x08 | `ZONEID` magic = **`0x1d4a11`** |
| +0x0c | `next` block |
| +0x10 | `prev` block |
| +0x14 | user-pointer slot (back-ptr to the caller's variable; `2` if none) |
| +0x18 | `tag name[16]` (first byte `'@'`/`'*'` = free marker) |
| footer | `ZONEID` written at `block + size − 4` |

### 5.3 Strategy

- **`MM_TagMallocCore` (`FUN_00440360`)**: first-fit scan from `zone+0x2c`; rounds size to 8 (`(size+0x33)&~7`); splits the block if the remainder > 0x40; on failure purges purgable (tag ≥ 10) blocks. `MM_TagMalloc` (`FUN_004402d0`) and `MM_Malloc` (`FUN_00440220`, tag 1) wrap it and report OOM.
- **`MM_Free` (`FUN_00440080`)**: validates ZONEID and not-already-free, clears the user slot, marks the tag name `'@'`, coalesces with a free `prev` and/or `next`, updates the free head, sets the purge flag.
- **`MM_MallocFromZone` (`FUN_00440140`)**: swaps `DAT_00528194` to the target zone, allocs (tag 1), restores — the mechanism the VBM loader uses to allocate map data in a dedicated zone.

**Confidence:** confirmed (header layout and free/coalesce logic read directly).

---

## 6. pcode / RCC interpreter hunt — **FOUND**

**Verdict: `confirmed`** — the interpreter and object loader are present; the opcode enum and jump-table commands in `rcc-pcode.md` match the dispatch.

### 6.1 Interpreter — `PC_Interpret` (`FUN_00455a40`, 13 KB, 5 callers)

Dispatch is a compiler-generated **`switch((byte)*param_1)`** jump table on the opcode byte (dense cases 0 … ~0x89 ≈ 137, consistent with `PCODE_INSTRUCTION_COUNT` ≈ 139). VM state: value stack `DAT_006d4924` with stack pointer at index `0x100` and per-slot **type tags** at index `+0x80`; a second stack `DAT_006d4a68` holds the exec/locals frame. Type tags observed: `1=int, 2=float, 3=string, 4=code` → matches `VTYPE_*` (`VTYPE_VOID=0 … VTYPE_ENTITY=5`).

Opcode order matches `RCCInstruction_t` (`rccobj.h:15-186`) for the sampled head:

| case | opcode | operand size (code) |
|--:|---|---|
| 0 | `I_NOP` | — |
| 1 | `I_PSHIB` | 1 B (sign-extended) |
| 2 | `I_PSHIW` | 2 B |
| 3 | `I_PSHID` | 4 B |
| 4 | `I_PUSHF` | 4 B (type=float) |
| 5 | `I_PUSHS` | 2 B (type=string) |
| 6 | `I_PUSHC` | 4 B (type=code) |
| 7 | `I_SELF` | — |
| 8 | `I_ADD` | — (int/float by type tag) |
| 9 | `I_SUB` | — |
| 0x7c | return (pops exec frame) | 1 B |
| 0x7d | `I_SUS` suspend — snapshots VM state to a `PCsav` block (0x810 B) | — |
| 0x7f | `I_DIV` (div-by-zero guard) | — |

**Jump-table sub-dispatch (`I_JTAB`)** — **confirmed**: an inner `switch` with exactly 11 cases `JT_END(0), JT_EQB(1), JT_EQW(2), JT_EQD(3), JT_NE(4), JT_LT(5), JT_GT(6), JT_LE(7), JT_GE(8), JT_RANGE(9), JT_TABLE(10)` and a default that errors `"PC_MAN: Unknown opcode in JmpTbl! [%d]"` — exactly the `rccobj.h:188-204` / `rccobj.txt:50-65` set.

### 6.2 Object loader — `PC_LoadObject` (`FUN_004546c0`)

Checks the magic against the `"RCC-OBJ\0"` literal (`DAT_005160b8`) → "Not a valid pcode object file." Version gate: `*(int*)(obj+8) != 2` → **hard error** "Old object file (x.y) != (2,17)"; `*(int*)(obj+0xc) != 0x11` → **warning only**. This confirms `rccobj.h` major 2 and the minor-range behavior (`DEFAULT.RPC` 2.1 warns, `SCRIPTS.RPC` 2.17 is exact). Info table at `obj+0x10`; the loader parses **Services, Routines, Prims, Nats, Globals, Strings** sub-tables, each service/routine record = `name\0` + **4-byte pcode address** + **2-byte field** (the undocumented field), in-memory record stride 0x10. Entity size asserted `0x1bc` = **444 bytes**.

**Confidence:** confirmed (dispatch + loader read directly). The full per-opcode operand-size table for all ~137 opcodes was not exhaustively enumerated; the head opcodes and the complete JmpTbl are verified.

---

## 7. Names applied

`notes/names_loaders.csv` (workspace) — 14 rows, applied with `retrokit names`:

`CCompressor_Decompress` (0x46fcb0), `VPK_LookupFile` (0x470370), `RES_FindResource` (0x46f6f0), `RES_LoadResource` (0x46fa80), `RES_GetData` (0x46fd50), `MM_TagMallocCore` (0x440360), `MM_TagMalloc` (0x4402d0), `MM_Malloc` (0x440220), `VP_BuildTextureCache` (0x493b80), `DR_DrawFont` (0x438f10), `SEQ_ModelFromHandle` (0x475850), `PC_Interpret` (0x455a40), `PC_LoadObject` (0x4546c0), `VP_RenderSpriteQuad` (0x491000).

(Count applied: see RETURN summary.)

---

## 8. Spec corrections required (for the format-note owner)

1. **`vbm.md`** — (a) the runtime header read is **104 bytes**; `collDataOffset` (+104) is **not consumed** by `ParseVBMFile` (runtime header struct = 104 B). (b) `lightMapOffset` (+48) is read into the struct but **never used** — lightmaps are reached only via the per-face back-patched `lightmapFileOffset`; dim-lightmaps via the per-dimMap `lightMapOffset`. (c) Add the runtime struct sizes from §1.5 (plane 24, texsys 28, face 136, bsp 92, actor 28, poly 236, dimmer 48) to close the "ptr in the game" open question. (d) `minorVersion` is not validated by the loader (only `major==10`).
2. **`vpk.md`** — document the **in-memory** index record as **76 B (0x4c)**: name@0, packIdx@0x38, compresstype@0x3c, filepos@0x40, filelen@0x44, **dirIndex@0x48** (the on-disk 64-B `packindex_t` is expanded at mount). Add the pack-descriptor (64 B: **`path[56]@0`, `int isPack@0x38`, `int fd@0x3c`** — the fd comes from `_open` and is used only by `_lseek`/`_read`/`_close`, it is **not** a `FILE *`) and resource-id record (80 B: dataPtr@0x38, **lockCount@0x3c, scope@0x40, dirIndex@0x44**, resId@0x48, size@0x4c) layouts.
3. **`sfd.md`** — §7.1 open question **resolved**: sprite frame→animation indexing is driven by the SEQ layer (actor model handle → `seq_man.c` → current frame), confirmed at `SEQ_ModelFromHandle` (`FUN_00475850`); `.SFD` carries no per-frame metadata. Font indexing = `char − firstChar`.
4. **`rcc-pcode.md`** — opcode enum **confirmed** against `PC_Interpret` (order + operand sizes for the head opcodes; complete 11-entry JmpTbl). Loader requires **major==2 (error)** / **minor==17 (warning only)**. Info-table records = `name\0` + 4-byte addr + **2-byte field** (in-memory stride 0x10); sub-tables = Services/Routines/Prims/Nats/Globals/Strings; entity size = **0x1bc (444)**.
5. **`.TEX` (no owned note)** — runtime confirms `rmiptex_t` (width@0, height@2, mipOfs[4]@4); runtime texture struct width@0x3a, height@0x3c, mip-cache[4]@0x58; palette binding is via the global colormap table (lightmap→colormap row), not a per-texture palette.
