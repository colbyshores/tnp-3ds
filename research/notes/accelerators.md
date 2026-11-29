# Binary-reconstruction accelerators

Concrete, citation-backed levers that speed up `tnp.exe` analysis. Canonical target: `research/bin/tnp_z_extract/tnp.exe`, SHA-256 `1b67aba5…af92b`, ImageBase `0x400000`.

## 1. Anchor points already located in the binary

| Anchor | Address | Evidence |
|---|---|---|
| `main()` | `0x4B0920` | recomp `global_aliases.sci:1` |
| Video-mode chooser | `0x444021..0x44405F` | recomp `WinApi-game-impl.c:77-92` |
| CRT `acos`/`asin` loaders | `0x4AE780` / `0x4AED8D` | recomp `instruction_flags.sci:4` |
| Bot sight-test caller | `0x4AF60C` | recomp `instruction_flags.sci:5` |
| 9 switch/vtable dispatch sites | `0x4ADAAD,0x4ADAB4,0x4ADC22,0x4ADC3D,0x4B13ED,0x4B13F4,0x4B1562,0x4B157D,0x444021` | recomp `instruction_replacements.sci` |

## 2. Function-start seed list

`recomp/.../llasm/fixup_interpret_as_code.sci` = 1295 code-region starts with leading bytes. Feed directly to retrokit as candidate function entries; `prev=90` flags padding-preceded starts.

## 3. Byte-pattern (AOB) signatures to find subsystems

- **VPK reader:** search for the header checks — `0x1A` at +34, `"VPK"` at +35, `versionMajor==1` at +38, and `packDirLen/64` division (index stride 64). See `formats/vpk.md`.
- **VBM/map loader:** search for `"VBM "` (0x56 0x42 0x4D 0x20) and major==10/minor==5 short compares (`formats/vbm.md`).
- **pcode interpreter:** search for `"RCC-OBJ"` magic and a dispatch table of `PCODE_INSTRUCTION_COUNT` entries (`formats/rcc-pcode.md`).
- **RLE decompressor:** the `0x97` terminator + `sentinel<<5` decode (`vpack.cpp:865-912`) is a distinctive loop.
- **WAV playback:** `"WAVEfmt"`/`"RIFF"` handling in the sound loader.

## 4. Import-driven naming

`import_args.tsv` (166 imports) tells which subsystems exist and their call signatures. Cross-reference each import's call sites to name the enclosing functions (DirectSound/DirectDraw/DirectInput/DirectPlay/winmm-MIDI/AVI/ws2_32). `WinApi-game.h` gives exact arg counts for the game-specific shims.

## 5. Constants to match against immediates

`STANDARD_WIDTH/HEIGHT`=64, `MAX_MIPS`=4, `LIGHT_SPACING`=16, `KV_LEN`=32, `TEXTURENAME_LEN`=32, `VPK MAXNAME`=55, `VBM header size`=108, `packindex stride`=64 (`vr_defs.h`, `vpack.cpp`, `bspbin.c`). These appear as immediates/strides in the binary and confirm subsystem identity.

## 6. Format specs ready to implement

`formats/vpk.md`, `formats/vbm.md`, `formats/tri-ra.md`, `formats/rcc-pcode.md` — each fully cited to recovered source, ready to drive parsers and to seed retrokit type definitions (as **candidates**, per PROJECT-SPEC §1.5 step 4).

## 7. Methodology accelerators (game-decomp-compendium)

The compendium has **no** TNP/Vampire/Raven-specific entries (verified: catalog/graph grep returns nothing). Reusable generic guidance only:
- `skills/re-binary-recon` — MSVC RTTI class/vtable recovery, string-to-function pivots, AOB signatures (matches an MSVC PE32 target).
- `skills/engine-reimplementation` — approach selection: TNP-recomp is **static recompilation** (runs original code + reimplemented Win32/DX runtime), distinct from clean-room reimplementation; the 3DS plan is closer to clean-room reading the user's `.vbm`/`.VPK` data.
- Evidence-level discipline (guessed < inferred < documented < static < verified) aligns with PROJECT-SPEC §0.4.

## 8. Suggested first decompile targets (subsystems blocking the 3DS plan)

1. VPK open/read/decompress (resource loading) — anchor on `"VPK"`/`0x97`.
2. VBM/map load (level loading) — anchor on `"VBM "`.
3. Face/BSP render traversal (`VR_RenderScene`/`VR_CacheSurface` analog) — anchor on `FF_*` flag tests and mip stride.
4. pcode VM dispatch (AI/scripting) — anchor on `"RCC-OBJ"`.
5. Sound loader (RIFF/WAV) + MIDI (`midiStream*`) — anchor on imports.
