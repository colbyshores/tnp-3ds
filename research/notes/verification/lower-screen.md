# Review — lower screen (step `evidence/change.diff`)

Reviewer: `litellm/deepseek-v4.1-flash`.
I am a different reader of this change, not a stronger one; the author knows the code better.

Scope: `engine_second.c/.h`, `hud/hud_lower.c/.h`, `hud/automap.c/.h`, the edits in `engine_frame.c`,
`engine_demo.c`, `engine_flic.c`, `engine_subsystems.c`, `input/input.c`, `menu/menu.c`, the two PAL
backends, the selftest, and the new "Bottom screen" text in `docs/PORT-3DS.md` (taken from the diff;
`docs/` is not in this checkout).

## Findings

### HIGH

**H1 — `floor_face` writes far outside `A.height` on a NaN face vertex.**
`src/engine/hud/automap.c:101-131` (casts at 118-119). `Map_Load` validates indices, planes and counts
but never rejects non-finite vertex coordinates (`map.c`). Take a floor face of three vertices where one
has a NaN `x`/`y` (e.g. `(0,0)`, `(5,NaN)`, `(10,10)`). For a scanline inside its finite `y` range the
edge with the NaN end still satisfies `(y[i] > at) != (y[k] > at)` because `NaN > at` is false, and the
intersection `c` becomes NaN. In the sorted `cut[]`, a NaN can land at index 0; then
`from = (int) ceilf(NaN - 0.5f)` is undefined (INT_MIN on x86) while `to = 0`, so
`for (k = from; k < to; k++)` writes `int16_t` values backwards from `A.height + row*512 + INT_MIN`
— immediate crash or heap corruption. On ARM the conversion result is platform-defined, but the
truncation/indexing is still wrong. A crafted or corrupted VBM (a floor face plus one NaN vertex) is
enough; no check exists anywhere between `Map_Load` and the automap.

### MEDIUM

**M1 — Sheet-cache key collision between the lower HUD and PDD maps 8..11.**
`src/engine/hud/hud_lower.c:23,40` uses keys `SPRITE_SHEET_EXTRA + 32 + s` (`s = 0..3`:
`pddleft`, `pddmid`, `pdfntgrn`, `pdfntdul`). `src/engine/hud/hud_pdd.c:22,216,361` uses
`SHEET_BASE + S_MAP + page = EXTRA + 24 + page`; pages 8..11 of `k_map` — `dome1`, `downtown`,
`labs`, `mall1` (`hud_pdd.c:66-70`) — are exactly `EXTRA + 32..35`. `Hud_DefaultGlyphProvider` /
`glyph_sheet` (`hud_glyphs.c:89-100`) returns the cached sheet for a key without checking the path.
The lower case/text sheets are loaded on the very first second-screen frame (so button labels and
pipes work), and from then on viewing PDD map page 8, 9, 10 or 11 requests a cached lower-HUD sheet
under that key and decodes the map frame index (0 or the blink frame) from `pddleft`/`pddmid`/font
sheets: the map area shows a font/panel sprite or "No Map Available" instead of the level map. If
the map is ever cached first, the reverse happens to the lower labels. The comment "after the PDD's
own; the table ends at +64" miscounts the PDD's map keys (`EXTRA+24..47`).

**M2 — `take()` resolves a stale field index against the live list, so a tap can take/use the wrong item.**
`src/engine/engine_second.c:138-158`, called at `240-245` before this frame's `draw_carried`
(`355-374`) and before `draw_gauges`. The screen still shows the list from the last draw (up to
`TURN = 3` frames old; `draw_carried` only runs when `frame % 3 == 2`). Touch processing at the top of
`Engine_SecondScreen` uses the live `Engine_StatState()`/player list. Concrete state: Items page shows
`[Medkit, ...]`, Medkit is current at field 0; the player walks over a new item whose bit sorts
earlier during this frame's world tick (list becomes `[New, Medkit, ...]`); within the stale window the
player double-taps field 0 where Medkit is drawn. First tap: `i = 0`, live `currentItemIndex` is not
0, so `take()` cycles `NEXT_ITEM` once and lands on index 0 = New. Second tap (still showing the old
list): `i = 0 == currentItemIndex` -> `INVENTORY_USE_ITEM` on New: the wrong item is used. The item
that vanishes after its last use produces the same shift. Also, `take()` at `147-150` uses the item on
the *first* tap whenever field `i` is already the current item, while `docs/PORT-3DS.md:113` says a
field takes it in hand and "once more uses it" — touching the lit field uses it, which is how a medkit
can be spent by a tap meant only to select/confirm it (the selftest documents this divergence at
`engine_second_selftest.c:169-170`).

