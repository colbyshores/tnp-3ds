# Format spec validation against shipped TNP data

**Purpose:** empirically validate the recovered format specs in this directory (`vpk.md`, `vbm.md`, `tri-ra.md`, `rcc-pcode.md`) against the actual shipped game data, byte-by-byte. Per PROJECT-SPEC §0.4, every claim records evidence, confidence, and what remains open.

**Method:** throwaway Python under `/tmp/kilo/` (not committed) parsed the raw archives and the extracted trees. All game data treated read-only.

**Evidence corpus (read-only):**
- `TC/TNP.VPK` = 31,272,814 B, `TC/MAPS.VPK` = 48,112,350 B (raw).
- `unpacked/TNP/` (2169 files), `unpacked/MAPS/MAPS/` (23 `.VBM`).
- `research/bin/tnp_z_extract/tnp.exe`, `TC/DEMO1-3.DEM`.

**Confidence vocabulary** (per §0.4): `confirmed` / `probable` / `hypothesis`; verdicts used here: `confirmed` / `probable` / `contradicted` / `unverifiable`.

---

## 0. Extension census (both archives, from the pack index)

Combined `TNP.VPK` (2169) + `MAPS.VPK` (23) = **2192 entries**, matching PROJECT-SPEC §1.4. `bytes` = sum of index `filelen` (stored, possibly compressed length). `compressed` = entries with index `compresstype==1`.

| EXT | count | bytes | compressed | class |
|-----|------:|------:|-----------:|-------|
| VBM | 23 | 48,110,830 | 0 | runtime map |
| SFD | 650 | 12,543,356 | 594 | sprite/font data (undocumented header) |
| TEX | 1033 | 10,174,838 | 590 | mip texture (`rmiptex_t`) |
| WAV | 427 | 6,539,860 | 0 | PCM sound (RIFF/WAVE) |
| MDS | 21 | 944,372 | 0 | MIDI music (RIFF/MIDS) |
| RPC | 2 | 520,710 | 0 | compiled pcode (`RCC-OBJ`) |
| SEQ | 1 | 123,444 | 0 | animation seq (`.seq` magic) |
| AVI | 1 | 115,682 | 0 | video (RIFF/AVI) |
| LMP | 3 | 99,072 | 0 | colormap/lightmap tables |
| TXT | 14 | 66,093 | 0 | text |
| TBL | 13 | 3,328 | 0 | byte tables |
| (none) | 1 | 1,181 | 0 | `TEXTURES\X` INI text |
| ME | 1 | 1,064 | 0 | `TEXT\STATUS.ME` MultiEdit text |
| PAL | 1 | 768 | 0 | `VAMPIRE.PAL` 256×3 palette |
| CFG | 1 | 182 | 0 | `LAN.CFG` text config |
| **total** | **2192** | **79,244,780** | **1184** | |

No `.ra`/`.ra1`/`.ra2`/`.ra3`/`.tri`/`.rcc`/`.MDL`/`.ACT`/`.SND` exist anywhere in either index or the extracted trees (see §3, §5).

---

## 1. VPK container (`vpk.md`)

### 1.1 Header layout — **confirmed**
Evidence: `TNP.VPK` bytes 0..47 and `MAPS.VPK` bytes 0..47.

| Field | spec | TNP.VPK observed | MAPS.VPK observed |
|---|---|---|---|
| `title[34]` @0 | NUL-padded | `b'Pack File\x00'` + non-zero tail | identical |
| `oneahex` @34 | `0x1A` | `0x1A` | `0x1A` |
| `marker[3]` @35 | `"VPK"` | `b'VPK'` | `b'VPK'` |
| `versionMajor` @38 | 1 | 1 | 1 |
| `compression` @39 | 0/1 | **1** | **1** |
| `packDirPos` @40 | — | 31,133,998 | 48,110,878 |
| `packDirLen` @44 | — | 138,816 | 1,472 |

- `filesize - packDirPos == packDirLen` for both (31,272,814−31,133,998=138,816; 48,112,350−48,110,878=1,472). **confirmed.**
- `packDirLen % 64 == 0`; `totalFiles = packDirLen/64` = 2169 / 23. **confirmed.**
- Open question from `vpk.md` ("whether any shipped pack uses `compression==1`") → **resolved: both shipped packs set `compression==1`.**

