# Adversarial verification: gpu-step-scene

Model: litellm/deepseek-v4.1-flash (deepseek-v4.1-flash)

Status: COMPLETE (file created early; findings below). Date 2026-12-24.

Scope: src/engine/gpu/gpu_light.c/.h, drawing part of src/engine/gpu/gpu_scene.c,
src/engine/menu/menu.c/.h, src/engine/engine_subsystems.c, engine_frame.c, engine_demo.c,
and their tests. Also read the changed liquid.c and scene.c call sites because questions
2/3/5 ask about them.

Evidence read: evidence/step.diff (all 894 lines), evidence/gpu-resolved.md (incl. Resolution
table), research/notes/analysis/d3d-mode.md (all 528 lines), src/engine/gpu/gpu_light.c/.h,
gpu_scene.c (drawing paths 380-1223, struct 1-150), gpu_scene_selftest.c,
gpu_light_selftest.c, src/engine/menu/menu.c/.h, menu_selftest.c, engine_subsystems.c
(powers/blackandwhite, renderer follow, settings/CON_Update, MNU_Init, map load/swap),
engine_frame.c (frame order, phase_render, demo branch, apply_menu_command), engine_demo.c/.h,
engine_flic.c (behind/queue/attract), engine_level.c (LeaveGame/NewGame/enter_level/Frame),
src/engine/scene/scene.c (scene_lights_chip 984-1010, scene_chip_actor 3715-3741,
scene_render_chip 4549-4599, scene_render dispatch 4699), src/engine/tex/liquid.c,
tex/tests/liquid_hostile_test.c, src/pal/desktop/pal_video.c (FPU bracket), src/pal/pal.h,
src/pal/n3ds/pal_n3ds.c (FPU no-op), config/config.c, config/userdef.c, engine_main.c,
settings_selftest.c, engine_demo_selftest.c, engine_frame_selftest.c, tools/run_tests.sh.
No game data (TNP.VPK/MAPS.VPK) is present in this copy, so no runtime test was run;
"would fail" claims below are from reading assertions and code, except arithmetic worked by hand.

---

## Findings

### F1 (HIGH, memory safety) Negative speed in a frame/sequence liquid gives a negative frame that is used as an array index
- `src/engine/tex/liquid.c:334`:
  `*frame = (int)(llrint((double)q->speed * (double)seconds) % q->amplitude);`
  C `%` keeps the sign of the dividend. `liquid_read` accepts any `speed` for a sequence
  entry except 0 (`liquid.c:172-180`; only `speed == 0` is replaced by 10), so a
  `LIQUID.TXT` line such as `back%d 8 -10 0 0 0` (this exact line is in
  `src/engine/tex/tests/liquid_hostile_test.c:83`, though that test only calls the software
  `Tex_LiquidImage`) is legal.
- Failing input: `Tex_LiquidChip(entry_of("back%d"), 0.35f, &frame, ...)` with count 8,
  speed -10. `speed*seconds = -3.5`, `llrint(-3.5) = -4`, `-4 % 8 = -4`; `*frame = -4`.
  `face_texture` masks only its cache index (`frame & 15`, gpu_scene.c:262) but passes the
  unmasked `frame` to `Tex_LiquidChipImage(entry, frame, ...)` (`gpu_scene.c:270,272`).
  `Tex_LiquidChipImage` calls `liquid_pixels(q, q->sequence ? frame : 0, ...)`
  (`liquid.c:360`); `liquid_pixels` indexes `q->tex[-4]` and `q->tried[-4]`
  (`liquid.c:227-240`). That is an out-of-bounds read/write inside `Liquid`; if the
  out-of-bounds "tex pointer" is non-NULL and `Tex_GetMips` fails, it `Tex_Free`s garbage
  (`liquid.c:229-232`). With a negative speed and `seconds` on the half-step the same
  happens for any negative frame; even frame -1 is OOB.
- The old implementation used `liquid_steps(...)`, which normalised negative values into
  `0..amplitude-1` (`liquid.c:77-82`), so this is a regression. `test_sequence`
  (`gpu_scene_selftest.c:533-550`) walks shipped entries only and never calls
  `Tex_LiquidChip` with a negative speed; no test covers negative sequence speed.
- Fix shape: use the same positive modulo normalisation as `liquid_steps` (or wrap negative
  remainders by adding `amplitude`), and validate/wrap in `Tex_LiquidChipImage` too.

