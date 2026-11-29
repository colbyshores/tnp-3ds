# Take No Prisoners — Project Specification

**Project:** `tnp-3ds` — evidence-backed reconstruction of *Take No Prisoners* (Raven Software, 1997, Vampire Engine) with a long-term view toward a 3DS port.
**Spec version:** 2 (supersedes the Phase 1 draft circulated in-session; this file is the authoritative copy).
**Last updated:** 2026-11-29
**Location:** `docs/PROJECT-SPEC.md`

---

## 0. Working Agreements

### 0.1 Repository

| Item | Decision |
|---|---|
| Repository name | `tnp-3ds` |
| Host | GitHub, account `colbyshores` |
| Visibility | **Private** by default. Game binaries and assets are not redistributable. |
| `main` | Stable project documentation, specs, research notes, format definitions, and (later) reconstructed source. |
| `retrokit` | Dedicated branch for toolkit-driven reverse engineering: analysis state, symbol maps, structure drafts, decompilation notes. |
| Working dir | `/mnt/nas/Development/Take_No_Prisoners` |
| Remote | `git@github.com:colbyshores/tnp-3ds.git` — **created 2026-11-29**, private, `main` and `retrokit` both pushed. |

### 0.2 Tooling — retrokit replaces Reverse Engineer Anything

- **Reverse Engineer Anything (REA) is disabled and must not be re-enabled.** `research/../.kilo/kilo.json` sets `"rea": { "enabled": false }`.
- The reverse-engineering toolkit is **retrokit**: <https://github.com/nautilusbits/retrokit>.
  - Pinned upstream commit: `7625c6b6a1f29d4793bc528c31621cd9ef784b1d` (2026-10-27) — **retrokit 0.2.1**, installed at `~/tools/retrokit` (venv `~/tools/retrokit/.venv`).
  - Documented workflow: `docs/WORKFLOW.md`, `AGENTS.md`, `docs/AGENT_PROMPTS.md`, `docs/MCP.md`. It supports Win32 PE analysis, which matches the target.
- Requirements status on this host (full detail + command reference: `research/notes/toolchain.md`):

  | Requirement | Status |
  |---|---|
  | Python 3.10+ | ✅ 3.13.2 |
  | JDK 21+ | ✅ OpenJDK 21.0.12.1 |
  | Ghidra 12.x | ✅ **12.1.4 PUBLIC** at `~/tools/ghidra-12.1.4` (sha256 `ddac49f9…d2d4db`, headless verified). Ghidra **12.2 requires JDK 25** and fails on 21, so 12.1.4 is the newest usable 12.x here. |
  | `retrokit doctor` | ✅ **PASS** (`all good`). Required `chmod +x support/* os/*`, `retrokit install-loader`, and `pip install Pillow`. |

- Every retrokit invocation needs: `JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64`, `GHIDRA_INSTALL_DIR=$HOME/tools/ghidra-12.1.4`, and `~/tools/retrokit/.venv/bin` on `PATH`.
- Tool versions, install paths, the full `retrokit doctor` output, and the retrokit command reference are recorded in `research/notes/toolchain.md`.

### 0.3 Never commit

Game executables, `TC/`, `unpacked/`, extracted assets, AVIs/VPKs, decompiled output, Ghidra project files, retrokit workspaces, and any archive containing them. Maintain `.gitignore` accordingly. Third-party recovered sources are kept under `research/sources/` and are **not** copied into reconstructed code without an explicit license and provenance check.

**Only documentation and notes are version-controlled.** `research/sources/`, `research/web/`, `research/artifacts/`, and `research/bin/` are gitignored; the reference library is tracked through the manifest `research/notes/sources.md` (URL + commit/sha256 + license + contents per artifact) so the library is reproducible without redistributing it. `Take No Prisioners.bat` (a third-party repack launcher containing a personal email address) is also excluded.

### 0.4 Evidence standard (applies to every finding)

Every claim about the engine must record:
1. **Evidence** — binary address (module-relative and file offset), source file/function, or archive member.
2. **Provenance** — URL + commit/SHA-256 for recovered sources; Wayback timestamp + digest for web material.
3. **Confidence** — `confirmed` / `probable` / `hypothesis`.
4. **Open questions** — what would raise the confidence.

