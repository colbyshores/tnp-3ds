# Verification — day-fixes

Model: deepseek-v4.1-flash (exact model ID `litellm/deepseek-v4.1-flash`).
Scope: adversarial read-only audit of `evidence/change.diff` against
`evidence/tnp_decompiled.c` and `evidence/SCRIPTS.RPC` (via `evidence/rpc_dis`).
Only this file was created; no source file was edited. Temporary test binaries were
built under `/tmp/kilo/verify` from the unmodified sources.

## Findings

### F1 — jobs: `added` is not limited to 16 bits; overflow corrupts the row number and can hang `wait_for`
- Where: `src/pal/common/jobs.c:237-238` (`g_now->added += n;` then
  `atomic_store(&g_now->ready, g_now->no | (unsigned)g_now->added)`), with
  `src/pal/common/jobs.c:86-88` (`more()` compares only the upper 16 bits) and
  `src/pal/common/jobs.c:171-185` (`finished()` / `wait_for()`).
- Severity: MEDIUM (latent; API contract, not hit by current callers).
- Concrete failing input: on a fresh row (`no == 0`, `taken == 0`, `done == 0`) call
  `PAL_Jobs_Add(65536)` with the helper up. `ready` becomes `0x00010000`; `more(0,
  ready)` sees upper halves 0 vs 1 and returns 0, so no item is ever taken. `finished`
  needs `done >= added` (0 >= 65536) and stays false, so `PAL_Jobs_Wait()`/`wait_for`
  sets `H.waiting` and blocks in `AWAIT(&g_idle)` forever (line 183). Conversely
  `no=0x00010000` + `PAL_Jobs_Add(65537)` produces `ready=0x00010001`, so item 0 can be
  taken but `done` can never reach 65537; same hang.
- `pal.h` documents only "A row has 65535 items at most" (no enforcement). Current
  production callers are bounded well below this (`scene.c` late items flushes at
  `LATE_ITEMS/2`, row bands are screen-height sized; jobs selftest uses <=512), so I did
  not find a shipped caller that reaches 65536 (unverified reachability in-game).
- What would fix: reject/clamp `n` or widen `added`/row slot; at minimum assert.

### F2 — jobs: 16-bit row number wraps after 65536 `PAL_Jobs_Open` calls on a row; stale claim can match again
- Where: `src/pal/common/jobs.c:59-60` (`unsigned no`, `unsigned ready/taken`),
  `src/pal/common/jobs.c:220` (`r->no += 1u << 16` on `unsigned`, wraps modulo 2^32),
  `src/pal/common/jobs.c:98-104` (pause between the `ready` check and CAS), and
  `src/pal/common/jobs.c:88`.
- Severity: LOW–MEDIUM (requires a helper stall spanning the wrap; wrap period itself
  is short).
- Concrete: each `PAL_Jobs_Open` adds `0x10000`; after 65536 opens of the same `Row`,
  `no` returns to 0. With two scene opens per frame on the same row (late_begin
  `scene.c:4208` + row_draw `scene.c:2461`, both with `last == NULL` so `g_now` does
  not toggle), a 30 fps session reaches 65536 in about 18 minutes of play. Interleaving:
  helper is paused at `JOBS_PAUSE()` (`jobs.c:101`) with `at == old_no | k` (and
  `more(at, old_ready)` true); the row finishes and is opened/reopened 65536 times so
  `no` == `old_no` again, and `taken` returns to `old_no | k` (e.g. k items consumed);
  the resumed CAS at `jobs.c:102` compares only the 32-bit value and can succeed without
  re-evaluating `ready` for the new epoch, claiming `k` even when the new row's
  `ready == old_no | k` (no item `k` exists), or claiming a row that was never validated
  against the new `ready`. `JOBS_PAUSE` is only compiled into
  `src/pal/tests/jobs_selftest.c` via `tests/jobs_selftest_two`, so the existing test
  cannot construct the wrap; I did not observe it on hardware (unverified).
- Also checked: both rows use independent `no` counters and can hold the same number
  (e.g. one open each); that is harmless because `more()` compares only fields of the
  same `Row`. The wrap still defeats the stated invariant "a claim on an old row fails".