### F2 (MEDIUM, requirement failure) The “There is none: the software draws” note is never drawn on the real (art-font) menu
- `src/engine/menu/menu.c:572-574` makes `Menu_ItemGreyed(0)` return 0 for `MENU_MODES`
  index 0 so the Renderer item remains adjustable. `Menu_ItemNote` at `menu.c:591-592`
  returns the missing-chip note from `Menu_ItemNote(0)`.
- But `draw_art` only draws the selected item's note if the item is greyed:
  `menu.c:1116-1117`:
  `if (Menu_ItemGreyed(g_sel)) drawn += small_centred(..., Menu_ItemNote(g_sel));`
  For the Renderer item (g_sel 0) greyed is now always false, so the note text is never
  drawn there. The non-art fallback (`menu.c:1146-1158`) never draws `Menu_ItemNote` at all.
- Concrete: assets/fonts present (normal game), saved/selected `gpu_renderer = 1`, no chip;
  open Options -> Video -> Video Modes (selected item 0, shows “3D CARD”): the line
  “There is none: the software draws” is absent on screen. The resolution table says it is
  shown below the choice (`evidence/gpu-resolved.md:368`).
- `menu_selftest.c:174` only checks the string returned by `Menu_ItemNote(0)`, not that the
  drawing path emits it, so the test passes while the UI is wrong.

### F3 (MEDIUM, test claim) The new `test_strongest` “flickering changes nothing” check does not fail when the 3B fix is removed
- `src/engine/gpu/tests/gpu_light_selftest.c:367-369`:
  after setting `l[1].reach = 70`, `l[2].reach = 130`, it asserts
  `GpuLight_Strongest(l, 15u, mins, maxs, 2) == 3u`.
- Work by hand with the test's geometry (`at` = 10,30,50,70; box 0..10; rgb 100 each;
  `radius = 100/1.5`):
  - New code (`radius*1.5 = 100` for every light): powers are 100, 96, 84, 64; weakest two
    are l[3] and l[2], result mask 0|1 = 3.
  - Old code (uses `l->reach`): l[0]=100, l[1]=100*(1-400/4900)=91.84,
    l[2]=100*(1-1600/16900)=90.53, l[3]=64; weakest two are still l[3] and l[2]; result
    mask is still 3. The assertion passes with both implementations.
- A discriminating value is e.g. `l[1].reach = 60`: old code makes l[1] = 88.89 < l[2] =
  90.53 and returns mask 0|2 = 5, while the fixed code still returns 3. So the test as added
  does not demonstrate the 3B fix. (The earlier checks at :365-366 also pass both: new code
  is given `radius = 100/1.5` so its stable reach equals the old fixed `reach=100`.)
- This is the one new GPU-light test that would not fail if the fix were removed.

### F4 (MEDIUM, test weakness) `test_full` is not a reliable falsifier of the old group-order bug
- `src/engine/gpu/tests/gpu_scene_selftest.c:465-504` (called from main :787) with the old
  order (group before corners): for a face whose corners fail, `group_of` creates a slot
  with `count == 0` and pushes its index to `groupOrder`. Repeating the same state re-enters
  the `count == 0` branch (`gpu_scene.c:711-720`), pushing duplicate entries, but those
  groups stay `count == 0` and the draw loop skips them (`gpu_scene.c:798-799`). So the
  “drawn twice” assertions (`same == 0`, `indices == triangles*3`) still hold for the
  duplicate entries; they never produce a draw.
- The only real failure in the old code is `P->groupOrder[P->groups++]` writing at index
  1024 after >1024 failed faces. That is an intra-object write into the adjacent `groups`
  field of the same `struct` (`gpu_scene.c:86-89`), not a heap/global redzone: ASan
  (`-fsanitize=address`, and `run_tests.sh` does not even use a sanitizer for gpu-scene)
  does not catch intra-object array overflow, and the following index may stay inside the
  struct. The final `P->groups` value then depends on the hash `at` and compiler
  evaluation order of `groupOrder[P->groups++] = at`; it can land below the number of
  successful states (causing `indices < triangles*3` and a failure) or at a value that
  still includes all successful groups (test passes). For `room == 0` there are no
  successful groups at all, so the assertions (`draws == 0`, `indices == 0`,
  `triangles == 0`, `shownVertices <= 0`) can pass even after the overflow.
