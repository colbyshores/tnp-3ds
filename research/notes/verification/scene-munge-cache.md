# Scene baked-surface cache — adversarial audit

**Verifier:** `litellm/deepseek-v4.1-flash` (`variant: high`)
**Date:** 2026-12-04
**Subject:** new per-face baked-surface cache in `src/engine/scene/scene.c`
**Verdict:** **PASS WITH FINDINGS**

Scope read (narrow, read-only): `scene.c` cache block through end of `scene_try_munge`
(240–454), `scene_munge_cache_ensure` call (1490), `scene_try_munge` call site (1614–1622);
`scene.h` header comment (1–45); `renderer.md` §8/§9; `map.h` lightmap/dimmer fields;
`munge.c`/`munge.h`; `project.c` `Proj_DrawFace`; `span.h` `Ren_TextureInit`; `pal_mem.c`;
`engine_frame.c` timing. No edits outside this file; no git/Ghidra/Vault mutations.

## Findings

| ID | Sev | file:line | Claim | Evidence | Fix |
|----|-----|-----------|-------|----------|-----|
| F1 | MED (latent) | scene.c:299, 305–309 | cache is flushed when the map/colormap **identity** changes | `ensure` compares only `s_munge_map == map && s_munge_colormap == colormap`. Identity is the *address*. `Map_Free`+`Map_Load` (or `Tex_Shutdown`+`Tex_Init`) can make `calloc` return the same address for different content; `ensure` then early-returns, and `scene_try_munge` (403–415) serves old surfaces, with entry bounds from the old `faceCount`. Not reachable in the current single-load engine/tests, but it is the exact repeated-map/reload case the comment promises to handle. | Key on a monotonically incremented map-load generation and colormap-load generation (exported by map/tex lanes), not raw pointers; reset on teardown. |
| F2 | MED (latent) | scene.c:251–255, 400–430 | "face index + map identity is a complete key for these immutable inputs"; texture is immutable | Texture/mip0 content is **not** in the key. `scene_try_load`/`scene_build_mip0` reload mip0 every frame; safety rests entirely on the VPK copy being byte-identical each time (true today). A texture replacement, zone purge with different content, or the retail animated-texture scroll (`renderer.md` §9, `face->flags` bit0/1) would silently return a stale lit surface. The bake also depends on the colormap, which is keyed separately (correct) but makes "only lightmap and texture" inexact. | Include a texture content/version stamp in the cache key (or invalidate all entries whose `textureId` reloaded). |
| F3 | LOW | scene.c:299–309 | cache recovers from a failed allocation | `s_munge_map`/`s_munge_colormap` are committed *before* `PAL_Mem_Alloc`; if the entry array allocation fails, every later call for the same pair early-returns at 299 and never retries. Correctness is preserved (transient path), but the cache stays permanently disabled and `atexit` is never registered. | Commit keys only after a successful allocation, or null the keys on failure. |
| F4 | LOW | scene.c:333–338, 357–358 | entry bookkeeping invariant holds | When `idx` already has a surface, the entry is freed and `.surface=NULL`, but `.bytes`/`.w`/`.h` are left stale before the "too large on its own" `return 0` (357). Harmless today (that branch is unreachable: max surface `0x16900`=92,416 B << 96 MB; null entries are skipped everywhere), but the invariant `surface==NULL ⇒ bytes==0` is violated. | Zero `bytes`, `w`, `h` whenever an entry is cleared/released. |
| F5 | LOW | scene.c:284–293, 1490 | "Freed at exit so leak checkers stay clean" | True at exit (atexit → `scene_munge_cache_free`), but the cache is not flushed by `MAP_Shutdown`/`Tex_Shutdown`; up to 96 MB of surfaces plus the `faceCount` entry array stay resident after the map is freed until the next `scene_render` or process exit. A long-lived reload keeps a stale key and held memory. | Add `scene_munge_cache_flush()` and call it from map/tex teardown. |
| F6 | LOW | scene.h:14–17 | header scope note: "Lightmaps, dimmers, translucency ... are later slices" | Stale: `scene_try_munge` now decodes and applies per-face lightmaps. Dimmers/texture animation remain unimplemented, so the sentence is half-wrong rather than harmless context. | Update to "dimmers, translucency, texture animation are later slices". |
| F7 | INFO | scene.c:242 | `Munge_Bake` was "89% of a live frame ... (callgrind)" | Not re-measured here. Timing corroborates a very large bake cost (cold ~416 ms → warm ~24 ms), not the 89% share. | Attribute as a historical callgrind number or re-measure. |
| F8 | INFO | scene.c:243–244 | bake "depends only on that face's lightmap and texture, both immutable after Map_Load" | Omits the colormap (separately keyed) and assumes texture immutability although mip0 is reloaded per frame. Retail `MungeTexture` also folds in dimmer intensity and per-face jitter (`renderer.md` §8); this port's `Munge_Bake` does not, so a one-shot cache would silently freeze those effects if they are later added. | Narrow the claim; note the animation dependency explicitly. |
| F9 | INFO | scene.c:341–356 | LRU eviction is cheap | Each eviction scans all `faceCount` entries; a camera move inserting ~5k new faces against ~10.5k entries is ~5×10⁷ comparisons per transition. Acceptable, but unmeasured and O(n) per victim. | Keep a victim index/heap if transitions ever show up in profiles. |

