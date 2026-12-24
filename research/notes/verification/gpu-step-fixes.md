# Verification of GPU step fixes (gpu-step-chip / gpu-step-scene)

Model: `litellm/deepseek-v4.1-flash` (deepseek-v4.1-flash), adversarial verifier.

Scope: verify `evidence/fixes.diff` against the findings in `evidence/gpu-step-chip.md`
and `evidence/gpu-step-scene.md`, using the author's answers in
`evidence/step_chip_res.md` and `evidence/step_scene_res.md`, against the new code
in `src/`. Read-only on the tree; the only file written is this one.

Evidence actually looked at:
- `evidence/fixes.diff`, both audits, both resolution tables, the new `src/` files
  (`gpu_scene.c`, `gpu_light.c`, `gpu_atlas.c`, `liquid.c`, `pal_gpu_n3ds.c`,
  `pal/desktop/pal_gpu.c`, `pal/desktop/pal_video.c`, `menu.c`,
  `engine_subsystems.c`, `engine_demo.c`, `engine_flic.c`, `engine_frame.c`,
  `engine_level.c`, `engine_players.c`, `scene.c`, `world_players.c`,
  the four touched tests and `tools/run_tests.sh`).
- Disassembled the installed devkitPro libraries with
  `/opt/devkitpro/devkitARM/bin/arm-none-eabi-objdump -dr`:
  `libcitro3d.a` (`renderqueue.o`, `base.o`) and `libctru.a`
  (`gxqueue.o`, `gxspgpu.o`, `gx.o`): `C3D_SyncTextureCopy`, `C3D_SyncDisplayTransfer`,
  `C3D_FrameBegin`, `C3D_FrameEnd`, `C3D_Init`, `GX_TextureCopy`, `gxCmdQueueWait`,
  `gxCmdQueueRun`, `gxCmdQueueAdd`, `gxCmdQueueInterrupt`, `gxCmdQueueClear`,
  `gspEventThreadMain`, `gspWaitForAnyEvent`.
- Compiled and ran `src/engine/tex/tests/liquid_hostile_test.c` in `/tmp/kilo`
  with `-fsanitize=address,undefined`: `22 checks, 0 failures`.
- Checked old vs new `Tex_LiquidWarpTexel` arithmetic by script over amplitudes
  `±1..±32767`, all 128 sine entries, widths up to 1024.
- Could not run tests needing VPKs/recordings (not present) or a 3DS/Azahar.
  Anything hardware-dependent below is marked **unverified**.

Severity summary: no HIGH or MEDIUM defect was found in the fixes themselves; the
residual issues are LOW (OOM/attract-transition/perf/portability) plus the
already-acknowledged hardware timing residual.

## Findings

### V1 (LOW) `EngineDemo_Stop`'s own-powers restore is immediately undone in the watched/attract path
- Where: `src/engine/engine_demo.c:306-307,493-511` (own_powers in Stop),
  `src/engine/engine_frame.c:1360-1363` (attract branch calls
  `Engine_FollowPowers(EngineDemo_Stat() != NULL ? ... : 0u)`).
- Concrete failing interleaving: player has powers bit 1 (IR goggles) or bit 2
  (remote monitor/monochrome). A watched recording reaches its end inside
  `Engine_FlicAttract`: `EngineDemo_Draw` returns 0 -> `behind_end()` ->
  `EngineDemo_Stop()` -> `own_powers()` calls `Engine_FollowPowers(p[0].powers)`,
  turning heat vision / monochrome back on. `Engine_FlicAttract` was entered with
  `Q.behind == DEMO`, so it still returns 1 after `behind_end()`; `Engine_Frame`
  then executes line 1363 with `EngineDemo_Stat() == NULL` (mode is now NONE) and
  calls `Engine_FollowPowers(0u)`: `g_powers` becomes 0, `Scene_SetHeatVision(0)`,
  and `blackandwhite 0`. `Engine_ApplyPalette(0)` presents that frame with the
  player's powers off. While the loop stays in attract items (title/picture/menu
  over it), line 1363 repeats 0 every frame; the state only comes back on a later
  normal frame at `engine_frame.c:1392`.
- This contradicts the unqualified claim "the player's own powers come back in
  `EngineDemo_Stop`" for the watched loop; the author separately says powers are
  0 between recordings, which matches the observed result but not the claim that
  Stop restores them. `test_powers` only drives `EngineDemo_Stop`, `play_frame`
  and `EngineDemo_Shutdown`, never the watched `Engine_Frame` branch, and only
  uses `powers = 2` (it does not test bit 1, the goggles).
- Evidence: read `engine_demo.c`, `engine_flic.c` `behind_end`/`Engine_FlicAttract`,
  `engine_frame.c:1355-1370,1392`, `engine_demo_selftest.c:292-345`.
- Fix status: play_frame end/error/--frames (`EngineDemo_Shutdown`) and direct
  `EngineDemo_Stop` paths do restore bit 0/1 correctly (`Engine_FollowPowers` is
  called with `p[0].powers`, which always calls `Scene_SetHeatVision`). Only the
  watched attract branch has the same-frame clobber. Not a crash/corruption.

