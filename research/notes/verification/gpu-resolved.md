# GPU resolved — adversarial verification

Model: deepseek-v4.1-flash (litellm/deepseek-v4.1-flash)
Status: IN PROGRESS (file created early; findings appended below as verified)

Scope: evidence/change.diff against src/, the Resolution tables in
`audit_gpu-scene/research/notes/verification/gpu-scene.md` and
`audit_gpu-chip/research/notes/verification/gpu-chip.md` (both are outside this
workspace, in sibling audit dirs), plus q2-q5.


Sources examined: `evidence/change.diff` (all 2253 lines), `src/engine/gpu/gpu_scene.c`,
`gpu_light.c`, `gpu_atlas.c`, `gpu_scene.h`, `gpu_light.h`, both GPU selftests,
`src/engine/scene/scene.c` (lights, heat vision, render, chip render), `engine_subsystems.c`
(powers, renderer follow, console vars), `engine_frame.c` (phase order, powers, render, flic),
`engine_flic.c`, `engine_demo.c`, `engine_level.c`, `engine_players.c`, `world_players.c`,
`save/save.c`, `menu/menu.c`, `config/config.c`, `config/userdef.c`, `engine_main.c`,
`src/pal/pal.h`, `common/gpu.h`, `common/jobs.c`, `desktop/pal_gpu.c`, `desktop/pal_video.c`,
`n3ds/pal_gpu_n3ds.c`, `n3ds/pal_n3ds.c`, `n3ds/pal_n3ds_gpu.h`, `n3ds/Makefile`.
Resolution tables read from sibling audit trees:
`../audit_gpu-chip/research/notes/verification/gpu-chip.md` and
`../audit_gpu-scene/research/notes/verification/gpu-scene.md` (they are not present in this
isolated copy); the author's tables were found at
`/tmp/claude-1000/s/571971743973/scratchpad/tree_perf/notes/{chip_res,scene_res}.md`.
Decompiled reference used in `evidence/tnp_decompiled.c` at 0x486ac0 (116454), 0x482550
(113683), 0x41b220 (24334), 0x41cd00 (25359), 0x486b90 (116504), 0x441220 (55062), level
teardown 0x416fa0 etc. (20982, 21144, 23117, 23233, 23293). No tests were run
(no TNP.VPK/MAPS.VPK packs in this copy); test-failure claims are from reading the assertions.

---

## 1. Resolution rows marked "Fixed"

### 1a. gpu-chip table

| Row | Verdict in `src/` | Test fails without fix? |
|---|---|---|
| H1 shader | **Void / resolved**: `src/pal/n3ds/gpu.v.pica` exists now and `n3ds/Makefile:56` finds it. | n/a |
| H2 PPF race | **NOT completely fixed** — timeout/late-PPF hole, see 2A below. Normal path ordering is right (`to_vram` idles picture, then `on_copied` sees copy); no test exists. | No test (no n3ds pal_gpu test; `tests/texels_selftest` only). |
| M1 staging | **Fixed for allocation**: 64 KB staging allocated at open (`pal_gpu_n3ds.c:219,220`), used in bands (`:383-389, 422-427`); linear failure cannot drop a mip. Subject to 2A timeout corruption. | No test. |
| M2 >8 lights | **Fixed engine side**: `GpuLight_Strongest` (`gpu_light.c:180-205`), `face_lights` trims (`gpu_scene.c:677-686`), `Gpu_Start` reads `pal_gpu_info.lights` (`gpu_scene.c:131`), N3DS `lamps` obeys mask ≤8 (`pal_gpu_n3ds.c:527-550`). | Yes: `gpu_light_selftest.c:317-331` (`test_strongest`) and `gpu_scene_selftest.c:809-823` `g_lightsMost=1` (without trimming masks are 3 / k==0). Note compile fails without the new symbol. |
| M3 log free linear | No code claim of Fixed; `count_memory` at `pal_gpu_n3ds.c:132,318,713`, least logged `:267`. Free memory after `PAL_Gpu_Lasting` is counted at next Show, not immediately; worst is only sampled at those points. No test. | n/a |
| M4 mixed VRAM/linear | Open, unchanged. No test. | n/a |
| M5 EXT names | **Fixed in code**: `pal_gpu.c:167-170` tries `gl<name>EXT` when core is missing (FBO/blit EXT entry points exist on GL2.1 EXT drivers). Not exercised; no test. | No test. |
| M6 movie screenshot | **Fixed in code**: `n3ds_top_newest` updated by software `present` (`pal_n3ds.c:662`) and GPU `n3ds_top_ready` (`:718-724`), used by `PAL_Gpu_ReadPixels` (`pal_gpu_n3ds.c:728`). No test. | No test. |
| M7/M8 sizes & mips | **Fixed in code**: `gpu_size_ok` (`common/gpu.h:18-21`) gates `texture_new` (`pal_gpu_n3ds.c:315`), desktop `PAL_Gpu_Texture` (`pal_gpu.c:260`), mip load rejects `<8` (`:277-278`, n3ds `:370-374`), desktop overlay guard (`:369`). | No test. |
| L1 overlay | **Fixed as stated** (`pal_gpu_n3ds.c:684` requires both axes `%8==0`; desktop guard `w,h<=1024` `pal_gpu.c:369`). | No test. |
| L2(a) light table | **Fixed**: `falloff` normalises `d *= 256/255`, returns 0 at/after table end (`pal_gpu_n3ds.c:154-160`). (b)-(d) unverified on hardware. | No test. |
| L3 fatal/shutdown | **Fixed for PAL_Shutdown path**: `pal_n3ds.c:446` calls `PAL_Gpu_Close` before helper stop/gfxExit. `PAL_FatalError` reaches it (`:495`). | No test. |
| L4 second without answer | Deliberate no change (`n3ds_gpu_idle` `:103-107`, `to_vram` `:125-129`). This is the source of 2A. | n/a |
| L5 desktop | **Partly**: last-picture size in `PAL_Gpu_Info` (`pal_gpu.c:249-250`), calloc-failure window restore (`:214-217`), link log (`:181-183`). Residual: `Gpu_FitView` calls `PAL_Gpu_Info` *before* the next `PAL_Gpu_Show`, so first frame (G->w/h 0) skips widening and a window resize uses the old size for one frame (`gpu_scene.c:1119-1140`, `scene.c:4701`). Context loss / FBO-fail unchanged as stated. | No test. |
| Makefile | **Fixed**: `HEADERS := $(wildcard common/*.h desktop/*.h)` (`src/pal/Makefile:67`) and both `common/%.o` and `desktop/%.o` depend on `$(HEADERS)` (`:69-73`). | n/a |

