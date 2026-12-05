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
