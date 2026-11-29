# Take No Prisoners — Master Source / Reference-Library Inventory

**Project:** `tnp-3ds` — Phase 1 source recovery.
**Compiled:** 2026-11-29 (all retrieval dates below are 2026-11-29 unless noted).
**Evidence standard:** per `docs/PROJECT-SPEC.md` §0.4 — every row records provenance (URL + commit/SHA-256, or Wayback timestamp + digest). "Source vs binary-only" and "inspection status" are explicit. A correspondence between a recovered tool and the game binary is a **hypothesis** until validated against `tnp.exe`.

**Canonical analysis targets**
| Binary | Path | Size | SHA-256 |
|---|---|---|---|
| Retail `tnp.exe` (canonical) | `research/bin/tnp_z_extract/tnp.exe` | 1,310,208 | `1b67aba5c321bef66dbc28b0d52025da2951c55dd727c70a5f029a83b04af92b` |
| Demo `tnp.exe` (sibling build) | `research/bin/tnp_demo_extract/tnp.exe` | 1,196,032 | `c8f957685aa795292a6b8493a8cd2a27a88b9d0baa73da9717d90d545121014d` |

The demo binary is a **genuinely different build** (−114,176 bytes, different hash) recovered this session from `TNP_DEMO_I.ISO`. This satisfies the §1.3 precondition for a sibling-build (demo↔retail) comparison; treat cross-build symbol matching as a hypothesis to validate, never a shortcut.

---

## A. Core Take No Prisoners / Vampire-Engine artifacts

