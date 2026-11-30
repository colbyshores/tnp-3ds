# VBM — Static World Model Runtime Types

Primary evidence: `ParseVBMFile` @ `0x493f00` (size 11172, 1 caller, 27 callees).
Secondary: `MungeTexture` @ `0x4a05e0`, `VP_BuildTextureCache` @ `0x493b80`.

`ParseVBMFile` reads a `.VBM` file out of a VPK (`VPK_LookupFile` @ the head of the
function), `fseek`s to each table offset **relative to `local_780`** (the VPK entry's
base offset returned by `VPK_LookupFile`), and `MM_TagMalloc`s one array per table with
tag `5`.

All tables are therefore **contiguous arrays of fixed-size records**, and the runtime
record is *not* byte-identical to the on-disk record: several tables expand shorts into
floats and replace indices with pointers.

## `VbmHeader` — 0x68 bytes

Read with `FUN_004ad130(&local_710, 0x68, 1, f)` (`0x493f00`, first read after the
`VPK_LookupFile` call). Magic and version are checked immediately after.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `char[4]` | `magic` = `"VBM "` | compared at `0x493f00` (`local_710=='V' && local_70f=='B' && local_70e=='M' && local_70d==' '`) | confirmed |
| `+0x04` | 2 | `int16` | `version` (must be 10) | `if (local_70c != 10)` → `"Invalid VBM version: %d (expecting %d)"` | confirmed |
| `+0x06` | 2 | — | — | never read | open |
| `+0x08` | 4 | — | — | never read | open |
| `+0x0c` | 4 | `int32` | `textureCount` | `MM_TagMalloc(local_704 << 5, 5, 0, "textures")`; `DAT_00691ba8 = local_704` | confirmed |
| `+0x10` | 4 | `int32` | `textureTableOffset` | `FUN_004af3b0(f, local_700 + local_780, 0)` | confirmed |
| `+0x14` | 4 | `int32` | `kvPairCount` | `MM_TagMalloc(local_6fc << 6, 5, 0, "kvpairs")`; `DAT_006b5d88 = local_6fc` | confirmed |
| `+0x18` | 4 | `int32` | `kvPairTableOffset` | `FUN_004af3b0(f, local_6f8 + local_780, 0)` | confirmed |
| `+0x1c` | 4 | `int32` | `vertexCount` | `MM_TagMalloc(local_6f4 * 0xc, 5, 0, "Vertices")`; `_DAT_006b5d60 = local_6f4` | confirmed |
| `+0x20` | 4 | `int32` | `vertexTableOffset` | `FUN_004af3b0(f, local_6f0 + local_780, 0)` | confirmed |
| `+0x24` | 4 | `int32` | `planeCount` | `MM_TagMalloc(local_6ec * 0x18, 5, 0, "Planes")`; `_DAT_006b5db4 = local_6ec` | confirmed |
| `+0x28` | 4 | `int32` | `planeTableOffset` | `FUN_004af3b0(f, local_6e8 + local_780, 0)` | confirmed |
| `+0x2c` | 4 | `int32` | `faceCount` | `MM_TagMalloc(DAT_006b5da0 * 0x88, 5, 0, "Faces")`; `DAT_006b5da0 = local_6e4` | confirmed |
| `+0x30` | 4 | — | — | never read | open |
| `+0x34` | 4 | `int32` | `faceTableOffset` | `FUN_004af3b0(f, local_6dc + local_780, 0)` | confirmed |
| `+0x38` | 4 | `int32` | `textureSystemCount` | `MM_TagMalloc(DAT_006b5db8 * 0x1c, 5, 0, "TextureSystems")`; `DAT_006b5db8 = local_6d8` | confirmed |
| `+0x3c` | 4 | `int32` | `textureSystemTableOffset` | `FUN_004af3b0(f, local_6d4 + local_780, 0)` | confirmed |
| `+0x40` | 4 | `int32` | `bspNodeCount` | `MM_TagMalloc(local_6d0 * 0x5c, 5, 0, "BSPnodes")`; `DAT_006b5d80 = local_6d0` | confirmed |
| `+0x44` | 4 | `int32` | `bspNodeTableOffset` | `FUN_004af3b0(f, local_6cc + local_780, 0)` | confirmed |
| `+0x48` | 4 | `int32` | `actorCount` | `MM_TagMalloc(200000, …, "vbm_wactors")` sized from `local_6c8 * 0x1c`; `DAT_006b5d64 = local_6c8` | confirmed |
| `+0x4c` | 4 | `int32` | `actorTableOffset` | `FUN_004af3b0(f, local_6c4 + local_780, 0)` | confirmed |
| `+0x50` | 4 | `int32` | `polyObjCount` | `MM_TagMalloc(local_6c0 * 0xec, 5, 0, "vbm_polyobjs")`; `DAT_006b5d9c = local_6c0` | confirmed |
| `+0x54` | 4 | `int32` | `polyObjTableOffset` | `FUN_004af3b0(f, local_6bc + local_780, 0)` | confirmed |
| `+0x58` | 4 | `int32` | `dimmerCount` | `MM_TagMalloc(local_6b8 * 0x30, 5, 0, "vbm_dimmers")`; `DAT_006b5dcc = local_6b8` | confirmed |
| `+0x5c` | 4 | `int32` | `dimmerTableOffset` | `FUN_004af3b0(f, local_6b4 + local_780, 0)` | confirmed |
| `+0x60` | 4 | `int32` | `dimMapFaceCount` | `MM_TagMalloc(local_6b0 * 4, 5, 0, "vbm_dimMapFaces")`; `_DAT_006b5d90 = local_6b0` | confirmed |
| `+0x64` | 4 | `int32` | `dimMapFaceTableOffset` | `FUN_004af3b0(f, local_6ac + local_780, 0)` | confirmed |

