# Demo loose-asset ground truth — `TNP_DEMO_I.ISO`

**Date:** 2026-11-29
**Purpose:** the official demo ships its assets **loose and uncompressed** (no VPK container, no RLE), so they are clean format ground truth. This note inventories them and checks each against the existing specs in `research/notes/formats/`.
**Extraction:** `7z x research/artifacts/TNP_DEMO_I.ISO` → `/tmp/kilo/tnp_demo_iso/` (no mount, no sudo). Game data read-only.
**Validation scripts:** `/tmp/kilo/validate_assets.py`, `validate2.py`, `impdelta.py` (throwaway Python).
**Specs checked against:** `formats/sfd.md`, `formats/validation.md` §5 (TEX/WAV/PAL/LMP/TBL/MDS/SEQ), `formats/rcc-pcode.md`.

---

## 0. Inventory

Loose game tree: `/tmp/kilo/tnp_demo_iso/data32/tnp/`. File counts by extension:

| ext | count | ext | count |
|---|--:|---|--:|
| sfd | 379 | vbm | 2 |
| tex | 247 | rpc | 2 |
| wav | 226 | mds | 2 |
| tbl | 12 | seq | 1 |
| txt | 11 | pal | 1 |
| lmp | 3 | cfg | 1 |

Subdirs: `fonts/` (18 sfd), `sprites/` (~290 sfd), `statbar/` + `statbar/maps/` (sfd), `sounds/` (226 wav), `textures/` (247 tex), `tables/` (11 tbl), `text/` (11 txt), `maps/` (`demo.vbm`, `dm1.vbm`), `music/` (`downtown.mds`).

**The 8 requested target files** (all present, loose, uncompressed):

| file | size (B) | class |
|---|--:|---|
| `default.sfd` | 1,852 | sprite frame def |
| `default.tex` | 5,460 | mip texture |
| `default.mds` | 65,284 | MIDI music |
| `default.tbl` | 256 | byte table |
| `scripts.rpc` | 211,043 | compiled pcode |
| `Anims.seq` | 81,095 | animation sequence |
| `vampire.pal` | 768 | 256×3 palette |
| `colormap.lmp` | 16,640 | colormap table (65×256) |

---

## 1. `.SFD` — corroborates `formats/sfd.md` — **confirmed**

**Test:** parse every demo `.sfd` with the sfd.md layout (int32 `frameCount` @0; int32 `frameOffset[count]` @4 absolute-from-start; per frame `spritedef_t {int16 w,h,originX,originY}` @off then `w·h` indexed pixels) and check the three byte-for-byte tiling rules: `offsets[0]==4+4·count`, `offset[i+1]==offset[i]+8+w_i·h_i`, last frame ends exactly at EOF.

**Result: 379 / 379 demo `.sfd` files conform to the sfd.md layout exactly (0 failures).** The spec's byte layout holds on independent demo-authored data — this is a genuine cross-build corroboration, not a re-test of the retail corpus.

`default.sfd` specifically: `count=1`, frame0 `(w=36, h=51, originX=18, originY=24)`, 1852 B, tiles to EOF. **It obeys the spec byte-for-byte.**

**Mismatch worth recording (content, not format):** the demo `default.sfd` is a real 36×51 sprite, whereas retail `DEFAULT.SFD` is a 1×1 transparent placeholder (17 B, origin −4,−3 — sfd.md §4). Same format, different asset: the demo's "default" fallback sprite is an actual image; retail's is a stub. Likewise `CONSOLE.SFD` is the same shape in both (count=1, 320×200, origin 0,0, 64,016 B decompressed) but the **pixel bytes differ** (different console background artwork/palette) — format identical, content not byte-identical.

---

## 2. `.TEX` — corroborates `rmiptex_t` (`validation.md` §5.1) — **confirmed**

**Layout checked:** `rmiptex_t { int16 width; int16 height; int32 texOfs[4]; }` (texOfs @4), mip0 data @20, mip sizes `w·h, (w/2)·(h/2), …`, `texOfs[i]==20+Σsizes[:i]`, `texOfs[3]+size3==filesize`.

**Result: 247 / 247 demo `.tex` conform.** `default.tex` = `64×64`, `texOfs=(20,4116,5140,5396)`, total 5460 B — matches `validation.md` §5.1's retail `DEFAULT.TEX` header dump exactly.

**Strong cross-check:** the demo `default.tex` (uncompressed, 5460 B) is **byte-identical** (sha256 `ef3c87b3…`) to the retail `DEFAULT.TEX` after running the VPK RLE decoder on retail's compressed blob (3392 B → 5460 B). Same texture, one stored raw (demo) and one RLE-compressed (retail VPK). This independently confirms both the `rmiptex_t` layout **and** the RLE decoder in `vpk.md`.

---

## 3. `.TBL` — corroborates `validation.md` §5.6 (256-B byte tables) — **confirmed**

`default.tbl` = 256 B, **byte-identical** to retail `DEFAULT.TBL` (sha256 `4b25ac79…`). First bytes `87 87 87 87 88 88 …` are a monotone byte ramp — consistent with a palette-remap / tint lookup table, matching the "small 256-B byte tables" description. The 11 `tables/*.tbl` (BLACK1, BLUE1, RED1, WATER, SLIME, GOLDTST, …) are the tint/colormap tables.

---

## 4. `.PAL` — corroborates `validation.md` §5.6 (256×3) — **confirmed**

`vampire.pal` = 768 B = 256×3 RGB, **byte-identical** to retail `VAMPIRE.PAL` (sha256 `54750284…`). Single shared palette; confirms sfd.md's "SFD frames carry no embedded palette; resolve through `VAMPIRE.PAL`".

