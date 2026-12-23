# Frame-time verification (adversarial)

Reviewer: `litellm/deepseek-v4.1-flash` (variant `high`)

Mode: adversarial source/evidence review. No source file was edited. Exactly one
artifact was written, this report. The test objects emitted by two aborted `make
check` attempts were deleted; the selftests themselves did not link because this
checkout has no built `src/pal/libpal.a` or `src/asset/libasset.a`.

Evidence used: the subject sources plus `evidence/tnp_decompiled.c` (retail
addresses and line numbers below refer to the latter). Build target reviewed:
`src/pal/n3ds/Makefile` (N3DS software INDEX8 path, 64 KiB bake budget, 8 MiB
munge cache).

## Verdict

The claims are **not established** as written.

- Claim 1 is false for candidate-list completeness: the list is built only from
  already-solid actors and is keyed only by pool cursor/live count. Actors that
  become solid after the build are absent, and a same-cursor/live slot reuse is
  not detected. The cell-test equivalence itself checks out by inspection.
- Claim 2's far-limit proof is structurally sound in isolation (it requires a
  complete coverage buffer and all drawn depths before the guessed far plane),
  but the coverage/far bookkeeping it depends on is broken when a row's open
  interval list is full (`Proj_CoverTake` discards a live tail and still counts
  it as filled).
- Claim 3 has no counterexample in the current scene walk: the sprite path calls
  `scene_depth_need` for a superset of every rectangle it samples. It is not a
  general invariant of the public span APIs, which read `zbuf` without calling
  `zNeed`.
- Claim 4 is false at the threshold: `scene_face_mip` reconstructs depth via
  `1.0f / (1.0f / depth)`, so exact depths 250, 500 and 1000 round below the
  threshold and select the previous mip. Retail's D3D mip-distance doubling is
  also absent from this code path.
- Claim 5 is false: after the budget is spent the code still bakes (and caches)
  the coarsest mip for every uncached face, failed bakes consume budget, and the
  cache key omits moving-brush UV origins, so a moving polyobj reuses a stale
  surface.
- Claim 6 has UB/integer-width defects in the new edge/span helpers and the
  coverage interval representation.
- Claim 7 has several comments that overstate what the code does (details in
  the findings).

## Findings

Severity is impact on correctness / claim falsification, not exploitability.

### V-01 (High) — Moving lit brushes reuse a stale baked surface

**Files:** `src/engine/scene/scene.c:262-294`, `:589-603`, `:637-650`;
`src/engine/world/world_effects.c:386-389`.

**Evidence:** the cache entry stores only `surface`, `stamp`, `bytes`,
`textureId` (`scene.c:289-294`); lookup rejects only `surface == NULL` or a
changed `textureId` (`scene.c:598`). `scene_try_munge` bakes texture pixels
using `scene_tex_offset(face->uv[0], tex->width)` and
`scene_tex_offset(face->uv[1], tex->height)` (`scene.c:637-639`). A polyobj
transform changes `f->uv[0]` and `f->uv[1]`
(`world_effects.c:388-389`: `uBase - dot(org, rotated s)`), and
`WorldEffects_Tick` calls `poly_link` every frame. Nothing in
`world_effects.c` calls `Scene_FlushMungeCache` or marks a face dirty.

**Failing scenario:** a lit door/lift with a lightmap is viewed once and cached.
It then moves/rotates; `poly_transform` changes `uv[0]`/`uv[1]` and the room
geometry, but face index, mip and `textureId` are unchanged. `scene_cached_surface`
returns the old surface, whose texture stripe origin and light-cell alignment
correspond to the old brush origin. The door keeps the old texture registration
(world-fixed bands) instead of the texture glued to the brush. This persists
until the level/colormap is flushed or the textureId changes.

**Fix:** include all bake inputs in the entry key — at minimum `uv[0]`, `uv[1]`,
`lightWidth`, `lightHeight`, `lightmap` pointer (or a light/geometry generation
stamp), and face flags affecting the bake; or invalidate the four mip entries
for a polyobj face whenever `poly_transform`/`poly_texture` changes it. Add a
regression test that transforms a lit polyobj between two frames and checks the
second bake is not a cache hit.

### V-02 (High) — Bake budget is exceeded and failed bakes consume it

**Files:** `src/engine/scene/scene.c:579-670`, `:617-650`, `:2514-2525`.

