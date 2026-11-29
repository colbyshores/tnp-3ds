# VBM — Vampire Binary Map (runtime level format)

**Status:** `confirmed` for the writer layout (recovered tool source); `hypothesis` that TNP's shipped maps match this exact version until a shipped `.vbm`/map is parsed against it.
**Primary source:** `research/sources/rtsource/bspbin/bspbin.c` (BSPBIN, "(C) 1996 Raven Software" — `bspbin.c:1338`).
**Structure source:** `research/sources/rtsource/bspbin/vr_defs.h`.
**Pipeline:** `.ra3` → `.vbm` (`bspbin.c:1365-1366`, banner `bspbin.c:1338-1340`).

> **2026-11-29 loader-validation update:** the header field order/meaning, the face-record size formula, `bspOffset` semantics and the lightmap/dim-lightmap access path are now **`confirmed`** against the retail loader `ParseVBMFile` @ `0x493f00` in `research/bin/tnp_z_extract/tnp.exe` — see `research/notes/analysis/loader-validation.md` §1. Two refinements: the loader reads only **104** header bytes (not 108) and never uses `lightMapOffset` (+48). What remains `hypothesis` is only the shipped *minor* version — the loader validates `major==10` and does not read `minorVersion` at all.

## `vbmheader_t` — 108 bytes (`bspbin.c:22-53`)

> **2026-11-29 correction — the *runtime* header read is 104 bytes, not 108** (`ParseVBMFile` @ `0x493f00`; `loader-validation.md` §1.1). The loader consumes the header with a single `fread` of `0x68` = **104** bytes (`SafeRead(&local_710, 0x68, 1, f)`), so `collDataOffset` (+104) is **outside** what the loader reads and is never consumed — the runtime header struct is 104 B even though the writer emits 108 B. The 108-byte *on-disk* size above is unchanged (it is what `bspbin.c` writes); only the reader-side claim is corrected.
>
> Evidence that the rest of the table is right: every count field drives a matching allocation stride and every offset field is used as a seek target (`field + base`, where `base` is the stream offset at which the VBM blob begins, as returned by `VPK_LookupFile`), and the field order matches this table exactly. Magic `"VBM "` is compared byte-by-byte and `majorVersion` is checked `== 10`. `fileSize` (+8) is **not referenced** by the loader.

Written verbatim as the packed struct at offset 0 (`bspbin.c:1251-1260`). Magic `"VBM "` (note trailing space), major 10, minor 5 (`bspbin.c:17-18`, `1252-1257`).

| Off | Size | Field |
|----:|-----:|-------|
| 0  | 4  | `char nameId[4]` = `"VBM "` |
| 4  | 2  | `short majorVersion` = 10 |
| 6  | 2  | `short minorVersion` = 5 — **not read by the loader** (2026-11-29: `ParseVBMFile` `0x493f00` validates only `major==10`; `loader-validation.md` §1.1) |
| 8  | 4  | `int fileSize` (incl. header) (`bspbin.c:1242`) — **not referenced** by the loader (2026-11-29) |
| 12 | 4  | `int textureCount` |
| 16 | 4  | `int textureNameOffset` |
| 20 | 4  | `int kvCount` |
| 24 | 4  | `int kvOffset` |
| 28 | 4  | `int vertexCount` |
| 32 | 4  | `int vertexOffset` |
| 36 | 4  | `int planeCount` |
| 40 | 4  | `int planeOffset` |
| 44 | 4  | `int faceCount` (surfaces+faces+lightmaps) |
| 48 | 4  | `int lightMapOffset` — **unused by the loader** (2026-11-29, see correction below; `loader-validation.md` §1.4) |
| 52 | 4  | `int faceOffset` |
| 56 | 4  | `int textureSystemCount` |
| 60 | 4  | `int textureSystemOffset` |
| 64 | 4  | `int bspCount` |
| 68 | 4  | `int bspOffset` — **confirmed** as the BSP-node array seek target; `bspCount` nodes follow (2026-11-29, `loader-validation.md` §1.3) |
| 72 | 4  | `int actorCount` |
| 76 | 4  | `int actorOffset` |
| 80 | 4  | `int polyCount` |
| 84 | 4  | `int polyOffset` |
| 88 | 4  | `int dimmerCount` |
| 92 | 4  | `int dimmerOffset` |
| 96 | 4  | `int dimMapCount` |
| 100| 4  | `int dimMapOffset` |
| 104| 4  | `int collDataOffset` (v10.5; `-1` here, filled by `vbmcoll` in a 10.5→11 conversion — `bspbin.c:1258`) — **not read by the loader**: the header `fread` stops at 104 B, so this field lies past the bytes `ParseVBMFile` consumes (2026-11-29) |

