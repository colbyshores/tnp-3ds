# HUD / status-bar lane — `src/engine/hud/` (Phase 3, C11)

Prototype compositor for the in-level status bar (health / ammo / armor). This
lane is **platform-free**: `hud.c` includes `<stdint.h>`/`<stddef.h>` plus this
lane's own `hud_text.h` — no PAL, no libc, no other engine module — and writes
into a caller-owned INDEX8 buffer. The coordinator calls
`Hud_Draw(fb, w, h, &state)` after the world render; that call now also composes
the lane's text layers (centerprint, chat/ALT by PDD mode) at their pinned
overlay origins, and is a no-op for text until a `TextFont` is installed.

Evidence standard per `AGENTS.md` / PROJECT-SPEC §0.4: `V` = anchored by an
embedded string or a name-registration site; `G` = derived from call graph /
arithmetic. "pinned" below means the mechanism is established from the decompiled
`tnp.exe` (`~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`) and the research
notes; "PORT DECISION" means this lane chose something the record does not pin.


**The live bar is `hud_statbar.c`**: the retail sheets, digit fonts, gauges and lists at
the positions read from the binary's `.data` tables (`0x4ee6f8..`, `0x4ef068..`,
`0x4ef0b8..`). What the sections below call unpinned positions or placeholder panels
describes the fallback `Hud_Draw` uses when the art or the player is missing.
Not done: the PDD panel and its overlays, the 250 px/s slide of the two lists, and a
caller for the message lamp (`Hud_SetMessageLamp`) and item list (`Hud_ToggleItemlist`).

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

**Closed since the overlay trace (was OPEN here).** The **text overlay origins**
are now pinned and wired: centerprint `&DAT_00525810` is created at `(0x41,0)`
(25397) and never repositioned, its display adds `+5` and advances 8 px
(29168/29170) → text origin **(70,0)**; the pddmid overlay `&DAT_005256d8` is
laid out at `x = 64` for every mode 0..7 (`SB_LayoutOverlays` 25572-25588, both
branches) and `y = 0` while the statbar is visible (25566-25571) → chat **(76,12)**,
ALT **(69,10)**. `Hud_Draw` composes them through
`Hud_DrawTextAtPinnedOrigins`. Item 1 above stays open: those are the *digit*
field tables, which are a different set of values.

**Still open, with what would pin each:**

6. **Text font installation.** Nothing in the port loads the statbar font, so the
   text composition is inert by default. **To pin/close:** load the retail statbar
   font through `Text_FontLoad` and hand it to `Hud_Text_SetFont`.
7. **PDD panel mode plumbing.** `Hud_Text_SetPanelMode` mirrors `DAT_00525658`,
   which retail drives from PDDOPEN and the statbar key cycling (26473/26506). The
   seam delivers PDDOPEN but nothing wires it to the HUD yet.
8. **Frame-delta tick.** `Hud_Effects_TickCenterprint(dt)` is the pinned countdown
   + free, but no frame-loop caller exists (`engine_frame.c` is outside this lane).
   **To close:** call it once per frame with the clamped frame delta (retail
   `DAT_006bc684`, clamped to [0.001, 0.1] at 115344-115349).
9. **Per-player team.** The team table and the delta rule are pinned. The retail
   client reads a player's team from record `+0x34`, which it writes from the
   **third RL of each per-player record in WELCOME (0x22, decomp 24013) and
   PLAYERINFO (0x31, decomp 24206)** — record layout `{RL id, RL score, RL team,
   RL +0xa4, RSTR name}` — and `CL_Score` reads it back at `+0x34` (24598). The
   port's `NetDispatch` parses those records into `welcomeB[]` / `playerInfoB[]`
   (the 3rd RL), so the value is on the dispatch — but the `NetEffects` provider
   seam hands the HUD only `(header,count)` / `(count,n2)`, not the per-player
   arrays, and the drain that owns the `NetDispatch` lives in `engine_subsystems.c`
   (outside this lane). So `Hud_Effects_SetPlayerTeam` still has **no caller**.
   **To close:** either extend the seam to deliver the per-player team arrays (or a
   team event), or have the `engine_subsystems.c` drain read `welcomeB`/`playerInfoB`
   and call `SetPlayerTeam`. Not invented here.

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

