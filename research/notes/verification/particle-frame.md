# Verification — particle frame wiring + draw smoke test

- **Subject:** the uncommitted particle wiring in `src/engine/engine_frame.c`
  (`phase_render` think/draw block, `particle_build_view`, `particle_raster`),
  `src/engine/engine_subsystems.c/.h` (`g_particles`, `engine_particle_event` HUD
  chain, `Engine_Particles`), and `src/engine/render/tests/` (`particle_draw_smoke.c`,
  `Makefile`). The pre-existing particle pool/colour lane is in scope only where this
  wiring makes it reachable. The unrelated modified HUD files are out of scope and
  were not touched.
- **Verifier model:** `litellm/deepseek-v4.1-flash`, variant **high** — independent,
  adversarial, read-only pass. No Ghidra. Only this note was written; no tracked file
  was modified.
- **Date:** 2026-12-08
- **Verdict: PASS WITH FINDINGS.** Pool lifetime/ordering, provider chaining, the
  live-camera basis, sub-rect clipping and span delegation are correct, and all
  requested test groups pass. Findings are one FOV contract inaccuracy (F1), two
  pre-existing lane limitations the wiring makes live (F2 no depth test, F3 inert /
  unreclaimed thinkers), and two test/hygiene gaps (F4, F5). No crash, corruption or
  wrong-pixel path was found in the wiring itself.

---

## Evidence read

- `engine_frame.c:783-807` — lane comment (same camera/focal claim, order after world,
  before HUD); `:810-831` — raster callback; `:836-847` — particle view builder;
  `:972-1000` — think → build view → bind → clip → draw.
- `engine_subsystems.c:564-565,580-587` — static pool + gated spawn seam; `:621-622`
  — init before `AUD_Init`; `:645-646` — shutdown clears the gate + HUD cb;
  `:1065-1068` — `Engine_Particles`; `:1158-1161` — HUD callback chained, then
  `engine_particle_event` installed before `NetEffects_Init`.
