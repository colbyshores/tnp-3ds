# Verification: two processors (adversarial review of `evidence/change.diff`)

Model: `litellm/deepseek-v4.1-flash` (deepseek-v4.1-flash)

Scope: `src/pal/common/jobs.c`, `jobs.h`, `pal.h` §9, `src/pal/n3ds/pal_n3ds.c`,
`pal_n3ds_audio.c`, `src/engine/engine_frame.c`, `src/engine/scene/scene.c`,
`render/project`, `render/sprite`, `render/particle`, `tex`, the new name caches
(`console.c`, `prims.c`, `world_msg.c`, `engine_subsystems.c` `engine_sync_naturals`),
`hud_statbar.c`, and the late/row/overlay plumbing.

Method: read-only inspection of the post-change tree with line references, plus
adversarial interleaving/memory-order analysis for ARM11 MPCore (3DS). No files were
compiled or run; findings that need runtime confirmation are marked unverified.

---

## Findings

### F1 — HIGH — `take()` can pair a stale `ready` with a newly reset `taken`, executing a new row's item before `PAL_Jobs_Add`
Files: `src/pal/common/jobs.c:76-84`, `src/pal/common/jobs.c:198-206`, `src/pal/common/jobs.c:253-255`

`PAL_Jobs_Open` resets the row in this order: `ready = 0` (:200), `done = 0` (:201),
plain `fn/ctx/last/added` (:202-205), then `taken = 0` (:206). `take()` loads
`taken` **first**, with `memory_order_relaxed` (:76), then tests it against a
separately loaded `ready` with `memory_order_acquire` (:80). The acquire does not
order the earlier relaxed load, and on ARM11 MPCore two independent loads can
complete out of order.

Concrete failing interleaving (row was used with `ready = taken = 7`):
1. Helper is at `take(r)`; the CPU issues the `ready` load first and reads the old
   value `7` (before the game's `ready = 0` store at :200). This load is not
   ordered by an earlier operation (the acquire only constrains later operations).
2. Game finishes the old row, calls `PAL_Jobs_Open`, executes `ready = 0` (:200),
   resets `fn/ctx/last/added` (:202-205), `taken = 0` (:206).
3. The helper's `taken` load (:76) still executes (or completes) after :206 and
   reads `0`. It now holds `at = 0`, `ready = 7`, so `at >= ready` is false.
4. Before `PAL_Jobs_Add` (:255) the helper's CAS (:82) changes `taken` 0→1 and
   calls `r->fn(r->ctx, 0)` (:84) on the **new** row, before `jobs_row` has written
   `g_now->last` / `left` (:253-254) and before `added` has become `n`.

Failing inputs:
- `jobs_row(live_band, n = 1, finish, ctx)` (which is exactly what
  `Scene_RowBands` returns for a small/odd-clipped frame or a single-band desktop
  row): the stale item reads `r->last == NULL` (:85) and `added = 0` (:86), increments
  `done` 0→1 (:89) without calling `finish`, and returns. Then `jobs_row` sets
  `last = finish`, `left = 1`, and `PAL_Jobs_Add(1)` sets `added = 1`, `ready = 1`.
  `taken` is already 1, so no further item runs. `finished()` is false forever
  because `left == 1`; `finish`/`live_finish` and `present` **never run**, and
  `PAL_Jobs_Wait`/`jobs_wait` spins/blocks. (The function has already run once,
  but the `done` count and the last hook disagree.)
- For `late_item` world rows (`PAL_Jobs_Open(late_item, NULL)` at scene.c:302), the
  stale item is taken with index 0 before `g_late->item[0]` / `face[]` / `vert[]`
  have been filled. `late_item` (scene.c:252-268) then indexes stale/uninitialized
  `g_late->item[0]` (e.g. `it->face`/`it->after` from the previous frame) and can
  dereference an out-of-range face/vertex or spin on a stale `baked[after]`.

Why the current wake-up does not fix it: no cross-thread ordering relation forces
the helper's `ready` load to be fresher than an old value when it reads old; the
following `taken` load comes from the new reset, so the two loads describe two
different rows. A safe pattern is to load `ready` with acquire/seq_cst **before**
loading `taken`, or load `taken` with acquire and re-check `ready`, or make the
reset a single generation/token check. This needs a fix before shipping: it is
reachable on every row transition (the helper is looping `take()` on the old row
exactly while the game reopens it) and the target is weakly ordered ARM11.

### F2 — HIGH — On 3DS (`SCENE_BAKE_BUDGET != 0`), `g_over.hit` is cleared by a second `scene_cached_surface` call, so `scene_relight` mutates a cached surface the previous picture is still reading
Files: `src/engine/scene/scene.c:859`, `src/engine/scene/scene.c:924-931`,
`src/engine/scene/scene.c:2783-2796`, `src/engine/scene/scene.c:1156-1169`,
`src/pal/n3ds/Makefile:33`

`scene_cached_surface` sets the single global `g_over.hit` from the entry's **old**
stamp and then bumps `e->stamp = ++s_munge_stamp` (scene.c:859-860). With
`SCENE_BAKE_BUDGET = 0` (desktop), `scene_mip_now` short-circuits before calling it
(scene.c:929), and the explicit call at scene.c:2789 is the only lookup, so `hit` is
correct. On 3DS the Makefile forces `SCENE_BAKE_BUDGET=(64u*1024u)`, so
`scene_mip_now` calls `scene_cached_surface(map, face, mip, &unused)` at :929 for
the requested mip; if the surface is cached it sets `g_over.hit` correctly and
bumps the stamp to the current frame (> `g_over.to`). `scene_face_texels` then
calls `scene_cached_surface` **again** at :2789; the entry stamp is now the newly
bumped value, so :859 recomputes `hit = false`. `scene_relight` (:2790) therefore
takes the unprotected in-place path.

Concrete failing input: previous frame's `SceneRow` (still in flight on the helper
because `may_leave()` is true and `phase_render` skipped `PAL_Video_GetFramebuffer`,
engine_frame.c:872-876 / :983) contains a `RowFace` whose `Ren_Texture.pixels` points
at a cached `s_munge_entries[(face,mip)].surface`. In the next frame the same face/mip
is looked up while a dimmer/moving light changes a cell: `scene_relight` writes the
surface in place (`Munge_BakeCells(now, ...)` with `e->surface`, scene.c:1190-1191) while the
helper's `row_draw_band`/`Proj_DrawFaceBlended` reads `f->tex.pixels` (scene.c:2320).
Result: torn/wrong texels or a read racing a write (undefined behaviour) on 3DS only.
The intended protection (`g_over.hit && row_waits()` -> copy + `row_bury`, scene.c:1156-1166)
never triggers in this build configuration.