```c
typedef struct VbmHeader {           /* 0x68 */
    char   magic[4];                 /* "VBM " */
    int16_t version;                 /* 10 */
    int16_t unknown_06;
    int32_t unknown_08;
    int32_t textureCount,      textureTableOffset;
    int32_t kvPairCount,       kvPairTableOffset;
    int32_t vertexCount,       vertexTableOffset;
    int32_t planeCount,        planeTableOffset;
    int32_t faceCount,         unknown_30;
    int32_t faceTableOffset;
    int32_t texSysCount,       texSysTableOffset;
    int32_t bspNodeCount,      bspNodeTableOffset;
    int32_t actorCount,        actorTableOffset;
    int32_t polyObjCount,      polyObjTableOffset;
    int32_t dimmerCount,       dimmerTableOffset;
    int32_t dimMapFaceCount,   dimMapFaceTableOffset;
} VbmHeader;
```

> Note the odd `+0x2c`/`+0x30`/`+0x34` triple: `faceCount` is at `+0x2c` and
> `faceTableOffset` at `+0x34`, with an unread dword between. This is a real gap in the
> format, not a decompiler artifact — the loader `fseek`s using `local_6dc` (`+0x34`)
> and bounds-checks with `local_6e4` (`+0x2c`).

## Global table pointers

| global | table | count global | stride | `MM_TagMalloc` name |
| --- | --- | --- | --- | --- |
| `DAT_006b61c8` | textures | `DAT_00691ba8` | `0x20` | `"textures"` |
| `DAT_006b5d70` | key/values | `DAT_006b5d88` | `0x40` | `"kvpairs"` |
| `DAT_006b5d74` | vertices | `_DAT_006b5d60` | `0xc` | `"Vertices"` |
| `DAT_006b5dbc` | planes | `_DAT_006b5db4` | `0x18` | `"Planes"` |
| `DAT_006b5d6c` | texture systems | `DAT_006b5db8` | `0x1c` | `"TextureSystems"` |
| `DAT_006b5d5c` | faces | `DAT_006b5da0` | `0x88` | `"Faces"` |
| `DAT_006b5d94` | BSP nodes | `DAT_006b5d80` | `0x5c` | `"BSPnodes"` |
| `DAT_006b5da8` | world actors | `DAT_006b5d64` | `0x1c` | `"vbm_wactors"` |
| `DAT_006b5dc8` | polyobjs | `DAT_006b5d9c` | `0xec` | `"vbm_polyobjs"` |
| `DAT_006b5db0` | dimmers | `DAT_006b5dcc` | `0x30` | `"vbm_dimmers"` |
| `DAT_006b5d58` | dim-mapped faces | `_DAT_006b5d90` | `0x4` | `"vbm_dimMapFaces"` |