**Minor contradiction (cosmetic):** spec calls `title` "NUL-padded". Observed bytes after the NUL are uninitialized garbage (`64 00 D8 F8 64 00 00 01 ...`), identical in both packs — i.e. NUL-**terminated**, not zero-**padded**. The reader uses NUL-termination so this is harmless, but a strict "pad with zeros" reader assumption is wrong.

### 1.2 Index records (64 B) — **confirmed**
Evidence: all 2192 records parsed. `name[55]` NUL-terminated with `\` path separators (e.g. `FONTS\CONSOLE.SFD`), `compresstype` @55, `filepos` @56, `filelen` @60. **0 records** had `filepos`/`filelen` out of archive range. **confirmed.**

### 1.3 Compression set = {SFD, TEX} only — **confirmed**
Evidence: tabulated `compresstype` vs extension across all 2192 entries.
- Extensions with any `compresstype==1`: **exactly `{SFD, TEX}`.**
- TEX: 590 compressed / 443 stored. SFD: 594 compressed / 56 stored. Every other extension: 0 compressed.
- The "only compressed when it beats 25%" rule is corroborated by the stored SFD/TEX (443 TEX + 56 SFD that did not win). **confirmed.**

### 1.4 RLE scheme (sentinel + 0x97) — **confirmed**
Evidence: re-implemented `CCompressor::Decompress` (`vpack.cpp:865-912`) and ran it over all **1184** compressed entries in `TNP.VPK`.
- All 1184: `sentinel<=7`, `input[1]==1`, produced exactly the dword at `filepos+2` (`oSize`), and terminated with `0x97`. **0 failures.**
- Sentinel histogram spans all buckets 0..7 (e.g. {0:2,1:248,2:69,3:191,4:76,5:328,6:54,7:216}).
- Sample `CONSOLE.SFD`: stored bytes `01 01 10 FA 00 00 … 97` → sentinel=1, marker=1, `oSize=0xFA10=64016`, terminator `0x97`. **confirmed.**
- `List` reading uncompressed size as dword at `filepos+2` (`vpack.cpp:718-719`): **confirmed** (that dword == produced length for all 1184).

### 1.5 Side-finding about `unpacked/` — **contradiction of an implicit assumption**
The 985 **stored** entries match `unpacked/TNP` byte-for-byte, but the 1184 **compressed** entries' extracted files are the **raw compressed blobs**, not decompressed data (e.g. `unpacked/TNP/CONSOLE.SFD` is 22,726 B = the compressed length, not 64,016 B). So the prior extraction validated offsets/lengths but did **not** run the RLE decoder. Any downstream tool reading `unpacked/` must decompress `compresstype==1` files itself. `MAPS.VPK`↔`unpacked/MAPS` matched 23/23 (all stored).

---

## 2. VBM runtime map format (`vbm.md`)

### 2.1 Header — **confirmed**
Evidence: first 108 B of all 23 `unpacked/MAPS/MAPS/*.VBM`.
- Magic `"VBM "` (trailing space) in **23/23**.
- `majorVersion=10`, `minorVersion=5` in **23/23** (no 10.x drift, no v11).
- `fileSize` (offset 8) == actual file size in **23/23** → header size and "fileSize includes header" both confirmed.
- `collDataOffset` (offset 104) == **-1** in **23/23** → confirms the spec note that bspbin writes `-1` and `vbmcoll` fills it in a 10.5→11 pass. TNP ships **pure 10.5**, no collision data.

### 2.2 Variable-length face records + full section tiling — **confirmed (strong)**
Evidence: parsed every section using the `OutputModel` write order (`bspbin.c:973-1265`) and the documented record layouts, then checked each section's computed end equals the next section's recorded offset, for all 23 maps:

`texNames→kv→verts→planes→texSystems→faces→bsp→actors→polys→dimmers→dimMaps→lightMaps→dimLightMaps`

- **faces_end == bspOffset in 23/23** — this is the decisive test of the variable-length face record (`42 + 5·nVerts + 3·nVerts·nDimmers` bytes; plane/flags/texSys/nVerts, vertex indices, vertex colors, `-nDimmers`, dim colors, lightmap tex/samplesU/samplesV, 5 floats, back-patched lightmap offset).
- `bsp_end == actorOffset` (BSP node = 44 B: 12 shorts + 10 float-as-short) in 23/23.
- Actor variable records (`int polyIndex, 3 float, int kvCount, kvCount·int`) tile to `polyOffset` in 23/23.
- Lightmaps + dim-lightmaps sum to exactly `fileSize` in 23/23 (nLightMaps == faceCount; dim-lightmap size = lightMaps[dimMap.faceIndex] size).

**ALL MAPS FULLY TILE FILE: True.** The on-disk VBM layout in `vbm.md` is **confirmed** end-to-end, not just the header.

### 2.3 Per-map VBM header dump

| map | magic | maj | min | fileSize | tex | vert | plane | face | bsp | actor | poly | dimmer | dimMap | coll |
|---|---|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| BAMC.VBM | VBM␣ | 10 | 5 | 2,602,097 | 158 | 15179 | 2624 | 11733 | 6046 | 357 | 98 | 0 | 0 | -1 |
| CAMPUS.VBM | VBM␣ | 10 | 5 | 2,694,683 | 210 | 18623 | 3403 | 13137 | 7358 | 257 | 67 | 0 | 0 | -1 |
| CATHEDRA.VBM | VBM␣ | 10 | 5 | 1,571,814 | 97 | 10139 | 2470 | 7401 | 4470 | 222 | 38 | 0 | 0 | -1 |
| COLOSSUS.VBM | VBM␣ | 10 | 5 | 1,511,063 | 73 | 9656 | 2037 | 6642 | 3862 | 123 | 16 | 0 | 0 | -1 |
| COMPANY.VBM | VBM␣ | 10 | 5 | 2,711,547 | 124 | 15839 | 3065 | 12269 | 6591 | 275 | 69 | 1 | 65 | -1 |
| DOME.VBM | VBM␣ | 10 | 5 | 2,210,680 | 130 | 17179 | 3334 | 11051 | 6714 | 298 | 109 | 0 | 0 | -1 |
| DOWNTOWN.VBM | VBM␣ | 10 | 5 | 2,535,507 | 215 | 14327 | 2672 | 9425 | 5175 | 389 | 68 | 0 | 0 | -1 |
| GENERATE.VBM | VBM␣ | 10 | 5 | 2,074,617 | 66 | 8058 | 1330 | 6545 | 2911 | 116 | 27 | 1 | 103 | -1 |
| ILABS.VBM | VBM␣ | 10 | 5 | 1,566,779 | 126 | 9266 | 2162 | 6557 | 3842 | 258 | 48 | 0 | 0 | -1 |
| KAW1.VBM | VBM␣ | 10 | 5 | 358,371 | 32 | 1441 | 219 | 1132 | 470 | 79 | 11 | 0 | 0 | -1 |
| KAW2.VBM | VBM␣ | 10 | 5 | 617,780 | 33 | 2662 | 503 | 2093 | 982 | 170 | 19 | 0 | 0 | -1 |
| KAW3.VBM | VBM␣ | 10 | 5 | 334,525 | 54 | 1678 | 409 | 1343 | 671 | 131 | 33 | 0 | 0 | -1 |
| MALL.VBM | VBM␣ | 10 | 5 | 2,498,089 | 206 | 15908 | 2823 | 10866 | 6087 | 314 | 88 | 0 | 0 | -1 |
| MCC.VBM | VBM␣ | 10 | 5 | 2,334,507 | 85 | 14285 | 2771 | 11493 | 5960 | 282 | 28 | 0 | 0 | -1 |
| MDEPOT.VBM | VBM␣ | 10 | 5 | 2,773,588 | 156 | 13919 | 2851 | 9956 | 5276 | 421 | 93 | 0 | 0 | -1 |
| MISSION.VBM | VBM␣ | 10 | 5 | 2,351,088 | 207 | 14584 | 3212 | 10731 | 5782 | 373 | 93 | 0 | 0 | -1 |
| NUCLEAR.VBM | VBM␣ | 10 | 5 | 2,412,505 | 120 | 13916 | 4614 | 11111 | 6992 | 326 | 68 | 0 | 0 | -1 |
| PRISON.VBM | VBM␣ | 10 | 5 | 2,044,969 | 145 | 13105 | 2792 | 10172 | 5568 | 459 | 129 | 0 | 0 | -1 |
| PROVING.VBM | VBM␣ | 10 | 5 | 2,251,636 | 98 | 11503 | 2174 | 8932 | 4604 | 262 | 92 | 0 | 0 | -1 |
| RIVER.VBM | VBM␣ | 10 | 5 | 2,705,679 | 190 | 17498 | 3805 | 11825 | 7200 | 381 | 55 | 0 | 0 | -1 |
| SEWER.VBM | VBM␣ | 10 | 5 | 2,903,576 | 117 | 18945 | 4430 | 11699 | 7237 | 339 | 62 | 0 | 0 | -1 |
| TRANSIT.VBM | VBM␣ | 10 | 5 | 2,487,825 | 141 | 15708 | 2223 | 10364 | 5649 | 484 | 65 | 0 | 0 | -1 |
| ZOO.VBM | VBM␣ | 10 | 5 | 2,557,905 | 191 | 16409 | 2478 | 10513 | 5401 | 361 | 84 | 0 | 0 | -1 |

Only COMPANY and GENERATE carry dimmers (dimmerCount=1, dimMapCount=65/103); all others have zero dimmers/dimMaps.

**Open:** the spec's runtime-vs-on-disk "ptr vs index" note (`bspbin.c:60,66,72`) is a runtime concern; on-disk form uses indices/offsets as validated. Confirming the game's loader semantics still needs `tnp.exe` disassembly.

---

## 3. TRI / `.ra` grammar (`tri-ra.md`)

### 3.1 Shipped artifacts — **confirmed (negative result)**
Evidence: searched both pack indices (2192 names) and both extracted trees for extensions `ra/ra1/ra2/ra3/tri/rcc`.
- **Matches: NONE.** No `.ra`/`.ra1`/`.ra2`/`.ra3`/`.tri` ship in TNP.
- Shipped maps are **`.VBM`** only (23 files, §2). The `.ra`/TRI grammar is editor/compile-time interchange (`bsp`→`facify`→`bspbin`), never shipped. This resolves the open question in `tri-ra.md` ("likely not — shipped maps are `.vbm`") → **confirmed.**

### 3.2 Grammar itself — **unverifiable from shipped data**
The text grammar, binary sidecar (`!`-prefixed tables), and `.ra3` table titles cannot be validated against shipped data because no such file ships. Confidence stays at the spec's existing `confirmed` (from recovered reader/writer source) but gains **no** shipped-data corroboration. To validate, recover a `.ra3` from an editor sample or the `bsp`/`facify` writers.

---

## 4. RCC / pcode VM (`rcc-pcode.md`)

### 4.1 Location of pcode assets — **confirmed**
Evidence: `RCC-OBJ` magic scan.
- `.RPC` files are the shipped compiled pcode objects: `DEFAULT.RPC` (150,929 B) and `SCRIPTS.RPC` (369,781 B) both begin `52 43 43 2D 4F 42 4A 00` = `"RCC-OBJ\0"`. No `.rcc` extension ships; the shipped extension is **`.RPC`**.
- `tnp.exe` contains the literal string `"RCC-OBJ\0"` at file offset **1,134,264** (inside a string table, adjacent to `"PCsav"` and `"----Strings-------"`), consistent with the loader's magic check — supports the `accelerators.md` AOB anchor.
- Demos (`DEMO1-3.DEM`) and `MAPS.VPK` contain no `RCC-OBJ`.

### 4.2 Object header + version discrepancy — **contradicted (doc) / confirmed (header)**
Evidence: bytes 8..19 of each `.RPC`.

| file | magic | major | minor | infoTableOffset |
|---|---|--:|--:|--:|
| DEFAULT.RPC | RCC-OBJ\0 | **2** | **1** | 132,639 |
| SCRIPTS.RPC | RCC-OBJ\0 | **2** | **17** | 323,403 |

- `rccobj.txt` doc claims major **0** / minor **7** → **contradicted** by shipped data (major is 2).
- `rccobj.h` `OBJECT_MAJOR_VERSION 2` / `OBJECT_MINOR_VERSION 17` → **confirmed** by `SCRIPTS.RPC` (2.17).
- New finding: shipped objects are **not a single version** — `DEFAULT.RPC` is **2.1**, `SCRIPTS.RPC` is **2.17**. So minor varies per object; a loader must accept minor ≥ some floor, not pin to one value. The spec's "confirm which version TNP ships" → **resolved: major 2, minor 1..17.**

### 4.3 Info table layout — **contradicted (doc incomplete)**
Evidence: parsed the service table at `infoTableOffset`.
- Service table = `count` then per service `name\0` + `pcode address (4 B)` + an **undocumented 2-byte field**. The doc (`rccobj.txt:13-31`, describing 0.7) lists only `name\0` + 4-byte address. The extra 2-byte field is present in every shipped service record (e.g. `gasSpray` addr=626 extra=0x0001; `cobain` addr=2184 extra=0x000A).
- Service names are real game scripts: `gasSpray, dropsSpray, cobain, corpse, Teleport, AmbientSound, BabySphere, Beret, …` (215 services in DEFAULT.RPC, 345 in SCRIPTS.RPC).
- After the service table the shipped info table contains **additional name-keyed tables** (e.g. `SearchItems`, `SearchWeapons`, each `name\0`+4-byte addr+2-byte field) before the string heap — the doc's simple "string table = count + 4-byte addresses" does **not** match the shipped 2.x layout.
- A string heap is present immediately before the info table (NUL-terminated `IDS_*` strings, e.g. `IDS_stealth`, `IDS_tnpport`, `IDS_wtrdrip4`).

### 4.4 Opcode enum sampling — **probable**
Evidence: parsed the `RCCInstruction_t` enum from `rccobj.h` (139 `I_*` opcodes, `I_NOP=0 … I_END`). At several service entry addresses the first opcode byte decodes to a valid documented instruction (`I_CALL`, `I_EXSI`, `I_EXMI`, `I_PSHIW`, `I_BAND`). Full disassembly was **not** attempted (operand-size table not applied), so opcode semantics are **probable**, not confirmed. The routine-frame "2 DWORD" convention (`rccobj.txt:40-48`) did **not** hold at service entry points (first bytes are instructions, not a locals/argc frame) — the frame is a caller-side construct, not stored at the service address.

**Open:** full pcode disassembly + the semantics of the undocumented 2-byte per-record field + the exact set/order of info-table sub-tables in 2.17.

---

## 5. Textures / models / audio / other classes

### 5.1 `.TEX` — `rmiptex_t` — **confirmed**
Evidence: decompressed `DEFAULT.TEX` (stored compressed, `oSize=5460`). Header `short width=64, short height=64, int texOfs[4]=(20,4116,5140,5396)` — matches `rmiptex_t {short width; short height; int texOfs[MAX_MIPS]}` (`vr_defs.h:104-109`), MAX_MIPS=4. Across all 1033 TEX the `(width,height)` values are powers of two (64×64 ×341, 128×128 ×323, 256×128 ×82, 32×32 ×74, …), consistent with `STANDARD_WIDTH/HEIGHT=64`. **confirmed.**

### 5.2 `.WAV` — RIFF/WAVE PCM — **confirmed**
Evidence: all **427** `.WAV` are `RIFF….WAVE`. Uniform format census: `audiofmt=1 (PCM), channels=1, rate=11025, bits=8` for all 427. Confirms `vpk.md`/`WavExtractor` claim that sound blobs are uncompressed PCM WAV. **confirmed.**

### 5.3 `.MDS` — **contradiction of the task's model assumption; format identified**
Evidence: all **21** `.MDS` are `RIFF….MIDS` (Standard MIDI File in a RIFF/MIDS container). `.MDS` = **MIDI music**, not models. There are **no `.MDL`/`.ACT`/`.SND`** files in the shipped data. Model/actor geometry lives inside `.VBM` (actors/polys) and animation in `.SEQ`. The task's "`.MDL`/`.ACT`" hypothesis does not apply to TNP.

### 5.4 `.SEQ` — animation sequence — **probable**
Evidence: `ANIMS.SEQ` begins `2E 73 65 71 04 00 00 00` = `".seq"` magic + version 4, then count/offset dwords. No spec note exists for `.SEQ`; magic+version observed, full layout not parsed. **probable** (magic confirmed, body unvalidated).

### 5.5 `.SFD` — **no spec to validate (gap)**
Evidence: 650 `.SFD` files (sprite/font data). First dword varies across files (observed values 1,2,4,5,8,16,…); `DEFAULT.SFD` decompresses to 17 B, `CONSOLE.SFD` to 64,016 B. **No format note exists in `research/notes/formats/` for `.SFD`**, so there is nothing to confirm/contradict — this is the largest undocumented class (12.5 MB). Flagged as a documentation gap.

### 5.6 Other classes (observed, no spec)
- `.PAL` `VAMPIRE.PAL` = 768 B = 256×3 RGB palette. **confirmed** as a plain 256-entry palette.
- `.LMP` `COLORMAP.LMP` = 16,640 B = 65×256 (colormap/lightmap byte tables).
- `.TBL` = small 256-B byte tables (e.g. `DEFAULT.TBL`).
- `.ME` `TEXT\STATUS.ME` = text starting `@MULTI-EDIT VERSION 7.0` (MultiEdit resource text).
- `.TXT`, `.CFG` = plain text (`LAN.CFG` = `cl_smoothcorrection 0…`).
- `(none)` `TEXTURES\X` = INI text (`[Texture1] NumFiles = 2…`).
- `.AVI` `DEFAULT2.AVI` = standard `RIFF….AVI LIST`.

---

## 6. Contradictions / gaps found (highest-value output)

1. **RCC doc version wrong** — `rccobj.txt` says major 0 / minor 7; shipped `.RPC` are major **2** (minor 1 and 17). `rccobj.h` (2.17) is the correct authority. → doc **contradicted**, header **confirmed**.
2. **RCC info-table layout incomplete** — shipped service/string records carry an **extra 2-byte field** after the 4-byte address, and the info table has extra name-keyed sub-tables; `rccobj.txt`'s 0.7 layout omits these. → **contradicted** (doc under-describes shipped 2.x).
3. **Two pcode versions ship** — DEFAULT.RPC=2.1 vs SCRIPTS.RPC=2.17; a loader must tolerate a minor-version range, not a single pinned version.
4. **`unpacked/` holds raw compressed blobs** — the 1184 `compresstype==1` files in `unpacked/TNP` are still RLE-compressed (offsets validated, content not decompressed). Downstream consumers must run the RLE decoder.
5. **VPK `title` is NUL-terminated, not zero-padded** — trailing bytes are uninitialized garbage (identical in both packs). Cosmetic; reader uses NUL-termination.
6. **`.MDS` is MIDI, not models** — no `.MDL`/`.ACT`/`.SND` exist; model geometry is in `.VBM`, animation in `.SEQ`.
7. **`.SFD` is undocumented** — 650 files / 12.5 MB with no format note; largest unvalidated class.

---

## 7. Confidence changes / readiness to drive binary analysis

| format | prior status | after validation | drives binary analysis? |
|---|---|---|---|
| **VPK container + RLE** | confirmed (source) | **confirmed** (both archives, all 2192 entries, all 1184 RLE streams) | **yes** — implement now |
| **VBM 10.5** | hypothesis (shipped) | **confirmed** (23/23 header + full section tiling incl. variable faces) | **yes** — implement now |
| **TRI / `.ra`** | confirmed (source) | unchanged; **unverifiable** from shipped data (none ship) | no shipped anchor; editor-only |
| **RCC / pcode** | hypothesis (shipped) | header **confirmed**, magic located in `tnp.exe`; doc version **contradicted**, info-table layout **contradicted/incomplete** | **partial** — object framing + service table usable; full opcode/info-table semantics still open |
| **TEX / WAV / PAL** | (in vpk/vbm notes) | **confirmed** (`rmiptex_t`, PCM WAV, 256×3 palette) | **yes** |
| **SFD / SEQ / MDS / LMP / TBL / ME** | undocumented | observed magic/shape only (MDS=MIDI, SEQ=`.seq` v4) | no — needs new spec notes |

**Bottom line:** `vpk.md` and `vbm.md` are now **confirmed against shipped data** and ready to drive the VPK reader, RLE decompressor, and VBM map loader in `tnp.exe`. `rcc-pcode.md` is usable for object framing and service enumeration but its **doc-side version and info-table layout are wrong** and must be corrected against the shipped 2.1/2.17 objects before the pcode VM is implemented. `tri-ra.md` is editor-only with no shipped anchor. The biggest documentation gap is `.SFD` (650 files, 12.5 MB, no spec).
