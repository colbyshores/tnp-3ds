# Verification — PAL presentation flip/blit gate (`pal.h` / `pal_video.c` / render bridge)

- **Verifier model:** `litellm/deepseek-v4.1-flash` (variant: `high`), independent read-only pass.
- **Scope:** uncommitted `src/pal/pal.h`, `src/pal/desktop/pal_video.c`,
  `src/engine/render/render.h`, `src/engine/render/render.c`, `src/pal/tests/selftest.c`,
  `src/engine/render/tests/render_selftest.c`. Other uncommitted camera/clactors changes not reviewed.
- **Constraints honored:** no Ghidra, no worktree/Ghidra mutation; only this file written.
  Evidence is the retail decompile `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`
  (read-only) plus the repo sources.
- **Verdict: PASS WITH FINDINGS.** The semantics, polarity, defaults, mapping, no-op SDL
  behaviour, and tests are correct. One claim is inaccurate: the read-site enumeration omits
  `FUN_004a4680`, which also reads `DAT_0051b830`. The substantive conclusion (presentation-side,
  not the overlay pass) is unaffected.

## Checks run

| Check | Command | Result |
|---|---|---|
| PAL selftest | `make -C src/pal check` | `present gate default=1 normalize=0/1 OK`; `PAL link OK` |
| Render selftest | `make -C src/engine/render/tests check` | `=== 103 checks, 0 failures ===` |
| PAL boundary | `make -C src/engine boundary` | `PAL boundary OK` |
| Engine build/run (headless) | `make -C src/engine -j2`; `SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./src/engine/tnp_engine --frames 3` | frames 1–3, exit 0 |
| Diff hygiene | `git diff --check` | clean |

## Claim-by-claim

### (1) Decomp read sites, flip-vs-blit semantics, default — **verified, one enumeration error**

- `FUN_00403d30` (`:2485`): `if (DAT_0051b830 != 0)` → `FUN_00408b10` (sets surface lock flag
  `+5=1`, returns the surface pointer); else returns 0 with `*retaddr = 0` (no lock).
- `FUN_00403d80` (`:2502`): `if (DAT_0051b830 != 0)` calls renderer vtable slot `+8`, else
  returns without presenting.
- `FUN_00403da0` (`:2522`/`:2528`): gate `== 0` → calls vtable `+8` directly (no lock); gate
  `!= 0` → `FUN_00408bb0` (unlock, clears `+5`, calls unlock vtable `+0x80`), then passes
  `(DAT_0051b830 != 0)` to vtable `+0x10`.
- `thunk_FUN_004a47a0` / `FUN_004a47a0` (`:109781` / `:134617`): copies `DAT_0051b830` into the
  "next target" `DAT_0051b834`, then calls `FUN_00403d80`.
- `FUN_00486670` (`:116288…`): contains **no** reference to `DAT_0051b830` (confirmed by
  occurrence list). Claim holds.
- Polarity: gate `1` = lock → present → unlock (flip path); gate `0` = direct present (blit
  path). Consistent with the claim and `renderer.md §4`.
- Init: `FUN_004a4200` (`:134282`) sets `DAT_0051b830 = 1`; software fallback of `FUN_004a4310`
  (`:134371`) sets `1`; the accelerated branch derives it from the Blit-Overlays rule
  (`:134384`/`:134388`). Retail init `1` confirmed.

**Error:** the gate is read in one more place than the claim lists — `FUN_004a4680`
(`:134571`, `if (DAT_0051b830 != 0)`) also reads it (to decide whether to populate/zero the
presentation row table). `pal.h` lists only `403d30/d80/da0` + the thunk, so the absolute
"read only in …" wording is false. `FUN_004a4680` is still presentation setup, so the
"presentation-side, not overlay" conclusion stands; this is a documentation-accuracy defect,
not a semantic one.

### (2) Normalization and mapping identity (3 menu states + AUTO) — **verified**

- `PAL_Present_SetBlitGate` normalizes any nonzero to `1` (`pal_video.c:46-50`), matching the
  retail `!= 0` reads.
- `Ren_BlitOverlayGate` (`video_sink.c:17-25`): decision `1→1`, `0→0`, otherwise
  `auto_detect ? 1 : 0`. This is exactly the retail menu rule for ON=(1,0), OFF=(0,0),
  AUTO=(0,1): ON→1, OFF→0, AUTO→`DAT_00692724`.
- `Ren_Present_PushBlitGate` resolves+stores via `Ren_SetBlitOverlays`, reads back, forwards to
  PAL; render/PAL values are both `0/1`, so the mapping is the identity.
  `Ren_Present_SyncBlitGate` forwards the stored render gate. Both verified by source and test.
