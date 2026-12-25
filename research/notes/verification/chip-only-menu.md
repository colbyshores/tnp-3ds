# Adversarial verification: chip-only menu / light / recordings

Model: `litellm/deepseek-v4.1-flash`

Scope: read-only review of `evidence/change.diff` and the surrounding code. No
files other than this one were created or edited. No build or test binary was
run (no game packs are present in this tree); every claim below is from reading
the source and, where named, a concrete input/interleaving a build would take.
Line numbers are from the current tree (post-diff).

## Findings

### F1 (MEDIUM) Recording -> picture overwrites the static overlay buffer while the 3DS GPU job may still read it

- Files: `src/engine/engine_flic.c:507` (`static uint8_t fb[...]`),
  `src/engine/engine_flic.c:518-520` (`PAL_Gpu_Wait()` only in the `DEMO`
  branch), `src/engine/engine_flic.c:524-527` (`picture_draw(fb)` with no
  wait), `src/engine/engine_flic.c:529-533` (menu overlay writes `fb`),
  `src/engine/engine_flic.c:537-539` (software copy),
  `src/pal/n3ds/pal_gpu_n3ds.c:748-750` (`G->picture = *p` keeps the `over`
  pointer, then `jobs_later(draw)`), `src/pal/n3ds/pal_gpu_n3ds.c:606-627`
  (`lay_over` -> `texels_renew(..., p->over, ...)` reads it in the job),
  `src/pal/n3ds/pal_n3ds.c:587-596` (`PAL_Video_GetFramebuffer` waits for
  jobs only *after* `picture_draw` has already overwritten `fb`).
- Interleaving: frame N is `DEMO` with the chip on. `Engine_FlicAttract` sets
  `g_overChip = fb`, draws the recording into it, and `Engine_Frame` calls
  `phase_present` -> `Gpu_Show(fb, ...)` -> on 3DS `PAL_Gpu_Show` schedules
  the async `draw` job whose `lay_over` will read `p->over == fb`. The
  recording ends on frame N (`EngineDemo_Draw` returns 0, `behind_end()` sets
  `Q.behind = CMD`). On frame N+1 `Engine_FlicFrame` -> `queue_run` can advance
  straight to a queued `PIC` (e.g. `loop_start`'s `title.sfd` when the loop
  wraps, or `queuepic` after `queuedemo`). `Engine_FlicAttract` now takes the
  `else` branch at line 524 and `picture_draw(fb)` does `memset(fb, 0, ...)`
  and copies the sprite while frame N's GPU job can still be reading `fb`.
  The menu overlay (529-533) and console draw (535-536) write `fb` on the
  same path. There is no `PAL_Gpu_Wait()` on this path; the one added at
  518-520 only covers a following `DEMO`.
- Severity: MEDIUM (torn/corrupt overlay texture on the 3DS, not a crash).
  A recording followed directly by another recording is safe (the DEMO branch
  waits), and `CMD`/`SOUND` alone do not write `fb`; the failing case is
  specifically DEMO -> PIC while the chip is on.
- Evidence looked at: `engine_flic.c` queue/behind/`picture_draw`/
  `Engine_FlicAttract`, `engine_frame.c:1360-1366`, desktop
  `pal_gpu.c:438-503` (synchronous, so desktop is unaffected), 3DS
  `pal_gpu_n3ds.c:606-750`, `pal_n3ds.c:752-756` (software `present` is a
  separate path).

### F2 (MEDIUM) `--playdemo`/`play_frame` forces software drawing while the chip is on

- Files: `src/engine/engine_demo.c:310-332` (`play_frame` calls
  `Engine_FollowRenderer()` then hard-codes `play_step(..., 0)`),
  `src/engine/engine_demo.c:244-245,286-287` (`chip` is what selects the
  software vs GPU scene path), `src/engine/engine_demo.c:335-338`
  (`EngineDemo_Draw` uses `Gpu_On()`), `src/engine/engine_demo.h:40-45`
  (public contract still says "draw it into a 320x200 picture"),
  `src/engine/engine_subsystems.c:568-583` (follow starts/stops the chip),
  `src/engine/engine_script.c:364-381` (shot uses `PAL_Gpu_Info` to pick
  the GPU read path), `src/pal/n3ds/pal_gpu_n3ds.c:753-775`,
  `src/pal/n3ds/pal_n3ds.c:620-628,752-756`.
- Concrete input: `tnp_engine --playdemo file.dem --frames 10` (or
  `--playdemo` with no `--window`/`--menu`, where `D.watched` is false). On a
  PC with a working GL driver the new default `gpu_renderer 1`
  (`engine_subsystems.c:540,2397`) makes `Engine_FollowRenderer` open the
  chip; on 3DS `PAL_Gpu_Only()` opens it unconditionally. Then
  `play_frame` calls `play_step(..., 0)`, so `Scene_RenderMapToIndex8Entities`
  takes the software branch (`stats != NULL`) and copies the software `fb`
  to `PAL_Video`; the recording is *not* drawn by the chip, ignores
  `gpu_light`/`gpu_shadows`/look, and on 3DS runs the software renderer that
  `PAL_Gpu_Only()` exists to avoid.