Note: even with the fix, the first lookup in `scene_mip_now` is what should be used
for `hit`; do not recompute it from the bumped stamp.

### F3 — MEDIUM — Zone inline purge frees texture pixel blocks without calling `Tex_OnChange`, while helper row/late items hold raw `Ren_Texture.pixels`
Files: `src/engine/zone/zone.c:705-755`, `src/engine/zone/zone.h:66-72`,
`src/engine/tex/tex.c:472-478`, `src/engine/tex/tex.c:579`, `src/engine/tex/tex.c:604-616`,
`src/engine/world/world_effects.c:299-303`, `src/engine/scene/scene.c:331-336`

`Tex_Load` puts the whole texture blob in a purgable zone block
(`Zone_TagAlloc(..., ZONE_TAG_PURGABLE, &tex->pixels, ...)`, tex.c:579); the `Tex`
handle and `tex->mip[i].pixels` are permanent/stale pointers. `zone_tag_malloc_core`
destroys blocks with `tag >= ZONE_TAG_PURGABLE` inline during any allocation scan
(zone.c:714-716, 726-732): it calls `zone_free_block`, which nulls the owner slot
`tex->pixels` but does not invoke `Tex_OnChange`. Only `Tex_Load` (tex.c:476-477)
and `Tex_Free` (tex.c:609-610) call the hook; a purge from another allocation does
not.

Concrete interleaving: frame N's overlay row is in flight on the helper; it holds a
`RowFace`/`RowSprite` `Ren_Texture` copied from a texture's mip pixels
(scene.c:326-366, 2272-2278, 2312-2321). During frame N+1's game tick (while the helper is
still drawing the bands) a moving polyobject calls `cell_add` ->
`Zone_TagAlloc(..., ZONE_TAG_LEVEL, ...)` (world_effects.c:302-303). If the 16 MiB
zone (config default, `CONFIG_DEFAULT_ZONE_MB`) needs space, the inline purge frees
one or more texture pixel blocks (tags 10). The helper continues reading the freed
`f->tex.pixels` in `Proj_DrawFaceBlended`/`Sprite_FillQuad` (scene.c:2320, 2357-2414).
`Tex_Load`/`Tex_Free` hooks do not cover this path. (The same applies to a
`LateFace`/`LateBake` item queued on the job row, which also stores a copied
`Ren_Texture`.)

Reachability depends on zone pressure (requires a Zone allocation that scans past
purgable blocks while a row is in flight); on 3DS the zone is 16 MiB by default and
textures are large, so this is plausible. Even in the quiet case, the ownership
comment in tex.c:611 relies on purge nulling `tex->pixels`, but the copies in row
items are raw pointers and cannot see that nulling. Severity MEDIUM (UAF/heap
corruption, triggered under memory pressure). Marked unverified at runtime.

### F4 — MEDIUM — `jobs_quit()` leaves work behind and disables all the waiting paths (`H.up = 0`), so pending items/`last`/`later` can be silently lost and a concurrent `PAL_Jobs_Open` reuses a row the helper is still inside
Files: `src/pal/common/jobs.c:140-146`, `src/pal/common/jobs.c:156-165`,
`src/pal/common/jobs.c:188-206`, `src/pal/common/jobs.c:211-218`,
`src/pal/common/jobs.c:221-242`, `src/pal/common/jobs.c:244-256`,
`src/engine/scene/scene.c:2379-2388`

`jobs_quit` sets `H.up = 0` and `H.quit = 1` and signals; it neither drains the rows
nor waits for the helper to return from `take()`'s current item. After that:
- `PAL_Jobs_Wait` (:221-225), `PAL_Jobs_Settle` (:227-235) and `jobs_later_wait`
  (:180-183) become no-ops because they are guarded by `H.up`. Any item already
  added but not taken (`ready > taken`), any `last` hook (row `left == 1`), and any
  pending `H.later` function are never completed.
