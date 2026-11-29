# VBM — Vampire Binary Map (runtime level format)

**Status:** `confirmed` for the writer layout (recovered tool source); `hypothesis` that TNP's shipped maps match this exact version until a shipped `.vbm`/map is parsed against it.
**Primary source:** `research/sources/rtsource/bspbin/bspbin.c` (BSPBIN, "(C) 1996 Raven Software" — `bspbin.c:1338`).
**Structure source:** `research/sources/rtsource/bspbin/vr_defs.h`.
**Pipeline:** `.ra3` → `.vbm` (`bspbin.c:1365-1366`, banner `bspbin.c:1338-1340`).

## `vbmheader_t` — 108 bytes (`bspbin.c:22-53`)

Written verbatim as the packed struct at offset 0 (`bspbin.c:1251-1260`). Magic `"VBM "` (note trailing space), major 10, minor 5 (`bspbin.c:17-18`, `1252-1257`).

| Off | Size | Field |
|----:|-----:|-------|
| 0  | 4  | `char nameId[4]` = `"VBM "` |
| 4  | 2  | `short majorVersion` = 10 |
| 6  | 2  | `short minorVersion` = 5 |
| 8  | 4  | `int fileSize` (incl. header) (`bspbin.c:1242`) |
| 12 | 4  | `int textureCount` |
| 16 | 4  | `int textureNameOffset` |
| 20 | 4  | `int kvCount` |
| 24 | 4  | `int kvOffset` |
| 28 | 4  | `int vertexCount` |
| 32 | 4  | `int vertexOffset` |
| 36 | 4  | `int planeCount` |
| 40 | 4  | `int planeOffset` |
| 44 | 4  | `int faceCount` (surfaces+faces+lightmaps) |
| 48 | 4  | `int lightMapOffset` |
| 52 | 4  | `int faceOffset` |
| 56 | 4  | `int textureSystemCount` |
| 60 | 4  | `int textureSystemOffset` |
| 64 | 4  | `int bspCount` |
| 68 | 4  | `int bspOffset` |
| 72 | 4  | `int actorCount` |
| 76 | 4  | `int actorOffset` |
| 80 | 4  | `int polyCount` |
| 84 | 4  | `int polyOffset` |
| 88 | 4  | `int dimmerCount` |
| 92 | 4  | `int dimmerOffset` |
| 96 | 4  | `int dimMapCount` |
| 100| 4  | `int dimMapOffset` |
| 104| 4  | `int collDataOffset` (v10.5; `-1` here, filled by `vbmcoll` in a 10.5→11 conversion — `bspbin.c:1258`) |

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
- **BSP nodes** (`bspbin.c:1129-1153`), per node: 12 × `short` (`posChild, negChild, plane, numFacesSubtree, front.first, front.num, back.first, back.num, agree.first, agree.num, disagree.first, disagree.num`) then 10 × float-as-short (`bbMin.xyz, bbMax.xyz, bsCenter.xyz, bsRadius`). `SafeWriteFloatAsShort` clamps to ±SHRT_MAX and `ceil`s (`bspbin.c:144-162`).
- **Actors** (`bspbin.c:1173-1184`): `int polyIndex, float origin.x/.y/.z, int kvCount, kvCount × int kvIndex`.
- **Polyentities** (`bspbin.c:1190-1194`): `short startFace, short faceCount`.
- **Dimmers** (`bspbin.c:1200-1205`): `short dimMapStart, short dimMapCount, char name[32]`.
- **DimMaps** (`bspbin.c:1210-1216`): `short faceIndex, short dimmerIndex, int lightMapOffset` (back-patched).
- **Lightmaps** (`bspbin.c:1220-1226`): per lightmap `samplesU*samplesV` bytes, offset back-patched into the face record.

## Runtime structures (`vr_defs.h`)

- `rvertex_t {float x,y,z}` (`vr_defs.h:16-21`); `colorrgb_t {byte r,g,b}` (`vr_defs.h:217-222`).
- `rmiptex_t {short width; short height; int texOfs[MAX_MIPS]}` — texture mip header (`vr_defs.h:104-109`).
- `texture_t`, `texture_system_t` (with 24-value `texture_system_orientation_t` enum `ts_xpyp..ts_znyn`, `vr_defs.h:121-167`), `rplane_t`, `light_map_t`, `rface_t`, `bsp_node_t`, `camera_t`, `polyentity_t`, `actor_t`, `dimmer_t`, `dimmap_t`, `model_t` (`vr_defs.h:111-351`).
- Renderer interface: `VR_Load`, `VR_RenderScene`, `VR_UserRenderFace`, `VR_CacheSurface` (`vr_defs.h:355-365`).

## Constants (`vr_defs.h`)

`KV_LEN`=32 (`:14`), `MAX_MIPS`=4 (`:24`), `STANDARD_WIDTH`=`STANDARD_HEIGHT`=64 (`:25-26`), `LIGHT_SPACING`=16 / `LIGHT_SPACING_SHIFT`=4 (`:27-28`), `FADE_TABLE_SIZE`=32 / `FADE_TABLE_SHIFT`=5 (`:29-30`).

Face flags `FF_*` (full set) at `vr_defs.h:34-65` — e.g. `FF_ISFLOOR`=0x1, `FF_TRANSLUCENT`=0x2, `FF_LIQUID`=0x8, `FF_DISAGREE`=0x20, `FF_POLYOBJ`=0x2000, `FF_ISWALL`=0x4000, `FF_NOLIGHTMAP`=0x40000, `FF_COLORZERO`=0x80000, `FF_REBUILD_MIP0..3`=0x10000000..0x80000000.

## Open questions

- Confirm shipped TNP maps are VBM 10.5 (or a later minor, e.g. 11 with `collDataOffset`). Parse the first 108 bytes of a shipped map from `unpacked/MAPS`.
- The runtime may store pointers where the writer stores indices ("ptr in the game" comments, `bspbin.c:60`, `66`, `72`); the on-disk form uses indices/offsets. Validate against the game's map loader in `tnp.exe`.
