# Verification — render surface mapping (adversarial audit)

- **Model:** `litellm/deepseek-v4.1-flash`, variant **high**
- **Scope:** `src/engine/render/project/project.c`, `src/engine/render/munge/munge.c`,
  `src/engine/tex/tex.c` (`Tex_PresentPalette`), `src/engine/scene/scene.c`
- **Evidence read:** `evidence/tnp_decompiled.c` (`MungeTexture` @ 004a05e0,
  `R_TransformPoly` @ 0048f250, clipping @ 0048fc10 / 0048f9c0, span setup @
  00499780 and sibling drawers, palette rebuild @ 00482350), plus adjacent
  callers/callees in the same file and the port headers/notes.

## Verdict

**Partially falsified.** The four claims are not all wrong, but none is safe to
quote without qualification:

1. **Claim 1 — mostly true, functionally falsified at the border.** Clipping
   really is done in view space against planes equivalent to screen edges
   `-0.5 .. dim-0.5`, `u/v` really are relative to surface origin
   `uv[2],uv[3],f50` (+0x48..+0x50), and spans really re-derive `u/z,v/z,1/z`
   each screen-aligned 16-pixel cell. However, clamping to `dim - 0.5` combined
   with the half-open span rule `ceil(xr-0.5)-1` makes the **last framebuffer
   column and row unreachable** (F1). There is also unguarded int32 overflow in
   the span start arithmetic (F2) and silent vertex loss in `clip_plane` for
   concave faces (F3).
2. **Claim 2 — partially true.** The guard is indeed
   `texH*(texW+16) > 0x16900` at mip 0, and it matches the decompiled
   `uVar13 * (0x10 + uVar9)`; the stored 7-bit sample is indeed used **without**
   doubling in both the port and `MungeTexture`; the code does sample 16-texel
   cell corners and bilinearly interpolates the colormap row in 8.8, with exact
   integer divisions. But the offset formula is **not unconditional** for the
   shipped garbage origins (F5), the guard is not a surface-size guard and the
   documented `MUNGE_MAX_SURFACE_TEXELS` cap is never enforced (F4), and the
   corner/bilinear behaviour is not visible in the provided decompilation (it
   is a property of the port, not of the shown evidence).
3. **Claim 3 — falsified on rounding, constants unverified.** The listed
   constants appear in the code, but `+0.5` is applied before the nonlinear
   contrast step and then `lrintf()` rounds again, producing a systematic
   `ceil`-like off-by-one (F6). The provided decompilation hides the x87
   arithmetic of `FUN_00482350` (only two `pow` calls and an ftol helper are
   visible), so the constant values themselves are not substantiated by
   `tnp_decompiled.c`.
4. **Claim 4 — texture-cache clause falsified.** `scene_offscreen()` is sound
   relative to the half-open rasteriser (zero-extent bbox cannot emit a span),
   and the unlit path does set `wrap=1`. But the persistent texture cache is
   keyed only on `Map*` identity + `textureCount`, with no content signature
   (F7); the munge cache hashes lightmap **pointers**, not pixels. A same-address
   reload with the same texture count can return old surfaces/textures. The
   normal engine map-swap path calls `Scene_FlushMungeCache()` in `MAP_Shutdown`,
   which masks the hole but does not make the cache itself safe. NaN/inf inputs
   also reach `Proj_FaceVisible()` before any finiteness guard (F8).

## Findings