- `hud/hud_effects.c:353-371` — HUD consumer stores only and ignores `ctx` (safe with
  the engine's `NULL` drain ctx); `:610-624` — combined provider.
- `render/span.c:43-57` — `Ren_DrawStateInit` leaves `zbuf = NULL`, `zTest = 0`;
  `:60-71` — inclusive clip with out-of-range rejection.
- `render/particle.c:218-250` — §7 spawn kind dispatch; `:253-304` — thinker spawn;
  `:306-383` — active-list aging; `render/particle_color.c:17-57` — deterministic
  `INDEX` class and sprite-byte ink.
- `scene/scene.c:128,1586-1588,1623-1628` — world-pass angle conversion and FOV
  selection; `scene.h:46-59` — `fovDeg` override contract; `scene.c:164` — follow rig
  leaves `fovDeg = 0`.
- `render/tests/particle_draw_smoke.c:74-79,120-205` — mirrored view builder and the
  12 assertions; `render/tests/Makefile:96-110` — smoke link line.
- `engine_main.c:867,894` — `--fov` affects only the dump-frame camera copy.

## Commands run

| Check | Command | Result |
|---|---|---|
| Render suites (incl. smoke) | `make -C src/engine/render/tests check` | exit 0; `105/0`, `2333/0`, `176/0`, smoke `12/0` |
| Rebuild smoke only | `make -C src/engine/render/tests -B smokecheck` | exit 0; `12 checks, 0 failures` |
| Changed units, warnings | `make -C src/engine -B engine_frame.o engine_subsystems.o` | exit 0; no output under `-Wall -Wextra` |
| Engine build/link | `make -C src/engine -j4` | exit 0; relinked `tnp_engine` |
| Boundary | `make -C src/engine boundary` | `PAL boundary OK`, exit 0 |
| Headless | `./src/engine/tnp_engine --frames 3` | exit 0; 3 hidden frames at 320x200 |

## Checks

**1. Lifetime, init order and gating: PASS.** `Ren_ParticleInit` runs in `ENT_Init`
(subsystem #7) before `AUD_Init` installs the provider, and `Engine_Particles()` returns
`NULL` until then and after shutdown. No frame can think/draw the pool before init, and
the event seam drops spawns while down. `ENT_Shutdown` also clears the HUD callback, so
no stale provider chain survives.

**2. Event chaining and HUD preservation: PASS.** The engine wrapper invokes the stored
HUD callback first, then spawns into `g_particles` (`engine_subsystems.c:580-587`). The
HUD callback only stores the request and ignores `ctx`, so the drain's `NULL` ctx is
safe; installing the wrapper before `NetEffects_Init` means the drain sees it. The
`PARTICLE` event shape passed through (`type0/type1/pos/f/extraKind/extra`) matches
`Ren_ParticleSpawn`'s parameters.

**3. Ordering, camera basis and clipping: PASS.** The pool is thought once per frame
after the world raster copy and before the HUD, with a non-negative dt clamped to 0.1 s.
The particle view uses the same live-camera origin/yaw/pitch/roll and render size as the
world pass (F1 for the one-ULP FOV caveat). The framebuffer bind argument order is
`(pixels, stride, width, height) = (live_fb, 320, 320, 200)`, and the clip is set to the
world sub-rect `[sub.x .. sub.x+rw-1] x [sub.y .. sub.y+rh-1]`. `particle_raster` maps
centred view coordinates with `centre += view.centre`, then `origin += sub`, and every
row is filled through `Ren_DrawSolidSpan` → `clip_span`, which clamps X and rejects Y
outside the inclusive sub-rect. A particle cannot paint into the letterbox border.

**4. Smoke test: PASS (12/0), with coverage gaps in F4.** It exercises spawn → think →
project → clipped span fill, deterministic ink, behind-camera rejection, additive skip,
and the empty pool. It is green on this tree.

## Findings

| ID | Severity | Location | Finding |
|---|---|---|---|
| F1 | LOW | `engine_frame.c:834-846`; `scene.c:128,1623-1628` | The comment claims the particle FOV is "bit-identical" to `SCENE_FOVY_RAD`, but it is one ULP off. `SCENE_FOVY_RAD = 1.0247789f` is `0x3f832bf4`; `2*atanf(1.5/(2*1.3333334f))` compiles to `0x3f832bf5`. `View_SetCamera` then yields `vpFov` `0x3fbfffff` vs `0x3fc00000`, and `fx = width/vpFov` differs by 1 ULP at every tested size (320: `0x43555556` vs `0x43555555`; 640: `0x43d55556` vs `0x43d55555`; 1280: `0x44555556` vs `0x44555555`). The helper also ignores `Scene_Camera.fovDeg`, which the world pass honors. No live divergence today: `Scene_FollowCamera` leaves `fovDeg = 0` and `phase_render` does not change it; `--fov` only affects the dump-frame path. Fix by sharing the scene FOV constant (and the override rule) rather than re-deriving it, or correct the comment. |
| F2 | MEDIUM (integration) | `engine_frame.c:810-831,990`; `span.c:52-56` | The particle span is not depth-tested. `Ren_DrawStateInit` leaves `zbuf = NULL` / `zTest = 0`, and `particle_raster` never consumes the draw record's `invDepth`; the raster therefore paints over the world regardless of geometry in front. The world pass is also painter-order without Z, and the particle lane documents the retail Z value as unmodeled, so this is not introduced by the wrapper — but it is now live for effect 0 (the only rasterisable emit kind), and the lane comment should state that ordering, not occlusion, decides what covers what. |
| F3 | MEDIUM (integration) | `particle.c:253-304,306-383`; `engine_subsystems.c:586` | Thinker-type events occupy a slot but never age, emit children, or draw. `Ren_ParticleSpawnThinker` stores a positive lifetime (`0x0a` 3 s, `0x0b/0x29/0x2a` `FLT_MAX`, `0x0c` scalar, `0x0e/0x23` 7 s, `0x20` 5 s), but nothing ever decrements `REN_PARTICLE_T_LIFETIME` (only reads at `:267,664,673`), `Ren_ParticleThink` walks only `activeHead` pool records, and `Ren_ParticleDrawView` never visits `thinkers[]`. After 64 thinker spawns the 64-slot array is permanently full, every later thinker spawn returns `REN_PARTICLE_ERR_EXHAUSTED`, and the wrapper discards the return. This is a documented particle-lane limitation made reachable by the event wiring; filter thinker kinds in the glue until they are modeled, or age/reclaim the slots. |
| F4 | LOW | `particle_draw_smoke.c:74-79,132-190`; `tests/Makefile:101-105` | The smoke test mirrors `particle_build_view` / `particle_raster` and links only `particle.c + particle_color.c + span.c + view.c`, so it cannot detect divergence from `phase_render` or `scene.c` (it would not catch F1). The case-0 particle sits at screen centre inside `[40..279] x [20..179]`, so the "inside sub-rect" checks pass without any clipping; an off-edge spawn is needed to prove the invariant. The additive branch also checks only `painted == 0`, does not assert spawn success, and discards the draw count (`(void)drawn`), so a projection failure would pass. |
| F5 | LOW | `.gitignore:54-78`; `git status` | The new test binary `src/engine/render/tests/particle_draw_smoke` is untracked and `git check-ignore` finds no rule for it (exit 1). Every other test binary has an explicit ignore entry. Add the binary to `.gitignore` (not changed under this read-only remit). |

**Not a finding:** the menu / no-map early return skips think while spawns continue, so
closing a long-open menu advances particles by one clamped 0.1 s step. That is a
consistent pause/resume choice, not a defect.

## Conclusion

The wiring is sound: the pool exists for exactly the initialized interval, the §7 events
spawn before the same-frame render, the HUD store is preserved, the particle view matches
the live camera basis, and the raster is clipped to the world sub-rect through the shared
span core. All four requested test groups pass. F1 is a real but sub-ULP comment/numeric
mismatch; F2 and F3 are particle-lane limitations that this diff makes reachable; F4 and
F5 are test-coverage and repository-hygiene gaps. **PASS WITH FINDINGS.**

---

## Re-check 2026-12-08 — particle F1/F3/F5

Verifier: **deepseek-v4.1-flash high**. Read-only; no Ghidra; only this note appended.

**F1 (FOV comment) — RESOLVED.** `engine_frame.c:831-835` now reads "numerically
equivalent to scene.c's `SCENE_FOVY_RAD` literal (one ULP)"; the "bit-identical"
claim is gone (`grep` finds no "bit-identical"). (Residual nit: the lane block comment
`785-791` still says "SAME camera basis + focal as the world pass" with no ULP caveat,
but the specific F1 wording is corrected.)

**F5 (smoke binary ignored) — RESOLVED.** `.gitignore` now lists
`src/engine/render/tests/particle_draw_smoke`; `git status` no longer shows the binary
as untracked (only the new `.c`).

**F3 (thinker slots age / free) — NOT RESOLVED; the claimed fix is absent.**
- `git diff --name-only` does not include `render/particle.c` — the file is unmodified.
- `REN_PARTICLE_T_LIFETIME` is written only at spawn (`particle.c:302`) and read only
  at `:267,664,673`. There is no `-= dt` and no free-on-expiry for `pool->thinkers[]`.
- `Ren_ParticleThink` (`particle.c:306-390`) ages only the active `records[]` list
  (`O_SCALAR5`), never `thinkers[]`.
- No test ages thinker slots: `test_thinker_expiry` / `test_thinker_free_reuse`
  (`render_fx_selftest.c:327-369`) exercise `Ren_ParticleEmit` active records, not
  `Ren_ParticleSpawnThinker`.
- Consequence unchanged: `engine_particle_event` still spawns thinker kinds and
  discards the return; after 64 thinker spawns `thinkers[]` is permanently full and
  every later thinker spawn returns `REN_PARTICLE_ERR_EXHAUSTED`. F3 remains a live
  MEDIUM bug.

**F2 (no depth test) — not in the confirm set.** The lane comment still does not
disclose that ordering (not occlusion) decides coverage; F2 remains open by design.

**Checks.** `make -C src/engine/render/tests check` PASS — 105 / 2333 / 176 / 12, 0
failures; `engine_frame.o` + `engine_subsystems.o` rebuild clean under `-Wall -Wextra`;
engine relink OK; `make -C src/engine boundary` → "PAL boundary OK";
`check_engine_boundary.sh` → "BOUNDARY OK"; `./src/engine/tnp_engine --frames 3`
exit 0 ("SCRIPTS.RPC unavailable", as before).

**Particle verdict: FAIL** — F1 and F5 are resolved, but the F3 thinker-aging fix the
request asserts is not present in the tree (`particle.c` unmodified, no `T_LIFETIME`
decrement, no thinker-slot test).

---

## Re-check 2026-12-08 — particle F3 (thinker-slot aging)

Verifier: **deepseek-v4.1-flash high**. Read-only apart from this note; no Ghidra.

**F3 (thinker slots age / free) — RESOLVED.**
- `render/particle.c` is now modified (diff adds 13 lines): at the end of
  `Ren_ParticleThink` (`:388-400`) a loop walks all 64 `pool->thinkers[]` slots and does
  `lifetime -= dt` for every slot with `lifetime > 0` — the retail
  `FX_DrawParticleThinkers` thinker-branch aging. Free slots (`<= 0`) are skipped, which
  is behaviorally identical to retail's unconditional `-= dt` for the free-slot scan
  (which reuses any slot `<= 0`).
- Test: `render_fx_selftest.c:462-464` spawns effect `0xa` (lifetime 3.0), calls
  `Ren_ParticleThink(&g_pool, 10.0f)`, and asserts
  `Ren_ParticleThinkerActiveCount(&g_pool) == 0`. Those 3 lines are the only change to
  `render_fx_selftest.c`.
- Reclaim is kind-agnostic (it only reads the slot lifetime), so every finite-lifetime
  kind ages out, not just `0xa`. Out-of-tree probe linking `particle.c`: spawn
  `0xa/0xc/0xe/0x20/0x23` → 5 live; after 10 s → 0 live; refill all 64 slots with `0xa`
  → 64 live; after 10 s → 0 live. Exhaustion is resolved with full slot reuse.
- **No other slot leak:** the pool `records[]` free list still recycles through
  `Ren_ParticleThink` (unchanged), and the retail "reuse active head" emit path grows
  neither count nor leaks. The fix introduces no new leak.
- Residual (retail semantics, not a regression): the `FLT_MAX` thinker kinds
  (`0xb/0x29/0x2a`) never age out (`FLT_MAX - dt` rounds back to `FLT_MAX`), so 64
  simultaneous long-lived spawns of those kinds can still exhaust the array. This is the
  documented retail behaviour, not something the aging fix was meant to reclaim.

**Checks.** `make -C src/engine/render/tests check` PASS — 105 / **2334** / 176 / 12,
0 failures (the 2334 is the extra aging assertion; matches the claim). Engine:
`make -C src/engine` up to date and `tnp_engine` is newer than `particle.c`; boundary
"PAL boundary OK" + `check_engine_boundary.sh` "BOUNDARY OK"; headless
`./src/engine/tnp_engine --frames 3` exit 0 (3 frames).

**Particle verdict: PASS.**
