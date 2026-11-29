# rtsource findings — recovered Raven/Vampire editor & tool sources

**Artifact:** `research/sources/rtsource/` (from `rtsource.zip`; see `research/notes/sources.md`).
**Provenance marker:** `.dsp` files carry SourceSafe project paths `$/RavenTools/<tool>` (e.g. `vpack/vpack.dsp:22`), confirming a shared "RavenTools" repository. Build target: Win32 console, MSVC 5/6 era (`vpack.dsp:2`, Format Version 5.00).
**Scope:** 58 files across `bsp`, `bspbin`, `facify`, `rcc-freeze`, `vpack`.

## What each tool is

| Tool | Role | Key files |
|---|---|---|
| `vpack` | Pack/unpack `.VPK` resource archives (v2.2, 1997) | `vpack/vpack.cpp` |
| `bsp` | Geometry → BSP tree → `.ra2` | `bsp/bsptool.h`, `bsp/model.cpp`, `bsp/TR_*.C/H`, `bsp/vect3.h`, `bsp/geomhelp.h` |
| `facify` | Radiosity/lightmap compile `.ra2` → `.ra3` | `facify/facify.h`, `facify/facify.cpp` |
| `bspbin` | `.ra3` → `.vbm` runtime map | `bspbin/bspbin.c`, `bspbin/vr_defs.h` |
| `rcc-freeze` | Raven C scripting compiler + pcode VM defs | `rcc-freeze/rccobj.h`, `CommonTypes.h`, `doc/rcc.txt`, `doc/rccobj.txt` |

## Confirmed formats (see `formats/`)

- **VPK** container + RLE compression → `formats/vpk.md`.
- **VBM** runtime map (header 108 B, magic `"VBM "`, v10.5) → `formats/vbm.md`.
- **TRI/.ra** textual interchange → `formats/tri-ra.md`.
- **RCC pcode** VM (opcodes, object format) → `formats/rcc-pcode.md`.

## Engine constants recovered (map to `tnp.exe`)

- Texture: `STANDARD_WIDTH/HEIGHT`=64, `MAX_MIPS`=4, mip header `rmiptex_t{short w,h; int texOfs[4]}` (`vr_defs.h:24-26,104-109`).
- Light: `LIGHT_SPACING`=16/`SHIFT`=4, `FADE_TABLE_SIZE`=32/`SHIFT`=5 (`vr_defs.h:27-30`); facify `TEXTURE_SIZE`=64, `LIGHT_SAMPLE_SPACINGW`=16.0, `KERNEL_SIZE`=7 (`facify.h:1-15`).
- Face flags `FF_*` full 32-bit set (`vr_defs.h:34-65`).
- Texture-system orientations: 24-value enum `ts_xpyp..ts_znyn` (`vr_defs.h:121-152`, duplicated `facify.h:75-106`).
- `KV_LEN`=32 (`vr_defs.h:14`).

## Subsystem → source mapping (for binary correlation)

- **Level loading:** `bspbin.c` `VR_Load`/`ReadBsp` (`bspbin.c:522-838`) defines the `.vbm`/`.ra3` entity model: world entity `classname "bsp-faces-light"` version 3, plus `actor`/`polyentity` entities.
- **BSP/geometry:** `bsp_node_t` (`vr_defs.h:246-260`), BSP build in `bsptool.h` `Model::DoBsp/DoBspRecur/SplitTri` (`bsptool.h:211-215`).
- **Texture/VPK loading:** `texture_t`/`rmiptex_t` (`vr_defs.h:104-119`), VPK index (`formats/vpk.md`).
- **Entity/model/actor:** `actor_t`, `polyentity_t` (`vr_defs.h:272-284`), `CreateActor`/`CreatePolyobj` (`bspbin.c:846-935`).
- **Lighting:** `facify.h` `Light` (omni/rect/spot: `Omni, Rect, Color, Intensity, Hotspot, Falloff, AttenuationStart/End`), `Lixel`, `LightMap`, `Dimmer` (`facify.h:159-304`).
- **Scripting/AI:** RCC pcode (`formats/rcc-pcode.md`).
- **Math:** `Vect3` (`bsp/vect3.h`), plane/triangle helpers (`bsp/geomhelp.h`: `PointInTriangle`, `SegIntersectsPlane`, `GetTextureSystem`, `GetLightMapOrigin`, LU/BackSub).

## Naming conventions recovered

Raven `SYS_`/`M_`/`TR_`/`VR_`/`MS_` prefixes; `SafeMalloc`/`SafeWrite`/`M_SafeRead` wrappers; `strlwr`/`strupr` case handling; `classname` keyvalue as entity discriminator (Quake-influenced).

## Caveats (PROJECT-SPEC §0.4)

These are **editor/tool** sources, not the game engine. Every correspondence to `tnp.exe` is a `hypothesis` until validated against the binary or runtime. The `.vbm`/`.VPK` on-disk formats are the strongest link (the game must read what these tools write); runtime struct layouts (which use pointers) differ from the on-disk index/offset form.
