# Texture / Surface-Cache Runtime Types

Evidence: `VP_BuildTextureCache` @ `0x493b80` (2 callers), `MungeTexture` @ `0x4a05e0`
(1 caller), `VP_InitSurfaceCache` @ `0x4a0570`, `FUN_004a4610` @ `0x4a4610`,
`FUN_00470090` @ `0x470090`, plus the texture-table fill inside `ParseVBMFile`
@ `0x493f00`.

Three distinct things get called "a texture" in this engine:

1. **`TextureRecord`** — the per-texture table entry at `DAT_006b61c8`, stride `0x20`.
2. **`rmiptex_t`** — the `.TEX` resource blob the record points at.
3. **`VbmFace`** — the face record, which is what `MungeTexture` actually operates on.
   The surface-cache mip pointers live *on the face*, not on the texture record.

## `TextureRecord` — 0x20, table at `DAT_006b61c8`, count `DAT_00691ba8`

Allocated in `ParseVBMFile`: `DAT_006b61c8 = MM_TagMalloc(textureCount << 5, 5, 0, "textures")`.
Filled in two stages: the loader sets `+0x00`/`+0x04` and zeroes `+0x10..+0x1c`;
`VP_BuildTextureCache` then fills `+0x08..+0x1c`.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `int32` | `flags` | zeroed by the loader; OR-ed from the special-texture table (`DAT_006b806c` id list, `DAT_006bc5d8` flag list, `DAT_006b8070` entries). `VP_BuildTextureCache` passes `flags & 1` and `flags & 2` to `FUN_004a4610` | confirmed |
| `+0x04` | 4 | `int32` | `resourceId` | `RES_FindResource("textures\<name>.TEX")` in `ParseVBMFile`; `RES_GetData(*(DAT_006b61c8 + 4 + local_30))` in `VP_BuildTextureCache` | confirmed |
| `+0x08` | 4 | `float` | `invHeight` | `1.0f / height`, or `0` when width or height is 0 | confirmed |
| `+0x0c` | 4 | `float` | `invWidth` | `1.0f / width`, or `0` when width or height is 0 | confirmed |
| `+0x10` | 4 | `void*` | `mip[0]` | `FUN_004a4610(blob + mipOfs[0], w, h, flags&1, flags&2)` | confirmed |
| `+0x14` | 4 | `void*` | `mip[1]` | same call with `w>>1`, `h>>1` | confirmed |
| `+0x18` | 4 | `void*` | `mip[2]` | same call with `w>>2`, `h>>2` | confirmed |
| `+0x1c` | 4 | `void*` | `mip[3]` | explicitly written `0` after the loop (`iVar10 = iVar10 + local_2c; *(DAT_006b61c8 + iVar10*4) = 0`) — mip 3 is never built | confirmed |

```c
typedef struct TextureRecord {   /* 0x20, stride 0x20, table DAT_006b61c8 */
    int32_t flags;               /* +0x00  bit0, bit1 forwarded to the surface uploader */
    int32_t resourceId;          /* +0x04  .TEX resource id */
    float   invHeight;           /* +0x08 */
    float   invWidth;            /* +0x0c */
    void   *mip[4];              /* +0x10  mip[3] always 0 */
} TextureRecord;
```

`TextureRecord.flags` bit meanings are **not** proven — only that bit 0 and bit 1 are
extracted and passed as the 4th and 5th arguments of `FUN_004a4610`.

## `rmiptex_t` — `.TEX` resource blob

Read by `VP_BuildTextureCache` from `RES_GetData(record->resourceId)`.

> **Size caveat.** The `20`-byte size is a **file-format** fact (the mip directory
> implied by `.TEX` tiling), not a runtime allocation: the engine reads only
> `+0x00..+0x0f` and never `+0x10`. Do not cite it as an allocation proof.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 2 | `int16` | `width` | `iVar12 = (short)*piVar1` | confirmed |
| `+0x02` | 2 | `int16` | `height` | `iVar6 = *(short*)((int)piVar1 + 2)` | confirmed |
| `+0x04` | 4 | `int32` | `mipOfs[0]` | `FUN_004a4610((int)piVar1 + *piVar8, …)` with `piVar8 = piVar1 + 1` on the first iteration | confirmed |
| `+0x08` | 4 | `int32` | `mipOfs[1]` | second iteration (`piVar8` advanced by one dword) | confirmed |
| `+0x0c` | 4 | `int32` | `mipOfs[2]` | third iteration | confirmed |
| `+0x10` | ? | — | — | not read by `VP_BuildTextureCache`; the loop stops at 3 mips | open |

Offsets are **relative to the blob start**, not to `+0x10`. Only three mip offsets are
consumed even though `TextureRecord` has four mip slots.