- `PAL_Jobs_Add` with `!H.up` (:211-214) executes only the *new* `n` items starting
  at `g_now->added`; items between `taken` and `added` are skipped forever, and
  `last` is never called.
- `PAL_Jobs_Open` with `!H.up` (:196-197) skips `wait_for`, resets `ready/done/fn/ctx/
  last/added/taken` while the helper may still be executing an item for the old row
  (or about to load `r->fn`/`r->ctx` at :84). The helper then reads `r->last`/`r->added`
  (:85-86) from the reset row, or executes the new `fn` for an old item index.
- `PAL_Jobs_Helper()` returns 0, so `row_height`/`row_bands` (scene.c:2379-2388)
  change from `ROW_BAND` (32) to `clipY1+1` (200) for an already-enqueued 7-band
  row; if the helper still grabbed an item, `turn >= bands` makes turns 1..6 look
  like a second turn with `clipY0 = (turn - 1) * 200`, mis-clipping items.

Concrete failing input (API-level): `PAL_Jobs_Open(f); PAL_Jobs_Add(4);` while the
helper has taken item 0, then `jobs_quit()`; later `PAL_Jobs_Open(g);` (without
`PAL_Shutdown`/join) resets the row under the helper and loses items 1..3 and the
`last` hook. Production `helper_stop` currently calls `jobs_wait()` before
`jobs_quit()` (pal_n3ds.c:288-289), which masks this in the normal shutdown path,
and `PAL_FatalError` also waits; but the API/contract of `jobs_quit` (and any
future error path or restart) is unsafe. Severity MEDIUM.

### F5 — MEDIUM — `helper_stop()` ignores a timed-out `threadJoin` and then `threadFree`s a possibly running thread
Files: `src/pal/n3ds/pal_n3ds.c:284-293`

```c
jobs_wait();
jobs_quit();
threadJoin(g_helper, 1000000000ULL);   /* return value ignored */
threadFree(g_helper);
```

`threadJoin(thread, timeout)` returns whether the thread actually exited. On timeout
(1 s) the helper may still be executing a row item (`row_draw_band`/`Proj_DrawPieces`,
or the second-turn spin at scene.c:2404, or a prepared `finish`/`present`), and
`threadFree(g_helper)` releases its stack/thread control block. The next instruction
or interrupt executes on freed memory (stack UAF / fault), and `gfxExit()` follows
in `PAL_Shutdown` while the helper may still call `gfx` from `present()`. The timeout
is plausible on a stalled scheduler, a long `present()`/`gfxSwapBuffers`, or any
future `jobs_quit`-with-work path. Ignoring the join result and freeing
unconditionally is a defect; either retry/loop, assert/log and leak, or force a
synchronisation instead of `threadFree` on failure.

### F6 — MEDIUM/LOW — `engine_sync_naturals` twin cache is invalidated only by `Console_CvarCount()` / `g_scripts_new`, not by console re-init identity
Files: `src/engine/engine_subsystems.c:1129-1157`, `src/engine/console/console.c:122-143`,
`src/engine/console/console.c:266`

`twin[]` stores `ConsoleCvar *` pointers computed by `Console_FindVariable` when
`g_scripts_new` is set or the cvar **count** changes (:1137-1142). It does not
re-resolve by name each call and does not observe `Console_Init`/`Console_Shutdown`
except through the count. `Console_Init` memsets `g_cvars` and resets `g_ncvars = 0`
(console.c:122-136) and `Console_Shutdown` resets `g_ncvars = 0` (:138-143), so if
the console is re-initialised and the same number of variables is registered in a
different slot order/with different names while `g_scripts_rpc` is unchanged:
- `cvars` (cached old count) == `Console_CvarCount()` (new same count) and
  `g_scripts_new` is 0, so `twin` is not refreshed;
- `twin[i]` then points to a `ConsoleCvar` at that static slot which now holds a
  **different variable** (same array address, different name/value). The loop at
  :1146-1156 reads that wrong cvar's value into `World_SetNatural(name, con)` and
  writes the world's natural back into it via `Console_SetFloat(c, vm)`.

Concrete failing input: register 1 cvar `"A"` (count 1), sync a script nat `"A"`
(twin[0] -> slot 0); call `Console_Init()`; register 1 cvar `"B"` (count still 1);
call `Engine_ShareNaturals()` -> `twin[0]` still points to slot 0 (now `"B"`), so
nat `"A"` gets `"B"`'s value and `"B"` is overwritten from world `"A"`.

In the shipped engine `CON_Init` registers a fixed deterministic list in the same
order, so a plain engine restart re-creates identical names in identical slots (and
`PC_Init` sets `g_scripts_new = 1` at engine_subsystems.c:764, forcing a refresh).
The failure needs a console re-init with a changed slot mapping/order or a
same-count different set, which is possible for tests/direct API use and for any
future dynamic cvar re-registration (e.g., level-defined `set_rule` variables, which
are appended at engine_level.c:904 and not re-added with identical order after a
re-init). Marked reachability-limited, not a normal single-run crash. Also note
`g_nat_seen`/`g_nat_shadow` are never cleared on `g_scripts_new`, which is a
pre-existing issue but makes a new script object inherit "seen" values if the world
nats reset.

