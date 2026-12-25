# Verification: fixes made after the two console reviews

Model: `deepseek-v4.1-flash` (`litellm/deepseek-v4.1-flash`)

Subject: the differences between `evidence/before-fixes.diff` and `evidence/change.diff`
(the only files whose patches differ are `src/engine/engine_script.c`,
`src/engine/gpu/gpu_scene.c`, `src/engine/gpu/tests/gpu_scene_selftest.c` and
`src/pal/n3ds/pal_n3ds.c`), read against the present sources.

Method: compared the two patches hunk by hunk; read the current functions with line numbers;
checked all callers of `Gpu_Static`/`Gpu_Join`/`Gpu_Face`/`Gpu_World`, `Tex_LiquidChip`/
`Tex_LiquidChipImage`, `poly_transform`, `PAL_Mem_Alloc`/`PAL_Gpu_TexturesBack`, and the
two GPU backends' draw paths for texture 0. Syntax/warning check only:
`cc -std=c11 -Wall -Wextra -Wno-unused-parameter -O2` on `gpu_scene.c` (compiled, no
warnings) and `engine_script.c` (`-fsyntax-only`, no warnings). No `TC/` assets are present,
so no runtime selftest was run.

## Findings

### F1 (residual, LOW, unverified on shipped data) — `corners_fit` does not check that the chip picture's size is the size the lasting corners were built for

- Where: `src/engine/gpu/gpu_scene.c:858-863` (`corners_fit`), used at `938-939` (opaque
  `world()` path) and `1182` (`Gpu_Face`); lasting corners are built once in
  `build_corners` (`468-485`), where `face_corners` uses `t->w`/`t->h` of the chip picture
  present at build time (`360-362`).
- What the fix gets right: the review's exact case (chip existed at build, later
  `face_texture` returns the base map texture because the chip picture could not be made)
  is now rejected: `t == &P->texture[f->textureId]` makes `corners_fit` false, so corners
  are rebuilt for the base texture's size. A face that falls back to `NULL` (base id 0)
  gets `t != &base` true, but both backends draw texture 0 with an 8x8/1x1 white texture
  (`pal_gpu_n3ds.c:212-216,688`, `pal_gpu.c:195-198,484`), so the UV difference is not
  visible; and a face whose chip was missing at build has `P->made = NOT_MADE`
  (`gpu_scene.c:480-482`), so it never takes the lasting path. The opaque `world()` path
  is covered by the same predicate.
- Concrete failing input (new for the `Gpu_Face` lasting path introduced by the two-core
  change, and pre-existing for `world()` from the old commit): a sequence liquid
  (`liquid.txt` entry containing `%`, `q->sequence == 1`) whose frame TEX files have
  different dimensions, e.g. frame 0 is 64x64 and frame 1 is 128x128. Map face with that
  liquid texture; first picture `seconds` selects frame 0, so `build_corners` creates chip
  `[entry][0]` (64x64) and sets `P->made[number] = textureId`; a later picture whose
  `seconds` selects frame 1 has `face_texture` return chip `[entry][1]` (128x128). Since
  `t` is not the base texture and `textureId == made`, `corners_fit` is true and the
  lasting UVs computed with `size = 64` are sampled against the 128x128 texture. For a
  see-through face this path was added by the two-core change (`Gpu_Face` lasting at
  `1176-1196`); the review's F1 asked for liquid size agreement, and this case is not
  covered.
- Evidence: `gpu_scene.c:282-291,310-347,353-410,468-485,858-863,938-949,1176-1196`;
  `liquid.c:225-260,331-379` (each sequence frame is a distinct TEX file; warped liquids
  always use frame 0). Whether any shipped `elec*`-style sequence has differently sized
  frames is unverified: no assets in tree.
- Severity: LOW (latent; needs heterogeneous frame sizes in liquid data).

### F2 (residual, LOW, unverified on shipped data) — `liquid_of()` still clamps liquid entries >= 64 to -1, so warped liquids beyond entry 63 get the sequence UV formula

- Where: `src/engine/gpu/gpu_scene.c:293-297` (`liquid_of`), `358` (`face_corners`
  `sequence = entry < 0 || P->now[entry].sequence`), `liquids_now` `282-291` only fills
  `P->now` for `P->wet[n]` (`LIQUIDS = 64`, `build` sets `wet` only for `<= LIQUIDS` at
  `733-736`).