### F3 — scene: `g_over.hit` is stale on the fresh-bake branch of `scene_relight`
- Where: `src/engine/scene/scene.c:2786-2805` (caller), `scene.c:861-868`
  (`scene_cached_surface` returns 0 at line 867 without writing `g_over.hit`),
  `scene.c:886-922` (`scene_try_munge` returns 2 after `scene_munge_cache_put`),
  `scene.c:1140-1175` (`scene_relight` reads `g_over.hit` at 1164).
- Severity: LOW (wasted copy/bury, not corruption).
- Concrete: face A is cached and sets `g_over.hit = true`; the next face B is a cache
  miss (`scene_cached_surface` returns 0, leaving `hit == true`), `scene_try_munge`
  bakes/caches B and returns 2, then `scene_relight` sees `g_over.hit == true &&
  row_waits()` at `scene.c:1164` and calls `row_bury()` on B's freshly allocated surface
  and allocates a copy. Safe because line 2804 re-reads `e->surface` into `lit`, and the
  buried surface is only freed after the previous row is settled, but it does needless
  work and can hit `row_bury` budget (`ROW_GRAVES`). No caller other than
  `scene_face_texels` reads `g_over.hit`.

### F3b — face drawn twice in one picture: second lookup gets `hit == false`
- Where: `scene.c:868-869`, `scene.c:2796-2804`; lights/dimmers are collected once
  per frame (`scene.c:4471-4476`, `scene_lights_collect` at 980, `scene_dimmers_run` at
  1030).
- Severity: LOW (verified safe with current callers; latent invariant).
- Concrete: first draw of face F in a picture stamps `e->stamp = ++s_munge_stamp`
  (which is > `g_over.to`), so the second lookup of F in the same picture evaluates
  `e->stamp - from - 1 < to - from` as false even if F was used in the last picture's
  row. `scene_relight` (`scene.c:1145-1147`) then returns because
  `scene_face_light()` has the same sum (dimmers/lights are fixed at frame start), so
  it does not modify the surface in place while the old row is pending. If something
  ever changed a light between two draws of one face in one frame, the second
  `scene_relight` would take the in-place path with `hit == false`; no current code
  does that.

### F4 — reclaim hook is cleared by `EngineDemo_Stop` and not restored
- Where: `src/engine/engine_demo.c:495-498` calls `EntityPool_Init(Engine_EntityPool())`;
  `src/engine/entity/entity.c:494-497` clears `spawnObserver`, `destroyObserver`,
  `observerUser`, and (new) `reclaim = NULL`. The diff restores callbacks + reclaim in
  `ENT_Init` (`engine_subsystems.c:673-675`) and `Engine_SwapMap`
  (`engine_subsystems.c:1308-1310`) only.
- Severity: MEDIUM–LOW (gap in the new invariant; unverified reachable spawn path after
  stop).
- Concrete consequence: after `EngineDemo_Stop` returns, any `Entity_Spawn` that hits a
  pending-destroy slot uses the fallback `Entity_Destroy` (`entity.c:538-540`) instead of
  `engine_destroy_entity`/`World_DestroyActor` (0x402660), so the pending actor's
  weapon/item chains (0x140/0x138) stay live and a pending subactor stays linked. I
  checked the normal continuations: `EngineDemo_Play` calls `play_begin` ->
  `EngineLevel_LoadForDemo` -> `Engine_SwapMap` (restores reclaim), a new game/save load
  goes through `swap_map`/`Engine_SwapMap`, and the pool is emptied by the reset; I did
  not find a path that spawns into the engine pool between `EngineDemo_Stop` and the
  next `Engine_SwapMap`, so the actual reachability is unverified. Save loading and
  level changes are covered by `Engine_SwapMap`; `ENTITY_Spawn` tests intentionally rely
  on the `reclaim == NULL` fallback.

