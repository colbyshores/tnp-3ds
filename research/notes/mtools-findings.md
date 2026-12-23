# `research/sources/mtools/` — recovered Raven/Microsoft toolchain findings

Scope: the 16 files in `research/sources/mtools/` plus `research/sources/vpkview_extracted/`.
Evidence standard: PROJECT-SPEC §0.4. Every claim carries evidence + confidence.
Companion notes: `toolchain.md`, `rtsource-findings.md`, `formats/vpack-writer.md`,
`formats/tri-ra.md`, `formats/vbm.md`, `formats/sfd.md`, `mtools-TOOLS.DOC.extract.txt`.

---

## 0. Headline result

`mtools/` is **not** a Take No Prisoners-specific toolset. It is the **shared Raven
`rtools` / `ravtools` tree as used on *MageSlayer***, and it contains the complete
offline asset-authoring pipeline that produced the shipped TNP archives:

```
3ds Max ──VMDEXP.DLE──▶ .ra1 ──BSP.EXE──▶ .ra2 ──FACIFY.EXE──▶ .ra3 + .rb3
                                                                    │
                                                              BSPBIN.EXE
                                                                    ▼
                                                                  .VBM ─▶ VPACK.EXE ─▶ *.VPK
Autodesk Animator Pro ──MIPGEN.POC──▶ .TEX ─┐
Autodesk Animator Pro ──SPRCLIP.POC─▶ .SFD ─┤
  (raw PCM)             ──────────────▶ .WAV ─┘
Autodesk Animator .flc  ──(sprite frames)
MIDI (.mid)             ──MID2STRM.EXE──▶ .MDS
3ds Max / VAMPED.DLU    ──▶ .ra1 entities ──▶ RCC services (.RPC)
```

Confidence: **confirmed** — the chain is asserted by two checked-in driver scripts
(`FASTNC.BAT`, `FINAL.BAT`, quoted verbatim in §2.4), corroborated by `TOOLS.DOC`,
by the recovered `rtsource/` sources, and by byte-level validation of the produced
files (`formats/validation.md`).

---

## 1. Inventory and provenance

| File | Kind | PE / build facts | Identity | Confidence |
|---|---|---|---|---|
| `BSP.EXE` | x86 EXE | ts `871392609` = **1997-08-12 13:30:09 UTC**, linker 4.20, 5 sections, 183 808 B | Raven **BSP v2.0** `.ra1`→`.ra2` BSP + geometry. PDB `C:\rtools\bsp\…` | confirmed |
| `FACIFY.EXE` | x86 EXE | ts `871318801` = **1997-08-11 17:00:01 UTC**, linker 4.20, 5 sections, 212 480 B | Raven **FACIFY v1.1** `.ra2`→`.ra3`+`.rb3` lighting/facing | confirmed |
| `BSPBIN.EXE` | x86 EXE | ts `871318569` = **1997-08-11 16:56:09 UTC**, linker 4.20, 5 sections, 143 872 B | Raven **BSPBIN** `.ra3`+`.rb3`→`.VBM` | confirmed |
| `VPACK.EXE` | x86 EXE | ts `875231552` = **1997-09-25 23:52:32 UTC**, linker 5.2, 4 sections, 79 872 B | Raven **VPACK v2.2** packer. PDB `D:\projects\ravtools\vpack\Release\vpack.pdb`; banner `Version 2.2 (c) 1997 Raven Software Corp.` | confirmed |
| `VMDEXP.DLE` | x86 **DLL** | ts `875540535` = **1997-09-29 13:42:15 UTC**, linker 4.20, 37 888 B | **3ds Max MAXScript/DLE export plugin**, PDB `C:\maxsdk\samples\Vamped\vmdexp.cpp`. Writes `.ra1` (and legacy `.SPC`/`.HTR`) | confirmed |
| `VAMPED.DLU` | x86 **DLL** | ts `872376987` = **1997-08-23 22:56:27 UTC**, linker 5.2, 310 272 B | **VampEd v1.5** — 3ds Max services/mapper utility DLL. PDB `C:\maxsdk\samples\VAMPED\Mapmod.cpp`, strings `MAPMOD`, `Mapper`, `services.txt` | confirmed |
| `MNUGEN.EXE` | x86 EXE | ts `870214038` = **1997-07-29 22:07:18 UTC**, linker 5.0, 106 496 B | Raven **MNUGEN v1.2 (1997)**, `.mtx` → `.mnu` (menu/game-text compiler). PDB `C:\mageslay\rtools\mnugen\Debug\mnugen.pdb` | probable (name/purpose from strings only; no source) |
| `MID2STRM.EXE` | x86 EXE | ts `841237287` = **1996-08-28 13:01:27 UTC**, linker 3.10, 26 112 B | **Microsoft** "Midi to Stream Conversion Utility" (1995). Usage `mid2strm [-c] infile outfile`; `-c` = "No-stream-id compression" | confirmed |
| `MIPGEN.POC` | Autodesk Animator Pro **source script** (not a binary) | 12 781 B, plain text | Texture/`.TEX` mip generator. `DEFAULT_PATH ("i:\\gt\\mageslay\\textest\\mage\\textures\\default.tex")` at line 26 | confirmed |
| `SPRCLIP.POC` | Autodesk Animator Pro **source script** (not a binary) | 9 704 B, plain text | Sprite/`.SFD` slicer from `.FLC`/`.CEL` animations | confirmed |
| `TOOLS.DOC` | WordPad/RTF doc | 17 408 B | Raven tool manual; extracted text in `mtools-TOOLS.DOC.extract.txt` | confirmed |
| `FASTNC.BAT` | batch | 112 B, **CRLF** line endings | fast map-compile driver (see §2.4) | confirmed |
| `FINAL.BAT` | batch | 148 B | shipping map-compile driver (see §2.4) | confirmed |
| `DEMO1.RA1` | `.ra1` sample | 1 275 245 B, ASCII | Reference level exported by `VMDEXP.DLE` — see §3 | confirmed |
| `DEMO1.VBM` | `.VBM` sample | 1 644 390 B | Same level after the full chain — see §4 | confirmed |
| `VPKView.exe` (+ `vpkview.txt`, `SETUP.INI`) | x86 EXE | ts `1980638065` = **2032-10-06 — UNRELIABLE**, linker 2.25, 8 sections, 365 568 B | **VPKView v1.0**, third-party Borland/Embarcadero (VCL) viewer for MageSlayer. `SETUP.INI` → Borland C++ 5.0 | probable |

