# Particle draw — adversarial verification

**Subject:** uncommitted `render/particle.h` / `render/particle.c` / `render/tests/render_fx_selftest.c`
**Reviewed by:** `litellm/deepseek-v4.1-flash` (variant: `high`)
**Date:** 2026-12-08
**Mode:** read-only. Ghidra not used. Evidence read from
`~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`, `decomp/functions.csv`,
`research/notes/names/renderer.csv`, `research/notes/analysis/projection.md`.
**Wrote:** this file only.

---

## Verdict: **PASS WITH FINDINGS**

The pinned projection is a faithful, numerically exact reproduction of the real
draw consumer. All claimed test totals reproduce. Two classes of finding:
(1) every new decomp line citation is **wrong** (stale ~4040-line offset), and the
function is mis-named `FX_DrawParticles` where the ledger says `R_DrawSprites`;
(2) the test suite does **not** exercise the clamp branches or the
degenerate-after-clamp cull, so those lines are untested and a wrong clamp bound
would pass.

No behavioural defect found: every arithmetic, gate, reject, clamp, vertex-count
and traversal decision matches the decompiled body.

---

## What was actually compared

The claims cite `FX_DrawParticles @ 0x48ca50, decomp 119284-119352`. The real
symbol is **`R_DrawSprites @ 0048ca50`** (`functions.csv`; `names/renderer.csv`
row 57, grade `G`), whose body is at **decomp 123606-123833** — not 119xxx.
The cited range 119284-119357 lands inside `R_SetupView` (119212-119260) and
`VID_ClearPaletteCache`; it contains no particle code. So the review re-derived
against the true body:

| Claim element | Retail (real line) | `particle.c` | Verdict |
|---|---|---|---|
| `d = pos - eye` | 123624 `VectorSubtract(fVar5,&DAT_006b8090,…)` | 460-462 | match |
| `(rx,ry,w)=dot(right/up/forward,d)` | 123625 `R_LoadTexVec` (rows, projection.md §1.1) | 465-467 | match |
| depth gate `w > 20` (strict, culls NaN/behind) | 123661 `if (20.0 < local_818)` | 470-475 `!(w>20)` | match |
| `invw = 1/w` | 123662 | 476 | match |
| `sx = rx*invw*fx + 0.5` | 123664 `… - -0.5` | 485 | match |
| `sy = 0.5 - ry*invw*fy` | 123665 | 486 | match |
| `fx=width/vpFov`, `fy=fx*aspect` | R_SetupView 119242/246 (projection.md §1.2) | 481-482 | match |
| size/blend class by effect byte | 123666-123689 | `Ren_ParticleRenderClass`, 416-443; called 490-493 | match (all 5 groups incl. default) |
| base `480 / 320 / width*0.25` | 123669/675/680/683/688 | 494-496 | match |
| `half = clamp((base*1.5)/w, 0.5, 4)` | 123691-123708 | 499-503 | match |
| box `sy±half`, `sx±half` | 123709-123712 | 505-508 | match |
| reject `top<cY-0.5 && -(cY-0.5)<bottom && left<cX-0.5 && -(cX-0.5)<right` | 123713-123714 | 512-517 | match (uses `centreX-0.5`, `centreY-0.5`) |
| clamp `±centre`, max side `-1` | 123715-123726 | 522-525 | match (uses `centreX`, `centreY` = width/2, height/2) |
| draw only when `top<bottom` after clamp | 123727 | 528-533 | match |
| `vertexCount = half>=2 ? 6 : 3` | 123732 | 539 | match |
| active-list order, no depth sort | 123655,123643 (+0x24 walk) | 553-570 (`activeHead`/`p_link` @0x24) | match |
| colour pick = seam (`R_SurfaceStyleColor` 0x48cfc0, palette `VID_PaletteRGB` 0x482920) | 123728-123731 | not reproduced; effect/sprite handed to raster seam | honest |
| rasteriser = seam (`FUN_004044c0` vtable fill, `R_DrawSpriteZSpans` 0x48d230) | 123820,123640 | `Ren_ParticleRasterFn` seam | honest |
| z value = `invw*_DAT_0051aa84 + _DAT_0051aa80` | 123740,123793 | `invDepth` exposed, globals not consumed | honest |

Note the reject uses `DAT_006b61e0/e4` = `height/2-0.5` / `width/2-0.5`, while
the clamp uses `_DAT_006b61f4` / `_DAT_006b6228` = `height/2` / `width/2`. The port
correctly distinguishes these because `Ren_View.centreX/centreY` are the *unshifted*
`width/2`,`height/2` (`view/view.c:77-78`) and it subtracts 0.5 only for the reject
(`particle.c:512-513`). This is the sharpest numeric detail in the slice and it is
right.

`Ren_View` basis is a genuine caller seam (`r3d.h`), the effect byte is `&0xff`
(matches the signed-char switch for all ids < 0x80, and the default else otherwise),
and no palette/RNG/global z is invented.

---

## Findings

