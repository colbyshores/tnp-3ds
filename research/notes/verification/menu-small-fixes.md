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

---

# Re-audit — 2026-12-05 (second pass)

Scope: the `f2d1b90` delta that folded the first-pass fixes in; clean working tree.
No Ghidra; decomp text at `/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`
only. The original F1–F6 body above is left intact; this section supersedes the
boundary result (F6) and adjudicates the fixes.

**Verdict: PASS WITH FINDINGS** — F1 and F3 are fixed; F2 is fixed in substance but
leaves one inverted accessor comment; F4 is fixed with a test-scope caveat; the
boundary is green. No functional claim fails.

## (a) PAL controller cache — FIXED, with two low lifecycle residuals

Evidence (`src/pal/desktop/pal_input.c:172-227`):
- Exactly one `SDL_GameControllerOpen` call site and one `SDL_GameControllerClose`,
  both inside the `g_gc[index] == NULL` reopen branch; the old per-call open is gone.
  `nm pal_input.o` shows `g_gc.1` / `g_gc_id.0` and one `SDL_GameControllerOpen` U.
- Cache hit requires `SDL_GameControllerGetAttached(g_gc[index])` **and**
  `g_gc_id[index] == SDL_JoystickGetDeviceInstanceID(i)`; otherwise it closes,
  nulls, and opens once. So repeated polls do not open, and a hotplug/id change
  cannot return the old controller: it is closed before use.
- Ordinal churn (controller A leaves, B becomes ordinal 0) has a different instance
  id and/or a detached cached handle → close/reopen; no wrong-device axes.
- No `SDL_CONTROLLERDEVICE*` handler frees the handle behind the cache, and no
  pthread is introduced; callers are the frame-thread `Input_TakeMenuAction` only
  (`input.c:118`). The cache is non-reentrant but has no concurrent caller.

**R1 (LOW):** if the polled slot has no controller at all (e.g. last pad detached),
the loop never reaches the slot, so the cached handle is not closed until a
controller reappears at that ordinal. Bounded (≤4 slots; only index 0 is polled),
not the old unbounded leak. Prefer closing it on the absent-ordinal path or on
`SDL_CONTROLLERDEVICEREMOVED`.

**R2 (LOW/INFO):** the cache is function-local `static` and is never reset.
`PAL_Shutdown` calls `SDL_Quit()` (`pal_desktop.c:40`); `PAL_Input_Shutdown` does
not close the cache. Under the documented one-shot process-wide lifecycle this is
benign (OS teardown). If an embedder does `PAL_Init → PAL_Shutdown → PAL_Init` in
one process, the stale handles are dangling and the next poll calls
`SDL_GameControllerGetAttached` on freed memory. Move the cache to file scope and
close/reset it in `PAL_Input_Shutdown`, or document the one-shot contract.

Runtime caveat: this host has no joystick (`/dev/input/js*` absent,
`/proc/bus/input/devices` has none), so the open/close path was verified statically,
not exercised live.

## (b) 0x41d8c0 — FIXED in substance, one inverted comment remains

Decomp `FUN_0041d8c0` (`tnp_decompiled.c:25776`): arg != 0 → `FUN_0044d4d0`
(clears bit `0x80`) on the four statbar sprite records `DAT_005257b8`,
`DAT_00525608`, `DAT_00525760`, `DAT_00525480`; arg == 0 → `FUN_0044d4c0` (sets
bit `0x80`) on the same four. Those globals are the `statbar\weaplist`, `weapcur`,
`itemlist`, `itemcur` sprites (`:25064-25067`). The new "statbar sprite bit-0x80
toggle" wording in `scene.h`/`scene.c`/tests matches.

Sink still records, does not apply: `Scene_ScreenSizeFlags` is read only by the
selftest; `engine_frame.c` never reads it. `Scene_SetScreenSize` stores 1 for index
5 and 0 for index 6, matching the arguments `0x444f20` passes (`:59121/:59131`).
The engine-side entry stores `Scene_ScreenSizeIndex()` / `Scene_BlitOverlayIndex()`
into Video items 4/5 and writes the sink on LEFT/RIGHT; it does not touch the
renderer.

**R3 (LOW):** `scene.h:425` says the accessor is `1 set, 0 clear`, which is
inverted for the bit: `0x41d8c0(1)` clears bit `0x80`, `0x41d8c0(0)` sets it. The
returned value is the request argument, not the bit state. Reword to
"1 = arg 1 (bit cleared), 0 = arg 0 (bit set), -1 none".

## (c) Citations — FIXED

Verified against the decomp text:
- Blit pair `:58565`/`:58602`/`:58639` are the AUTO/ON/OFF `force_on` writes
  (pairs at 58565/58566, 58602/58603, 58639/58640). Correct as `force_on` anchors.
- Consumer `:134383` and `:134560` are the two `if (force_off <= 0.5)` sites.
- Re-seed `:58331-:58340` covers the `0x444820` index derivation.
- Screen Size `:59100-:59134` covers the switch, scale table, and nudge writes.

## (d) Deadzone/FIFO tests — FIXED; mutation-checked

`input_selftest.c:357-393` adds exactly four checks (62→66).
- **Deadzone:** `eqx`/`eqy` at exactly `0.5` expect `NONE`, plus 0.4 inside and 0.9
  outside. Mutation: changing the four comparisons to inclusive (`>=` / `<=`) makes
  exactly those two checks fail (2/66). Strong boundary discrimination.
- **FIFO:** keyboard DOWN queued, then gamepad RIGHT, drained as DOWN then RIGHT.
  Mutation: popping the queue tail (LIFO) fails `keyboard edge drains first`,
  `gamepad edge follows in FIFO order`, and the existing press-order check (3/66).
  So it discriminates queue order.
- **Caveat (INFO):** the FIFO test feeds `Input_GamepadSample` directly, so it does
  not exercise the `Input_TakeMenuAction` poll gate. A regression that polls and
  prioritizes the pad before draining keyboard edges would not be caught by this
  test (a tail-append still yields keyboard-first). The production gate remains
  statically verified only.

## (e) Results reproduced

- `make -C src/engine/input/tests test` — 66 checks, 0 failures
- `make -C src/engine/menu/tests test` — 98 checks, 0 failures
- `make -C src/engine/console/tests test` — 62 checks, 0 failures
- `make -C src/engine/scene/tests sinktest` — 29 checks, 0 failures
- `make -C src/engine` — clean
- `make -C src/engine boundary` — `PAL boundary OK` (exit 0; `Camera_` now allowed)

## Re-audit tally

| Finding | Status |
|---|---|
| F1 per-poll PAL leak | Fixed; residual R1 (detached-slot retention), R2 (re-init dangling cache) |
| F2 `0x41d8c0` wording | Fixed; residual R3 (inverted accessor comment) |
| F3 citation drift | Fixed |
| F4 deadzone/FIFO tests | Fixed; FIFO poll-gate scope caveat |
| F6 boundary | Fixed |