**M3 — `Menu_ItemAt` hit boxes extend past the last drawn item onto the note/blank strip; on Main that is Quit.**
`src/engine/menu/menu.c:1134-1141` (`row = (y - 54*sy) / step`, no check that `54 + n*step <= 190`) and
`src/engine/menu/menu.c:1175` (note drawn at row 190); used by `engine_second.c:163-175`. For a
7-item screen, `row_step(7,200,1) = 20`, last item is drawn at `y = 54 + 6*20 = 174`, and row 6 is
returned for every `y` in `[174, 194)` (bottom-screen `y` 194..213), while the note sits at row 190
(bottom 210..216). Main has 7 items (`k_main`), item 6 is `Quit`; Audio has 7 items (`k_audio`), item 6
is `Back`. Touching the blank strip at the bottom of the main menu (bottom `y` 210..213) selects and
queues ACTIVATE on Quit, closing the menu and quitting without confirmation; on Audio, touching the
"why it is grey" note (e.g. the CD note at row 190) activates Back. (`k_video` on desktop is 10 items,
also covered; `n=8/9` happen to end at 189/189 and do not hit 190, which is why the selftest's
main/options/audio taps never caught this — its `ITEM(i)` coordinates stay inside glyph rows.)

**M4 — Automap identifies the map by address and level name, not by `g_mapSerial`; reloading the same level can keep stale exploration.**
`src/engine/hud/automap.c:221-228`, `src/engine/engine_second.c:431` (`S.view.level = hash(name)`).
`src/engine/engine_subsystems.c:414` already keeps `g_mapSerial` with the comment "counts maps; two
may have the same address", and `MAP_Shutdown`/`Map_Load` free and reallocate the same zone blocks, so
a new game, `reload`, or loading a saved game of the *same level* normally gets the same `Map *` and the
same name hash. Then `A.map == map && A.level == level`, so neither `known` nor the sheet is reset:
starting a new game on a level played earlier shows the previous session's revealed area and sheet;
loading a save shows what the current timeline had explored. If the allocator returns a different
address instead, everything resets — the behaviour depends on malloc address. (The dangling `A.map`
while `Engine_Map()` is NULL is not dereferenced because `follow_player` returns early and
`Automap_Step` checks `map == NULL` first; that part is safe.)

**M5 — `Automap_Draw` fixed-point conversion overflows far from the shown sheet.**
`src/engine/hud/automap.c:262-267`: `a` and `b` are `(int)((...)*65536.0f)`; `a += du` / `b += dv` are
signed additions. `(v->at - left)/unit` exceeds 32767 pixels (INT_MAX/65536) at about 262,144 world units
from the shown sheet at 8 units/px (double that at far). While a new sheet is being made, `A.there`
stays 1 and `A.shown` is the old sheet (`automap.c:236-243,253-256`); a script teleport, a saved-game
load at a distant spot in the same level (with the pointer-reuse issue above), or any large level puts
the player far from `A.shown`. The float-to-int cast and the adds are then UB; on saturation the map
becomes a uniform grid/wrong pattern, on wrap it can briefly index other cells. The bounds check at
272 keeps this from being an out-of-bounds read, so this is wrong output/UB rather than corruption.

