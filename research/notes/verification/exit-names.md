# Verification — exit names (`evidence/change.diff`)

**Reviewer:** `litellm/deepseek-v4.1-flash`  
**Date:** 2026-12-25

Scope: the changes in `src/engine/engine_second.c`, `src/engine/hud/hud_lower.c`,
`src/engine/hud/hud_lower.h`, and `src/engine/tests/engine_second_selftest.c`, against the
current source and `src/engine/world/world_players.c`. KB lookup: Obsidian search returned
no relevant notes; Cognee recall timed out. Review is from the local diff and sources.

## Findings

**None.** I tried the cases below and did not find a reachable correctness, bounds, or
C11 defect in this change.

## What I checked and found correct

### Scratch-picture bounds and rows above 0 (counts 1..5)

`draw_gauges()` allocates `top[LOWER_W * 200]` and only copies rows `0..LOWER_TOP-1`
(`engine_second.c:292,320`). `Lower_DrawChoice()` at `hud_lower.c:147-160` writes only
inside the 320-pixel width and rows 0..34 for every reachable count:

| count | header? | `y` | text baselines | highlighted rows (`row-1 .. row+5`) |
|---:|---:|---:|---|---|
| 1 | yes | 12 | 19 | 18..24 |
| 2 | yes | 8 | 15, 22 | 14..20, 21..27 |
| 3 | yes | 5 | 12, 19, 26 | 11..17, 18..24, 25..31 |
| 4 | yes | 1 | 8, 15, 22, 29 | 7..13, 14..20, 21..27, 28..34 |
| 5 | no | 1 | 1, 8, 15, 22, 29 | 0..6, 7..13, 14..20, 21..27, 28..34 |

The selection fill is `x = 68`, width `190` (`hud_lower.c:30-31,158`), i.e. columns
68..257 inclusive, all within `LOWER_W == 320`. For count 5 the first selected row's fill
starts at row 0; nothing reaches a negative row. I also read the actual
`fonts\pdfntdul.sfd` metrics from `TC/TNP.VPK` in memory: normal letters are 5x5 with
`originY == 0`; punctuation has negative `originY` (moves down, not up); the tallest
nonstandard glyph in the font is height 7. Even with that worst glyph at baseline 1, the
bottom is row 7, far below the 200-row scratch buffer and below the gauge separator. The
`part()` clip at `hud_lower.c:67` also rejects negative rows. No out-of-bounds write was
found for count 1..5.

`Lower_DrawChoice` itself has no defensive guard for `count > 5`; a direct external call
with `count == 6` would compute a negative `y` and `fill()` has no bounds check. That is
not reachable through this change: `EngineLevel_OfferChoice()` caps at `CHOICES_MAX == 5`
(`engine_level.c:71,1178`) and `draw_gauges()` calls the drawer only when
`EngineLevel_Choices()` reports `choices > 0`. I therefore do not count it as a finding.

### Every `World_LevelTitle` fits the 190 px box and stays off the gauges

Using the actual `fonts\pdfntdul.sfd` glyph widths/origins from `TC/TNP.VPK` and the 21
titles in `world_players.c:13-35`, every title's rendered horizontal extent is within
`[70, 254]`, inside the box `[68, 257]`. The longest title, level 8
`"Hord Munitions Storage Facility"` (31 chars), spans x 70..254; its text rows are
`row..row+4` and its selection fill is `row-1..row+5`. The worst selected row is row 29,
so the fill ends at row 34 and the text at row 33, leaving row 35 blank before the gauge
separator at rows 36-37 (`engine_second.c:318` / `hud_lower.c:141-142`). The header
`"Leave for:"` spans x 133..189 and is inside the same box. No title reaches the gauge
art or the separator.

### Hash / redraw decision

`draw_gauges()` hashes the centerprint count/text, stat, lamp, and, only when
`choices > 0`, the offered level list bytes and `chosen` (`engine_second.c:290-308`).

- **Choice selection changes:** `chosen` is included; changing 0..4 changes the hashed
  bytes. The hash is recomputed on the next `turn == 1` and redraws the lit row.
- **Choice list changes with the same count:** the `levels` bytes change, so the hash
  changes. A different count changes the number of bytes hashed.
- **Choice starts/ends:** `S.view.choosing` changes, so `memcmp(&S.view, &S.was, ...)`
  clears `S.drawn` (`engine_second.c:485-486`), forcing a redraw even before considering
  the hash. On the end of a choice the choice bytes disappear from the hash and the
  previous centerprint/place state is drawn again.
- **Same text / same choice:** the same list, `chosen`, stat, and centerprints produce the
  same hash, and `S.drawn` suppresses an unnecessary rewrite. Repainting the same choice
  while a centerprint arrives during a choice is harmless (it is a redraw, not stale
  output).