Actors, polyobjs, dimmers and dim-map faces are carved out of a shared 200000-byte
`"vbmstuff"` arena when it has room, and fall back to their own `MM_TagMalloc` otherwise
(`0x493f00`, `if ((int)local_7ac < count * stride)`).

## `VbmTextureName` — on-disk 0x20 → runtime `TextureRecord` 0x20

On disk each entry is a 32-byte name (`FUN_004ad130(local_6a4, 1, 0x20, f)`). The loader
builds `"textures\" + name + ".TEX"` and resolves it through the resource manager.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `int32` | `flags` | zeroed at load (`*(iVar11 + DAT_006b61c8) = 0`), then OR-ed from the special-texture table `DAT_006b806c`/`DAT_006bc5d8` scanned `DAT_006b8070` entries deep | confirmed |
| `+0x04` | 4 | `int32` | `resourceId` | `RES_FindResource("textures\<name>.TEX")` stored at `iVar11 + 4 + DAT_006b61c8` | confirmed |
| `+0x08` | 4 | `float` | `invHeight` | `VP_BuildTextureCache`: `1.0f / height`, `0` when degenerate | confirmed |
| `+0x0c` | 4 | `float` | `invWidth` | `VP_BuildTextureCache`: `1.0f / width`, `0` when degenerate | confirmed |
| `+0x10` | 4 | `void*` | `mip[0]` | `FUN_004a4610(blob + mipOfs[0], w, h, flags&1, flags&2)` | confirmed |
| `+0x14` | 4 | `void*` | `mip[1]` | same loop, `w>>1`, `h>>1` | confirmed |
| `+0x18` | 4 | `void*` | `mip[2]` | same loop, `w>>2`, `h>>2` | confirmed |
| `+0x1c` | 4 | `void*` | `mip[3]` | explicitly zeroed (`*(DAT_006b61c8 + iVar10*4) = 0`) — mip 3 is never built | confirmed |

See [`texture.md`](texture.md) for the `.TEX` blob these point into.

## `VbmKeyValuePair` — 0x40

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 32 | `char[32]` | `key` | `FUN_004ad130(iVar18 + DAT_006b5d70, 1, 0x20, f)` | confirmed |
| `+0x20` | 32 | `char[32]` | `value` | `FUN_004ad130(iVar18 + 0x20 + DAT_006b5d70, 1, 0x20, f)` | confirmed |

## `VbmVertex` — 0xc

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `float` | `x` | `SafeReadFloat` into `puVar24` | confirmed |
| `+0x04` | 4 | `float` | `y` | `SafeReadFloat` into `puVar16 + -1` | confirmed |
| `+0x08` | 4 | `float` | `z` | `SafeReadFloat` into `puVar16` | confirmed |

## `VbmPlane` — 0x18

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `float` | `normal.x` | `SafeReadFloat` ×4 into plane base | confirmed |
| `+0x04` | 4 | `float` | `normal.y` | ″ | confirmed |
| `+0x08` | 4 | `float` | `normal.z` | ″ | confirmed |
| `+0x0c` | 4 | `float` | `dist` | 4th `SafeReadFloat` | confirmed |
| `+0x10` | 4 | — | — | never written (uninitialised — the plane array is not zeroed) | open |
| `+0x14` | 1 | `byte` | `type` | `*(byte *)(puVar16 + 3) = (byte)puVar16[3] & 0xfe` with `puVar16 = DAT_006b5dbc + 2` ⇒ byte `+0x14`; asm `0x494559` `mov 0xc(%edi),%cl; and $0xfe,%cl; mov %cl,0xc(%edi)` with `edi = DAT_006b5dbc+8` (`lea edi,[ebp+0x8]` at `0x4944d0`) ⇒ byte `+0x14`. Low bit force-cleared. | confirmed (mask/offset) / probable (name) |
| `+0x15` | 3 | — | — | never written after the `& 0xfe` fixup | open |