### F7 — LOW (unverified reachability) — `PAL_Video_Init` writes `vid.pal` before `jobs_wait()`, racing an in-flight `present`; video re-init also leaves `phase_render`'s `asked`/`dst` stale
Files: `src/pal/n3ds/pal_n3ds.c:396-411`, `src/engine/engine_frame.c:863-876`

`PAL_Video_Init` fills `vid.pal` at :401-402 *before* calling `PAL_Init()` (:404) and
`jobs_wait()` (:405). `present()` on the helper reads `vid.pal` (pal_n3ds.c:495-515)
while converting the previous frame; a second `PAL_Video_Init` (or a video re-init
while a picture is pending) can overwrite palette entries during that read.
In the engine lifecycle `PAL_Video_Init` is called once and `R_Shutdown` frees the
framebuffer after `jobs_wait`/`PAL_Video_Shutdown`, so I did not find a shipping
re-init path. In `engine_frame.c`, `asked`, `dst`, `stride`, `height` are function
statics (:863-864) that are not reset by `PAL_Video_Init`/`Shutdown`; if a platform
or test re-inits the video surface while `asked == 1` and `may_leave()` is true, the
next `phase_render` skips `PAL_Video_GetFramebuffer` (:872-876) and uses a dangling
`dst` in `g_later->dst`/`live_blit`. Marked unverified for shipping 3DS because
there is no re-init path in `Engine_Main`; still a latent contract bug for any
backend that re-inits video.

### F8 — LOW — `PAL_Video_ReadPixels` does not wait for the unfinished picture (no engine caller found)
Files: `src/pal/n3ds/pal_n3ds.c:575-584` (short read of `vid.fb` without `jobs_wait`)

Every other read/write of `vid.fb` (`GetFramebuffer`, `PresentSubRect`,
`PAL_Video_Shutdown`, `PAL_Video_SetPalette`) calls `jobs_wait()`. `ReadPixels` reads
`vid.fb` directly, so a caller using it as a screenshot path while a `later` row is
being finished (`live_finish` -> `live_blit` into `vid.fb`, possibly on the helper)
can observe a torn frame or race with `live_blit`. I found no engine call to
`PAL_Video_ReadPixels` in the tree (screenshots use
`PAL_Video_GetFramebuffer`, which waits, at engine_script.c:316), so this is a
latent API defect rather than a reachable engine bug. Severity LOW.

### F9 — LOW — `N3ds_SecondCore` remains set when the helper thread cannot be created
Files: `src/pal/n3ds/pal_n3ds.c:272-278`, `src/pal/n3ds/pal_n3ds_audio.c:137-140`

`N3ds_SecondCore = 1` is set before `threadCreate(helper_main, ...)`; if
`threadCreate` fails, `jobs_quit()` is called but `N3ds_SecondCore` is not cleared.
`dsp_up` then creates the audio feeder on core 1 (priority 0x18) even though the
drawing helper never started. Functionally the APT time limit was granted, so this
is not a crash; it is only a state inconsistency (the variable's documented meaning
is "threads may run on the system's core", and at least the audio thread does, so
arguably intentional). Noted for completeness.

---

## What I checked and found right

### Jobs / wake-ups / `last` / row reuse (jobs.c)
- **Wake-up protocol** (`jobs_run` :109-131, `wake` :134-137, `wait_for` :156-165):
  `H.asleep` uses `atomic_exchange` on the waker side and the helper stores `asleep = 1`
  then rechecks `later/quit/any()` before `AWAIT`. With C11 seq_cst atomics (the
  implicit default for the other operations and the RMW exchange) the store/load
  cycle prevents the classic lost wake-up; `SIGNAL` on `g_wake` is one-shot and
  stale signals only cause a harmless recheck. `wait_for` sets `H.waiting = 1`,
  rechecks `finished()`, and the worker sets `done`/`left` with seq_cst ops before
  loading `waiting`, so the `done/left` vs `waiting` pair is ordered in the same
  way. **Caveat:** this reasoning relies on seq_cst/exchange semantics for the
  `H.asleep` flag and `done`/`left`; the `take()` initial `taken`/`ready` pair is
  *not* protected this way (F1).
- **`last` run once**: for a `jobs_row` row, `PAL_Jobs_Add(n)` is called once after
  `last`/`left` are set (:253-255), so `r->added` is stable while items run; only
  the item whose `fetch_add(&r->done, 1)` returns `added - 1` invokes `last` (:89-91).
  Two concurrent workers get distinct RMW results; `left` is set to 0 only after
  `last` returns (:91), and `finished()` requires `!left` (:153-154), so `Open`
  cannot reset `ctx` while `last` is still running. For `last == NULL`, `added` is
  forced to 0 (:86) so the condition `== 0` is never true and `last` is never
  called. The exception is the stale-take path F1 (n=1 -> `last` never runs).
