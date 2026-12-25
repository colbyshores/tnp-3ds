# Console speed change — adversarial verification

**Model:** `litellm/deepseek-v4.1-flash` (deepseek-v4.1-flash)

**Scope:** non-processor parts of `evidence/change.diff` listed in the task:
`src/pal/n3ds/pal_n3ds.c` (`PAL_FS_Read`, `read_direct`, `reading`/`reading_over`),
`src/pal/n3ds/texels.h`, `src/pal/n3ds/Makefile`, `src/engine/gpu/gpu_scene.c`
(`sprite_sheet`, `sheet_out`, `oldest_out`, `sheet_texels`, `Gpu_Particle`),
`src/engine/gpu/gpu_atlas.c` (`GpuAtlas_Shape`), `src/engine/scene/scene.c`
(`scene_floor_quick`, `scene_floor_find`, `g_floor_memo`, `Scene_FacesChanged`),
`src/engine/engine_script.c`, `src/engine/world/world_msg.c`,
`src/engine/engine_subsystems.c`, `src/engine/engine_level.c`, and
`src/pal/tests/n3ds_files_selftest.c`. Processor/jobs/GPU-buffer changes are not
judged here except where they interact with the listed code.

**Method:** read the full diff, then the current files with line numbers; checked
all callers of `PAL_FS_Read`/`read_direct`, `World_SetNatural`/`World_SetObject`,
`Scene_FacesChanged`, `Scene_FlushMungeCache`, `sprite_sheet`, and
`GpuAtlas_Shape`; hand-simulated the file-offset/request arithmetic and checked
the old and new atlas/sprite expressions case by case. No build was run and no
file other than this one was changed.

---

## Findings

### F1. Cached natural slots are invalidated only by object pointer, not by object replacement at the same address

- **File/lines:** `src/engine/engine_subsystems.c:1250-1269` (`object` static at
  line 1255; refresh test at line 1260; `at[i]` computed at line 1267);
  `src/engine/world/world_msg.c:89-108` (`World_NaturalAt` / `StoreNatural`).
- **Severity:** MEDIUM (LOW if only the managed `PC_Init`/`PC_Shutdown` path is
  considered).
- **Failing input / interleaving:** Object A has natural `"speed"` at index 0.
  `engine_sync_naturals` caches `twin[0]` and `at[0] = 0`. A is freed and object
  B is allocated at the *same address* with natural `"other"` at index 0 and
  `"speed"` at index 1. A caller replaces `g_world.object` through the public
  `World_SetObject(&g_world, B)` without setting the file-static `g_scripts_new`
  (there is no setter for it). On the next `Engine_ShareNaturals`,
  `g_scripts_new == 0`, `cvars` is unchanged, and
  `object != (const void *)g_world.object` is false because the address is
  identical. The cached `at[0] == 0` is then used by `World_StoreNatural` /
  `World_LoadNatural`, so the console value of `"speed"` is written into B's
  unrelated natural at index 0 and read back from there.
- **Evidence looked at:** `engine_subsystems.c:1250-1285` (whole function),
  `world_msg.c:41-118` (`nat_index`, new indexed accessors), callers of
  `World_SetObject` found by `grep -R`: only `engine_subsystems.c:890` and
  `engine_subsystems.c:970` in engine code, both inside `PC_Init`/`PC_Shutdown`.
- **Reachability caveat (not hidden):** The engine-managed `PC_Shutdown` +
  `PC_Init` path calls `World_SetObject` and also sets `g_scripts_new = 1` at
  `engine_subsystems.c:885`, so that path usually forces a refresh even when the
  allocator reuses the address. The failure needs a caller that replaces the
  world object without going through `PC_Init` (or an equivalent future path).
  I found no in-tree engine caller that does this; this is an API-level hazard,
  not a demonstrated current level-load failure. `nat_index` at
  `world_msg.c:42-65` has the same same-address static-cache assumption for its
  `last[64]` table, though it re-validates the name at the cached index.