**Evidence:** `scene_try_munge` adds `bytes` to `g_baked` before checking
allocation/decode/bake success or cache admission (`scene.c:631-634`). After
`g_baked >= g_bake_budget`, `scene_mip_now` returns the first cached mip at or
below `mip`, or `MUNGE_MIPS - 1` (=3) if none (`scene.c:664-669`). The caller
then sees no cache hit at mip 3 and still calls `scene_try_munge` at mip 3
(`scene.c:2523-2525`), which bakes and may cache that mip. `scene_try_munge`
never checks `g_baked` or the budget.

**Failing scenario:** budget 64 KiB, a room with many visible, not-yet-cached
faces. After the first 64 KiB of bakes, each remaining face calls
`scene_try_munge` at mip 3. A 200×200 light-cell face at mip 3 costs
`(199*2)^2 = 158,404` bytes, so several such faces bake well beyond the frame
budget. Likewise, a 256×512 texture that `Munge_Bake` refuses for staging size
(`munge.c:68-70`) still adds its attempted surface bytes to `g_baked`; that
failure can starve every later face in the frame into a coarser mip.

**Fix:** gate every bake (including the coarser fallback) on remaining budget:
if the budget is spent and no cached mip exists, draw the coarsest already
available or the raw fallback without calling `Munge_Bake`. Increment `g_baked`
only after a successful bake (or subtract on failure). If the coarsest surface
is intentionally baked, charge it and stop when it exhausts the budget.

### V-03 (High/Medium) — Mip threshold comparison is not retail-exact at 250/500/1000

**Files:** `src/engine/scene/scene.c:672-684`; `src/engine/render/project/project.c:361`, `:372`;
`src/engine/render/munge/munge.c:45-50`.

**Evidence:** retail `FUN_0048d890` computes `_DAT_00691590` as the minimum of
`pfVar9[2]` (view-space depth) and compares it directly with `vp_mipdist` /
`vp_mipdistwall`: `fVar1*4 < depth`, `fVar1+fVar1 <= depth`, `fVar1 <= depth`
(`evidence/tnp_decompiled.c:119905-119924`, depth assignment at `:120802-120805`).
The port stores `Ren_ScreenVert.w = 1.0f / poly[i].w` (`project.c:361,376`) and
then computes `Munge_MipForDepth(1.0f / near, ...)` (`scene.c:683`), where
`near = max(sv[i].w)`.

**Failing scenario:** a floor with exact view depth 250.0 at its nearest corner.
In float32, `1.0f/250.0f` is `0.004f`; `1.0f/0.004f` is `249.99998f`. Retail
sees depth 250.0 and selects mip 1 (`250 <= 250`). The port passes 249.99998 to
`Munge_MipForDepth`, where `250 <= 249.99998` is false, and selects mip 0.
The same round-trip undershoot occurs at 500.0 and 1000.0 (mip 2 and 3
thresholds). `160`, `320`, and `640` happen to round-trip exactly, which is why
the wall cases do not expose it.

**Fix:** preserve the clipped view-space depth (not its reciprocal) alongside
the screen vertex (e.g., add a depth field or have `Proj_Face` report minimum
depth), and run the retail comparisons on that value. If only `sv.w` is
available, the projection must use a representation that does not lose the
pre-reciprocal depth. Add threshold tests at 250, 500, 1000 and 160, 320, 640
using projected vertices, not just direct calls to `Munge_MipForDepth`.

### V-04 (High/Medium) — Full coverage list silently drops an open tail, then far accounting treats it as drawn

**Files:** `src/engine/render/project/project.c:449-456`, `:759-769`, `:610-636`.

**Evidence:** when a requested span `[x0,x1]` lies strictly inside an open
interval `[a,b]` and `c->n[y] == PROJ_COVER_SPANS`, the code cannot split the
interval. It executes `e = v[i].b; v[i].b = s - 1;` and returns `s..e` as
claimed (`project.c:454-456`). `draw_piece` clamps drawing to `g->hi` (the face
span), so the claimed pixels between the face's right edge and `v[i].b` are
never drawn; however `Proj_CoverTake` removed them from the open list and
`far_note(cov->far, ..., a, b, ...)` is called with the returned tail
(`project.c:765-768`), decrementing `far.open` and recording depth for pixels
that were not painted. The comment "never seen" is therefore false.