### 1b. gpu-scene table

| Row | Verdict in `src/` | Test fails without fix? |
|---|---|---|
| F1 mips | **Fixed as stated**: `mips_of` (`gpu_scene.c:210-217`), used at `:243-244`; 32×32→3, 64×64→4, 8×8→1. Four-mip blended look remains a stated port decision. | **No.** `gpu_scene_selftest.c:664-666` only checks `loaded == (1<<mips)-1`, which old code (mips=1 for <64) also satisfies. No test asserts 32×32 gets 3 mips. |
| F2 limits | **Mostly fixed**: DRAWS 3072, GROUPS 1024, BATCHES 2048 (`gpu_scene.c:21-26`), 3DS 16384 verts / 3×28672 indices (`n3ds/Makefile:38`), `no_room` log (`gpu_scene.c:140-149`), rest/seen caps (`:852-869`). **Still a groupOrder bug on corner exhaustion, see 3B.** | **Census does not fail without fix**: measured worst 580 draws < old 1024 and 12396 corners < desktop 32768; `test_room` (`:802`) passes with old DRAWS/GROUPS. The changed sprite-count assertion `draws > 1800` (`:715`) **does** fail with old DRAWS 1024. GROUPS/3DS limits and groupOrder bug have no test. |
| F3 sprite edge | **Fixed**: replicates last column/row to POT edge (`gpu_scene.c:991-998`). | **Yes**: `gpu_scene_selftest.c:583-585` hashes 64×64 all 7; old zero padding fails. |
| F4 line near clip | **Fixed**: clips at `REN_NEAR_W`=20, drops both-behind (`gpu_scene.c:1094-1105`), matches SW (`scene.c:3972-3976`). | **Yes**: added checks `:766-771` expect x=120 and 4 vertices; old code fails. |
| F5/F12 >61 corners, texSys NULL | **Fixed** in packing/faces: `FITS` adds `texSys != NULL && vertexCount 3..WORLD_MAX_FACE_VERTICES` (`gpu_atlas.c:24-26`); `face_usable` (`gpu_scene.c:729-733`); `build_batches` (`:491-492`). `build()` `:611-616` still creates indices for 62..255 faces but they are unreachable, and `build_light` still tests >255 (`:382`) though such faces are NOPAGE. | **No test** for >61 or `texSys == NULL`. |
| F6 Gpu_Stop on failed open | **Fixed**: `Gpu_Stop` frees `P` even when `P->on==0` (`gpu_scene.c:1207-1218`); `Gpu_Start` logs failure. | **No**: selftest end `:804-806` stops after a successful open; no failed-open test. |
| F7 green picture | **Fixed for 3D look** via `blackandwhite`: `Gpu_SetGreenOnly` (`gpu_scene.c:99`), called from `Engine_ApplyPalette` (`engine_subsystems.c:503-521`), picture `greenOnly` (`gpu_scene.c:1199`). See 5 for command/level/death gaps. | **Only SW palette is tested** (`engine_frame_selftest.c:208-273`); no test calls `Gpu_SetGreenOnly` or checks `picture.greenOnly` (`gpu_scene_selftest` has no greenOnly assertion). |
| F8 colour clear | Stated port decision, unchanged. | n/a |
| F9 glow 50/150 | **Fixed in code**: `reached` from `GpuLight_Reaches` (`gpu_light.c:248-254`). | **No — existing test does not fail without fix**: at `gpu_light_selftest.c:155,181-185`, `l.reach=99` while `l.radius=100` and `q` is 50 from the light, so old `moving>0` and new `reached` both give 50. A discriminating case is distance 120 (reach 150, radius 100): old gives 150, new 50. |
| F10 light off-map | **Fixed**: `scene_lights_chip` requires `reach>0` and box overlap with map grid (`scene.c:1004-1008`), matching 0x486b90 grid-cell test (`tnp_decompiled.c:116553-116585`). | No test. |
| F11 view left set | **Fixed**: cache ensured before `Gpu_Begin` (`scene.c:4560-4563`). | No test. |
| F12 light page no room | **Fixed**: failed light texture demotes its faces to `GPU_NOPAGE` (`gpu_scene.c:390-392`); `face_corners` then uses corners (`:323-336`). | **No test** (stated). |
| F13 def_sprite | Deliberate no change. | n/a |
| F14 bad texture numbers / counts | **Partly fixed**: `textureId >= P->textures` rejected in `face_usable` (`:732`), `build_batches` (`:492`), texture id 0 handled (`:487`); but Gpu_Static brush loop still computes `brush[i].face - P->map->faces` and indexes `P->batch[number]` with no range check (`:862-864`), and stats still count non-emitted faces (acknowledged). | **No test** for invalid textureId (existing maps validate). |
| Sprite without texture | **Partly fixed**: `s->key = SPRITE_NONE` when `id` fails (`gpu_scene.c:1005-1006`). Allocation failure path `:989-990` returns NULL with `key` left set and `id=0`, so that sheet is never retried. | No test for texture/id failure. |
| Fake chip array in test | **Fixed**: bounds check `gpu_scene_selftest.c:56-57`. | Only fails if 4096 textures are reached; current tests stay far below, so not exercised. |
| Collinear 3 corners | No change, reason given. | n/a |
| Level change/save/purge/actor light tests | Still untested as stated; see 4/5 for issues found by reading. | n/a |