A correspondence between editor source and game binary is a **hypothesis** until validated against the actual game binary or observed runtime behavior. Matching decompilation accelerates recovery but is not proof of equivalence.

---

## Phase 1: Vampire Engine Research, Source Recovery, and Reference Analysis

Before beginning extensive binary analysis, conduct a comprehensive investigation of existing Vampire Engine research, documentation, tools, and recoverable source code.

The purpose is to leverage existing knowledge rather than independently rediscover functionality that already documented or implemented in surviving tools.

### 1.1 Investigate existing projects

Start with these resources:

- Vampire Engine Workshop: <https://thebaratusii.com/vampire/> (archive mirror: <https://web.archive.org/web/20250824165859/https://thebaratusii.com/vampire/tools.html> — captured in `research/web/`)
- Take No Prisoners technical guide: <https://steamcommunity.com/sharedfiles/filedetails/?id=2995911675>
- Game Decomp Compendium: <https://github.com/madpai/game-decomp-compendium>
- Original Quake source: <https://github.com/id-Software/Quake>
- retrokit toolkit: <https://github.com/nautilusbits/retrokit>

Investigate additional projects and documentation relating to:

- Take No Prisoners
- MageSlayer
- Necrodome
- Other Raven Software titles using related technology (Dark Sun, Shadow Wars; *Hexen: Beyond Heretic* tooling where relevant)
- Vampire Engine editing and development tools (Vampire Workshop, VPKView, VPK2WAD, mtools, RT/RTSource editors)
- Community reverse-engineering projects, including the `take_no_prisoners-recomp` recompilation effort and its LLASM hooks

For each project record: URL, retrieval date, commit/archive identifier, license, what it contains, and whether source or only binaries were obtained.

### 1.2 Actively recover and inspect editor tool source code

This is a mandatory research task, not an optional recommendation.

Locate rediscovered Vampire Engine editors, map editors, asset utilities, development tools, and any other surviving software associated with the engine.

For every project where source code is publicly available:

1. Locate the original repository or source distribution.
2. Download or clone the complete source code.
3. Inspect the implementation rather than relying exclusively on README files or documentation.
4. Identify structures, classes, enumerations, and data types corresponding to engine functionality.
5. Examine map parsing, geometry representation, entity definitions, texture handling, model formats, animation formats, and resource management.
6. Identify original naming conventions, function names, constants, and configuration formats.
7. Identify any documented or implemented engine algorithms.
8. Map relevant findings to corresponding structures and functions in Take No Prisoners.
9. Preserve the original source references and identify the exact files and functions supporting each finding.

Do not assume that editor source code is equivalent to game engine source code. Treat it as a potentially valuable source of architectural information and format specifications.

If source code is unavailable, inspect available binaries, documentation, screenshots, file formats, and archived releases. Record what could and could not be recovered.

**Recovered so far** (all under `research/sources/`, archives in `research/artifacts/`):