---

## 5. `.LMP` — corroborates `validation.md` §5.6 (65×256) — **confirmed**

`colormap.lmp` = 16,640 B = 65×256, **byte-identical** to retail `COLORMAP.LMP` (sha256 `0e0205f7…`). This is the translucency/colormap table the sfd.md translucent blitter (`FUN_00435ac0`) indexes. Demo also ships `redmap.lmp` (16,896 B) and `transtbl.lmp` (65,536 B = 256×256) — additional byte-map tables of the same family.

---

## 6. `.RPC` — corroborates `formats/rcc-pcode.md` — **confirmed**

**Header layout** (`rcc-pcode.md`): `'RCC-OBJ\0'` magic @0, `major` int32 @8, `minor` int32 @12, `infoTableOffset` int32 @16.

| file | size | magic | major | minor | infoTableOffset |
|---|--:|---|--:|--:|--:|
| demo `scripts.rpc` | 211,043 | `RCC-OBJ\0` | 2 | 17 | 185,328 |
| demo `default.rpc` | 150,929 | `RCC-OBJ\0` | 2 | 1 | 132,639 |
| retail `SCRIPTS.RPC` | 369,781 | `RCC-OBJ\0` | 2 | 17 | 323,403 |
| retail `DEFAULT.RPC` | 150,929 | `RCC-OBJ\0` | 2 | 1 | 132,639 |

- Both demo objects carry the `RCC-OBJ\0` magic and **major 2**, confirming the corrected version finding in `rcc-pcode.md` (major 2, not the doc's 0).
- **`default.rpc` is byte-identical to retail `DEFAULT.RPC`** (sha256 `782ca382…`, both 2.1, infoTableOffset 132,639) — the base script object is unchanged between the July demo and September retail builds.
- **`scripts.rpc` differs** from retail `SCRIPTS.RPC` (demo 211 KB vs retail 370 KB, both 2.17): the retail script object is larger — more game scripts for the retail-only features (extra game modes, territories, coop). Corroborates the format; the size delta is content, not a format mismatch.

---

## 7. `.SEQ` — corroborates `validation.md` §5.4 (`.seq` magic + version) — **confirmed (magic/version)**

`Anims.seq` begins `2E 73 65 71` = `".seq"` + version dword `4`, then count/offset dwords — identical magic and version to retail `ANIMS.SEQ` (also `.seq` v4). Sizes differ (demo 81,095 B, header dwords `52,198` vs retail 123,444 B, `52,397`) — the demo ships fewer animation sequences (fewer sprites/actors), consistent with a one-territory demo. Body layout beyond magic+version remains unvalidated (unchanged from `validation.md`'s `probable`).

---

## 8. `.MDS` — corroborates `validation.md` §5.3 (RIFF/MIDS MIDI) — **confirmed**

`default.mds` = `RIFF….MIDS` (Standard MIDI File in a RIFF/MIDS container), confirming `.MDS` = MIDI music, not models. **`music/downtown.mds` is byte-identical to retail `DEFAULT.MDS`** (both 39,292 B) — the same MIDI track shipped under different names. `default.mds` (65,284 B) is a different/longer MIDI than retail's `DEFAULT.MDS`.

---

## 9. Summary — do the loose demo assets corroborate the specs?

| format | spec | demo corroboration | byte-identical to retail? |
|---|---|---|---|
| `.SFD` | `sfd.md` | **confirmed** — 379/379 tile per spec | no (different assets; `default.sfd` 36×51 vs retail 1×1; `CONSOLE.SFD` same shape, different pixels) |
| `.TEX` | `rmiptex_t` | **confirmed** — 247/247 conform | **yes** — `default.tex` == decompressed retail `DEFAULT.TEX` |
| `.TBL` | 256-B tables | **confirmed** | **yes** — `default.tbl` == retail `DEFAULT.TBL` |
| `.PAL` | 256×3 | **confirmed** | **yes** — `vampire.pal` == retail `VAMPIRE.PAL` |
| `.LMP` | 65×256 | **confirmed** | **yes** — `colormap.lmp` == retail `COLORMAP.LMP` |
| `.RPC` | `rcc-pcode.md` (major 2) | **confirmed** | `default.rpc` == retail `DEFAULT.RPC`; `scripts.rpc` differs (content) |
| `.SEQ` | `.seq` v4 | **confirmed** (magic/version) | no (demo has fewer sequences) |
| `.MDS` | RIFF/MIDS | **confirmed** | `music/downtown.mds` == retail `DEFAULT.MDS`; `default.mds` differs |

**Bottom line:** every loose demo asset **corroborates its existing format spec** — the `.SFD` layout (`sfd.md`) holds on 379 independent demo files, and `.TEX`/`.TBL`/`.PAL`/`.LMP`/`.RPC`/`.SEQ`/`.MDS` all match their documented magic/structure. The demo additionally **independently validates the VPK RLE decoder**: `default.tex` is byte-identical to the RLE-decompressed retail `DEFAULT.TEX`.

**Mismatches found (all content-level, none format-level):**
1. `default.sfd` is a real 36×51 sprite in the demo but a 1×1 placeholder in retail — the "default" fallback asset differs between builds (same format).
2. `CONSOLE.SFD` has identical shape (320×200) but different pixel bytes between demo and retail — different console artwork.
3. `scripts.rpc` differs in size/content from retail `SCRIPTS.RPC` (both 2.17) — retail ships more game scripts; `default.rpc` is unchanged.
4. `default.mds` differs from retail `DEFAULT.MDS`, but demo `music/downtown.mds` is byte-identical to retail `DEFAULT.MDS` — the same track is packaged under different filenames.

No spec was contradicted by the demo data.