- Defaults: render `0` (`Ren_VideoSinkReset`), PAL `1` (retail init). Documented/intentional;
  a push/sync reconciles them and PAL's gate is inert on SDL.

### (3) No invented visual / no overlay gating — **verified**

- `PAL_Video_Update` (`pal_video.c:265-282`) reads the gate into a discarded `(void)` and then
  takes the same `SDL_BlitSurface` + `SDL_UpdateWindowSurface` path for both values; Sdl2 has no
  page-flip, so both are observably inert. Nothing visual is invented.
- The player overlay is not gated: `Ren_RenderFrame` never reads `Ren_BlitOverlaysEnabled`; the
  only production references are the new bridge in `render.c`. `test_blit_gate` runs the overlay
  pass with the gate both OFF and ON and asserts it runs both times.
- Note (informational): the `(void)GetBlitGate()` read has no observable effect and can be
  eliminated by the optimizer. That is consistent with, not contrary to, the documented no-op.

### (4) Tests discriminate — **verified**

- PAL: default `1`, set `0`, set `1`, and `5→1`, `-3→1` normalization, then restore `1`.
- Render bridge: PAL default `1` vs render default `0`; `ON+auto=0` (ignores auto),
  `OFF+auto=1` (ignores auto), `AUTO+auto→1`, `AUTO+!auto→0`; sync ON/OFF from separately-set
  render state; post-push render==PAL equality. These distinguish the ON/OFF/AUTO branches and
  catch a stale-sync or auto-only implementation. Render tests link the real `libpal.a`, so the
  bridge exercises the actual PAL setter/getter.

### (5) Test/run results — **verified**

PAL `OK`; render `103 checks, 0 failures`; boundary `PAL boundary OK`; engine builds and runs
3 bounded headless frames with exit 0.

## Other findings

- **F1 (low, documentation):** read-site enumeration in `pal.h` (and the task claim) omits
  `FUN_004a4680:134571`. Fix the wording to "presentation-side read sites include
  `FUN_00403d30/d80/da0`, `FUN_004a4680`, and `FUN_004a47a0`."
- **F2 (informational):** "1 = flip / 0 = blit" is a G-confidence inference from the
  lock/present/unlock structure; the decomp does not label the renderer vtable slots. The
  code and `renderer.md §4` agree, so no change is required, but it is not a hard proof.

## Residuals confirmed

- `auto_detect` (`DAT_00692724`) source is not ported — only a caller-supplied argument exists.
- No flip backend in PAL (SDL blit only).
- `engine_frame` does not yet call `Ren_Present_PushBlitGate` / `Ren_Present_SyncBlitGate`
  (`phase_present` only calls `PAL_Video_Update`), so the bridge is unwired in production.
  This matches the stated residual and leaves the runtime gate at PAL `1`, inert on SDL.

**Bottom line:** the implementation faithfully encodes a presentation flip/blit selector with
correct defaults, normalization, identity mapping, and a documented SDL no-op; all requested
tests pass. Only the exhaustive read-site list is inaccurate (missing `FUN_004a4680`).

## Re-audit — 2026-12-05 (HEAD `3fb15e0`)

- **Verifier model:** `litellm/deepseek-v4.1-flash` (variant: `high`), independent read-only pass.
- **Scope:** the two committed follow-ups (`795642e`, `3fb15e0`) at HEAD `3fb15e0`, focused on
  the prior findings F1/F2 and the new `phase_present` sync. No Ghidra; no other file written.
- **Verdict: PASS WITH FINDINGS.** F1 and F2 are resolved. The new boot-time sync is a real,
  latent regression against the pinned retail init value: it overwrites PAL `1` with render `0`
  on frame 1 (inert on SDL, but wrong for a flip-capable backend). **Recommendation: defer the
  sync until a genuine render-lane `Blit Overlays` decision exists, keeping PAL at retail `1`.**

### Prior findings — both resolved

- **F1 (read-site list):** resolved. `pal.h:241` now names `FUN_004a4680 (:134571)` alongside
  `FUN_00403d30/d80/da0` and the `FUN_004a47a0` thunk. The list matches the decomp occurrence
  set; `FUN_00486670` still does not read the global.
- **F2 (polarity overclaim):** resolved. `pal.h:246-249` now states the 1=flip / 0=blit polarity
  is a "G-confidence inference from the lock/present branches, not a named mode constant." This
  matches the evidence and no longer reads as a hard proof.

### New finding — boot sync publishes the port placeholder over retail init

Evidence chain (source is unambiguous, and confirmed at runtime):