- **`row_height`/`row_turns` use `PAL_Jobs_Helper()`**: on desktop (`H.up == 0`)
  both `row_draw` and `Scene_RowBands` see one band of the full height, and on 3DS
  both main and helper see `ROW_BAND` (since `PAL_Jobs_Helper()` returns the global
  `H.up`, not "am I the worker"), so the band count computed in `Scene_RowBands` and
  consumed in `row_draw_band` matches (absent F4's `H.up` transition while a row is
  pending). I verified `PAL_Jobs_Open` sets `H.old` to the *previous* `g_now` before
  switching rows (:194-195), and `PAL_Jobs_Settle` waits both `old` and `g_now`
  when their `last != NULL` (:170-175), which matches the two-row alternation I
  traced through frames N/N+1 (late row reuse when `last == NULL`, switch when a
  previous `last` row is unfinished). I also checked the existing
  `src/pal/tests/jobs_selftest.c` (test_rows/test_beside/test_wake) covers the
  single-row and two-row happy paths.
- **`PAL_Jobs_Open` reset order** sets `ready = 0` before `taken = 0`, so an already
  in-flight old item is accounted before the row can be taken again; the remaining
  weakness is the stale-read/reorder window in F1, not a missing `done`/`left`
  guard for normal finish.
- **`jobs_start`/`jobs_quit` on the normal 3DS path**: `helper_stop` drains with
  `jobs_wait()` before `jobs_quit()`, and `threadCreate` failure calls `jobs_quit()`
  before any work is queued; so the normal shutdown path does not hit F4 (F4 is the
  API/early-quit hazard).

### Bands, gate, clipping and depth borders
- **Band height and depth blocks**: `ROW_BAND = 2 * SCENE_ZROWS` (scene.c:2262) =
  32 rows while depth blocks are 16 rows. Bands begin at multiples of 32, so the
  blocks `b = y/16` touched by a band are disjoint from neighbouring bands; I traced
  `row_draw_face` -> `scene_depth_ready` for bands 0/1/2 (`0..31` -> blocks 0,1;
  `32..63` -> blocks 2,3; `192..199` -> block 12). `row_bands` uses
  `(clipY1 + rows) / rows` (ceil), including odd/last heights (clipY1=199, rows=32
  -> 7 bands covering 0..223, last band clipped back to 199). `row_draw_band` sets
  `ds.clipY0 = band * rows` and clamps `ds.clipY1` to `clipY0 + rows - 1`
  (scene.c:2405-2407).
- **Items not missed/drawn twice across bands**: `row_add` inflates each item's
  `y0`/`y1` by ±1 and clips to `[0,h]` (scene.c:2528-2529); `row_draw_band` includes
  an item if `it->y0 <= ds.clipY1 && it->y1 >= ds.clipY0` (:2412), and actual
  drawing clips to the band: `Sprite_FillQuad`/`spr_fill_convex` clamp y to
  `ds->clipY0..clipY1` (sprite.c:972-985, 1074-1150), `Proj_DrawPieces` builds
  edges with `edges_build(..., ds->clipY0, ds->clipY1)` (project.c:770-785,
  1280-1300) so a piece outside the band never becomes live, and `row_draw_line`
  filters `py` by the band clip (scene.c:2342-2347). Conservative overlap can put
  one item in two adjacent bands, but each band paints only its disjoint row range,
  so no row is painted twice. I checked `scene_effect_line` passes `row.y` sorted
  (`i = row.y[1] < row.y[0]; row_add(..., row.y[i], row.y[!i])`, scene.c:3897)
  and `row_draw_line` divides only when `row.n > 0` (:2336-2348).
- **Gate/second turn**: `row_turns` doubles bands when `gate != 0`
  (scene.c:2390-2420); first-turn bands always `fetch_add(&r->came, 1, release)` at
  the end (:2416-2417), even if no items match, and second-turn bands spin on an
  acquire load of `came` (:2404) before drawing items from `gate` onward. Since
  each turn's start is ordered by the `taken` CAS (turn index) and the release/acquire
  on `came` covers all first-turn writes before any second-turn band reads the
  final counts, I did not find a missing/duplicate row or a lost count update for the
  normal path. The only hazard is F4's `H.up` change altering `bands` after launch.
- **`Proj_DrawFaceCovered` coverage/run_columns**: I verified `live[]` is unchanged
  from `y` to `until` (`until` is the minimum live edge `last` and the first
  non-live edge `first - 1`, project.c:1012-1023), so the endpoint-based column
  bounds in `run_columns` (:872-886) conservatively bound every row in the run;
  `row_bounds` clips to `ds->clipX`; horizontal edges get `first > last` in
  `edges_build` (:784-790) and are never live, avoiding division by zero in
  `row_cross`/`run_columns`. Deferred pieces store `a,b` and the deferred path
  computes `row_uv` in `Proj_DrawPieces` (project.c:1065-1130) before
  `draw_piece`; `far_note` only needs depth fields, which are set.
- **`scene_depth_span` early return** (`if max(w0,w1)*1.00003 < far return`,
  scene.c:1846-1856): the `far` tile value is `ProjFar.least` (the *minimum* 1/w
  world depth in the row-tile, project.c:817-830), so the condition means the whole
  span is behind every world span in the tile, including the coverage owner of each
  pixel; skipping z update is sound. I also checked `scene_depth_under`'s new `scene_depth_ask` path
  (`scene.c:2141-2149`), which returns the same initial "whole rect behind world" rejection
  as the old `scene_depth_ready` and defers actual block fill to `row_draw_face`
  per band.
