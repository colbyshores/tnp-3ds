# Live-render slice — adversarial verification

- Verifier: litellm/deepseek-v4.1-flash (variant high)
- Date: 2026-12-04
- Scope: engine_frame.c whole; engine_subsystems.{c,h} (Engine_Map / R / TEX palette);
  engine_main.c (usage + CLI tail); config.{c,h} (Config_Load / show_window);
  pal.h (PAL_Video_*), pal/desktop/pal_video.c (Init/Shutdown/Show/GetFramebuffer/Update);
  renderer.md §2/§3; SPAWN_CAMERA_LIVE.md 55-100; scene.h 38-150.
- Verdict: **PASS WITH FINDINGS** (no OOB, no lifecycle break, no FPU imbalance;
  one real CLI-ordering defect and several overstated/misleading comments).

## Findings

| id | sev | file:line | claim | evidence | fix |
|----|-----|-----------|-------|----------|-----|
| LR-1 | Medium | src/engine/engine_main.c:665-668 | The `--vpk/--zone-mb/--map/--window` branch does one inner `i++` then the loop's own `i++`, which is correct for a flag that takes a value but skips the *next argument* for value-less `--window`. | Ran `--window --frames 2`: engine printed usage and exited `engine_rc=2` (no frames). `--frames 1 --window` worked. So `--window` breaks whenever it precedes any other flag; the usage line itself shows `[--window] [--dump-frame <out.ppm>]`, i.e. the failing order. | Split the branch: `--window` consumes no value (do not `i++`); `--vpk/--map/--zone-mb` skip exactly one value. Add a CLI regression case for `--window --frames N`. |
| LR-2 | Low | src/engine/engine_frame.c:117-118 (+35-42) | Comment: "the frame counters are real". | Only `faces_drawn` is populated (5266/frame). `faces_visited`, `spans_drawn`, `texture_munges` are reset (engine_frame.c:101-107) and never incremented, so every stat line is `faces 0/N spans 0 munge 0`. | Reword to "faces_drawn is real; visited/spans/munge remain stubs", or populate them from the scene pass. |
| LR-3 | Low | src/engine/scene/scene.h:76-84; src/engine/engine_main.c:456-458 | Struct comment and `--follow` usage still say pitch = `-atan2(height,boom)` and that `--follow` "aims at" the player. | `Scene_FollowCamera` hard-codes `pitchDeg = -(90 - SCENE_TILT_DEG)` (= -65.0) and ignores `boom`; scene.c:157-160 has the stale atan2 comment immediately above the fixed assignment. `--follow` therefore changes eye position only, never pitch, contrary to the help text. | Update the struct and usage comments to "fixed 25° tilt (target -65.0; measured instant -65.294), independent of boom/height", or restore the atan2 behaviour intentionally. |
| LR-4 | Low | src/engine/engine_frame.c:139-145 | The follow rig is described as the "pinned third-person follow rig tracking the COMPANY spawn" (pinned pose pitch -65.294). | With SCENE_SPAWN*(960,-824,48), yaw -90, boom 0, height 384.457 the camera is eye (960,-824,432.457), yaw -90 (both match SPAWN_CAMERA_LIVE:55-57), but pitch -65.0, not the pinned instant -65.294 (24.7059°). The code uses the rig *target* (25.0°) that scene.h:138-142 documents; the 0.294° delta is intentional but is not the measured pose. | Either accept and state "rig target -65.0 (measured -65.294)" in the engine_frame comment, or use 24.7059° if the measured instant is the deliverable pose. |
| LR-5 | Info | src/engine/engine_frame.c:109-115, 148-150 | "exactly as the original brackets R_RenderFrame"; "map + every live entity are composited". | The bracket wraps one `Scene_RenderMapToIndex8Entities` call (balanced) but that pass draws map/props/actors/entities only — no HUD/console/overlay, and entities with no resolvable `.SFD` frame are skipped (scene.h:358-359). pal.h:249-250 names the original span as BSP→entity→sprite→translucent→overlay. | Soften to "brackets the port's world+entity pass", note overlay/HUD are stubs and unresolved entities are skipped. |