- Therefore the resolution's claim that the old bug “shows under ASan” and that `test_full`
  guards it is not established; the test is at best probabilistic, and a deterministic
  bounds/length assertion (or a guard making `P->groups` saturation observable) is needed.
  Unverified without running the old code because no packs are present.

### F5 (MEDIUM/LOW, residual 3B/glow) Selection is stable only inside a flickering candidate mask; zero-radius divides by zero
- `face_lights` (`src/engine/gpu/gpu_scene.c:677-686`) first builds the candidate mask with
  `GpuLight_Reaches` using the **flickering** `l->reach`; `GpuLight_Strongest` then trims to
  `P->mostLights` using the stable power `sum(rgb) * (1 - box_distance/(1.5*radius)^2)`
  (`gpu_light.c:180-207`). Ties keep the lower light index (`power < weakest` strict), so
  for an unchanged mask the chosen 16/8 do not flicker.
- Residual: because the mask still depends on `l->reach`, membership flickers every
  picture. Concrete: 9 lights reach a face, the 8th/9th are a near tie A/B, and A's
  flickering reach (radius*1.5 ± up to 32/128) crosses the box distance on alternate
  pictures: on pictures where A is in the mask the selected 8 include A (and drop B); on
  pictures where it drops out B is chosen. That is still hue flicker of the 8th slot on
  3DS, though it is the flickering “in reach” original per 2.4; on desktop (16 lights) all
  9 are kept. Also a light admitted by its flickering reach can have `box_distance >
  (1.5*radius)^2`, giving a negative `power` in `Strongest` and making it the first one
  dropped. Whether the residual membership flicker is acceptable is unverified vs answer
  3B ("decided by 1.5 x the plain radius") — the power is, the membership is not.
- Defensive edge: `GpuLight_Strongest` has no `radius > 0` guard; with `radius == 0`,
  `reach = 0`, `box_distance / (reach*reach)` is `0/0` (NaN) or `x/0` (inf), giving NaN
  powers and arbitrary-looking (still deterministic) removal. `scene_lights_chip` requires
  `radius >= 16` (`scene.c:994-996`) so the engine path avoids it, but the public function
  and a zero-initialised `GpuLight` (as the old test had) hit it. LOW.
- Glow arithmetic itself was checked right: `GpuLight_Reaches(&light[i], origin, origin)`
  (`gpu_light.c:252-256`) uses the flickering reach and origin; `GpuLight_Add` uses plain
  `light[i].radius` and `q`; `reached` gives 50 once for any light, else 150; dimmers are
  included via `GpuLight_Corner` (`gpu_light.c:210-221,231-249`); `scene.c:3733` supplies
  `origin = a->pos` (the entity origin, `scene.c:3768`) and `q = pos + lift` (sprite
  middle). This matches d3d-mode.md 4.3 and the measured r=96/R=144 cases.

### F6 (MEDIUM, 4A/5) `--playdemo` play_frame path never restores player powers on end/error and never calls FollowRenderer; `EngineDemo_Stop` does not restore powers
- `src/engine/engine_demo.c:306-323` (`play_frame`): it calls `Engine_FollowPowers(D.dispatch.stat.flags)`
  unconditionally at :317, after `play_step` may have returned 0 and requested quit (:314-316).
  There is no `EngineDemo_Stop()` on end/error in this path and no call back to the player's
  own `EnginePlayers_Table()->p[0].powers`. Concrete: `--playdemo rec.dem --frames 1000`
  (or `--script`, or no window, where `D.watched` is false, engine_demo.c:536-539), last
  stat message has bit 2 set (remote-monitor power); on the end/error frame `play_step`
  returns 0, `Engine_RequestQuit()` is set, then line 317 runs `Engine_FollowPowers(flags)`
  -> executes `blackandwhite 1`, sets `g_powers` and `Scene_SetHeatVision(1)`. The main
  loop then stops because of `Engine_QuitRequested()`; nothing restores the player's own
  setting before shutdown (`EngineDemo_Shutdown` only closes files, engine_demo.c:634-639),
  and any embedded/test driver that ignores the quit request stays in recording power
  state forever. On `--frames` ending mid-recording (a normal way out) the same state is
  left set.