### V2 (LOW) Liquid OOM retry is not strictly once per picture; extra attempts in two cases
- Where: `src/engine/gpu/gpu_scene.c:264,267-282` (`face_texture` guard is inside
  `Tex_LiquidChip(...)` success), `src/engine/tex/liquid.c:242-257,355`,
  `src/engine/gpu/gpu_scene.c:414,632` and `:1185` (build before `picturesMade++`),
  `:777-788` (Gpu_World second call).
- Concrete inputs:
  1. A non-sequence (warped) liquid such as `mud 4 15 0 0 0` whose `Tex_Load`
     fails with `TEX_ERR_MEMORY`: every face wearing it calls `face_texture` ->
     `Tex_LiquidChip` -> `liquid.c:355 liquid_pixels` -> `Tex_Load` (because
     `tried[n]` is reset at `liquid.c:249-250` on memory error). `Tex_LiquidChip`
     returns 0, so `gpu_scene.c:267`'s `when != picturesMade` guard is never
     reached. Cost is O(faces of that texture) failed loads per picture, not one
     per picture. The test only counts `PAL_Gpu_Texture` (`g_asked`), so it does
     not see this.
  2. On the picture that builds the map: `build()` calls `build_corners()` ->
     `face_texture` at old `picturesMade` (setting `t->when = N`); `Gpu_Begin`
     then increments `picturesMade` to N+1 (`gpu_scene.c:1185`) and `Gpu_World`
     calls `face_texture` again, so a refused chip is asked twice in that one
     picture. `test_liquid` runs its refusal loop after the map is already built,
     so it never covers this.
- No leak found: `px` is freed on every branch (`gpu_scene.c:280`); TEX data is
  retained until `Tex_LiquidFlush`; retries reuse `q->tex[]` once loaded.
- Severity: LOW (cost under sustained memory shortage; no wrong pixels/crash).
- Evidence: code read; `liquid_hostile_test` passes; `gpu_scene_selftest.c:670-705`
  only counts `PAL_Gpu_Texture` calls on an already-built map.

### V3 (LOW) F10's open-menu freshness fix leaves the third VIDEO MODES item (`gpu_light`) stale
- Where: `src/engine/engine_subsystems.c:2390-2394` (`gpu_renderer` and
  `gpu_shadows` use `con_cb_renderer`; `gpu_light` has `NULL` callback and no
  `Menu_Refresh`), `src/engine/menu/menu.c:144-148` (`k_modes` includes Light),
  `:763-774`.
- Concrete input: open the menu to VIDEO MODES, then run
  `Console_StuffCmd("gpu_light 1", 0)` (or `Console_SetFloat`). `v_modes[2]`
  remains the old value and the Light row draws the old label until the screen is
  left and re-entered; `gpu_renderer`/`gpu_shadows` update immediately.
- Author's note says this is intentional ("gpu_light is read when the screen is
  opened, like the older items"), so this is a partial fix rather than a
  contradiction; `test_no_chip` only exercises `gpu_renderer`. Severity LOW.
- Evidence: code and callback registration read; test read.

### V4 (LOW, UNVERIFIED on hardware) Residual event-identity race and timeout free path remain
- Where: `src/pal/n3ds/pal_gpu_n3ds.c:81-104` (`on_copied` uses global `G->buffer`
  for every PPF, `n3ds_gpu_idle` gives up after 1 s and calls `on_copied(NULL)`),
  `:251-276` (`PAL_Gpu_Close` deletes textures after `n3ds_gpu_idle`),
  `to_vram` comment `:116-127`, draw sets `G->buffer` at `:693` before
  `C3D_SyncDisplayTransfer`/`C3D_FrameEnd` (`:635-700`).
- Timing: a texture-copy PPF can arrive with `G->buffer >= 0` only if the picture
  transfer was already submitted; `C3D_SyncTextureCopy`/`C3D_FrameBegin` wait on
  the queue, and `gspEventThreadMain` calls `gxCmdQueueInterrupt` before
  `on_copied`, so normally the picture's own PPF clears `G->buffer` first.
  However `gxCmdQueueWait` can observe `isRunning == 0` right after
  `gxCmdQueueInterrupt` clears it and before the event thread calls `on_copied`
  (the `gspLastEvent` wake happens only after callbacks, but the poll check is
  before sleeping). If the event thread is then preempted for the duration of the
  next picture's `draw` (which sets `G->buffer`), `on_copied` for the old copy can
  mark the new picture ready early. Author acknowledges this as not excluded and
  not seen; disassembly is consistent with that assessment (not proven, no
  hardware).
- Timeout: after 1 s `n3ds_gpu_idle` calls `on_copied(NULL)` (marks top ready) and
  `PAL_Gpu_Close`/`linear()` free textures while the DMA could still be reading;
  author leaves it as risk acceptance ("chip has not answered for a second").
  Severity LOW/MEDIUM, unverified on console.