---

## 2. N3DS `to_vram` / `on_copied` — remaining mixing paths

### 2A. Late PPF after a 1 s give-up corrupts the wrong transfer (HIGH)
- `src/pal/n3ds/pal_gpu_n3ds.c:80-97` (`on_copied`), `:99-108` (`n3ds_gpu_idle`),
  `:119-130` (`to_vram`).
- `n3ds_gpu_idle` on timeout calls `on_copied(NULL)` itself (`:106`), which clears `G->buffer`,
  marks the buffer ready and signals `done`, while the display transfer may still be in flight
  (the exact "picture given up after a second" case).
- `to_vram` then does `n3ds_gpu_idle(); GSPGPU_FlushDataCache; G->copying=1;
  C3D_SyncTextureCopy(...)` (`:121-124`). The still-pending picture's PPF arrives; `on_copied`
  tests `G->copying` **first** (`:87`), so it clears `copying` and signals `done` before the
  texture copy has completed. `to_vram` returns early; the next band overwrites `G->staging`
  (`:385-388`/`:423-426`) while DMA may still read it, or the caller draws a texture whose copy
  never completed. Symmetric: a texture-copy timeout inside `to_vram` (`:126-129`) clears
  `copying`, the next band sets `copying=1`, and the late PPF for the timed-out band completes
  the next band's wait. Concrete: HOME/suspend or a chip stall >1 s during a level change while
  VBM textures are being staged (2A only needs one timeout; no hardware hang of the new copy).
- Even without a timeout, the invariant in the comment `:77-79` ("Never both under way") is only
  enforced by `n3ds_gpu_idle`; the give-up path breaks it. Severity HIGH for texture corruption
  (not proven on hardware; the timeout is reachable by design).

### 2B. "Copy while helper is about to start a picture" / exit / suspend
- Normal lifecycle is ordered: `PAL_Gpu_Wait` joins the helper row (`pal_gpu_n3ds.c:696-704`,
  `jobs.c:242-253`), `PAL_Gpu_Show` does `PAL_Gpu_Wait` + `n3ds_top_turn` (which calls
  `n3ds_gpu_idle`, `pal_n3ds.c:691-700`) before `jobs_later(draw)`. All texture entry points
  call `PAL_Gpu_Wait`, and VRAM loads call `n3ds_gpu_idle` again in `to_vram`, so a normal copy
  does not race an unsubmitted draw. I found no path where both `G->buffer >= 0` and
  `G->copying == 1` without the 2A timeout.