| Name | URL | Retrieved | Commit / SHA-256 | License | Contents | Source / binary | Inspection | Contributes |
|---|---|---|---|---|---|---|---|---|
| `rtsource.zip` → `sources/rtsource/` | thebaratusii.com/vampire/files/tools/rtsource.zip (Wayback `20240702220900`, digest `QKC3W7NNUE2EKAAMDGMH6MI4G5HXYDOZ`) | pre-existing; re-verified 2026-11-29 | `152d66a00f17498edc060e89b9d208f790d8a0dea15e85cf4ab1a4a162ff03d1` (168,384 B) | none stated (recovered Raven/Vampire editor source — inspection only, do not copy) | C++/C source for **BSP, BSPBIN, FACIFY, RCC-FREEZE, VPACK** (58 files). This **is** the "Mtools Source Code" listed on the Workshop tools page. | **Source** | extracted, inspected | Highest-value format reference: map-compiler chain (.ra1→.ra2→.ra3/.rb3→.vbm), VPK packing, script compiler (RCC). Directly names Vampire structures. |
| `mtools.zip` → `sources/mtools/` | archive.org item `mageslayer-tnp-tools`/mtools.zip (mirror of thebaratusii `files/tools/mtools.zip`) | 2026-11-29 | `f4ad94462d1261c327d18fe3a4c5c68b2cf0d9fda8158ef0c16e608d382d085d` (1,093,246 B) | none stated (Raven tools by James Monroe — inspection only) | Compiled Vampire tools: **BSP.EXE, BSPBIN.EXE, FACIFY.EXE, MID2STRM.EXE, VPACK.EXE, MNUGEN.EXE**; 3DS Max plugins **VMDEXP.DLE, VAMPED.DLU**; Autodesk Animator plugins **MIPGEN.POC, SPRCLIP.POC**; example level **DEMO1.RA1/DEMO1.VBM**; **TOOLS.DOC**; build BATs. | binary + docs | extracted, inspected (TOOLS.DOC read) | **Recovered this session** (Wayback copy was a dangling record — see unresolved.md). TOOLS.DOC documents the full asset pipeline (see §F). VMDEXP.DLE/VAMPED.DLU are the 3DS Max exporters **not** present in rtsource. |
| `TOOLS.DOC` extract | (member of mtools.zip) | 2026-11-29 | Word 6 doc, 17,408 B; text extract `notes/mtools-TOOLS.DOC.extract.txt` | (as mtools) | Authoritative Raven tool table: Vpack, Rcc, Exporter/VampEd/Mapper (Max plugins), Bsp, Facify, BspBin, SeqMan, SprClip, MipGen, MnuGen with input→output extensions. | doc | extracted | Defines the engine asset pipeline and the **MAPPER/VampEd/Exporter** Max plugins the spec asked about. |
| `vpk2wad.zip` → `sources/vpk2wad/` | thebaratusii `files/tools/vpk2wad.zip` (Wayback `20240702220857`, digest `J73EBVBGX3TLFDLYYDONIFTMAFXZ457R`) | pre-existing; re-verified | `30c9d415c6852dc1a614600133f258d8ff3c57ff411e50558f86ebd90f39a0ca` (60,569 B) | none stated (Bil Simser) | `VPK2WAD.TXT` + source: converts textures inside a `.VPK` to a Quake-compatible WAD. | source + doc | extracted, inspected | Documents VPK texture storage (MageSlayer variant). |
| `vpkview.exe` (installer) | thebaratusii `files/tools/vpkview.exe` (Wayback `20240702220905`, digest `2MD3L5LMT6IFJ34CI5SYU5TCIV6TQJQB`) | pre-existing; **re-verified byte-identical to Wayback raw** | `e602660281a9c984eccf3c2e12e10efe108a43e2b6afdf9d3dbd0af01f095cfe` (819,903 B) | freeware utility, no source | InstallShield 4.x SFX zip → SETUP.EXE + `_SETUP.1`/`_SETUP.LIB` (IS-Z compressed payload). | binary | extracted (see next row) | VPK viewer/extractor for **MageSlayer** (explicitly does **not** read TNP VPKs). |
| `vpkview_extracted/` (nested payload) | extracted from `vpkview.exe` via Wine+xdotool | 2026-11-29 | `VPKView.exe` `3aedceb31950ae546766933d376b39f06ce04fbc01f7c4070b42fd7b3ef280fd` (365,568 B) | freeware, no source | **VPKView.exe** (Delphi VCL), **vpkview.txt** (author doc), SETUP.INI (build metadata). | binary + doc | **extracted & inspected this session** | UI: Sprite/Texture/Sound TabSheets + ListBoxes; exports sprites/textures→BMP, sounds→WAV. Confirms VPK stores sprites/textures/sounds. Built Borland C++/VCL, v1.0, Bil Simser. |
| `VAMPIRETEX_PK3.zip` | thebaratusii `files/tools/VAMPIRETEX_PK3.zip` (Wayback `20240702220903`, digest `VVRVCLF677JPB7LJAMFPPFQPQJP5H7JA`) | 2026-11-29 | `3dfcf1cf2bfb66465851d8edc42f9f7d8a4703acd324a6e48f0a94028dc37d63` (10,756,422 B) | derived from game assets — not redistributable | `TNP.pk3` (443 PNG textures), `TNP_DEMO.pk3`, `MAGE.pk3`, `MAGE_DEMO.pk3`, README. Textures extracted via VPK2WAD. | binary (converted textures) | extracted, listed | **New this session.** Decoded TNP/MageSlayer texture set (VPK→PNG) — reference for texture format/palette work. |
| `vpack.exe` / `vpacksrc.zip` → `sources/vpacksrc/` | archive.org `mageslayer-tnp-tools` | 2026-11-29 | exe `c8f43f64461c06e930a67a0f96851058f7bea01c41b7772c2531770374a0e471` (80,384 B); src `e5fc5fd3099d70b9d76b8736fe12721268a38bfbae419e33b66f5f22b2bf8c65` (7,958 B) | none stated | Standalone VPACK console exe + fuller `VPACK.CPP` (25,869 B) + .dsp/.dsw. | source + binary | extracted | Independent VPK packer source (complements rtsource/vpack). |
| `take_no_prisoners-recomp/` | github.com/mxvisor/take_no_prisoners-recomp | pre-existing | `6b2576233e511f01ed8fc33c0f6e25082428ec23` | see repo | Recompilation effort; LLASM metadata + hook points. | source | cloned | Primary correlation reference to `tnp.exe`. |
| `TakeNoPrisoners_WavExtractor/` | github.com/MattFiler/TakeNoPrisoners_WavExtractor | pre-existing | `6e9f123b8362748f5e03012ad291e89e6e049c56` | see repo | Audio asset extraction from TNP. | source | cloned | Sound/asset container layout. |
| `game-decomp-compendium/` | github.com/madpai/game-decomp-compendium | pre-existing | `e5e035b12062c4b0a3796919046cc104f14b0704` | see repo | Index of decomp projects. | index | cloned | Lead source. |

## B. Engine-lineage reference source (Raven / id — cloned this session)

Vampire is a heavily-Quake-modified engine (corroborated by the Steam guide, §E). These give the closest engine relatives and the Quake toolchain that Vampire's BSP/FACIFY descend from. **Leaked/released proprietary source — inspection only; do not copy into reconstructed code without a license check.**