`make check` (no game data, no PAL, no libasset — the lane is platform-free; the
text binaries link only `text.c` plus two Resource stubs in `text_stubs.c`):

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

Result: **55 checks, 0 failures.** `make -C src/engine boundary` passes (hud.o
exports no platform symbols).

---

## 6. Icons, stat shorts, and centerprint/chat/ALT text (this slice)

This slice closes the visible HUD gaps: weapon/item/armor **icon selection**, the
**four stat shorts**, and **centerprint/chat/ALT text drawing**. Each is split into
what is pinned (state/selection) and what is a disclosed draw seam.

### 6.1 Weapon / item / armor icons — `hud_icons.c` / `hud_icons.h`

**Selection is pinned.** The statbar icon callbacks select an inventory key from the
client stat record and hand it to a pcode script function:

| Element | Pinned selection | Evidence |
|---|---|---|
| Current weapon icon | `weaponList[currentWeaponIndex]` (bit) + `weaponListAmmo[...]` | `FUN_0041ce50` `tnp_decompiled.c:25431-25451` |
| Weapon list | six rows; current kept in rows 1..4 (`top=current-1` pull / `current-4` push, negative top allowed); highlight 60x17 palette 0xe9; icon/ammo tables recovered | `FUN_0041d090` `:25506-25555`; draw has no engine caller (visibility owner unpinned) |
| Current item icon | `itemList[currentItemIndex]` (bit) + `itemListCount[...]` | `FUN_0041d290` `:25589-25610` |
| Armor icon | rotate a display slot over the **six** `DAT_004ee908` entries (mod 6), advancing only when the current entry's mask bit is lost; selected entry's mask is the key; none → "No Armor Information" | `FUN_0041ff20` `:27688-27737` |

`Hud_SelectCurrentWeaponIcon` / `Hud_VisibleWeaponWindow` / `Hud_SelectCurrentItemIcon`
/ `Hud_SelectArmorIcon` reproduce these over the live `NetStatState` (`net/stat.h`,
which mirrors the same client record). The armor rotation models the six
`DAT_004ee908` entries as the six low bits of the armor mask (entry *i* = bit *i*),
because the table's mask **values** are not in the exports — the **algorithm** is
pinned, the entry-mask table is a disclosed assumption.

**The icon FRAMES are a draw seam.** Every icon is resolved through the pcode VM
(`TranslateWeaponToInvAnim` / `TranslateItemToInvAnim` / `TranslateArmorToPDDAnim`)
into a SEQ animation handle and drawn as a SEQ sprite (`SEQ_ModelFromHandle` →
`FUN_00434a10`). There is **no static `.sfd` atlas frame index** to recover, so
`Hud_DrawIcon` blits a caller-supplied `.sfd` frame through the lane's 2-D sprite
path (`Hud_DrawGlyph`) when one is available, and otherwise draws a clearly-marked
placeholder box. A later lane that wires the pcode/SEQ icon path supplies the real
frame and the seam closes without touching the selection logic.

### 6.2 Four stat shorts — `Hud_State.stats[4]` + `Hud_DrawStatShorts`

The four shorts are client `stat[1..4]` (entity `+0xf4/f8/fc/0x100`), clamped
`0..2000` by `CL_StatInfo` (`tnp_decompiled.c:24359-24375`). **Pinned as state**
(values + clamp, populated in `hud_player.c`). **Layout is NOT pinned**:
`FUN_0041d290:25632-25662` reads all four and blits a presence icon per positive
stat, but no native callback draws them as numeric fields. They are carried in
`Hud_State` and exposed via `Hud_DrawStatShorts` at a **disclosed placeholder
layout**; `Hud_Draw` does not read them.

### 6.3 centerprint / chat / ALT text — `hud_text.c` / `hud_text.h`