## Verified

- **Ownership (A):** the 0/1/2 contract is honoured. `scene_try_munge` returns 2 only after `scene_munge_cache_put` succeeded (439); every miss/failure path returns 1 with a live `surface` or 0 with everything freed (419–444). The caller frees **only** on `munged == 1` (`PAL_Mem_Free(lit)`, 1621) and draws cached (2) surfaces without freeing. No cached surface (2) is freed by the caller; no transient (1) leaks.
- **Double free (A):** impossible. The new `surface` is allocated while all cache entries are still live (421), so it cannot alias a victim; `put` frees only the old `idx` slot and victims, and excludes `idx` from eviction (`scan == idx`, 343). `scene_munge_cache_free` frees only non-NULL surfaces and the entry array once.
- **Bounds (C):** `idx` is guarded by `face >= map->faces && face < map->faces + map->faceCount` (403) and `idx < s_munge_count` (330); the entry array is sized from the same `faceCount` (306).
- **Overflow (C):** `su,sv` are `uint16` → `need = su*sv ≤ ~4.29e9`, fits `size_t` on the 64-bit target; `w*h` is capped at `MUNGE_MAX_SURFACE_TEXELS = 0x16900` by `Munge_SurfaceDims` (munge.c:37), so `bytes`/allocation arithmetic cannot overflow. `bytes` equals the `w*h` allocation (421,438).
- **Eviction termination / budget (C):** the while loop evicts strictly-oldest and breaks when nothing is evictable (349–350); the 96 MB budget is enforced before insert (346–359); the "too large alone" path returns 0 and the caller keeps ownership.
- **Accounting (C):** `s_munge_bytes` is decremented on overwrite (334) and eviction (352), incremented on insert (365), and zeroed with the array in `cache_free` (283–290).
- **Cache actually avoids the bake (E):** a hit returns at 405–415 *before* `Map_LightmapDecode`/`Munge_Bake`; warm frames re-load mip0 but do not bake. Observed below.
- **Cached surface is not mutated (E):** `Munge_Bake` is a pure function over caller buffers (munge.c:45–100); `Ren_TextureInit` only stores the `const uint8_t *pixels` (span.h:86–88); `Proj_DrawFace` takes `const Ren_Texture *` and reads `tex->pixels`. A cache hit therefore returns the same bytes a fresh bake would.
- **atexit (D):** `PAL_Mem_Alloc/Free` are `calloc/free` (pal_mem.c), so the atexit free is safe even after `PAL_Shutdown`.
- **Smoke/lifecycle:** `make -C src/engine` clean; engine run below (3 frames, 5266 faces/textured, 0 fallback); `scene_entity_realtest` ran its scene pass 3× and reported `PASSED: 64 checks, 0 failures` (repeated warm draws, no crash).

## Reproduction / measured

```
$ make -C src/engine            # nothing to rebuild
$ ./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames 3
scene: collected=6285 opaque=6062 drawn=5266 textured=5266 lit=4645 fallback=0 sprites=3
frame 2 t_ms=416 ft_ms=416 faces 0/5266 spans 0 munge 0
frame 3 t_ms=441 ft_ms=24  faces 0/5266 spans 0 munge 0
```

`fr.frame_time` is sampled at frame entry (`engine_frame.c:296`), so the printed line lags one
frame: printed **frame 2 = 416 ms** is frame 1's cold bake, printed **frame 3 = 24 ms** is the warm
render. Requested ft_ms frames 2/3 = **416 / 24**; drawn faces = **5266**. `faces 0/...` shows
visited is not counted; `munge 0` is always 0 (`engine_frame.c:132` says the counter is not wired),
so the timing, not the stat, is the cache evidence.

## Not verified