### F2. `reading()` / `reading_over()` mutate the CPU-share state without synchronisation and can race any off-main `PAL_FS_Read`

- **File/lines:** `src/pal/n3ds/pal_n3ds.c:267-280` (`g_core`, `reading`,
  `reading_over`), `src/pal/n3ds/pal_n3ds.c:987-991` (`read_direct` calls
  `reading()`), `src/pal/n3ds/pal_n3ds.c:711-713` (`system_turn` calls
  `reading_over()`).
- **Severity:** MEDIUM (latent race; no current in-tree off-main `PAL_FS_Read`
  caller found).
- **Failing input / interleaving:** A worker thread (any movie/audio/log helper
  that is given the PAL file API) performs the third `read_direct` on a file
  while the game thread reaches `system_turn` at the end of a frame. Thread W
  enters `reading()`, increments `g_core.requests` to 3, and calls
  `APT_SetAppCpuTimeLimit(30)`. The game thread concurrently reads
  `g_core.less`/`g_core.requests` in `reading_over()` and may either (a) skip
  the restore while W's `APT_SetAppCpuTimeLimit(30)` is in flight, then W stores
  `less = 1` after the game thread has reset `requests = 0`, leaving the lower
  share for another frame, or (b) restore after W lowered but before W stores
  `less`, leaving the hardware and `g_core.less` out of sync. These are C data
  races (undefined behaviour), and `APT_SetAppCpuTimeLimit` is also invoked from
  whichever thread happens to call `read_direct`.
- **Evidence looked at:** Current n3ds implementations of the suggested other
  threads: `src/pal/n3ds/pal_n3ds_avi.c:47-60` uses raw `read()` (not
  `PAL_FS_Read`), `src/pal/n3ds/pal_n3ds.c:70-93` log writer uses
  `FSFILE_Write`, and `src/pal/n3ds/pal_n3ds_audio.c:82-95` feeder mixes
  in-memory samples. Engine `PAL_FS_Read` callers found by `grep -R` are
  `resource.c`, `engine_script.c`, `save.c`, `engine_subsystems.c`,
  `engine_main.c`, `engine_demo.c`, `userdef.c`, and tests; none is currently
  scheduled as a helper job. Thus the in-tree n3ds movie/log/audio paths do not
  actually create this interleaving today, but the PAL API does not document a
  main-thread-only restriction and the state is plainly unsynchronised.

### F3. A failed restore is silently dropped and permanently disables further restores until three fresh reads

- **File/lines:** `src/pal/n3ds/pal_n3ds.c:275-280` (`reading_over` ignores
  `APT_SetAppCpuTimeLimit(g_core.share)` return and clears `g_core.less` and
  `g_core.requests` unconditionally).
- **Severity:** MEDIUM (unverified on real hardware that the restore call can
  fail once the lower limit was accepted; code path is definite).
- **Failing input / interleaving:** `reading()` succeeds at lowering the share
  on the third card request and sets `g_core.less = 1`
  (`pal_n3ds.c:271-272`). Before the next picture the game calls
  `reading_over()`. Suppose `APT_SetAppCpuTimeLimit(g_core.share)` returns an
  error (e.g. the launcher's state changed around a HOME/sleep transition or
  the call is refused). The error is ignored, and line 279 clears `g_core.less`
  and `g_core.requests` anyway. The console stays at the 30 % share; if the
  next frames do fewer than three card requests, `reading()` will not lower
  again and `reading_over()` will never retry the restore, so the share stays
  low indefinitely. If the game is shutting down or has no further pictures,
  there is likewise no retry.
- **Evidence looked at:** `pal_n3ds.c:263-280`, `711-721`, `749-767`; checked
  all call sites of `reading_over`: only `system_turn`, reached from
  `PAL_Video_Update`/`PAL_Video_UpdateAfter` and from `PAL_Gpu_Show` via
  `n3ds_top_turn`. `helper_stop` at `pal_n3ds.c:306-315` does not call
  `reading_over()` either, so shutdown without another picture also leaves the
  APT setting untouched for the remaining process lifetime.

