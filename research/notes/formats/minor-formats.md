# Minor formats — `.CFG`, `.TXT`, `.ME`, extension-less, `.TBL` (census leftovers)

**Status:** `confirmed` (content class) — each file inspected directly; these are plain-text sidecar/config files plus the `.TBL` remap tables (full spec in `tbl.md`). None are binary containers.
**Evidence:** files under `unpacked/TNP/` (read-only) and the demo ISO tree; consumer references in `tnp.exe` decompile (`~/tools/ws/tnp_analysis/decomp/`).
**Provenance:** `validation.md` §0 (extension census), §5.6.
**Method:** direct byte inspection; throwaway Python under `/tmp/kilo/`.

These are the non-VPK-core classes from the `validation.md` §0 census: TXT 14, CFG 1, ME 1, (none) 1, TBL 13. One line each, then detail.

| ext | count | verdict | what it is |
|---|--:|---|---|
| `.CFG` | 1 | `confirmed` | plain-text engine/console config (`key value` per line) |
| `.TXT` | 14 | `confirmed` | plain-text sidecar data: localized string tables, texture-effect lists, and build logs |
| `.ME` | 1 | `confirmed` | MultiEdit 7.0 HUD/status layout resource text |
| (none) | 1 | `confirmed` | INI-style texture-set manifest (`TEXTURES\X`) |
| `.TBL` | 13 | `confirmed` | 256-byte palette-index remap / tint tables — **see `tbl.md`** |

---

## `.CFG` — engine config (1 file)

`LAN.CFG` (182 B): Quake-style plain-text console config, one `key value` per line, loaded by the console/`Com_Exec` config path. Observed keys: `cl_smoothcorrection 0`, `cl_smoothframes 1`, `cl_updatedelay 0`, `cl_clientsidecamera 0`, `cl_clientphysics 0`, `cl_deadreckon 0`, `cl_smoothoframes 1`, `cl_smoothocorrection 0`, `bandwidth 999999`. These are network/client cvars (the demo also ships a larger `userdef.cfg`, 2,122 B, same format). **Confidence: confirmed** (plain text, cvar names match the engine's `cl_*`/`bandwidth` console variables).

---

## `.TXT` — plain-text sidecars (14 files)

Three sub-kinds, all ASCII with `;` line comments:

1. **Localized string tables** — `id<TAB>"string"` records, loaded by the menu/PDD/text system. Files: `TEXT\MENU.TXT` (menu strings: `1 "ON"`, `2 "OFF"`, `5 …`), `TEXT\PDD.TXT` (PDD tabs: `1 "Weapon"`, `2 "Armor"`, …), `TEXT\PDDARMOR.TXT`, `TEXT\PDDENEMY.TXT`, `TEXT\PDDITEM.TXT`, `TEXT\PDDLINK.TXT` / `PDDLINK2.TXT` (PDD "computer link" story text), `TEXT\PDDWEAP.TXT`, `TEXT\CREDITS.TXT`, `TEXT\MUSIC.TXT` (song-number→track mapping). **Confidence: confirmed** (format and consumer string usage observed).
2. **Texture-effect / render config lists** — `;`-commented lists consumed by the renderer: `CLAMP.TXT` (`; name clamp type (U, V, UV)` then `grs03 UV` …) read by `InitClampTextures` (`0x004862e0`); `TEXT\LIQUID.TXT` (textures given the turbulent liquid effect) read via `PushScript("text\liquid.txt")` (`tnp_decompiled.c:109978`, cvars `liquidtex`/`liquidscrollu`/`liquidamps`/`liquidframes`/`liquidspeeds`/`liquidresids`). **Confidence: confirmed** (loader references located).
3. **Build/tool logs & notes** — not consumed at runtime: `TEX.TXT` (26,637 B, a map-scan build log: `Searching o:/test/tnp\MAPS for map files... Scanning bamc.vbm ...`), `SOUNDS\SFX LIST.TXT` (a developer note mapping engine sound names to source files). **Confidence: confirmed** (plain prose/log content).

---

## `.ME` — MultiEdit resource text (1 file)

`TEXT\STATUS.ME` (1,064 B): begins `@MULTI-EDIT VERSION 7.0` followed by `/`-delimited window/field descriptors (`/W=1/WNM=A/.../FN=O:\TEST\TNP\TEXT\PDDITEM.TXT/...`). It is a **MultiEdit 7.0** authored HUD/status-screen layout that references the `.TXT` string tables by path. Not a binary format; a text resource-definition file from Raven's MultiEdit tool. **Confidence: confirmed** (header + field syntax observed).

---

## extension-less — texture-set manifest (1 file)

`TEXTURES\X` (1,181 B): INI-style manifest of texture source files — `[Texture1]` / `NumFiles = 20` / `File0 = i:\GT\MAGESLAY\textest\mage\textures\VTEX00.PCX` / `File1 = …BOTTRI.TEX` / …. It is a **MIPGEN input list** (the `i:\gt\mageslay\textest\...` paths match `MIPGEN.POC:26` `DEFAULT_PATH`), i.e. a build-time texture-set descriptor, not a runtime asset. **Confidence: confirmed** (INI structure + path match to MIPGEN).

---

## `.TBL` — palette remap / tint tables (13 files)

256-byte palette-index remap tables (`remap[paletteIndex] → paletteIndex`) used as whole-screen/surface color tints (water, slime, blood, red-damage, gold, blue, char/contrast, identity). Full layout, loader, and per-table decode in **`tbl.md`**. **Confidence: confirmed.**

---

## Open questions

1. **`.TXT` string-table loader.** The exact parser for the `id<TAB>"string"` tables (id space, locale handling, `PDDLINK` vs `PDDLINK2` split) is not traced; only the file format and the `liquid.txt`/`clamp.txt` consumers are confirmed.
2. **`STATUS.ME` consumer.** Whether the engine parses `.ME` at runtime or it was pre-compiled into the HUD draw code (the `sfdHdr`/`animHdr`/`soundHdr` precache names suggest a compiled HUD) is unresolved.
3. **`TEXTURES\X` / `TEX.TXT` provenance.** Both are build artifacts left in the shipped pack; confirming they are never opened at runtime would require a full file-open trace in `tnp.exe`.