| id | severity | file:line | evidence | fix |
|---|---|---|---|---|
| F1 | High | `src/engine/render/project/project.c:276-279`, `:441-442`, `:491-492` | Vertices are clamped to `width-0.5` / `height-0.5` (lines 277, 279), but row/column bounds are `ceil(max-0.5)-1`. For 320x240: `xr<=319.5 -> x1=ceil(319.0)-1=318`, `yMax<=239.5 -> yLast=ceil(239.0)-1=238`. Column 319 and row 239 can never be covered by any clipped face; full-screen geometry loses the right and bottom border. Numeric check below. | Either clip to `width`/`height` instead of `dim-0.5` before scan conversion, or make the max boundary inclusive (`floor(xr-0.5)` / allow centre equal to `xr`). Keep one convention consistently in clip planes, clamp and span bounds. |
| F2 | Medium | `src/engine/render/project/project.c:391-396`; also `src/engine/scene/scene.c:2148-2154` | `proj_chop(u0)` saturates to `INT32_MAX/MIN`, then `+ (int32_t)((uint32_t)iu * (uint32_t)(a-from))` is a signed int32 addition with no guard (UB on overflow); `scene.c:2153` adds `du`/`dv` to already-saturated `sv[].u/v` with signed overflow. Reachable with saturated `u` from garbage origins or steep spans (numeric example below). | Do the cell-start and wrap/clamp arithmetic in `int64_t`, clamp before the final cast, and make the offset add in `scene.c` saturating or 64-bit. |
| F3 | Low | `src/engine/render/project/project.c:107-111`, `:161-162`, `:237-244` | `clip_plane` checks `m < cap` and silently drops vertices once `cap=2*61=122` is reached. The comment in `project.h:89-91` assumes a convex polygon (one new vertex per plane); a concave <=61-vertex face can alternate in/out and add up to ~30 per plane, exceeding 122 across four planes. The function returns a plausible `m` with a truncated polygon rather than an error. | Return an overflow flag from `clip_plane` / reject the polygon if `m == cap` and an output was suppressed, or enlarge the buffers to the worst-case bound and document convex-only support. |
| F4 | Medium | `src/engine/render/munge/munge.c:27-35,61`; `src/engine/render/munge/munge.h:36,62,78`; `src/engine/scene/scene.c:575` | The only guard in `Munge_Bake` is `texH*(texW+16) > 0x16900`, which is a **staging-texture** bound, not an output-surface bound. `MUNGE_MAX_SURFACE_TEXELS` is defined and documented as a surface rejection, but never compared; `Munge_SurfaceDims` only rejects `su>256 || sv>256`. Example: `su=sv=256`, `texW=texH=16` passes the guard (`16*32=512`) yet allocates `4096*4096=16,777,216` bytes. | Enforce `outW*outH <= MUNGE_MAX_SURFACE_TEXELS` (or the intended bound) in `Munge_SurfaceDims`/`Munge_Bake`, and preserve the staging guard separately. |
| F5 | Medium | `src/engine/scene/scene.c:509-519` | Claimed formula `((int)(W*originU)+64000)%W` is not what runs for the shipped garbage origins: `origin*size` overflows to ±inf for `|origin|~5.8e32`, the `! (f > -1e9 && f < 1e9)` guard returns **0**. For in-range values the formula holds (example: W=256, origin=0.25 -> f=64, 64+64000=64064, `%256=64`; W=300, origin=0.1 -> 64030 `%300=130`). Also, for a moderate negative `f+64000` the port's signed remainder correction differs from the decompiled unsigned `(uint)%W` whenever `W` does not divide 2^32. | Document the guard as part of the contract; add a test pinning garbage origins to 0; decide whether the original's uint-wrap modulo is required for negative phases and implement it explicitly if so. |
| F6 | Medium | `src/engine/tex/tex.c:666-672` | `x` already includes `+0.5f` (rounding bias), is passed through `|x-128|` / contrast `powf`, and is then rounded again with `lrintf(x)`. With gamma=1, brightness=0.5, contrast=0.5 the code maps index 0 -> 1 and index 100 -> 101 (numeric check below), because `lrintf(x_true+0.5)` is effectively `ceil(x_true)` for non-integers. `lrintf` is also sensitive to the x87 rounding mode that the engine bracket changes to 24-bit/chop. | Apply the `+0.5` only once, after clipping and after all transforms, and convert with an explicit mode-independent formula (e.g. `(int)(v + 0.5)` on clamped positive values with truncation semantics matching the original ftol). Do not pass the rounding bias through the contrast curve. |
| F7 | Medium | `src/engine/scene/scene.c:343-345`, `:401-417`, `:554-563` | `scene_tex_cache_ensure` returns the old cache whenever `g_tex_cache_map == map && g_tex_cache_count == map->textureCount`; there is no map-content/texture-name generation, so a `Map_Free`/`Map_Load` pair that reuses the handle address and texture count returns stale `Tex*` (possibly freed zone memory). The munge cache is better but its signature hashes only `textureId`, lightmap dimensions and `lightmap` **pointer** (`:411-416`), not lightmap bytes or texture pixels. `MAP_Shutdown` does flush before `Map_Free`, so the stock engine swap is masked; direct `Scene_*` calls are not protected. | Key the texture cache on a map generation/content signature (at least map name + texture names/ids or a map hash), flush defensively on map pointer/content change, and hash lightmap contents (or a generation stamp set by any light mutation) for the munge cache. |
| F8 | Medium | `src/engine/scene/scene.c:525-563` (calls `proj_ceil/floor` at `project.c:43-52`); `scene.c:364-375` | `Proj_Face` can return non-finite vertices when world/basis floats overflow or a NaN vertex is present; `scene_offscreen()` passes them (NaN comparisons all false), then `Proj_FaceVisible()` calls `proj_ceil(yMin-0.5)` -> `(long long)NaN/inf` cast, UB, before `Proj_DrawFaceCovered`'s `proj_finite` rejection. | Reject non-finite `x/y` in `Proj_Face` before returning, or guard in `scene_offscreen`/`Proj_FaceVisible` with the same finiteness test. |
| F9 | Low | `src/engine/render/munge/munge.h:17-20,30,89-90`; `src/engine/render/munge/README.md:45-53,66-69`; `src/engine/render/munge/munge.c:37-43`; `src/engine/map/map.c:1784` | Active documentation and function comments say the bake reconstructs `light = stored << 1` and that `MINLIGHT` is 0, while the implementation returns `stored` unchanged and uses `MUNGE_MINLIGHT 0x20`. The implementation matches the shown decompile (`MungeTexture` clamps and uses the 7-bit value without doubling; `Munge_LightToRow` is `(255-v)>>2`), so the code is the evidence-consistent side. Also note `map.c:1784` halves **static** lightmap bytes when RLE-encoding, while `map-geometry.md` §8.1 says static maps are RLE-compressed raw and only dim lightmaps are halved — an adjacent evidence conflict not resolved here. | Update the header/README to the no-doubling behaviour (or reintroduce doubling if that is the intended replay), align the MINLIGHT documentation with 0x20, and re-check the static lightmap halving against loader evidence. |