- `EngineDemo_Stop` (`engine_demo.c:486-506`) clears actors/particles/music/dispatch but
  does not call `Engine_FollowPowers` or reset `g_blackAndWhite`/`g_powers`/heat vision; the
  attract/watch path only happens to recover because `Engine_Frame`'s attract branch calls
  `Engine_FollowPowers(EngineDemo_Stat() != NULL ? flags : 0u)` on the next frame
  (`engine_frame.c:1360-1363`), and even that restores **0**, not the player's own powers.
  If the demo loop is exited by `EngineDemo_Stop` without a subsequent map load (e.g.
  `queuestop`/`EngineDemo_Stop` from a test or embedded use, or a picture following the
  demo while `L.disconnected` and menu not closed yet), the recording's grey/goggles state
  is what remains until a new map is loaded (map serial reset at engine_subsystems.c:485-497
  is what finally reapplies `p[0].powers`).
- Also, contrary to the resolution wording "the renderer ... followed there and in
  --playdemo", `play_frame` never calls `Engine_FollowRenderer` (only the attract branch at
  `engine_frame.c:1362` and `phase_vid_service` at :745 do). In the non-watched `--playdemo`
  loop, a renderer/shadow/light cvar changed by a startup `+command` or a deferred console
  command in `Engine_UpdateSubsystems` (called at engine_demo.c:314) is not followed until
  the process exits. The recording is correctly drawn by the software because
  `play_step` passes non-NULL `stats` and `scene.c:4699` only takes the chip path when
  `stats == NULL && actorCount == 0`.

### F7 (LOW/MEDIUM, Q1 silent loss / bounds) Chain reallocation failure returns silently; `rest` overflow drops faces with no log
- `src/engine/gpu/gpu_scene.c:742-748`: if `PAL_Mem_Alloc` for `P->chain` fails, `Gpu_World`
  returns without `no_room(...)`; every face in that call is silently dropped (after the
  old chain was freed). This is a full-buffer/out-of-memory early return.
- `src/engine/gpu/gpu_scene.c:853-856` and `:868-869`: `rest` is capped at
  `P->map->faceCount` with `if (rest < ...)`, and there is no `no_room`/log when the cap is
  hit; later faces are dropped silently. The loop itself cannot overrun (counts are bounded
  by map->faceCount), and with distinct BSP+brush faces the union should not exceed
  faceCount, but a duplicate/extra brush entry or a face appearing in both lists silently
  loses the tail. LOW until a duplicate source is demonstrated (unverified).

### F8 (LOW, UB before guard) `Gpu_Static` computes the face index before `face_usable`
- `src/engine/gpu/gpu_scene.c:863-866`:
  `const uint32_t number = (uint32_t)(brush[i].face - P->map->faces);` is evaluated before
  `if (!face_usable(brush[i].face)) continue;`. If `brush[i].face` is NULL (the F14-style
  invalid input this guard is meant to catch) or belongs to another array, the pointer
  subtraction is undefined behaviour even though the subsequent guard rejects it. Move the
  guard before computing `number`. Severity LOW (no array access occurs for rejected faces
  in practice; UBSan/pointer-overflow may flag it).

### F9 (LOW, Q3 rounding portability) `llrint` depends on the ambient FP rounding mode; ties-to-even; test does not pin it
- `src/engine/tex/liquid.c:334` uses `llrint` for sequence frames. `llrint` rounds according
  to the current floating-point rounding direction (default nearest, ties-to-even). On the
  desktop x86 path `Tex_LiquidChip` is called inside the render span wrapped by
  `PAL_FpuBeginRender/PAL_FpuEndRender` (`engine_frame.c:1025-1029`), and
  `src/pal/desktop/pal_video.c:489-503` sets the x87 control word to 24-bit/chop. On an
  x87/32-bit build `llrint` (x87 `fistpll`) would truncate instead of rounding; on
  x86-64 SSE2 and on the 3DS (no-op `PAL_FpuBeginRender`, pal_n3ds.c:520-521) the default
  nearest-even mode is unaffected. The original note measured that 3D mode rounds
  (d3d-mode.md:234, gpu-resolved.md:378), so this is a portability/consistency risk; mark
  target-specific behaviour unverified (no 32-bit build here).
- At exact `.5` values, ties-to-even gives 0 for 0.5 while round-half-up would give 1.
  `test_sequence` samples at 1 ms for speed 10 (`gpu_scene_selftest.c:546`) and only checks
  `first*2` within `other ± 4` (:549), so it accepts either the 50 ms or 51 ms first change
  and does not distinguish tie rules. (The software `Tex_LiquidImage` still uses
  `liquid_steps(chop24(...))`, liquid.c:304-311, so software is unchanged.)