### V5 (LOW) "Nothing gives room back later but sprites" is imprecise; permanent-failure patterns remain
- Where: `src/engine/gpu/gpu_scene.c:235-250` (`load_textures`: `t->id = 0` and
  `continue` on `Tex_Load`/`Tex_GetMips`/`PAL_Gpu_Texture` failure; never retried
  while the map stays), `src/engine/tex/liquid.c:249-254` (successful load then
  `Tex_GetMips` failure frees `q->tex[n]` but leaves `tried[n] == 1`, so never
  loaded again), `:242-257`.
- The author's scope statement correctly notes map textures are not retried, but
  "nothing gives room back later but sprites" is not strictly true: sprite
  eviction frees texture slots/VRAM (`PAL_Gpu_TextureFree`/`old_out`) and can free
  heap later, yet failed map textures are not re-asked. Also `liquid_pixels`
  leaves `tried=1` after a post-load `Tex_GetMips` failure. These are pre-existing
  and OOM/purge-only (author calls the `liquid_read`/`tried` ones older than this
  step); severity LOW. `load_textures` failure also means a face falls back to
  untextured permanently for the map.
- Evidence: code read; `liquid_hostile_test` covers starved load retries (passes)
  but not post-load mip purge.

### V6 (LOW, residual by design) "A light that comes and goes ... adds next to nothing" is overstated on the chip
- Where: `src/engine/gpu/gpu_scene.c:688-697` (membership still
  `GpuLight_Reaches` on flickering `l->reach` before `GpuLight_Strongest`),
  `src/engine/gpu/gpu_light.c:135-142,175-178` (`reach = radius * 1.5` + flicker
  in `GpuLight_Set`), `src/pal/n3ds/pal_gpu_n3ds.c:534` `lamps` sets
  `distAttnScale = 1/l->reach`.
- Concrete example: radius 96 gives base reach 144, flicker -32..+31 => reach
  112..175. A face box nearest distance 150: membership changes as reach crosses
  150; when reach = 175 the chip's distance attenuation is
  `1 - (150/175)^2 * (256/255)^2 ≈ 0.23`, not "next to nothing" (software
  `GpuLight_Add` uses the plain radius 96 and contributes zero at 150). So the
  flicker can still add/remove up to ~23% of that light in the chip's own
  falloff. Membership flicker is original behavior per the cited note 2.4, so the
  no-change reason is directionally right, but the "next to nothing" justification
  is not exact. Severity LOW; visible impact per shipped level unverified.
- Evidence: code read, arithmetic.

### V7 (LOW, UNVERIFIED portability) `nearest` is exact on SSE2/ARM but not proven on 32-bit x87 with the render FP control word
- Where: `src/engine/tex/liquid.c:84-93`, callers `:345,351`;
  `src/pal/desktop/pal_video.c:489-503` sets x87 PC=24-bit, RC=chop for the
  render bracket.
- On x86-64 SSE2 and 3DS ARM the test with `fesetround(FE_TOWARDZERO)` passes and
  the cast/multiply are exact for the clamped range (`seconds < 1e6`,
  `speed <= 32767`, product exact in double, `rest` in (-1,1) exact). On an i386
  x87 build the x87 control word's 24-bit precision applies to the `double`
  product/subtraction (`x - (double)n`) and can round a value within ~2^-25 of a
  half-integer across the decision; the test only changes rounding mode, not
  precision. No 32-bit build available; marked unverified. Severity LOW.
- The `nearest` logic itself (ties-to-even, negative ties, magnitude) matches
  `llrint`/`fist` for all in-range inputs checked.

### V8 (LOW, informational, outside fixes.diff) citro3d queue holds 32 entries between `C3D_FrameBegin` clears
- Where: `libcitro3d.a` `C3D_Init` sets context capacity 32 and allocates 1024 B
  (32 × 32 B), `C3D_FrameBegin` calls `gxCmdQueueStop`/`gxCmdQueueClear` after
  `gxCmdQueueWait` succeeds, `gxCmdQueueAdd` has `svcBreak` on full (`beq dc`);
  successful `C3D_SyncTextureCopy` never clears the queue; `onQueueFinish`
  (`inSafeTransfer` path) only clears when `inFrame != 0`, which is false on the
  main thread after `C3D_FrameEnd` cleared `inFrame`.
- Implication: more than 32 queued texture-copy/other entries between frame
  begins would break; e.g. a 1024x1024 RGBA texture is 64 bands of 16 rows in
  `to_vram` (512x512 is 16 bands). Not observed/proven on shipped textures (no
  packs here) and not introduced by `fixes.diff`; noted because it is a limit on
  the staging/queue story in Q3. Severity LOW/unverified.

## Answers to the four questions

### 1. Each finding answered "fixed": really fixed, every path, new fault?

Chip step (`evidence/step_chip_res.md`):
- **F1 negative speed — fixed, all paths.** `Tex_LiquidChip` uses
  `liquid_steps(nearest(...), amplitude)` for sequences and
  `(nearest(...) & 127) >> 4` for warped pictures (`liquid.c:343-351`);
  `Tex_LiquidChipImage` rejects `frame < 0 || frame >= (sequence ? amplitude :
  LIQUID_GPU_FRAMES)` (`:371`); `liquid_steps` wraps negatives (`:79-81`).
  Software path `liquid_warp` already wrapped. `liquid_hostile_test` passes
  (22/0, ASan/UBSan), including the negative-speed and refusal checks. No new
  fault; ties-to-even matches `fist`; see V7 for the x87-precision caveat.