- What the fix gets right: the review's F2 case (warped liquid entry < 64 whose image is
  missing, `Tex_LiquidChip` returned 0 after writing `*sequence = q->sequence`) is
  restored: `liquids_now` initialises `sequence = 1` and then `Tex_LiquidChip` overwrites
  it with `q->sequence` before any failure (`liquid.c:341` vs `355-356`), and `face_corners`
  no longer forces `sequence = 1` when `there == 0`. For all entries 0..63 this matches the
  old commit's `int sequence = 1; (void) Tex_LiquidChip(...)`.
- Concrete failing input: `liquid.txt` with 65+ entries where entry index 64 is warped
  (`%` absent, `q->sequence == 0`) and a map texture maps to it (`Tex_LiquidFind` returns
  64, `P->liquid[i] = 65`). Old `face_corners` computed `entry = 64`, called
  `Tex_LiquidChip(64, ...)`, got `sequence = 0`, and used the warped formula
  (`gpu_scene.c:373`); present `liquid_of` returns -1 for `entry >= 64`, so `sequence` is
  forced to 1 and the sequence formula with `d`/origin is used for the same face. The old
  `face_texture` also required `entry < LIQUIDS`, so only the UV formula changed.
- Evidence: `gpu_scene.c:282-297,353-375,733-740`; `liquid.c:135-160` (`g_count` grows
  without a 64 cap), `196-211`, `331-356`; old `face_corners` hunk in `evidence/change.diff`
  around lines 416-438. Not verified whether shipped `liquid.txt` exceeds 64 entries.
- Severity: LOW (conditional on >64 liquid entries).

### F4 (residual latent, LOW; unreachable in present engine) — the three-corner heuristic still cannot see a reflection or non-uniform scale that fixes the chosen three corners' plane; also the fan search skips triangle (0,1,2) for n > 3

- Where: `src/engine/gpu/gpu_scene.c:616-628` (`three_corners`), `630-637`
  (`corner_area`), `639-669` (`build_still`, loop `k = 2` at `656`, threshold `> 1.0f`
  at `659`), `671-686` (`stands_still`), `1182` (`Gpu_Face` lasting condition).
- Concrete failing input (latent): if a brush transform ever mirrors all vertices across
  the plane containing the selected corners `(vertices[0], vertices[best],
  vertices[best+1])`, or applies a non-uniform scale that fixes that plane, the three
  tracked positions are unchanged (`memcmp` equal), `stands_still()` returns 1, and
  `Gpu_Face` reuses lasting corners made at the old pose while other vertices moved.
  However, present `poly_transform` applies only `basis()` rotations plus translation
  (`world_effects.c:280-316,429-487`, `basis()` has determinant +1; `poly_prepare` reads
  only pitch/roll/yaw, not `ENTITY_O_HSCALE/VSCALE`), so scale and mirror are **not
  reachable** in the current engine. For every reachable rigid rotation/translation of a
  non-collinear triad, a non-identity move changes at least one tracked corner, so the
  fix is complete for present callers.
- Minor code limitation (not a wrong-picture fault): for a face with n > 3 vertices the
  loop starts at `k = 2` and tests triangles `(0,k,k+1)`, skipping `(0,1,2)`; e.g. a quad
  `[v0=(0,0), v1=(1,0), v2=(0,1), v3=(0,2)]` (or any quad whose only non-thin fan triangle
  is `(0,1,2)`) leaves `corner_area` at 0 and `build_still` skips the face. `stands_still`
  then returns 0; drawing is still correct (brush faces go to `rest`, `world()` rebuilds
  with `face_corners`; `Gpu_Face` sets `lasting = 0` and calls `face_corners`), only
  slower / using vertex budget.
- "Faces where every triangle is thin": `corner_area(f, best) <= 1.0f` (or NaN) makes
  `build_still` `continue`, leaving `s->face == NULL`; `stands_still()` returns 0. Nothing
  is drawn wrongly: `sort_faces()` sends brush faces to `rest` (or `seen` if still
  batched? condition includes `!stands_still`, so `rest`), `world()` has
  `lasting = !face[i].brush && ...` (false for brushes), and `Gpu_Face` has
  `(!brush || stands_still(number))` (false). Both rebuild corners from current vertices.
  Faces with exactly 3 corners take `best = 1`, `corner = {0,1,2}` and work normally when
  area > 1. Only speed (and possible front/back vertex pressure when many such faces are
  in one picture) is affected.