## Hand-checked numeric examples

1. **View-space clip planes match the stated screen edges (320x240, vpFov=1.5,
   aspect=(240/320)*4/3=1):** `fx=fy=213.333`, `cx=159.5`, `cy=119.5`.
   Left plane `fx*rx+(cx+0.5)*w>=0` gives `x = cx - (cx+0.5) = -0.5`; right
   plane gives `x = cx + (width-0.5-cx) = 319.5`; top/bottom give `y=-0.5` and
   `y=239.5`. So the view-space plane coefficients are exact.
2. **The same 320x240 boundary loses the last column/row:** with `xl=-0.5`,
   `xr=319.5`, `x0=ceil(-1.0)=-1` (clamped to 0), `x1=ceil(319.0)-1=318`.
   With `ymin=-0.5`, `ymax=239.5`, `yFirst=-1` (clamped to 0),
   `yLast=ceil(239.0)-1=238`. Maximum `xr` after clamp is `319.5`, so
   `ceil(xr-0.5)-1` can never reach 319; the same holds for row 239.
3. **Perspective span interpolation:** take a row edge from `(x=0, u=0,
   w=1)` to `(x=16, u=16 texels=1048576, w=0.5)`. At `x=8`, interpolated
   `u*w=0.5*(1048576*0.5)=262144` and `w=0.75`; `u=262144/0.75=349525.33`
   fixed = **5.333 texels** (not the affine 8 texels). The code's
   `grad_at` computes `(u*w)/w` this way.
4. **Munge 16-texel corner / 8.8 bilinear arithmetic:** let
   `a=32<<8=8192`, `b=52<<8=13312`, `c=a`, `d=b`, `fy=8`.
   `left = 8192 + 0 = 8192`; `step = (13312 - 8192)/16 = 320` exactly.
   Since `(c-a)` and `(d-b)` are multiples of 256 and `fy/16` is an integer
   step after multiplying by 256, both divisions are exact; rows emitted are
   `32,33,34,35,37,...,50` for k=0..15 and the next cell starts at 52. No
   integer rounding loss in the 8.8 interpolation itself.