### F4. A refused lowering is never retried, because `requests` passes 3 and stays above it

- **File/lines:** `src/pal/n3ds/pal_n3ds.c:269-272`, especially
  `++g_core.requests == 3` at line 271 and
  `g_core.less = R_SUCCEEDED(APT_SetAppCpuTimeLimit(...))` at line 272.
- **Severity:** LOW (performance regression in the change's stated goal, not
  data corruption).
- **Failing input / interleaving:** `helper_start()` accepted a share greater
  than 30 % (e.g. 80 % at `pal_n3ds.c:286-295`), so `g_core.share = 80`. The
  first two `read_direct` calls leave `requests = 2`. On the third request
  `APT_SetAppCpuTimeLimit(30)` returns non-success. `requests` is now 3 and
  `less` remains 0; every later request in that interval increments `requests`
  to 4, 5, ... and the equality test `== 3` is never true again. The rest of
  the current level load therefore pays the 80 %-share card latency (the
  comment at lines 263-265 says 26 ms vs 11 ms), and after the next
  `reading_over()` resets `requests` each later load gets only one lower
  attempt (its third request). If the refusal persists, lowering never happens
  and there is no log of the failure.
- **Evidence looked at:** `pal_n3ds.c:263-280`, `284-304`; hand-simulated the
  counter for both the success and failure branches. Note this is separate from
  `helper_start` refusing all shares: if all of 80/50/30 are refused,
  `N3ds_SecondCore` stays 0 and `reading()` does nothing, which is correct.

### F5. `EngineScript_Load` leaks the surviving allocation on partial OOM reload and leaves `g_active` set after returning failure

- **File/lines:** `src/engine/engine_script.c:192-201` (old buffers freed at
  196-197, both allocated at 199-200, failure check at 201; `g_active = 1` at
  195 before allocations).
- **Severity:** LOW.
- **Failing input / interleaving:** After a successful load, call
  `EngineScript_Load` on a valid file where the first allocation succeeds and
  the second allocation fails (or vice versa). Line 201 frees only `buf` and
  returns 0, leaving the successful `g_line`/`g_span` allocation leaked until
  another successful/failing load or process exit. Because `g_active` was set
  at line 195 and is not cleared, `EngineScript_Active()` reports true with
  `g_count == 0`; the old script has already been freed. A later allocation
  failure for `g_line` similarly leaks the newly allocated `g_span`.
- **Evidence looked at:** `engine_script.c:186-227`; callers of
  `EngineScript_Load`/`EngineScript_Active` via grep; verified `line_from` and
  the input/present loops are safe with `g_count == 0`, so this is a leak and
  stale-active-flag issue rather than a crash.

### F6. Floor-cell cache has no map/grid identity check; direct callers swapping a map at the same address can read stale cells or index past the old grid

- **File/lines:** `src/engine/scene/scene.c:558-581` (`g_floor_cells`,
  `g_floor_cell_count`, `scene_floors_free`), `src/engine/scene/scene.c:3053-3069`
  (`scene_floor_list` allocates once from the first grid and never checks
  rows/cols against a later grid), `src/engine/scene/scene.c:3094-3123`
  (`scene_floor_quick` uses `g_floor_cells[cell]` without an identity check).