- Negative/huge `seconds` are clamped to 0 at `liquid.c:328` (same guard as
  `Tex_LiquidImage` at :297), so no `llrint` overflow; `amplitude` is clamped to 1..16 for
  sequence entries at `liquid.c:174-177`, so count 0 is impossible and count 1 yields 0.
  The negative-`speed` issue is F1.

### F10 (LOW, Q4 menu freshness/CLI persistence) Menu values can be stale while open; `--renderer` value cannot be committed by pressing the bound arrow
- `Menu_Refresh()` (`menu.c:774`) is no longer called from `Engine_FollowRenderer`
  (removed at engine_subsystems.c:568-572); no engine call site exists. If a console command
  changes `gpu_renderer`/`gpu_shadows`/etc. while the Video Modes screen is already open,
  `v_modes` keeps the old values and the note/greyed logic uses stale `v_modes[0]` until
  the screen is re-entered. LOW.
- With `--renderer gpu` and saved `gpu_renderer 0`, the menu shows 3D CARD (from
  `g_given[0]`, engine_subsystems.c:549-556) and pressing Right on the already-hi choice
  returns without a pending command (`menu.c:936-951`), so `con_cb_renderer`
  (engine_subsystems.c:540-546) is not called and `g_given[0]` stays 1; closing the menu
  saves `gpu_renderer 0` (settings_save/Userdef_Save). The user can only persist 3D CARD by
  pressing Left (which writes 0 and clears the override) then Right (writes 1). This is
  consistent with the written docs for “changed in the menu” but is an awkward edge; test
  `settings_selftest.c:164-189` only exercises `--look/gpu_shadows`, not `gpu_renderer` or
  the missing-chip save path.

### F11 (LOW) Cached liquid size is not reset by `Tex_LiquidFlush`
- `liquid_pixels` now writes `q->width/q->height` (`liquid.c:247-248`) and `Tex_LiquidChip`
  trusts nonzero cached sizes without loading (`liquid.c:342-347`). `Tex_LiquidFlush`
  (`liquid.c:375-390`) frees textures and buffers but leaves `width/height` unchanged. After
  a flush, a warped-liquid `Tex_LiquidChip` returns success and computes `fmod` scroll with
  old dimensions even if the texture can no longer be loaded/reloaded with different dims;
  the caller falls back to the original texture, so effect is limited to stale scroll/dims
  and a false success. LOW.

---

## Answers to the numbered questions

1. **Groups.** New order in `Gpu_World` (`gpu_scene.c:767-789`) allocates corners first and
   calls `group_of` only after a successful corner allocation, and then immediately writes
   the chain/last/count. Therefore a group with `count == 0` cannot be pushed and later
   reused: every created group gets at least `(3-2)*3 = 3` indices, and `P->groups` cannot
   exceed `GROUPS`; `groupOrder[P->groups++]` is safe (when all slots are occupied,
   `group_of` returns NULL). A failed `group_of` drops the face (logged once via `no_room`
   at :778-780) and wastes the corners allocated for it; a failed corners allocation drops
   the face with `no_room("corners")` (:770-772). No duplicate draw or array overrun was
   found in the new code. The remaining silent-loss/UB items are F7 (`chain` alloc failure
   returns with no log; `rest` cap drops without log) and F8 (pointer subtraction before
   guard). `test_full` is not a reliable falsifier of the old bug (F4).
2. **Glow.** Yes for the formula: `reached` is tested with flickering `reach` from the
   actor origin (`gpu_light.c:252-253`), `GpuLight_Add` uses plain `radius` from the sprite
   middle `q` (:254), `glowing` adds 50 once if any light reached else 150 (:257-262),
   dimmers are included in `GpuLight_Corner` (:210-221), and `scene.c:3733` passes
   `origin = a->pos` (entity origin) and `q = pos + lift`. The chosen 16 or 8 are trim of
   the reaching mask by `GpuLight_Strongest` using stable power `(1.5*radius)^2`
   (`gpu_scene.c:677-686`, `gpu_light.c:180-207`); ties keep lower index. The power choice
   is frame-stable, but the reaching mask still uses the flickering reach, so membership
   (and hence the 8th chosen with >8 lights) can still change frame to frame near a box
   boundary (F5). Zero-radius input to `GpuLight_Strongest` divides by zero (F5, LOW).