- Suspend (`on_apt` `pal_n3ds.c:793-800`) only calls `padkeys_suspend` / `top_back`; it does not
  quiesce the GPU. If suspend lands during `to_vram`'s wait, PPF may not arrive until after
  1 s → timeout → 2A. If suspend/restore happens while a picture PPF is pending, no new code
  handles it beyond `n3ds_gpu_idle` in `system_turn`.
- Exit: `PAL_Shutdown` calls `PAL_Gpu_Close` first (`pal_n3ds.c:446`), which does
  `PAL_Gpu_Wait` + `n3ds_gpu_idle` (`pal_gpu_n3ds.c:261-262`) then clears the PPF callback and
  frees `G`. Good for normal shutdown. If the idle wait times out, it proceeds to free staging
  and call `C3D_Fini`/`C3D_TexDelete` while DMA may still be reading (`:270-288`) — same
  give-up tradeoff. `PAL_FatalError` only calls `jobs_wait` then `PAL_Shutdown`, so it relies on
  the same path.
- `to_vram` uses `GSPGPU_FlushDataCache(G->staging, size)` for `size = w*rows*2` while staging is
  64 KB; fine. `rows = (STAGING / (w*2)) & ~7` can be 0 only if `w*2 > STAGING` (w > 32768);
  w≤1024, fine. Row/band pointer arithmetic was checked and matches "last rows first".
- Note: `PAL_Gpu_TextureLoad`'s non-VRAM branch `:378-382` does not idle the picture, but it
  only writes newly allocated/never-used texture storage, so I found no overlap with the
  previous picture.

---

## 3. Strongest lights

### 3A. Selection rule and per-batch consistency — mostly right
- `face_lights` builds the reach mask then trims with `GpuLight_Strongest(..., P->mostLights)`
  (`gpu_scene.c:677-686`); `Gpu_World` groups by `(texture, light, lasting, lights mask, shift)`
  (`:766, 702-727`), so every face in a batch has the same selected set. `Gpu_Face` passes the
  same mask (`:933`), brushes get mask 0 (`:766, 933`).
- Desktop `set_lights` (`pal_gpu.c:344-360`) and N3DS `lamps` (`pal_gpu_n3ds.c:527-550`) both
  apply the mask, so the per-draw subset is honoured identically up to `info.lights`
  (16 desktop, 8 N3DS).
- `GpuLight_Strongest` itself (`gpu_light.c:180-205`) removes the weakest by
  `sum(rgb) * (1 - d2/reach^2)` at the nearest point of the box, deterministically; ties keep the
  lower index (`power < weakest` strict). For identical inputs it does not flicker.
- **Residual: `most` is per face, not per batch**: since the mask is part of the group key,
  faces with different masks split into different batches; this is consistent, just not fewer
  draws.

### 3B. Flicker with >8 nearly equal lights on N3DS; desktop differs (MEDIUM)
- `scene_lights_chip` regenerates `reach` from a per-picture LCG on **every** frame
  (`scene.c:1000-1003`, `gpu_light.c:141-142`; decompiled 0x486b90 does the same random
  flicker per picture). `GpuLight_Strongest` uses that flickering `reach` in `power`
  (`gpu_light.c:194-195`).
- Concrete: 9 active light entities; on one face 7 are clearly brighter and lights A and B are
  nearly equal in `sum(rgb)*(1-d2/reach^2)` but have different hue (e.g. red vs blue). On N3DS
  (`mostLights=8`) the 8th slot alternates between A and B as their ±32 `reach` flicker swaps
  their order → the face's tint flips every picture, while desktop (`lights=16`) keeps both and
  shows no flip. So there is flicker between pictures when two are nearly equal, and the two
  machines do not show the same set once >8 lights reach a face (the latter is the known
  hardware limit, but choosing by the flickering reach turns it into hue flicker rather than a
  stable choice). Severity MEDIUM (visible on N3DS with 9+ lights; no test covers >2 lights
  with a near tie or multiple pictures).

### 3C. `P->groupOrder` duplicates/overflow when a corner allocation fails (HIGH, memory corruption)
- `group_of` pushes `P->groupOrder[P->groups++]` every time it finds a slot with `count == 0`
  (`gpu_scene.c:711-720`), before the caller can fail `PAL_Gpu_Vertices` (`:773-777`). On
  failure the slot stays `count == 0`; the next face with the same state re-pushes the same
  entry. More generally, each failed non-lasting face pushes one entry while `P->groups` is
  never reduced.
- Concrete: a map with >65536 total corners disables lasting (`build_corners` `:412-413`), or a
  picture whose own non-lasting faces plus sprites exceed `PAL_GPU_VERTICES` (16384 on the 3DS,
  32768 desktop). Once `PAL_Gpu_Vertices` returns NULL, each subsequent failed face with a
  zero-count state re-enters the same slot; after 1024 such faces `groupOrder[1024]` writes past
  the array into `chain`/`chainCap` (`gpu_scene.c:86-88`). With fewer failures, duplicate
  `groupOrder` entries emit the same group twice (`:791-817`), duplicating geometry and draws.
  `no_room("corners")` logs once but does not prevent the overwrite. Severity HIGH for a
  hostile/over-budget map; no shipped map reaches it (census 12396 corners < 16384).