> **2026-11-29 correction — `lightMapOffset` (+48) is dead in the loader** (`ParseVBMFile` @ `0x493f00`; `loader-validation.md` §1.4). Lightmap texels are reached **only** through the per-face back-patched `lightmapFileOffset` (face field 11 below): the loader saves `ftell` (`FUN_004af200`), seeks to `lightmapFileOffset + base`, reads `samplesU·samplesV` raw bytes, run-length-compresses them into a runtime "static map", then seeks back to the saved position. Dim-lightmaps are read the same way from the **per-dimMap `lightMapOffset`** (dimMap record field 3 below): the loader seeks there and reads `samplesU·samplesV` bytes (the referenced face's lightmap size), then halves every byte (`>>1`). Lightmap placement is therefore entirely via back-pointers, not the header section offset. The header field is still *written* by `bspbin.c`, so the on-disk layout above stands; only its role at load time is corrected.

## Section record layouts (from `OutputModel`, `bspbin.c:973-1265`)

- **Texture names** (`bspbin.c:1009-1015`): `textureCount × char[32]` (`TEXTURENAME_LEN`=32, `bspbin.c:15`).
- **Key/value pairs** (`bspbin.c:1018-1025`): `kvCount × (char[KV_LEN] key, char[KV_LEN] value)`, `KV_LEN`=32 (`vr_defs.h:14`).
- **Vertices** (`bspbin.c:1028-1036`): `vertexCount × (float x,y,z)`.
- **Planes** (`bspbin.c:1039-1048`): `planeCount × (float nx,ny,nz,dist)`.
- **Texture systems** (`bspbin.c:1051-1062`): `textureSystemCount × (float m.x,m.y,m.z, n.x,n.y,n.z)` (6 floats; the `p` origin and orientation are not emitted here).
- **Faces** (variable-length, `bspbin.c:1079-1123`), per face:
  1. `short plane`
  2. `int flags` (FF_* bits; `FF_DISAGREE`/`FF_ISFLOOR` set here, `bspbin.c:1083-1095`)
  3. `short textureSystem`
  4. `short nVertices`
  5. `nVertices × short` vertex indices
  6. `nVertices × colorrgb_t` (3 bytes each) vertex colors
  7. `short -nDimmers` (negative count)
  8. `nVertices*nDimmers × colorrgb_t` dim vertex colors
  9. `short lightMap.texture`, `short samplesU`, `short samplesV`
  10. `float originU, originV, surfaceOrigin.x, .y, .z`
  11. `int lightmapFileOffset` (back-patched, `bspbin.c:1121-1122`, `1245-1249`)

      > **2026-11-29 correction — the variable-length face-record size is now `confirmed` by the loader**, not only by byte-exact tiling of shipped data (`validation.md` §2.2). Fixed part = 2+4+2+2 + 2 + 2+2+2 + 20 + 4 = **42** B; variable part = 2·nV + 3·nV + 3·nV·nD; total **`42 + 5·nV + 3·nV·nD`**. Evidence: `ParseVBMFile` @ `0x493f00` reads the fields in exactly this order — `SafeReadShortAsInt` (plane) → `SafeReadInt` (flags) → `SafeReadShortAsInt` (textureSystem) → `SafeReadShort` (nVertices) → nV×`SafeReadShortAsInt` (vertex indices) → nV×`SafeReadColor` → `SafeReadShort` (`-nDimmers`) → nV·nD×`SafeReadColor` → `SafeReadShortAsInt` (lightMap.texture, validated `< textureCount`) → `SafeReadShort`×2 (samplesU/V) → 5×`SafeReadFloat` → `SafeReadInt` (lightmapFileOffset). The `-nDimmers` sign convention (negative count, negated into the runtime field at face+`0x68`) and the dim-color size `nDimmers·nVertices·3` are confirmed the same way.

- **BSP nodes** (`bspbin.c:1129-1153`), per node: 12 × `short` (`posChild, negChild, plane, numFacesSubtree, front.first, front.num, back.first, back.num, agree.first, agree.num, disagree.first, disagree.num`) then 10 × float-as-short (`bbMin.xyz, bbMax.xyz, bsCenter.xyz, bsRadius`). `SafeWriteFloatAsShort` clamps to ±SHRT_MAX and `ceil`s (`bspbin.c:144-162`).
  > **2026-11-29 confirmed at the loader** (`ParseVBMFile` @ `0x493f00`, `loader-validation.md` §1.3): `bspOffset` (+68) is the seek target for this array and `bspCount` (+64) nodes follow; each node is read as 12 shorts then 10 `SafeReadShortAsFloat` = **44 on-disk bytes**, expanded into a **92-byte (0x5c)** runtime node (the loader computes per-node bounding boxes into the runtime tail).
- **Actors** (`bspbin.c:1173-1184`): `int polyIndex, float origin.x/.y/.z, int kvCount, kvCount × int kvIndex`.
- **Polyentities** (`bspbin.c:1190-1194`): `short startFace, short faceCount`.
- **Dimmers** (`bspbin.c:1200-1205`): `short dimMapStart, short dimMapCount, char name[32]`.
- **DimMaps** (`bspbin.c:1210-1216`): `short faceIndex, short dimmerIndex, int lightMapOffset` (back-patched). Confirmed at the loader (2026-11-29): each record is read as `short faceIndex, short dimmerIndex, int lightMapOffset`; the loader seeks to that offset, reads `samplesU·samplesV` bytes and halves every byte (`>>1`) to build the dim-lightmap — this is the *only* path by which dim-lightmaps are reached.
- **Lightmaps** (`bspbin.c:1220-1226`): per lightmap `samplesU*samplesV` bytes, offset back-patched into the face record. Confirmed at the loader (2026-11-29): the per-face `lightmapFileOffset` is the seek key; the raw texels are then run-length-compressed into a runtime "static map" (see the `lightMapOffset` correction above).

## Runtime structures (`vr_defs.h`)

- `rvertex_t {float x,y,z}` (`vr_defs.h:16-21`); `colorrgb_t {byte r,g,b}` (`vr_defs.h:217-222`).
- `rmiptex_t {short width; short height; int texOfs[MAX_MIPS]}` — texture mip header (`vr_defs.h:104-109`).
- `texture_t`, `texture_system_t` (with 24-value `texture_system_orientation_t` enum `ts_xpyp..ts_znyn`, `vr_defs.h:121-167`), `rplane_t`, `light_map_t`, `rface_t`, `bsp_node_t`, `camera_t`, `polyentity_t`, `actor_t`, `dimmer_t`, `dimmap_t`, `model_t` (`vr_defs.h:111-351`).
- Renderer interface: `VR_Load`, `VR_RenderScene`, `VR_UserRenderFace`, `VR_CacheSurface` (`vr_defs.h:355-365`).

### Resolved runtime struct sizes — 2026-11-29 loader validation

**`confirmed`** — measured from the allocation strides in `ParseVBMFile` @ `0x493f00` (`loader-validation.md` §1.5). This closes the "ptr in the game" open question below: the runtime **does** store pointers where the writer stored indices (plane / texsys / vertex arrays are pointer-ized at load, exactly as `bspbin.c:60`, `66`, `72` hinted).

| struct | on-disk | runtime (alloc stride) |
|---|--:|--:|
| `rplane_t` | 16 (4 float) | 24 (0x18) |
| `texture_system_t` | 24 (6 float) | 28 (0x1c) |
| `rface_t` | variable | 136 (0x88) |
| `bsp_node_t` | 44 | 92 (0x5c) |
| `actor_t` | 20 + 4·kv | 28 (0x1c) |
| `polyentity_t` | 4 | 236 (0xec) |
| `dimmer_t` | 36 | 48 (0x30) |

Runtime face-field evidence (from the same read): plane pointer at face+`0x20` (`planes + idx·6` words), flags `+0x04`, texsys pointer `+0x34` (`texsys + idx·7` words), nVertices `+0x24`, vertex-pointer array `+0x28`, vertex colors `+0x2c`, nDimmers `+0x68`, dim colors `+0x70`, lightMap texture `+0x38`, samplesU `+0x3a`, samplesV `+0x3c`, origin/surfaceOrigin floats `+0x40..0x50`.

## Constants (`vr_defs.h`)

`KV_LEN`=32 (`:14`), `MAX_MIPS`=4 (`:24`), `STANDARD_WIDTH`=`STANDARD_HEIGHT`=64 (`:25-26`), `LIGHT_SPACING`=16 / `LIGHT_SPACING_SHIFT`=4 (`:27-28`), `FADE_TABLE_SIZE`=32 / `FADE_TABLE_SHIFT`=5 (`:29-30`).

Face flags `FF_*` (full set) at `vr_defs.h:34-65` — e.g. `FF_ISFLOOR`=0x1, `FF_TRANSLUCENT`=0x2, `FF_LIQUID`=0x8, `FF_DISAGREE`=0x20, `FF_POLYOBJ`=0x2000, `FF_ISWALL`=0x4000, `FF_NOLIGHTMAP`=0x40000, `FF_COLORZERO`=0x80000, `FF_REBUILD_MIP0..3`=0x10000000..0x80000000.

## Open questions

- Confirm shipped TNP maps are VBM 10.5 (or a later minor, e.g. 11 with `collDataOffset`). Parse the first 108 bytes of a shipped map from `unpacked/MAPS`.
  > **2026-11-29 — narrowed, still open.** The loader confirms the *layout* and requires `majorVersion == 10`, but it never reads `minorVersion` (`ParseVBMFile` @ `0x493f00`), so the binary cannot settle the minor-version question. It also never reads `collDataOffset`, so a shipped map's value there (`-1` vs a real offset) must be established from the data, not the loader. Raise confidence by dumping the header of a shipped map from `unpacked/MAPS`.
- ~~The runtime may store pointers where the writer stores indices ("ptr in the game" comments, `bspbin.c:60`, `66`, `72`); the on-disk form uses indices/offsets. Validate against the game's map loader in `tnp.exe`.~~ **RESOLVED 2026-11-29 — `confirmed`:** validated against `ParseVBMFile` @ `0x493f00`; the runtime pointer-izes plane/texsys/vertex arrays. See "Resolved runtime struct sizes" above and `loader-validation.md` §1.5.
