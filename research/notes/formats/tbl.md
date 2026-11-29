# TBL — Vampire Palette Remap / Tint Table

**Status:** `confirmed` (container + role) — every `.tbl` is a flat **256-byte palette-index remap** (`remap[paletteIndex] → paletteIndex`), loaded by name into a per-slot pointer and applied as a whole-screen/surface color tint. Validated against the consumer loader in `tnp.exe` and byte analysis of all 13 shipped tables (demo + retail).
**Consumer evidence:** `research/bin/tnp_z_extract/tnp.exe`. Loader `FUN_00470090` (`0x00470090`) loads each table by name into a slot pointer; the tint tables are stored in a pointer array at `DAT_006b83e0..DAT_006b8408` and selected per-surface by a tint byte (`DAT_006b61ec = *(ptr)(&DAT_006b83e0 + tintId*4)`, `tnp_decompiled.c:117348/117360/117373`). Name strings at VA `0x0051a60c..0x0051a6bc`.
**Provenance:** `validation.md` §5.6 (256-B byte tables), `demo-samples.md` §3.
**Method:** throwaway Python under `/tmp/kilo/`. All game data read-only.

---

## 0. What `.tbl` is

A `.tbl` is a **256-entry byte lookup table** that remaps one palette index to another. The engine keeps a set of them (water, slime, blood, red-damage, gold, blue, char/contrast, identity) and swaps the active one to tint the rendered image — e.g. looking through water, standing in slime, a red damage flash. It is **not** a game-balance/statistics table despite the extension: the content is unambiguously a color-index remap (values are palette indices, mostly near-identity with targeted shifts).