---

## 4. Menu and settings (renderer switching, saves, starts, old cfg)

### 4A. Renderer does not switch during movies or the attract/demo loop (MEDIUM)
- `Engine_FollowRenderer` is called only from `phase_vid_service` (`engine_frame.c:745,1401`),
  which is **after** the early returns for `EngineDemo_Frame` (`:1338-1341`),
  `Engine_FlicFrame` movies (`:1356-1359`), `Engine_FlicBusy` (`:1397-1400`) and
  `Engine_FlicAttract` (`:1360-1368`). The attract branch does run `Engine_UpdateSubsystems()`
  (so the console command from the menu changes the cvars) and `phase_present`, but never
  `Engine_FollowRenderer`.
- Concrete: open the menu over the demo loop (`startmenu`/`demos`; menu is drawn in
  `Engine_FlicAttract`, `engine_flic.c:519-525`), Video → Video Modes → Renderer → `3D CARD`.
  The cvar becomes 1 (and is saved), but `Gpu_Start` is never called and software keeps drawing
  for the whole attract loop; `SOFTWARE` while GPU is on likewise leaves the chip open. During
  a movie `Engine_FlicFrame` returns before `phase_input`, so the menu cannot change it at all.
  When the attract loop ends, the change finally applies on the next normal frame.
- `Engine_FollowPowers` is also after these early returns (`engine_frame.c:1390`), so
  power/goggles changes during attract/movie are not followed either.

### 4B. Missing chip: menu shows SOFTWARE but cannot write SOFTWARE; setting stays 1 and is saved (MEDIUM)
- On `Gpu_Start` failure `Engine_FollowRenderer` sets `g_noChip=1` and refreshes the menu
  (`engine_subsystems.c:558-563`); `Engine_MenuValue` then returns 0 for `gpu_renderer`
  (`:539-540`). The underlying cvar remains 1 (e.g. from `--renderer gpu` in `g_given[0]`, or
  from an old/userdef.cfg `gpu_renderer 1`).
- `Menu_Adjust` type 4 uses the displayed `v_modes[0]` (0 after refresh) as `idx`
  (`menu.c:924-946`): left is rejected (`idx <= lo`), right writes `gpu_renderer 1` again and
  retries `Gpu_Start` (`con_cb_renderer` clears `g_noChip` and `g_given`). There is no sequence
  in the menu that produces `gpu_renderer 0` while the chip is missing, yet
  `Menu_ItemValueText` shows "SOFTWARE"; `settings_save`/`Userdef_Save` writes
  `gpu_renderer 1` (`userdef.c:45-61`; `engine_subsystems.c:2408-2420`). Next run retries again.
  With `--renderer gpu` alone the variable is still 0, so the saved file writes 0 but the UI
  still shows SOFTWARE; either way the displayed value and saved value disagree.
- `menu_selftest.c:170-175` only simulates the no-chip refresh; it does not try to adjust back
  to SOFTWARE.

### 4C. Switching GPU→software while the menu is open leaves stale software framebuffer
- While the menu is open and GPU is on, `phase_render` draws the world via GPU and the menu
  into the GPU overlay (`engine_frame.c:889,990,1084-1198`); the software `live_fb` is not the
  current world. `Engine_FollowRenderer` runs before `phase_render`: setting Renderer to
  SOFTWARE stops the GPU at `:565-568`; `phase_render` then takes the software-menu early
  branch (`:889-896`), drawing `Menu_Draw` over the old/stale `live_fb` and blitting it. The
  frozen world behind the menu is wrong until the menu is closed (then SW renders). LOW/MEDIUM
  visual glitch.

### 4D. What is saved / two starts / old `userdef.cfg`
- `g_given[0/1]` take `Config_Get()->gpu/look` after `Userdef_Load` (`engine_subsystems.c:2487-2493`),
  so CLI choices win for the run but are not persisted; menu/console writes hit the cvars via
  `con_cb_renderer` and clear the override (`:528-535`). `settings_selftest.c:164-195` exercises
  this and would fail without `g_given/Engine_MenuValue` (behaviour assertions; with old code
  no `Engine_MenuValue` symbol → link failure). Good.
- Saves occur on menu-close transition (`CON_Update` `:2416-2418`) and at shutdown
  (`Engine_ShutdownSubsystems` `:2501-2503`), before subsystem teardown. `settings_save` syncs
  video globals then calls `Userdef_Save` (`:2150-2163`).
