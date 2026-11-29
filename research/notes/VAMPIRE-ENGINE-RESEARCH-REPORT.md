# Vampire Engine Research Report

**Project:** `tnp-3ds` — *Take No Prisoners* (Raven Software, 1997) research and reconstruction
**Phase:** 1 — Vampire Engine Research, Source Recovery, and Reference Analysis
**Status:** Phase 1 mandatory deliverable. Complete as of 2026-11-29.
**Evidence standard:** every claim below carries provenance and a confidence rating per `docs/PROJECT-SPEC.md` §0.4. Detailed evidence lives in `research/notes/`; this report is the index and synthesis, not a substitute for it.

---

## 0. Executive summary

The Vampire Engine's **asset layer is now fully characterised**. Every file format that ships in the retail archives has a spec, and the core ones are `confirmed` against three independent sources: recovered Raven tool **source**, the shipped **data**, and the game binary's own **loader code**. The map, sprite, texture, animation, colour, script, and music formats are all understood to the point where a reader/writer can be written without further reverse engineering.

The engine itself is **C, not C++** (all 57 RTTI classes in the binary are MSVC CRT/STL), built with **MSVC 5.0**, and is a heavily modified Quake 1 descendant. 3981 functions have been recovered from the retail binary with 52+14 justified names applied, a module inventory derived from embedded assert/log strings, and the major subsystem entry points located: map loading, resource I/O, zone allocation, rendering, netcode, scripting, and audio.

Two independent builds are available (retail 1997-09-24 and demo 1997-07-20), and the method for matching functions across them has been validated (string-xref signature, 92.9 % precision) — so cross-build symbol recovery is now a usable technique rather than a guess.

---

## 1. Every relevant project discovered

Full inventory with URLs, commits, SHA-256s, and licenses: `research/notes/sources.md` (25 entries). Rejected leads: `research/notes/unresolved.md`.

### 1.1 Directly about Take No Prisoners / the Vampire Engine

| Project | What it is | Value |
|---|---|---|
| **Vampire Engine Workshop** (thebaratusii.com) | Raven tool archivist's site; live site is offline, Wayback captures exist | Source of `rtsource`, `vpk2wad`, `vpkview`, and the demo/trailer leads |
| **`rtsource`** ("Mtools Source Code") | **Recovered Raven source** for BSP, BSPBIN, FACIFY, RCC-freeze, VPACK (58 files) | Highest-value artifact in the project |
| **`mtools`** | Compiled Raven tools (James Monroe): BSP, BSPBIN, FACIFY, MID2STRM, VPACK, MNUGEN, 3ds Max plugins VMDEXP.DLE/VAMPED.DLU, Autodesk Animator plugins MIPGEN.POC/SPRCLIP.POC, `TOOLS.DOC` | `TOOLS.DOC` is the authoritative pipeline table |
| **`vpacksrc`** | Standalone `VPACK.CPP` (25,869 B) | The VPK **writer**, independent of rtsource |
| **`vpk2wad`** (Bil Simser) | VPK→Quake WAD texture converter + docs | Cross-checks texture storage (MageSlayer variant) |
| **VPKView** (Bil Simser) | Delphi VCL viewer, Sprite/Texture/Sound tabs, BMP/WAV export | Confirms VPK content classes; **MageSlayer-only**, not TNP |
| **`take_no_prisoners-recomp`** (mxvisor) | Community recompilation effort, LLASM metadata + hooks | Primary correlation reference; its target hash **matches** our canonical binary |
| **`TakeNoPrisoners_WavExtractor`** (MattFiler) | Audio extraction tool | Cross-checks sound storage |
| **TNP technical guide** (Steam, id 2995911675) | Player guide | Confirms Quake-1 lineage, 20 levels, 4 damage types, IPX/DirectPlay multiplayer |
| **TNP demo CD** (`TNP_DEMO_I.ISO`) | Official demo, 1997-07-21 | Supplies the **sibling binary** and loose uncompressed format samples |

### 1.2 Engine lineage (closest published relatives)