- **F2 size kept over a flush — fixed.** `Tex_LiquidFlush` clears
  `width = height = 0` (`liquid.c:403`); test's `g_starved` after flush exercises
  it and passes. No new fault.
- **F3 liquid without room stays without — fixed with V2 caveat.** Retry is
  `t->when != P->picturesMade` with `t->when` updated before the attempt
  (`gpu_scene.c:267-282`); `px` freed on every branch; `t->id` left `-1` on
  allocation/TEXTURE failure (retried), set `0` only for non-power-of-two.
  Corners: `P->made[i] = NOT_MADE` for a liquid face whose chip is absent or is
  the fallback map texture (`:416-418`); `Gpu_World` then forces `lasting = 0`
  and re-runs `face_corners` with the current texture size (`:778-788`), and
  `Gpu_Static` routes the face to `rest` because `textureId != made[number]`
  (`:867,885`). Thus a chip that arrives late gets correctly sized corners;
  `P->made` staying `NOT_MADE` means those faces rebuild corners every picture
  (correct, small cost). No leak. Caveats V2 (per-face retry for warped TEX
  load failure; double attempt on the build frame). Map's own textures remain
  non-retried (V5, acknowledged).
- **F4 no memory for a page — fixed.** `build_light` demotes every face whose
  page index is valid but `P->page[page] == 0` to `GPU_NOPAGE` (`gpu_scene.c:397-399`),
  covering `page == NULL`, `samples == NULL`, `GpuAtlas_Pack` early failure
  (place pre-set NOPAGE at `:621`), and `PAL_Gpu_LightTexture` returning 0.
  `test_no_page` is a real falsifier (1 MB matches the single page allocation
  at `:363`). No new fault.
- **F5 last picture shown again — fixed in every path, with a black-frame caveat.**
  `Gpu_Forget` zeroes `P->draws` before its `P->map == NULL` early return
  (`:431-435`), and `Gpu_Show` zeroes `P->draws` after copying the list into
  `p->draws` and calling `PAL_Gpu_Show` (`:1222-1230`). Paths checked:
  - ordinary play: each frame `phase_render` -> `scene_render_chip` -> `Gpu_Begin`
    clears and rebuilds; no double show exists (only call site
    `engine_frame.c:1198`; `g_over` cleared at `engine_frame.c:1199`; attract
    branch calls `phase_present` with `g_over == NULL`).
  - menu over game: `still` freezes time but still calls
    `Scene_RenderMapToIndex8Entities` with `stats == NULL`, so the chip branch
    runs `Gpu_Begin` every frame; world is redrawn behind the menu.
  - save/load: `EngineLevel_Frame` (before `phase_render`) performs the map swap
    -> `Scene_FlushMungeCache`/`Gpu_Forget` clears draws and frees textures;
    the new map builds in the same frame's phase_render. If `scene_face_list`
    or `scene_tex_cache_ensure` fails (`scene.c:4560-4564`) `Gpu_Begin` is
    skipped and `Gpu_Show` draws 0 draws + overlay on black — intended per
    author, not stale; it is one frame on transient OOM, permanent only if
    allocation keeps failing or `map->textureCount == 0` (pre-existing early
    return). Author notes this early return is not tested.
  - helper core still drawing (3DS): `PAL_Gpu_Show` copies `*p` (including
    `draws` by value) to `G->picture` and schedules `draw`; clearing `P->draws`
    afterward does not affect the copy or the `P->draw` array. The array is only
    overwritten in the next `Gpu_World`/`Gpu_Static` after `Gpu_Begin`'s
    `PAL_Gpu_Wait`; `Gpu_Forget` calls `PAL_Gpu_TextureFree`, whose every call
    does `PAL_Gpu_Wait`; `PAL_Gpu_Close` waits before freeing. No lost picture.
  No new fault found. Residual: V4 timing race/timeout unrelated to this fix.
- **F6 `PAL_Gpu_LightTexture` pointer before check — fixed.** `texture_new`
  result tested at `pal_gpu_n3ds.c:404-414` before `&G->texture[t].tex`; no other
  unchecked access introduced. No new fault.
- **Q2 three uploads in a row — no change, reason right** (see Q3 below).
- **Q5 event untagged — no change, reason mostly right, residual V4** (see Q2).
- **Timeout frees while chip may read — no change, residual V4.**
- **`liquid_read` without memory / `tried` after purge — no change; older and
  shared with software, confirmed untouched by `fixes.diff`; `tried` after
  post-load `Tex_GetMips` failure still permanently blocks that frame (V5).**

Scene step (`evidence/step_scene_res.md`):
- **F1 negative speed — fixed** (same code as chip F1; see above).
- **F2 note not drawn — fixed in both looks.** `draw_art` now draws
  `Menu_ItemNote(g_sel)` unconditionally at `menu.c:1116` (empty string is safe:
  `Text_Measure`/`Text_Draw` return 0 on empty); plain fallback draws the note if
  non-empty, otherwise the key hint (`:1156-1157`). `Menu_ItemGreyed(0)` still
  returns 0 for the no-chip mode item while `Menu_ItemNote` explains it; other
  notes still imply greyed. `test_menu` plain-look `note_is_drawn` uses glyphs
  `h/i/j/k` that occur in the note but not in `"Up/Down  Enter  Esc"`, so it is a
  genuine falsifier; `settings_selftest` `note_pixels` checks rows 188..199 with
  the game font. No new fault.