- Secondary concrete failure on 3DS: `EngineScript_Present` sees
  `PAL_Gpu_Info()` true (the chip was opened) and takes the GPU branch at
  `engine_script.c:365-378`. `PAL_Gpu_ReadPixels` (`pal_gpu_n3ds.c:757-775`)
  only waits `jobs_wait()` when `G->showing` is set (it is not, because
  `play_frame` never calls `Gpu_Show`), so it can read `top.newest` before
  the asynchronously scheduled `present` job (`pal_n3ds.c:752-755`) has put
  the software frame there. A `shot` in a `--script` run of such a recording
  can therefore be stale/missing instead of capturing the frame.
- Evidence looked at: `engine_demo.c` full playback flow, `engine_demo.h`,
  `engine_main.c:1120-1135`, `config.c:287` (`user_settings`),
  `engine_script.c:340-385`, both PAL backends' `ReadPixels`/`Update`.

### F3 (MEDIUM/LOW) `EngineDemo_Draw` public contract and direct callers break when the chip is on

- Files:   `src/engine/engine_demo.c:335-338` and `:244-245,280-290`,
  `src/engine/engine_demo.h:40-45`,
  `src/engine/tests/engine_demo_selftest.c:154-156,169-175,186-189,315`.
- Concrete input: run `engine_demo_selftest` on a desktop where GL opens
  (no `SDL_VIDEODRIVER=dummy`), or call `EngineDemo_Draw(fb, dt)` with
  `Gpu_On()` true. With the new default `gpu_renderer 1` the chip is on at
  boot. `play_step` clears `fb` and draws only the HUD (plus the menu later)
  into it; the world goes to the GPU draw list instead (`chip ? NULL : &stats`).
  The direct callers in the selftest inspect `fb`/`g_fb`, and `g_fb` is the
  PAL software framebuffer (`PAL_Video_GetFramebuffer`), which `Gpu_Show`
  does not write on 3DS. The header still promises the picture in `fb`.
- Note: if software playback is intentional for deterministic parity tools,
  the inconsistency is still that `Engine_FollowRenderer()` turns the chip on
  first, and `EngineDemo_Draw` changes its observable contract for its direct
  callers. Severity: MEDIUM for test/tool correctness on GPU-capable
  machines, LOW in normal play (only `Engine_FlicAttract` calls it and it is
  adapted). The CI
  command in `tools/run_tests.sh:84` forces `SDL_VIDEODRIVER=dummy`, where
  `PAL_Gpu_Open` fails, which is why this is not caught there.
- Evidence looked at: `EngineDemo_Draw`/`play_step`, `Engine_FlicAttract`,
  demo selftest pixel/`g_fb` usage, `Engine_Frame` `g_over` path.

### F4 (MEDIUM) Menu presents Light/Shadows as usable when the chip cannot be opened; 3DS never shows "there is none"

- Files: `src/engine/menu/menu.c:161-168` (`k_video_chip` has Light,
  Shadows, Gamma, Brightness, Contrast, Back), `:596-614` (note for `gpu_*`
  is gated by `!chip_only()` and only checks `gpu_renderer == 0`), `:583-594`
  (`Menu_ItemGreyed` is derived from the note), `:610-611` (the "There is
  none: the software draws" note exists only on `MENU_MODES`, which chip-only
  hides), `src/engine/engine_subsystems.c:565-583` (`!Gpu_On()` returns
  before `Gpu_SetLook`/`Gpu_SetBrightness`, so the light/shadow values have
  no effect when the software draws), `:573-575` (`g_noChip = 1`).
- Concrete inputs:
  - 3DS where `PAL_Gpu_Open()` fails (`Gpu_Start` returns 0): the picture
    is still produced by software (checked below), but Options > Video shows
    Light and Shadows ungreyed with an empty note, and Video Modes does not
    exist, so the user is never told the chip is missing and both choices do
    nothing.
  - PC without a chip, default `gpu_renderer 1`: the same two Video items
    are ungreyed and have no note in Video (`menu.c:612` only looks at
    `gpu_renderer`, not `host.noChip`); only the separate Video Modes screen
    mentions it.
- Severity: MEDIUM (menu makes a false implication about what is active).
- Evidence looked at: `menu.c` list/notes/greying, `engine_subsystems.c`
  `Engine_FollowRenderer`, `MNU_Init` host binding, `settings_selftest`
  `test_no_chip`.