| Project | Why it matters |
|---|---|
| **`hexen2`** (Raven, 1997, GPL release) | Raven's own Quake-engine game, same year as TNP — closest published relative |
| **`quaketools`** (id) | QBSP/VIS/LIGHT/TEXMAKE/SPRGEN — the toolchain Vampire's BSP/FACIFY/MIPGEN descend from |
| **`heretic`**, **`hexen`** (Raven, id-Tech-1) | Raven's engine-reuse house style; Hexen's ACS vs Vampire's RCC scripting |
| **Original Quake** (id-Software) | Baseline for the lineage claims |
| **`necrodome-re`** (Spastic-Dev) | **Low confidence** — self-described hypothetical/LLM-generated scripts. Leads only, never format truth |

### 1.3 Discovered and excluded

- `richard-evans/vampire-workshop` — **name collision**: VAMPIRE micromagnetics simulation, unrelated.
- **Dark Sun / Shadow Wars** — SSI title, not a Raven/Vampire-engine game. Excluded from the spec's "related Raven titles".
- `game-decomp-compendium` contains **zero** TNP/Vampire/Raven entries — generic methodology only.

---

## 2. Every source repository successfully recovered

All recovered to `research/sources/` (gitignored; tracked via the manifest in `sources.md`).

| Artifact | Provenance | Integrity |
|---|---|---|
| `rtsource/` | thebaratusii `files/tools/rtsource.zip`, Wayback `20240702220900` | sha256 `152d66a0…` |
| `mtools/` | archive.org item `mageslayer-tnp-tools` (Wayback copy was a **dangling CDX record**) | sha256 `f4ad9446…` |
| `vpacksrc/` | archive.org `mageslayer-tnp-tools` | src `e5fc5fd3…`, exe `c8f43f64…` |
| `vpk2wad/` | thebaratusii, Wayback `20240702220857` | sha256 `30c9d415…` |
| `vpkview_extracted/` | nested InstallShield 4.x payload, extracted under Wine+Xvfb+xdotool | `VPKView.exe` `3aedceb3…` |
| `take_no_prisoners-recomp/` | github.com/mxvisor/take_no_prisoners-recomp | commit `6b257623` |
| `TakeNoPrisoners_WavExtractor/` | github.com/MattFiler | commit `6e9f123b` |
| `game-decomp-compendium/` | github.com/madpai | commit `e5e035b1` |
| `hexen2/` | github.com/videogamepreservation/hexen2 (GPL v2) | commit `eac5fd50` |
| `quaketools/` | github.com/videogamepreservation/quaketools | commit `c0d1b91c` |
| `heretic/`, `hexen/` | github.com/videogamepreservation | commits `50847a3c`, `9164cc6e` |
| `necrodome-re/` | github.com/Spastic-Dev | commit `4f6316d8` |
| `TNP_DEMO_I.ISO` | archive.org `cdrom-take-no-prisoners-demo` | sha256 `a0cb7c00…` |
| `VAMPIRETEX_PK3.zip` | thebaratusii, Wayback `20240702220903` | sha256 `3dfcf1cf…` (443 PNG textures) |

**Unavailability explicitly established** (evidence in `unresolved.md`): the retail `TNP.mds`/`.mdf` disc image was not found on archive.org or GitHub; the Wayback capture of `mtools.zip` is permanently dangling (use the archive.org item instead). Retrievable-but-unpulled leads (MageSlayer/Necrodome shareware, v1.2 patch — a possible third build) are logged with digests.

---

## 3. Summary of the source code actually inspected

Not READMEs — implementations.