### F5 — playerSlot 0 / scripts and entity 0 (behaviour note, no mismatch found in port code)
- Where: `world.c:103` (`playerSlot = -1`), `world_msg.c:220` (`>= 0` + liveness),
  `engine_subsystems.c:1187-1189` (slot 0 accepted), `world_script.c:264-274`
  (`World_ScriptSpawn` reads slot 0's record unconditionally as the spawner),
  `world_level.c:204-206` (level fills from slot 1, slot 0 last),
  `engine_level.c:786-795` / `837,841` (post services run with self 0 after player
  creation in `do_warp`).
- Checked all `playerSlot` uses: only `world_msg.c:220` reads it, with `>= 0` and
  `Entity_IsLive`; other player indices (`hud_player.c:55`, `stat_live.c:92`,
  `stat_write.c:71`, `input.c:544`) use `< 0` guards; `Engine_FindPlayerSlot` uses
  `>= 0` (`engine_subsystems.c:907`); `Engine_RunPlayerThink` always rewrites
  `g_world.playerSlot` (including `-1`) each frame, and `phase_server_update` runs it
  before `World_Tick` (`engine_frame.c:728-731`), so a map swap cannot leave a stale
  slot visible to `World_BeginFrame` in the normal loop. No remaining `/slot == 0/` as
  "nobody" check in the engine was found (grep over `src/engine`).
- Scripts themselves treat entity 0 as a real record: `rpc_dis` shows `company_post`
  (0x465f1) and `proving_post` (0x46be7) do `I_PUSHZ; CALLD prim:spawn`, and
  `World_ScriptSpawn` uses `Entity_At(pool, 0)` origin/yaw (pinned 0x44e320), while
  level services run with self 0 (`World_RunService(w, 0, ...)` in
  `world_level.c:103,181,208,298`, `engine_level.c:790,816,1002,1056`). Therefore if the
  allocator really places the player in slot 0 (the comment at
  `engine_subsystems.c:1187-1188` says a returned-to level is full enough), post
  services run after `player_create` (`engine_level.c:837,841`) and `spawn(0)` will
  spawn their helper at the player's origin/yaw, not at a free slot's zero record. This
  is inherent to the retail self=0 convention (the port cannot change script self) and
  the player entity could already occupy slot 0 before this diff; it is a consequence to
  keep in mind, not a new port arithmetic error.

### F6 — zone purge hook re-entrancy / lifetime: checked, no concrete defect found
- Where: `zone.c:600-601` calls `g_onPurge()` before owner-slot nulling and before
  coalescing; inline purge call sites `zone.c:721,736`; `Zone_Free` `zone.c:647`;
  `Zone_TagFree` `zone.c:925`; `Tex_OnChange` `tex.c:460-464`; `scene_render`
  `scene.c:4624`; `row_free` `scene.c:2638-2647` clears `Tex_OnChange(NULL)`.
- Checked:
  - `scene_draw_now()` (`scene.c:320-323`: `row_settle(); row_draw(); late_wait();`)
    and all its callees in the row/late draw path use no `Zone_*` API. The render lane
    (`src/engine/render/...`, `proj`, `span`, `sprite`, `munge`) has no `Zone_` or
    `PAL_Mem_*` allocation calls; `row_empty`/`row_settle` use `PAL_Mem_Free`
    (`scene.c:2433,2645`) which is libc `free`, not the zone. So the hook does not
    mutate the zone block lists while `zone_tag_malloc_core` holds `rover/end/last` or
    while `Zone_TagFree` holds `next`. (`row_draw` can call `PAL_Mem_Alloc` for row
    memory and `scene_depth_ready` can `PAL_Mem_Realloc`; both are outside the zone.)
  - During the world pass (`scene.c:4208-4279`), `g_row->used == 0` (row_begin is at
    `scene.c:4589`, after the world/sprites/actors passes), so the hook's `row_draw()`
    returns at `scene.c:2456` before `late_end()`; its separate `late_wait()` flushes
    the pending late list safely. During the entity/clear passes where `g_row->used > 0`,
    `row_draw()` draws/settles the partial row; `row_add` itself expects a synchronous
    `row_draw` mid-pass (`scene.c:2528-2543`), and `late_end` only runs after the
    world pass has stopped using `late_draw`. I found no path in the current render
    code where the hook sets `g_late->on = 0` while the world pass can still call
    `late_draw` (the earlier apparent path via `row_draw` is blocked by
    `g_row->used == 0` during the world pass).
  - Helper thread: jobs run `row_draw_band`/`late_item` (draw/bake only), which do not
    call the zone; the hook runs on the main thread and `scene_draw_now` waits for the
    helper through `PAL_Jobs_Settle`/`PAL_Jobs_Wait` (`row_settle`, `late_wait`).
  - Lifetime: `row_free()` clears both `Tex_OnChange` and `Zone_OnPurge` through
    `Tex_OnChange(NULL)`; it is reached from `Scene_FlushMungeCache()`
    (`scene.c:678`), which is called from `MAP_Shutdown` and `TEX_Shutdown`
    (`engine_subsystems.c:441,534`). If `scene_draw_now` runs before any render,
    `g_rows` is zero and the passes are no-ops.
- Caveat (LOW, contract wording): `zone.h:263-265` says the hook "must not allocate or
  free here"; `scene_draw_now` does call `PAL_Mem_Alloc/Realloc/Free` (libc heap, not
  the zone). That is safe for the zone's lists, but the hook is not allocation-free and
  could fail if a caller relied on literal no-allocation semantics; the new test only
  exercises a hook that does nothing to the zone.

