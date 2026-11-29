# LMP — Vampire Colormap / Light-Translation Tables

**Status:** `confirmed` (dimensions, orientation, indexing) — the three shipped `.lmp` files are flat byte lookup tables with no header/magic, validated against the consumer loader and runtime indexing in `tnp.exe` plus byte analysis of all three (demo == retail for `colormap.lmp`).
**Consumer evidence:** `research/bin/tnp_z_extract/tnp.exe`. Loader `FUN_00470090` loads `colormap.lmp` → copied into `DAT_006b8460` (first `0x1000` dwords = 16384 B), `transtbl.lmp` → `DAT_006b7e50` (`tnp_decompiled.c:109955-109962`). Runtime light index: `DAT_006b7364 = &DAT_006b8460 + (lightlevel & 0xff)*0x40` (dword×0x40 = byte×256) then `+colorIndex` (`:117381`, `:124507`). Translucency blend: `dst = transtbl[dst*0x100 + src]` (`:44375-45365`, and the `.SFD` translucent blitter `FUN_00435ac0` per `sfd.md` §1.4). Name strings: `transtbl.lmp` `0x0051a6e0`, `colormap.lmp` `0x0051a6f0`.
**Provenance:** `validation.md` §5.6, `demo-samples.md` §5.
**Method:** throwaway Python under `/tmp/kilo/`. All game data read-only.

---

## 0. What `.lmp` is

`.lmp` files are **flat 8-bit→8-bit lookup tables** (no header, no magic, no version). Three ship, of two distinct kinds:

| file | size | shape | kind |
|---|--:|---|---|
| `COLORMAP.LMP` | 16,640 | **65 × 256** | light-level translation (shades a palette index by light level) |
| `REDMAP.LMP` | 16,896 | **66 × 256** | red-tinted light-level translation (colormap variant) |
| `TRANSTBL.LMP` | 65,536 | **256 × 256** | translucency / alpha blend table |

`COLORMAP.LMP` (demo) is byte-identical to retail (`demo-samples.md` §5).

---

## 1. `colormap.lmp` — light-level translation (65 × 256)

Layout: `colormap[level*256 + colorIndex] → shadedColorIndex`, row-major, 256 bytes per light level, **65 levels**.

| Off | Size | Type | Field | Evidence |
|----:|-----:|------|-------|----------|
| `level*256 + c` | 1 | `byte` | shaded palette index for source color `c` at light level `level` | runtime `&DAT_006b8460 + (level&0xff)*0x40` (dword×64 = byte×256) `+c` (`:117381`); read as byte at `:124507` |

**Orientation (confirmed by byte analysis):**
- **Level 0 = brightest** (full light). It is *not* pure identity — it slightly boosts mid colors (color 50→56, 100→107, 200→205) and remaps a few special indices; only 3/256 entries equal identity.
- **Increasing level = darker.** For a sample color the value falls monotonically in the main: color 100 → rows `[0]=107, [1]=107, [2]=106, [8]=106, [16]=104, [32]=100, [48]=96, [63]=1`.
- **Level 64 = pure black** (all 256 bytes = 0) — the first fully-black row.
- **Index 0 → 0 in every level** (transparent/black is always preserved).
- The engine copies only the first **64 rows** (16384 B = `0x1000` dwords) into `DAT_006b8460` (`:109957`), i.e. levels 0..63; the 65th row (all black) is not loaded into the main colormap (see open questions).

Distinct-values-per-row (how much the palette collapses as it darkens): row 0 = 126, row 16 = 168, row 32 = 253, row 48 = 123, row 63 = 3, row 64 = 1.

Sample (color index → shaded index at each level):

| color | L0 | L1 | L2 | L8 | L16 | L32 | L48 | L63 | L64 |
|--:|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 0 |
| 50 | 56 | 56 | 55 | 54 | 53 | 50 | 3 | 1 | 0 |
| 100 | 107 | 107 | 106 | 106 | 104 | 100 | 96 | 1 | 0 |
| 200 | 205 | 205 | 204 | 203 | 202 | 200 | 3 | 1 | 0 |
| 255 | 255 | 255 | 255 | 255 | 255 | 255 | 23 | 2 | 0 |

---

## 2. `transtbl.lmp` — translucency blend (256 × 256)

Layout: `transtbl[dst*256 + src] → blendedColorIndex`. Given the destination pixel `dst` and a translucent source pixel `src`, the result is the blended palette index.

| Off | Size | Type | Field | Evidence |
|----:|-----:|------|-------|----------|
| `dst*256 + src` | 1 | `byte` | blended index of `src` over `dst` | `dst = transtbl[dst*0x100 + src]` in the blend blitters (`:44375`, `:44462`, `:44796`); `.SFD` translucent blitter `FUN_00435ac0` (`sfd.md` §1.4) |

Properties (confirmed):
- **Diagonal is identity**: `transtbl[i*256 + i] == i` (e.g. `[0,0]=0, [64,64]=64, [128,128]=128, [255,255]=255`).
- **`src = 0` (transparent) keeps `dst`**: `transtbl[dst*256 + 0] == dst` (e.g. `[128,0]=128`).
- The table is **asymmetric** (`[0,128]=2` but `[128,0]=128`), confirming the `dst`-major / `src`-minor orientation: the first index is the background, the second the overlay.

---

## 3. `redmap.lmp` — red-tinted colormap (66 × 256)

Same row-major `level*256 + colorIndex` shape as `colormap.lmp` but **66 rows** (16,896 B). Row 0 is not identity (a red-shifted brightest level). It is a colormap variant used for red-tinted lighting; its load site is not in the main `FUN_00470090` init block (see open questions).

---

## 4. Confidence per claim (§0.4)

| Claim | Confidence | Basis |
|---|---|---|
| `.lmp` = flat byte lookup tables, no header | **confirmed** | loader reads raw bytes; sizes are exact multiples of 256 |
| `colormap.lmp` = 65×256 light translation | **confirmed** | size + runtime `(level&0xff)*256 + c` indexing (`:117381`) |
| Level 0 = brightest, increasing = darker, level 64 = black | **confirmed** | byte analysis (sample table above) |
| Index 0 → 0 at all levels | **confirmed** | byte analysis |
| Engine loads first 64 rows (levels 0..63) | **confirmed** | copy loop `0x1000` dwords (`:109957`) |
| `transtbl.lmp` = 256×256 blend, `dst*256+src` | **confirmed** | blend blitters (`:44375` etc.) + diagonal identity + src=0 passthrough |
| `redmap.lmp` = 66×256 colormap variant | **probable** | size/shape; load site + exact use not located |

---

## 5. Open questions

1. **65th colormap row.** The engine copies only 64 rows; the 65th (all-black) row's purpose (sentinel "invisible" level? off-by-one in the producer?) is unresolved.
2. **`redmap.lmp` consumer.** Where the red colormap is selected/applied (damage view? red-light sectors?) is not located in the decompile.
3. **Light-level quantization.** The renderer maps continuous light to a 0..63 row index; the exact clamp/rounding (`(0xff - x) & 0x3fc)*0x10` at `:117451` suggests a 4-bit sub-quantization) is not fully traced.
4. **Order vs `.tbl` tint.** Whether the tint table (`tbl.md`) or the light colormap is applied first in a single blit is not established.