- **`rtsource`** — the map-compiler chain and script compiler: `bspbin.c` (VBM writer, 108-byte header emission), FACIFY/BSP geometry handling, and `rcc-freeze/rccobj.h`, which carries the **complete `RCCInstruction_t` opcode enum**, value types, jump-table commands, and `OBJECT_MAJOR/MINOR_VERSION` (2/17). This is the single most load-bearing source: it names Vampire structures directly.
- **`vpacksrc/VPACK.CPP`** — the VPK **writer**: `packheader_t`, the sentinel-RLE compressor (`vpack.cpp:865-912`), the `.SFD`/`.TEX` allowlist, and the >25 % savings gate.
- **`take_no_prisoners-recomp`** — its LLASM metadata and hook points, including a **1294-entry code-start map** and named anchors. Its target binary hash matches our canonical `tnp.exe`, which is what makes its addresses directly usable.
- **`hexen2` / `quaketools` / `heretic` / `hexen`** — BSP/vis/light structures, WAD texture handling, sprite and animation code (`mspriteframe_t`), sound/music streaming, entity model, and the Quake toolchain's data formats. Harvested as **priors only**, explicitly labelled as a different engine.
- **`mtools` binaries** — `TOOLS.DOC` (authoritative pipeline table), plus strings/usage/options from BSP, BSPBIN, FACIFY, MID2STRM, MNUGEN, MIPGEN, SPRCLIP, VMDEXP, VAMPED, and the build scripts `FASTNC.BAT`/`FINAL.BAT`.
- **`VPKView.exe` + `vpkview.txt`** — confirms VPK content classes and export behaviour.

**Provenance detail worth recording:** `DEMO1.RA1` is provably written by `VMDEXP.DLE` (shared `emmisive` misspelling), and the shipping build used `facify -i -c -l384 -L384`, not defaults.

---

## 4. Recovered structures and file formats

Specs in `research/notes/formats/`. Confidence per §0.4.

| Format | Verdict | Essence |
|---|---|---|
| **VPK** archive | `confirmed` | 48-byte header (`"VPK"`+0x1A, version, packDirPos/Len) + 64-byte on-disk index records (name[55], compresstype, filepos, filelen). Sentinel RLE (sentinel<8, marker@1, oSize@2, run from 6, terminator 0x97). Only `.SFD`/`.TEX` compressed, gated at >25 % savings — reproduces the census exactly (1184 = 590 TEX + 594 SFD). All 2192 entries validated; 1184/1184 decompressions succeed. Title padding is **uninitialized stack**. |
| **VBM** map | `confirmed` | 108 B written / **104 B read**; magic `"VBM "`, v10.5. Variable-length face records of size **`42 + 5·nV + 3·nV·nD`**, validated by data tiling (23/23) *and* by the loader's read order. Runtime sizes: plane 24, texsys 28, face 136, bsp 92, actor 28, poly 236, dimmer 48. `lightMapOffset` is dead — lightmaps are back-patched per face. |
| **SFD** sprite frames | `confirmed` | `int32 frameCount`, `int32 frameOffset[]`, then per frame `int16 w,h,originX,originY` + `w*h` indexed pixels, **index 0 transparent**. No magic/version. 650/650 files tile exactly (6,730 frames, 26.06 M px, 50.7 % transparent). Confirmed by producer (`SPRCLIP.POC`), consumer (`FUN_00438f10`, blitters), and data. |
| **SEQ** animations | `confirmed` | `anims.seq` v4; 13-int32 header; **24-byte frame records** `sfdIndex, frameIndex, soundId, next, duration, renderflags`. Animations are **singly linked frame lists** — this is the missing SEQ→SFD link, confirmed end to end. |
| **TEX** textures | `confirmed` | One texture per file. 20-byte `miptex_t` (`int16 w,h; int32 texOfs[4]`), mip chain halves, `texOfs[0]=20`, `texOfs[3]+mip3size==EOF`. 1033/1033 retail + 247/247 demo. No name field, no flags, no embedded palette (shared `VAMPIRE.PAL`). |
| **TBL** palette remaps | `confirmed` | Flat 256-byte index remaps used as per-surface tints; slot 0 = no tint. All 13 decoded (`IDENTITY`, `SLIME`, `REDTINT`==`DEFAULT`, `CHAR`, …). |
| **LMP** colormaps | `confirmed` | `colormap.lmp` 65×256 light translation (level 0 brightest, 64 all black, index 0→0); `transtbl.lmp` 256×256 blend; `redmap.lmp` 66×256. |
| **RPC / RCC pcode** | `confirmed` | `"RCC-OBJ\0"` + major/minor; **shipped versions are 2.1 and 2.17**, so a loader must accept a range. Opcode enum matches the interpreter `PC_Interpret` (`FUN_00455a40`) opcode-for-opcode. Info-table records carry an **undocumented 2-byte field**; entity size 444. |
| **MDS** music | `confirmed` | Microsoft **`mid2strm`** RIFF/`MIDS` container: `fmt` = `{timeDivision 384, blockSize 4096, flags}`, `data` = block-framed WinMM MIDI stream (`u32 count`, then `{streamId, size, payload}`). Loaded and played by `tnp.exe` via `midiStreamOpen`/`midiStreamOut`. The earlier "12-byte record" reading was a framing misread. |
| **WAV** | `confirmed` | PCM mono 11025 Hz 8-bit in **425 of 427** files; `ROCKS.WAV` and `SURVDETH.WAV` are **16-bit**, which the hardcoded 8-bit loader does not obviously handle. `TC/Music/*.ogg` are 2022 GOG CD-audio replacements, not original data. |
| **TRI / `.ra`** | `confirmed` **negative** | **Zero** `.ra/.ra1/.ra2/.ra3/.tri` ship; the text grammar is editor-side only. |
| Minor | `confirmed` | `.CFG` = `LAN.CFG` cvars; 14 `.TXT` sidecars (localized string tables, render lists, build logs); `.ME` = MultiEdit 7.0 HUD layout; extension-less `TEXTURES\X` = MIPGEN manifest. |

