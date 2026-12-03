# HUD / status-bar lane — `src/engine/hud/` (Phase 3, C11)

Prototype compositor for the in-level status bar (health / ammo / armor). This
lane is **self-contained**: `hud.c` includes only `<stdint.h>`/`<stddef.h>` — no
PAL, no libc, no other engine module — and writes into a caller-owned INDEX8
buffer. The coordinator calls `Hud_Draw(fb, w, h, &state)` after the world render.

Evidence standard per `AGENTS.md` / PROJECT-SPEC §0.4: `V` = anchored by an
embedded string or a name-registration site; `G` = derived from call graph /
arithmetic. "pinned" below means the mechanism is established from the decompiled
`tnp.exe` (`~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`) and the research
notes; "PORT DECISION" means this lane chose something the record does not pin.

---

## 0. Headline — what the HUD actually is

The status bar is the engine's **statbar overlay system**, not a single
composition function and **not** a Quake-style `.bar` script (no `.bar` file
ships anywhere in the tree — `find` over `unpacked/` and `research/` returns
none). It is:

1. **Nine overlays** created in `SB_Init` (`0x41c1e0`, `G`), each backed by a
   `.sfd` sheet, plus one flag-only overlay (`tnp_decompiled.c:25397-25406`):
   `statbar\pddmid.sfd`, `pddleft.sfd`, `pddright.sfd`, `weapcur.sfd` ×2,
   `weaplist.sfd`, `itemcur.sfd` ×2, `itemlist.sfd`. Per-panel content sizes are
   pinned via `OVL_SetContentSize` (e.g. `pddmid` 0xCC×0x87, `pddleft` 0x40×0x84,
   `pddright` 0x3C×0x7B — `tnp_decompiled.c:25417-25425`).
2. Laid out in a **320×200 virtual coordinate space**
   (`SB_LayoutOverlays(0x140, 200)`, `tnp_decompiled.c:25454`; panels anchored to
   the left edge `x=0` and the right edge `x=0x140-width`).
3. Drawn by **`OVL_DrawList` (`0x44d030`)** in the **"Before Blit"** phase, i.e.
   **after** `R_RenderFrame` returns (`menu-ui.md` §7). It is *not* inside the
   world render.

### Correction to renderer.md §11 (flagged for the coordinator / verifier)

`renderer.md` §11 and the task brief label **`FUN_0048bd30` ("HUD_ComposeFrame")**
as the "2-D HUD/status composition pass … called before `R_RenderFrame`". The
decompiled body (`tnp_decompiled.c:123261-123589`) is a **particle / dynamic-light
/ effect tick**: it walks a record list at `DAT_00691578`/`DAT_00691580` and, per
record type (switch on a type byte: 10, 0xb, 0xc, 0xe, 0x20, 0x23, 0x29, 0x2a,
0x16, 0x21, 0x22, 0x30), calls `FX_EmitParticle` / `FX_DispatchEffect` and
integrates positions/velocities. It draws **no text and no statbar**. The status
bar is the statbar overlay system above. This lane does not rename anything (the
coordinator owns names); it records the discrepancy so the HUD is not wired to the
wrong function.

---

## 1. Pinned mechanism