- **F3 `test_strongest` — fixed.** `l[1].reach = 60`, `l[2].reach = 130`
  discriminate the stable-radius choice (`l1` 88.89 vs `l2` 90.53 => old keeps
  mask 5); with the fix mask is 3 (`gpu_light_selftest.c:367-369`). Arithmetic
  verified.
- **F4 `test_full` — fixed.** `Gpu_World` now calls `group_of` only after corners
  are successfully obtained (`gpu_scene.c:781-800`), so no empty group enters
  `groupOrder`; `P->stats.groups = P->groups` at `:804`; `Gpu_Begin` resets it
  `:1186`. `test_full` asserts `groups == draws` at both room 0 and 400
  (`gpu_scene_selftest.c:501`); old order gave one zero-count group per failed
  face (and could overflow `groupOrder`), so it fails at every room. No new fault
  in production (stats field only; `Gpu_Stats` consumers are tests/scene faces).
- **F5 radius 0 — fixed; residual flicker membership unchanged (no change).**
  `GpuLight_Strongest` treats `!(reach > 0.0f)` as `-1e30f` (`gpu_light.c:195-198`),
  so a radius-0 light (whose flickered `l->reach` can still be positive and pass
  `GpuLight_Reaches`) is dropped first instead of producing 0/0 NaN; test at
  `gpu_light_selftest.c:372-374` expects mask 13 (drop bit 1) and is a real
  falsifier. Negative radius also handled. Tiny positive radius with
  `reach*reach` underflow still divides 0; not an ordinary input (LOW note).
  Residual membership flicker: see V6; matches original 2.4 by author's note,
  reason directionally right, "adds next to nothing" overstated on the chip.
- **F6 `--playdemo` and powers — fixed on play_frame/Stop/Shutdown, watched-loop
  transition has V1.** `play_frame` now calls `Engine_FollowRenderer()`
  (`engine_demo.c:318`) and `own_powers()` on end (`:322`);
  `EngineDemo_Stop` (`:511`) and `EngineDemo_Shutdown` (`:645`) call it. Direct
  demo end, error under `--playdemo` (play_step returns 0), and `--frames`
  cutoff all restore `p[0].powers` (bit 1 heat vision and bit 2 monochrome) via
  `Engine_FollowPowers`; `own_powers` reads a static table, safe with no player
  (powers 0). No player-table null path exists (`EnginePlayers_Table()` returns
  `&g_players`). Gaps: V1 watched attract end-frame override; test_powers does
  not test bit 1 (goggles) nor the watched `Engine_Frame` path; author admits
  error path untested but it shares play_step's `!D.ended` branch. The statement
  "In the demo loop the powers are 0 between recordings, as no player is there"
  is what happens, but because of line 1363, not because of Stop.
- **F7 silent loss — fixed.** `no_room()` applied to chain allocation failure and
  both `rest` overflow sites (`gpu_scene.c:759,872,889`), logs once per GPU
  lifetime (`told` at `:145-147`, never reset) matching "once a run"; the
  brush-rest / kept overflow paths still skip `into_batch` for `kept` full (not
  a loss of a face; face already batched? `kept` full only when rest+kept >
  faceCount, covered by rest logging). No new fault.
- **F8 subtraction before check — fixed.** `face_usable(brush[i].face)` before
  `brush[i].face - P->map->faces` (`gpu_scene.c:882-884`); same result for valid
  faces, no UB for NULL. Test adds a NULL brush face (`gpu_scene_selftest.c:528`)
  which would only trip UBSan on the old order, as author says. No new fault.