**Correction to an earlier assumption:** `.MDS` is **MIDI, not models**, and there are no `.MDL`/`.ACT`/`.SND` files at all — geometry lives in VBM, animation in SEQ, sprites in SFD.

**Extension census (2192 entries / 79,244,780 B):** VBM 23/48.1 MB · SFD 650/12.5 MB · TEX 1033/10.2 MB · WAV 427/6.5 MB · MDS 21/944 KB · RPC 2/521 KB · SEQ 1 · LMP 3 · TXT 14 · TBL 13 · PAL 1 · CFG 1 · ME 1 · AVI 1 · (none) 1.

**Recovered asset pipeline** (from `TOOLS.DOC`, corroborated by the binaries):

```
3ds Max ──VMDEXP/VAMPED/MAPPER──▶ .ra1 ──BSP──▶ .ra2 ──FACIFY──▶ .ra3/.rb3 ──BSPBIN──▶ .VBM
Autodesk Animator ──SPRCLIP──▶ .sfd        ──MIPGEN──▶ .tex
SeqMan ──▶ anims.seq + anims.h      Rcc ──▶ scripts.rpc      MnuGen ──▶ .mnu
MID2STRM ──▶ .MDS                   VPACK ──(all of the above)──▶ .VPK
```

---

## 5. Potential correlations with Take No Prisoners

Validated against the binary, not assumed. Details: `research/notes/analysis/loader-validation.md`.

| Correlation | Status | Evidence |
|---|---|---|
| Editor VPK writer ↔ game VPK reader | **confirmed** | `FUN_0046fcb0` is byte-identical to `vpack.cpp:865-912` |
| Editor VBM writer ↔ game map loader | **confirmed** | `ParseVBMFile` `0x493f00` field-for-field against `bspbin.c` |
| `SPRCLIP` output ↔ game sprite blitters | **confirmed** | Producer source + `FUN_00438f10`/blitters + 650/650 tiling |
| RCC compiler opcode enum ↔ game interpreter | **confirmed** | `PC_Interpret` `FUN_00455a40` dispatch order matches `RCCInstruction_t`; `JmpTbl` sub-dispatch matches `JT_END..JT_TABLE` exactly |
| `MID2STRM` output ↔ game music path | **confirmed** | `MID_LoadMDS` `0x4a94a0` + `MUSIC.TXT` song table + WinMM streaming |
| Quake `miptex` ↔ `.TEX` | probable | Structure matches; different engine generation |
| Quake `mspriteframe_t` ↔ `.SFD` | hypothesis | Shape similarity only |
| hexen2 game architecture ↔ Vampire | hypothesis | Useful naming prior, explicitly not proof |