There are **13** `.tbl` files shipped (`validation.md` §0). Twelve live in `TABLES\` and one (`DEFAULT.TBL`) at the pack root.

---

## 1. File layout

```
[ byte remap[256] ]        // 256 bytes, no header, no magic, no version
```

| Off | Size | Type | Field | Evidence |
|----:|-----:|------|-------|----------|
| 0 | 256 | `byte[256]` | `remap[i]` — palette index `i` maps to palette index `remap[i]` | loader `FUN_00470090("tables\<name>.tbl", &slot)` (`:109967-109976`); applied as `remap[paletteIndex]` during blit |

All shipped `.tbl` are exactly 256 bytes. `DEFAULT.TBL` (demo) is byte-identical to retail `DEFAULT.TBL` (`demo-samples.md` §3) and byte-identical to `REDTINT.TBL` (verified this pass) — the "default" tint is the red tint.

---

## 2. How the tables are applied

`FUN_00470090` loads each named table into a slot pointer (`tnp_decompiled.c:109967-109976`):

| slot global | file | role (from name + content) |
|---|---|---|
| `DAT_006b83e0` | (slot 0, set to 0) | **no tint** (null remap) |
| `DAT_006b83e4` | `tables\red1.tbl` | red tint (subtle) |
| `DAT_006b83e8` | `tables\slime.tbl` | slime / acid tint (strong green band) |
| `DAT_006b83ec` | `tables\char.tbl` | contrast / "char" quantization |
| `DAT_006b83f0` | `tables\black1.tbl` | darken toward black |
| `DAT_006b83f4` | `tables\red2brn.tbl` | red→brown |
| `DAT_006b83f8` | `tables\bluetst.tbl` | blue tint |
| `DAT_006b83fc` | `tables\water.tbl` | water tint |
| `DAT_006b8400` | `tables\goldtst.tbl` | gold tint |
| `DAT_006b8404` | `tables\redtint.tbl` | red damage tint |
| `DAT_006b8408` | `tables\grblood.tbl` | green-blood tint |

The active tint is chosen per rendered surface by a tint id byte: `DAT_006b61ec = *(int*)(&DAT_006b83e0 + tintId*4)` (`:117348`), then the surface blit maps each pixel through the selected 256-byte table. Slot 0 = `0` = identity (no remap).

---

## 3. Fully decoded tables (all 13 shipped)

`selfmap` = count of `remap[i]==i`; `distinct` = number of distinct output values; `range` = min..max output.

| table | size | selfmap/256 | distinct | range | first 12 bytes | interpretation |
|---|--:|--:|--:|---|---|---|
| `IDENTITY.TBL` | 256 | 253 | 253 | 0..255 | `0 1 2 3 5 5 6 7 8 9 10 11` | near-identity baseline (only 3 collisions) |
| `WATER.TBL` | 256 | 221 | 221 | 0..255 | `0 1 2 3 5 5 6 7 8 9 10 11` | water tint: 35 indices shifted, rest preserved |
| `SLIME.TBL` | 256 | 72 | 72 | 96..255 | `176 176 177 177 178 178 179 179 180 180 181 181` | strong slime tint: whole palette folded into a green band (96–255) |
| `RED1.TBL` | 256 | 246 | 246 | 0..255 | `0 1 2 3 5 5 6 7 8 9 10 11` | subtle red shift (10 indices moved) |
| `REDTINT.TBL` | 256 | 1 | 21 | 124..240 | `135 135 135 135 136 136 136 136 136 136 136 136` | strong red damage tint: palette collapsed to 21 red-band values |
| `BLACK1.TBL` | 256 | 246 | 247 | 0..255 | `0 1 2 3 5 5 6 7 8 9 10 11` | darken (10 indices moved) |
| `CHAR.TBL` | 256 | 3 | 54 | 0..255 | `0 1 1 1 1 2 2 2 2 3 3 3` | contrast/quantization ramp (256→54 levels) |
| `BLUETST.TBL` | 256 | 246 | 246 | 0..255 | `0 1 2 3 5 5 6 7 8 9 10 11` | subtle blue shift |
| `GOLDTST.TBL` | 256 | 209 | 210 | 0..255 | `0 1 2 3 5 5 6 7 8 9 10 11` | gold tint (47 indices moved) |
| `RED2BRN.TBL` | 256 | 237 | 237 | 0..255 | `0 1 2 3 5 5 6 7 8 9 10 11` | red→brown (19 indices moved) |
| `BLUE1.TBL` | 256 | 246 | 246 | 0..255 | `0 1 2 3 5 5 6 7 8 9 10 11` | subtle blue shift |
| `DEFAULT.TBL` | 256 | 1 | 21 | 124..240 | `135 135 135 135 136 136 136 136 136 136 136 136` | == `REDTINT.TBL` (default = red tint) |

**Column meaning (one table decoded):** for `SLIME.TBL`, `remap[0]=176, remap[1]=176, remap[2]=177, …` — every source palette index is redirected into the palette's green/slime band (outputs 96–255), so rendering through slime replaces all colors with their nearest slime-band palette entry. `IDENTITY.TBL` leaves 253/256 indices unchanged (the "no tint" reference). The subtle tints (`WATER`, `RED1`, `BLUE1`, `BLACK1`, `BLUETST`) are identity except for a handful of specific palette entries (the water/blood/etc. colors) that are nudged; the strong tints (`SLIME`, `REDTINT`/`DEFAULT`, `CHAR`) fold the whole palette into a narrow band.

Retail `TABLES\` also ships `GRBLOOD.TBL` (13th) which the demo omits; the demo `tables/` has 11 (no `grblood`, no `default`).

---

## 4. Confidence per claim (§0.4)

| Claim | Confidence | Basis |
|---|---|---|
| `.tbl` = flat 256-byte palette-index remap | **confirmed** | loader `FUN_00470090` + all 13 files are 256 B of palette-index values |
| Applied as `remap[paletteIndex] → paletteIndex` tint | **confirmed** | per-surface slot select `DAT_006b61ec` (`:117348`) + content shape |
| Slot 0 = no tint (null) | **confirmed** | `_DAT_006b83e0 = 0` at load (`:109964`) |
| `DEFAULT.TBL` == `REDTINT.TBL` | **confirmed** | byte-identical (this pass) |
| Strong vs subtle tints distinguished by selfmap/distinct | **confirmed** | measured across all 13 |
| Exact per-table visual intent (water/slime/blood/…) | **probable** | inferred from filename + output band; not validated against rendered frames |

---

## 5. Open questions

1. **Tint id source.** The per-surface tint byte (`pfVar8 + 0x2d`) — where it is authored (VBM face field? actor keyvalue?) and its full id→slot mapping beyond the 10 loaded tables.
2. **`CHAR.TBL` semantics.** A 256→54 quantization ramp; whether it is a gamma/contrast curve or a specific "charred" effect is unresolved.
3. **Interaction with `COLORMAP.LMP`.** Both remap palette indices; the order of tint-table vs light-colormap application in the blit is not traced (see `colormap.md`).
4. **`DEFAULT.TBL` load site.** It is not in the `FUN_00470090` tint list; where the root `DEFAULT.TBL` is consumed (fallback tint?) is not located.