| Artifact | Status | Notes |
|---|---|---|
| `take_no_prisoners-recomp/` | ✅ cloned | Recompilation effort; LLASM metadata and hook points — primary correlation reference. |
| `rtsource/` (from `rtsource.zip`) | ✅ extracted, inspected | Recovered Raven/Vampire editor + tool sources. Highest-value format reference. |
| `vpk2wad/` (from `vpk2wad.zip`) | ✅ extracted | `VPK2WAD.TXT` documents texture extraction from VPK into WAD. |
| `TakeNoPrisoners_WavExtractor/` | ✅ cloned | Audio asset extraction. |
| `game-decomp-compendium/` | ✅ cloned | Index of decomp projects; source of further leads. |
| `vpkview_extracted/` | ✅ extracted | Delphi VCL viewer, Sprite/Texture/Sound tabs, BMP/WAV export. **MageSlayer-only** — not usable for TNP archives. |
| `mtools/` | ✅ recovered | BSP/BSPBIN/FACIFY/MID2STRM/VPACK/MNUGEN + 3ds Max plugins VMDEXP.DLE/VAMPED.DLU + MIPGEN + SPRCLIP.POC + `TOOLS.DOC`, which documents the whole asset pipeline. Wayback's CDX record was dangling; recovered from archive.org item `mageslayer-tnp-tools`. |
| `vpacksrc/` | ✅ recovered | Standalone `VPACK.CPP` — the VPK **writer**, for cross-checking the reader spec. |
| `hexen2/`, `quaketools/`, `heretic/`, `hexen/`, `necrodome-re/` | ✅ cloned | Engine lineage. `hexen2` (GPL, Raven's 1997 Quake engine) is the closest published relative; `necrodome-re` is low-confidence. Priors only — a different engine. |

### 1.3 Correlate findings with the original executable

Use recovered editor source code and documentation as reference material when analyzing the Take No Prisoners executable.

**Canonical analysis target:**

| Path | SHA-256 | Size |
|---|---|---|
| `research/bin/tnp_z_extract/tnp.exe` | `1b67aba5c321bef66dbc28b0d52025da2951c55dd727c70a5f029a83b04af92b` | 1,310,208 bytes |

Recovered from the InstallShield/self-extracting `TC/TNP/tnp.z` alongside `TNP.VPK`, `tnp.cfg`, and `demo1–3.dem`. **Correction to the earlier draft:** there is currently **no second game executable on disk** — the previously cited `TC/TNP.EXE` sibling build and its hash are unverified and must not be relied on. The likely origin of that claim: the bundled repack launcher `Take No Prisioners.bat` ends with `cd TC` / `start TNP.EXE`, so the distribution *expects* `TC/TNP.EXE`, but that file is absent from this copy — only `TC/TNP/tnp.z` carried the executable. Sibling-build comparison (demo vs. retail, GOG vs. 1997 CD) remains a Phase 1 task contingent on actually obtaining a differently-hashed binary; if one is obtained, run a **separate** retrokit analysis per binary and treat cross-build symbol matching as a hypothesis to validate, never as a shortcut.

Specifically investigate whether:

- Editor structures correspond to runtime structures.
- Editor entity definitions correspond to game entity representations.
- Map formats correspond to the game's level-loading implementation.
- Texture and model formats correspond to runtime resource loaders.
- Shared engine constants appear in the executable.
- Editor naming conventions can help identify otherwise unknown functions and global variables.

Any proposed correspondence must be validated against the actual game binary or runtime behavior.

### 1.4 Build a permanent reference library

Maintain a local research repository containing:

- Downloaded and inspected source repositories.
- Original source URLs and commit identifiers.
- Documentation and technical specifications.
- Recovered data structures.
- File-format definitions.
- Engine constants and enumerations.
- Function and subsystem mappings.
- Binary addresses supporting each finding.
- Confidence ratings and unresolved questions.

Preserve third-party licenses and attribution. Do not copy code into the reconstructed project without checking its licensing and provenance.

**Directory contract** (already created; keep it stable):

```
docs/                              this spec and project documentation
research/
  sources/                         cloned/extracted third-party sources (gitignored if licensed so)
  artifacts/                       downloaded archives + binaries (gitignored)
  web/                             archived web captures (filename = capture timestamp)
  bin/                             analysis targets (gitignored)
  notes/                           durable notes: toolchain.md, sources.md, formats/, findings/
  docs/ findings/                  scratch — promote durable material into notes/
unpacked/                          extracted VPK contents (gitignored)
TC/                                original game tree (gitignored)
tools/                             local helper scripts
```

Confirmed extraction inventory: `unpacked/TNP/` = 2169 files, `unpacked/MAPS/` = 23 files; all 2192 archive entries and offsets validated.

### 1.5 retrokit-driven analysis workflow

On the `retrokit` branch:

1. ✅ Install retrokit at the pinned commit; install Ghidra 12.x + JDK 21. (Ghidra 12.1.4 — 12.2 needs JDK 25.)
2. ✅ Run `retrokit doctor`; full output and versions recorded in `research/notes/toolchain.md`.
3. Create a fresh retrokit analysis for the canonical `tnp.exe`. Do not reuse analyses across differently-hashed binaries.
4. Import recovered structure/format definitions from `rtsource` and recomp metadata as **candidate** types and names only.
5. Apply retrokit's documented agent workflow (analysis → seed functions → decompile → name/type) for the subsystems that block the 3DS plan: level loading, BSP/geometry, texture and VPK resource loading, entity/model/animation formats, audio, and the game-loop/tick layer.
6. For each named function, record address, evidence, confidence, and the source that motivated the name.
7. Commit analysis state and notes to `retrokit`; promote only validated conclusions into `main` documentation.

### Mandatory deliverable

Before proceeding to large-scale decompilation, produce a **Vampire Engine Research Report** at `research/notes/VAMPIRE-ENGINE-RESEARCH-REPORT.md` containing:

1. Every relevant project discovered.
2. Every source repository successfully recovered.
3. A summary of the actual source code inspected.
4. Recovered structures and file formats.
5. Potential correlations with Take No Prisoners.
6. A list of findings that can directly accelerate binary reconstruction.
7. A list of unresolved research questions.

Do not consider Phase 1 complete until available editor source code has actually been retrieved and inspected, or its unavailability has been explicitly established.

---

## Status

### Completed
- REA disabled in project Kilo config; retrokit selected and its workflow/docs reviewed.
- VPK archives extracted and fully validated (`TNP` 2169, `MAPS` 23).
- Canonical `tnp.exe` recovered from `TC/TNP/tnp.z` and hash-verified.
- `take_no_prisoners-recomp`, wav-extractor, `game-decomp-compendium` cloned; `rtsource.zip` and `vpk2wad.zip` recovered, extracted, and inspected.
- Vampire Workshop index + tools pages archived to `research/web/`.
- Research directory skeleton created.
- `tnp-3ds` created as a **private** repo with `main` + `retrokit` pushed; `.gitignore` policy and this spec committed.

### Phase 1 complete (2026-11-29)
**Mandatory deliverable delivered:** `research/notes/VAMPIRE-ENGINE-RESEARCH-REPORT.md`.

Final agent pass added:
- **Remaining formats `confirmed`** — `.TEX` (one texture per file, 20-byte `miptex_t`, mip chain halves, 1033/1033 + 247/247 tile), `.SEQ` (v4, 24-byte frame records, **animations are singly linked frame lists** — the missing SEQ→SFD link), `.TBL` (flat 256-byte palette-index remap tints, all 13 decoded), `.LMP` (`colormap.lmp` 65×256, `transtbl.lmp` 256×256 blend, `redmap.lmp` 66×256), and the minor formats.
- **Loader validation** — `ParseVBMFile` `0x493f00` confirms the VBM layout and the face formula; resource chain `name → id → fseek/fread → CCompressor_Decompress` (in-memory index record is 76 B vs the 64 B on-disk record); zone allocator (40-byte header, `ZONEID 0x1d4a11`, first-fit, purge-on-OOM); **pcode interpreter found** — `PC_Interpret` `FUN_00455a40`, opcode order matches `RCCInstruction_t`, `PC_LoadObject` gates major 2 / minor 17, entity size 444. 14 names applied.
- **Audio settled** — `.MDS` is a Microsoft `mid2strm` RIFF/MIDS stream container (`fmt` = {384 PPQ, 4096 block, flags}) and **is** loaded by the game via WinMM MIDI streaming. Three independent audio subsystems with no unified mixer; 3D audio is vestigial. Correction: 425/427 WAVs are 8-bit — `ROCKS.WAV` and `SURVDETH.WAV` are 16-bit. 12 names applied.

### Queued (Phase 2)
- Netcode (`MSG_R*`/`W*`) and the actor/entity schema — the two largest un-mapped subsystems.
- Console/config and the `KV_`/`SC_`/`PC_` parser layer.

### Completed (agent pass 7, 2026-11-29)
- **mtools / asset pipeline** (`research/notes/mtools-findings.md`) — chain confirmed `VMDEXP → BSP → FACIFY → BSPBIN → VPACK`. The **shipping invocation** is `facify -i -c -l384 -L384` (from `FASTNC.BAT`/`FINAL.BAT`), not the defaults. `DEMO1.RA1` is provably `VMDEXP.DLE` output via a shared `emmisive` misspelling. Tool PE timestamps were re-read correctly (`TimeDateStamp` at `e_lfanew+8`); VPKView's 2032 date was discarded as unreliable.
- **VPACK writer** (`research/notes/formats/vpack-writer.md`) — `sizeof(packheader_t)` is **48, not 44**: `packDirPos − Σ filelen == 48` in both archives and `max(filepos+filelen) == packDirPos`, so there is **zero padding**. Codec is sentinel RLE, not DEFLATE. The compression allowlist is `.SFD`/`.TEX` only with a **>25 % savings gate**, which explains the census exactly (1184 = 590 TEX + 594 SFD). Title padding is **uninitialized stack** — both packs carry `"Pack File"` plus byte-identical stack residue, tying them to a single build run.
- **Audio provenance** — WAV authors Kevin Schilder (295) / Chia Chin Lee (110), authored in Sound Forge 4.0 and Cool Edit 1.51, `ICRD` dates 1994-08-03 → 1997-08-25; the 55 pre-1997 files are probable reused Raven assets. The `cue`-chunk loop-point hypothesis is **refuted** (they are Sound Forge markers; the only `smpl` chunk has `numSampleLoops=0`).
- **Lineage priors** (`research/notes/lineage-findings.md`) — WAD→VPK, QBSP→BSP/FACIFY/BSPBIN, `miptex`→`.TEX`, `mspriteframe_t`→`.SFD`, each labelled `hypothesis`/`probable` and kept separate from confirmed Vampire facts.
- Still open: the `.MDS` repeating 12-byte record is **not a flat struct** (three alignments tested, each leaves ~30 % invalid status nibbles), and whether `tnp.exe` loads `.MDS` at all.

### Completed (agent pass 6, 2026-11-29)
- **Workspace triage** (`research/notes/analysis/{coverage,module-map,rtti-classes,seed-validation,import-surface}.md`):
  - Coverage raised **3720 → 3981 functions** (95 entry gaps → 40 residual). **1185/1294 (91.6 %)** of recomp's code-start addresses have a function at the exact address; the remaining **105** are ready-made extra entries.
  - **Correction to the toolchain note:** the COFF symbol table is empty (`NumberOfSymbols=0`) and Ghidra finds **no line-number records**. The engine source names in the image come from **embedded assert/error/log strings**, so `retrokit modules` maps only 80/3981 functions. The full recovered source-name set is 11 engine `.c` files plus `tnp.c` and `userdef.c`.
  - **Architecture:** all 57 RTTI classes are MSVC CRT/STL — **the engine is C, not C++**. ~129 embedded `Name:` log strings name engine routines per subsystem (`MM_` zone, `MSG_R*`/`W*` netcode, `SEQ_`, `VP_`, `CON_`, `DISK_`, `CD_`/`DS_`/`SND_`, `KV_`/`SC_`/`PC_`).
  - **Anchor validation:** `main` `0x4B0920` confirmed as `WinMainCRTStartup`, real entry `WinMain` = `FUN_0047f7a0`; video-mode chooser and `acos`/`asin` confirmed as claimed; the claimed "bot-sight caller" `0x4AF60C` is **rejected** — it is CRT `log`/`log10`. 52 names applied.
  - Highest-value next targets recorded, led by `ParseVBMFile` `0x493f00` (11 KB map loader), `DISK_Load` `0x433660`, and the `MM_` zone allocator.

### Completed (agent pass 5, 2026-11-29)
- **Sibling-build analysis** (`research/notes/analysis/demo-sibling.md`) — the demo `tnp.exe` is an **earlier build**: link stamp **1997-07-20** vs retail **1997-09-24**, entry RVA `0x9AD70` vs `0xB0920`, SizeOfImage `0x225000` vs `0x300000`, **3489 vs 3720 functions**, 731,473 vs 817,299 code bytes.
  - **Retail-only imports:** `WSOCK32` (13 Winsock ordinals → TCP/IP) and `ADVAPI32` (3 registry APIs), plus +16 `KERNEL32` (CreateProcess/WinExec, shared memory, drive/CD enumeration) and +8 `USER32` (inter-window messaging, WaitForInputIdle). No demo-only DLLs.
  - **Retail-only features** (strings + imports + demo README agree): TCP/IP, modem and direct-connect networking; the **Red Orb Zone / Mplayer** online subsystem (external process + shared memory + registry); **co-op, Arsenal, and Capture-the-Crystal** modes; quick save/load; a dedicated server; CD copy-protection; extra territories/movies.
  - **Cross-build anchoring validated:** a string-xref signature (set of strings referenced in the decompiled body), corroborated by size and call degree, matched 10/10 hand-checked functions and 92.9 % size precision over 224 string-anchored pairs (162 fully agreeing anchors). Structural hashing alone is too brittle (**42.8 %**) because of codegen drift between the July and September builds — corroborate only. Address equality was never used, per §1.3.
- **Loose demo assets corroborate every existing spec** (`research/notes/formats/demo-samples.md`) — `.SFD` 379/379 tile, `.TEX` 247/247 conform, and `default.tex`, `default.tbl`, `vampire.pal`, `colormap.lmp`, `default.rpc` are **byte-identical** to the RLE-decompressed retail members, which independently validates the VPK RLE decoder. Content differs (demo `default.sfd` is a real 36×51 sprite where retail ships a 1×1 placeholder; retail `scripts.rpc` is larger) but no format was contradicted.

### Completed (agent pass 4, 2026-11-29)
- **`.SFD` format `confirmed`** (`research/notes/formats/sfd.md`) — Vampire **sprite frame definitions**: a flat array of independently sized, tightly cropped 8-bit indexed pixel frames, no magic/version/trailer.
  - Layout: `int32 frameCount`; `int32 frameOffset[i]` (absolute from file start); per frame `int16 width, height, originX, originY` then `width*height` row-major indexed pixels, **index 0 = transparent**.
  - Confirmed three independent ways: producer source (`mtools/SPRCLIP.POC`), consumer binary (`FUN_00438f10` frame lookup, `FUN_00434510`/`FUN_00435ac0` blitters, `FUN_0046fcb0` RLE == `CCompressor::Decompress`), and **650/650 shipped files tiling exactly**.
  - Census: 650 files (594 RLE / 56 stored), 6,730 frames, 26.06 M pixels, 50.7 % transparent, frame count 1–97, max dimension 625, 1955/6730 frames carry a negative origin. Content classes: creature/robot sprites, HUD icons, minimaps, full-screen images, and font glyph sheets.
  - Still open: frame→animation/view/action indexing (lives in the sprite/anim actor layer, not the file), the palette-binding path, and the `.SFD`-vs-`.TEX` consumption boundary.

### Completed (agent pass 2, 2026-11-29)
- **Format validation** (`research/notes/formats/validation.md`) — every recovered spec checked byte-by-byte against the shipped archives:
  - **VPK `confirmed`** — both archives, all 2192 index records in range; a re-implemented RLE decoder decompressed all **1184** compressed entries with 0 failures; compressed set is exactly `{TEX, SFD}`.
  - **VBM `confirmed`** (was hypothesis) — 23/23 maps; variable-length face records of size `42 + 5·nV + 3·nV·nD` tile exactly up to `bspOffset`; lightmaps sum to `fileSize`.
  - **TRI/`.ra` `confirmed` negative** — **zero** `.ra/.ra1/.ra2/.ra3/.tri` ship; shipped maps are `.VBM` only. The `.ra` grammar is editor-side.
  - **RCC/pcode** — object header `confirmed`, but the `rccobj.txt` 0.7 doc is **contradicted**: shipped `.RPC` objects are major **2** (`DEFAULT.RPC` 2.1, `SCRIPTS.RPC` 2.17), every service/string record has an **undocumented 2-byte field**, and extra name-keyed sub-tables exist.
  - **Corrections:** `.MDS` is **MIDI (RIFF/MIDS)**, not models; there are no `.MDL/.ACT/.SND`. `VPK` `title` is NUL-terminated, not zero-padded.
  - **Caveat:** `unpacked/TNP/` stores the 1184 compressed entries as **raw RLE blobs** — offsets are valid but content is not decompressed. Any `.TEX`/`.SFD` work must decompress first.
  - **Extension census (2192 entries / 79,244,780 B):** VBM 23/48.1 MB · SFD 650/12.5 MB · TEX 1033/10.2 MB · WAV 427/6.5 MB · MDS 21/944 KB · RPC 2/521 KB · SEQ 1 · LMP 3 · TXT 14 · TBL 13 · PAL 1 · CFG 1 · ME 1 · (none) 1 · AVI 1.
- **Canonical retrokit analysis** — `retrokit analyze` completed: **3720 functions**, 5.3 MB decompiled C, RTTI `classes.txt`, `strings.txt`, `fixups.txt`, `imports.txt` in `~/tools/ws/tnp_analysis/decomp/` (off-NAS, out of git).

### Completed (agent pass 1, 2026-11-29)
- **Toolchain** — Ghidra 12.1.4 + retrokit 0.2.1 installed, `retrokit doctor` PASS, PE facts for `tnp.exe` recorded (`research/notes/toolchain.md`).
- **Source inspection** — `rtsource`, `vpk2wad`, and recomp inspected with `file:line` citations → `research/notes/formats/{vpk,vbm,tri-ra,rcc-pcode}.md`, `rtsource-findings.md`, `recomp-findings.md`, `accelerators.md`.
- **Cross-validation** — the recomp project's target SHA-256 **matches** the canonical `tnp.exe`, and its `main() = 0x4B0920` equals the PE entry point RVA `0x000B0920` measured independently from the header. Two independent sources agree, so `main()` is `confirmed`.
- Noted: `game-decomp-compendium` contains **no** TNP/Vampire/Raven entries — generic methodology only.

### Blocked
- Original retail `TNP.mds`/`.mdf` disc image still unfound (archive.org advancedsearch + GitHub searched; only the demo ISO, the v1.2 patch, and the manual exist). Evidence: `research/notes/unresolved.md`.

### Resolved (agent pass 3, 2026-11-29)
- **`mtools` recovered** — the Wayback CDX record was **dangling** (all of `id_`/`if_`/plain return 404 "not archived"); retrieved instead from archive.org item `mageslayer-tnp-tools` (`artifacts/mtools.zip`, sha256 `f4ad9446…d085d`). Contains BSP, BSPBIN, FACIFY, MID2STRM, VPACK, MNUGEN, the 3ds Max plugins VMDEXP.DLE/VAMPED.DLU, MIPGEN, SPRCLIP.POC, a DEMO1 level, and **TOOLS.DOC**.
- **Asset pipeline documented** from TOOLS.DOC: Max exporter / VampEd / MAPPER → `.ra1`; BSP → `.ra2`; FACIFY → `.ra3`/`.rb3`; BSPBIN → `.vbm`; **SPRCLIP → `.sfd`** (sprite clip data, not sound or bitmaps); MIPGEN → `.tex`; SeqMan → `anims.seq`; MnuGen → `.mnu`; RCC → `scripts.rpc`. `MAPPER` is a 3ds Max plugin.
- **Steam guide recovered** — the earlier 429 was transient; a single retry returned HTTP 200 (`web/steam-guide-2995911675-20261129200334.{html,txt}`). Confirms Vampire as a heavily modified Quake 1, 20 levels, 4 damage types, IPX/DirectPlay multiplayer.
- **VPKView nested payload extracted** (InstallShield 4.x `_SETUP.1`, rejected by unshield/7z/cabextract; extracted under Wine) → Delphi VCL app with Sprite/Texture/Sound tabs and BMP/WAV export; **MageSlayer-only**, not TNP.
- **Sibling build obtained** — official demo CD (`artifacts/TNP_DEMO_I.ISO`) yields `research/bin/tnp_demo_extract/tnp.exe`, sha256 `c8f957685aa795292a6b8493a8cd2a27a88b9d0baa73da9717d90d545121014d`, 1,196,032 B vs retail 1,310,208 B. This satisfies the §1.3 precondition; it requires its **own** retrokit workspace. The demo also ships `.sfd`/`.tex`/`.mds`/`.tbl`/`scripts.rpc`/`Anims.seq`/`vampire.pal` **loose and uncompressed** — clean format ground truth.
- Also recovered: `vpack.exe` + `VPACK.CPP` source (the VPK **writer**), `VAMPIRETEX_PK3.zip` (443 PNG textures), and engine-lineage clones `hexen2` (GPL, Raven's 1997 Quake engine — closest published relative), `quaketools`, `heretic`, `hexen`, `necrodome-re` (low confidence).
- Checked and **rejected**: `richard-evans/vampire-workshop` (VAMPIRE micromagnetics, name collision); Dark Sun/Shadow Wars (SSI, not Raven).

## Next Move
1. ~~`git init`, add `.gitignore`, create private `tnp-3ds`, push `main`, branch `retrokit`.~~ **Done 2026-11-29.**
2. Install Ghidra + retrokit, run `retrokit doctor`, start the canonical analysis on `retrokit`, and log all evidence.
3. Merge agent findings into `research/notes/`, then write the Vampire Engine Research Report (§"Mandatory deliverable").