- Eviction / >96 MB working set and the "too large on its own" branch were not exercised (spawn view fits once, needs no eviction).
- No ASan/UBSan run of this cache (no `scene_entity_realtest-asan` binary present; rebuilding not done within budget). Memory reasoning above is static + smoke.
- No pixel-diff of a cached surface vs an independently re-baked surface (argued from `Munge_Bake` purity, not measured).
- No unit/integration test targets the cache: `src/engine/scene/tests` has no `test` target and neither harness inspects cache state; the map/colormap same-address reload paths are untested.
- The 89% callgrind attribution (F7) was not re-measured.

## Overstated comments (F)

- `scene.c:251–255` — "complete key for these immutable inputs": texture content is not in the key and mip0 is reloaded per frame (F2).
- `scene.c:299` / ":255" — "map or colormap **identity** changes": address equality, not content/generation (F1).
- `scene.c:243–244` — "depends only on that face's lightmap and texture, both immutable": omits colormap and the dimmer/jitter inputs of the retail bake (F8).
- `scene.c:242` — "89% of a live frame ... (callgrind)": unverified historical figure (F7).
- `scene.h:14–17` — "Lightmaps, dimmers ... are later slices": lightmaps are already applied (F6).
- `scene.c:284` — "Freed at exit so leak checkers stay clean": true at exit, but 96 MB is retained across map/texture teardown (F5).

## Cache fixes verification

**Re-audited:** 2026-12-04, `litellm/deepseek-v4.1-flash` high. Read: cache block 240–516,
`ensure` call 1562, `put` caller 507, `scene.h` scope note 14–20 and `Scene_FlushMungeCache`
decl 155–161. One appended section only.

| Finding | Status | Evidence |
|---|---|---|
| F1 map/colormap signature | **PARTIAL** | Implemented at 331–389, but `scene_cmap_signature` (351–359) hashes **768** bytes of the **16,384-byte** colormap and mislabels them "256 RGB triples (pal.h contract)"; the bake reads rows 0–63. Rows 3–63 are not in the key. Map side is a ~64-face sample (see N2). |
| F2 textureId key | **PASS** | `textureId` stored (434) and checked on hit (476–477); mismatch falls through to rebake; comment 258–262 narrows determinism and names animated-texture scroll as a future key input. |
| F3 OOM retry | **PASS** | Keys committed only after the entry allocation succeeds (377–387); on failure keys stay NULL and the early-return guard `(s_munge_entries != NULL || ...)` (371) forces a retry. |
| F4 entry clearing | **PASS** | `scene_munge_entry_clear` zeroes surface/w/h/bytes/textureId/stamp (292–299), called on init (382), overwrite (407), eviction (425); the "too large alone" return at 427 is now after the idx slot was cleared. |
| F5 flush function | **PASS** (wiring pending) | `Scene_FlushMungeCache` (313–316) frees and nulls keys/sigs; idempotent; atexit still registers once and is safe to run after a manual flush. Engine teardown wiring is explicitly out of scope per the task. |
| F6 scene.h note | **PASS** | 17–19 now says lightmaps are decoded/baked and lists dimmers/translucency/texture animation as later. |
| F7 89% attribution | **PASS** | Comment 241–244 attributes it to a callgrind pass and adds the reproducible 416/24 ms figure. Not re-measured here. |
| F8 determinism wording | **PASS** | 244–246 names lightmap + texture pixels + colormap; 258–262 discloses the same-textureId pixel-change hole. |

### New findings

| ID | Sev | file:line | Claim | Evidence | Fix |
|----|-----|-----------|-------|----------|-----|
| N1 | MED | scene.c:351–359 | colormap content changes flush the cache | Hashes only `colormap[0..767]` = 3 of the 64 rows the bake indexes (`Tex_Colormap` is `TEX_COLORMAP_BYTES` = 16,384, tex.h:99–102); the "palette RGB triples" comment confuses the 768-byte palette with the colormap. A colormap swap that keeps the brightest 3 rows serves stale surfaces. | Hash all `TEX_COLORMAP_BYTES`, or sample every row; hash `Tex_Palette()` separately only if palette changes must also invalidate. |
| N2 | LOW | scene.c:331–348 | "a map reloaded at the same address with different content changes at least one sampled field" | Sample is `step = faceCount/64 + 1` (~64 of 10,539 faces) over only `textureId`/light dims/`lightmap` **pointer**. A reload differing only in unsampled faces, or in lightmap payload behind a reused pointer, is missed; a hit then returns the old `w/h` for a changed face. It is a probabilistic guard, not the stated guarantee. | Hash every face (10.5k×3 hashes/frame is cheap) or key on a loader generation counter; otherwise reword to "heuristic sample". |
| N3 | INFO | scene.c:331–367 | signature cost | ~64 face probes + 768 byte hashes per render; warm frame remained 24 ms, no measurable regression. | — |