- Two starts in a row: `Engine_InitSubsystems` calls `Engine_FollowRenderer` once (`:2493`) and
  the first `phase_vid_service` calls it again; when the chip opens, `Gpu_On()` makes the
  second call idempotent (`gpu_scene.c:126-127`). When it fails, `g_noChip=1` makes the next
  call's `want` false, so it does not retry every frame; `P` (allocated, `on=0`) is freed only
  at `R_Shutdown`→`Gpu_Stop` (`engine_subsystems.c:596`, `gpu_scene.c:1207-1218`). No leak
  across shutdown. (But see 4B for the retry/UI issue.)
- Old `userdef.cfg`: `Userdef_Load` executes the file through `Console_RunScript`
  (`userdef.c:64-87`); missing new cvars keep registration defaults (`gpu_renderer=0`,
  `gpu_shadows=0`, `gpu_light=0`) from `CON_Init` (`engine_subsystems.c:2378-2383`), and
  `g_userdef=1` causes a complete new file to be written only when the menu closes or on
  shutdown. Existing `vid_screensize`/bindings unaffected. A file without `# end of settings`
  still runs its script and only resets binds (`userdef.c:79-86`), as before. No compatibility
  break found; the one caveat is an old/new file containing `gpu_renderer 1` while the chip is
  absent (4B).
- `--texel-gamma` is accepted in `config.c:259-260`, excluded from argv-to-console loop
  (`engine_main.c:790-794`), and in `EngineScript_KeysOptions` (`engine_script.c:134`);
  `c->texel_gamma` feeds `Gpu_SetTexelGamma` (`engine_subsystems.c:573`), and `Gpu_SetGamma`
  marks textures stale (`gpu_scene.c:116`) so a gamma slider change rebuilds with texel gamma on.
  `gpu_scene_selftest.c:674-685` checks the rebuilt texel colour and would fail without the
  stale/texelGamma path. Good.

---

## 5. Goggles and `blackandwhite` vs decompiled 0x486ac0/0x482550/0x41b220/0x41cd00

### 5A. Matching parts
- 0x486ac0 (`tnp_decompiled.c:116454-116503`): when the goggles power bit 0 is set and actor
  flag 0x80000 is set, render with flags|0x400000 (full-bright) and tint byte 9, and skip the
  0x1000000 goggles-only rejection in that branch. Port: `scene_warm` (`scene.c:3850-3854`),
  visibility clears `SPRITE_AF_GOGGLES` only when warm (`:4108-4109`), and `scene_draw_entity`
  sets `SPRITE_AF_FULLBRIGHT` + `tint=9` (`:3866-3870`). Values match (`SPRITE_AF_WARM`
  0x80000, `SPRITE_AF_FULLBRIGHT` 0x400000, `SPRITE_AF_GOGGLES` 0x1000000 in `sprite.h:307-310`).
- 0x41b220 (`:24334-24395`): on a stat message changing powers dword (`+0x44`), if bit 2
  changed, stuffs `blackandwhite 1` if set / `blackandwhite 0` if cleared. Port:
  `Engine_FollowPowers` compares `(powers ^ g_powers) & 2` and runs the same commands
  (`engine_subsystems.c:475-487`), called once per frame after the world tick
  (`engine_frame.c:1390`).
- 0x482550 (`:113683-113780`): no-arg toggles on/off; arg uses `atoi`-like test (nonzero = on);
  on = average `(r+g+b)/3` of the raw palette into a grey palette + status bar off
  (`0x41cd00(1)`); off restores the palette (with gamma) and status bar. Port:
  `con_cmd_blackandwhite` (`engine_subsystems.c:470-473`), `Engine_ScreenPalette`
  (`:489-501`) computes the same raw-palette floor average without GAMMA, `Hud_Draw` is skipped
  when `Engine_BlackAndWhite()` (`engine_frame.c:1063-1064`), and GPU `greenOnly` masks R/B
  (`pal_gpu.c:458-480`, `pal_gpu_n3ds.c:649`).
- 0x41cd00 (`:25359-25397`) hides the status-bar widgets; port hides `Hud_Draw` (the single
  status-bar compose point in this port).
- Menu: 0x441220 (`:55109,55124`) stuffs `blackandwhite 0` while the menu is open and
  `blackandwhite 1` on close if it was on; port implements the same observable via
  `Engine_BlackAndWhite() = g_blackAndWhite && !Menu_IsOpen()` (`engine_subsystems.c:468`) and
  palette reapplication (`:503-521`). The engine_frame selftest checks menu open/close palette
  and HUD/hidden regions for the software path (`engine_frame_selftest.c:208-273`).
- Minor command parsing difference: original `atoi`-style accepts `blackandwhite -1` => ON and
  `blackandwhite 01` => ON (arg[0]='0' but atoi=1); port checks only first char `'1'..'9'`
  (`engine_subsystems.c:473`) so both are OFF. LOW, console-only.