Notes on the table:
- **PE timestamps vs filesystem timestamps.** All timestamps above are the
  `TimeDateStamp` field at PE file-header offset +8 (file offset
  `e_lfanew+8`), *not* filesystem mtimes. They are internally consistent
  (all 1996–1997 except VPKView) so they are treated as build dates.
- `VPKView.exe`'s timestamp is in the future and is **discarded as unreliable**;
  linker 2.25 is inconsistent with a 1997 Borland binary, which suggests the field
  was never set by its linker.
- Linker-version → compiler mapping is **hypothesis** (not re-derived here):
  4.20 ≈ Visual C++ 4.2/5 era, 5.0 ≈ VC5, 5.2 ≈ VC5.x/VC6-pre, 3.10 ≈ VC2/3.
  BSP/FACIFY/BSPBIN share linker 4.20; VAMPED/VPACK share 5.2 — i.e. two distinct
  build environments inside one tool tree.
- `MIPGEN.POC` and `SPRCLIP.POC` are **Autodesk Animator Pro source scripts**
  (`.POC` = Animator Pro's programmable-object source), *not* compiled plugins.
  `research/notes/sources.md` describes them as "Autodesk Animator plugins"; that
  wording should be read as "Animator Pro extensions, source form".

### 1.1 Build-session clustering

`BSPBIN.EXE` (16:56:09) and `FACIFY.EXE` (17:00:01) were linked **4 minutes apart**
on 1997-08-11, and `BSP.EXE` the next day — consistent with one scripted build of
the `rtools` tree. `VMDEXP.DLE` (1997-09-29) is the newest artifact; `VPACK.EXE`
(1997-09-25) is second newest.

---

## 2. The map pipeline, tool by tool

### 2.1 `VMDEXP.DLE` — 3ds Max → `.ra1`

Evidence: strings `maxexport`, `numpoly`, `xDelta`, `yDelta`, `zDelta`, `"world"`,
`"polyentity"`, `"actortype"`, `vertices`, `vertices %u`, `smoothing_group`,
`emmisive`, plus legacy export paths `SPC`, `Exporting SPC file`,
`Raven SPC Data File`, `Hexen Triangle Data File`, `Hexen Triangles`, `HTR`,
`%03d.htr`, `Spectre`, `unknownactor`.

- The `.ra1` header entity emitted for `DEMO1.RA1` is
  `classname "maxexport"`, `version "3"`, `numpoly "803"`, `xDelta/yDelta/zDelta`
  — byte-for-byte the grammar `BSP.EXE` requires at
  `research/sources/rtsource/bsp/model.cpp:1713-1731` (rejects anything whose
  `classname != "maxexport"` or `version != "3"`).
- The misspelled key `emmisive` appears **both** in `VMDEXP.DLE`'s string table and
  as a column name in `DEMO1.RA1`'s `faces` table. This is a decisive producer→
  artifact fingerprint: **`DEMO1.RA1` was written by `VMDEXP.DLE`.** Confidence: confirmed.
- **Lineage signal:** the same plugin also exports `.SPC`/`.HTR` (`Hexen Triangle
  Data File`, `Spectre`). `VMDEXP.DLE` is therefore the surviving bridge between the
  *Hexen/Spectre* triangle container and the *Vampire* `.ra` container. See
  `lineage-findings.md` §5.

### 2.2 `BSP.EXE` — `.ra1` → `.ra2`

- Version banner **BSP v2.0**; PDB paths under `C:\rtools\bsp\`.
- Source `research/sources/rtsource/bsp/bsptool.cpp:70-140` (usage/options) and
  `bsp/model.cpp:2425-2620` (`.ra2` writer). The writer stamps
  `TR_EntityAddKeyValue(tri,"version","3")` at `bsp/model.cpp:2428`, i.e. `.ra2`
  keeps `version "3"`.
- `.ra2` table set written by `model.cpp:2425-2620`: `textures`, `vertices`,
  `planes`, `triangles`, `BspNodes` — i.e. the `.ra1` polygon-soup has been turned
  into a **BSP node tree with shared planes/vertices and a texture table**.
- Empirical: `DEMO1.RA1` (1 275 245 B, ASCII) → `DEMO1.VBM` (1 644 390 B, binary).

### 2.3 `FACIFY.EXE` — `.ra2` → `.ra3` + `.rb3`

- Version banner **FACIFY v1.1**; source `research/sources/rtsource/facify/facify.cpp`.
- Options parsed at `facify.cpp:4557-4640`: `-i` interpolate face normals,
  `-c` "Casting shadows off back faces" (`facify.cpp:4619-4623`), `-l`/`-L`
  max light samples (near/far), `-s` smooth, `-o` overbright, `-m` meat,
  `-f` light multiplier (corrected 2026-12-23; `facify.cpp:4604`, this note said `-x`). Default `MAX_LIGHT_SAMPLES (1000)`
  (`facify/facify.h:13`).
- Output tables: `textures`, `world_vertices`, `vertices`, `planes`,
  `texture_systems`, `BspNodes`, plus lightmap tables.
- **Sidecar mechanism (confirmed).** `TR_FilenameToBinary`
  (`bspbin/TR_WRITE.C:391-404`) maps a `.raX` path to its `.rbX` sidecar;
  `TR_OpenBinaryTableWrite` / `TR_AddBinaryData` / `TR_CloseBinaryTable`
  (`TR_WRITE.C:406-495`) emit, inside the ASCII `.ra3`, a table named
  `!<binaryfilename>` whose columns are `index`, `start`, `length`, while the bytes
  themselves are appended contiguously to the `.rb3`. This is the mechanism that
  keeps lightmap/vertex-colour bulk out of the ASCII stream.
- `.ra3` header entity is `classname "bsp-faces-light"`, `version "3"` — required by
  `bspbin.c:789-796`, which hard-quits `"VR_Load: old ra3 file %s rerun facify"`
  if `version != 3`.

### 2.4 The driver scripts — **new, decisive evidence**

`research/sources/mtools/FASTNC.BAT` (CRLF, verbatim):

```bat
..\rtools\bsp %1
if NOT errorlevel 1 ..\rtools\facify -l768 -L768 %1
if NOT errorlevel 1 ..\rtools\bspbin %1
```

`research/sources/mtools/FINAL.BAT` (verbatim):

```bat
..\rtools\bsp %1
if NOT errorlevel 1 ..\rtools\facify -i -c -l384 -L384 %1
if NOT errorlevel 1 ..\rtools\bspbin %1
if NOT errorlevel 1 clean %1
```

What this establishes (confidence: **confirmed** for the invocation order and
options; **probable** for the interpretation):

1. The three-stage chain `bsp → facify → bspbin` is the **official** pipeline, and
   each stage gates the next on `errorlevel`.
2. The tools live in a sibling `..\rtools\` directory — matching the PDB paths
   `C:\rtools\bsp\…`, `C:\mageslay\rtools\mnugen\…`.
3. **Shipping light quality is `-i -c -l384 -L384`**, not the tool defaults. Any
   reproduction that omits `-i`/`-c` or uses `MAX_LIGHT_SAMPLES` (1000) will not
   reproduce shipped lightmaps. Iteration builds used `-l768 -L768` (double the
   samples, no normal interpolation, shadows cast off back faces).
   **Corrected 2026-12-23:** the 384 holds for `DEMO1.VBM`, not for this game. The largest light
   map in the 23 shipped maps has 1000 samples, FACIFY's default
   (`formats/authoring-tools.md` section 6.1).
4. `FINAL.BAT` runs a `clean %1` step whose script is not in this tree — open
   question.
5. Neither script invokes `VMDEXP.DLE` (it runs inside 3ds Max) nor `VPACK.EXE`.
   The pack step is driven from elsewhere; no pack driver script survives here.

### 2.5 `BSPBIN.EXE` — `.ra3` + `.rb3` → `.VBM`

- Source `research/sources/rtsource/bspbin/bspbin.c`; constants in
  `bspbin/vr_defs.h`: `MAX_MIPS (4)` (:24), `STANDARD_WIDTH (64)` (:25),
  `LIGHT_SPACING (16)` / `LIGHT_SPACING_SHIFT (4)` (:27-28), `KV_LEN 32` (:14).
- **Face-record layout confirmed at the writer.** `bspbin.c:1076-1122` writes, per
  face: plane index as short (:1081), `flags` as int (:1095), lightmap texture
  system as short (:1098), `nVertices` as short (:1100), per-vertex RGB
  (`SafeWriteColorRGB(&face->vertColors[j])`, :1106), `-nDimmers` as short (:1108),
  per-vertex dim colours (:1110), then lightmap `samplesV` (:1115) and
  `surfaceOrigin.z` (:1120).
- This yields the record size **`42 + 5·nV + 3·nV·nD`**, which was independently
  validated to tile exactly in both `DEMO1.VBM` and shipped `unpacked/MAPS/MAPS/KAW1.VBM`
  (`formats/validation.md`). Confidence: **confirmed** (writer + two independent
  binary samples agree).
- `bspbin.c:789-800` is the `.ra3` version gate quoted in §2.3; the same loop also
  dispatches `polyentity` and `actor` entities (:797-799), i.e. **`.VBM` embeds
  per-model BSPs, not just the world**.

---

## 3. `DEMO1.RA1` — reference `.ra1` anatomy

Parsed directly from `research/sources/mtools/DEMO1.RA1` (1 275 245 B, ASCII).

- Header entity: `classname "maxexport"`, `version "3"`, `numpoly "803"`,
  `xDelta "5365.38"`, `yDelta "3548.79"`, `zDelta "2080"` — the deltas are the
  exporter's scene-centring offsets.
- Entity census by `classname`: **452 `world`, 241 `actor`, 71 `thing`,
  39 `polyentity`**.
- Geometry: each model carries a `vertices` table and a `faces` table; face rows
  hold triangle indices, normals, texture name, `smoothing_group`, `emmisive`,
  ambient/diffuse terms, and UV coordinates.
- `actortype` census (top): `rat` 67, `UprightFlame` 52, `wererat1` 37,
  `Apparition` 19, `i_health_instant` 16, `horizontalplat` 13, `RatMage` 12,
  `startspot` 9, `slidingdoor` 6, `Scorpion` 4, `chest` 4, `i_health` 4.
  `thingtype` census: `OMNILIGHT` 42, `SPOTLIGHT` 29.

### 3.1 `actortype` → RCC service name (key cross-link)

`actortype` values are **RCC service names**. Cross-checked the 29 distinct
`actortype` values in `DEMO1.RA1` against the union of the service-name tables in
shipped `unpacked/TNP/SCRIPTS.RPC` + `unpacked/TNP/DEFAULT.RPC` (402 services):

- 3 exact matches: `TeleportDest`, `CameraSpotBoxMaxZ`, `VerticalPlat`.
- 26 non-matches: `rat`, `wererat1`, `RatMage`, `Apparition`, `Scorpion`,
  `UprightFlame`, `slidingdoor`, `chest`, `i_health`, `startspot`, …

Interpretation (confidence: **probable**): the mechanism is confirmed — `actortype`
names an RCC service — but `DEMO1.RA1` is a **MageSlayer** level, so its content
services are MageSlayer's. The three that match are *engine-level* services shared
by both titles. This is the same class of evidence as the `i:\gt\mageslay\…` paths
in `TEXTURES\X` (§6): the toolchain and engine are shared, the content is not.

**Open question:** raising this to `confirmed` requires a Vampire-era `.ra1`
(or a VampEd `.map`/`.ra` dump) whose `actortype` values are TNP services.

### 3.2 VampEd ↔ services ↔ RPC

`VAMPED.DLU` strings include `services.txt`, a MageSlayer config path, and
room/polyentity tooling. Combined with §3.1 this gives the concrete chain
**VampEd (3ds Max DLL) → entity keyvalues in `.ra1` → RCC service dispatch in
`.RPC`**. Confidence: probable (string + keyvalue correspondence; no runtime
observation yet).

---

## 4. `DEMO1.VBM` — reference `.VBM`

Used as the second, independent sample for the VBM layout (first is shipped
`unpacked/MAPS/MAPS/KAW1.VBM`). Both tile exactly under `42 + 5·nV + 3·nV·nD`, and lightmap
sections sum to the declared `fileSize`. See `formats/vbm.md` and
`formats/validation.md`; nothing in `DEMO1.VBM` contradicts them.

---

## 5. Texture and sprite producers (`.TEX`, `.SFD`)

### 5.1 `MIPGEN.POC` → `.TEX`

- `MIPGEN.POC:32-37` defines `miptex_t { short width, height; int textureOffsets[4]; }`.
- Layout `[header][mip0][mip1][mip2][mip3]` with the four absolute offsets, indexed
  from the start of the pixel data, validates **1033/1033 shipped `.TEX` files**
  with no gaps and no failures. `DEFAULT.TEX`: 64×64, offsets
  `(20, 4116, 5140, 5396)`, file size 5460. Confidence: **confirmed** (producer
  source + 100 % census).
- `MIPGEN.POC:26` hardcodes `DEFAULT_PATH ("i:\\gt\\mageslay\\textest\\mage\\textures\\default.tex")`.
  The shipped archive contains `unpacked/TNP/TEXTURES/X`, an INI whose entries are
  `i:\GT\MAGESLAY\textest\mage\textures\*.TEX` — **the same directory**. This
  proves `MIPGEN.POC` is the actual tool that produced the shipped `.TEX` set, not
  a look-alike. Confidence: confirmed.
- `STANDARD_WIDTH (64)` in `bspbin/vr_defs.h:25` matches `DEFAULT.TEX`'s 64×64 —
  64 is the engine's canonical texture size, and `MAX_MIPS (4)` matches the four
  offsets in `miptex_t`.

### 5.2 `SPRCLIP.POC` → `.SFD`

- `SPRCLIP.POC:22-33` defines `spriteofs_t { int filePos; }` and
  `spritedef_t { short width, height, originX, originY; }`.
- Layout `[int count][int offsets[count]][frame records + indexed pixels]`
  validates **650/650 shipped `.SFD` files**, no gaps, no failures.
  Confidence: **confirmed** — independently corroborated in the engine binary
  (`FUN_0046fcb0` RLE == `CCompressor::Decompress`, `FUN_00438f10` frame lookup;
  see `formats/sfd.md`).
- `.POC` scripts drive Autodesk Animator Pro, so the real input format is
  `.FLC`/`.CEL` animation — i.e. **sprites were authored as animations and sliced
  to frames**, which explains per-frame origins (1955/6730 frames carry a negative
  origin, `formats/sfd.md`).

### 5.3 Consequence for the archive

Both producers emit **one file per asset** on a filesystem tree, and `VPACK.EXE`
(§7, `formats/vpack-writer.md`) merely flattens that tree into `.VPK` with
`\`-separated uppercase names. The archive is a *filesystem image*, not a designed
database — which is why `.TEX`/`.SFD` are the only compressed types (the packer's
hardcoded allowlist) and why there is no cross-asset index inside the pack.

---

## 6. `unpacked/TNP/TEXTURES/X` — leftover build manifest

INI content (verbatim head): `[Texture1]`, `NumFiles = 20`,
`File0 = i:\GT\MAGESLAY\textest\mage\textures\VTEX00.PCX`,
`File1 = …\BOTTRI.TEX`, … `File19 = …\TOPTRI.TEX`.

- It is a **texture-set manifest** (a named list of `.TEX`/`.PCX` members), i.e. a
  MIPGEN/VampEd build artifact that was accidentally shipped inside the pack.
- Note `File0` is a **`.PCX`**, not `.TEX` — the set format accepts raw source
  images alongside compiled `.TEX`.
- Value: it leaks the developer tree layout (`i:\gt\mageslay\textest\mage\…`) and
  confirms the MageSlayer origin of this particular texture set. Confidence: confirmed.
- This is a concrete instance of the vault pattern *"hardcoded per-title asset names
  break engine reuse"* — the shipped archive carries a title-specific manifest with
  absolute drive-letter paths.

---

## 7. `VPACK.EXE` and `VPKView`

- `VPACK.EXE` is the compiled `research/sources/vpacksrc/VPACK.CPP` (byte-identical
  to `research/sources/rtsource/vpack/vpack.cpp`). Proof: the binary's string table
  contains the banner `Version 2.2 (c) 1997 Raven Software Corp.`, the exact help
  text including `-t Title	Set pack file title.  MUST be last option.`, the default
  title literal `Pack File`, the type names `Stored ` / `Deflate`, and PDB
  `D:\projects\ravtools\vpack\Release\vpack.pdb`. Confidence: **confirmed**.
- Full writer analysis, including the title-padding defect and the RLE codec, is in
  **`formats/vpack-writer.md`**.
- `VPKView` (`vpkview_extracted/vpkview.txt:1-35`): v1.0 "for MageSlayer", views and
  extracts sprites/textures/sounds from `.VPK`; documented limitations are a
  sprite-origin rendering bug and only showing the current sprite frame. VCL strings
  show Sprite/Texture/Sound tabs and BMP/WAV save paths. Third-party, **not** Raven
  — useful only as an independent consumer of the format. Confidence: probable.

---

## 8. `MID2STRM.EXE` and `.MDS`

- `MID2STRM.EXE` is **Microsoft's** "Midi to Stream Conversion Utility" (1995
  banner), usage `mid2strm [-c] infile outfile`, `-c` = "No-stream-id compression";
  its strings include `RIFF`/`MIDS`. It converts a standard MIDI file into a
  **RIFF/MIDS** stream.
- All 21 shipped `.MDS` files are `RIFF`/`MIDS` with exactly two chunks:
  `fmt ` (size 12) and `data`. **No `MThd` and no `MTrk` appear anywhere in any
  `.MDS`** — the payload is *not* a Standard MIDI File. Confidence: confirmed
  (exhaustive scan of all 21 files).
- `data` chunk anatomy (measured on `unpacked/TNP/MUSIC/BAMC.MDS`,
  `data` size 52 356, and `unpacked/TNP/DEFAULT.MDS`, 39 252):
  - First 16 bytes are a GUID-shaped header `{u32 n; u32 0; u16 0x0FFC; u16 0;
    u64 0}` with `n = 13` for `BAMC.MDS` and `n = 10` for `DEFAULT.MDS`/`ALAMO.MDS`.
  - Immediately after, at data+16, a run of **12-byte records** carrying packed
    MIDI channel messages with 4-byte deltas. Decoded first records of `BAMC.MDS`:
    `C0 00` (program change ch0), `C0 00`, `90 27 7F` (note-on ch0 note 39 vel 127),
    `C0 00 7F`, `B0 79 00` (CC 121 reset all), `B0 07 64` (CC 7 volume 100),
    `B0 0A 4A` (CC 10 pan 74). `DEFAULT.MDS` shows `C1 20` (program change ch1),
    `B0 07 64`, `B0 79 00`. Confidence: **confirmed** that these are MIDI channel
    messages; the exact record field order/width is **not** settled (see below).
  - A constant `0x0FFC` recurs at data-offsets 8, 4108, 8208, 12308, … — **exactly
    every 4100 bytes**, i.e. the payload is a sequence of 4100-byte blocks each
    fronted by a 16-byte header. `BAMC.MDS` has 12 full blocks + a 3156-byte tail;
    `DEFAULT.MDS` has 9 + tail. Confidence: confirmed (arithmetic is exact).
- **Engine side.** `tnp.exe` imports WinMM `midiStreamOpen`, `midiStreamOut`,
  `midiStreamPause`, `midiStreamStop`, `midiOutShortMsg`/`midiOutLongMsg` and
  friends, and does **not** import any DirectMusic DLL. Confidence: confirmed
  (import table).
- **Unresolved — do not build on this.**
  1. The precise 12-byte record layout (delta width/position vs. status/d1/d2/padding)
     is not pinned down; three candidate alignments were tested and each leaves
     ~30 % of records with an invalid status nibble, so the record is probably not a
     flat 12-byte struct but a length-prefixed or block-relative encoding.
  2. How `tnp.exe` gets from a RIFF/MIDS `data` blob to `midiStreamOut` — whether it
     hands the RIFF to a MIDI streamer driver or parses the records itself — is
     unknown. The GUID-shaped header `{n,0,0,{0xFC,0x0F,…}}` *resembles* a
     DirectMusic `DMUS_IOID` record header, but with no DirectMusic import this is
     a **hypothesis only** and must not be relied on.
  3. Whether `.MDS` files are even loaded by TNP or are MageSlayer-era leftovers in
     the pack is untested.
  Raising confidence needs either the Microsoft `mid2strm` output format spec, or a
  traced read of the `.MDS` loader in `tnp.exe`.

---

## 9. Tooling implications for the reimplementation

1. **Reproduce the map chain, don't re-derive it.** `FASTNC.BAT`/`FINAL.BAT` give the
   exact shipping invocation. A `.VBM` writer must be checked against
   `facify -i -c -l384 -L384` output, not defaults. (Corrected 2026-12-23: true for `DEMO1`
   only; the shipped maps use the default limit, see §2.4.)
2. **`.ra1`/`.ra2`/`.ra3` are ASCII table files with a `!<binaryfilename>` sidecar
   mechanism** (`TR_WRITE.C:391-495`). Any editor tooling should reuse that grammar
   rather than invent one; `DEMO1.RA1` is the golden sample.
3. **Face record is `42 + 5·nV + 3·nV·nD`** — writer at `bspbin.c:1076-1122`,
   validated on two samples. Treat as frozen.
4. **`.TEX` and `.SFD` layouts are closed** (1033/1033 and 650/650). Producers are
   `MIPGEN.POC:32-37` and `SPRCLIP.POC:22-33`. No further reverse engineering needed.
5. **VPK compression is a bespoke RLE applied only to `.TEX`/`.SFD`**, gated on a
   >25 % size win, with a per-entry `compresstype` flag. See `formats/vpack-writer.md`.
   A reader must honour the per-entry flag, not the header flag alone.
6. **Do not assume zero-padding anywhere in VPK.** The title field carries
   uninitialized stack bytes (§`vpack-writer.md`), and file blobs are packed with
   **zero alignment** — proven: `packDirPos == 48 + Σ filelen` and
   `max(filepos+filelen) == packDirPos` for both archives.
7. **`.MDS` is the one format still open** (§8). Everything else in the shipped
   census is characterised.

---

## 10. Open questions

| # | Question | What would resolve it |
|---|---|---|
| 1 | Exact `.MDS` 12-byte record layout and the `tnp.exe` playback path | `mid2strm` format spec, or trace the `.MDS` loader in `tnp.exe` |
| 2 | `clean` script invoked by `FINAL.BAT` | surviving `rtools` tree / another archive |
| 3 | `MNUGEN` `.mtx` → `.mnu` grammar | only strings survive; need a `.mtx` input sample (none shipped) |
| 4 | A Vampire-era `.ra1` to confirm `actortype` → TNP service names | any unreleased level archive, or a VampEd export from a TNP max file |
| 5 | Whether `MID2STRM`-produced `.MDS` are actually loaded by TNP | runtime trace / string xref in `tnp.exe` |
| 6 | Compiler identity behind linker 4.20 vs 5.2 | build scripts or original CI records |
