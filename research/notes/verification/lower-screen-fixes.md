# Review — lower-screen fixes (second pass)

Reviewer: `litellm/deepseek-v4.1-flash`.
I am another reader of this change, not a stronger one; the author knows the code better.
Read-only pass over `src/`, `evidence/first-review.md` and `evidence/change.diff`.

## Fixed answers checked

- H1: holds. `automap.c:104` rejects any face with a non-finite or >1e6-pixel vertex coordinate before
  the scanline loop, so the NaN `cut[]`/`(int)NaN` write is gone.
- H2: holds. `PAL_Video_SecondWait` is `jobs_wait()` and is called at `engine_second.c:90`, `474`, `513`
  before every `S.fb` write/free; the present job (and GPU `draw`) calls `n3ds_second()` before the
  waiter returns. No ordering hole found.
- M1: holds. Lower sheets are at `EXTRA+48..51`; PDD sheets end at `EXTRA+47`; both static assertions
  compile (`hud_lower.c:24-25`, `hud_pdd.c:73`). Only defect is cosmetic: four sheets are now cached
  twice under different keys.
- M2: mostly holds, but see F1: `S.list` is used for the tapped kind, yet `lower_input()` still rewrites
  `S.view.first` from the *live* stat before `press()` substitutes `S.list`.
- M3: holds. `menu.c:1139` excludes `y >= 190*sy`; note at 190 no longer maps to the last item.
- M4: holds. `Engine_MapSerial()` increments at both `g_map` assignments (`engine_subsystems.c:433`,
  `1489`) and `Automap_Step` keys on it, so a reload of the same map always resets `known`/sheet.
- M5: holds. `there` at `automap.c:315` caps the offset at 65536 units; the worst `a0/b0` (including
  `dx`, `dy` and 159 row steps) is below 5.7e8, inside `int`, so the fixed-point cast/add does not
  overflow and out-of-sheet coordinates fall into the bounded grid path.
- M6: the overflow part holds: `go_on` filters `vertexCount > CORNERS` and `CORNERS == 64`, so with
  `n <= 64` at most 64 crossings are written at indices 0..63. Faces with 65..255 corners are silently
  omitted (NOTE N1).
- M7: holds for gauges, messages and map-follow during `--playdemo` and the attract demo
  (`engine_demo.c:331,341`, `engine_second.c:415`), with residuals F3/F4.
- M8: holds. With the software renderer, second screen and a map, the early black branch is skipped and
  the frozen world is rendered (`engine_frame.c:890-897,1002,1075-1080`); no black first screen.
- L1: mostly holds, but see F2: the `openSection` block is still unconditional while an exit choice is
  already active.
- L2: holds. Five lines use `pitch = 7`, last line starts at row 29 and the 8-row scifnt cells end at
  row 36, inside rows 0..37.
- L3: holds. `Engine_SecondList` returns 1 before `turn_to` while menu/choosing is active.
- L4: the author's answer is right. `line = floor(y/CELL)+127`; sheet row 0 is just below the boundary,
  and `colour_row`'s `line - row/16`, `reveal`'s `line - r`, and `corner` agree (checked at row 0 and 16).
- L6: holds. Empty PDD keys return 0 (`engine_second.c:214-215`) and `Lower_ZoomAt` ends at x < 314.
- L7/L8/L9: docs match the code for the points listed; movies call `Engine_SecondDark`
  (`engine_frame.c:1360`) and the lower screen is dark for the movie. Tests still don't cover the exit
  return from a scrolled page, recordings, or the automap bounds.

## automap.c — is a read outside the sheet possible?

No. The proof for the rewritten `piece` path:

1. The guard at `automap.c:341-342` requires `floor(a/65536)` and `floor(a1/65536)` (and `b`, `b1`) to
   be in `[1, W-2]` / `[1, H-2]`, where `(W,H)` is `(512,448)` near and `(256,224)` far (`far` half
   sheet). `a1 = a0 + 16*du`, and every sampled position `a0 + t*du` (`0 <= t <= 16`) is between `a0`
   and `a1`, so every sampled exact coordinate also has its integer part inside that interval.
2. In the packed 9.7 fields, `L_a(i) = floor(a0/512) + i*floor(du/512)`. Since `floor(x) >= x-1` and
   sums of floors are at most the floor of the sum:
   `a_i/512 - (1+i) <= L_a(i) <= floor(a_i/512)`.
   With `a_i >= 65536` and `i <= 16` this is at least `128-17 = 111`; the upper bound is at most
   `65407` near and `32639` far. The same holds for `L_b` with upper bounds `57215` near / `28543` far.
   Both fields therefore stay in `[111, 65535]` for all 16 additions: no low-field wrap, no carry and
   no borrow into the high field even with negative `du`/`dv`, so `at += step` is exact packed
   arithmetic.