### Fix-verification run

```
$ make -C src/engine        # binary already newer than scene.c (13:39 vs 13:37)
frame 2 t_ms=443 ft_ms=443 faces 0/5266 spans 0 munge 0
frame 3 t_ms=468 ft_ms=24  faces 0/5266 spans 0 munge 0
scene: collected=6285 opaque=6062 drawn=5266 textured=5266 lit=4645 fallback=0 sprites=3
$ make -f Makefile realtest  # rebuilds against the fixed scene.c
PASSED: 64 checks, 0 failures
```

`ft_ms` is again the one-frame-lag statistic (`engine_frame.c:296`): printed frame 2 = 443 ms is
frame 1's cold bake, printed frame 3 = 24 ms is the warm render. Requested frames 2/3 =
**443 / 24**; drawn faces **5266** (lit 4645, fallback 0, 0/visited uncounted, `munge 0` unwired).

### Not verified (this pass)

- No test exercises the signature same-address reload path or a partial colormap swap (N1/N2 are static).
- Eviction/`>96 MB`, ASan/UBSan, and pixel-diff still not exercised (unchanged from the first section).
- Teardown wiring for `Scene_FlushMungeCache` is not applied (per instruction); the function itself was checked.

**Cache-fixes verdict: PASS WITH FINDINGS** — F2–F8 fixes are correct and introduce no ownership,
bounds, accounting or clearing regressions; F1 is incomplete (N1 MED: colormap under-hashed,
N2 LOW: map sample is probabilistic).

## N1/N2 fixes

**Re-audited:** 2026-12-04, `litellm/deepseek-v4.1-flash` high. Read only `scene_map_signature` /
`scene_cmap_signature` and their comments (scene.c:326–368), the `ensure` call (1562), and
`tex.h` (`TEX_COLORMAP_BYTES`/`Tex_ColormapSize`). One appended section only.

| Finding | Status | Evidence |
|---|---|---|
| N1 cmap signature | **PASS** | `scene_cmap_signature` (350–360) now hashes `i < Tex_ColormapSize()` = `TEX_COLORMAP_BYTES` 16,384 (`tex.h:102`), comment reads "all 64x256 colormap bytes"; the palette confusion is gone. |
| N2 map signature | **PASS** | `scene_map_signature` (331–348) loops `i < map->faceCount` with no step; hashes every face's `textureId`, packed light dims and `lightmap`; comment no longer claims a sample. |
| New cost/correctness | **PARTIAL** | No new *correctness* defect; cost claim is wrong (see N4). Warm frame unchanged at 24 ms. |

### Residual / new

| ID | Sev | file:line | Issue | Fix |
|----|-----|-----------|-------|-----|
| N4 | LOW | scene.c:328–330, 364–367 | Comment says the signature "runs only when the map or colormap changes", but `ensure` computes **both** signatures unconditionally at 364–367 before the early-return, and `ensure` is called every `scene_render` (1562). So the full-face hash (10,539 faces × 3 FNV) plus 16,384 colormap bytes runs **every frame** — ~48k hash ops/frame. With a content signature this is unavoidable (it is how a same-address reload is detected); measured warm time is still 24 ms, so negligible, but the comment/design claim is false. | Either correct the comment ("recomputed each render, O(faces)") or move invalidation to loader-provided generation counters so the hash truly runs only on change. |
| N2b | INFO | scene.c:345 | Residual: `lightmap` is hashed as a **pointer**, not its payload; a same-address reload reusing the lightmap allocation with changed texels is still missed, so "cannot miss a single changed face" is slightly overbroad. Unreachable in the mounted-pack engine. | Hash the decoded lightmap or a loader generation stamp, or reword. |

### Run

```
$ make -C src/engine   # binary already newer than scene.c
frame 2 t_ms=437 ft_ms=437 faces 0/5266 ...
frame 3 t_ms=462 ft_ms=24  faces 0/5266 ...
scene: drawn=5266 textured=5266 lit=4645 fallback=0 sprites=3
```

`ft_ms` remains one-frame-lagged: printed frame 2 = 437 ms (frame 1 cold bake), printed frame 3 =
24 ms (warm render). Requested frames 2/3 = **437 / 24**; faces **0/5266**, drawn 5266.

**N1/N2 verdict: PASS** — both findings fixed as specified; one LOW comment/cost inaccuracy (N4)
and one INFO residual (N2b). No material performance regression.