### F7 — jobs: `fn/ctx/last/added` publication ordering on ARM11, and `jobs_quit` wait
- Checked `jobs.c:209-228` (`PAL_Jobs_Open`) and `jobs.c:230-240` (`PAL_Jobs_Add`):
  `ready` is stored after `fn/ctx/last/added` in `jobs_row` (`jobs.c:267-276`) and
  `PAL_Jobs_Add` performs the only store that raises `ready` above `taken` after those
  fields are written; the helper's load of `ready` (`jobs.c:99`, acquire) synchronizes
  with that release store, and the CAS (`jobs.c:102`) is acquire, so the plain reads of
  `fn/ctx/last/added` at lines 104-106 are ordered after it. Open's initial
  `ready = no` cannot look claimable because `ready == taken == no` (or, between the
  two stores, the upper halves differ). No publication bug found for weak ordering,
  assuming the 3DS toolchain implements C11 acquire/release atomics on ARM11 as used.
- `jobs_quit` (`jobs.c:160-168`) now calls `jobs_wait()` first. When the helper thread
  was never created (`helper_start` failure path in `pal_n3ds.c`, which calls
  `jobs_quit()` with `H.up == 1`), `jobs_wait` runs `PAL_Jobs_Settle`/`PAL_Jobs_Wait`
  on the caller thread (`wait_for` takes and runs items itself, `jobs.c:179`); with no
  rows set up this returns immediately, and with an open row it drains it, so it does
  not hang merely because the thread is absent. `jobs_later_wait` only blocks on
  `H.later`, which is only set by n3ds `PAL_Video_Update` -> `jobs_later`; the
  `helper_start` failure path calls `jobs_quit` before any `PAL_Video_Update`, so no
  hang there. (Unverified/edge: if `H.later == 1` and no helper thread exists while
  `H.up == 1`, `wait_for(NULL)` at `jobs.c:203-204` would wait forever; I did not find
  a production path to that state. Also `jobs_later` sets `H.fn/H.ctx` without
  ordering/atomic publication; pre-existing, not introduced by the diff.)

### F8 — input: no diagonal normalisation when script-driven matches the original
- Evidence: decomp `0x43d520` (`tnp_decompiled.c` around the 0x43d520 block) adds
  forward (bits 1/2, `+0x28` actor speed + `in_ForwardSpeed`) and sideways (bits 8/4)
  separately, and adds the mouse/pad terms (`param_5/7`, `param_4/6`) afterwards, with
  no normalisation anywhere. `src/engine/input/input.c:576-586` now skips the
  `fwd*strafe` normalisation only when `g_script_driven`, and passes raw `fwd/strafe`
  into `g_intent` (lines 591-595). `CON_Init` sets script-driven unconditionally
  (`engine_subsystems.c:2173`), and `publish_player_commands` (`engine_frame.c:464-495`)
  scales by actor speed / `in_SpeedModifier` as `0x43d520` does.
- Scripts limit the sum: `rpc_dis` gives `StandardAccel @0x8320`, `CrouchAccel @0x8435`,
  `SwimAccel @0x856e`, `EnhancedAccel @0x86ad`, `PlayerJump @0x8b4b`. StandardAccel
  computes `sqrt(fwd^2+side^2+z^2)` and clamps to member 0x0c; SwimAccel/CrouchAccel/
  EnhancedAccel do the same (Enhanced with `1.5 * speed`); PlayerJump caps only the
  forward part to 300, as the original did; `PlayerControl` dispatches to these /
  `PlayerNoGravControl` and the skimmer/cart paths for the non-ground cases.
  `PlayerControl` also retains the
  backward 0.75 scaling (`0x79d8`) and crouch/jump 1/4 scale (`0x79e7`).