3. The extracted column is `L_a>>7` (bounded by `floor(a_i/65536) <= W-2`) and the row is
   `L_b>>7 <= H-2`; for far, `W=256` and `bits=8` keeps the same 0..254 range (bit 8 is zero because
   `a_field>>7 <= 254`). Hence `index = q*wide + p <= (H-2)*wide + (W-2) < H*wide`. Both `q` and `p`
   are non-negative. The fallback path at `automap.c:352` explicitly checks `p < wide && q < high`.
   The colour table is indexed by bytes that are only ever written as `kind(0..6) | 8 | 16` (<=30 < 32).
4. `floor_face` checks non-finite/far vertices (`104`), `n <= 64 <= CORNERS` is enforced in `go_on`
   (`225`), `cut[64]` is written at indices 0..63, rows are clamped to 0..447 and `k` to 0..511.
   `reveal` returns unless its 16x16 block starts in the sheet, and `colour_row`/`halve_row` guard all
   `height`, `ink` and `half` neighbours. Nothing reads outside `height`, `ink` or `half`.
5. `reveal` on `A.made` (`274`) does AND-clear `P_HIDDEN` in rows that may still be uncoloured
   (uninitialised on the first sheet, old sheet image later). Those bytes are never read by
   `Automap_Draw`: every `ink` byte is rewritten by `colour_row` and every `half` byte by `halve_row`
   before `A.shown` is swapped to it. This is a harmless read-modify-write of stale/uninit bytes, not
   an out-of-bounds read.

## Findings

### LOW