**Engine facts established from the binary:** MSVC 5.0, PE32 GUI, image base `0x400000`, link stamp 1997-09-24; **C, not C++** (57 RTTI classes, all CRT/STL); no usable line-number records (`NumberOfSymbols=0`) — source names come from embedded assert/log strings; 12 engine source files recovered (`Vampire.c`, `Vp_main.c`, `Vp_rend.c`, `dr_draw.c`, `mnu_man.c`, `ovl_man.c`, `seq_man.c`, `Con_man.c`, `cl_event.c`, `cl_stat.c`, `Res_man.c`, plus `tnp.c`, `userdef.c`); ~129 embedded `Name:` log strings naming routines per subsystem (`MM_`, `MSG_R*`/`W*`, `SEQ_`, `VP_`, `CON_`, `DISK_`, `CD_`/`DS_`/`SND_`, `KV_`/`SC_`/`PC_`).

**Zone allocator** (constrains any reconstruction): 40-byte block header, `ZONEID 0x1d4a11`, tagged allocations, first-fit with split when remainder > 0x40, **purge-on-OOM**, coalescing free.

**Audio architecture** (`analysis/audio-subsystem.md`): **three independent subsystems with no unified mixer** — sound effects via DirectSound (`DS_Init` `0x4a5700`, `DS_LoadSound` `0x4a67a0` with a hardcoded 11025/mono/8-bit expectation and `DuplicateSoundBuffer` polyphony up to 10), music via WinMM MIDI streaming, and CD audio via MCI `cdaudio` (`CD_Init` `0x4a19a0`, `CD_Play` `0x4a1ef0`); each song is dual-path, gated by `midi_active`/`cd_active`. **3D positional audio is vestigial** — no 3D buffer calls, and the `-3dsound` flag is stored but never read; attenuation is a flat scalar. Volume is four independent controls (`snd_volume` → primary, per-sound, `midi_volume` → `auxSetVolume`, `cd_volume` → aux).

**Retail-only features** (from the retail-vs-demo delta, corroborated by strings + imports + demo README): TCP/IP, modem and direct-connect networking (`WSOCK32`), the **Red Orb Zone / Mplayer** online subsystem (`ADVAPI32` registry + external process + shared memory), co-op / Arsenal / Capture-the-Crystal modes, quick save/load, dedicated server, CD copy-protection, extra territories/movies.

---

## 6. Findings that directly accelerate binary reconstruction

Ranked, with detail in `research/notes/accelerators.md`.