- `Ren_Init` calls `Ren_VideoSinkReset` (`render.c:19`), which sets `g_blit_enabled = 0`
  (`video_sink.c:45-50`). This is a port placeholder, not a pinned retail value.
- `engine_subsystems.c:428` calls `Ren_Init` before the first frame, so the render gate is `0`
  at every boot.
- `phase_present` calls `Ren_Present_SyncBlitGate()` unconditionally before `PAL_Video_Update`
  (`engine_frame.c:865-868`). `Sync` reads the render gate and calls
  `PAL_Present_SetBlitGate(0)` (`render.c:134-138`).
- `PAL_Present_SetBlitGate` stores the value, overwriting the retail-init `1`
  (`pal_video.c:41-50`). Retail init `1` is pinned at `FUN_004a4200 :134282` (and the software
  fallback `FUN_004a4310 :134371`).
- Runtime confirmation (debug build lacks symbols, so the SysV arg register was read):
  `gdb -batch -ex 'break PAL_Present_SetBlitGate' -ex 'run --frames 3' -ex 'printf "%d\n",$edi'`
  on `./src/engine/tnp_engine` (dummy video/audio) printed `0` for calls 1, 2, and 3.

Why this matters: `PAL_Video_Update` discards the value (SDL is always a blit) so there is no
current visual difference, and the frame runs/tests still pass. But the sync changes the stored
gate from the one value retail actually pins (`1`) to an unpinned render-side placeholder (`0`)
before any decision, on every frame. A future flip-capable backend that consumes the gate would
boot in blit mode instead of retail's flip mode. Deferral costs nothing today and preserves the
only pinned fact.

### Decision: yes, defer the boot sync

Recommendation (minimal, consistent with the prior audit's "defaults are intentional at rest"
reading): **remove the unconditional `Ren_Present_SyncBlitGate()` from `phase_present` until a
real decision is pushed.** When the menu path is finally wired, `Ren_Present_PushBlitGate` already
forwards to PAL atomically, so the per-frame sync is redundant. If the team instead prefers to
keep per-frame reconciliation now, the alternative is to set `Ren_VideoSinkReset`'s
`g_blit_enabled` default to `1` to match retail init and update
`render_selftest.c`'s "render default 0" assertion; that makes the first sync write `1` instead
of `0`. The deferral is smaller and does not require redefining the render lane's placeholder.

Note: the menu adjustment path (`engine_frame.c:538-539`) updates only `Scene_SetBlitOverlays`;
it never calls `Ren_Present_PushBlitGate`, which is why the render gate stays `0` forever and the
sync can only ever publish `0`.

### Residuals (unchanged or confirmed)

- `auto_detect` (`DAT_00692724`) is still unported; `Scene_BlitOverlayDecision()` returns `-1`
  for AUTO and nothing resolves it. This is why a faithful boot value cannot be computed yet and
  why deferral is the conservative choice.
- No production `Ren_Present_PushBlitGate` caller; the bridge is one-way `Sync` only.
- `(void)PAL_Present_GetBlitGate()` in `PAL_Video_Update` remains optimizer-elidable and inert;
  unchanged and consistent with the documented SDL no-op.
- `git status` shows unrelated pre-existing edits to
  `research/notes/verification/camera-transport.md` and `.../hud-effects.md`; this audit did not
  touch them.

### Re-audit checks run

| Check | Command | Result |
|---|---|---|
| PAL | `make -C src/pal check` | `present gate default=1 normalize=0/1 OK`; `PAL link OK` |
| Render | `make -C src/engine/render/tests check` | `=== 103 checks, 0 failures ===` |
| Boundary | `make -C src/engine boundary` | `PAL boundary OK` |
| Engine build | `make -C src/engine -j2` | up to date |
| Headless run | `SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./src/engine/tnp_engine --frames 3` | frames 1-3, exit 0 |
| Runtime gate | gdb breakpoint on `PAL_Present_SetBlitGate`, `$edi` | `0` on calls 1-3 |
| Diff hygiene | `git diff --check` | clean |

**Bottom line:** both original findings are fixed and the implementation is otherwise sound.
The single residual is the new unconditional boot sync overwriting retail-init PAL `1` with the
render placeholder `0`; defer it (or align the render default to `1`) before wiring a flip
backend. Inert on SDL today, so not a release blocker.

## Deferral re-audit — 2026-12-06 (HEAD `2fd05d5`)

- **Verifier model:** `litellm/deepseek-v4.1-flash` (variant: `high`), independent read-only pass.
- **Scope:** the deferred boot-sync change (`render.c`, `render.h`, `render_selftest.c`,
  `engine_frame.c`) at HEAD `2fd05d5`. No other file edited.