- Ladders: no ladder movement routine exists in `SCRIPTS.RPC` or `src/engine`; only
  `LadderTopWaypoint`/`LadderBottomWaypoint`, which just `prim:remove`. Nothing to
  normalize there.
- Note: the non-script fallback still normalises keys only before adding analog
  (`input.c:580-586`); that path is not used by the engine (`g_script_driven` is always
  set by `CON_Init`) and was already non-original. Pad/mouse analog diagonals are not
  normalised in either mode, matching the original's unnormalised addition.

### F9 — are the new tests able to fail?
- `src/pal/tests/jobs_selftest.c:168-196` `test_late_claim` (+ `src/pal/Makefile:99`
  `-DJOBS_PAUSE=jobs_pause`): on the pre-change `jobs.c` (no row number), the resumed
  helper's CAS with old `at` succeeds on the new row and invokes `item` for `w[1]`
  despite no items, so `once(&w[1], 0)` at line 186 fails. With the change I ran the
  pthread test (`30 checks, 0 failures`). Weakness: line 185 `usleep(20000)` bounds how
  long the test waits for the helper to resume; under scheduling delay the old-code
  failure could be missed (flaky false negative), and it does not test F1/F2
  (overflow/wrap).
- `src/engine/input/tests/input_selftest.c:169-173`: on the old normalised code the
  frame yields `f = s = 0.7071`, not `1.0`, so the exact checks at line 172 fail. I could
  not link this harness locally because `libpal.a`/asset libs are not built in the read
  copy, but the expectation is directly implied by the code at `input.c:580-586`.
- `src/engine/zone/tests/test_zone.c:520-579`: on missing hook `g_purges` (0) !=
  `nulled`; on hook after nulling/coalescing `g_torn` or count fails. I built and ran
  it (`179 checks, 0 failures`). Minor residual: the assertions are aggregate
  (`g_purges == nulled && g_torn == 0`) rather than checking each call's index; a
  mutant calling the hook once before freeing exactly one block would satisfy them, but
  the 64 KiB/10x4 KiB shape purges at least several blocks, so the normal mutant is
  caught.
- `src/engine/world/tests/world_msg_selftest.c:207-212`: fails on old code both if
  `World_Init` does not set `playerSlot = -1` (line 210 check against stale prior
  `w.playerSlot`) and if `World_BeginFrame` still uses `> 0` (line 212 expects 1.5).
  I built and ran it (`35 checks, 0 failures`).
- `src/engine/world/tests/world_script_selftest.c:151-168`: without the reclaim call,
  `s[1]`/`s[2]` remain live and live count is `before+4` not `before+1`; with the
  change passes. I built and ran it (`28 checks, 0 failures`).
- `src/engine/pcode/tests/prims_selftest.c:1230-1236, 2211-2216`: expects
  `g_grid_links == 12`, i.e. exactly one `link=0` call followed by one `link=1` call;
  reversing the order gives 21, a single call gives 1 or 2, and extra calls change the
  value, so it can fail (it is an order+count check now, despite dropping the old
  `g_grid_calls`/`last_link` checks).
- `src/engine/tests/engine_twocores_selftest.c:139-140` adds
  `Scene_SetBakeBudget(k_run[run].bake)` with 65536 for two runs. It can fail on crashes,
  forks not running (`ran != 2`), or differing frame hashes between helper/no-helper.
  Weakness: it asserts only parity, not that the bake budget was actually applied; a
  no-op `Scene_SetBakeBudget` would still pass the twocores harness (though the scene
  lane has its own bake-budget tests if any). I did not run this harness because the
  game packs are not present; it needs `TC/TNP.VPK` + `MAPS.VPK`.

## Also checked and found right
- `zone.c:600` hook order relative to owner nulling (`zone.c:609-613`): matches the test
  intent and the 0x440080 free path; owner slots stay valid during the hook, freeing
  after.