3. **Frame liquids.** `Tex_LiquidChip` computes `llrint(speed*seconds) % amplitude`
   (`liquid.c:334`). Count is clamped 1..16 at load (:176), so count 1 gives 0 and count 0 is
   impossible; negative/non-finite/huge seconds (<1e6) are clamped to 0 at :328; no
   overflow for valid inputs (speed ≤32767, seconds <1e6). Rounding at .5 is ties-to-even
   under default mode and mode-sensitive if ever compiled on x87 under the render chop
   bracket (F9). **Negative speed** is a real bug: signed `%` produces a negative frame,
   which `Tex_LiquidChipImage` turns into a negative `q->tex[]` index (F1, HIGH). The
   software path `Tex_LiquidImage` still uses the old `liquid_steps(chop24(...))`
   (`liquid.c:304-311`), so software frames are unchanged (only the cached width/height
   helper changed).
4. **Menu and settings (4B, 5A).** With a missing chip, `Engine_MenuValue` now returns the
   chosen/saved `gpu_renderer` or `--renderer` override (`engine_subsystems.c:549-556`),
   `Engine_FollowRenderer` does not rewrite the cvar (`:561-583`), `Menu_ItemGreyed(0)`
   keeps the Renderer item adjustable (`menu.c:572-574`), and `con_cb_renderer` clears
   `g_noChip` and `g_given[0]` when the cvar is written (`:540-546`), so the value can be
   changed back to SOFTWARE and the next `settings_save` writes 0. Menu values are seeded
   from the host on entering the screen (`Menu_Activate`/`values_sync`, menu.c:763-785) and
   settings are saved on menu close (`CON_Update`, engine_subsystems.c:2420-2428) and at
   shutdown (`:2511-2513`); an existing stale-value edge is F10. However the missing-chip
   **note is never actually drawn** on the art-font menu (F2, MEDIUM), and the note is
   absent entirely from the fallback draw path. The `--renderer` override is shown in the
   menu rather than the saved cvar by design; committing the same displayed value has the
   stated arrow edge (F10).
5. **Demo loop / --playdemo (4A).** In the watched/attract path, `Engine_Frame` calls
   `Engine_FollowRenderer()` and `Engine_FollowPowers(demo flags or 0)` every attract frame
   (`engine_frame.c:1360-1363`); normal/error end through `Engine_FlicAttract` ->
   `behind_end` -> `EngineDemo_Stop` makes `EngineDemo_Stat()` NULL and the same branch
   passes 0, so the recording's powers are cleared next frame; a new game increments
   `g_mapSerial` and restores/reapplies the player's own powers (`engine_subsystems.c:485-497`).
   Movies return before the menu/FollowRenderer by design (menu unavailable then). But the
   non-watched `--playdemo` `play_frame` path does **not** restore the player's own powers
   on normal end, mid-recording `--frames` exit, or error: it calls `Engine_FollowPowers`
   with the recording's final flags after `play_step` returned false, never calls
   `EngineDemo_Stop`, and never calls `Engine_FollowRenderer` (F6). Also `EngineDemo_Stop`
   itself leaves the power state latched for any caller that continues rendering without a
   following attract-frame / map load (F6). So the answer is **no** for the `--playdemo`
   play_frame and direct `EngineDemo_Stop` ways out; **yes (by next frame / map reload)**
   for the watched attract loop paths.
6. **Would each new test fail if the fix were removed?**
   - `gpu_light_selftest.c:175-220` origin/reach checks: **yes** — distinct `origin` and
     `q` cases fail the old `GpuLight_Reaches(..., q, q)` implementation (e.g. line 210
     middle=2 at 200 vs origin 90/140 expects 200 but old gets 300; line 219 origin 148,
     q=48 expects 150 but old adds the light).
   - `gpu_scene_selftest.c:533-550` `test_sequence`: **yes** — old software-style chop/floor
     change at 100 ms vs new at 50 ms fails `first*2` within `other ± 4` (100→200 vs
     other 100).
   - `gpu_scene_selftest.c:735-744` mips check: **yes** if the mips fix is reversed
     (32/16-sided textures would have 1 mip in old code vs 3/2 asserted).
   - `menu_selftest.c:172-176` missing-chip checks: **yes** — old `Menu_ItemNote(0)` is
     empty and old `Menu_ItemGreyed(0)` would grey the item if only the note were added;
     line 174 fails without the menu changes.
   - `gpu_light_selftest.c:367-369` `test_strongest` flicker check: **NO** (F3) — old and
     new both return mask 3 for reach 70/130; use reach 60 to discriminate.
   - `gpu_scene_selftest.c:465-504` `test_full`: **NOT reliably** (F4) — duplicate
     entries have count 0 and are skipped; the only failure is intra-object `groups`
     corruption whose final value/hash decides whether any assertion fails, and room=0
     assertions can pass after the overflow. ASan does not detect intra-object writes and
     `run_tests.sh` runs gpu-scene without sanitizers.
   - Fixes with **no new test in this diff**: 4A (`FollowRenderer`/`FollowPowers` in the
     attract branch and `play_frame`; no test asserts these), 5A `-1/01` command parsing,
     5C map serial counting, F14 brush `face_usable`, sprite-without-memory retry, and
     `Engine_MenuValue`/settings save for `gpu_renderer` (only the menu note/adjust unit
     path is tested). Existing `settings_selftest.c:164-189` covers only `--look`
     (`gpu_shadows`), not `--renderer` or missing-chip persistence.