5. **Staging guard boundary cases:** `texW=256,texH=128 -> 128*(256+16)=34816`
   passes; `256,339 -> 92208` passes; `256,340 -> 92480 > 92416` rejects;
   `512,256 -> 135168` rejects. The old wrong `W*(W+H)` reading would reject
   `256x128` (`256*384=98304`), which the decompiled code does not.
6. **Texture offset:** W=256, originU=0.25 -> `f=64`, `(int)64+64000=64064`,
   `64064 % 256 = 64` (64000 is divisible by 256). W=300, originU=0.1 ->
   `f=30`, `64030 % 300 = 130`. W=300, originU=-0.1 -> `f=-30`, signed
   remainder `63970 % 300 = 70`, then `v>=0` so 70. For originU=5.8e32,
   `f=+inf`, the guard returns 0 instead of applying the formula.
7. **Palette double-rounding (gamma=1, brightness=0.5, contrast=0.5):**
   for i=0, true x before bias is `(0.5/255.5)*255 = 0.4990`;
   code computes `x=0.9990`, contrast is identity, `lrintf(0.9990)=1`
   (ideal palette mapping is 0). For i=100, `x_true=100.196`, code `x=100.696`,
   `lrintf=101` (ideal 100). i=255: `x=255.5` is clamped to 255 before
   `lrintf`, giving 255.
8. **Int32 overflow example:** with `u0` saturated to `0x7fffffff` and a
   positive `iu`, even `a-from=1` with `iu=1` produces `0x80000000`, outside
   `INT32_MAX`; the expression at `project.c:394` is signed overflow (UB),
   and `scene.c:2153` can do the same to `sv[].u`.

## What I did NOT verify

- **No Ghidra, binary, git, or network access.** All checks are against
  `evidence/tnp_decompiled.c`, the port sources, headers/READMEs, and hand
  arithmetic (plus in-memory Python arithmetic for the examples).
- **Palette constants are not verifiable from the provided decompile.**
  `FUN_00482350` calls `FUN_004af5c0` (pow) twice and `FUN_0043e510` (x87
  ftol/ROUND helper) per entry, but the x87 arithmetic and constants
  `1/255.5, 255, 0.5, 128, 160, 80` are hidden; I could not independently
  confirm them or the exact original clamp/rounding sequence.
- **Munge bilinear/corner sampling is not shown in `MungeTexture`.** The shown
  decompile RLE-decodes, clamps/row-converts, applies a row-delta transform,
  stages the texture, and calls `PTR_FUN_0051b4e8[mip](height-1)`. The per-mip
  blitters referenced by that table are not in `evidence/tnp_decompiled.c`, so
  the corner/bilinear claim is a port implementation claim, not a verified
  retail behaviour.
- **The 64000 offset constant is not visible in the shown decompile.** The
  ftol inputs for the x/y scroll offsets are lost (x87 stack), so the formula
  comes from `research/notes/analysis/textures.md`, not from the shown C.
- **Did not run the test suites, sanitizer builds, or render shipped maps.** I
  did not reproduce the claimed "two shipped faces hold garbage floats" or
  independently measure the `5.8e32` origin maximum; those are taken from the
  scene comment/prompt. No runtime confirmation of the stale-cache or NaN path
  was performed.
- **Did not audit unrelated `MungeTexture` behaviour:** dimmer/jitter passes
  (`face+0x68` / `face+0x6c`), dynamic light mask/stamp (`face+0x74/+0x78`),
  mip>0 staging, or the `flags & 3` padded path. Those are not part of the
  four claims.
- **Did not verify the original `DAT_006b61d0` minimum-light value**; the port
  uses `0x20` while the munge README/docs still say 0.

---

## Resolution (coordinator, 2026-12-22)

| Finding | Outcome |
|---|---|
| F1 (HIGH, last row and column never drawn) | Holds: the retail capture draws them, the port left index 0. Cause: pixel centres are at integer coordinates, the port sampled at +0.5. Fixed for the world; sprites follow |
| F2, F3, F4, F7, F8, F9 | Fixed or corrected in the same change (F3: capacity documented for convex faces) |
| F5 | The guard for the two garbage origins is a port decision, documented in `scene.c` |
| F6 (palette rounded twice) | Refuted: 0x482350 adds 0.5 and then rounds in 0x43e510 as well, and 154 of the port's 157 colours occur exactly in the retail capture |