| Fact | Evidence | Grade |
|---|---|---|
| Numbers are formatted with CRT sprintf `"%03d"` (health, ammo, weapon ammo) and `"%02d"` (item count), then drawn with `DR_DrawFont` (`0x438f10`) | `FUN_004ae2d0(local_34,"%03d",…)` then `DR_DrawFont(...)` at `tnp_decompiled.c:25801/25820/25901/25963` | G |
| Health value = `*DAT_005258c0` (player-state offset 0), drawn with `fonts\hlthfnt.sfd` (`DAT_00525860`), colour via `DR_SetDrawColor()` on a value clamped to 0..0x33 | `tnp_decompiled.c:25813-25830` | G |
| Ammo value = current weapon's ammo (`DAT_005258c0[DAT_005258c0[0x79]*2 + 0x7b]`), drawn with `fonts\wepnfnt.sfd` (`DAT_005256d0`) | `tnp_decompiled.c:25791-25811` | G |
| Statbar fonts are dedicated `.sfd` digit sheets loaded in `SB_LoadGraphics` (`0x41bfb0`): `hlthfnt`, `wepnfnt`, `wepnfnt2`, `itemfnt`, `pdfntgrn`, `pdfntred`, `pdfntdul` | `tnp_decompiled.c:25296-25302` | G |
| `fonts\hlthfnt.sfd` = 10 frames of 6×7 (digits 0-9), indexed `char - '0'`; per-glyph advance = that frame's width (DR_DrawFont) | `formats/sfd.md` §3/§4, `textures.md` §545 | confirmed (format); the PROTOTYPE uses a single max-width advance (PORT DECISION, hud.c) |
| Panel art = `statbar\pieces.sfd` + per-panel `pdd*.sfd` (loaded `0x41bfb0`/`0x41c1e0`) | `tnp_decompiled.c:25303`, `25398-25406` | G |
| Index 0 is the transparent texel in every `.sfd` glyph/frame | `formats/sfd.md` §1.4 | confirmed |
| One shared 768-byte `VAMPIRE.PAL`; glyph pixels are palette indices (colour is baked into the `.sfd`, e.g. `pdfntred` = red digits) | `textures.md` §0/§3 | confirmed |

### What is pcode-driven (NOT native)

The **weapon / item / armor ICON** selection runs through the pcode VM:
`PC_CallScriptFunction(0, "TranslateWeaponToInvAnim")`
(`tnp_decompiled.c:25793/25893`), `"TranslateItemToInvAnim"` (`25955`), and
`"TranslateArmorToPDDAnim"` (`28110`). Note the reference frame shows armor as the
**number `80`** (top-right), so a numeric `%03d` readout is correct; the pcode path also
drives a separate armor **icon** indicator. (`TranslateArmorToPDDAnim` `0x41ff20`, `V`) reads an armor
bitmask at `DAT_005258c0 + 0x1c`, resolves a SEQ frame, and blits a `.sfd` icon
with `DR_DrawResource` — it is **not** a native `%03d` numeric field. The PDD
text comes from the `pdd*.txt` string tables (`menu-ui.md` §9).

So: **health and ammo numeric fields are native** (sprintf + DR_DrawFont at static
positions); **the weapon/item/armor ICONS** are pcode/asset-driven. The armor *number* is a normal `%03d` field (reference shows 80).

---

## 2. What this lane implemented vs placeholder

| Element | Status | Notes |
|---|---|---|
| `Hud_Draw(fb,w,h,&state)` entry point | implemented | composes panels + three fields into INDEX8 |
| `"%03d"` formatting of health/ammo/armor | implemented (pinned format) | `Hud_DrawDigits` zero-pads like `%03d` |
| Glyph blitter (index-0 transparent) | implemented (pinned semantics) | matches `DR_DrawFont`/`FUN_00434510`; advance is max-width (port decision) |
| `.sfd` digit-sheet parser (`Hud_DigitFontFromSFD`) | implemented (pinned format) | parses an **uncompressed** sheet; borrows the blob |
| Real `hlthfnt.sfd` glyphs | **not loaded here** | on-disk `unpacked/TNP/FONTS/HLTHFNT.SFD` is **RLE-compressed** (371 B = flen, not 544 = ulen); the resource layer must decompress it before handing it to `Hud_DigitFontFromSFD`. The parser + a synthetic 544-byte sheet are tested. |
| Built-in digit font (3×5) | **PORT DECISION placeholder** | `HUD_BUILTIN_DIGITS`; not the game's 6×7 font |
| Status-bar background | **PORT DECISION placeholder** | framed rectangles standing in for `statbar\pieces.sfd` / `pdd*.sfd`; the real frame→piece mapping is unpinned |
| Field positions | **PORT DECISION** | see §3 |
| Health/ammo/armor ink indices | **PORT DECISION** | arbitrary palette indices; real colour is baked into the `.sfd` glyphs (use ink < 0 with a real font) |
| Armor numeric field | implemented `%03d` (reference shows `80`) | the pcode `TranslateArmorToPDDAnim` drives a separate armor ICON (not implemented) |
| Weapon slots, item list, PDD module list, minimap, chat ticker | **not implemented** | out of this slice |

---