**M6 — `floor_face` writes `cut[48]` for a 48-vertex face with 48 scanline crossings, and silently truncates larger faces.**
`src/engine/hud/automap.c:90,105,108-116`. `cut` has `CORNERS = 48` entries and `n` can be 48; a simple
48-vertex zig-zag face alternating above/below a scanline produces 48 intersections, so when `cuts == 48`
the next crossing does `cut[48] = c` — a stack write one float past the array. Faces with more than 48
vertices (the loader allows up to `uint16_t`, `Map_ConvexOutline` supports 255) are clipped to the first
48, so the polygon is closed with a spurious edge from vertex 47 to vertex 0 and the spans are wrong
even when the array does not overflow.

**M7 — Recordings (`--playdemo`) lose all gauges and messages on a second-screen machine, and the lower screen is not updated.**
`src/engine/engine_demo.c:226-240`: `draw_hud` skips `Hud_Draw` when `Engine_HasSecondScreen()` is true.
But `EngineDemo_Frame`/`play_frame` (`engine_demo.c:311-340,637-...)` returns before `phase_present`
and never calls `Engine_SecondScreen`/maintains `S.fb`. On the 3DS (or desktop with a simulated second
screen) a recording shows the world with no health/ammo/messages anywhere, and the lower screen keeps
whatever was there before (menu/page); the old one-screen build drew the recording HUD on the first
screen. The same skip exists for the attract/demo path over `Engine_FlicAttract` only while the menu
is open; with the menu closed over a demo the gauges show `EngineDemo_Stat` but the map page uses stale
`S.me` because `follow_player` returns for `EngineDemo_Stat() != NULL` (`engine_second.c:394`).

**M8 — On the software renderer, opening the menu with a second screen blacks the first screen.**
`src/engine/engine_frame.c:890-897`. When `Menu_IsOpen()` and not `(Gpu_On() && map != NULL)`,
`Engine_HasSecondScreen()` makes the code `memset(live_fb, 0)` and blit that instead of drawing the
world or even the menu; with the menu now on the lower screen the top is plain black while the menu is
open. On the 3DS default GPU path the `still` branch keeps the frozen world visible
(`engine_frame.c:982-1084`), so this meets a player when the chip is unavailable (`g_noChip`) or
`--renderer 0` is used — exactly the case the software fallback exists for. It also means the statement
"The top screen shows the game and nothing else" (`docs/PORT-3DS.md:100`) is not true there.

### LOW

**L1 — Exit choice plus a script-opened PDD section: `openSection` survives and overrides the exit map.**
`src/engine/engine_second.c:432-444`. While `S.view.choosing > 0`, the first block does not clear
`pdd->openSection` (`if (S.view.choosing == 0) pdd->openSection = -1`). If a script set
`openSection = PDD_LINK` (or any section) when raising the exit offer, the exit transition sets
`S.view.section = PDD_MAP` at 441, but the next frame's block at 432 sets `S.view.section` back to
`PDD_LINK`; `draw_data` then draws the link page (no route/markers) for the whole choice. After
`Stay`, the block consumes `openSection`; `S.view.page` is restored from `S.before` but
`S.view.section` is not saved/restored, so a Data page that was on Link before the exit comes back on
Map. Input: script sets PDD section and offers an exit in adjacent frames.

**L2 — Five centerprint lines are clipped by the 38-row gauge strip.**
`src/engine/engine_second.c:274-288`: with `lines = 5`, `free = 36 - 40 = -4`, offset = 1; the fifth
line starts at row `1 + 4*8 = 33` and has 8 rows, but only rows `0..37` are hashed/copied to `S.fb`.
`EngineLevel` pushes 5 lines for "Leave for:" + 4 choices (`engine_level.c:210-223`), so the bottom
three rows of the last line are cut on the second screen (the selected destination title is still on
the PDD map, so it is not completely lost). Same for 5 simultaneous script messages.

**L3 — `Engine_SecondList` can strand a touch-only exit choice.**
`src/engine/engine_second.c:406-415`, `press` at `222-225`. `sb_toggle1`/`sb_toggle2` (script or
bound console command) call `turn_to()` even when `S.view.choosing > 0` or the menu is open. At an
exit this leaves the exit map/keys and switches to Weapons/Items/Map; afterwards the four page
buttons are refused while `choosing != 0`, so a player using only touch cannot get back to
Travel/Stay (keyboard/pad/SELECT still can). The lower-level function should ignore both states.

**L4 — `known` row index is off by one at every 128-unit cell boundary.**
`src/engine/hud/automap.c:255,274-276`: `line = floor(top/CELL) + CELLS/2 - 1` and
`r = line - (q >> cell)`; at `q = 0,16,32,...` (where `top` is a multiple of 128 and `y` is exactly
on the next boundary) `r` is one less than `floor(y/128)+128`. One pixel row per cell boundary tests
the adjacent cell's reveal bit, producing a 1-px gap or bleed along horizontal cell edges.

**L5 — `known` only covers ±16384 units; a level/player outside that shows only grid.**
`src/engine/hud/automap.c:216,229-234`: indices are clamped to `0..CELLS-1` without any fallback, so if
the map's coordinates are offset beyond `128 * 128 = 16384` from the origin the reveal loop never sets
a bit and `Automap_Draw` can never draw a floor. The limit is undocumented in `automap.h` and not
tested.

**L6 — Undrawn key slots and zoom margin swallow drags that should turn the player.**
`src/engine/hud/hud_lower.c:252-260` and `src/engine/engine_second.c:191-204`: `Lower_KeyAt` returns
keys 2/3 for the PDD page although `Lower_DrawKeys` passes `NULL` names for them on every section
except Link; `press_data` still returns 1 for those keys (the `key < 2 || (key == 2 &&
LINK)` fails, but the function returns 1 at 204), so a drag beginning in the empty right-hand area of
the Data key row never turns. `Lower_ZoomAt` has no upper x bound, so x 308..319 in the corner rows
also blocks turning although nothing is drawn there. `docs/PORT-3DS.md:92` says drags are not taken
only when they begin "on something that can be pressed".

**L7 — Docs and comments that are not true.**
`docs/PORT-3DS.md:100`("top screen shows the game and nothing else") — `ConsoleUI_Draw` still writes
the console over the top screen (`engine_frame.c:896,903,1083`) and the software menu path makes it
black (M8). `docs/PORT-3DS.md:108`("Previous, Next, Open") — Open exists only on Link; other sections
have two keys; the exit uses four. `docs/PORT-3DS.md:112-113`("Back in the corner") — not drawn on
the main menu outside a game (`engine_second.c:382-383`), though the corner still closes it.
`docs/PORT-3DS.md:116-118`("only rows that changed go to the screen", "the PDD every two seconds") —
`draw_gauges` sends the whole 38-row strip whenever any gauge pixel changes, map/carried/PDD send the
whole 160-row band, `draw_menu` writes and presents all 240 rows every second frame even when nothing
changed (`engine_second.c:453,469-472`), the PDD at an exit redraws every 0.25 s, and the menu is
redrawn at 15 Hz at 30 fps. `engine_second.c:6` ("the picture itself (S.fb) is written here only,
while that processor stands still") is contradicted by H2 for the `PAL_Video_Update` paths. "The menu
is on the bottom screen too ... all touchable" — the remap capture "Proceed? (y/n)" prompt cannot be
answered by touch (only cancelled via the corner; `press_menu` returns 1 while `Menu_Capturing()`),
and text entry likewise has no touch input.

**L8 — Tests claim more than they check.**
`src/engine/tests/engine_second_selftest.c`:
- `test_top` (line 97, comment "the picture with a page open and with the menu is the same one")
  never opens the menu and never compares the first-screen framebuffer with/without menu; it only
  draws the PDD into a scratch array and compares the first 60 columns of 38 rows with the bottom
  screen's gauge strip, so it cannot detect HUD/PDD/menu pixels left on the top screen.
- `g_rows` (`45,57`) is accumulated but never asserted; "only rows that changed" is untested (a
  full 0..240 present on every frame would pass the wrapper's memcmp and all page hashes as long as
  the values match).
- `test_map` (`320`) compares two rotations of the same `Automap_Draw` output with a 5-neighbour
  tolerance; a mirrored or wrongly oriented sheet would pass. It never tests against map/world
  geometry, sheet edges, faces wholly/partly outside the sheet, degenerate/NaN/48-vertex faces,
  `half` against `ink`, the known-cell boundary, map free/reload identity, or `Automap_Forget` while
  a sheet is half made.
- No coverage of PDD map pages 8..11 (M1), exit Travel (only Next+Stay), page/section restore, menu
  save/load/typing/capture/remap/credits scrolling/greyed rows, stale `take()`, `Engine_SecondFree`,
  recordings, or centerprint clipping. The `nosize` branch checks only `g_asked==1 && g_presents==0`;
  it does not run the actual desktop PAL backend.

**L9 — Lower screen is stale during movies.**
`engine_flic.c`/`Engine_Frame` early-return while a FLIC is up; `Engine_SecondScreen` is not called,
so the bottom keeps showing the previous page or the attract menu for the whole cutscene (only the
top is cleared/redrawn by the movie). This was acknowledged in the old comments, but it is still
visible; recordings (M7) are worse because the HUD is also suppressed on top.

## Checked and found right

- `Lower_DrawArrow` bounds check at `hud_lower.c:212` prevents writes outside the map rect even for
  the selftest's out-of-range coordinates; `at` is computed before the check but never dereferenced.
- `Lower_DrawPage`/`Lower_DrawCase`/`Lower_DrawKeys`/`Lower_DrawZoom`, `part()`, and `Hud_DrawStatbar`
  stay within `S.fb` for valid sheets; `part()`'s source-rect and destination checks and the `fill`
  call sites are bounded for the 320x240 buffer.
- `draw_gauges`'s 320x200 scratch is large enough for `Hud_DrawStatbar` and for the shifted 160-row
  text window (max offset 15 + 160 < 200); only rows 0..37 are hashed/copied.
- `height` fills/reads are bounded to rows 0..447, columns 0..511 for finite data; `half` is
  `[224][256]` and `halve_row` writes `half[row/2]` only for odd rows 1..447; `known` reads in
  `Automap_Draw` are guarded by `(unsigned) r < CELLS && (unsigned) k < CELLS`.
- Sheet swapping in `go_on` happens on the main thread in `follow_player` before `draw_map`; no
  helper thread touches `A`/`sheet`/`known`.
- `Automap_Draw`'s `q`/`p` bounds check rejects negative and out-of-range indices (cast to
  `unsigned`), so M5's overflow is UB/wrong output, not an OOB read; its own output is bounded by
  `v->x0..x1`, `v->y0..y1`, which the engine fixes at 9..311, 38..198.
- `n3ds_second` (`pal_n3ds.c:739-757`) pairs two source rows into one `u32` in the right
  low/high/column order matching the old per-pixel `dst[x*240 + 239-y]` layout; offsets are 4-byte
  aligned (`y` and `from` even), `to`/`from` are rounded outward and validated, and `left` 0..288 +
  32 stays inside 320 columns. The palette is snapshotted by `PAL_Video_SetPalette` only after
  `jobs_wait`.
- Row merging in `PAL_Video_PresentSecond` preserves pending rows if a GPU `draw()` returns before
  `C3D_FrameBegin`; only ranges already passed are widened, no rows lost.
- Every engine draw site marks the rows it actually writes in `S.from/S.to`; the selftest wrapper's
  `memcmp` would catch an unpresented changed row. `Lower_DrawCase`'s rows 198..239 are rewritten
  with identical bytes on content-only redraws, so excluding them from `changed()` is harmless.
- Touch handling for a finger held across a movie, page change, menu opening, level change and exit
  choice is covered by `S.finger`/`S.taken` and the `frame - S.frame > 1` guard; a drag started on a
  drawn field/button does not turn (modulo L6).
- PDD page hashing includes the PDD struct, live stat (except the static area-map case) and chat text;
  touch actions force `S.next = 0; S.page = 0` so `V`/scroll changes are redrawn immediately; the exit
  repaint at 0.25 s covers selection/blink.
- One-screen desktop path: `PAL_Video_SecondScreen` returns 0, `Engine_HasSecondScreen` is false,
  every new branch falls back to the old `Menu_Draw`/`Hud_Draw`/`Engine_DrawPdd` behaviour;
  `row_step` is arithmetically identical to the old inline step; the `PAL_Video_PresentSecond` /
  `Engine_DrawPdd` signature changes have all in-tree callers updated.
- `Menu_ItemAt` geometry matches `draw_art` (same `sy`/`row_step`, same `54*sy` origin, same remap
  15-row stride and `g_remapTop`) for the retail-art path on main, options, audio, save/load, remap
  and credits; the mismatches found are the hit-box overrun M3 and the fallback font layout (when
  `g_artOk` is false, `Menu_Draw` draws at `12+lineHeight+8` with different spacing while
  `Menu_ItemAt` still assumes the art layout; not a 3DS default with the shipped fonts).
- `Engine_SecondMouse` leaves desktop/one-screen behaviour equivalent to the removed `engine_mouse`
  and uses the same movie-gap guard on the 3DS.

## Summary

| id | grade | file:line | one sentence |
|---|---|---|---|
| H1 | HIGH | src/engine/hud/automap.c:105-125 | A NaN-map-vertex face produces NaN cut points and an out-of-bounds `A.height` write loop from an undefined float-to-int cast. |
| H2 | HIGH | src/engine/engine_second.c:85-91,447; src/pal/n3ds/pal_n3ds.c:759-772 | `Engine_SecondFree`/`Engine_SecondScreen` only wait job rows, not the `jobs_later` present that reads `S.fb` in `n3ds_second`, so `S.fb` can be freed or overwritten while the helper is reading it (use-after-free on quit, torn updates in software attract). |
| M1 | MEDIUM | src/engine/hud/hud_lower.c:23,40; src/engine/hud/hud_pdd.c:22,216,361 | `SHEET_KEY` EXTRA+32..35 collides with PDD map keys EXTRA+32..35 for pages 8..11 (`dome1`, `downtown`, `labs`, `mall1`), so those maps decode frames from the lower HUD sheets (or vice versa). |
| M2 | MEDIUM | src/engine/engine_second.c:138-158,240-245 | `take()` maps the tapped field index to the live list while the screen still shows a list up to three frames old, so a pickup/use shift can select or use the wrong item; the first tap on the current item also uses it contrary to the docs. |
| M3 | MEDIUM | src/engine/menu/menu.c:1134-1141,1175; src/engine/engine_second.c:163 | With 7 items (Main, Audio) the last row's hit box extends to y=194 over the note/blank strip at y=190, so tapping the bottom of the main menu activates Quit and tapping Audio's note activates Back. |
| M4 | MEDIUM | src/engine/hud/automap.c:221-228; src/engine/engine_second.c:431 | Automap keys the map by pointer and level-name hash rather than `g_mapSerial`, so reloading/new-gaming the same level may keep stale `known`/sheet depending on allocator address reuse. |
| M5 | MEDIUM | src/engine/hud/automap.c:262-267 | `a`/`b` fixed-point values overflow `int` when the player is ~262k units from the shown sheet (teleport/saved game while a sheet is pending), giving UB and a wrong/garbage map (bounds check prevents OOB). |
| M6 | MEDIUM | src/engine/hud/automap.c:90,105-116 | A 48-vertex floor face with 48 scanline crossings writes `cut[48]` one float past the stack array, and faces with more than 48 vertices are silently truncated into a mis-closed polygon. |
| M7 | MEDIUM | src/engine/engine_demo.c:239,311-340 | Recordings suppress the top-screen HUD on a second-screen machine while never calling `Engine_SecondScreen`, so health/ammo/messages are shown nowhere and the lower screen stays stale. |
| M8 | MEDIUM | src/engine/engine_frame.c:890-897 | With the software renderer and a second screen, opening the menu replaces the top-screen picture with black instead of the frozen game. |
| L1 | LOW | src/engine/engine_second.c:432-444 | A script-set `pdd->openSection` is not cleared while an exit choice is active and overrides the exit map section next frame; after cancelling, the previous Data section is not restored. |
| L2 | LOW | src/engine/engine_second.c:274-288 | Five centerprint lines start at row 1 and the fifth line's bottom three rows are clipped because only the 38-row gauge strip is copied. |
| L3 | LOW | src/engine/engine_second.c:406-415,222-225 | `sb_toggle1/2` can switch away from the exit page while choosing, after which the page buttons are refused and a touch-only player cannot reach Travel/Stay. |
| L4 | LOW | src/engine/hud/automap.c:255,274-276 | The `known` row index is one too small at every 128-unit cell boundary (`q % 16 == 0`), so one pixel row per cell edge tests the neighbouring cell's reveal flag. |
| L5 | LOW | src/engine/hud/automap.c:216,229-234 | Reveal indices outside ±16384 world units are simply dropped, so a level/player beyond that never reveals any cell and the map stays a bare grid. |
| L6 | LOW | src/engine/hud/hud_lower.c:252-260; src/engine/engine_second.c:191-204 | Empty PDD key slots (keys 2/3 where no label is drawn) and the zoom region's unchecked right edge (x 308..319) return "pressable", so drags there do not turn the player although nothing is drawn. |
| L7 | LOW | docs/PORT-3DS.md:100,108,112-118; src/engine/engine_second.c:4-6,382-383 | The docs/comments overstate: top is not only the game (console still draws there; software menu is black), "Open" exists only on Link, Back is not drawn on pre-game Main, rows are sent in bands/full menu every 2 frames, PDD redraws at 0.25 s at exits, `S.fb` is written before the present job finishes, and remap capture prompts are not touch-answerable. |
| L8 | LOW | src/engine/tests/engine_second_selftest.c:45-57,97,320 | `test_top` never opens the menu or inspects the real top screen, `g_rows` is never asserted, `test_map` only checks rotation self-consistency, and the PDD map collision, exit Travel, save/load/typing/capture/remap, stale take, sheet lifetime, centerprint clipping and recordings are untested. |
| L9 | LOW | src/engine/engine_flic.c:142-175; src/engine/engine_frame.c:1359-1364 | While a FLIC movie plays the lower screen is never updated or cleared, so a previous page or the attract menu remains under the movie. |


## Resolution (by the author of the step)

| id | answer |
|---|---|
| H1 | Fixed: a face with a corner that is no number, or absurdly far away, is left out. The levels have none. |
| H2 | Right for pictures that go out without the chip (menu before a game, software). Fixed: `PAL_Video_SecondWait` waits for the present as well; before each drawing and before the memory is given back. With the chip `PAL_Gpu_Wait` had been called already. |
| M1 | Right, and the best find: "Downtown" and three other area maps would have shown a button's art. The keys begin after the PDD's now, and two static assertions keep them apart. The test looks at all 23 area maps and at the buttons after each. |
| M2 | Fixed: a touch means what the screen showed (`S.list`); what is gone meanwhile is not taken. That the lit item is used by the first touch is meant; the hint and the document say so now. |
| M3 | Fixed: nothing at or below row 190 belongs to an item. |
| M4 | Fixed: `Engine_MapSerial`. A map that is loaded again is unknown again. |
| M5 | Fixed: a sheet that is far away counts as none. |
| M6 | The overflow is not there: a face of n corners has at most n crossings, and the last index is n - 1. The cut-off corners were true: faces with more than 64 are left out; the most in ten levels measured are 26. |
| M7 | Fixed: a played recording has the lower screen too, and the map follows its player. |
| M8 | Fixed: the world stays there with the software renderer as well. |
| L1, L3 | Fixed. |
| L2 | Fixed: five lines stand 7 apart and fit. |
| L4 | Not so: the sheet's upper edge lies on a square's edge, its first row is just below it and belongs to the square below, which is what the `- 1` says. |
| L5 | Ten levels measured: all between -7,936 and 9,946 units; the limit is 16,384. |
| L6 | Fixed. |
| L7 | Document corrected. The question of Remap Controls stays with the buttons. |
| L8 | Test extended: the top screen under the menu and with a message, the area maps, the last row, a movie, beginning again, a far-away player. Not covered: "Travel", typing. |
| L9 | Fixed: dark during a movie. |

Changed after this review, for speed, and covered by the test only: the map's sheet holds what is known and the grid itself, is drawn in
strips, and the gauges are drawn when their data differ.