### 5B. Level change / death do not clear powers, and the "new level says 0" behavior is missing (MEDIUM)
- Decompiled level teardown functions (0x416fa0 at `tnp_decompiled.c:20982`, 0x4173d0 `:21144`,
  0x4196b0 `:23117`, 0x4199b0 `:23233`, 0x419ab0 `:23293`) all execute
  `CON_StuffCmd("blackandwhite 0",0)` and free/recreate the CL stats block `DAT_005258c0`
  (which holds powers at +0x44). A new level therefore starts with `blackandwhite` off and
  powers 0.
- Port: `Engine_FollowPowers` resets `g_blackAndWhite=0; g_powers=0` when `g_map` pointer
  changes (`engine_subsystems.c:478-483`), but immediately re-runs `blackandwhite 1` if
  `p[0].powers` still has bit 2 (`:484-485`), and never clears `p[0].powers`.
  `EnginePlayers_OnLevelReset`→`World_PlayersLevelReset` only clears entity/camera/score
  (`engine_players.c:571-575`, `world_players.c:55-68`), and `OnPlayerSpawned` does not touch
  powers (`world_players.c:93-102`); `do_warp`/`do_reload` preserve the player record.
- Concrete: player has power bit 2 set (remote-monitor grey) in map A; script executes
  `map MAPS\B.VBM` or `warpto B`. In retail the unload stuffs `blackandwhite 0` and new stats
  have powers 0 → normal picture. Port's first frame in B sees a new `g_map`, resets its local
  flags, does **not** run `blackandwhite 0`, then sees powers bit 2 still set and runs
  `blackandwhite 1` → map B stays grey (and `Scene_SetHeatVision(1)` keeps goggles on) until a
  script explicitly calls `unSetPower`. Same pattern after `reload` on death/respawn: powers
  survive `World_PlayersLevelReset`/`OnPlayerSpawned`, so grey/goggles persist even though
  retail's level teardown cleared the CL stats/picture. (Whether every shipped death path goes
  through a full map reload is UNVERIFIED; where it does, this applies.)

### 5C. Save/load
- Save captures `p->powers` (`engine_level.c:948`, `save.c:334`), load restores it after
  `enter_level` (`engine_level.c:990`, `save.c:713`). Good in principle: grey/goggles state
  derived from powers returns via next `Engine_FollowPowers` unless `g_map` pointer/content is
  reused and previous `g_powers` already equals the loaded value while the user had manually
  toggled `blackandwhite` off (`Engine_FollowPowers` only reacts to changes vs `g_powers`,
  `engine_subsystems.c:484`). Also because the map pointer may be reused by malloc, the
  map-change reset is pointer equality only (`:480`); if a level reload lands at the same
  address, the "new level" reset above (already wrong) does not run. LOW/MEDIUM edge.
- Manual `blackandwhite` toggles do not update `g_powers`; a manual OFF while powers bit 2 is
  set persists until the power bit changes or the map pointer changes, which matches the
  "command acts on the picture" model. At level change the port resets it locally (5B).

---

## 6. Other checks found right

- `Gpu_SetTexelGamma`/`Gpu_SetGamma` stale rebuild wiring (`gpu_scene.c:104-120,1152`);
  selftest `:674-685` does fail if stale rebuild is removed.
- `Gpu_Face`/`Gpu_World`/`Gpu_Static` now reject >61-corner, <3-corner, `texSys==NULL` and
  out-of-range texture faces (`gpu_scene.c:491-492,729-733,760`; `gpu_atlas.c:24-26`).
- `rest`/`seen` caps (`gpu_scene.c:852-869`) prevent the previous unchecked `rest++`.
- `build_light` page-failure demotion (`gpu_scene.c:390-392`) is correct for
  `face_corners`'s combined test (`:323`).
- `PAL_Gpu_LightTexture` failure no longer leaves a null/stale page brightness.
- Desktop `PAL_Gpu_TextureLoad` mip guard uses `G->size` (not `1` clamp) (`pal_gpu.c:277-279`),
  so invalid `mips==0` / oversized inputs return instead of writing past `rgba`.
- N3DS `PAL_Gpu_Close` frees `staging`, clears PPF callback after idle, and `PAL_Shutdown`
  calls it (`pal_gpu_n3ds.c:254-293`, `pal_n3ds.c:446`).
- N3DS `n3ds_top_newest` updates in both software and GPU present paths under `top.lock`
  (`pal_n3ds.c:662,721`); `PAL_Gpu_ReadPixels` now uses it instead of `G->last`.
- `falloff` table endpoint fix (`pal_gpu_n3ds.c:154-160`): at hardware's clamped d≥255/256 it
  yields 0, matching desktop's `max(0,1-d²/R²)`.
- Config/console plumbing: `--renderer`, `--look` don't overwrite settings unless the user
  writes; `--texel-gamma` handled in all three argv passers; `gpu_renderer/gpu_shadows/gpu_light`
  registered with CLAMP|ARCHIVE; `Engine_MenuValue` is used by `MNU_Init` (`engine_subsystems.c:2427`).