`FUN_004a4610` (`0x4a4610`) is a thin guard: it forwards to `FUN_00403c00` only when
`DAT_00692720 != 0` (renderer present) and returns `0` otherwise. That is why every mip
pointer is `0` in a headless run.

## Surface cache

`VP_InitSurfaceCache` (`0x4a0570`) reserves a dedicated zone:

```c
size = (free < 0x200001) ? 0x80000 : 0x180000;   /* free >= 0x200001 */
DAT_006920c8 = MM_Reserve(size);                 /* the surfcache zone */
FUN_0043fd60(DAT_006920c8);                      /* zone init */
```
It warns `"VP_InitSurfaceCache: Not enough memory for cache."` when free memory is below
`0x80000`. See [`zone.md`](zone.md) for `MM_Reserve`.

Per-mip surfaces are allocated **onto the face**, tag `0xd`:

```c
piVar = (int *)(face + 0x58 + mipLevel * 4);
if (*piVar == 0)
    MM_TagMallocFromZone(DAT_006920c8, scaledW * scaledH, 0xd, piVar, "surfcache");
```

### `MungeTexture` (`0x4a05e0`) — the face → surface path

`param_1` is a `VbmFace*`. Proof: the single call site passes `DAT_006b5ca8`, which is
assigned from a face pointer, and `MungeTexture` reads `face + 0x38` (`textureId`),
`+0x3a` (`width`), `+0x3c` (`height`), `+0x54` (`lightmap`) — all face-record fields.
Other code reading `DAT_006b5ca8` uses `+0x20` as a plane pointer and `+0x34` as a
texture-system pointer, which only makes sense for a face.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x04` | 4 | `int32` | `flags` | `*(face+4) &= ~(0x10000000 << (DAT_006afc38 & 0x1f))` — clears a per-mip "needs rebuild" bit | confirmed |
| `+0x38` | 2 | `int16` | `textureId` | `*(uint*)(textureId * 0x20 + DAT_006b61c8)` fetches the `TextureRecord` | confirmed |
| `+0x3a` | 2 | `int16` | `width` | scaled by `DAT_006afc00` into `DAT_006b5d4c` | confirmed |
| `+0x3c` | 2 | `int16` | `height` | scaled into `_DAT_006b5d50` | confirmed |
| `+0x54` | 4 | `LightmapBlob*` | `lightmap` | `puVar5 = *(ushort**)(face + 0x54)`; row 0 start `= *puVar5`, end `= puVar5[height]` | confirmed |
| `+0x58` | 16 | `void*[4]` | `mipCache` | `MM_TagMallocFromZone(…, 0xd, face + 0x58 + mip*4, "surfcache")` | confirmed |
| `+0x68` | 2 | `int16` | `dimCount` | `MungeTexture` loops `*(short*)(face+0x68)` times adding `FUN_0043e510()` noise to every texel. The VBM loader owns this offset as `dimCount` — see the caveat below | probable |
| `+0x74` | 2 | `int16` | `mungePending` | tested non-zero, then `FUN_004a0d50(face)` if `*(face+0x78) == DAT_006bc5d0`, then cleared | probable |
| `+0x78` | 4 | `void*` | `owner` | compared against `DAT_006bc5d0` | probable |

> **Caveat on `+0x68`.** `ParseVBMFile` writes a signed dimmer count here and
> `MungeTexture` uses the same offset as a noise-iteration count. Both readings are
> directly evidenced. Either the field is genuinely overloaded, or one of the two
> functions is reading a field it does not own. Do not treat the "jitter count" reading
> as established until a third consumer is found.

### Mip-level globals

| global | meaning | evidence |
| --- | --- | --- |
| `DAT_006afc38` | current mip level being built | `0x10 >> (DAT_006afc38 & 0x1f)` scale; `4 - DAT_006afc38`; indexes `PTR_FUN_0051b4e8[mip]` |
| `DAT_006afc00` | mip scale factor (`0x10 >> mip`) | `DAT_006b5d4c = DAT_006afc00 * width` |
| `DAT_006920c8` | surfcache zone | `VP_InitSurfaceCache` |
| `DAT_006b5d7c` | decoded lightmap scratch (dword per texel) | written throughout `MungeTexture` |
| `DAT_00699300` | munge staging buffer | `local_20 = &DAT_00699300`; `DAT_006992e8 = &DAT_00699300 + size` |
| `DAT_006b61d0` | minimum light value (black clamp) | `if (v < DAT_006b61d0) v = DAT_006b61d0;` |
| `DAT_006afc40`, `DAT_006b5c60` | source texture width / height | used as modulo bounds for the scroll offsets `local_24`, `local_28` |
| `DAT_006afc1c`, `DAT_006afc24`, `DAT_006afc2c` | destination stride / size / scroll-x | set at the end of `MungeTexture` |
| `DAT_006bc60c` | munge call counter | `DAT_006bc60c++` on entry |

### Lightmap decode pipeline (as observed)

1. RLE-decode `LightmapBlob` into `DAT_006b5d7c` as one dword per texel
   (encoding documented in [`vbm.md`](vbm.md)).
2. Optionally add `FUN_0043e510()` noise `dimCount` times.
3. Clamp: `v >= 0x100 → 0xff`, `v < DAT_006b61d0 → DAT_006b61d0`.
4. Convert: `v = ((0xff - v) & 0x3ffffff) >> 2) << 8`.
5. Delta-code along each row: `row[i] -= row[i - width]`.
6. Copy into the staging buffer with the scroll offsets `local_24` (x) and `local_28`
   (y), wrapping by `DAT_006afc40` / `DAT_006b5c60`. When `TextureRecord.flags & 1` or
   `& 2`, the offsets are advanced by `0x10` and the destination grows by `0x20` in that
   axis, and `FUN_004a0a20` is called first.
7. For each row, call `PTR_FUN_0051b4e8[mipLevel](height - 1)` — a per-mip blit routine
   from a function table.

Guard: `"MungeTexture: Invalid texture size (%d, %d)\n"` when
`height * (mipScale + width) > 0x16900` on the non-flagged path — code is
`0x16900 < (int)(uVar14 * (uVar7 + uVar10))` (`0x4a05e0`, snapshot line 131783) with
`uVar10 = DAT_006afc40` (source width), `uVar14 = DAT_006b5c60` (source height),
`uVar7 = 0x10 >> (DAT_006afc38 & 0x1f)` (mip scale).

## `VbmFace.lightmap` — `LightmapBlob`

Documented in [`vbm.md`](vbm.md#lightmapblob--variable-pointed-to-by-vbmfacelightmap).
Summary: `int16 rowOffset[height+1]` followed by an RLE payload where a byte `< 0x80`
is a single texel and `(value | 0x80), count` is a run.

## `DAT_006b8384` — generated-texture records, stride `0x50` (partially characterised)

`VP_BuildTextureCache`'s second loop (`DAT_00691564` iterations) synthesises textures
for liquid and sky surfaces and stores the resulting surface handles here.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `void*` | `surface` | `*(DAT_006b8384 + iVar6 * 4) = FUN_004a4610(scratch, w, h, 0, 0)` | confirmed |
| `+0x04` | 72 | — | — | never written by `VP_BuildTextureCache` | open |
| `+0x4c` | 4 | `int32` | `clampType` | read by `ParseVBMFile` as `*(int*)(DAT_006b8384 + i*0x50 + 0x4c)` | confirmed (presence) / hypothesis (name) |

Supporting arrays, all indexed by the same loop counter (stride `0x4`):

| global | meaning | evidence |
| --- | --- | --- |
| `DAT_00691564` | number of generated textures | loop bound |
| `DAT_006b7e58` | per-entry count; `0` selects the liquid path, `> 0` the second path | `if (*(DAT_006b7e58 + local_c) == 0)` / `else if (0 < …)` |
| `DAT_006bc5cc` | liquid source texture resource ids | `RES_GetData(*(DAT_006bc5cc + local_c))` |
| `DAT_006b8444` | destination scratch buffers | `local_28 = *(undefined1**)(DAT_006b8444 + local_c)` |
| `DAT_006bc5c8` | per-entry flag, cleared | `*(DAT_006bc5c8 + local_c) = 0` |
| `DAT_006b7e60` | 128-entry byte index table used to swizzle the tile pattern | `(&DAT_006b7e60)[idx & 0x7f]` |
| `DAT_006bc4a4` | second-path source ids, stride `0x40` | `RES_GetData(*(DAT_006bc4a4 + (local_14 << 6)))` |
| `DAT_006b61d0` | light floor | in `MungeTexture` |

## `FUN_00470090` — "load a named resource into a pinned slot"

Not a texture type, but it is how the colormap and PCode object blobs are obtained, and
it is the clearest evidence for `ResRecord` ref-counting. Full treatment in
[`vpk.md`](vpk.md). It validates the zone footer of the loaded block:
`if (*(int*)(data - 0x20) != 0x1d4a11) FUN_0047f190("MM_CT at Res_man.c:%i", 0x3b9);`
— an independent confirmation of the `MemBlock` header layout.

## Open questions

1. `rmiptex_t` beyond `+0x10` — pixel format, palette, and the mip-3 offset are not read
   by any function extracted here.
2. `TextureRecord.flags` bit 0 / bit 1 semantics: passed into `FUN_004a4610` →
   `FUN_00403c00`, which is the renderer's surface uploader and has not been extracted.
3. `DAT_006b8384` records: 72 of 80 bytes unaccounted for.
4. `PTR_FUN_0051b4e8` — the per-mip blit function table. Four entries indexed by mip
   level; individual routines not yet extracted.
5. Whether `DAT_006b61d0` (light floor) is configurable at runtime or fixed.