Draws the pinned §7 TEXT rings from `hud_effects.c` through the lane's text path
(`text/text.h` `Text_Draw`). This pass **closed the chat read-window and ALT
chunked-ring seams** by tracing the retail read-side bodies (renamed in the
workspace: `FUN_0041f340` = `CL_ReadFixedStringMsg`, `FUN_0041f400` =
`CL_ReadStringMsg`; `FUN_00421150` is the centerprint pusher):

| Ring | Pinned | Seam (disclosed, not invented) |
|---|---|---|
| centerprint | 5 slots, 23-char cap (`FUN_00421150`); **expiry tick now pinned** (`FUN_004211f0` 29126-29146): every slot's time -= frame dt, then a single-pass compaction (s=1..4) copies slot s into an expired slot s-1 and zeroes s's time/total; pusher free test is `time == 0.0` exactly (29048); display draws `time > 0` at +5, 8 px advance | the tick has no frame-loop caller yet (README §3 item 8); the display's remaining-time alpha ramp (29152-29167) is not ported → uniform ink |
| chat | 50 slots, 30-char cap, drop-oldest (`FUN_0041f340`); **read cursor + window now pinned** (`CL_ReadFixedStringMsg` 27311-27317 + display `FUN_00420b50` 28629-28650): keep-newest-18 cursor `(read+0x12)%50 < w → read=(w+0x20)%50`, display draws 19 slots (0x13) from the cursor **linearly** (no wrap, slots ≥ 50 skipped), 6 px per line, panel origin +0xc/+0xc; **scroll-key cursor math pinned** (`OVL_KeyResponder` case 6, 26819-26850) via `Hud_Effects_ChatScroll(vk)` (UP/DOWN/HOME/PAGEUP/PAGEDOWN/END, bounded [0,49], END→31) | the **input-owner / panel-mode gate** that decides when the chat panel owns the keyboard (nothing sets the PDD panel mode to chat, so the scroll keys are never routed). The **physical-key binding is now pinned**: `Input_ChatScrollCode` maps the six PAL keys to the retail responder codes `0xad` UPARROW / `0xaf` DOWNARROW / `0xc7` HOME / `0xc9` PGUP / `0xcf` END / `0xd1` PGDN, read from the retail key-name table (`.data` VA `0x4f0760`) — these are the game's responder codes, not Windows VK values; and the key-click sound on the PageUp/PageDown tails; the reproduced mod-based keep test leaves the auto cursor stuck at slot 31 after the ring wraps (retail quirk, verbatim) |
| ALT | channel-2 routing + **chunked 50×31 ring now pinned** (`CL_ReadStringMsg` 27331-27391 + display `SB_DrawChat` 28668-28746): ≤31-byte chunks into slot `write%50` after the slot's old bytes shift one slot forward, free-running write cursor, read pushed to `(write+0x20)%50` once `read+0x12 < write`; display draws 19 slots from the read cursor **with wrap**, 31 bytes + NUL per line, 6 px per line, panel origin +5/+10 | the console-edit overlay (type-into-write-slot, Enter→`CL_SendConsoleCommand`, case 7 26858-26928) and the blink caret: caret display math is pinned (28730-28737: blink>0.5 && drawn slot==write ⇒ glyph 0x5f at x=origin+5+editcol*6) but its inputs are seams — edit column `DAT_0052580c` (no driver), blink rate (`FUN_004aeb1a` = CRT stub `__cintrindisp2`), ALT panel-mode owner |

`Hud_Effects_ChatReadCursor/ChatWindowCount/ChatWindowLine` and
`Hud_Effects_PushAlt/AltWindowCount/AltWindowLine` expose the pinned read side;
`Hud_DrawChat`/`Hud_DrawAlt` draw those windows (the shift-propagated hole at the
ALT write-cursor slot is faithful retail behaviour, tested). The raw-request
record (`AltCount`/`LastAltText`/`LastAltFlags`) stays for the §7 consumers.

`Hud_DrawTextAtPinnedOrigins(fb,w,h)` is the composition `Hud_Draw` calls every
frame: centerprint at the pinned **(70,0)** (8 px stack), the chat window at
**(76,12)** when the PDD panel mode is 6, the ALT window at **(69,10)** when it is
7. Chat and ALT are modes of one panel, so exactly one of them draws; the origins
are virtual coordinates and map to the buffer the same way the digit layout does.
It is a no-op until `Hud_Text_SetFont` installs a font (README §3 item 6).
`Hud_DrawText(fb,w,h,x,y,font,ink)` remains the caller-origin variant for a
consumer that positions the panel itself (it draws chat and ALT together, which
retail never does). The caps (23 / 30) are enforced by `hud_effects.c` before the
text reaches `Text_Draw`.