**On-disk vs runtime:** only 16 bytes per plane are read from the file (four
`SafeReadFloat` calls into `+0x00..+0x0f`); the record is then padded to the
`0x18` stride. The plane array is **not** zeroed after `MM_TagMalloc` (unlike
`Faces` and `TextureSystems`), so `+0x10..+0x17` is uninitialised memory — the
`& 0xfe` at `+0x14` reads and rewrites garbage with bit 0 cleared. The `+0x14`
byte is therefore **not file data**; it is a runtime-only byte whose bit 0 the
loader owns. (The earlier placement of this flag at `+0x10` came from reading
`puVar16 + 3` as if `puVar16` were the plane base; it is `base + 8`.)

## `VbmTextureSystem` — 0x1c

Six floats, then a dword zeroed at init and never written by the loader.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `float` | `f0` | `SafeReadFloat` ×6 (`0x493f00`, TextureSystems loop) | confirmed (presence) / open (meaning) |
| `+0x04` | 4 | `float` | `f1` | ″ | confirmed / open |
| `+0x08` | 4 | `float` | `f2` | ″ | confirmed / open |
| `+0x0c` | 4 | `float` | `f3` | ″ | confirmed / open |
| `+0x10` | 4 | `float` | `f4` | ″ | confirmed / open |
| `+0x14` | 4 | `float` | `f5` | ″ | confirmed / open |
| `+0x18` | 4 | `int32` | `zeroed` | zeroed by the init loop, never written | confirmed |

`MungeTexture` reads `*(int*)(face + 0x34) + 0xc` (i.e. `TextureSystem + 0xc`) through
`FUN_00485610` during face setup, so `+0x0c` is at least consumed by the renderer.

## `VbmFace` — 0x88 (136 bytes)