- **F9 rounding — fixed for the tested modes; V7 x87 caveat.** `nearest`
  (`liquid.c:84-93`) truncates toward zero by cast, compares exact `rest`, ties
  to even via `n & 1` (works for negative n on two's complement);
  `liquid_hostile_test` now includes `<fenv.h>` and `fesetround(FE_TOWARDZERO)`;
  it passed under ASan/UBSan. Matches `llrint` for all in-range ordinary inputs
  (product exact in double before rounding mode matters). See V7.
- **F10 open menu shows old values — fixed for renderer/shadows; gpu_light
  stale (V3).** `con_cb_renderer` clears `g_given`/`g_noChip` and calls
  `Menu_Refresh()` (`engine_subsystems.c:540-547`); callback attached to
  `gpu_renderer` and `gpu_shadows` (`:2390-2393`). `Console_SetFloat` writes the
  value before calling the callback (`console.c:288-290`), so the refresh reads
  the new value. `test_no_chip` does `Console_StuffCmd("gpu_renderer 0",0)` then
  checks value and note pixels; it is a real falsifier. `gpu_light` has no
  callback (V3).
- **F10 `--renderer` arrow cannot commit — no change, reason plausible; doc claim
  unverified.** Code matches the stated intent: `Menu_Adjust` returns without a
  pending command when the choice is already at the matching end (and the
  override is not cleared), and closing the menu saves the current cvar; the
  referenced `docs/GPU-RENDERER.md` is not present in this isolated copy, so the
  "docs, 3 says meant that way" part cannot be verified. No new fault.
- **F11 size over flush — fixed** (same as chip F2; `liquid.c:403`).

### 2. Findings answered "no change": are the reasons right?

- **Chip Q2, three uploads in a row / staging halves — reason right.** I
  disassembled the linked libraries: `C3D_SyncTextureCopy` non-frame branch calls
  `gxCmdQueueWait` before `GX_TextureCopy`; `GX_TextureCopy` uses bound queue
  (`GX_BindQueue(&__C3D_Context)` in `C3Di_RenderQueueInit`); `gxCmdQueueWait`
  returns only when `isRunning == 0`; `gxCmdQueueInterrupt` counts one entry per
  completion event and clears `isRunning` only after all `numEntries` are counted.
  Therefore each new copy starts only after all prior queued entries (copies and
  draw/display transfers) completed. Note the disassembly detail the author did
  not mention: event ids 0 (PSC0) and 6 (DMA) are also counted, and 5 (P3D) must
  be for command lists; ignored ids are 1..3 only. Also `gxCmdQueueAdd` itself
  sets `isRunning` (at 0xc4) and submits via `DoCommands` when the queue is idle,
  so the later `gxCmdQueueRun` returns early; this does not change the ordering
  conclusion. Caveats: guarantee is only for non-frame calls (current callers
  satisfy it: `PAL_Gpu_TextureLoad`/`PAL_Gpu_Texture`/`PAL_Gpu_Lasting` all
  `PAL_Gpu_Wait`; helper only draws), and see V8 queue-capacity note.
- **Chip Q5, event does not say whose it is — reason mostly right; residual V4.**
  Disassembly confirms the picture's transfer/copy completion events are
  processed in order: `gspEventThreadMain` calls `gxCmdQueueInterrupt` before the
  registered callback (`on_copied`) and before signalling; `C3D_FrameBegin` calls
  `gxCmdQueueWait` the same way; `G->buffer` is set in `draw()` near the end,
  before the display-transfer command is queued and `C3D_FrameEnd`/`gxCmdQueueRun`.
  The author's stated residual is real: `gxCmdQueueWait` can poll `isRunning`
  as cleared between `gxCmdQueueInterrupt` and `on_copied` (the wake from
  `gspWaitForAnyEvent` happens after callbacks via `gspLastEvent`, but the
  initial/looping load of `isRunning` can observe it sooner), so if the event
  thread is preempted for a full `draw`, an old copy's `on_copied` can clear
  `G->buffer` for a just-started picture. Not excluded by construction, not
  observed; author is honest about it. "G->buffer is set only when the whole
  picture has been written into the command list" is slightly imprecise (it is
  set after all draw calls into the in-frame command buffer, just before
  `C3D_SyncDisplayTransfer`/`C3D_FrameEnd` submits them), but the ordering of
  events still makes the reverse confusion (copy PPF while a submitted picture
  is pending) impossible as long as the queue wait precedes the copy.
- **Chip timeout: memory freed while chip may read — reason is risk acceptance,
  not a fix.** The path still exists (V4); "a chip that has not answered for a
  second" describes rarity, not safety; "not checked on a console" matches.
  Severity LOW/MEDIUM, unverified.
- **Chip `liquid_read` OOM / `tried` after purge — reason right that it is
  pre-existing and shared with software.** `fixes.diff` does not touch
  `liquid_read`/`liquid_more` or `liquid_pixels`'s post-load `Tex_GetMips`
  failure (`liquid.c:237-254`); both remain (V5). "Older than this step" could
  not be independently checked against the baseline diff in this copy but is
  consistent with the touched hunks.
- **Scene F5 residual (choice changes with reach) — reason matches the original,
  quantitative phrase not exact (V6).** `GpuLight_Reaches` still uses flickered
  `l->reach` (`gpu_light.c:175-178`, `gpu_scene.c:695`), as the audit itself
  attributed to original note 2.4; the strong-light replacement flicker is gone
  because `GpuLight_Strongest` uses stable `radius*1.5`. "Where it adds next to
  nothing" is only true near the chip's actual reach on the low end; at the high
  end of the ±32 flicker the attenuation can still be ~0.2–0.25 (example in
  V6), and software `GpuLight_Add` uses plain radius so it adds 0 there.
  Directionally right; LOW.
- **Scene F10 `--renderer` arrow — intent consistent with code; docs reference
  unverified** (file absent in this copy). Behavior is indeed that the CLI
  override holds until a menu/cvar choice writes the cvar; pressing the arrow
  that would keep the displayed value emits no pending command, so closing the
  menu saves the old cvar. That matches the explanation; it remains awkward UX
  but not a correctness regression.

### 3. `gxCmdQueueWait` in `C3D_SyncTextureCopy`: quoted disassembly vs conclusion