- **Severity:** LOW / conditional on violating the scene cache contract (the
  engine's normal path flushes; see evidence).
- **Failing input / interleaving:** Load map A, search a floor so
  `g_floor_cells` is allocated for A's `rows * cols` cells and contains A's
  face pointers/planes. Then replace the map at the same address with map B
  (same `Map *` pointer) without calling `Scene_FacesChanged` or
  `Scene_FlushMungeCache`. If `scene_munge_cache_ensure` also sees the same
  `scene_map_signature` (the signature at `scene.c:726-757` hashes array
  addresses, counts, bounds and texture names, not face flags, planes, vertices
  or polyobj ranges), it returns early with `s_munge_map == map`; a later
  `scene_floor_face` computes `cell` for B's grid and indexes A's
  `g_floor_cells[cell]`, returning A's cached faces/flags or reading beyond the
  allocation when B has more cells.
- **Evidence looked at:** `scene.c:515-608`, `726-799`, `3000-3146`;
  `engine_subsystems.c:440-449` (`MAP_Shutdown` calls
  `Scene_FlushMungeCache` before `Map_Free`) and `1432-1443`
  (`Engine_SwapMap` calls `MAP_Shutdown` first). The current engine map-swap
  path therefore does invalidate these cells. The finding is a residual
  API/contract hazard for callers that swap a map behind `Scene_Render*`
  without flushing; I did not find an in-engine path that omits the flush.

---

## Checked and found right

### 1. `PAL_FS_Read` / `read_direct` (`src/pal/n3ds/pal_n3ds.c:874-1065`)

- **Read of 0:** `while (done < n)` at line 1010 is skipped; returns 0, no
  request. `dst == NULL` also returns 0 at line 1008.
- **EOF / non-multiple-of-512 files:** buffered branch sets `from = at - skip`,
  asks for `want` rounded up to 512 and clamped to `[READ_LEAST, READ_BUFFER]`;
  `read_direct` reads until short/0, and `have <= skip` breaks at line 1030.
  The next loop first checks `at < from + have` (line 1014), so a partial final
  block is copied only up to the actual `have`. For example a 700001-byte file
  read at 100001 for 500000 bytes works in three requests (buffered 99840,
  aligned direct 368640 bytes, final buffered remainder), matching the test's
  arithmetic and the `g_requests <= 3` assertion.
- **Seek behind EOF / read past EOF:** `PAL_FS_Seek` only stores `at` for a
  read handle (line 980-983); `read_direct`'s `lseek`/`read` returns 0 and
  `got == 0` breaks at line 1034. No write past `dst[n]`; test checks guard byte
  `to[right] == 0xa5` at `n3ds_files_selftest.c:71-73`.
- **Failed `malloc`:** line 1019 leaves `g_reads[f].buf == NULL` on failure and
  calls `read_direct` from the current `at`; a later successful allocation
  starts buffering from the new `at`. No NULL deref or stale buffer use.
- **Interleaved files:** `g_reads[MAX_FILES]` has per-slot `fd/at/from/have/buf`
  (line 885); open zeroes the slot at 947-949, close frees/memsets at 967-976.
  Reading file A and B by turns cannot share a buffer. I found no shared mutable
  read state other than the unrelated `g_core` share object (F2).
- **Buffer after direct read:** the direct branches at 1019-1022 do not
  invalidate `from/have`, but both branches read from the same immutable file;
  a later seek into the old buffered range returns those same file bytes. This
  is only wrong if the file is mutated externally while open, which the old
  code's buffer also assumed away. Note a large aligned read allocates the
  128 KiB buffer first (`buf == NULL` test at 1019 runs before the aligned
  direct branch), a heap-cost regression rather than a data bug (LOW,
  unverified impact on 3DS memory pressure).
- **`read_direct` helper count:** every actual card request including buffered
  fills and EOF probes calls `reading()` at line 991. The existing test resets
  and checks `g_requests == 1` for six neighbouring 5000-byte reads and
  `<= 3` for the 500000-byte read at 100001; hand calculation agrees.

### 2. `reading()` / `reading_over()` share lifecycle (`pal_n3ds.c:263-315, 711-721`)

- **All shares refused:** `helper_start` loops 80/50/30; if none succeed,
  `N3ds_SecondCore` stays 0, `g_core.share` stays 0, and `reading()` never
  calls APT. Correct.
- **Share exactly 30:** accepted at `g_core.share = 30`; `g_core.share >
  SHARE_READING` is false, so no lowering/restoring. Correct.
- **HOME/sleep between:** `system_turn` calls `reading_over()` before
  `aptMainLoop()`/waiting at lines 713-716, so by the time libctru can suspend
  or handle HOME the normal path has restored the share. `PAL_Gpu_Show` reaches
  the same `system_turn` through `n3ds_top_turn` at
  `pal_gpu_n3ds.c:740-745`.
- **Picture boundary:** `PAL_Video_Update` and `PAL_Video_UpdateAfter` both call
  `system_turn` first (`pal_n3ds.c:749-767`), so the intended restored-before-
  next-picture path is present.
- Caveats are F2, F3, F4 above: the mechanism is not thread-safe, ignores
  restore errors, and does not retry a refused lowering.

### 3. `scene_floor_quick` against `scene_floor_find` (`src/engine/scene/scene.c:3000-3146`)

For ordinary finite map data, the two functions compute the same result in the
same order:

- **Eligibility:** both reject `f == NULL`, `plane == NULL`, `(flags & 0xc101e)
  != 0`, and the signed normal test (`(-nz or nz) < 0.001f`). The cached list
  performs the same test once in `scene_can_be_floor` (3039-3050).
- **Brush/polyobj faces:** both reject faces in `[startFace,
  startFace+faceCount)` (3027-3032 vs 3046-3049); cached lists omit them.
- **Plane height:** both divide `(dist - n[0]*at[0] - n[1]*at[1])` by the raw
  plane `normal[2]`; the cached `SceneFloorFace` copies the raw normal and dist
  (3084-3087), not the DISAGREE-negated normal, so the division matches.
- **Ceiling/slack/coverage/tie:** both test `z > at[2]+1`, `z <= *floorZ`
  when `best != NULL`, and `scene_face_covers`; the bbox test at 3113-3115 is
  exactly the first test in `scene_face_covers` at 2979-2981. Ties are
  rejected (`<=`), and `scene_floor_list` preserves `Map_CellFaces` order, so
  the same first face wins.
- **NaN:** with NaN in `at`, comparisons are false in both; both keep the same
  cell iteration and both can ultimately return the same last covering face.
  (This is strange input but no divergence found.)
- **No memory for a cell:** `scene_floor_list` returns 0 when either
  `g_floor_cells` or `c->memory` allocation fails, and `scene_floor_quick`
  falls back to `scene_floor_find` at 3106-3107. `count == 0` still allocates
  32 bytes and returns 1, safely producing an empty list.
- **Flags that change:** `Scene_FacesChanged` -> `scene_floors_free` clears
  cells and both memo slots (`scene.c:571-583`); `save_apply` calls it after
  updating flags/textures (`engine_level.c:320-333`).
- **Map at same address:** the normal engine path calls
  `Scene_FlushMungeCache` (`MAP_Shutdown` at `engine_subsystems.c:440-449`,
  reached by `Engine_SwapMap:1432`) which frees cells. Residual direct-caller
  hazard is F6.
- **Memo two-slot logic (`3125-3146`):** hit in slot 0 returns it; mismatch +
  match in slot 1 advances to slot 1; otherwise shifts slot 0 to slot 1 and
  recomputes. Hash now uses `>> 23` into `[512][2]`, so every index is in
  bounds. No wrong answer from eviction, only additional misses.
- I found no arithmetic or condition mismatch between quick and find for
  non-NaN, non-mutated maps.

### 4. Sprite helpers (`src/engine/gpu/gpu_scene.c:1177-1310`)

- **`sheet_texels`:** compared line by line with the old inline loop. For
  `tint == NULL`, it copies `pic->width` source bytes per row; for `tint !=
  NULL`, index 0 stays 0 and other indices map through `tint[p]`, matching the
  old `c != 0 && tint != NULL ? tint[c] : c`. Width/height 1 gives an 8x8
  sheet: row 0 replicates the one pixel across the row, remaining rows
  `memcpy` the previous row, so no out-of-bounds read and the same edge
  replication as the old `(y < height ? y : height-1)` formula. It relies on
  `Gpu_Sprite` at 1292 rejecting `pixels == NULL` and non-positive dimensions;
  if that precondition were bypassed, `y >= height` on height 0 would copy
  `to - w` out of bounds (unreachable through the only caller).
- **`sheet_out` / `oldest_out`:** `sheet_out` frees the texture, subtracts
  `w*h*2`, clears `id/key`; called only for `id > 0` or after checking. The
  eviction guard `clock - used > clock - begun` excludes sheets whose `used`
  is at or after this picture's `begun`; a sheet created/used earlier in this
  picture has `used > begun`, so the retry loop cannot free a texture already
  referenced by this picture's queued draws. Ties keep the first encountered as
  before. `s->id` is zeroed before retries; `used` is set before retry, so `s`
  itself is protected.
- **`sprite_sheet` retry:** after a failed `PAL_Gpu_Texture`, it evicts an
  unused sheet and retries up to eight times; sheet byte accounting is
  incremented only after success and decremented on every `sheet_out`. If all
  retries fail, `key = SPRITE_NONE` and the slot remains reusable. The loop can
  still fail to free enough textures if more than eight evictions are needed
  (or if `PAL_Gpu_Texture` fails for a non-capacity reason), but old code did
  not retry at all; this is a limitation, not a regression, and no stale
  texture use found.
- **Width/height/bookkeeping:** `s->w/h` start at 8 and double while below the
  picture; sizes above 1024 are rejected before allocation. `sheetRoom` grows
  only; failed growth sets `sheetTexels = NULL` and `sheetRoom = 0`, and the
  next call retries. `Gpu_Stop` frees the shared buffer at line 1507;
  `Gpu_Forget` intentionally keeps it and resets per-sheet ids/keys/bytes.
- **Tint 0:** for a non-NULL tint, source pixel 0 stays 0 in both old and new
  code; for a NULL tint, source bytes are copied unchanged. The cache key
  separates tints by `tintNo` as before (`Gpu_Sprite` 1294); no new collision.
- I did not find a correctness failure in the listed sprite helpers. Existing
  test `test_sprites` (`gpu_scene_selftest.c:809-883`) covers refusal then
  success, tint cache separation, eviction and >slots; it does not cover 1x1
  pictures, tint[0] nonzero with source pixel 0, or >8-eviction retry
  exhaustion.

### 5. `texels_5551` (`src/pal/n3ds/texels.h:26-46`)

- The eight unrolled destinations `0,1,4,5,16,17,20,21` are exactly
  `g_texelX[0..7]` (`{0,1,4,5,16,17,20,21}` at line 16), in the same order as
  the old loop `t[g_texelX[i]] = color[from[i]]`. Row base
  `(row & ~7) * w + (g_texelX[row & 7] << 1)` and 64-texel tile stride are
  unchanged. All four sizes in `texels_selftest.c:28` are checked against its
  independent `place()` formula. No discrepancy found.

### 6. Script spans (`src/engine/engine_script.c:21-28, 186-227, 303-352`)

- **Span construction:** lines 220-225 initialize `from/to` at `i % BLOCK == 0`
  and take min/max over the rest; blocks with accepted lines are covered.
  `g_span` is sized `(original_lines / 256 + 1)` which is >= accepted blocks.
- **Unsorted frames:** because spans use min/max, an unsorted block is retained
  for every frame in `[min, max]`, so correctness is preserved; the only effect
  is reduced skipping (performance), not missed lines.
- **Tap two frames later across a block border:** the skip condition is
  `from > frame || to + 2 < frame` (line 307). If a tap at frame `F` is the
  last line of a block, at frame `F+2` that block has `to >= F`, so
  `to + 2 >= F + 2`; the block is retained and line 319 accepts `frame+2`.
  If the tap is the first line of the next block, that block's span also
  satisfies `from <= F < F+2 <= to+2` for `to >= F`. Verified for both
  border positions.
- **More than one block:** `line_from` loops `i += BLOCK` while the whole block
  has no relevant frames, and the for-loop update calls it at every block
  boundary; frame numbers parsed as at most 9 digits (`frame[10]`), so `to+2`
  and `frame+2` cannot overflow `int`. `i < g_count` guards empty/failed spans.
- **Reload:** successful reload frees old `g_line`/`g_span`, resets `g_count`,
  reparses to a compact array and recomputes spans. Failure leak/active flag is
  F5; no out-of-bounds `g_span` use when a failed reload leaves `g_count == 0`.
- **Known non-bug:** unsorted scripts lose most of the speedup; I did not count
  this as a correctness finding.

### 7. Naturals by place (`src/engine/engine_subsystems.c:1243-1286`,
`src/engine/world/world_msg.c:28-118`)