- Evidence: `gpu_scene.c:616-686,938-949,1080-1089,1176-1196`; `world_effects.c:287-316,
  429-487, 533-625`; `world.h:100`.
- Severity: LOW (latent only; no present transform can trigger the false positive).

### Pal race (residual note, LOW / not a present defect) — the `g_core` race is documented, not synchronised

- Where: `src/pal/n3ds/pal_n3ds.c:263-280` (the added sentence at `265-266` says "All of
  this, and so PAL_FS_Read, is for the thread that runs the game").
- The speed review's F2 found `reading()`/`reading_over()` unsynchronised and noted no
  current off-main `PAL_FS_Read` caller. The fix adds the thread restriction as a comment
  rather than a lock/atomic, so a future helper-thread `PAL_FS_Read` would still race on
  `g_core.requests/less` and call `APT_SetAppCpuTimeLimit` off-main. For the present tree
  all callers are on the game thread (`system_turn` from video update / GPU show; engine
  resource/script/save reads on the game thread), so I found no concrete failing
  interleaving today.
- Severity: LOW (contract hazard; documented now).

## Checked and found right

- **F3 (`stats.groups +=`)**: `gpu_scene.c:966` now accumulates. `Gpu_Begin` zeroes
  `stats.groups` (`1476`); `world()` runs once for `P->rest` (item 1) and once more in
  `Gpu_Join()` for `P->missed` (`979-982`); `+=` gives the sum instead of overwriting
  with the missed-only group count. Direct `Gpu_World` calls are once per `Gpu_Begin` in
  tests, and `Gpu_Stats()->groups == g_picture.draws` in `test_full` still holds. No
  concurrent writer during the row (helper item 1 only; game reads after join).
- **F1 fallback/NULL**: `corners_fit` rejects the base-texture fallback for any liquid
  face (`P->liquid[f->textureId] != 0 && t == &P->texture[f->textureId]`), including the
  opaque `world()` path; liquid faces whose chip was missing at build have
  `P->made = NOT_MADE` and never reuse lasting corners. `P->liquid` and `P->texture` are
  indexed only after `face_usable` ensures `textureId < P->textures`. The `t == NULL`
  liquid case that slips through as true only occurs when the base texture id is 0 and
  the build-time chip made `made == textureId`; the draw then uses texture 0, which both
  backends bind to a white texture, so output is unchanged.
- **F2 sequence for entries < 64**: `liquids_now` sets `sequence = 1` before
  `Tex_LiquidChip`; for every wet entry (`P->liquid[i] <= LIQUIDS`, valid `Tex_LiquidFind`
  result) `Tex_LiquidChip` writes `q->sequence` at `liquid.c:341` before any failure
  return, so missing warped images now use `sequence = 0` (warped formula) as in the old
  commit; `face_texture` and `must_ask` use the per-picture `P->now` frame/shift/there.
- **F4 build_still/three_corners**: `Still` gained `corner[3]`, `build_still` chooses the
  largest-area non-thin triangle (`> 1.0f` squared cross = twice-area > 0.5) among the
  candidates anchored at vertex 0, sets `corner[1]=best`, `corner[2]=best+1`; `corner[0]`
  is zero from the zero-filled `PAL_Mem_Alloc` contract (`pal.h:45`, `pal_n3ds.c:519`),
  and `P->still` is freed/reallocated on every `build()`. `three_corners` now indexes
  `s->face->vertices[s->corner[i]]` and is used in both `build_still` and
  `stands_still`. Vertex count cap `<= 255` keeps `corner[2]` in `uint8_t`; `face_usable`
  still caps drawing at `WORLD_MAX_FACE_VERTICES` (61). 3-corner faces work.
- **`Gpu_Static` joins first**: `gpu_scene.c:1153` calls `Gpu_Join()` before touching
  `P->late/brush/open/...`, closing the two-cores caveat about a second `Gpu_Static`
  racing an open row. Callers (`scene.c:4708`, tests) already join/end a picture, so this
  is an extra guard, not a behaviour change. (As before, `Gpu_Static`/`Gpu_Join` assume
  `P != NULL`, unchanged.)
- **F5 `test_beside`**: `gpu_scene_selftest.c:887-948`. Turn 0 now does `Gpu_Forget` +
  `Gpu_Begin(seconds 0.0)` to create only the frame-0 liquid chips, then `Gpu_Begin` at
  `0.37*step + 0.21` so the next frame's chips are absent. `asked` is measured from just
  before `Gpu_Static` to just after `Gpu_Join`; `PAL_Gpu_Texture` increments `g_asked`, so
  `asked > 0` means a chip texture was made during the row/join. With a helper that can
  only happen through `must_ask` deferral + `Gpu_Join`'s second `world()`; without a
  helper it exercises the synchronous `world()` path. A particle burst is still run only
  in turn 1, and sorted triangle comparisons verify both turns match. (Coverage is
  indirect — there is no direct assertion that `P->missed > 0`, and `g_refuse` is not set
  during `test_beside`; the separate `test_liquid` covers refusal with `Gpu_World`. Not a
  fault.)
- **Pal `% 3` and retry**: `pal_n3ds.c:269-280`. `++g_core.requests % 3 == 0` parses as
  `(++requests) % 3`; after a refused lowering `less` stays 0 so requests 6, 9, ... retry
  the lower attempt every third card request (fixes the old `== 3` never-retry bug).
  After a successful lowering `!g_core.less` short-circuits, so requests stops
  incrementing. `reading_over` only clears `less` when `APT_SetAppCpuTimeLimit(share)`
  succeeds, so a failed restore is retried on the next picture; `requests` resets to 0
  each call. If the share can never be restored, `less` stays 1 forever (consistent with
  the hardware) and the restore is attempted again each picture; no state desync, only a
  repeated failed APT call. `share == 30` and "all shares refused" still do nothing
  (`share > SHARE_READING` false / `N3ds_SecondCore` 0). `requests` is an `int` that can
  only grow while lowering keeps failing (`2^31` requests would overflow); practically
  unreachable, theoretical only.
- **`EngineScript_Load` OOM**: `engine_script.c:186-229`. Both allocations are checked;
  on either failing, both pointers are freed, set to `NULL`, `g_active = 0`, `buf` freed,
  returns 0. No surviving allocation leak, no stale active flag, no double free
  (`PAL_Mem_Free(NULL)` is a no-op per `pal.h:45`). `g_count = g_other = 0` at entry;
  `g_active = 1` is only kept on success; `g_span` sizing (`lines/BLOCK + 1`) still covers
  every `g_line[i]` index in the span loop.
- **Seen but not changed / not findings**: `pal_n3ds.c` shutdown (`helper_stop`) still
  does not call `reading_over()`, so a process that exits mid-lower without another
  picture leaves APT at 30 % until process exit; the review already noted this and the
  process-exit behaviour was not verified on hardware. `liquid_of` clamping to `< LIQUIDS`
  also keeps `P->now` and `wet` indexing in bounds. `corner_area` uses the squared cross
  product with float; threshold `> 1.0f` means twice-area > 0.5 units², so small brushes
  are conservatively treated as moving (correct, slower).

## Summary

All five two-cores fixes are directionally correct and the speed fixes (share retry,
`reading_over` retry, `EngineScript_Load` OOM cleanup, `Gpu_Static` join) are right. The
only code-level residuals I can demonstrate are: (1) F1's `corners_fit` does not compare
the current chip picture's dimensions with the build-time dimensions for sequence liquids
with differently sized frames (new for the `Gpu_Face` lasting path, latent for `world()`);
(2) F2's `liquid_of` still clamps liquid entries >= 64 so a warped liquid at index >= 64
gets sequence UVs instead of warped UVs; (3) F4's heuristic remains blind to a hypothetical
reflection/non-uniform scale in the selected triad's plane (not reachable with the current
rigid `poly_transform`), and its face selection misses the `(0,1,2)` fan triangle for
n > 3 (slower only). `stands_still()` returns 0 for all-thin faces and only causes
rebuilds, not wrong geometry. No new fault was found in F3, F5, `Gpu_Static`, `% 3`,
`reading_over`, or `EngineScript_Load`.

## Resolution (after the review)

| | |
|---|---|
| F1, frames of different size | Cannot happen with the shipped data: 20 liquids, all frames of each have one size |
| F2, more than 64 liquids | Cannot happen with the shipped data: 20 |
| F4, "misses triangle (0, 1, 2)" | Not so: `best` starts at 1, which is that triangle, and the others are held against it |