- **Depth double buffer**: `row_turn` switches `g_row` and `g_depth` together
  (scene.c:2492-2503), and `scene_depth_begin` stores `zUser = g_depth` in the
  `Ren_DrawState` copied into `SceneRow` (`row_begin` scene.c:2505-2518). Next frame's
  `scene_depth_clear` therefore clears the other buffer while the previous row's
  bands still use their copied `ds.zUser`; `Scene_FlushMungeCache` waits rows via
  `scene_draw_now`/`Tex_Free` before `scene_depth_free` (scene.c:669-682).

### Overlay where 0 is clear
- I checked the claim that HUD/text never write colour 0 into `Unfinished.over`
  (`live_finish`, engine_frame.c:815-828). Status bar `blit` skips `v == 0` in both
  the new fast path and the slow path (`hud_statbar.c:63-78`); `fill` uses
  `BAR_INK=0x8c` and `SELECTED_INK=0xe9` (:10-11, :167-229); `number`/`art`/`icon`
  go through the same skipping `blit`. `Text_Draw` skips `px == 0` (text.c:153-155),
  so `ink = -1` writes only nonzero glyph pixels; `engine_statbar` installs
  `Menu_Font()` with ink `-1` (engine_subsystems.c:1795). Default placeholder
  inks are 13/13/13/8/2 (hud.h:166-169), nonzero; `Hud_SetStyle` has no engine
  caller outside tests. `Hud_DrawIconPlaceholder` writes only its edge ink, and
  `Hud_DrawIcon` uses `Hud_DrawGlyph(..., -1)` which routes through the same
  `v == 0` skip (hud_icons.c:175-213). `Hud_PddDraw` (only relevant if the PDD
  panel is ever drawn on the over layer) also skips zero in `blit` (hud_pdd.c:183-197)
  and uses fill `0x10`/`0x8c` (:339, :415), with the `S_MID` art probe returning 0
  if missing. `ConsoleUI_Draw` is only called when `ConsoleUI_IsOpen()` and
  `may_leave()` is false, so it never draws into `over`. `Hud_DrawStatbar`'s new
  1:1 `blit` fast path (`dw == g->width`, `hud_statbar.c:64-74`) indexes `row[x]`
  with the same mapping `x * g->width / dw == x` as the slow path and clips
  `x0 < 0` / right edge correctly; I found no out-of-bounds or colour-0 write.
- `live_finish` leaves pixels where `over` is 0 intact and copies only nonzero
  bytes; main writes `over` before `PAL_Jobs_Add` (release) and helper reads it
  after acquire, and `over` of the next frame is the other `Unfinished` slot.

### Name caches (console / prims / world_msg)
- **`Console_FindVariable`** (console.c:237-256): cached index is accepted only
  if `i < g_ncvars` and the stored name still case-insensitively equals `name`;
  it stores only indices <256 (else 0), so after `Console_Init`/re-registration a
  stale slot can only hit if the slot now holds a variable with the queried name,
  which is the correct result; duplicate names are rejected by `con_add_cvar`.
  `name == NULL` returns before dereferencing `at`.
- **`PcodePrims_FindByName`** (prims.c:568-588): cache hit rechecks the name via
  `prim_name_eq`, `g_prims[i].name` is non-NULL for registered entries, duplicate
  names are rejected by `prim_register` (:495-515), and `PcodePrims_Reset` sets
  `g_prim_count = 0`, so after a reset/re-register a stale index either points to
  a different name (miss -> scan) or the same name (correct primitive). The
  `uint16_t` index is within `PCODE_PRIMS_MAX`.
- **`world_msg.c nat_index`** (world_msg.c:41-64): resets its `last[]` slots when
  `w->object` changes and re-validates the cached index against
  `natCount`, `PC_NATS_MAX`, non-NULL name, and case-insensitive equality; after
  script unload/reload a reused object address can only produce a hit when the new
  nats table has the same name at that index, which is the correct index (subject
  only to duplicate nat names, which the object loader does not appear to permit
  and which I did not verify for arbitrary malformed blobs).
- **`engine_sync_naturals`** is the one cache that trusts raw pointers keyed only
  on count / script-new; see F6.

### State read by the previous picture while the game advances
- **Textures rebaked/freed**: `scene_munge_cache_put` calls `scene_draw_now()`
  before freeing an overwritten surface (scene.c:791-815); `scene_munge_cache_trim`
  calls `scene_draw_now()` before evicting (:776-789); `scene_munge_cache_free`
  calls it at entry (:560-567); `scene_relight` copies/buries or settles under
  `g_over.hit && row_waits()` (:1169-1177) — **except** the 3DS budget double-call
  bug F2. `scene_draw_now` waits `row_settle` (PAL_Jobs_Settle), draws the current
  row via `row_draw` -> `late_end`/`late_wait`, then `late_wait`; `row_draw_band`
  only touches memory owned by its row and textures whose `Tex_Free`/`Sprite_Free`
  hooks wait first. The Zone purge path is the gap F3.