### F5 (LOW) `Menu_OnVideoScreen()` no longer means "the Video submenu is shown"

- Files: `src/engine/menu/menu.h:167` (comment "1 while the Video submenu is
  shown"), `src/engine/menu/menu.c:673` (`return g_screen == MENU_VIDEO &&
  !chip_only();`), `src/engine/menu/tests/menu_selftest.c:221`.
- Concrete input: on 3DS, open Options > Video. The screen is MENU_VIDEO but
  `Menu_OnVideoScreen()` returns 0. Today only `engine_frame.c:621,637,641`
  use it, and that is actually what keeps the Screen Size/Blit Overlays seeding
  from writing indices 4/5 of `k_video_chip` (Brightness/Contrast). The
  function contract is now wrong for any other caller, and the safety depends
  on the two lists happening to have different meanings at those indices.
- Severity: LOW (latent/contract bug; no current misbehaviour found beyond the
  interface comment).

### F6 (LOW) On 3DS the saved/queried renderer variable disagrees with what draws; old saved light/shadow zeros override the new defaults

- Files: `src/engine/engine_subsystems.c:553-560,568`,
  `src/engine/config/userdef.c:39-57` (writes every archived cvar, not only
  non-defaults), `src/engine/gpu/gpu_scene.h:18` (new light default 1),
  `src/engine/engine_subsystems.c:540-541,2397-2401`.
- Concrete inputs:
  - Old `userdef.cfg` with `gpu_renderer 0` + `--renderer software` on 3DS:
    the chip still draws because `want` is `PAL_Gpu_Only() || ...`; meanwhile
    `Console_GetFloat("gpu_renderer")` and `Engine_MenuValue("gpu_renderer")`
    return 0 and `Userdef_Save()` keeps writing 0. Not a rendering failure,
    but console/settings state says the opposite of the active renderer (and
    there is no Renderer item on 3DS to change it).
  - An existing pre-change `userdef.cfg` contains `gpu_light 0` and
    `gpu_shadows 0` (the old defaults, written by `Userdef_Save` for every
    user). After upgrade the "light starts bright, shadows fine" defaults do
    not take effect for that user; `Engine_FollowRenderer` reads the saved
    zeros. Whether that persistence is intended is unverified; it is a
    behaviour difference for upgrading users.
- Severity: LOW.
- Evidence looked at: `userdef.c` compose/load, `Engine_FollowRenderer`,
  `Engine_MenuValue`, `settings_selftest.c:165-189,205-239`.

### F7 (LOW) Harmless duplicate seed line in `seed_values`

- File: `src/engine/menu/menu.c:294-295` (`seed_screen(k_modes, v_modes, ...)`
  is called twice; the diff added a second copy).
- Concrete effect: none (idempotent). Listed only because it is in the diff
  and may hide an intended seed that was dropped; no failing input found.
- Severity: LOW (cleanup).

## What I checked and found right

- **Item numbers, both lists.** `k_video` (`menu.c:150-160`) has indices
  0 Video Modes, 1 Gamma, 2 Brightness, 3 Contrast, 4 Screen Size, 5 Blit
  Overlays, 6 Light, 7 Shadows, 8 Back; `k_video_chip` (`:161-168`) has
  0 Light, 1 Shadows, 2 Gamma, 3 Brightness, 4 Contrast, 5 Back. `items()`,
  `screen_values()`, `v_video`, `v_video_chip` all use `NELEMS` of the same
  list (`:242-243,257-276`). Back is checked as `g_sel == n - 1` with `n`
  from `Menu_ItemCount()` in both `MENU_VIDEO` and `MENU_MODES`
  (`:898-906`); `Menu_Back` returns Video -> Options sel 2 and Modes ->
  Video sel 0 (`:1031-1032`). The only hard-coded Video indices in
  `engine_frame.c:637-650` are 4/5, guarded by `Menu_OnVideoScreen()` which
  is false for chip-only, so they never hit Brightness/Contrast; on the PC
  list those indices are indeed Screen Size and Blit Overlays.
- **List length while open.** `chip_only()` calls the host pointer, which
  `MNU_Init` binds to constant `PAL_Gpu_Only()` (desktop 0, n3ds 1), so the
  list cannot change length while a screen is open on either target. The
  selection is reset to 0 whenever Video is entered from Options or Modes.
- **Enter flips a two-choice item.** `activate_value_item` (`menu.c:774-782`)
  only toggles type 4 with a non-empty cmd and `hi == 1.0f`, which is
  Renderer, Light and Shadows; it calls `Menu_Adjust`, which clamps and
  records the `gpu_*` command. Screen Size/Blit Overlays (empty cmd) and
  sliders are unchanged; greyed items are blocked in `activate()`/`Menu_Adjust`.
- **3DS chip cannot be opened, picture.** `PAL_Gpu_Open` failure cleans up
  and `n3ds_top_refresh` restores the software VBlank callback
  (`pal_gpu_n3ds.c:222-289`); `Engine_FollowRenderer` sets `g_noChip = 1`
  (`engine_subsystems.c:573-575`), leaves `Gpu_On()` false, and
  `phase_render` uses the software path; `PAL_Video_Update` still presents
  `vid.fb`. The menu truthfulness issue is F4. Also, on 3DS the failure is
  not retried because the Renderer item is hidden and `g_noChip` is only
  cleared by writing `gpu_renderer` (`:543-550`).
- **Settings defaults and command line.** `gpu_renderer` default is 1,
  `gpu_light` and `gpu_shadows` default 1, `GPU_LIGHT_START` is 1. An old
  `userdef.cfg` `gpu_renderer 0` gives software on a PC and is ignored for
  renderer choice on 3DS (`PAL_Gpu_Only`); `--renderer software` on 3DS is
  likewise ignored while the chip will open, which matches the owner's
  3DS-only-chip rule. Saved values equal to the new defaults load and save
  without error (`settings_selftest.c:165-189`); the command-line override
  still wins for the run until the variable is written, and a command-line
  value is not persisted. `con_cb_renderer` clears the command-line override and
  `g_noChip` on a renderer write and refreshes an open menu. The updated
  `settings_selftest` expectations and `menu_selftest` indices match the new
  lists.
- **Recordings by the chip, other cases.** DEMO->DEMO waits via
  `PAL_Gpu_Wait` before writing `fb`; `Engine_FlicOver` is reset on every
  `Engine_FlicAttract` call (`engine_flic.c:513`) and only set when
  `Q.behind == DEMO && Gpu_On()`; `Engine_Frame` reads it only immediately
  after a successful `Engine_FlicAttract` and calls `Gpu_Show` in
  `phase_present` the same frame. A menu opened/closed over a recording is
  redrawn into `fb` each DEMO frame after the wait. Starting a game from the
  menu sets `REQ_MAP`, and `phase_server_update` -> `EngineLevel_Frame` ->
  `do_map` -> `swap_map` -> `Engine_FlicLeaveLoop`/`queue_clear` runs before
  `Engine_FlicAttract` in the same frame, so no stale chip overlay is shown.
  No camera slot: `play_step` skips the scene render, zeros `fb`, draws the
  HUD, and `Gpu_Show` uses `P->draws` already cleared to 0 by the previous
  `Gpu_Show`, giving a black background plus HUD like software. Movie frames
  write `PAL_Video`'s framebuffer (`GetFramebuffer` -> `jobs_wait` on 3DS),
  not the static `fb`; a sound writes nothing. No `Gpu_Stop`/`Gpu_Forget`
  path was found between `FlicAttract` drawing and `phase_present`: menu
  renderer changes are followed at `engine_flic.c:516` before drawing;
  `Engine_UpdateSubsystems` runs only audio/CON update (deferred commands
  only request map/CON changes, processed later); `Engine_FollowPowers` and
  `Engine_ApplyPalette` do not stop/forget the chip. `Gpu_Begin`'s map-build
  `Gpu_Forget` (`gpu_scene.c:694`) happens before the current frame's GPU
  draw, not between draw and show.
- **PC without a chip/display; dump-frame.** `--dump-frame` calls
  `Scene_RenderMapToIndex8Entities(..., &estats)` with a non-NULL stats
  pointer, so the chip branch (`scene.c:4826`) is not taken and the dump is
  software regardless of the new default renderer. Headless desktop
  `PAL_Gpu_Open` returns 0 when no window/GL exists, setting `g_noChip` and
  leaving software drawing; if video init itself failed `g_video_up = 0`
  makes `Engine_FollowRenderer` return early. Tests run by
  `tools/run_tests.sh` force `SDL_VIDEODRIVER=dummy`, so they also stay on
  the software path. The environment-dependent test fallout when GL *is*
  available is F3.
- **PAL API / host struct.** `PAL_Gpu_Only` is declared in `pal.h:1076`,
  implemented outside the `#ifdef` in desktop `pal_gpu.c:548` and in
  `pal_gpu_n3ds.c:777`; both positional `MenuHost` initializers include the
  new last member. No compile-time mismatch found by inspection.

## Resolution (after the review)

| | |
|---|---|
| F1 | Fixed: the game waits for the chip before it writes the picture that lies over the world |
| F2, F3 | Fixed: `playdemo` is drawn by the chip, too, and the text in the header says so |
| F4 | Fixed: the menu's note says when there is no chip |
| F5, F7 | Fixed: comment; the doubled seed line is gone |
| F6 | Accepted: an old `userdef.cfg` keeps the values it holds (`docs/GPU-RENDERER.md`) |