## 3. Open — what is NOT pinned and what would pin it

1. **Exact field pixel positions.** The original reads them from static tables
   `DAT_004ef070/074/078/07c` (weapon/health), `DAT_004ef0b8/0bc` (items), offset
   by each overlay's screen position (computed in `SB_LayoutOverlays`). Those
   table **values** are not in the available exports (`data_symbols.txt` carries no
   values for them). The constants in `hud.h` (`HUD_HEALTH_X/Y`, `HUD_AMMO_X/Y`,
   `HUD_ARMOR_X/Y`, panel rects) are read off the reference frame
   `research/reference/frames/paired_company_t120s.png` and are a PORT DECISION.
   **To pin:** dump the `.rdata`/`.data` bytes at `0x4ef070..0x4ef1b0` from the PE
   and resolve them against the overlay positions `SB_LayoutOverlays` produces.
2. **Panel art frame→piece mapping.** `statbar\pieces.sfd` (5 frames) and the
   `pdd*.sfd` sheets hold the real panel/border art, but which frame is which
   border piece and how they tile is not pinned. **To pin:** decompress the
   `pdd*.sfd`/`pieces.sfd` and correlate frames against the reference frame.
3. **Armor display.** `TranslateArmorToPDDAnim` is pcode + SEQ + `.sfd`; the
   numeric "80" in the reference may be a PDD module row or a separate field.
   **To pin:** trace the `pddarmor.txt` table and the armor PDD draw path.
4. **Health colour ramp.** `DR_SetDrawColor()` is called with a value clamped to
   0..0x33 (a ramp index); the exact palette mapping is unpinned.
5. **`FUN_0048bd30` naming.** See §0 — flagged for the coordinator/verifier.

---

## 4. API (see `hud.h`)

- `void Hud_Draw(uint8_t *fb, int w, int h, const Hud_State *st)` — the required
  entry point. Maps the 320×200 virtual layout to `(w,h)` (identity at 320×200).
- `int Hud_DrawDigits(fb,w,h,x,y,value,minDigits,font,ink)` — one integer as
  zero-padded decimal digits; `ink < 0` writes the glyph's own pixel value (real
  coloured font), `ink >= 0` paints every opaque pixel with `ink`.
- `int Hud_DigitFontFromSFD(blob,size,out,firstChar)` — parse an **uncompressed**
  `.sfd` digit sheet into a `Hud_DigitFont` (zero-copy, borrows `blob`).
- `Hud_SetStyle` / `Hud_GetStyle` — install the real font + inks, or reset to the
  built-in placeholder.

**Wiring note for the coordinator:** after the world pass, decompress
`fonts\hlthfnt.sfd` (and `wepnfnt.sfd`/`pdfntgrn.sfd`/`pdfntred.sfd`) through
`Resource_LoadFile`, parse with `Hud_DigitFontFromSFD`, install via
`Hud_SetStyle` with `ink = -1` (the real fonts carry their own colour), then call
`Hud_Draw`. Until then the built-in placeholder font and panels are used.

---

## 5. Tests — `src/engine/hud/tests/`

`make check` (no game data, no PAL, no libasset — the lane is self-contained):

- **Exact-byte digit drawing** for `"999"`, `"022"`, `"080"` at known positions:
  ink pixels, transparent interiors, the inter-digit gap, and the total pixel
  count are asserted against the built-in bitmaps.
- **`%03d` zero-padding** (22→"022", 80→"080") and negative clamping (−5→"000").
- **`.sfd` digit-sheet parser**: a synthetic uncompressed sheet laid out exactly
  like `hlthfnt.sfd` (10 frames of 6×7, 544 bytes) parses, advances by frame
  width, composites with the glyph's own values (ink < 0), skips the transparent
  centre, and honours an ink override; malformed sheets (truncated, NULL, too few
  frames) are rejected.
- **Clipping**: edge/off-screen digit draws never write outside `[0,w)×[0,h)`
  (guard region checked).
- **Full `Hud_Draw`**: the three fields land at the layout positions and the
  placeholder panel is drawn; `Hud_Draw(...,NULL)` writes nothing.

Result: **39 checks, 0 failures.** `make -C src/engine boundary` passes (hud.o
exports no platform symbols).