---

## Checked and found right
- `Gpu_World` group creation only happens on a slot that is immediately filled
  (`gpu_scene.c:767-789`), so `P->groups <= GROUPS`, `groupOrder` is not overrun, and a
  failed face is not re-pushed as a new group; `chain` accesses are within the allocated
  `(n + 256) * 3` entries (`:742-785`). `Gpu_Static` compacts `seen` in place safely
  (`kept <= i`) and bounds `rest` with a capacity check (:852-873). `P->order` is bounded
  by `BATCHES` because every `order[]` write is for a distinct batch (:823-830, :875-894).
- `Gpu_Face` and `Gpu_Static` reject invalid faces (`face_usable`, `gpu_scene.c:729-733,
  865`), and `face_lights` applies `GpuLight_Strongest` consistently across faces and
  brushes (:677-686, :777, :936).
- Glow formula and origin/middle split match d3d-mode.md 4.3 and 2.3; dimmers are added
  in `GpuLight_Corner`; `GpuLight_Add` rejects radius <=0 and uses d2 < r²; multiple lights
  contribute additively and set the 50 bonus once; no double application.
- `scene_lights_chip` (`scene.c:984-1010`) matches the collected light limits: slot order,
  flag 0x20000, radius masked `& 0xff0` and >0, level nonzero, 16 cap, LCG flicker
  `random % 64/256 - 32/128`, grid-box culling; `GpuLight_Set` normalises color 0 to white
  and computes `reach = 1.5*radius + flicker` exactly (`gpu_light.c:135-146`).
- Liquid clamping: amplitudes clamped 1..16 (`liquid.c:174-177`), invalid seconds clamped
  to 0 in both `Tex_LiquidImage` and `Tex_LiquidChip`, warp scroll path cached without
  touching software rendering; `test_sequence` correctly observes half-picture transitions
  and `Tex_LiquidImage` still uses the old software timing.
- Menu missing-chip wiring: `MenuHost.noChip` added and supplied (`menu.h:84`,
  `engine_subsystems.c:2432-2438`); `Engine_MenuValue` no longer forces 0 when `g_noChip`
  so the menu shows the chosen/saved value; index 0 is adjustable; `con_cb_renderer` clears
  `g_noChip`/`g_given[0]` when the cvar is written; `settings_save`/`Userdef_Save` persist
  archive cvars including `gpu_renderer`; `test_command_line` behavior for `--look` is
  preserved.
- `Engine_FollowPowers` (`engine_subsystems.c:485-498`): level change clears local
  `g_blackAndWhite`/`g_powers` and applies the new level's powers; `blackandwhite` parsing
  now handles sign and leading zeros (`:472-480`); `Engine_BlackAndWhite` still disables
  greying while the menu is open; `Engine_ApplyPalette` still updates GPU greenOnly/gamma
  via `Gpu_SetGreenOnly`/`Gpu_SetGamma` (:513-532).
- Demo/attract drawing: `Scene_RenderMapToIndex8Entities` stays on the software path for
  `play_step` because it passes non-NULL `stats` (`scene.c:4699`), and the attract branch
  calls `Engine_FollowRenderer`, `Engine_FollowPowers`, and `Engine_ApplyPalette` in the
  right place relative to `phase_present`; movies still return before menu/input so no
  menu exists during a FLIC.