- **Duplicate names:** both old and new resolve by `nat_index`, which returns
  the first matching natural; new caches that first index in `at[i]`. Duplicate
  names therefore write/read the same first slot as before, not a new
  divergence.
- **Console variables added later:** refresh condition includes
  `cvars != Console_CvarCount()` (line 1260); `Console_AddVariable` increments
  `g_ncvars` (console.c:182-204), so a newly added twin is discovered and `at`
  is recomputed. If all shares are refused or no cvar exists, `twin == NULL`
  skips that natural as before. I found no remove API that could change count
  without either changing the count or resetting `CON_Init` (which sets
  `g_scripts_new` at engine_subsystems.c:2295).
- **Bounds:** `World_StoreNatural`/`World_LoadNatural` check `w`, `w->object`,
  `at` against `natCount` and `PC_NATS_MAX` (world_msg.c:91-107); indexed
  access cannot exceed the `nats[PC_NATS_MAX]` array. `World_SetNatural`/
  `GetNatural` are thin wrappers with the same name-lookup semantics.
- The one weakness is same-address object replacement (F1); no ordinary
  duplicate/console-add path failed.

### 8. `GpuAtlas_Shape` bit-for-bit claim (`src/engine/gpu/gpu_atlas.c:148-229`)

- **Precomputed triangle data:** `weights` stores `a`, `ab = b-a`, `ac = c-a`
  and `area = ab[0]*ac[1] - ac[0]*ab[1]`, with the same subtraction/
  multiplication order as the old function. `w[1]`, `w[2]`, `w[0]` in lines
  207-209 are the same expressions and order as the old `weights()` at
  `x=(float)x, y=(float)y`.