**Failing scenario:** a near face fragments a row into 48 open intervals (or
more; only 48 are representable). A later smaller face's row span sits strictly
inside one of those intervals. The right tail is removed from coverage without
being drawn, leaving background holes, and if the tile's `far.open` reaches
zero, `far.tile` records a bound for a hole. That can later let
`scene_depth_face` / `scene_box_hidden` reject a face behind the hole, and the
far-limit validation can see `cover.openRows == 0` while the framebuffer is
incomplete.

**Fix:** never discard a still-open tail. Options: grow/recycle the interval
list rather than a fixed 48-entry list; if full, draw only `[s,e]` and leave the
right tail open (accepting extra work), or merge adjacent intervals when
possible; do not call `far_note` for pixels outside the polygon. Add an
adversarial selftest that forces `PROJ_COVER_SPANS` fragments and checks every
pixel is painted exactly once and `far.open` equals the number of actually
painted pixels.

### V-05 (Medium/High) — Collision list is not a superset: actors turning solid are missed

**Files:** `src/engine/world/world_collide.c:532-558`, `:586-618`, `:621-624`,
`:1063-1168`; self-test workaround at `src/engine/world/tests/world_collide_selftest.c:1043-1074`.

**Evidence:** `lists_build` adds a non-polyobj actor only if it is
`ENTITY_FLAG_IN_USE` and `WC_F_SOLID` (`world_collide.c:599-615`), yet
`actor_in_way` reads the current flags at every use, including `WC_F_SOLID`
(`:535-545`). The comment at `:548-558` claims flags are re-read so the list
"only has to contain too many, never too few", but a currently non-solid actor
is not in the list at all. `lists_need` only checks `L.valid`, `L.world`,
`L.cursor`, `L.live` (`:621-624`).

**Failing scenario:** while a motion pass is held open (`WorldCollide_ListsKeep(1)`
or the repeated `motionFn` calls), mover A runs and builds the list while actor
B is non-solid. Before mover B's sweep, B is changed to `WC_F_SOLID` (and linked
if needed) without calling `WorldCollide_ListsDrop`. `lists_need` sees the same
pool cursor and live count, so it does not rebuild. `sweep`/`trace_vertical`
iterate only `L.actors`, which lacks B; A's collision misses B, unlike a full
scan. The shipped selftest only exercises the turned-solid case through
`preMotion`, which explicitly calls `WorldCollide_ListsDrop`
(`world_motion.c:257-259`), hiding this gap.

**Fix:** either include every in-use non-polyobj actor in the candidate list
(letting `actor_in_way` filter solid/grid-linked at use, so the list is truly a
superset), or maintain a pool generation/flag version that changes when
`Entity_SetFlags`/`OrFlags`/`AndFlags` runs and invalidate on it. Do not rely on
the caller calling `Drop` for every flag change.

### V-06 (Medium) — `lists_need` misses slot reuse when cursor and live count are unchanged

**Files:** `src/engine/world/world_collide.c:586-624`, `:628-633`;
`src/engine/world/world_motion.c:301-322`; `src/engine/entity/entity.c:518-549`, `:556-576`.

**Evidence:** the validity key is only `w`, `pool->cursor`, and
`pool->liveCount` (`:623-624`). `Entity_Destroy` decrements `liveCount`; a later
`Entity_Spawn` scans from `cursor` and can reuse a slot while restoring both
`liveCount` and `cursor` to the exact values captured in `L` (with a full/near
full pool: cursor `C`, destroy slot `C-1`, spawn scans past occupied slots and
takes `C-1`, then sets cursor to `(C-1)+1 = C`). `L.at`/`L.actor` retain the old
slot entry, and `lists_moved` only updates `L.x/L.y` if called.

**Failing scenario:** within a held pass, all slots are live, cursor is 4; slot
3 is destroyed and a new solid actor is spawned into slot 3. `L.cursor` stays 4
and `L.live` stays 512. `lists_need` does not rebuild; the new actor at slot 3
is swept at the old actor's cached `L.x/L.y` (or skipped if the old slot was not
in the list), so collisions use the wrong cell and ties/order can differ from a
full scan. This is the explicit "slot reused" case in claim 1.

**Fix:** add a pool generation/version incremented on every spawn/destroy (and
reuse) and key the list on it, not on cursor/live count; or compare slot
identity/generation per slot. Also ensure a reuse outside a pass invalidates.

### V-07 (Medium) — `L.crest` can be stale after a height increase

**Files:** `src/engine/world/world_collide.c:575-584`, `:1063-1168`.