### 6.4 Tests for this slice

`make check` now runs five binaries:

- `hud_selftest` — adds `Hud_DrawGlyph` (own-value blit, transparency, clipping) and
  `Hud_DrawStatShorts` (four fields, NULL-state safety), plus the `Hud_Draw` →
  text-composition reachability check (no font = unchanged output; with a font the
  centerprint and chat pixels land at the pinned origins).
- `hud_player_test` — adds the four stat shorts from `+0xf4/f8/fc/0x100`, the
  `0..2000` clamp, and zeroing on a bad slot.
- `hud_icons_test` — weapon/item selection from masks + current index, the six-row
  weapon window and scroll, the armor sticky-rotation over the mask's set bits, the
  high-bit mask, and the icon draw seam (placeholder vs supplied frame, clipping).
- `hud_text_test` (75 checks) — centerprint draw at the pinned 8 px advance + the
  expiry tick (expired lines stop drawing, survivors stack with a running y) + the
  30-char cap before draw; the pinned chat read window (cursor =
  steady-state cursor = write−18 (read stays 0 until write=19), 19-slot linear display at 6 px, the stuck-at-31 wrap quirk, window
  accessor bounds); the pinned ALT chunked ring (31+31+8 chunking of a 70-byte
  message, chunk line contents, read-cursor follow, the shift-hole quirk, buffer
  guards); `Hud_DrawText` reachability at the pinned +0xc/+0xc and +5/+10
  offsets; and `Hud_DrawTextAtPinnedOrigins` — the (70,0)/(76,12)/(69,10) origins,
  the chat/ALT mode exclusivity, the no-font no-op, and 2x mapping at 640x400.

### 6.5 Icon glyph wiring — `hud_glyphs.c` + the `Hud_Draw` drawer seam (this slice)

This slice turns the resolved icon-frame descriptors into drawn glyphs at the
pinned statbar icon origins, without breaking the platform-free compositor.

**Traced callbacks (read-only, `tnp_decompiled.c`).** Each single-icon callback is
the draw func of one overlay, and `OVL_DrawList` calls a draw func with that
overlay's screen position (the `(param_1,param_2)` the callback receives):

| Callback | Overlay (SB_Init) | Origin at default mode | Selection key | Frame path |
|---|---|---|---|---|
| `FUN_0041ce50` weapon | `weapcur` `DAT_005257b8` | `(0,0)` (`OVL_SetPos` 25554) | `weaponList[currentWeaponIndex]` (guard `+0x79 != -1`) | `TranslateWeaponToInvAnim` -> SEQ -> `DR_DrawResource` |
| `FUN_0041d290` item | `itemcur` `DAT_00525760` | `(260,0)` = `0x140 - 0x3c` (25560) | `itemList[currentItemIndex]` (guard `+0xdc != -1`) | `TranslateItemToInvAnim` |
| `FUN_0041ff20` armor | `pddmid` `DAT_005256d8` | `(64,0)` = `0x40` (25588, modes 0-3) | rotating slot over the six `DAT_004ee908` entries (mod 6) | `TranslateArmorToPDDAnim` |

The origins are **derived** from the pinned `OVL_SetContentSize` values
(pddmid `0xCCx0x87`, pddleft `0x40x0x84`, itemcur `0x3cx0x23` - 25417-25425) and
the pinned `SB_LayoutOverlays` arithmetic - **not** read off a reference frame.
`SEQ_FrameResources` (0x475820) returns the frame's `(sfd resid, frame index)`,
not a position; the blit position is the overlay origin, and `DR_DrawResource`
(0x434a10) clips to the screen rect and offsets by the `.sfd` frame's own
`originX/originY` anchor. The six-row weapon list (`FUN_0041d090`) is drawn by
`Hud_DrawWeaponList` with the recovered `DAT_004ee700/ef088/ef1f0` tables, the
pinned scroll-pin (current in rows 1..4) and the 60x17 palette-0xe9 highlight;
weaplist visibility has no pinned engine caller yet.