The largest and most important record. Allocated zeroed
(`MM_TagMalloc(DAT_006b5da0 * 0x88, 5, 0, "Faces")`), then filled field-by-field.
Sub-arrays come out of rolling 200000-byte arenas (`"vbm_vertList"`,
`"vbm_vertColors"`, `"vbm_triangles"`, `"vbm_expverts"`, `"vbm_dimcolors"`, `"vbm_dim"`,
`"vbm_staticMap"`), each `MM_Shrink`ed and re-`MM_TagMalloc`ed on overflow.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | — | — | zeroed, never written by loader | open |
| `+0x04` | 4 | `int32` | `flags` | `SafeReadInt` into `puVar16 + 1`; bits set later | confirmed |
| `+0x08` | 24 | — | — | zeroed, never written by loader | open |
| `+0x20` | 4 | `VbmPlane*` | `plane` | `puVar16[8] = DAT_006b5dbc + planeIdx * 6` (dwords) | confirmed |
| `+0x24` | 2 | `int16` | `vertexCount` | `SafeReadShort` into `puVar16 + 9` | confirmed |
| `+0x26` | 2 | — | — | upper half of the `+0x24` dword, untouched | open |
| `+0x28` | 4 | `VbmVertex**` | `vertices` | `puVar16[10]`, `vertexCount` dwords, each `= DAT_006b5d74 + vertIdx * 3` | confirmed |
| `+0x2c` | 4 | `byte*` | `vertexColors` | `puVar16[0xb]`, `vertexCount * 3` bytes, read with `SafeReadColor` (3 bytes, stored **backwards**) | confirmed |
| `+0x30` | 4 | `byte*` | `triangleIndices` | `puVar16[0xc]`, `(vertexCount - 2) * 3` bytes, triangle-fan order | confirmed |
| `+0x34` | 4 | `VbmTextureSystem*` | `texSys` | `puVar16[0xd] = DAT_006b5d6c + texSysIdx * 7` | confirmed |
| `+0x38` | 2 | `int16` | `textureId` | `SafeReadShortAsInt`; validated `0 <= id < textureCount` else `"ParseVBMFile: Invalid textureId: %d"` | confirmed |
| `+0x3a` | 2 | `int16` | `width` | `SafeReadShort` into `(short*)((int)puVar16 + 0x3a)`; used as `width*height` lightmap size | confirmed |
| `+0x3c` | 2 | `int16` | `height` | `SafeReadShort` into `puVar16 + 0xf` | confirmed |
| `+0x40` | 4 | `float` | `uv[0]` | `SafeReadFloat` `puVar16 + 0x10` | confirmed / open |
| `+0x44` | 4 | `float` | `uv[1]` | `SafeReadFloat` `puVar16 + 0x11` | confirmed / open |
| `+0x48` | 4 | `float` | `uv[2]` | `SafeReadFloat` `puVar16 + 0x12` | confirmed / open |
| `+0x4c` | 4 | `float` | `uv[3]` | `SafeReadFloat` `puVar16 + 0x13` | confirmed / open |
| `+0x50` | 4 | `float` | `f50` | `SafeReadFloat` `puVar16 + 0x14` | confirmed / open |
| `+0x54` | 4 | `LightmapBlob*` | `lightmap` | `puVar16[0x15]`, RLE-compressed in place (see below) | confirmed |
| `+0x58` | 4 | `void*` | `mipCache[0]` | zeroed by loader; `MungeTexture` allocates into `param_1 + 0x58 + mip*4` via `MM_TagMallocFromZone(DAT_006920c8, w*h, 0xd, &slot, "surfcache")` | confirmed |
| `+0x5c` | 4 | `void*` | `mipCache[1]` | ″ | confirmed |
| `+0x60` | 4 | `void*` | `mipCache[2]` | ″ | confirmed |
| `+0x64` | 4 | `void*` | `mipCache[3]` | ″ | confirmed |
| `+0x68` | 2 | `int16` | `dimCount` | `SafeReadShort` into `puVar16 + 0x1a`; **negative in file ⇒ dim colours present**, loader stores `abs()` | confirmed |
| `+0x6a` | 2 | — | — | upper half of `+0x68` dword | open |
| `+0x6c` | 4 | `VbmDimRef*` | `dims` | `puVar16[0x1b]`, `dimCount * 8` bytes, zeroed | confirmed |
| `+0x70` | 4 | `byte*` | `dimColors` | `puVar16[0x1c]`, `dimCount * vertexCount * 3` bytes; `0` when `dimCount` was not negative | confirmed |
| `+0x74` | 2 | `int16` | `mungePending` | not written by loader; `MungeTexture` tests and clears it (`*(short*)(param_1+0x74) = 0`) | probable |
| `+0x76` | 2 | — | — | | open |
| `+0x78` | 4 | `void*` | `owner` | `MungeTexture` compares `*(int*)(param_1+0x78)` against `DAT_006bc5d0` before calling `FUN_004a0d50` | probable |
| `+0x7c` | 1 | — | — | | open |
| `+0x7d` | 1 | `byte` | `expandedCount` | `*(char*)((int)puVar16 + 0x7d) = (char)iVar11 + 2` after fan triangulation | confirmed |
| `+0x7e` | 2 | — | — | | open |
| `+0x80` | 4 | `byte*` | `expandedIndices` | `puVar16[0x20]`, `expandedCount` bytes from the fan-order array `local_604` | confirmed |
| `+0x84` | 4 | `int32` | `zeroed` | `puVar16[0x21] = 0` | confirmed |