**Evidence:** `lists_place` only raises `L.crest` (`:582-583`); it never lowers
it, and only runs for `L.at[slot] >= 0` via `lists_moved` (`:628-633`). `sweep`
and `trace_vertical` skip the entire actor loop when `above(m, L.crest)` is true
(`:1103`, `:1159`). If an actor grows taller in a kept pass without a
`lists_moved` call, `crest` remains at the old height. A new taller actor added
without a rebuild (V-06) also never updates it.

**Failing scenario:** actor B is 10 units tall when built; during a held pass B's
height becomes 100 (e.g., a beam collider or script-side resize), then a mover
whose swept mins are at z=50 runs. `above(m, L.crest)` uses the old crest (10),
returns true, and the mover ignores B entirely even though B's 100-unit body
occupies the sweep.

**Fix:** make crest invalidation conservative on the mutation path: recompute
from a pool generation, or don't use a monotonic crest unless every height write
calls `lists_moved` and `lists_place` is allowed to lower it. Rebuild when the
pool generation changes.

### V-08 (Medium) — Retail D3D mip-distance doubling is not implemented on this path

**Files:** `src/engine/render/munge/munge.c:45-50`; `src/engine/scene/scene.c:672-684`;
`evidence/tnp_decompiled.c:119905-119912`.

**Evidence:** retail does `if (DAT_00692720 != 0) fVar1 = fVar1 + fVar1;`
before the threshold comparisons (`:119910-119912`). `Munge_MipForDepth` has no
flag/doubling parameter, and `scene_face_mip` never applies one. On the N3DS
software path `DAT_00692720` is conceptually zero, so the current N3DS frame is
not affected; but the claim "equals retail 0x48d890 (… doubling)" is not true
of the helper as an API. At depth 600 with floor `vp_mipdist=250`, undoubled
retail-software gives mip 2 (`250+250 <= 600`), while the D3D retail formula
with `fVar1` doubled to 500 gives mip 1 (`500 <= 600` but `1000 <= 600` false).
Also, retail forces mip 0 when `_DAT_006b828c != 0`, a condition absent here.

**Fix:** document that this helper is software-path-only, or add an explicit
`d3d`/double flag and pass the renderer selector so the doubling rule can be
tested. If the port never supports D3D, change the claim/comment to say
"software path only" rather than "retail 0x48d890 exactly".

### V-09 (Medium) — Out-of-range / NaN casts in the new edge and far paths are UB

**Files:** `src/engine/render/project/project.c:44-53`, `:56-61`, `:755-762`,
`:797-798`; `src/engine/scene/scene.c:1152-1159`; `src/engine/scene/scene.c:1192-1200`.

**Evidence:** `proj_floor` does `(long long)x` for any value outside the
32-bit range (`:48-51`); `proj_round_i` calls it when `(u1-u0)*k` is huge
(`:89-97`). `proj_ceil_i(double)` casts directly to `int` (`:58`), and
`Proj_DrawFaceCovered` computes `sure0 = proj_ceil_i(xl + PROJ_FAR_EDGE)` from
the unclamped edge crossings before clamping to `ds->clipX0/X1` (`:730-738`,
`:761-762`). `Proj_FaceVisible` similarly uses `proj_ceil_i(xMin/xMax)`
(`:797-798`). `scene_ceil(float)` in `scene_depth_fill` also casts directly
(`scene.c:1152-1159`). A finite coordinate of `1e17` passes `proj_finite`
(`project.c:73-76`) and reaches these casts; `NaN` in `w/u/v` can reach
`proj_floor` via `proj_round_i`.

**Failing scenario:** call the public `Proj_DrawFaceCovered` with finite but
absurd vertices (e.g. `x=1e17`, `y=10`) or a face whose UV interpolation
produces a huge `u` with a tiny `w`. `sure0`/`bx0`/`proj_floor` perform
out-of-range float-to-integer conversions (C undefined behavior; on ARM these
can produce `INT_MIN`), which can make `far_note` index or skip incorrectly and
`grad_at`/`proj_round_i` feed garbage steps. The code comments promise
finite-but-absurd input is safe; it is only safe for `x/y` at clamping, not for
the helper casts.

**Fix:** saturate in double before any integer cast in `proj_floor`,
`proj_ceil_i`, `scene_ceil`, and `proj_round_i` (e.g. clamp to a bounded range
first, as `proj_chop` does). Clamp crossings to the draw-state clip rectangle
before computing `sure0/sure1`. Reject `w/u/v` non-finite values in
`Proj_DrawFaceCovered` just as `x/y` are rejected.