Quotes match the installed `libcitro3d.a` / `libctru.a` (offsets in each
function, `arm-none-eabi-objdump -dr`):
- `C3D_SyncTextureCopy`: `0x0c/0x14` loads `inFrame` and tests it; `0x2c beq 68`
  is the non-frame path (so the in-frame path at `0x30-0x64` does `C3Di_SplitFrame`
  + `GX_ProcessCommandList` + tail `GX_TextureCopy`, with no wait). In the
  non-frame path: `0x68/0x6c` `mvn r2,#0; mvn r3,#0`, `0x70` loads
  `__C3D_Context`, `0x74 bl gxCmdQueueWait`, `0x78/0x7c` failure -> `0xc4` ->
  `0xc8 gxCmdQueueStop`, `0xd0 gxCmdQueueClear`, `0x80`; `0x84/0x88` set
  `inSafeTransfer = 1`; `0xa4 bl GX_TextureCopy`; `0xac bl gxCmdQueueRun`;
  `0xb0/0xb4` `r1=0,r0=4`; `0xc0 b gspWaitForEvent` (PPF). All as quoted.
- `GX_TextureCopy`: `0x24` loads `boundQueue`; `0x50 bl gxCmdQueueAdd` when
  non-null; `C3Di_RenderQueueInit` calls `GX_BindQueue(&__C3D_Context)` (and
  `C3D_Init` calls `C3Di_RenderQueueInit`), confirming the bound queue.
- `gxCmdQueueWait`: `0x34 ldrb r2,[isRunning]`; for `r3 < 0` (timeout -1 from
  `C3D_SyncTextureCopy`) it loops `0x88`/`0x78` `gspWaitForAnyEvent` and reloads
  `isRunning` until zero, then `0x6c mov r0,#1`. It checks only `isRunning`, not
  the entry kind.
