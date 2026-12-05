# Verification — menu / input / cvar / scene-sink slice

- **Verifier model:** `litellm/deepseek-v4.1-flash` (variant: `high`)
- **Date:** 2026-12-05
- **Scope:** `src/engine/input/input.c|.h` + tests, cvar registrations in
  `src/engine/engine_subsystems.c`, scene renderer-option sink in
  `src/engine/scene/scene.c|.h` + tests, and any menu-source/test changes.
- **Decomp evidence:** `/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c` (read-only).
- **Out of scope / ignored:** concurrent camera edits in `src/engine/engine_frame.c`
  and `src/engine/net/*` (disclosed where they affect whole-tree checks).
- **Verdict:** **PASS WITH FINDINGS** — all four stated functional claims hold; one
  medium resource-leak risk is introduced by the new poll call site, plus minor
  documentation/citation/coverage issues.

## Claims checked

1. **Input:** `PAL_Input_Gamepad` provides no hat; left stick is `axes[0]` (lx) /
   `axes[1]` (ly); deadzone 0.5; dominant-axis diagonal; edge-only (no
   auto-repeat/release); polled from `Input_TakeMenuAction` while the menu is open.
2. **Cvars:** GAMMA/BRIGHTNESS/CONTRAST defaults 0.8/0.5/0.5; all registered with
   `CON_FLAG_CLAMP` [0,1]; no other cvar unintentionally changed; menu slider
   mapping already writes [0,1].
3. **Scene sink:** Blit Overlays pair + re-seed, Screen Size scale/nudge/request,
   appended constants, no consumer wired; comments vs decomp at the cited ranges.
4. **Results:** test counts, engine build, headless `--menu`, boundary.

## 1. Input — PASS

- `src/pal/pal.h:578` documents `(lx, ly, rx, ry, triggerL, triggerR)`; desktop impl
  at `src/pal/desktop/pal_input.c:172` matches. No hat. SDL left-stick Y is positive
  downward.
- `src/engine/input/input.c:118` polls `PAL_Input_Gamepad` only when the menu queue is
  empty; production call is `Input_TakeMenuAction` (`input.c:123`), which the engine
  calls only in the menu-open branch. No gameplay caller.
- Sampler (`input.c:96-121`): `axes[0]`/`axes[1]`, strict `0.5f` threshold, dominant
  axis (ties go to X), direction-change edges only; release sets `NONE` without
  enqueuing. `g_pad_dir` is cleared by `Input_ClearMenuActions`, so a held stick fires
  once at menu open and never repeats.
- Deadzone 0.5 / left-stick choice are disclosed as port defaults in `input.h`.
  0.5 is aggressive (50% deflection) but defensible for a menu-only deadzone and is
  disclosed, not pinned to retail.

## 2. Cvars — PASS

- Decomp: `tnp_decompiled.c:113262` GAMMA default `0x3f4ccccd` (0.8);
  `:113272-113273` registration/clamp; `:113275-113276` BRIGHTNESS;
  `:113278-113279` CONTRAST. All three have `CON_FLAG_CLAMP`.
- Runtime confirmation (reproduced): `tnp_engine --frames 0 '+GAMMA' ...` →
  GAMMA 0.8, BRIGHTNESS 0.5, CONTRAST 0.5. Clamp: `+GAMMA 5` → 1.0,
  `+CONTRAST -3` → 0.0, `+BRIGHTNESS 2` → 1.0.
- `engine_main.c` strips the `+` and routes through the clamping setter.
- Only the three intended registration lines changed. Menu slider bounds are
  brightness/contrast [0,1] and GAMMA [0.3,1.0] — a subset of [0,1], consistent with
  the claim.

## 3. Scene sink — PASS (with wording finding F2)

Checked against decomp:
- Blit pair `0x4449a0` (`:58565`/`:58566` AUTO, `:58602`/`:58603` ON,
  `:58639`/`:58640` OFF) matches `Scene_SetBlitOverlays` and `0x444820` re-seed
  (`:58331-:58337`) matches `Scene_BlitOverlayIndex`.
- Consumer rule `:134383`/`:134560` matches `Scene_BlitOverlayDecision`
  (`force_off <= 0.5` → force according to `force_on`, else auto).
- Screen Size `0x444f20` (`:59095+`): scale table `{0.5,0.6,0.7,0.8,0.9,1.0,1.0}`,
  ±0.8 nudge (`:59122`), `0x41d8c0(1)/(0)` on index 5/6 (`:59121`/`:59131`), out-of-range
  no-op. Scale init 1.0 at `:114908`; nudge BSS-zero; matches sink defaults.