### V-10 (Medium/Low) — 32-bit index multiplication in the new span fast paths

**Files:** `src/engine/render/project/project.c:531-537`,
`src/engine/render/span.c:110-116`, `:186`.

**Evidence:** `src[(v >> 16) * stride + (u >> 16)]` and
`dst[x] = src[(b >> 16) * stride + (a >> 16)]` multiply two 32-bit unsigned
values before indexing. In `piece_setup`, width/height are capped at `0x4000`,
but `tex->stride` is only checked to be `>= width` and is not capped. In
`Ren_DrawTexturedSpan`, `width`/`height` are unbounded `int`s (only checked
positive), and the fast path permits `u/v` values up to the texture extent.

**Failing scenario:** a valid `Ren_Texture` with width 16,384 and stride
262,144, height 16,384 (or any texture whose `stride * height > 2^32`) causes
the fast-path multiply to wrap; the resulting index can point before or after
the intended row, producing wrong pixels or an out-of-bounds read. For the
project fast path, width is capped at 16,384, but stride can still be chosen
large enough to overflow `(v>>16)*stride`.

**Fix:** widen to `size_t` before multiplying in every index expression (and
use 64-bit for the row product in any overflow check). Add a test with a large
stride that takes the fast path, guarded by a sanitizer or canary allocation.

### V-11 (Low/Medium) — Coverage interval endpoints are 16-bit and rows are capped at 480

**Files:** `src/engine/render/project/project.h:155-159`; `src/engine/render/project/project.c:400-414`.

**Evidence:** `ProjCover` stores `int16_t` interval `a,b`, `first,last`, with
`PROJ_COVER_ROWS 480`. `Proj_CoverInit` writes `(int16_t)(width - 1)` without
checking width (`project.c:407-412`), and `Proj_DrawFaceCovered` treats rows
beyond `cov->rows` as having no coverage (`:708`). The N3DS frame is 320×200,
so this is outside today's build, but the public `Proj_CoverInit(width,height)`
accepts any dimensions and `Proj_FaceVisible` assumes `cov->rows` is valid.

**Failing scenario:** a 32,768-wide frame makes `width-1` truncate to a negative
`int16_t`; every row's open interval becomes invalid and faces are skipped or
drawn unclipped. A frame taller than 480 leaves rows 480+ untracked, so the
open-row count can reach zero while bottom rows are unpainted, letting the far
limit accept a truncated collection.

**Fix:** enforce supported dimensions in `Proj_CoverInit` (return error or use
`int32_t` bounds), or clamp/reject widths above `INT16_MAX` and heights above
`PROJ_COVER_ROWS`; make the far validation require `rows == height`.

### V-12 (Low) — `World_BoxVisible` cache is keyed only by eye, not by the full view

**Files:** `src/engine/render/world/world.c:198-207`, `:133-168`; docs at `src/engine/render/world/world.h:224-229`.

**Evidence:** the public contract says the answer is for "the view the last
`World_CollectFaces` was given" (`world.h:224-226`), but `World_BoxVisible`
only compares `eye->x/y/z` (`world.c:203-206`). `g_cull` also depends on
`forward`, `right`, `up`, `vpFov`, `aspect`, width and height
(`world.c:133-167`).

**Failing scenario:** collect once with eye E facing +X; then build a new view
with the same eye facing +Y and call `World_BoxVisible` (as a caller may, since
the API says it uses the view from collection). A box that is beside the old
view but in front of the new one is reported invisible (or vice versa), so a
polyobj brush can be skipped from rendering/collision merge under camera
rotation about the eye.

**Fix:** store the complete view key in `g_cull` (origin, basis, FOV, aspect,
dimensions) and return 1 unless all match, or require the caller to rebuild by
calling `World_CollectFaces` for the current view. Update the doc if only eye
equality is intended.

### V-13 (Low) — `world_face_count` and height cache keys overclaim their contents

**Files:** `src/engine/world/world_collide.c:485-511`, `:965-1029`.

**Evidence:** `world_face_count` caches `end` (the first polyobj face) keyed on
`map`, `map->polyobjs`, `map->faceCount`, `polyobjCount` (`:492-504`), but the
computed value also depends on each `polyobjs[i].startFace` and
`faceCount`. The comment says "everything it is made from is compared"
(`:485-487`). `heights_need` caches per-cell height spans keyed only on
`g`, `g->cells`, and `tried` (`:971`), not on `worldFaces` or the map
identity/counts. `WorldCollide_Reset` clears both on the engine's level path,
so the normal `Engine_SwapMap` flow is protected, but a synthetic map swap or
an in-place polyobj range edit without Reset leaves stale data.