**F1 — `lower_input()` still resets the scroll offset from the live stat, while `press()`/`take()`
resolve the tap against the stale `S.list`.**
`src/engine/engine_second.c:140-141`, `238-242`, `155-158`, `262-266`.
`lower_input()` calls `Lower_FieldAt(&in, S.view.page, 12, LOWER_TOP+4)` with the *live* `stat_now()`
and sets `S.view.first = 0` when the first field is invalid; `press()` then replaces `in.stat` with
`&S.list` but keeps `in.first == 0`. Concrete state: Items page scrolled with "More..." to
`first = 11` (more than 12 item kinds, screen shows kinds 11/12, current item is kind 0); before the
next `draw_carried` (only on `turn == 2`), two last-copy kinds disappear (script or two uses) so the
live count is <= 11. On the next touch `lower_input()` resets `first` to 0; the tap on the visual field
0 resolves to field 0 of the old `S.list`, `take()` reads `S.list.itemList[0]` (kind 0), finds it is
already current (`k == 0`) and `i == lit`, and uses kind 0 while the screen was showing kind 11. The
same reset also loses the scroll offset when returning from an exit choice whose page was Weapons
with `first > 0` and `itemCount_used <= first` (the DATA page's `carried()` is `itemCount_used`).

**F2 — A script-opened PDD section during an ongoing exit choice still replaces the exit map (L1
residual).**
`src/engine/engine_second.c:458-471`.
The `openSection` block runs unconditionally, before the `choosing` transitions, and only the entry
frame (`S.was.choosing == 0`) forces `PDD_MAP`. With an exit already offered (`choosing > 0`,
`S.was.choosing > 0`), a script setting `pdd->openSection = PDD_LINK` on any later frame sets
`S.view.page = LOWER_DATA; S.view.section = PDD_LINK` and clears `openSection`; the exit map (the
destination choices) is replaced for the rest of the choice. Conversely, if `openSection` is set on
the same frame the exit starts, the entry block overwrites `S.view.section` with `PDD_MAP` after
consuming the request, so after Stay the script's section is never shown and `S.before` restores the
pre-script page.

**F3 — In a recording, the PDD's dossier pages draw the live game's stat instead of the recorded
stat.**
`src/engine/engine_subsystems.c:1823`; `src/engine/engine_second.c:347-348,377-378`.
`lower_input()`/`data_signature()` use `stat_now()` (`EngineDemo_Stat()` in MODE_PLAY), but
`Engine_DrawPdd()` always passes `in.stat = Engine_StatState()`. In `--playdemo` there is no live
player, so `Engine_StatState()` is NULL (or, after returning to the menu and letting the attract demo
run, stale from the previous game). Touching a Data tab in a recording shows "No Weapon/Item/Armor/
Enemy Information" (or the old game's dossier) while `data_signature()` hashes the recording's stat, so
the redraw decision is also keyed to the wrong state; `press_data` passes `stat_now()` to
`Hud_PddInputKey`, so paging uses a different stat than the drawing.

**F4 — In an attract/play recording, `follow_player` can take its map orientation from a stale game
camera slot.**
`src/engine/engine_second.c:425-427`; `src/engine/engine_camera.c:31,80`, `engine_subsystems.c:1478`
(`Engine_SwapMap`).
`EngineCamera_Spawn` stores a slot index in static `g_slot`, and `Engine_SwapMap` (used by
`EngineLevel_LoadForDemo`) resets the pool/player slot but not `EngineCamera`'s `g_slot`.
`play_step` (or `EngineDemo_Draw`) then fills that same `Engine_EntityPool` from the recording; if the
old camera slot now holds a present recorded actor, `EngineCamera_Slot()`/`EngineCamera_View()` return
that actor's angles rather than -1. `follow_player()` then sets `S.me.up = yaw/DEGREES` from the wrong
actor, rotating the map and the player arrow by that actor's yaw instead of the recorded player's view
(fresh `--playdemo` starts with `g_slot == -1`, but the attract demo after a played level does not).

### NOTE

**N1 — Faces with 65..255 corners are silently dropped from the map.**
`src/engine/hud/automap.c:225` (`vertexCount > CORNERS`, `CORNERS = 64`; `map.c`/`Map_ConvexOutline`
allow up to 255/`uint16_t`). Shipped levels measured at most 26, so this is a documented limit rather
than a crash, but a map with a larger face loses that face's floor area entirely.

## Checked, not a defect

- `draw_gauges` (`engine_second.c:292-318`): the strip is not stale in any reachable state. Its hash
  covers `NetStatState` (whole struct, no padding, multiple of 4), centerprint count and text, and
  `Hud_MessageLamp()`. `S.place` and `Engine_Scripts()` only change with the level name, which is in
  `View.level` and forces `S.drawn = 0`; `Hud_WeaplistVisible`/`Hud_ItemlistVisible` cannot be changed
  on a second-screen machine because `Engine_SecondList` returns 1 without calling the toggles. The
  omitted inputs are an implicit coupling, not a current stale state.
- `take()` with `S.list`: the `kind`/`lit`/index mapping is otherwise correct (list entries are
  single-bit masks, `k == 0` means no cycle was needed, `STEPS = 40 > 32`), and a kind gone from the
  live mask is not taken.
- `Engine_SecondDark`: `S.dark` is cleared by the next `Engine_SecondScreen`, `drawn` is reset so the
  full screen is redrawn, and `PAL_Video_SecondWait` precedes both the clear and the present.
- `Automap_Draw` bounds/writes: caller rect is fixed at 9..311, 38..198 inside the 320x240 `S.fb`;
  `colour_row`/`halve_row`/`reveal` stay inside `ink[448][512]`, `half[224][256]` and
  `height[448][512]`.

## Summary

| id | grade | file:line | one sentence |
|---|---|---|---|
| F1 | LOW | src/engine/engine_second.c:140-141,238-242 | `lower_input()` resets `S.view.first` from the live stat before `press()` resolves the tap against stale `S.list`, so a scrolled stale page can map a touch to a different item and the exit return can lose the scroll offset. |
| F2 | LOW | src/engine/engine_second.c:458-471 | The `openSection` block still runs during an active exit choice and replaces the exit map section on any later frame (and a same-frame open is discarded at exit entry/return). |
| F3 | LOW | src/engine/engine_subsystems.c:1823; src/engine/engine_second.c:347-348,377-378 | Recordings draw the PDD dossier pages from `Engine_StatState()` while the lower screen and its signature use `EngineDemo_Stat()`, showing no/stale player data. |
| F4 | LOW | src/engine/engine_second.c:425-427; src/engine/engine_camera.c:31,80 | A stale `EngineCamera` slot surviving `Engine_SwapMap` can supply a recording actor's angles as the map's up direction in the attract/play demo. |
| N1 | NOTE | src/engine/hud/automap.c:225 | Map faces with 65..255 corners are silently omitted by the `CORNERS = 64` filter although the loader accepts them (shipped max is 26). |

## Resolution (by the author of the step)

| id | answer |
|---|---|
| F1 | Fixed: only drawing the page goes back to its beginning, so a touch and the picture agree. |
| F2 | Fixed: a section that is asked for during the choice is dropped. One asked for with the picture in which the choice begins is still lost: the choice comes first. |
| F3 | Fixed: the PDD's pages take the recorded player's numbers too. |
| F4 | Fixed: in a recording the player's own direction is up. |
| N1 | Known, `CORNERS` says so. |