- **Normal path:** `inside` starts at `-1e9f`; thin triangles
  (`fabsf(area) < 1e-4f`) are skipped, matching the old `-1e9` return plus
  `in <= inside`. The loop stops at `inside >= 0`, matching the old post-body
  `if (in >= 0) break`. Only positive weights contribute and the sum excludes
  non-positive weights, exactly as old. If no triangle is accepted, `shape`
  stays `most`, matching old `here = most`.
- **Fast path:** when `!(most - least > 0.01f)`, old skipped the triangle loop
  and used `here = most` for every sample; new precomputes the identical
  `value[i]` expression (`light[i] < 255*most ? light[i]/most + 0.5 : 255`).
  `light[i] = factor * (float)bright[i]` is the same multiply as old's
  per-sample local.
- **`out == samples`:** both paths read `samples[i]` into `here`/`value`
  before writing `out[i]` at the same index; no cross-index dependency, so
  in-place shaping is safe.
- **Thin triangles:** both ignore the same threshold; a face where all
  triangles are thin gives `most` in both.
- **Factor > 255 / factor 2 and 3:** both use the same comparison and clamp to
  255; `gpu_light_selftest.c:269-275` exercises factors 1, 2 and 3, including
  an output clamped to 255.
- **NaN reachability:** `GpuAtlas_Sample` clamps every `at[i]` component to a
  finite value in `[0, lightWidth/Height-1]` (NaN comparisons take the `0.0f`
  branch), so finite byte samples/factor cannot produce a NaN area in normal
  calls. I initially considered a NaN-area ordering difference (old would keep
  scanning after a NaN `inside`, new's `inside < 0` loop would stop), but with
  the actual sample function I could not construct a reachable NaN triangle
  area; that path is unreachable from `GpuAtlas_Shape`'s own `at[]` values
  unless a caller violates the light dimensions/inputs. Marked unverified as a
  standalone defect.
- I found no bit-level divergence on reachable finite inputs.

### 9. `Gpu_Particle` (`src/engine/gpu/gpu_scene.c:1327-1359`)

- Algebraically matches the old per-corner formula:
  `middle = origin + forward*depth + right*((x-cx)*depth/fx) +
  up*((cy-y)*depth/fy)`; `rightVec = v->right * (wide*depth/fx)`;
  `down = v->up * (-high*depth/fy)`; `at = middle + rightVec*k0 + down*k1`.
  Substituting `k0/k1` gives the old `rx = (x + k0*wide - cx)/fx*depth` and
  `ry = (cy - y - k1*high)/fy*depth` terms and signs (including the downward
  sign of `down`). The 3/6 vertex constants, `high`/`wide`, `n`, ink/alpha and
  `fan` call are unchanged.
- Tests at `gpu_scene_selftest.c:1086-1107` check positions with a 0.01 pixel
  tolerance; both forms satisfy them. The new grouping changes floating-point
  rounding (separate center and size products vs one combined expression), so
  it is not guaranteed bit-identical, but I found no concrete input where it
  is incorrect. This is a precision note, not a demonstrated defect.

### 10. `engine_level.c`, tests, and Makefile

- `engine_level.c:320-333`: `Gpu_FacesChanged()` and `Scene_FacesChanged()`
  are called after the face loop only when `map != NULL` and save face count
  matches; brush faces are skipped as before, and no map is mutated on mismatch.
- `src/pal/n3ds/Makefile:36-39`: `GPU_SPRITE_BYTES` is changed only from 2 MiB
  to 4 MiB; the `-D` quoting and other flags are unchanged. This is a tuning
  constant; the 4 MiB budget is only an eviction threshold (the actual
  per-allocation `PAL_Gpu_Texture` result still gates use), so no correctness
  break is implied, though the memory-pressure effect on a real Old 3DS was not
  tested (unverified).
- `src/pal/tests/n3ds_files_selftest.c:47-88`: test data generation, guard byte
  and expected length arithmetic are sound; it tests EOF/partial blocks,
  zero-length reads (random modulus), random seeks including past EOF, and
  request-count budgets. Coverage gaps: it does not test failed `malloc`
  (`buf == NULL` direct path), interleaved reads of two simultaneously open
  files, stale-buffer behavior if a file changes, or the CPU-share
  `reading()`/`reading_over()` behavior (it stubs `reading()` to a counter and
  never includes `g_core`). `g_requests` counts only `read_direct` calls; it
  also does not assert request alignment despite the comment at lines 45-46.
- `n3ds_files_selftest.c:21` and `src/pal/Makefile:100`: the test's `reading()`
  stub is defined before the sed-extracted `n3ds_files.inc`, so the production
  `reading`/`reading_over` code is intentionally excluded from this test.

## Resolution (after the review)

| | |
|---|---|
| F1 | Not changed: the only way to other scripts is `PC_Init`, which sets `g_scripts_new` |
| F2 | The rule is written down: these functions are for the thread that runs the game. Nobody else calls them |
| F3, F4 | Fixed: a refused change of the share is tried again, at the next picture and at every third request |
| F5 | Fixed: nothing leaks, and the script is not active |
| F6 | Not changed: `Engine_SwapMap` flushes; the memo before it had the same rule |

Beyond the review: `scene_floor_quick` was run beside `scene_floor_find` through the whole recorded game, 360,000 searches, none
different; `GpuAtlas_Shape` against the old one over all 23 maps, 20,234,810 samples, none different. Checked by a second
review: `console-fixes.md`.