**Failing scenario:** a test/tool reuses the same `Map` allocation and updates
a polyobj's `startFace` so world faces end earlier; `world_face_count` still
returns the old boundary and `heights_need` keeps the old spans. A world face
that is now a polyobj face can be treated as a world face (or vice versa), so
the z-height rejection and `f >= worldFaces` filter are wrong.

**Fix:** include a checksum/epoch of the polyobj descriptors (or all
`startFace`/`faceCount` values) in the cache key, and include
`worldFaces`/map identity in the height cache. At minimum correct the comment
to say Reset is required.

### V-14 (Low) — Span Z comments contradict the implemented test

**Files:** `src/engine/render/span.h:24-28`, `:104-107`;
`src/engine/render/span.c:75-83`; tests `src/engine/render/tests/render_selftest.c:218-271`.

**Evidence:** the header and `z_pass` comment state retail writes where
`zbuf < z` (strict reverse-Z), but `z_pass` returns `ds->z < ds->zbuf` (i.e.
`z < zbuf`) (`span.c:82`). The render selftest asserts `z=10` passes where
`zbuf=20`, consistent with `z < zbuf`, not with the comment. The caveat in
span.h says the port orientation differs, but the same paragraph still labels
the code "retail reverse-Z"; a reader following the comment will enable the
stage with the wrong orientation.

**Failing scenario:** a caller trusts `span.h` and writes a near value with
`zbuf` cleared to `0xFFFF`, expecting `zbuf < z` to pass; the actual
`z < zbuf` depends on the port's complement convention, and with a retail-like
Z value (larger=nearer) the test rejects every near pixel. This is a comment /
API-contract error, not a memory bug.

**Fix:** state one convention precisely — e.g. "port Z: smaller is nearer;
write iff `z < zbuf`; retail's software span writes `zbuf < z` and the port
stores the complement" — and remove the contradictory "Retail Z semantics"
wording from `z_pass`.

### V-15 (Low) — Public span drawers read `zbuf` without invoking `zNeed`

**Files:** `src/engine/render/span.h:118-123`; `src/engine/render/span.c:78-103`, `:122-223`;
only call sites `src/engine/render/sprite/sprite.c:611-624`.

**Evidence:** `Ren_DrawState.zNeed` is documented as the mechanism to make a
rectangle of `zbuf` valid before it is read/written (`span.h:118-122`).
`Ren_DrawSolidSpan` and `Ren_DrawTexturedSpan` call `z_pass`/`z_store` directly
(`span.c:98-101`, `:215-218`) and never call `ds->zNeed`. The only code that
calls `zNeed` in this tree is `spr_fill_convex` in the sprite path. In the
current scene, the opaque world path runs before `scene_depth_begin`, and the
sprite/actor/entity path goes through `spr_fill_convex`, so no current reader
was found that sees unfilled depth. But the public span API will read
uninitialized depth if used with a demand-filled `zbuf`.

**Failing scenario:** a caller sets up `ds.zbuf`, `zTest=1`, and
`ds.zNeed=scene_depth_need` (or any demand filler), then calls
`Ren_DrawSolidSpan` for a HUD/particle rectangle that was never asked for via
`zNeed`. `z_pass` reads whatever stale/zero bytes are in `zbuf`; with a clear
value of zero or stale previous-frame depth, the span is wrongly rejected or
accepted. The sprite test's "unasked depth is 0, so it loses its sprite"
pattern only covers the sprite helper, not these public drawers.

**Fix:** call `ds->zNeed(ds, x0, y, x1, y, z)` before the loop when `zbuf`,
`zTest`/`zWrite`, and `zNeed` are set, or document/enforce that `zNeed` is a
precondition for using the span drawers with demand depth. Add a span-level
test analogous to the sprite `test_depth_on_demand`.

## Claim-by-claim summary

1. **Gameplay unchanged (collision candidate lists):** not established. V-05
   (turned-solid actors absent), V-06 (slot reuse), V-07 (crest/height), V-13
   (cache keys). The `WorldCollide_CellTest(byFloor 0 vs 1)` interval test is
   equivalent to the floor test as written for finite/NaN inputs; the false
   part is list membership/order/ties, not the cell predicate itself. Ties are
   ascending-slot in both list and full-scan paths where the list contains the
   actor, so V-05/V-06/V-07 are the completeness breakers.