## Verified

- `make -C src/engine boundary` → `PAL boundary OK`.
- `./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\\COMPANY.VBM' --frames 2`:
  `INFO: R: video 320x200 (hidden; pass --window to show)`;
  `frame 1 ... faces 0/5266 spans 0 munge 0`; `frame 2 ... faces 0/5266 spans 0 munge 0`.
  Two frames, nonzero faces/0 visited, as expected.
- `make -C src/engine/audio/tests test VPK=.../TC/TNP.VPK` → `40 checks, 0 failures`.
- Framebuffer: `live_fb` is 320*200 = 64000 B (not 65536); guard `stride < LIVE_W || height < LIVE_H`
  guarantees `height*stride >= 200*320`; memcpy path needs stride==320; row path max byte
  `199*stride + 320 <= height*stride`. No OOB for 320x200 or larger future modes (smaller ones return).
- Follow rig: eye and yaw match the pinned capture exactly; pitch matches the documented rig target (LR-4).
- `Scene_RenderMapToIndex8Entities(map,w,h,fb,&drawn,&cam,actors,actorCount,pool,stats)` argument
  order matches the scene.h:368-373 declaration in both engine_frame.c:148 and engine_main.c:846/893.
- FPU bracket balanced: Begin/End wrap the only scene call; every early return (map NULL,
  GetFramebuffer fail, too-small surface) occurs before Begin, so no path leaks an open bracket.
- Lifecycle: table order is renderer #4 then textures #5 (engine_subsystems.c:630-631); palette upload
  (TEX_Init:399-400) runs after `Tex_Init` and after `PAL_Video_Init` in R_Init; shutdown is reverse
  order, so `R_Shutdown` (→`PAL_Video_Shutdown`) runs before `PAL_Shutdown`; `g_video_up`/
  `vid.inited`/`g_tex_up` make double-shutdown safe.
- No window by default (`show_window=0`, `SDL_WINDOW_HIDDEN`, Show only on `--window`). Config_Load
  sets `show_window` correctly (config.c:236-237); unknown flags remain strict (`else` → usage, rc 2).
- Headless: window creation is best-effort; `video_make_surface` still builds an offscreen INDEX8
  surface; `PAL_Video_Show`/`Update` no-op without a window. The 2-frame run confirms a framebuffer
  and real render in the hidden/offscreen state.
- `--dump-frame` path uses its own `PAL_Mem_Alloc` buffer and calls the scene function directly; it
  never touches `live_fb` or `phase_render`, so the slice does not alter it.
- Coordinator evidence (DISPLAY=:99, `--window`, 320x200 window, 131 colours): explained by the code
  path — R_Init shows a 320x200 INDEX8 window, TEX_Init uploads VAMPIRE.PAL, phase_render fills the
  scene, phase_present blits+updates. 131 colours is a plausible palette subset. Caveat: this only
  works if `--window` was not immediately followed by a value-taking flag (LR-1).

## Not verified

- The live X11 `import` capture itself (no display available); assessed from code + headless run only.
- `--dump-frame` output bytes / visual equivalence (not run, to avoid writing extra files).
- That the x87 control word is actually applied during the render on x86 (implementation read, not
  instrumented; no perf/bit-exact check).
- PAL modes other than 320x200 (guard reasons about them; not exercised).
- Runs longer than 2 frames / long-soak stability.
- Screenshot colour correctness beyond the reported colour count.

## Overstated / stale comments

- engine_frame.c:117-118 "the frame counters are real" — only faces_drawn is real (LR-2).
- engine_frame.c:110-115 "exactly as the original brackets R_RenderFrame" / "every live entity" —
  no HUD/overlay; unresolved entities skipped (LR-5).
- engine_main.c:458 "pitch = -atan2(height,boom)": implementation uses a fixed 25° tilt (LR-3).
- scene.h:79 and scene.c:157-158 retain the `-atan2(height,boom)` pitch formula that the code no
  longer implements (LR-3).
- engine_frame.c:109-110 "tracking the COMPANY spawn until player input lands" — no input path
  moves this camera in the slice; it is always the fixed pin.