```c
typedef struct VbmFace {                    /* 0x88, stride 0x88 */
    int32_t     unknown_00;
    int32_t     flags;                      /* bit0x20 reverse-winding, 0x08 liquid,
                                               0x40000 no-lightmap */
    byte        unknown_08[24];
    VbmPlane   *plane;                      /* +0x20 */
    int16_t     vertexCount;                /* +0x24 */
    int16_t     unknown_26;
    VbmVertex **vertices;                   /* +0x28 */
    byte       *vertexColors;               /* +0x2c  3 bytes/vertex */
    byte       *triangleIndices;            /* +0x30  3 bytes/(n-2) */
    VbmTextureSystem *texSys;               /* +0x34 */
    int16_t     textureId;                  /* +0x38 */
    int16_t     width;                      /* +0x3a */
    int16_t     height;                     /* +0x3c */
    float       uv[4];                      /* +0x40 */
    float       f50;                        /* +0x50 */
    LightmapBlob *lightmap;                 /* +0x54 */
    void       *mipCache[4];                /* +0x58 surface-cache mips */
    int16_t     dimCount;                   /* +0x68 */
    int16_t     unknown_6a;
    VbmDimRef  *dims;                       /* +0x6c */
    byte       *dimColors;                  /* +0x70 */
    int16_t     mungePending;               /* +0x74 */
    int16_t     unknown_76;
    void       *owner;                      /* +0x78 */
    byte        unknown_7c;
    uint8_t     expandedCount;              /* +0x7d */
    byte        unknown_7e[2];
    byte       *expandedIndices;            /* +0x80 */
    int32_t     zeroed_84;                  /* +0x84 */
} VbmFace;
```

### `VbmFace.flags` bits observed

| bit | evidence | confidence |
| --- | --- | --- |
| `0x00000008` | set when `textureId` matches an entry of the liquid list `DAT_006bc5cc` (scanned `DAT_00691564` deep) — `"liquid"` | probable |
| `0x00000020` | `local_78c = (short *)(puVar16[1] & 0x20)`; when set, the computed triangle normal is multiplied by `-1.0` during fan triangulation ⇒ **reverse winding** | confirmed |
| `0x00000040` | `MungeTexture` tests `*(uint*)(face+4) & 0x40` in the draw path | probable |
| `0x00000100` | tested against `DAT_006b7e49` in the draw path (`0x418200` region) | probable |
| `0x00004000` | tested in the draw path alongside `0x40` | probable |
| `0x00040000` | set by the loader when `width*height == 0` **or** `flags & 0x0e != 0`; the whole lightmap read/RLE block is skipped when set ⇒ **no lightmap** | confirmed |

### `LightmapBlob` — variable, pointed to by `VbmFace.lightmap`

Built in `ParseVBMFile` (`0x493f00`, `vbm_staticMap` arena) and consumed by
`MungeTexture` (`0x4a05e0`). Encoder and decoder agree exactly, which is what pins this
layout:

| offset | size | type | name | evidence | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | `2*(height+1)` | `int16[]` | `rowOffset[height+1]` | encoder: `*local_78c = (short)pbVar14 - (short)local_72c` per row, then `local_72c[height] = (short)totalSize`. Decoder: `puVar5 = *(ushort**)(face+0x54)`, start `= *puVar5`, end `= puVar5[*(short*)(face+0x3c)]` | confirmed |
| after table | variable | `byte[]` | `rlePayload` | run-length stream, see below | confirmed |

RLE payload encoding (per row, from the encoder at `0x493f00` and the decoder at
`0x4a05e0`):

* literal run of 1: one byte `value` (`value < 0x80`), where `value = pixel >> 1`
* run of `n` (2 ≤ n ≤ 255): two bytes `(value | 0x80)`, `n`
* decoder: `if (b & 0x80) { v = b & 0x7f; n = p[1]; p += 2; } else { v = b; n = 1; p += 1; }`

Decoded values are then clamped (`>= 0x100 → 0xff`, `< DAT_006b61d0 → DAT_006b61d0`),
converted with `((0xff - v) & 0x3ffffff) >> 2) << 8`, delta-coded along a row, and
optionally dithered with `FUN_0043e510()` noise.