2. **Far limit and hidden-subtree skip never drop a visible face:** the
   far-plane proof in `scene_world_pass` is conservative *given* truthful
   `ProjFar` data and complete coverage. V-04 breaks that premise by claiming
   undrawn tails as filled (and can mark a tile complete for a hole). No
   separate counterexample was found for camera cuts, level change, first
   frame, or zero faces; those are additionally guarded by the retry with
   `far=0` at `scene.c:2689-2691`. Brush ordering relative to the BSP merge was
   inspected and the non-brush world-index alignment is plausible, but not
   exhaustively verified.
3. **Depth on demand:** no counterexample in the current scene path. The sprite
   path requests a conservative superset rectangle and marks/fills whole
   blocks before sampling (`sprite.c:611-624`, `scene.c:1366-1404`). V-15 is a
   public-span-API caveat, not a demonstrated scene failure.
4. **Mip selection equals retail 0x48d890:** false as an exact claim. V-03 is a
   concrete reciprocal-rounding mismatch at 250/500/1000; V-08 is missing
   D3D doubling (and cshift mip-0 gate). The threshold inequalities, wall flag
   `0x4000`, constants 250/160, liquid mip 0, and min-view-depth units were
   otherwise checked against the decomp and match on the software path.
5. **Bake budget/cache/memory/starvation:** false. V-01 stale moving-brush
  surfaces; V-02 budget overrun and failed-bake charging; V-13 documents a
  related key-completeness overclaim. Cache eviction/purge itself is allocation-safe in the
   reviewed path (`scene_munge_cache_trim` frees and clears entries; texture
   pixels are not zone-allocated during a bake), but stale-key correctness and
   budget enforcement are not.
6. **Memory safety, integer overflow, NaN in new span/edge code:** defects in
   V-04 (tail accounting), V-09 (out-of-range casts/UB), V-10 (32-bit index
   multiply), V-11 (16-bit coverage bounds/480-row cap). No buffer overflow was
   found in the normal N3DS-size path, but the public inputs are not safe as
   documented.
7. **Comments claiming exactness:** contradicted by V-01 (cache inputs),
   V-02 ("coarsest costs next to nothing" still bakes), V-04 ("never seen"
   tail is removed from coverage), V-05 ("only too many, never too few"),
   V-08 (retail equality without doubling), V-12 (World_BoxVisible "view"),
   V-14 (Z `<` direction).

## What I did NOT verify

- Did not build or run the selftests or any real map: `src/pal/libpal.a` and
  `src/asset/libasset.a` are absent from this checkout. The two aborted
  `make check` invocations compiled only `project.o`/`span.o`/`fb.o` and
  `munge.o`, which were removed; no test outcome is claimed.
- Did not run on N3DS hardware, Citra, or a real framebuffer; no pixel-level or
  timing measurement was made. `pal_n3ds.c present()` and the Makefile budgets
  were inspected for obvious overflow and appeared bounded for 320×200→400×240
  (`present` row map stays within `sh*sw`; budget macros reach the compiler),
  but no hardware test was run.
- Did not enumerate the 23 shipped maps to measure whether a coverage row can
  actually exceed 48 intervals (V-04), whether a moving brush has a lightmap and
  is visibly affected (V-01), or to observe exact-threshold depths (V-03).
- Did not verify BSP/brush merge ordering on real data, nor compare rendered
  frames with retail; hidden-subtree/camera-cut behavior on real geometry is
  therefore only reasoned from the containment proof.
- Did not test texture purge under zone pressure during a live bake, cache
  behavior at the 8 MiB N3DS budget, or long-session cache stamp wrap.
- Did not verify dynamic dimmer/light changes (the cache key may also be stale
  there), palette/colormap swaps mid-frame, or the D3D renderer path (not used
  by the N3DS build).
- Did not prove that every malformed map/NaN vertex path is safe; V-09 is based
  on the documented finite-but-absurd input policy and direct code inspection,
  not a fuzz run.

## Resolution

By the author of the code under review (Claude), against the shipped maps. "Synthetic" = the
defect is real, but no shipped map, demo or script run reached it. Every new test named below was
run against the old code (or, where the interface changed, the old expressions in the new code) and
fails there, except those of V-11 (the old function had no result to check) and V-12 (refuted).