- `nm -u`/grep: no engine consumer of the new scene sink symbols; values are stored,
  not acted on. No render behavior wired.

## Findings

### F1 — MEDIUM: per-frame polling leaks SDL controller handles
- **Where:** new call site `src/engine/input/input.c:118` →
  `src/pal/desktop/pal_input.c:172-186`.
- **What:** `PAL_Input_Gamepad` calls `SDL_GameControllerOpen(i)` on every invocation
  and never calls `SDL_GameControllerClose`. Before this slice it had no call site;
  now `Input_TakeMenuAction` polls once per empty menu-drain (≈1/frame while the menu
  is open, ~60/s). Each call opens a controller object that is never closed.
- **Repro:** windowed build with a connected controller, open the menu, hold it open;
  controller handles accumulate until SDL resources are exhausted.
- **Attribution:** the leak code is pre-existing PAL and out of this slice's file
  scope, but this slice introduces the only caller and the per-frame rate.
- **Suggested fix:** cache the open `SDL_GameController*` in PAL (open once, close on
  shutdown/hotplug), or throttle input polling to a fixed low rate; do not open per
  poll.

### F2 — LOW: `0x41d8c0` described as a "render-mode flag"
- **Where:** `src/engine/scene/scene.h`, `scene.c`, and
  `src/engine/scene/tests/scene_sink_selftest.c`.
- **What:** decomp shows `0x41d8c0` sets/clears bit `0x80` on four statbar sprite
  widgets loaded from `statbar\weaplist.sfd`, `weapcur.sfd`, `itemlist.sfd`,
  `itemcur.sfd` (via `0x44d4c0`/`0x44d4d0`), not a global render-mode flag. The sink
  records the argument (1/0) and does not act on it, so there is no behavioral
  impact; only the label overstates the semantics.

### F3 — LOW: citation drift in the scene sink selftest
- `scene_sink_selftest.c` cites `:58565/:58600/:58637`. The pair assignment lines are
  `:58602`/`:58603` (ON) and `:58639`/`:58640` (OFF); `:58565` (AUTO) is correct
  (pair at `:58565`/`:58566`). Off by two lines for ON/OFF.

### F4 — LOW: coverage gaps (not defects)
- No test drives the actual PAL seam: nothing verifies `Input_TakeMenuAction` polls
  when the queue is empty (tests call `Input_GamepadSample` directly; PAL returns 0).
- No exact-0.5 boundary test, no keyboard+gamepad same-frame ordering test.
- Scene scale table indices 1 and 3 (0.6, 0.8) are never sampled; no test that
  `g_screen_flags` persists across non-5/6 selections.

### F5 — INFO: "pair/label" overstates the sink
- The sink stores the numeric pair and derives the label index; it does not store
  label text. Labels remain in the menu definitions.

### F6 — INFO: whole-tree boundary claim is not reproducible (out of scope)
- `make -C src/engine boundary` fails:
  `VIOLATION: platform symbols in engine objects: Camera_Follow`.
- Source: `src/engine/engine_frame.o` (concurrent camera lane), not this slice.
  `input/input.o`, `scene/scene.o`, `engine_subsystems.o` are clean
  (`PAL_*`/`Input_*` only). The allowlist at `src/engine/Makefile:68` lacks `Camera_`;
  the camera lane needs to add it (or move the symbol behind an allowed prefix).

### F7 — INFO: headless `--menu` is exit-only evidence
- `./src/engine/tnp_engine --frames 2 --menu` exits 0, but with no `--vpk`/`--map`,
  resources disabled. It proves clean startup/shutdown, not menu rendering or
  interaction.

## Reproduced results

- `make -C src/engine/input/tests test` — 62 checks, 0 failures
- `make -C src/engine/menu/tests test` — 98 checks, 0 failures
- `make -C src/engine/console/tests test` — 62 checks, 0 failures
- `make -C src/engine/scene/tests sinktest` — 29 checks, 0 failures
- `make -C src/engine` — clean ("Nothing to be done for 'all'.")
- `./src/engine/tnp_engine --frames 2 --menu` — exit 0
- `make -C src/engine boundary` — **FAIL** (`Camera_Follow`; see F6)
- Cvar runtime defaults/clamps — GAMMA 0.8→1.0, BRIGHTNESS 0.5→1.0,
  CONTRAST 0.5→0.0 as set (see §2)

## Scope hygiene

- Diff contains no menu-source or menu-test edits; the menu/console tests were run
  unmodified.
- `engine_frame.c` diff is camera wiring only (`Camera_Follow`, `Scene_FollowCamera`);
  `net/*` is an independent lane. Neither contains menu/input/scene changes, so they
  are not attributed to this slice.