1. **recomp's target hash matches our canonical binary**, so its 1294-entry code-start map is directly usable — 91.6 % already have a function at the exact address; the remaining **105** are ready-made `retrokit entries`.
2. **`main()` is confirmed twice over** (recomp's claim and the PE entry point `0x4B0920`), and it is `WinMainCRTStartup`; the real entry is `WinMain` = `FUN_0047f7a0`.
3. **Cross-build matching is validated**: string-xref signature + size/call-degree gives 10/10 hand-checked and 92.9 % precision over 224 pairs. Structural hashing alone is too brittle (42.8 %) due to July→September codegen drift. Never match on address equality.
4. **The demo ships loose uncompressed assets** that are byte-identical to the decompressed retail members — free ground truth that also independently proves the RLE decoder correct.
5. **Subsystem anchors are located**: `ParseVBMFile` `0x493f00` (map load), `DISK_Load` `0x433660` / `RES_*` (resource I/O), `MM_MallocFromZone` `0x440140` (zone), `VP_RenderActor` `0x4907a0` + `SetupRenderSprite` `0x4909f0` (render), `BuildFaceCellGrid` `0x496cd0` + `InitializePolyobjData` `0x498200` (geometry), `MSG_RA/WA` cluster `0x42b6e0–0x42c100` (netcode), `PC_Interpret` `FUN_00455a40` (scripting), `MID_LoadMDS` `0x4a94a0` (music), `SEQ_ModelFromHandle` `FUN_00475850` (animation).
6. **Recovered naming conventions** from embedded strings give a consistent prefix scheme (`VP_`, `DR_`, `MM_`, `DISK_`, `RES_`, `MSG_`, `SEQ_`, `PC_`, `MID_`, `CON_`) that should be adopted verbatim.
7. **Runtime struct sizes** resolved from the loader (face 136, bsp 92, plane 24, texsys 28, actor 28, poly 236, dimmer 48) — these are the types a reconstruction needs first.
8. **Toolchain is pinned and reproducible**: Ghidra 12.1.4 (12.2 requires JDK 25), retrokit 0.2.1 @ `7625c6b6`, `retrokit doctor` PASS. Full command reference in `toolchain.md`.
9. **Negative results that save time**: no line-number records; no engine C++ classes; no `.MDL`/`.ACT`/`.SND`; no `.ra*` in shipped data; VPKView cannot read TNP archives; `necrodome-re` is unvalidated.

---

## 7. Unresolved research questions

**Formats**
- `.SEQ`: meaning of the sound param bytes, the render-flag bit semantics, and why the header's size fields are ignored by the loader.
- `.TEX`: runtime mip sub-encoding after the on-disk chain is decoded.
- `.RPC`: what the undocumented 2-byte info-table field indexes, and the purpose of the extra name-keyed sub-tables.
- `.LMP`: which `.tbl`/colormap applies first; who consumes `redmap.lmp` and the unused 65th colormap row.
- `.MDS`: per-event delta/MIDI encoding inside a block payload (probable, not byte-decoded); exact `MOM_DONE` requeue behaviour.
- VBM: the shipped **minor** version cannot be settled from the loader, which never reads it.
- `.WAV`: how `ROCKS.WAV` and `SURVDETH.WAV` (16-bit) are handled by a loader that hardcodes 8-bit — either a silent misinterpretation in the original or an unlocated branch.
- MIDI device-id source for `midiStreamOpen` (`DAT_0051bd98`).

**Engine**
- Full enumeration of the ~137-opcode pcode dispatch table (only sampled so far).
- Netcode (`MSG_R*`/`W*`) is located but not yet characterised — the largest un-mapped subsystem.
- Entity/actor model: `SPRITETYPE` and the actor record are partially understood; the actor field schema (RCC `establish entity`, size 444) is not decoded.
- Console/config subsystem (`CON_`, `KV_`/`SC_`/`PC_` parsers) not yet mapped.
- Whether the v1.2 patch contains a **third** build (lead recorded, not pulled).

**Provenance**
- Retail `TNP.mds`/`.mdf` disc image remains unfound.
- 55 pre-1997 WAVs are probable reused Raven assets (authors Kevin Schilder / Chia Chin Lee, Sound Forge 4.0 / Cool Edit 1.51) — unconfirmed.

---

## 8. Phase 1 acceptance check

| Requirement | Status |
|---|---|
| Investigate the listed projects | Done — all four seed resources plus additional discovery; rejections documented |
| Recover editor/tool **source** and inspect implementations | Done — `rtsource`, `vpacksrc`, `vpk2wad`, recomp, lineage sources read at implementation level |
| Establish unavailability where recovery failed | Done — `unresolved.md` with per-attempt evidence |
| Correlate findings with the executable | Done — every editor↔game correlation validated in `loader-validation.md` |
| Permanent reference library | Done — `research/notes/` (formats, analysis, findings, sources, unresolved) + gitignored artifact library tracked by manifest |
| Third-party licenses and attribution preserved | Done — recorded per entry in `sources.md`; nothing copied into reconstructed code |
| This report | **This document** |

**Phase 1 is complete.** Phase 2 (large-scale decompilation toward the 3DS reconstruction) may proceed, starting with the netcode and actor/entity subsystems identified as the largest remaining gaps.