- **Palette**: `PAL_Video_SetPalette` calls `jobs_wait()` before changing
  `vid.pal`; `Engine_ApplyPalette` is called before `phase_present` (engine_frame),
  so `present()` on the helper never reads a half-changed palette in the normal
  path. `present()` itself uses `vid.pal` read-only; `PAL_Video_Init`'s pre-wait
  palette write is F7. `EngineScript_Present` screenshots use
  `PAL_Video_GetFramebuffer` (engine_script.c:316), which waits.
- **Translation tables / colormap**: loaded once by TEX_Init, read-only until
  TEX_Shutdown; `Tex_Shutdown` calls `Scene_FlushMungeCache` (which waits rows via
  `Tex_Free` hooks / `scene_draw_now` / `row_free`) before freeing tables. Row
  draw reads `Tex_TransTBL()`/`Tex_Colormap()` on the helper; row items copy the
  `Ren_Texture` and `trans`/`colormap` pointers, not the tables' contents.
- **Liquid tables**: `Tex_LiquidImage` alternates two buffers based on
  `q->warped` (liquid.c). With the engine's one-in-flight-picture invariant (the
  next `PAL_Video_UpdateAfter` runs `system_turn` -> `jobs_wait` before queueing a
  new row, and a non-later frame waits via `PAL_Video_GetFramebuffer`/line 994
  `GetFramebuffer` before `Scene_RenderMap`), a previous row can only reference the
  previous `warped` buffer while the current frame writes the other; a frame that
  does not change the liquid phase early-returns on `memcmp(at, q->at)` without
  rewriting. `Tex_LiquidFlush` is called from `Scene_FlushMungeCache` after
  `scene_munge_cache_free`'s `scene_draw_now` (:670-674). I did not find a path
  that advances the liquid twice between two waits.
- **Sprites**: `spr_drop` calls `g_onDrop` before freeing a sheet, and `scene_render`
  installs `Sprite_OnDrop(scene_draw_now)` (scene.c:4615), so cache eviction during
  the next frame waits `row_settle`/`row_draw`/`late_wait` before the free. The
  `scene_draw_sprites`/`scene_draw_actors` passes run after `late_end`, and
  `Sprite_FillQuad`/`spr_corners` in the row use the copied `SpriteQuad` corners,
  texture pointer and `tint`/`trans`/`colormap` pointers; tint tables are static
  and loaded once.
- **Entity data**: `scene_draw_entities` copies everything the row draws into
  `RowSprite` (quad, texture pointer, tint/colormap/trans), `RowFace` (verts, tex,
  under, mode), `RowBox` (box inks/coords) and `RowLine` (x/y/r/color); the helper
  does not read `EntityPool`/actor/script state. `scene_record_drawn` reads counts
  only when stats/verbose is enabled, and verbose forces `g_leave = 0` (scene.c:4608-4609)
  so the row is drawn synchronously before recording; with `g_leave = 1` the
  entities' stats are not recorded.
- **Level change / save / menu / movie / screenshot**: `MAP_Shutdown` ->
  `Scene_FlushMungeCache`: `scene_tex_cache_free()` triggers `Tex_Free` ->
  `scene_draw_now` if any texture exists, and `scene_munge_cache_free()` calls
  `scene_draw_now()` unconditionally (:560-567) before freeing surfaces/running
  `Tex_LiquidFlush`, `Sprite_FlushCache`, `scene_depth_free` and `row_free`
  (:669-682); `row_free` detaches the `Tex_OnChange`/`Sprite_OnDrop` callbacks.
  `Engine_SwapMap` calls `MAP_Shutdown` before tearing down world state. Save and
  stats walk entity data on the main thread (row items have copies). Menu / map-null
  / console frames have `may_leave() == false`, so `phase_render` calls
  `PAL_Video_GetFramebuffer` (jobs_wait) before drawing into `live_fb` or `dst`.
  Movies (`engine_flic.c`, `engine_demo.c`) call `PAL_Video_GetFramebuffer` before
  drawing frames; `Engine_ApplyPalette` / `PAL_Video_SetPalette` wait. Screenshot
  utility uses `PAL_Video_GetFramebuffer` and `Tex_PresentPalette` on the main
  thread after the frame's row is waited. `PAL_Video_ReadPixels` is the exception
  (F8).
- **Double-buffered `live_fbs`/`g_unfinished`**: `phase_render` toggles `live_fb`
  only on `later` frames (engine_frame.c:998-1004), so the previous picture's
  `Unfinished.fb`/`over`/`dst` is the other slot; `phase_present`'s
  `PAL_Video_UpdateAfter` waits the previous row (`system_turn` -> `jobs_wait`) before
  enqueueing the next, so the next reuse of `g_unfinished[i]` happens after the
  finish hook has run. Menu/non-later frames wait the previous picture before
  touching `live_fb`/`dst`. `g_later` is cleared in `phase_present` after the
  queueing call; `g_last` (n3ds) is overwritten only after `system_turn`'s
  `jobs_wait` has run the previous `finish`.
- **`Hud_Draw` / `ConsoleUI_Draw` / `Scene_RowBands` order**: `Hud_Draw(over)` runs
  before `Scene_RowBands` and `PAL_Video_UpdateAfter`; `ConsoleUI_Draw` runs only
  when `!later`. `live_finish` is enqueued as the row's `last` and runs after the
  last band's `done` increment (release/acquire RMW chain), then `live_blit` and
  `present`.