- Menu Video Modes screen: `CHC` definitions, `MENU_MODES` title/back/values sync, greyed
  Shadows/Light note when Renderer is SOFTWARE, pending type-4 commands (`menu.c:133-148,
  536,586-589,763-769,871-877,924-946,1005`). Tests in `menu_selftest.c:155-179,327-337`
  fail against the old PARK item by assertion.
- `gpu_size_ok` is shared by both backends and rejects non-power-of-two, outside 8..1024, and
  any mip below 8; N3DS `texels_5551`/`texels_8` calls are therefore in range.
- No old-path (GPU off) changes beyond the intended new commands observed in `scene.c`,
  `sprite.h`, `engine_frame.c` palette/HUD gating.

## 7. Unverified / not checked
- Real PICA200 timing of PPF callbacks, HOME/suspend behavior, and whether `C3D_SyncTextureCopy`
  outside a `C3D_FrameBegin` queues before its internal PPF wait (only headers/prior
  disassembly in the sibling report were available; no 3DS/GPU run here).
- Whether all retail player-death paths reload the map and thus trigger the 0x416fa0 unload
  `blackandwhite 0` (5B marks the consequence on the port's reload/warp paths).
- No binaries were built or executed (no packs in this copy); test-failure statements are
  static analysis of the assertions.


## Resolution (author, after the audit)

| Finding | Result |
|---|---|
| 3C groups drawn twice, array overrun | **Fixed**: a face gets its corners first and its group last, so a group in the list always has a face in it. Test `test_full`: a chip with room for 0, 200 and 400 corners and every brush moved. |
| 2A late event | **Fixed** by not waiting for the event at all for textures. The staging memory has two halves in turn; citro3d begins a copy only when its queue is empty (`gxCmdQueueWait` in `C3D_SyncTextureCopy`), so the half that is written next was read by the copy before last. The event counts for pictures only, and a picture begins with an empty queue, so a late event finds none under way. Read in the disassembly of libctru and citro3d; not seen on a console. |
| 2B close after a time-out | **Fixed** for the staging memory: freed after `C3D_Fini`. A chip that never answers again still stops the game in citro3d's own wait; no change. |
| 3B choice of 8 lights flickers | **Fixed**: decided by 1.5 x the plain radius. Test. |
| 4A demo loop | **Fixed**: the renderer and the recording's own powers are followed there and in `--playdemo`. The recording itself is always drawn by the software. During a movie there is no menu. |
| 4B SOFTWARE cannot be stored | **Fixed**: the menu shows what is chosen and saved, "3D CARD", with "There is none: the software draws" below, and it can be taken back. Test. |
| 4C old picture behind the menu | **Not so**: the software's menu clears the whole picture before it draws (`Menu_Draw`, the first `memset`). |
| 5B powers over a level change | **No change, ours is as retail**, and the reason is now in the code: `SV_SpawnServer` 0x479460 clears a player's entity (+0x90), camera (+0x94) and score (+0x3c), not the powers (+0x8c); the client begins with 0 and `blackandwhite 0` (0x4173d0); the server's copy of what it has sent is cleared too (0x47c030, `CL_ClearEntityBaseline`), so 0x47b850 finds a difference and the first stat message brings the powers, and 0x41b220 says `blackandwhite 1` again. |
| 5C same address, another map | **Fixed**: maps are counted. |
| 5A numbers like -1 and 01 | **Fixed**. |
| F1 test | Added: 4, 3, 2 or 1 mips by the smaller side. |
| F9 test | Added: between plain radius and reach, and outside the reach. The rule is measured on the original now (note, 4.3): 50 within the flickering radius, 150 outside it, the plain radius does not count. **Fixed** by it: the distance is that of the actor's origin; ours took the sprite's middle. Test with the measured distances (r 96, R 144: 140, 148, 160). |
| F14 brush faces | **Fixed**: checked like the others. |
| Sprite without memory | **Fixed**: asked for again. |
| L5 first picture | Not so: `PAL_Gpu_Open` sets the size (`start`, `target_size`). After a change of the window one picture has the old size; no change, both are 4:3. |
| Found besides | Frame liquids (teleporter, monitor) changed at the whole beats, as in the software; the 3D mode rounds (0x4860f4, measured). **Fixed**, test. A liquid's texture was read again twice a picture in a full zone, only for its size (MDEPOT: 13 ms). **Fixed**. Textures of the old map were given back after the new ones were made, so 1 MB of linear memory was left at the worst on the 3DS. **Fixed**, 6.6 MB in a run over seven maps. |
| Without a test, as listed there | F5, F6, F10 to F12, the green picture in `gpu/`, and everything in the 3DS backend but `texels.h` and `pace.h`. |