### F1 — MEDIUM (evidence integrity): all new decomp citations are stale/wrong
`particle.h:95,102,104,105,108,111,112,113,114,381,387` and
`particle.c:470,510,519,527,538` cite decomp `119284-119357` / `119440`. Those
lines are `R_SetupView` / `VID_ClearPaletteCache`, not particle code. The true body
is `R_DrawSprites @ 0048ca50`, decomp `123606-123833` (gate 123661, sx/sy 123664-5,
class 123666-89, clamp 123691-708, reject 123713-4, clamp 123715-26, degenerate
123727, vertex 123732). The logic matches the real body; only the anchor is wrong.
Per the project's evidence-anchoring rule this must be corrected before the comment
is trusted as an audit trail. Also use the ledger name **`R_DrawSprites`**, not
`FX_DrawParticles` (`functions.csv` / `names/renderer.csv:57`), so the comment does
not propagate a non-ledger alias.

### F2 — MEDIUM (tests do not discriminate): clamp and degenerate branches are dead in tests
`particle.c:522-525` (the four clamp statements) and `particle.c:528-533`
(degenerate-after-clamp cull) are never reached by any test. Every passing case
projects the box near the screen centre (`test_project_centre` sx=sy=0.5;
`test_project_offaxis` sx≈213.8, sy≈-127.5; `test_drawview_no_overflow` sx=0.5),
and `half` is capped at 4, so `top<-centreY`, `centreY<=bottom`, `left<-centreX`,
`centreX<=right` never fire. A wrong clamp bound (e.g. `centreX-0.5` instead of
`centreX`, or a broken `-1`) or an inverted `top<bottom` would pass the suite.
Suggested discriminator: a particle with `sy` in roughly `(-237.5, -236)` (so
`top < -240`) and one near `+236` (so `centreY <= bottom`), plus the mirror for x.
The reject-vs-clamp 0.5 boundary is likewise untested.

### F3 — LOW (doc accuracy): cull-time `out` fill overstated
`particle.h:424-425` says on cull `out` is "still filled with the computed
cx/cy/depth/half/sizeClass/blend". For the depth-gate cull (`particle.c:472-475`)
it returns before computing cx/cy/half/class/blend; only `depth` (and `effect`) are
set, `invDepth` stays 0. Reject/degenerate culls do fill the later fields. Narrow
the sentence to the reject/degenerate paths.

### F4 — LOW (terminology): `0x48d230` is a sprite-span drawer, not a beam
`particle.h:80-83,131-134` call `R_DrawSpriteZSpans @ 0x48d230` the "software beam
drawer"/"beam". The address is correct (the software sprite-span path, taken when
`DAT_00692720==0`); the ledger's loose "sprite/beam pass" wording is the source.
`FUN_004044c0` is accurately the renderer-vtable fill (`(**(…+0x1c))(…)`,
decomp 3125-3132). Rename to "software sprite-span drawer" for precision.

### F5 — LOW (consistency): `vpFov==0` fallback differs from `project.c`
`particle.c:481` yields `fx=0` when `vpFov==0`; `project/project.c:211` falls back
to `1.5`. Both are defensive (retail divides by zero); not reachable in tests and
not a retail-equivalence bug, but the two render paths disagree on the degenerate
view. Pick one fallback or document why they differ.

### F6 — INFO (seam shape): `Ren_ParticleDraw` carries centred coords, not the centre
The raster callback receives centred `cx/cy/top/bottom/left/right` but not the view
centre; the consumer must translate by `view->centreX/centreY` itself. Documented in
`particle.h:399-401`, so acceptable, but a fixed-size raster sink that adds no
offset would draw at the origin. One extra sentence at the `Ren_ParticleRasterFn`
typedef would close it.

---

## Bounds / NULL / traversal

- `Ren_ParticleProject` rejects NULL `view`/`pos`/`out` with `REN_PARTICLE_ERR_ARG`
  (`particle.c:453-454`); `Ren_ParticleDrawView` rejects NULL pool/view
  (`particle.c:550-551`). NULL raster is a legal pure-count (`particle.c:565-567`).
- Walk is bounded by the finite active chain; callback count == active count, so a
  fixed sink cannot overflow. `test_drawview_no_overflow` (2048 records) and
  `test_drawview_order_and_bound` cover this and active-list ordering (no sort).
- `d.index`/`d.sprite` set only for visible records, after projection
  (`particle.c:563-564`); the walk reads `records[idx]` for `idx` from the pool's
  own links, so no out-of-range index is introduced by this slice.

---

## Test execution (real, this machine)

| Target | Result |
|---|---|
| `make -C src/engine/render/tests fxcheck` | **2330 checks, 0 failures** |
| `make -C src/engine/render/tests check` | render **105 / 0**, fx **2330 / 0** |
| `make -C src/engine boundary` | **PAL boundary OK** (engine objects only) |
| `./src/engine/tnp_engine --frames 3` | **rc=0**, headless (video hidden 320x200) |

These reproduce the brief's `2330/0`, `render 105/0`, boundary/headless claims
exactly. The engine binary was force-relinked against the edited `particle.c`; no
tracked content was modified by this audit (`git status` still shows only the three
in-scope source files).

---

## Bottom line

Implementation: correct and complete for the deterministic half of `R_DrawSprites`.
Fix F1 (wrong decomp anchors / wrong symbol name) and F2 (untested clamp) before
treating the note as pinned evidence; F3-F6 are polish.