## `VbmBspNode` — runtime 0x5c (92 bytes), on-disk 22 shorts (44 bytes)

Runtime array zeroed first (`DAT_006b5d80 * 0x17` dwords). `puVar24` = node base,
`puVar16 = puVar24 + 2`.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 2 | `int16` | `childFront` | `SafeReadShort` into `puVar24` | confirmed |
| `+0x02` | 2 | `int16` | `childBack` | `SafeReadShort` into `(short*)((int)puVar16 - 6)` | confirmed |
| `+0x04` | 2 | `int16` | `planeNum` | `SafeReadShort` into `puVar16 - 1` | confirmed |
| `+0x06` | 2 | `int16` | `short_06` | `SafeReadShort` into `puVar16 - 2` | confirmed / open |
| `+0x08` | 2 | `int16` | `countA` | `SafeReadShort` into `puVar16`; `DAT_006919a4` tracks `max(countA + countB)` | confirmed / probable |
| `+0x0a` | 2 | `int16` | `countB` | `SafeReadShort` into `(short*)((int)puVar16 + 2)` | confirmed / probable |
| `+0x0c` | 2 | `int16` | `countC` | `SafeReadShort` into `puVar16 + 1` | confirmed / probable |
| `+0x0e` | 2 | `int16` | `countD` | `SafeReadShort` into `(short*)((int)puVar16 + 6)` | confirmed / probable |
| `+0x10` | 4 | — | — | zeroed, never written | open |
| `+0x14` | 4 | `float` | `mins.x` | `SafeReadShortAsFloat` → `puVar16[3]` | confirmed |
| `+0x18` | 4 | `float` | `mins.y` | → `puVar16[4]` | confirmed |
| `+0x1c` | 4 | `float` | `mins.z` | → `puVar16[5]` | confirmed |
| `+0x20` | 4 | `float` | `maxs.x` | → `puVar16[6]` | confirmed |
| `+0x24` | 4 | `float` | `maxs.y` | → `puVar16[7]` | confirmed |
| `+0x28` | 4 | `float` | `maxs.z` | → `puVar16[8]` | confirmed |
| `+0x2c` | 48 | — | — | zeroed, never written | open |

**On-disk vs runtime divergence:** the on-disk node is 22 shorts. Four shorts after
`+0x06` and four shorts after the bounding box are read into `local_764` /
`local_788..local_79c` and **discarded**. The six bounding-box shorts are widened to
floats. Any VBM writer must therefore emit 22 shorts per node even though 8 are ignored.

## `VbmWorldActor` — stride 0x1c (28 bytes), arena-carved

`0x1c` is a **stride inside the fixed 200000-byte `"vbm_wactors"` arena**, not a
`count*0x1c` allocation: `MM_TagMalloc(200000, 5, 0, "vbm_wactors")` is issued
when the arena has no room for `actorCount * 0x1c`, and the cursor advances
7 dwords per actor (`0x493f00`, `local_7ac += actorCount * -0x1c`).

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `int32` | `polyObjIndex` | `SafeReadInt` into node base | confirmed (presence) / hypothesis (name) |
| `+0x04` | 4 | `float` | `origin.x` | `SafeReadFloat` | confirmed |
| `+0x08` | 4 | `float` | `origin.y` | `SafeReadFloat` | confirmed |
| `+0x0c` | 4 | `float` | `origin.z` | `SafeReadFloat` | confirmed |
| `+0x10` | 4 | `int32` | `kvCount` | `SafeReadInt` into `puVar24`; drives the `vbm_kvLists` bump | confirmed |
| `+0x14` | 4 | `int32*` | `kvIndices` | `puVar16[3]`, `kvCount` dwords each `SafeReadInt` | confirmed |
| `+0x18` | 4 | — | — | zeroed, never written | open |