| ID | Verdict | Evidence | What was done | Regression test |
|---|---|---|---|---|
| V-01 | Real, but the other way round | All brushes of all 23 maps were swung 12 units and half of them turned, comparing cached with fresh surfaces at every use: about 7,300 mismatches. The CACHED one was right. `uv[0]`, `uv[1]` are the texture's offset at the surface origin, which moves with the brush; retail 0x484c00 does not touch them; `poly_transform` did. So whatever was baked after a move (first sight, another mip, eviction), and every unlit face, had its texture shifted | `poly_transform` leaves `uv[0]`, `uv[1]` alone. Mismatches now 0 over all maps; the cache key stays. Adding the offsets to the key, as proposed, would have made the shift permanent | `prims_motion_selftest`: "texture stays glued after a turn" (the old checks asserted the shift) |
| V-02 | Partly | No bake was refused on any map in 300 scripted frames each. Mip-3 bakes past the budget: at most 33,376 texels (97 faces, first frame). The real overrun was single large surfaces, up to 200,000 texels, started when the budget was nearly spent | Charged only after a successful bake; a surface that does not fit waits, unless it is the first of the frame. The coarsest mip may still go over: a face must show something. Comment says so | measured, no unit test |
| V-03 | Real | 250, 500, 1000 as stated. No difference in 736 compared pictures | `Proj_NearestDepth()` gives the view depth itself | `project_selftest` test_nearest_depth |
| V-04 | Real, synthetic | Most intervals in one row over 23 maps (900 frames each) and DEMO1 to 3: 10 of 48 | A row holds (width + 1) / 2 intervals, the most there can be, so nothing is ever dropped | test_slats: 150 slats, picture and `far.open` checked |
| V-05 | Real, synthetic | Test fails on the old code | Lists are keyed on `Entity_roleChanges` (entity.h), which every setter raises when an actor comes, goes, turns solid or becomes a brush. A list of all actors, the other proposal, cost 3 ms per frame on COMPANY; this costs nothing measurable | `world_collide_selftest` "turned solid" |
| V-06 | Real, synthetic | same | same | "a slot was reused" (same cursor and live count) |
| V-07 | Real, synthetic | same | A new height raises the same counter. Positions remain the caller's duty (`WorldCollide_ListsMoved`), as documented; `-DWC_CHECK_LISTS` runs on 5 maps found none missing | "an actor grew taller" |
| V-08 | Comment | No D3D path is ported | munge.c says which two rules are left out | - |
| V-09 | Real, synthetic | Not only undefined: a face at 1e9 was drawn wrong on x86 | `proj_floor`, `proj_ceil_i`, `proj_chop` saturate, NaN included; a vertex with a non-finite 1/w is refused. `scene_ceil` only sees corners clamped to the frame: comment | test_absurd (also under ASan/UBSan) |
| V-10 | Real, synthetic | Wrong pixel with a 5 GB texture reserved but not filled | `size_t` products in span.c; project.c takes its short loop only when stride * height fits 32 bits | test_large_stride |
| V-11 | Real, synthetic | The frame is always 320x200 | `Proj_CoverInit` refuses a frame it has no room for and the scene then reports an error | test_slats |
| V-12 | Refuted, comment | The box test uses the planes of the last collection, and the scene collects right before it asks. A turn on the spot is followed | world.h no longer says the view is ignored | `world_selftest` test_box_visible |
| V-13 | Half | The heights were kept although the split of world and polyobj faces had changed (reachable without a reset only from a test) | Heights are keyed on map and split; the comment on the face count names the reset it needs | "an actor lands on what has become a world face" |
| V-14 | Comment | - | span.h states one convention: the port keeps the complement, smaller is nearer | - |
| V-15 | Real, synthetic | No span drawer runs with a demand-filled buffer today | Both ask for their row first | `render_selftest` test_z_on_demand |

Whole-engine checks afterwards: 736 pictures on 23 maps equal except 21 on CATHEDRA, COMPANY,
GENERATE and PROVING, all of them due to V-01 (they vanish with that one change reverted); the state
of every actor over the fight, door and use scripts byte for byte equal; 5 maps under ASan/UBSan
without a report. Not run: real hardware.

COMPANY re-measured with these fixes and nothing else changed (Azahar, Old 3DS, ms per frame):
idle 41.7 before, 42.1 after; the scripted fight 44.2 before, 44.5 after.