| Name | URL | Commit | License | Contents | Contributes |
|---|---|---|---|---|---|
| `hexen2/` | github.com/videogamepreservation/hexen2 | `eac5fd50832ce2509226761b3b1a387c468e7a50` | GPL v2 (`gnu.txt`; Raven's official Hexen II source release) | Hexen II (Raven, 1997) `H2W`/`H2MP` game source on the **Quake engine** — closest released relative to Vampire. | Quake-engine game architecture as Raven structured it, same year as TNP. |
| `quaketools/` | github.com/videogamepreservation/quaketools | `c0d1b91c74eb654365ac7755bc837e497caaca73` | id-released (verify `qutils/COPYING`) | `qutils` (QBSP, VIS, LIGHT, TEXMAKE, SPRGEN, MODELGEN, BSPINFO, QLUMPY), `qcc`, `QuakeEd`. | Direct analogue of Vampire BSP/FACIFY/BSPBIN/MIPGEN/SPRCLIP/VPACK chain; BSP/texture/asset formats. |
| `heretic/` | github.com/videogamepreservation/heretic | `50847a3c42b0036ac8d9aadcb283cdce8ccfc0b8` | released id-Tech-1 source (no SPDX) | Heretic (Raven 1994) source. | Raven's id-Tech-1 modding patterns (engine-reuse style). |
| `hexen/` | github.com/videogamepreservation/hexen | `9164cc6e0fd1f38b49d58070f062dc18a329ddc6` | released id-Tech-1 source (no SPDX) | Hexen: Beyond Heretic (Raven 1995) source. | Same; ACS scripting style vs Vampire RCC scripts. |
| `necrodome-re/` | github.com/Spastic-Dev/reverse-engineering-necrodome | `4f6316d8cdf29aec2a70cbed4b896dd79d6fa812` | none | Python: `NecroExtract.py`, `NecroMap2OBJ.py`, `hsi.py`, `hsi2png.py`. | **Low confidence** — scripts are self-described "hypothetical"/LLM-generated (magic `HSI `, assumed headers). Treat as unvalidated leads, not format truth. |

## C. Game distributions (binary-only, gitignored — not redistributable)

| Name | URL | Retrieved | SHA-256 | Contents | Status |
|---|---|---|---|---|---|
| `TNP_DEMO_I.ISO` | archive.org `cdrom-take-no-prisoners-demo` | 2026-11-29 | `a0cb7c00a06144daec46fb7b2019f7911aec2f6f43d2c1b...` (47,173,632 B) | Official TNP **demo** CD (v1.0, 1997-07-21, Red Orb/Broderbund). `data32/tnp.exe` (sibling build) + **loose native format files**: `default.tex/.sfd/.mds/.tbl`, `scripts.rpc`, `Anims.seq`, `vampire.pal`, `colormap.lmp`, `redmap.lmp`, `maps/ sprites/ sounds/ textures/ fonts/ music/`. | extracted; demo exe saved to `bin/tnp_demo_extract/`. **Native format samples** available from ISO for format RE. |
| `setup_take_no_prisoners_1.2_(85455).exe` | archive.org `setup_take_no_prisoners_1.2_85455` | lead (not downloaded) | (121,946,824 B) | Official v1.2 patch — may contain an updated `tnp.exe` (third build). | **Lead** — candidate for a third sibling binary. |
| `manual_20250712` (TNP manual) | archive.org `manual_20250712` | lead (not downloaded) | `Manual.pdf` 5.3 MB + OCR `Manual_djvu.txt` | End-user manual (OCR text available). | **Lead** — low engine value; controls/lore. |
| MageSlayer / Necrodome demos | thebaratusii `files/sharew/*` (CDX digests recorded) | leads (not downloaded) | see unresolved.md | `magedemo.zip`, `MAGESLAY_6_7_1997.zip`, `NECRDOME_E3.zip`, `NECRO_1996-08-21_both.zip`, `necro_sw.exe`, `necro_sw_40.exe`, `nswpatch.exe`, `files/ms/patches/mage11.exe`. | **Leads** — engine-predecessor binaries (MageSlayer VPKs are what VPKView reads). |

## D. Web captures (`research/web/`)

| File | Source | Provenance | Value |
|---|---|---|---|
| `vampire-tools-20250824165859.html` | thebaratusii Vampire Workshop tools page | Wayback `20250824165859` | Tool catalogue + descriptions (pre-existing). |
| `vampire-index-20250824170129.html` | Workshop index | Wayback `20250824170129` | Site map (pre-existing). |
| `vampire-tut_gettingstarted-20250902171542.html` | Workshop mapping tutorial | Wayback `20250902171542` (raw, gunzipped) | **New.** Modern mapping workflow: 3DS Max 1.2 + VMDEXP.DLE/VAMPED.DLU, MilkShape .OBJ→.3DS, UDB/TrenchBroom→.OBJ, PK3 textures. |
| `vampire-tutorials-20240702222739.html`, `vampire-tnp_misc-20240702222751.html`, `vampire-gamedemos-20240702222729.html`, `vampire-links-20240702222743.html`, `vampire-news-20240702222727.html` | Workshop sub-pages | Wayback (raw) | **New.** gamedemos page = Necrodome/MageSlayer demo list; links page = external leads (GOG/Steam, archived ravensoft.com, raven-05.narod.ru). |
| `steam-guide-2995911675-20261129200334.{html,txt}` | steamcommunity.com guide "A Guide to San Antonio" | live HTTP 200 (prior 429 was transient) | **New.** Player guide; engine-relevant: "Vampire Engine = heavily modified Quake 1"; 20 levels/factions; **4 damage types (Fire/Energy/Impact/+1)**; enemy damage immunities; IPX/TCP multiplayer, `dplayx.dll`, IPXWrapper. |

## E. Leads found, checked, and excluded

- `richard-evans/vampire-workshop` (GitHub, 21★) — **name collision**: VAMPIRE micromagnetics code (magnetic-materials simulation), unrelated to the Raven Vampire Engine. Rejected.
- **Dark Sun / Shadow Wars** — SSI 1993 tactical title, **not** a Raven/Vampire-engine game; no engine relevance. Excluded from the spec's "related Raven titles" list.
- GitHub searches for `dark sun shadow wars`, `take no prisoners demo`, `vampire workshop` (engine sense) returned no additional relevant repos.

## F. Recovered engine-pipeline knowledge (from `TOOLS.DOC` + tool descriptions)

Authoritative Raven asset pipeline (James Monroe, `TOOLS.DOC`):

| Tool | Input | Output | Role |
|---|---|---|---|
| Exporter (Max plugin) | 3DS Max files | `.ra1` | Export geometry to text (triangles) |
| VampEd (Max plugin) | `services.txt` | — | Manage services to create actors in Max |
| Mapper (Max plugin) | textures | — | Apply/align textures on Max objects |
| Bsp | `.ra1` | `.ra2` | BSP tree from triangles |
| Facify | `.ra2` | `.ra3`, `.rb3` | Quads from triangles + lighting |
| BspBin | `.ra3`, `.rb3` | `.vbm` | Combine text+binary → **Vampire Binary Map** |
| Vpack | all resources (maps/text/graphics/sound/music/data) | `.vpk` | Pack all game resources into one file |
| Rcc | scripts `.s`, `.sh` | `scripts.rpc` | Compile scripts to object file |
| SeqMan | `Editor.rsm` | `anims.seq`, `anims.h` | Define sound properties, create animations |
| SprClip (Autodesk Animator) | `.flc` | `.sfd` | Clip flic → sprite file |
| MipGen (Autodesk Animator) | `.flc` | `.tex` | Clip graphics → texture file |
| MnuGen | `.mtx` | `.mnu` | Compile menus (MageSlayer) |
| MID2STRM | `.MID` | `.MDS` | Convert MIDI → music stream |

Native format extensions observed in the demo data: `.tex` (textures), `.sfd` (sprites), `.mds` (music), `.tbl` (tables), `.rpc` (compiled scripts), `.seq`/`.h` (animations), `.pal`/`.lmp` (palettes/colormaps), `.vbm` (maps), `.vpk` (archive).

---

**Vault consultation:** Obsidian MCP (`obsidian_search_notes`) was used read-only. No prior Take No Prisoners / Vampire Engine project exists in the vault. Two applicable methodology patterns found: `30-architecture/patterns/difference-adjacent-engine-generations-to-recover-a-file-format` (directly applicable — recover Vampire formats by differencing MageSlayer/Necrodome/Hexen II) and `30-architecture/patterns/hardcoded-per-title-asset-names-break-engine-reuse`.