## `VbmPolyObj` — 0xec (236 bytes)

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 196 | — | — | zeroed / never written by loader | open |
| `+0xc4` | 4 | `int32` | `startFace` | `*puVar16` with `puVar16 = DAT_006b5dc8 + 0x31` dwords | confirmed |
| `+0xc8` | 4 | `int32` | `faceCount` | `puVar16[1]`; bounds check `startFace + faceCount <= DAT_006b5da0` else `"Bad polyentity face index"` | confirmed |
| `+0xcc` | 20 | — | — | | open |

Both fields are read with `SafeReadShortAsInt`, so the **on-disk** polyobj record is
`{int16 startFace; int16 faceCount; …}` even though the runtime fields are `int32`.

## `VbmDimmer` — 0x30 (48 bytes)

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `int32` | `startFace` | `SafeReadShortAsInt` → `*puVar16` | confirmed (presence) / probable (name) |
| `+0x04` | 4 | `int32` | `faceCount` | `SafeReadShortAsInt` → `puVar24[-1]` | confirmed (presence) / probable (name) |
| `+0x08` | 32 | `char[32]` | `name` | `FUN_004ad130(puVar24, 1, 0x20, f)` | confirmed |
| `+0x28` | 8 | — | — | never written | open |

## `VbmDimMapFace` — 0x4

Not a struct: an array of `VbmFace*`. Each on-disk entry is one `int16` face index;
`DAT_006b5d58[i] = DAT_006b5d5c + (short)idx * 0x22` (dwords ⇒ ×0x88). The loader then
scans that face's `dims` array (`face + 0x6c`, `face[0x1a]` entries, stride 8) for the
first entry whose first dword is `0` and claims it.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `VbmFace*` | `face` | `0x493f00`, dim-map loop | confirmed |

## `VbmDimRef` — 0x8 (element of `VbmFace.dims`)

Both dwords are written by the dim-map loop in `ParseVBMFile`; the loop first
scans the face's `dims` array for the first entry whose `+0x00` is `0`
(`if (*piVar21 == 0) local_798 = dims + iVar11*2`) and fills that slot.

| offset | size | type | name | evidence address | confidence |
| --- | --- | --- | --- | --- | --- |
| `+0x00` | 4 | `VbmDimmer*` | `dimmer` | `*local_798 = (uint)(DAT_006b5db0 + (short)local_77c * 0xc)` — a pointer into the `"vbm_dimmers"` array (stride `0xc` dwords = `0x30`). `0` before the slot is claimed = "free slot" | confirmed |
| `+0x04` | 4 | `void*` | `staticMap` | `local_798[1] = puVar24` where `puVar24 = MM_TagMalloc(width*height, 5, 0, "vbm_dimStaticMap")`, immediately `fread` with the per-dimmer lightmap blob | confirmed |

## Open questions

1. `VbmHeader.+0x06`, `+0x08`, `+0x30` — three unread dwords in a 0x68 header. Are they
   version-gated extras, or padding added by the exporter?
2. `VbmFace.+0x08..+0x1f` (24 bytes) and `+0x00` — zeroed by the loader and written
   later by the renderer. Which renderer pass owns them?
3. `VbmTextureSystem` semantics — six floats with no names. `+0x0c` is read by
   `FUN_00485610` during face setup; the other five are unaccounted for.
4. `VbmBspNode` — the eight discarded on-disk shorts. Confirm they are truly unused by
   checking whether any other function reads the same on-disk table (it is not kept).
5. `VbmFace.+0x68` is `dimCount` per the loader but `MungeTexture` uses
   `*(short*)(face + 0x68)` as a loop count for per-texel noise injection. Either the
   field is genuinely overloaded, or `MungeTexture` is reading a field the loader does
   not own. Needs a third consumer to disambiguate.
6. `VbmDimRef` — both fields are now evidenced as pointers written by the dim-map
   loop; what remains open is who *reads* them at render time (no consumer of
   `face->dims` has been extracted yet).
7. `VbmPlane.+0x14` — the loader only clears bit 0 of an uninitialised byte. Which
   later pass (if any) sets or reads the other bits of `+0x14..+0x17`?