- `isRunning`: `gxCmdQueueRun` stores 1 at `0x30`/`0x44`; `gxCmdQueueAdd` also
  sets it at `0xc4` when starting an idle active queue (small omission in the
  author's note, harmless). While entries remain, `gxCmdQueueInterrupt` does
  `ldrh [queue+10]` at `0x38`, adds one (`0x40`), stores at `0x50`; compares with
  `numEntries` `[queue+6]` at `0x58-0x60`; if more, calls
  `gxCmdQueueDoCommands.part.0` at `0xc4`; else clears `isRunning` at `0x6c`.
  `gspEventThreadMain` calls it at `0xd4` before callbacks (`0xfc`) and
  signalling (`0x108`). The event filter at `0x10-0x18` drops events 1..3
  (PSC1/VBlank); events 0 (PSC0), 4 (PPF), 5 (P3D) and 6 (DMA) all count — this
  is what makes command lists (P3D) and copies/transfers (PPF) share the queue
  correctly.
- Conclusion: yes, the quoted lines are consistent with the claim that for
  C0, C1, C2, C1's call waits for C0's completion count before queueing C1, and
  C2's write of the half C0 read happens after C0 is over; C2's copy in turn
  waits for C1 before reading. No copy can still be reading a half when that
  half is next written, **provided** (a) all uploads take the non-frame branch
  (holds today: every texture create/load runs after `PAL_Gpu_Wait` on the main
  thread, never inside `C3D_FrameBegin/End`; `draw()` only binds/draws), (b) GSP
  delivers one completion event per queue entry in submission order (implicit in
  libctru/citro3d's queue design; not separately proven from disassembly alone),
  and (c) no other library submits GSP commands producing PSC0/P3D/PPF/DMA
  events while the citro3d queue is running (none found in `src/pal/n3ds`;
  `gspPresentBuffer` is not a GX queue event). See V8 for the 32-entry capacity
  and V4 for the callback-order race.

### 4. `Tex_LiquidWarpTexel`: same results for ordinary inputs?

Yes. Old:
`(((amplitude * sine[(phase + y) & 127] + x * 65536) >> 16) + uScroll) & (width - 1)`.
New (`liquid.c:268-269`):
`((((amplitude * sine[(phase + y) & 127]) >> 16) + x + uScroll) & (width - 1))`.
For a two's-complement arithmetic right shift (GCC/Clang on x86/x86-64/ARM),
`(A >> 16)` is `floor(A / 65536)`, and
`floor((A + x*65536)/65536) == floor(A/65536) + x`; adding `uScroll` and masking
by `width - 1` (power-of-two widths; the function assumes this both before and
after) gives identical `*srcX`/`*srcY` for every `amplitude`, `phase`, `x`, `y`,
`uScroll`, `vScroll` in the ordinary range. Checked by script across all 128
sine entries, amplitudes `1,2,4,8,16,64,255,1000,32767,-32767`, widths up to
1024: zero differences where the old expression did not overflow, and the new
form matches `liquid_warp`'s own formula (`:294,297`). The old expression had
signed 32-bit overflow UB (`A + x*65536` > INT_MAX) for amplitude 32767 and
large x (e.g. x=1023, sine≈65536); the new form removes it (max intermediate
~33790). For non-power-of-two width both old and new are wrong in the same way;
for an exotic implementation-defined logical shift the low bits after masking
are still the same, because the mask uses only bits 16..25 of the sum. Only the
i386-x87 precision caveat (V7) could alter inputs at a 0.5 boundary; it is not
specific to this change (the x87 product/subtraction already affects both).

## Checked and found right

- `Gpu_Show`/`Gpu_Forget` draw-list reset: no legitimate double-show call site;
  `P->draw` data not touched while the 3DS helper reads the copy in `G->picture`;
  next writer waits via `PAL_Gpu_Wait`; `G->buffer`/top-ready ordering for
  picture-vs-copy follows the queue order in the disassembly.
- `face_texture` retry: no leak; `px` freed; `t->id` only `0` for non-power-of-two,
  `-1` retried; `PAL_Gpu_Texture` result checked `>0`.
- `build_corners`/`Gpu_World`/`Gpu_Static` late-liquid corners: `NOT_MADE`
  forces fresh corners and excludes lasting; verified both brush and non-brush
  paths; `Gpu_Face`/transparent path already recomputes.
- `build_light` demotion: covers page buffer OOM, samples OOM, pack failure, and
  chip texture creation failure; `P->place[i].page` initialized to `GPU_NOPAGE`
  at `gpu_scene.c:621` before `build_light` and `build_corners` runs after
  `build_light` so demoted faces get corner lighting in lasting vertices.
- `PAL_Gpu_LightTexture`: `t == 0` checked before `&G->texture[t].tex`.
- `no_room`: called for chain failure and both rest-overflow loops; `told` makes
  it once per `P` lifetime.
- `Gpu_Static` brush loop: `face_usable(brush[i].face)` before subtracting
  `P->map->faces`.
- `GpuLight_Strongest`: stable `radius*1.5` power; `reach > 0` guard for zero and
  negative radius; tie-breaking deterministic; tested arithmetic matches the new
  assertions (and old reach-based choice would fail them).
- `test_full`: new `stats.groups` is reset in `Gpu_Begin` and set after the face
  loop; `groups == draws` at room 0/400 is a valid falsifier of the old
  `group_of`-before-corners order.
- `nearest`: ties-to-even for positive/negative halves (`-3.5 -> -4`, `-2.5 -> -2`,
  `0.5 -> 0`, `2.5 -> 2`), independent of `fesetround` on SSE2; no `llrint` use
  remains in the chip path.
- `Tex_LiquidChipImage` frame bounds; `Tex_LiquidFlush` clears size; software
  path `liquid_steps` wrap handles negative speed already.
- Menu note: art and plain paths now draw the note for non-greyed items; empty
  note is safe and falls back to key hint; note test glyphs discriminate old vs
  new; `Menu_Refresh` runs after `Console_SetFloat` stored the value; `gpu_light`
  is the only VIDEO MODES item without the callback (V3).
- `play_frame`: `Engine_FollowRenderer()` added before `play_step`; `own_powers`
  called on both end and error (`!D.ended`), and `EngineDemo_Shutdown` catches
  `--frames`/quit; `p[0]` access is static-table safe with no player; direct
  `EngineDemo_Stop` restores both bits. Watched attract path caveat V1.
- `liquid_hostile_test` compiled with `-Wall -Wextra -fsanitize=address,undefined`
  and ran: 22 checks, 0 failures (covers negative speed, frame bounds, flush
  size, starved retry, missing texture once, pack mount retry).

## Unverified / limits

- No VPKs, recordings, or 3DS/Azahar run in this copy, so the pack-dependent
  selftests (`gpu_scene_selftest`, `gpu_light_selftest` map parts,
  `engine_demo_selftest`, `settings_selftest`) were read/reasoned about, not
  executed; `test_no_page` page count and `test_liquid` SEWER entry assumptions
  depend on the packs.
- Hardware timing residuals V4 and 32-entry queue limit V8 are not reproduced.
- `docs/GPU-RENDERER.md` referenced in the no-change reason is absent here.
- Historical "older than this step" for `liquid_read`/`tried` could not be checked
  against `step.diff` (not in this copy), only against `fixes.diff`.

## Resolution (after the audit)

| Finding | Result |
|---|---|
| V1 powers 0 for the frame after a watched recording | No change: the menu loop has no player; in a game the next normal frame brings them back. |
| V2 a warped liquid without memory asks once per face; twice in the picture that builds the map | No change: costs time only while memory is short, nothing wrong is shown. |
| V3 `gpu_light` in an open menu | No change: read when the screen is opened, as told. |
| V4 the event does not say whose it is; memory freed after a second without an answer | Open until a console has been tried. The log says "no answer for a second" if it happens. |
| V5, V6, V7 | No change: wording; the original's own flicker; no 32-bit build exists. |
| V8 the queue holds 32 entries and is never cleared by uploads | **Not so.** `gxCmdQueueWait` returns 1 when the queue is done (0x6c), and `C3D_SyncTextureCopy` goes to 0xc4 when that is NOT 0 (0x78 `cmp r0, #0`, 0x7c `bne c4`): 0xc8 `gxCmdQueueStop`, 0xd0 `gxCmdQueueClear`. So the queue is emptied before every copy. This audit and `gpu-step-chip.md`'s table take that branch for the failure. The emulator runs the same library code and loads whole maps without the break. |