- `settings_save` syncs `vid_screensize`/`vid_blitoverlays` before `Userdef_Save`; save on
  menu-close transition and shutdown happens before subsystem teardown (`CON_Update`
  :2420-2428, `Engine_ShutdownSubsystems`:2511-2513); `--renderer`/`--look` overrides
  (`g_given`) are cleared only when the corresponding cvar is written.

## Unverified / limits
- No `TNP.VPK`/`MAPS.VPK`/`DEMO*.DEM` in this isolated copy, so `gpu_light_selftest`,
  `gpu_scene_selftest`, `menu_selftest` with real fonts, `settings_selftest`,
  `engine_frame_selftest`, and `engine_demo_selftest` could not be run here; all
  "fails/passes" statements are from reading the assertions and arithmetic, except the
  literal `test_strongest` values and negative-speed modulo arithmetic worked above.
- The exact shipped `LIQUID.TXT` sequence speeds were not available; F1 is proven for the
  parser/hostile input (`liquid_hostile_test.c:83` uses `back%d 8 -10`), shipped presence
  unverified.
- Whether the original's `0x4860f4` uses ties-to-even vs half-up at exact .5 (F9) was not
  re-derived from the machine code; the decompiled `FUN_0043e510` (tnp_decompiled.c:52565)
  is `(longlong)ROUND(in_ST0)` under the active control word, and d3d-mode.md only says
  "round".
- No 32-bit/x87 build was available to confirm whether `llrint` is actually affected by
  `PAL_FpuBeginRender` on a target build; on x86-64 SSE2 and 3DS it is not.
- F4's old-code failure mode depends on compiler evaluation order of
  `groupOrder[P->groups++] = at` and the hash values; without the packs/old binary the
  exact assertion outcome is unverified.
- Whether the map/polyobj census can ever exceed `rest = faceCount` (F7) or contain a NULL
  brush face (F8) from `g_brush_faces` was not established; callers in `scene.c:4574-4580`
  pass collected map faces, so those are defensive findings.


## Resolution (author, after the audit)

| Finding | Result |
|---|---|
| F1 negative speed | **Fixed**, see `gpu-step-chip.md`, F1. |
| F2 the note is not drawn | **Fixed**: the note of the chosen item is drawn whether it is grey or not, and in the plain look, too, in place of the line about the keys. Tests look at the pixels: `settings_selftest` with the game's own font and no chip, `menu_selftest` for the plain look. |
| F3 `test_strongest` | **Fixed**: reach 60, as worked out here. With the choice by reach it fails. |
| F4 `test_full` | **Fixed**: the number of states is in `GpuStats`, and it has to be the number of draws, also with no room at all. With the old order it fails at every room. |
| F5 radius 0 | **Fixed**: such a light goes first. Test. |
| F5 the choice still changes with what is in reach | As in the original: which lights reach a face is decided by the flickering radius (note, 2.4). A light that comes and goes this way is near the end of its reach, where it adds next to nothing. What was visible, a strong light giving way to another, is gone. No change. |
| F6 `--playdemo` and the powers | **Fixed**: the player's own powers come back in `EngineDemo_Stop`, at the end of a recording and after an error under `--playdemo`, and when it is cut off (`EngineDemo_Shutdown`, `--frames`). The answer 4A was wrong about the renderer: there it was not followed; now it is. Tests for all of it but the error, which takes the same way as the end. In the demo loop the powers are 0 between recordings, as no player is there. |
| F7 silent loss | **Fixed**: the log says it, once a run. |
| F8 subtraction before the check | **Fixed**. A face that is NULL is tested now, but the old order passes that, too: the result was right, only the subtraction was undefined. |
| F9 rounding | **Fixed**: `nearest` in `liquid.c` does not depend on the FPU's mode, halves go to the even number as with the original's `fist`. Test with the mode set to chop. |
| F10 an open menu shows old values | **Fixed** for who draws and the shadows: a new value from the console is shown at once. Test. `gpu_light` is read when the screen is opened, like the older items. |
| F10 `--renderer` cannot be stored by an arrow that has nowhere to go | Meant that way: the command line holds for one run and is not saved until something else is chosen (docs/GPU-RENDERER.md, 3). No change. |
| F11 size over a flush | **Fixed**, see `gpu-step-chip.md`, F2. |
| Fixes without a test | Added: numbers for `blackandwhite`, a brush face that is none, a sprite that had no memory, `gpu_renderer` saved without a chip. Still none: 5C (maps are counted), 4A in the demo loop itself. |