- `scene.c:868` hit formula: for `from < stamp <= to`, `stamp - from - 1 < to - from`
  is true; for a stamp in the current frame (> `to`), false; `from/to` are set in
  `scene_render` (`scene.c:4620-4625`) around the row-recording interval (`row_begin`
  sets `g_over.next` at `scene.c:2513-2516`), so the interval semantics match the
  comment. Unsigned arithmetic handles 32-bit stamp wrap as long as one frame's stamp
  span is < 2^31.
- `scene_mip_now` (`scene.c:933-948`) now probes with `scene_cached_entry` (no stamp,
  no hit write); the actual chosen mip is stamped once by `scene_cached_surface` in
  `scene_face_texels` (`scene.c:2797`), so a cached coarser mip that is used is stamped
  before `scene_munge_cache_put`/`trim` can run, and a probed-but-unused coarser mip
  need not be protected because the current frame does not draw it.
- `scene_munge_cache_put` overwrites call `scene_draw_now()` before freeing the old
  surface (`scene.c:807-812`); `trim` draws/settles before evicting (`scene.c:776-795`);
  `Scene_FlushMungeCache` frees textures/surfaces after `scene_tex_cache_free`'s
  `g_onChange` draws pending rows and before `row_free`.
- Entity reclaim vs decompiled 0x401460/0x402660: pending flag tested only for an in-use
  slot (`entity.c:532-542`), destroy-before-reuse, live count decremented per destroyed
  actor including carried chains, and `World_ScriptSpawn`/`Entity_Spawn` spawn cursor
  advances to `(slot+1) % slots` at `entity.c:549` like the original scan pointer.
  `World_DestroyActor` destroys weapons then items recursively, has self/cycle guards
  (`world_level.c` carried loop), and `g_destroy_hook` (WorldEffects) destroys subactors;
  the `reclaim == NULL` fallback matches the old `Entity_Destroy` behaviour required by
  `clactors_entity_test`.
- `World_DestroyActor`'s message/PCSAV clearing happens after carried destruction in the
  port (`world_level.c` order) whereas 0x402660 drains messages first; I looked for an
  observable consequence in the engine's destroy hooks (WorldEffects_OnDestroy and the
  entity-gone observer do not run scripts or read the parent's message queue) and did
  not find one, so this is a pre-existing ordering difference, not a new failure.
- `input.c:580` normalisation is applied to keys only and before `fwd += analog*`; in
  script mode it is skipped entirely, matching 0x43d520; `g_intent_yaw` sign matches
  `+turnleft` and `p_Cmd` scaling matches `in_ForwardSpeed`/`in_SideSpeed`/run modifier.
- `g_scripts_new = 1` in `CON_Init` (`engine_subsystems.c:2166`) is correct for the
  static `twin[]` cache in `engine_sync_naturals` (`engine_subsystems.c:1137-1145`):
  `Console_Init` can reallocate its variable storage, and the flag forces re-resolution
  on the next sync; if `g_scripts_rpc == NULL` the function returns early and leaves
  the flag set, preserving the refresh for a later script load.
- `PAL_Video_Init` moved `jobs_wait()` before `PAL_Init()` (`pal_n3ds.c`), still before
  the old framebuffer is freed; `PAL_Video_GetFramebuffer`, `PAL_Video_ReadPixels`,
  `PAL_Video_SetPalette`, `PAL_Video_PresentSecond` all wait for the previous picture
  before touching `vid.fb`/palette. `helper_stop` waits twice (outer `jobs_wait` plus
  new `jobs_quit` internal wait), harmless; `threadJoin` only after wait.

## Resolution (coordinator, after the audit)

| Finding | Result |
|---|---|
| F1 | No change: the limit of 65535 items is stated in `pal.h`, and no caller comes near it. |
| F2 | No change: the helper would have to stand still for the whole 65536 rows (some 18 minutes) and wake at exactly the same count. |
| F3 | **Fixed**: `g_over.hit` is cleared when there is no finished surface. |
| F3b | No change: the light of a face is fixed at the start of a picture. |
| F4 | No change: the pool is empty then, and every way back into a game goes through `Engine_SwapMap`, which sets the hook. |
| F5 to F9 | No defect found. The revert checks for the packs-only tests, which the verifier could not run, were run by the coordinator: each fails without its fix. |