- **No choice:** `levels` is `NULL` and `chosen` is 0; the `choices > 0` branch is skipped.

I found no path where a changed visible choice state keeps the old hash. FNV-1a is used
consistently with the surrounding code; `chosen` changes are distinct under the
xor-then-odd-multiply step, and the selection/view transition also forces `S.drawn = 0`.

### NULL `levels` when there is no choice

`EngineLevel_Choices()` only writes `*levels` and `*selected` when `L.state ==
ENGINE_LEVEL_CHOICE` (`engine_level.c:1224-1231`). `draw_gauges()` initializes
`levels = NULL`, `chosen = 0` and uses `levels` only under `choices > 0`
(`engine_second.c:296-306,312-313`). If the state is running or `ENGINE_LEVEL_GOTO`, the
return is 0 and neither the hash nor `Lower_DrawChoice()` touches `levels`. State
`ENGINE_LEVEL_CHOICE` can only be installed after a non-empty valid list is accepted
(`engine_level.c:1183-1188`), so a positive return always has a non-NULL array and a
valid selected index.

### Centerprint arriving during a choice

`draw_gauges()` still includes the centerprint ring in the hash, but the drawing loop is
guarded by `choices == 0` (`engine_second.c:314`), so the ring's stale `"Leave for:"` /
choice lines (populated by `text_show()` for the first screen) are not duplicated or
drawn over the new choice. A centerprint arriving while a choice is active changes the
hash and can cause an extra redraw of the same choice, but cannot change which level is
drawn, overwrite the list, or cause an out-of-bounds read. `text_clear()` clears the ring
on cancel/accept (`engine_level.c:1207-1213,1142-1150`), so no stale choice/centerprint
remains after the choice ends. The unrelated centerprint is suppressed on this strip while
the choice is active; that is a display tradeoff, not a wrong-result bug in the new
list drawing.

### `ENGINE_LEVEL_GOTO`

`EngineLevel_Choices()` returns 0 for `ENGINE_LEVEL_GOTO` (`engine_level.c:1226-1227`),
so `draw_gauges()` takes the `choices == 0` path: `Lower_DrawGauges(..., lines > 0)` and
the original centerprint `Text_Draw()` loop. `Lower_DrawChoice()` is never called. The
`text_show()` GOTO path still supplies its two 23-char centerprint lines
(`engine_level.c:215-218`). Thus the one-target path remains the old way.

### Menu opened over a choice

`Engine_SecondScreen()` takes the menu branch before gauge drawing
(`engine_second.c:487-489`), clears the whole lower-screen buffer, and draws the menu.
Opening/closing the menu changes `S.view.menu`, so `memcmp(&S.view, &S.was, ...)` clears
`S.drawn` on the transition back; `draw_gauges()` consequently redraws the choice even
though `S.gauges` was not invalidated while the menu was up. Input while the menu is open
is handled by the menu branch (`phase_input`, `engine_frame.c:619-674`), so it cannot
select/cancel the exit behind the menu. No stale choice or missed redraw was found.

### Would `test_names()` really fail with the old drawing?

Yes. The old path in `draw_gauges()` painted only `Lower_DrawGauges()` and the 23-char
centerprint text; it never painted a 190-pixel-wide run of palette index 232 (the
selection highlight). `lit_row()` (`engine_second_selftest.c:357-367`) would return -1,
so the first `CHECK(row >= 0 && ...)` in `test_names()` fails for every iteration.
Independently, the old 23-char line (`"> "` plus 21 title chars) is drawn at x=75 with
the menu font, not at the new centered width/31-char extent, so the `right >= 250` check
would also fail. The new test is therefore not passing vacuously.

### Include, boundary, provenance, and C11

- `hud_lower.c:16` adds `#include "world/world_players.h"`; this resolves through the
  engine's `-I.` include path, and `hud_pdd.c` already includes the same header.
- The only new cross-module symbol is `World_LevelTitle`; `src/engine/Makefile`'s
  `BOUNDARY_OK` already allows the `World_` prefix. No new libc calls were introduced
  (`strlen` was already used). The existing built copy of the identical sources reports
  `PAL boundary OK` and `provenance: every file has a statement: OK`; the `second` log
  reports `engine_second_selftest: 837 checks, 0 failures`.
- All four touched files retain their `Provenance` header; no new source file was added.
- `cc -std=c11 -pedantic -Wall -Wextra -Wno-unused-parameter -fsyntax-only` on the three
  changed C files produced no diagnostics. The new declarations, mixed declarations, and
  nested `hash(hash(...))` call are valid C11; the inner call does not modify `h`, so there
  is no unsequenced side effect. `(size_t) choices * sizeof *levels` has the intended
  size, and `World_LevelTitle()`'s result is only passed for validated level numbers.

No further findings.