### 3DS specifics
- **Priorities**: `helper_start` creates the helper at priority `0x30` on core 1
  (pal_n3ds.c:275); `dsp_up` creates the sound feeder at priority `0x18` on core 1
  when `N3ds_SecondCore` is set (pal_n3ds_audio.c:137), and `0x18 < 0x30` on the
  3DS (lower number = higher priority), so the sound thread pre-empts the drawing
  helper as the comment claims; the fallback `-2` affinity still uses `0x18`.
  Log thread is `prio - 1` = `0x2f` on `-2` (pal_n3ds.c:248), 4K stack. No priority
  inversion between helper/main (both `0x30`, separate cores). The feeder sleeps on
  `LightEvent` between DSP callbacks, so it does not spin-starve the helper.
- **Helper stack 64K**: worst helper call chain I found is `row_draw_band` ->
  `row_draw_item` -> `row_draw_face` -> `Proj_DrawFaceBlended` (or late_item ->
  `Proj_DrawPieces`) whose `Poly` holds `ProjEdge[PROJ_MAX_SCREEN_VERTS=192]`
  (≈40 B each) + `ProjEdgeTex[192]` (≈48 B each) ≈ 17 KB, plus `row_draw_band`'s
  `Ren_DrawState`/small locals; `Munge_BakeCells` adds only ~2 KB (`top/drop` arrays
  of `MUNGE_MAX_SAMPLES`), `present` uses static `row[TOP_H]`, and there is no deep
  recursion (`blend_run` recursion depth 1). Main stack is explicitly
  `__stacksize__ = 256 * 1024` (main_n3ds.c:17). I found no path within 64K; the
  frame sizes are ~18 KB worst case with >40 KB headroom (not runtime-measured).
- **`aptMainLoop` / HOME**: `system_turn` now calls `jobs_wait()` before
  `aptMainLoop()` (pal_n3ds.c:547-549), so the helper is idle whenever APT's main
  loop runs; `PAL_Video_UpdateAfter` starts the next row only after `system_turn`
  returns. `PAL_Video_PresentSecond` calls `jobs_wait()` before writing the bottom
  screen (pal_n3ds.c:598), and `PAL_FatalError` calls `jobs_wait()` before its APT
  loop (:348). `Engine_SecondScreen` runs before `PAL_Video_UpdateAfter` in
  `phase_present`, but any `PAL_Video_PresentSecond` it reaches waits first; its
  `draw_pdd` sprite loads are covered by the sprite-drop hook. The helper is
  therefore not drawing while `aptMainLoop`/HOME processing runs (apart from the
  general OS suspension of both cores).
- **Audio on core 1**: verified the `N3ds_SecondCore` gate and priority as above;
  the only wart is F9 (flag remains set if helper creation fails).
- **`threadFree` after timed-out join**: F5.
- **`N3ds_SecondCore` gating**: `dsp_up` runs after `R_Init`/`PAL_Init` in the
  subsystem order (renderer index 4 vs audio index 9), so `N3ds_SecondCore` is
  already set when the first sound thread is created; a failed helper creation
  leaves it set (F9).

---

## Out-of-scope/parity note (not a two-processor finding)

- `src/engine/scene/actor_fx.c:456-461` changes `net()` from drawing the original
  segment (`glow + 0xa4`) then the displaced segment (`glow + 0xa8`) to drawing the
  displaced segment first and the original second, and `FX_JUMP` from a distance
  threshold to `64 + Σ(2|vel|dt − |Δ|)` (actor_fx.c:528-532). With high reported
  velocity a teleport can leave `r >= 0` and skip the reset that the old 512-unit
  threshold would have triggered; the line z-order also reverses. I did not treat
  this as a two-core defect (it is deterministic single-thread visual parity), but
  flag it as an unverified parity risk if byte/visual parity is the goal.

---

## Resolution (coordinator, after the audit)

| Finding | Result |
|---|---|
| F1 | **Fixed**, and wider than described: the helper can also be stopped between its look and its claim for a whole row, which no load order helps against. `ready` and `taken` now carry the row's number. `jobs_selftest` stops the helper there (`JOBS_PAUSE`); 4 checks fail without the fix. |
| F2 | **Fixed**: choosing the mip only looks (`scene_cached_entry`) and does not count as a use. `engine_twocores_selftest` now runs two places with the 3DS's bake budget; without the fix MISSION's pictures differ from frame 75 on. |
| F3 | **Fixed**: `Zone_OnPurge` is called before any purgable block goes; `Tex_OnChange` sets it. Checked in `test_zone`. |
| F4 | **Fixed**: `jobs_quit` finishes the work first. |
| F5 | **Fixed**: the join has no time limit; the helper has nothing left to do by then. |
| F6 | **Fixed**: `CON_Init` makes `engine_sync_naturals` look for its variables again. |
| F7 | Palette: **fixed** (waits first). The statics in `phase_render`: no change, video is set up once. |
| F8 | **Fixed**. |
| F9 | No change: the flag says that threads may run on that core, which is so. |
| Note on `actor_fx.c` | Deliberate, see `actor-effects.md` F1 and F2. |

After the fixes: address, undefined-behaviour and thread sanitizers clean on five maps with the bake budget on.