- **Verdict: PASS WITH FINDINGS.** The deferral is correct: no boot overwrite, retail `1`
  preserved, the first push applies and arms later syncs, and `Ren_Init` clears the flag.
  But the selftest does **not** actually discriminate the stale-flag reset (the only
  `Sync == -1` check runs before any push, when the static initializer already gives `0`),
  and `render.h` still documents the old forwarding behaviour. Both are low-severity.

### Deferral behaviour — verified

- `Ren_Init` sets `g_present_pushed = 0` (`render.c:19-27`) before each render-lane reset.
- `Ren_Present_SyncBlitGate` returns `-1` without touching PAL while the flag is clear, and
  forwards the stored render gate only after a push (`render.c:140-148`). `phase_present`
  still calls it every frame (`engine_frame.c:966`), so the present seam is unchanged.
- `Ren_Present_PushBlitGate` resolves/stores the gate, sets `g_present_pushed = 1`, then
  forwards to PAL (`render.c:128-136`). Order is correct: flag armed before any later sync.
- Retail init stays `1` because nothing calls `PAL_Present_SetBlitGate` before a push
  (`pal_video.c:41`, `FUN_004a4200 :134282`).
- Runtime proof of no boot overwrite: a gdb breakpoint on `PAL_Present_SetBlitGate` across
  `./src/engine/tnp_engine --frames 3` (dummy video/audio) was never hit; the process exited
  normally. Pre-deferral, the same breakpoint hit with `$edi=0` on frames 1-3.
- No stale flag across `Ren_Init`: the reset line is present and runs before the render sink
  reset. Correct by inspection (see the test gap below).

### Findings

- **F3 (low, test discrimination):** the "no stale flag after `Ren_Init`" property is not
  exercised. `render_selftest.c:497-500` does `Ren_Init()` and then asserts
  `Sync() == -1`/`PAL == 1`, but no `Ren_Present_PushBlitGate` has run before that point
  (the earlier `test_blit_gate` uses `Ren_SetBlitOverlays`, not Push). The static initializer
  alone yields `0`, so deleting `g_present_pushed = 0` from `Ren_Init` would not fail the
  suite. Add a check after a push: `Push(OFF)` → `Ren_Init()` → `Sync() == -1` (and assert PAL
  is unchanged), then a push and a sync. That is the only assertion that can catch a stale
  flag. The current suite's Sync==`-1` case does still discriminate the *default* no-op from an
  unconditional forward, and the ON/OFF post-push cases discriminate forwarding.
- **F4 (low, docs):** `render.h:94-95` says `Ren_Present_SyncBlitGate()` "forwards the
  already-stored render gate ... and returns it", with no mention of the `-1` no-op before a
  push. `phase_present`'s "resolve the Video gate and hand it to PAL" comment is likewise stale.
  Update both to state the pre-decision no-op and `-1` return.
- **F5 (low, latent trap):** `Ren_SetBlitOverlays` remains a public setter that changes the
  render gate without arming `g_present_pushed`. If future menu wiring calls it instead of
  `Ren_Present_PushBlitGate`, `Sync` will silently never forward. Pass the menu decision
  through `Push` (recommended), or make `Sync` reconcile on a change, or document the
  one-way restriction at the setter.

### Residuals (unchanged)

- No production `Ren_Present_PushBlitGate` caller yet: the menu path still only calls
  `Scene_SetBlitOverlays` (`engine_frame.c:538-539`). With the deferral, PAL therefore stays at
  retail `1` for the whole session; no menu decision reaches presentation until the push is
  wired. Inert on SDL; expected from the deferral.
- `auto_detect` (`DAT_00692724`) unported; AUTO cannot be resolved without it.
- `(void)PAL_Present_GetBlitGate()` in `PAL_Video_Update` remains inert/elidable.

### Checks run

| Check | Command | Result |
|---|---|---|
| Render | `make -C src/engine/render/tests check` | `=== 104 checks, 0 failures ===` |
| PAL | `make -C src/pal check` | `PAL link OK` |
| Boundary | `make -C src/engine boundary` | `PAL boundary OK` |
| Engine build | `make -C src/engine -j2` | up to date |
| Headless | `SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./src/engine/tnp_engine --frames 3` | frames 1-3, exit 0 |
| Boot overwrite | gdb break `PAL_Present_SetBlitGate`, run 3 frames | breakpoint not hit |
| Diff hygiene | `git status` / `git diff --check` | clean |

**Bottom line:** the deferral does what the prior audit asked: PAL keeps retail `1` until a real
decision, then the push applies it. Implementation passes; add the post-push `Ren_Init`/`Sync == -1`
assertion and refresh the two stale comments. No behaviour change required.