**PINNED:** the three overlay origins (`HUD_ICON_WEAPON_X/Y`, `HUD_ICON_ITEM_X/Y`,
`HUD_ICON_ARMOR_X/Y` in `hud.h`), the selection (weapon bit / armor rotation /
item bit), the index-0-transparent blit, and the clip-to-buffer guarantee.

**SEAM (disclosed, not invented):**
- The `.sfd` frame's `originX/originY` anchor IS applied (Hud_Glyph carries it;
  Hud_DrawGlyph subtracts it), matching DR_Blit.
- The engine installs the drawer after the SCRIPTS.RPC bind: `Hud_Draw` calls an injected
  `Hud_IconDrawer` (hud.h "Icon-drawer seam") that is NULL by default, so the
  compositor's output is unchanged until a consumer wires it. The wiring call is
  `Hud_Icons_Connect(scripts, Hud_DefaultGlyphProvider, NULL, stat)` - the engine
  owns the loaded `SCRIPTS.RPC` (`g_scripts_rpc`, `engine_subsystems.c`) and the
  live `NetStatState`, both outside this lane, so the coordinator drops that call
  in once at HUD init.
- The item icon needs the `NetStatState` (no item field on `Hud_State`); with no
  connected stat record the item icon is skipped, not invented.

**Files added/changed (this lane only):**
- `hud.h` / `hud.c` - the `Hud_IconDrawer` seam (`Hud_InstallIconDrawer` /
  `Hud_GetIconDrawer`), the pinned `HUD_ICON_*_X/Y` origins, and the `Hud_Draw`
  call (after the panels, before the digits - the retail icon-then-digits order).
- `hud_frames.c` / `hud_frames.h` - `Hud_DrawIcons` (the drawer: resolve + provide +
  blit per icon at the pinned origins, placeholder fallback), `Hud_Icons_Connect` /
  `Hud_Icons_Disconnect`.
- `hud_glyphs.c` / `hud_glyphs.h` - `Hud_DefaultGlyphProvider` (the default provider:
  `Sprite_LoadSFD("sprites\<sfd>.sfd")` + `Sprite_GetFrame`, with a bounded sheet
  cache so borrowed pixels stay alive) and `Hud_GlyphFromSprite` (the frame->glyph
  mapping, testable with a blob-loaded sheet). Engine-only: it links the sprite lane
  and is reached only through the provider seam, so `hud.c`/`hud_icons.c` stay free
  of the renderer.
- `hud_icons.h` - `HUD_ICON_PLACEHOLDER_INK`.

**Tests:** `hud_selftest` +10 (the drawer seam: default no-op, install/uninstall,
argument pass-through, buffer guard) -> 65 checks; `hud_frames_test` +12 guard
(`Hud_DrawIcons` positions/selection/clipping/NULL, connect/disconnect) and +1 real
(resolved weapon glyph blits at `(0,0)`) -> 20 guard / 39 real; new `hud_glyphs_test`
11 checks (frame->glyph mapping on a blob sheet, provider-unavailable paths). All
HUD suites green; `make -C src/engine boundary` passes; `./tnp_engine --frames 3`
exits 0.

`hud_effects` (144 checks) is owned by the §7-effects lane: the centreprint ring
now carries the pinned expiry tick (countdown, compaction order, the
exact-equality free-slot quirk, the negative-trailing-slot quirk, the idle-ring
migration), the chat read-cursor scroll keys (`Hud_Effects_ChatScroll`: each
retail responder-code transition + the [0,49] bounds + the linear-window effect), and the
team-score store (four pinned names/colour, the delta rule, the teamplay gate,
`newlevel` args[2], reset). The router's raw-request record is
kept. `make -C src/engine boundary` passes (the new `Hud_*` / `Text_*` symbols
are allowlisted); `./tnp_engine --frames 3` and the `--vpk … --map …` run both
exit 0.
