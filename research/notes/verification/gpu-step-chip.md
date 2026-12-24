# GPU step chip — adversarial verification

Model: deepseek-v4.1-flash (litellm/deepseek-v4.1-flash)
Status: COMPLETE (file created early; findings and checks appended below)
Verdict: change is not clean. Two real defects in the scoped code (negative-speed
sequence frame out-of-bounds, and one-shot liquid-chip texture failure), plus
OOM and stale-size issues below; the staging and late-event claims are only as
strong as an unverified citro3d timing assumption.

Scope under review: uncommitted change (`evidence/step.diff`) in
`src/pal/n3ds/pal_gpu_n3ds.c`, `src/engine/tex/liquid.c`, `src/engine/scene/scene.c`,
and the texture part of `src/engine/gpu/gpu_scene.c`. Spec: `research/notes/analysis/d3d-mode.md`.
Audit answered: `evidence/gpu-resolved.md` (Resolution table at end).

Sources actually examined: `evidence/step.diff` (all 894 lines),
`evidence/gpu-resolved.md` (all 379 lines), `research/notes/analysis/d3d-mode.md`
(all 528 lines), full `src/pal/n3ds/pal_gpu_n3ds.c`, `src/engine/tex/liquid.c`,
`src/engine/gpu/gpu_scene.c`, `src/engine/gpu/gpu_atlas.{c,h}`,
`src/engine/gpu/tests/gpu_scene_selftest.c`, `src/engine/tex/tests/liquid_hostile_test.c`,
relevant parts of `src/engine/scene/scene.c`, `src/engine/engine_subsystems.c`,
`src/engine/engine_level.c`, `src/engine/engine_frame.c`,
`src/pal/n3ds/pal_n3ds.c`, `src/pal/n3ds/pal_n3ds_gpu.h`,
`src/pal/n3ds/texels.h`, `src/pal/common/jobs.c`, `src/pal/common/gpu.h`,
`src/engine/tex/tex.c`, `src/pal/n3ds/Makefile` / `src/pal/Makefile`.
No binaries were built or run; no TNP.VPK/MAPS.VPK packs are present in this copy.
All findings are static unless marked unverified. No citro3d/libctru source or
disassembly is present in this copy, so the disassembly claims in the Resolution
table could not be re-checked.

---

## Findings

### F1. Negative speed sequence liquid gives a negative `*frame`, then out-of-bounds `q->tex[n]` (MEDIUM; HIGH with edited/hostile LIQUID.TXT)
- `src/engine/tex/liquid.c:332-335` — new formula:
  `*frame = (int)(llrint((double)q->speed * (double)seconds) % q->amplitude);`
  C `%` keeps the sign of the dividend. Unlike the old `liquid_steps` (liquid.c:77-82,
  which added the period when negative), a negative `speed` yields a negative frame.
- `src/engine/tex/liquid.c:360` — `Tex_LiquidChipImage` passes that frame straight to
  `liquid_pixels(q, q->sequence ? frame : 0, ...)` with no range check.
- `src/engine/tex/liquid.c:226` / `:231` / `:237` — `liquid_pixels` indexes `q->tex[n]`
  and `q->tried[n]` with `n = frame`. `Liquid` has `Tex *tex[16]; uint8_t tried[16];`
  (liquid.c:24-25); a negative `n` reads/writes before the arrays, inside/before
  `name`/`first`/`sequence`/`amplitude`/... and can pass a garbage pointer to
  `Tex_GetMips`/`Tex_Free`.
- Concrete failing input: the parser explicitly accepts negative speeds, and
  `src/engine/tex/tests/liquid_hostile_test.c:88` already has
  `"back%d 8 -10 0 0 0"`. For entry `back1`, `seconds = 0.1`: `llrint(-10*0.1) = -1`,
  `-1 % 8 = -1`, so `*frame = -1`. `gpu_scene.c:264` masks it for `P->chip[entry][frame & 15]`
  (safe), but `gpu_scene.c:270` and `:272` call `Tex_LiquidChipImage(entry, frame, ...)`
  with the raw `-1`, reaching `q->tex[-1]`. With `seconds = 0.35`, `llrint(-3.5) = -4`
  (nearest-even), also negative. Old code gave 0..amplitude-1.
- Reachability: shipped LIQUID.TXT in this copy is unavailable, so an actually-shipped
  negative speed is unverified; a modified/hostile pack or any negative speed entry
  reaches it. Also `Tex_LiquidChip` returns a frame outside the documented
  "picture `frame`" contract even if no OOB is taken.
- Evidence: liquid.c:77-82 (old normalisation pattern still present for software),
  :320-349, :220-250, :351-373; hostile test line 88; gpu_scene.c:263-274.
- Fix direction (not applied): normalise modulo like `liquid_steps`, or use
  `((llrint(...) % amplitude) + amplitude) % amplitude`; validate `frame` in
  `Tex_LiquidChipImage` as well.

### F2. Remembered liquid size is not reset by `Tex_LiquidFlush`; stale after a flush if the TEX size/availability changes (LOW/MEDIUM, latent)
- `src/engine/tex/liquid.c:29` adds `width, height` with comment "0 = not yet".
- `src/engine/tex/liquid.c:375-390` `Tex_LiquidFlush` frees `tex[]`, `buffer[]`,
  `warped`, resets `tried`, but leaves `width`/`height` untouched, so they are no
  longer "0 = not yet" after a level change (the only call is
  `Scene_FlushMungeCache`, scene.c:676, called from `MAP_Shutdown`
  engine_subsystems.c:444).
- `src/engine/tex/liquid.c:342-345` trusts any non-zero remembered size and does not
  call `liquid_pixels`, hence does not attempt a reload and returns 1 with the old
  size even when the texture is now unavailable; `:346-347` computes scroll with it.
- Concrete failing input: load `mud00` once (width/height = 128x128); call
  `Tex_LiquidFlush`; if the next level's texture has another size (modified pack,
  or a test harness that returns a different width as `liquid_hostile_test.c:36`
  can), `Tex_LiquidChip` returns 1 and computes `scroll` with 128 while the actual
  image loaded by `Tex_LiquidChipImage` is the new size; the first `face_texture`
  call uses the stale scroll because `Tex_LiquidChip` runs at gpu_scene.c:263
  before `Tex_LiquidChipImage` at :270 refreshes width/height. If loading now fails
  (OOM/unmounted pack), `Tex_LiquidChip` still returns 1 on the second level whereas
  a fresh process returns 0.
- Same-name different liquid: `g_liquid` is read once (`g_read` set at liquid.c:149)
  and `Tex_LiquidFlush` keeps the list, so the same name always maps to the same
  entry and (shipped) same TEX; no stale there beyond this flush issue.
- Detail setting: no setting in this tree changes TEX dimensions (`--look`,
  `gpu_light`, `gpu_shadows`, texel gamma only affect GPU texture colour/mips, not
  mip-0 liquid size); if such a setting existed, this remembered size would go
  stale after it. Unverified as a shipped reachability path.
- Software renderer: `Tex_LiquidImage` calls `liquid_pixels` on every call
  (liquid.c:313), which refreshes `width`/`height` (liquid.c:247-248), so the
  software path is not stale; it shares the fields with the chip path, so a
  software load after a flush repairs them as a side effect.
- No leak here (all buffers/handles freed).

### F3. Liquid-chip texture creation fails permanently on one OOM/allocation failure (MEDIUM)
- `src/engine/gpu/gpu_scene.c:266-277`:
  `if (t->id == -1) { ... t->id = 0; if (ChipImage(...) && power_of_two && (px = PAL_Mem_Alloc(...)) != NULL) { if (ChipImage(...) && (t->id = PAL_Gpu_Texture(...)) != 0) ... } }`
- `t->id = 0` at line 269 precedes the allocation. On any failure — `PAL_Mem_Alloc`
  returning NULL at :271, `Tex_LiquidChipImage`/`power_of_two` failing at :270, or
  `PAL_Gpu_Texture` returning 0 at :273 — `t->id` stays 0, not -1. Every later call
  skips the `t->id == -1` block and never retries, even after memory frees, for the
  rest of the map (until `Gpu_Forget`/build).
- Concrete failing input: first render after map load, `PAL_Mem_Alloc(128*128)`
  fails (one frame of heap pressure); `t->id` becomes 0. Later frames have plenty
  of memory but the liquid face falls back to the base map texture (`P->texture[id]`
  at :282, which for a liquid is usually the non-animated picture) or there is no
  texture, forever.
- Contrast with the claimed "Sprite without memory" fix, which does reset the
  failure state (`s->key = SPRITE_NONE` at gpu_scene.c:992-994 and :1010-1011).
  The resolution row only covers sprites; this analogous path in the same file was
  missed. No leak (px freed at :275; failed `PAL_Gpu_Texture` allocates nothing
  observable).
- Evidence: gpu_scene.c:255-283, :986-1013; `Gpu_Forget` resets chip ids only in
  `build()` at :565-567.

### F4. `build_light` OOM leaves face pages pointing at an unbuilt page (LOW/MEDIUM, wrong lighting)
- `src/engine/gpu/gpu_scene.c:357-358` allocates `page` (1024x1024 = 1 MB) and
  `samples`; `:361` `GpuAtlas_Pack` has already written `P->place[i].page = n`
  for faces on pages 0..pages-1 (gpu_atlas.c:56-61).
- If either allocation is NULL, the loop at `:370` is skipped (`page != NULL &&
  samples != NULL`), so the demotion loop at `:390-392` does not run. `P->page[n]`
  remains 0; `P->place[i].page` remains `n`, not `GPU_NOPAGE`.
- Consequence with `GPU_LOOK_COMBINED`: `face_page` (gpu_scene.c:472-477) returns
  `P->page[n] == 0`, so no light texture; `face_corners` (gpu_scene.c:323-332) still
  sees `place->page != GPU_NOPAGE` and computes atlas `lu/lv` and hue colours
  (c = hue * 255) instead of the corner colour path. The picture has wrong light
  (no crash) until the next rebuild retries.
- Concrete: make the 1 MB `PAL_Mem_Alloc` at :357 fail on a combined-look map build.
- No leak: both pointers are freed at :394-395 (Free(NULL) safe). Recovery only by
  next build; no demotion means `face_page` returns 0 safely.
- Evidence: gpu_scene.c:354-396, :323-332, :472-477; gpu_atlas.c:15-64.

### F5. OOM early return in `scene_render_chip` skips `Gpu_Begin`, and `phase_present` still calls `Gpu_Show` with the previous (possibly old-map) picture (MEDIUM/HIGH, OOM/stale handles)
- `src/engine/scene/scene.c:4557-4564`: `collected = scene_face_list(...)`; if NULL
  returns -1; `cache = scene_tex_cache_ensure(map)`; if NULL returns -1. Both happen
  **before** `Gpu_Begin` at :4565. (Both allocations are `PAL_Mem_Alloc` inside
  `scene_face_list` scene.c:648 and `scene_tex_cache_ensure` scene.c:617.)
- `Gpu_Begin` is what resets `P->draws` and `memset(&P->picture, 0, ...)`
  (gpu_scene.c:1152-1168). On this early return, `P->picture` and `P->draw` still
  hold the last picture; after a level change, `Scene_FlushMungeCache` ->
  `Gpu_Forget` (scene.c:680; engine_subsystems.c:444) has already freed the old
  map's texture handles (gpu_scene.c:424-441) and set `P->map = NULL`,
  `P->textures = 0` (gpu_scene.c:466-467), while `P->draw` still carries the old
  texture indices.
- `phase_render` ignores the `Scene_RenderMapToIndex8Entities` return
  (engine_frame.c:1027-1028) and leaves `g_over` non-NULL; `phase_present` then
  calls `Gpu_Show(g_over, ...)` (engine_frame.c:1197-1199). `Gpu_Show` copies the
  stale `P->picture`; `PAL_Gpu_Show` (pal_gpu_n3ds.c:711-722) calls `old_out()` at
  :717, which deletes the queued old textures (`C3D_TexDelete`, :107-111), and the
  helper `draw()` binds `G->texture[t].tex` for stale indices `t`
  (pal_gpu_n3ds.c:681-684) whose `used` is 0 and whose data has just been deleted.
- Concrete failing input: level change, then the first map render has
  `PAL_Mem_Alloc(faceCount * sizeof(WorldFace))` fail (scene.c:648-652, e.g. ~200 KB
  under heap pressure) or `scene_tex_cache_ensure` allocation fail (scene.c:617).
  The frame still goes to `Gpu_Show` with the old map's draw list and freed texture
  handles. Normal (non-OOM) render errors before `Gpu_Begin` have the same shape.
- Recovery: next frame would rebuild if it gets past the early return; this frame
  samples freed/deleted chip textures (UB/hardware fault), and the stale picture
  may have wrong map geometry. No memory leak beyond the intentional deferral.
- Evidence: scene.c:4557-4566, :607-629, :645-656; gpu_scene.c:417-470, :1149-1172;
  engine_frame.c:990-1000, :1193-1199; pal_gpu_n3ds.c:107-111, :711-722, :676-687.

### F6. `PAL_Gpu_LightTexture` takes `&G->texture[t].tex` before checking `t` (LOW, UB on null G)
- `src/pal/n3ds/pal_gpu_n3ds.c:403-411`: `texture_new` returns 0 when `G == NULL`
  (line311-312); line406 then evaluates `&G->texture[t].tex` (member access through
  a NULL `G`) before `if (t == 0) return 0` at :410. On a normal compiler this
  computes a constant offset from NULL and returns without dereferencing, so it
  likely does not crash; it is still UB and easy to avoid by moving the check
  before the pointer expression. When `G != NULL` and `t == 0` the pointer is just
  `&G->texture[0]` (overlay slot), harmless.
- Evidence: pal_gpu_n3ds.c:311-312, :403-411.

---

## Answers to the five questions

### 1. Old-map textures freed before new ones — can chip read one, or stale handles?
Normal-path answer: **not in the ordinary frame sequence**, subject to the timeout
caveats below.
- `Scene_FlushMungeCache` (scene.c:670-682) calls `Gpu_Forget` (gpu_scene.c:417-441),
  which calls `PAL_Gpu_TextureFree` for map textures, liquid chip textures, sprite
  sheets and light pages. `PAL_Gpu_TextureFree` (pal_gpu_n3ds.c:390-401) does not
  `C3D_TexDelete` immediately; it appends the `C3D_Tex` by value to `G->old[256]`
  and clears `used`. Deletion happens in `old_out` (pal_gpu_n3ds.c:107-111), which
  is only called after `n3ds_gpu_idle()` in `linear()` (:139-142), `texture_new`
  (:329-330), `PAL_Gpu_Show` via `n3ds_top_turn` (:716-717), `PAL_Gpu_Close`
  (:258/:268), or when `old` overflows (:395-398). `n3ds_gpu_idle` waits for the
  picture display-transfer PPF (`G->buffer`), and `PAL_Gpu_Wait` before each of
  these waits for the CPU helper `draw()` including `C3D_FrameEnd`. On the normal
  path a previous picture has completed before old textures are deleted.
- New map textures can reuse the slots (`G->texture[i]`) in `texture_new` (:315,
  :322-325) while the old `C3D_Tex` copy sits in `G->old`; the by-value copy keeps
  the old data pointer so the old texture is not clobbered until `old_out`. The
  CPU helper finishes encoding a picture before `PAL_Gpu_Wait` returns, so a
  previous draw is not reading the overwritten struct.
- Calls/handles checked: menu/HUD use the internal overlay texture `G->texture[0]`
  (excluded from `Gpu_Forget`/`texture_new`, which scan 1..PAL_GPU_TEXTURES-2 and
  0 is overlay, last is white); sprites are `P->sheet[]`, all freed/reset in
  `Gpu_Forget` (:431-436); liquids are `P->chip[][]`, freed at :427-430 and reset
  to -1 in `build` (:565-567); light pages reset at :437-441. Saved game loaded in
  the same level goes through `enter_level` -> `swap_map` -> `Engine_SwapMap` ->
  `MAP_Shutdown` -> `Scene_FlushMungeCache`/`Gpu_Forget` (engine_level.c:786-795,
  engine_subsystems.c:1414-1439), so it also rebuilds; a second level change before
  a render calls `Gpu_Forget` again, which returns early because `P->map == NULL`
  (gpu_scene.c:422-423) and does not double-free. `Gpu_Forget` sets all array
  pointers NULL and `textures=0` (:442-468); `build` sets `P->map = map` only after
  its allocation check input and `Gpu_Forget` on allocation failure cleans the
  partial allocations (:587-597).
- **Caveats / real holes**:
  - F5 above: an OOM early return in `scene_render_chip` bypasses `Gpu_Begin` and
    presents the previous picture, whose texture handles were already freed by
    `Gpu_Forget` and are deleted by `old_out` in `PAL_Gpu_Show`. That is a genuine
    stale-handle/use-after-delete path.
  - Timeout paths: `n3ds_gpu_idle` (pal_gpu_n3ds.c:95-104) gives up after 1 s and
    clears `G->buffer` while the chip may still be executing/reading. Any
    subsequent `old_out()` (texture_new :330, linear :141, TextureFree overflow
    :397, PAL_Gpu_Close :268) then deletes textures while a still-stalled picture
    or texture copy may reference them. Normal hardware does not time out; HOME/
    suspend or a >1 s stall reaches it.
  - `Gpu_Forget` does not free `P->chain`; it is reused/freed in Gpu_World/Gpu_Stop.
    Not a leak per level, just retained (~3 int32 per max face count).

### 2. Two staging halves, no event wait — three uploads and an upload > one half
Trace of the code (STAGING = 32 KB, allocation 64 KB at pal_gpu_n3ds.c:39, :215;
`staging()` = base + (half ? 32K : 0) at :113-114; `to_vram` at :119-126):
- Band size: `PAL_Gpu_TextureLoad` rows = `(STAGING / (w*2)) & ~7` (:382), so every
  band is <= 32 KB (for w = 1024, rows = 16 exactly filling one half; w = 8,
  rows capped by h). `PAL_Gpu_LightTexture` rows = `(STAGING / w) & ~7` (:420),
  also <= 32 KB. No single `to_vram` call is larger than one half; an upload
  larger than one half is split into multiple bands (up to 64 for 1024x1024 RGBA
  + mips), each writing one half before its `to_vram`.
- Three calls in a row: C0 writes half0, `to_vram` copies from half0 and flips
  half=1. C1 writes half1 while C0 may still be reading half0 (different halves,
  safe), copies from half1 and flips half=0. C2 **writes half0 before calling
  `C3D_SyncTextureCopy`**; that is only safe if C0's DMA has finished by the time
  C1's `C3D_SyncTextureCopy` returned. The code contains no wait for C0; it relies
  entirely on the claim (pal_gpu_n3ds.c:116-118, Resolution 2A) that
  `C3D_SyncTextureCopy` "begins a copy only when the chip has done everything
  before it". If that library wait covers only the 3D draw command queue and not a
  previously triggered texture DMA, C2 runs while C0 still reads half0 — a race
  on every multi-band/new-texture sequence.
- No libctru/citro3d source or disassembly is in this copy, so this ordering claim
  is **UNVERIFIED**. The audit itself had left this open
  (`evidence/gpu-resolved.md:350-352`); the Resolution asserts it from
  disassembly not included here. It is a hard dependency, not an obvious code
  invariant; a single-band/odd-band sequence across textures also relies on the
  same wait.
- Additional ordering risk with the event: `on_copied` (pal_gpu_n3ds.c:81-93) no
  longer distinguishes a picture PPF from a texture-copy PPF. If a texture copy is
  triggered while a picture display transfer is still pending (`G->buffer >= 0`,
  e.g. build loading/creating a liquid texture in the next frame after
  `PAL_Gpu_Wait` waited only the CPU helper), any PPF arriving while `buffer >= 0`
  marks the picture ready early. Whether hardware/`C3D_SyncTextureCopy` serialises
  transfers so the picture PPF always arrives first is unverified here.
- Checked right in the staging arithmetic: for every legal texture width/height/mip
  (`gpu_size_ok`, common/gpu.h:18-21), rows > 0, `(w*rows*2) <= STAGING`, and the
  band offset/to pointer (`to += STAGING_OF(w, rows, bytes)`) matches the tiled
  layout (`texels_5551`/`texels_8` in n3ds/texels.h). `G->half` persists across
  calls and flips after each copy.

### 3. Remembered liquid size (`width`, `height`)
See F2. Summary:
- Level change: `Tex_LiquidFlush` (liquid.c:375-390) frees textures/buffers but
  leaves `width`/`height` stale. For shipped immutable TEX files the numeric size is
  the same, so the remembered value happens to remain correct; it is not
  revalidated and `Tex_LiquidChip` returns 1 using it without trying to load. If
  the texture size or availability changes across a level change, it is stale for
  the first `Tex_LiquidChip` call (scroll/UV shift) until `Tex_LiquidChipImage`
  refreshes it. Concrete demonstration possible with `liquid_hostile_test`-style
  fake `Tex_Width` changing between `Tex_LiquidFlush` calls.
- Different liquid of the same name: list is loaded once (`g_read=1`,
  liquid.c:149) and flush keeps it; same name -> same entry, no different-size
  entry in this design. Unverified if packs can be swapped at runtime.
- Changed detail setting: no detail setting in this tree changes TEX width/height;
  `--look`, `gpu_light`, `gpu_shadows`, texel gamma only rebuild GPU textures /
  colour, not liquid mip-0 dimensions. Not reachable as shipped; latent if added.
- Software renderer: `Tex_LiquidImage` calls `liquid_pixels` each time and gets
  fresh `Tex_Width`/`Tex_Height` (liquid.c:247-248, :313-316), so it is not stale
  and actually repairs the shared fields; the chip's skip of `liquid_pixels` is
  the only reason stale values can persist.

### 4. Out of memory at every allocation
- `pal_gpu_n3ds.c`:
  - `PAL_Gpu_Open`/`start`: `G` calloc fail -> return 0; `C3D_Init` fail frees G;
    `start` failure (target/dvlb/vertex/index/overlay tex/white tex/shown/staging)
    calls `PAL_Gpu_Close`, which frees all all four `vertex/index`, `lasting`,
    shader/DVLB, target, C3D, `staging`, `shown`, G (pal_gpu_n3ds.c:225-247,
    250-288). `start` cleanup is consistent with `G` zeroed/`buffer=-1`.
    `C3D_TexInit` failures return 0 before setting `used`, so close does not
    double-delete.
  - `linear()` (pal_gpu_n3ds.c:135-145): retries once after idle + `old_out`, no
    leak. `PAL_Gpu_Lasting` (:431-450): frees old `G->lasting`, allocates new; on
    failure sets NULL, frees old, returns 0; gpu_scene sets `P->lasting = 0`
    (`build_corners` gpu_scene.c:399-415) and falls back to per-face corners. No
    leak; log line (:442-445) is printed before NULL check (misleading memory log
    only). Old lasting lost on failure, re-attempted on next build only.
  - `texture_new` (:305-333): allocation failures return 0, `used` remains 0; old
    textures reclaimed only when `more`; no leak. `PAL_Gpu_Texture` returns 0
    handled by callers. `PAL_Gpu_TextureLoad`/Free/LightTexture have no heap
    allocations; LightTexture null-G UB is F6.
  - `PAL_Gpu_Close` after close skips `G->staging` until after `C3D_Fini` (changes
    staging lifetime; see 2B below).
- `liquid.c`:
  - `liquid_more` realloc failure returns NULL; `liquid_read` logs and breaks
    (:155-162). `g_read` was already set to 1 at :149, so the list is permanently
    truncated/empty after OOM (no retry), but `text` is freed (:182) and no leak.
  - `liquid_pixels`: `Tex_Load` memory failure resets `tried[n]=0` to retry later
    (:238-239); if `Tex_Load` succeeds but `Tex_GetMips` fails, it frees and nulls
    `tex[n]` but leaves `tried[n]=1`, so never retried (:240-243) (only likely if a
    purge hits immediately; latent). `Tex_LiquidChipImage`/`Tex_LiquidWarpTexel`
    allocate nothing.
  - `liquid_warp`: second buffer allocation failure returns 0, keeps old buffer /
    falls back to unwarped `src` in `Tex_LiquidImage` (:278-279, :316); no leak,
    retries next call.
  - F1 is the out-of-bounds bug, not OOM.
- `gpu_scene.c` texture part:
  - `build` allocations (:574-598): any NULL logs, calls `Gpu_Forget` which frees
    all allocated pointers and resets state (:592-597, :442-468); next frame can
    retry because `P->map` is left NULL. Note `P->map = map` is set before the
    check at :587, so second `Gpu_Forget` runs its loop with `textures` still 0
    (cleared by first call) and chip ids -1; safe. `P->chain` is not freed there
    (freed in Gpu_World/Gpu_Stop).
  - `load_textures` (:219-252): Tex_Load fails -> continue; `Tex_GetMips` /
    power-of-two / `PAL_Gpu_Texture` fail -> `t->id` stays 0 and is never retried
    for the map (same class as F3 but base-map textures; no -1 retry state is used
    by `load_textures`). `Tex_Free(tex)` always called; no leak.
  - `face_texture` liquid chip: F3, permanent failure after one OOM; px freed.
  - `build_light`: F4, no leak, wrong light on page/samples OOM; `GpuAtlas_Pack`
    order OOM returns -1 and leaves pages as `GPU_NOPAGE` from `build`'s init
    (:609), which is safe.
  - `build_corners`: full-map `P->mem` failure -> `P->lasting = 0`, fallback;
    `PAL_Gpu_Lasting` failure -> `P->lasting = 0`, fallback; no leak (v freed).
  - `sprite_sheet`: all failure paths now set `s->key = SPRITE_NONE` (:992-994,
    :1010-1011), retries later; `px` freed; old sheets evicted only when the
    while loop needs room. Verified as the resolution says for sprites.
  - `Gpu_Forget`: re-frees `P->texture` etc and NULLs them; safe on repeated calls
    because `P->map == NULL` early return; no double `PAL_Gpu_TextureFree` for the
    same handle in the same forget pass.
- `scene.c`: `scene_tex_cache_ensure` failure returns NULL (no leak, cache freed on
  next success/flush); `scene_face_list` failure frees old list, sets cap 0; F5 is
  the severe consequence of that failure before `Gpu_Begin`. `scene_preload`
  skipping textures when `Gpu_On()` simply leaves the software cache unpopulated
  (lazily loaded if GPU later stops); `g_aheadMap` is still marked so software
  preload will not happen until a new map/signature; performance only, no leak.

### 5. Resolution rows 2A, 2B, 5C, "Sprite without memory"
- **2A late event — partly as claimed, residual holes.**
  Code does remove the `copying` flag/wait from `to_vram` (pal_gpu_n3ds.c:77-126)
  and uses two staging halves (`staging()`, `G->half`). So the old failure where a
  late picture PPF cleared `copying` and let a staging half be overwritten is gone
  as long as the citro3d ordering assumption in the comment holds (UNVERIFIED; see
  Q2). However the event is still not tagged by source: `on_copied` clears
  `G->buffer` and marks the target ready on *any* PPF while `G->buffer >= 0`
  (:88-92). The timeout path in `n3ds_gpu_idle` (:99-103) still clears `G->buffer`
  after one second while the transfer may be in flight; a later PPF after a new
  picture has set `G->buffer` (draw :691) would complete the new picture early.
  The comment "a picture begins with an empty queue, so a late event finds none
  under way" is not enforced in this file; it depends on `C3D_FrameBegin`/
  `C3D_SyncDisplayTransfer` internals not present here. Also a texture-copy PPF
  overlapping a pending picture could be taken for the picture PPF. Mark as
  **unverified / not proven**, not "fixed" in the strong sense.
- **2B close after a time-out — staging part true.**
  `linearFree(G->staging)` is now after `C3D_Fini()` (pal_gpu_n3ds.c:283-284),
  matching the statement that staging is freed after Fini. Caveats: all other
  chip-owned buffers (`old_out`, `G->texture[]`, vertex/index, lasting; :268-276)
  are still freed *before* `C3D_Fini`, and after a timeout `n3ds_gpu_idle` returned
  with the chip possibly still reading; `C3D_Fini` "has done everything" is an
  assertion (no library source here). For the staging buffer specifically, the
  code now matches the resolution; for the rest, no change.
- **5C same address, another map — true for engine map replacements.**
  `g_mapSerial` is incremented after every `Map_Load` in `MAP_Init`
  (engine_subsystems.c:430-431) and `Engine_SwapMap` (:1438-1439), and
  `Engine_FollowPowers` compares a static `level` against it (:485-491), resetting
  `g_blackAndWhite`/`g_powers`/`Scene_SetHeatVision` source state on any serial
  change. All engine live-map replacements go through those two functions; saved
  game `game_install` -> `enter_level` -> `swap_map` -> `Engine_SwapMap` and demo
  level loads use the same path. `Engine_FollowPowers` is called each normal frame
  (engine_frame.c:1392), demo (`engine_demo.c:317`) and attract loop
  (engine_frame.c:1363). Pointer reuse is therefore distinguished. (Failed map
  load still increments the serial before the null check, which merely resets
  powers early; harmless.) Note `MAP_Init`/`Engine_SwapMap` map serial only counts
  the engine's `g_map`; test/diagnostic `Map_Load` calls do not matter for the game.
  Matches the resolution.
- **Sprite without memory — true.**
  `sprite_sheet` sets `s->key = SPRITE_NONE` when `s->w/h > 1024` or
  `PAL_Mem_Alloc` fails (gpu_scene.c:992-994) and when `PAL_Gpu_Texture` returns 0
  after `px` is freed (:1004-1011). The slot is therefore free for the next
  `sprite_sheet` call to retry instead of returning early as a cache hit with
  `id==0`. `P->sheetBytes` is only incremented on success; old texture eviction
  happens before allocation attempt and is accounted. This row's code matches;
  the analogous liquid-chip path does not (F3).

---

## Checked and found right (no finding)
- `scene_preload` skip when `Gpu_On()` (scene.c:4516-4517) avoids loading software
  TEX copies into the zone while the chip owns video copies; no handle corruption,
  only lazily loaded software cache if the renderer later switches (performance).
- `Gpu_Forget` covers map textures, liquid chip textures, sprite sheets and light
  pages, clears `P->texture/liquid/first/firstIndex/index/made/place/batch/fixed/
  seen/rest/polyOf/still`, `P->map`, `P->textures`, stats (gpu_scene.c:417-470);
  `build` resets chip ids to -1 and sheet keys before loading (:564-569).
- `Gpu_Begin` rebuild trigger (`P->map != map || P->level != level || mapLook ||
  mapBrighter || stale`, gpu_scene.c:1157) combined with `Gpu_Forget` clearing map
  and `Gpu_SetGamma`/`Gpu_SetTexelGamma` stale flag correctly rebuilds on level,
  look, brightness, gamma/texel-gamma changes; `P->stale = 0` after build (:591).
- Texture creation/loading handshake: `PAL_Gpu_Texture` returns slot 1..N-2, 0 is
  reserved overlay/white, `PAL_Gpu_TextureLoad` rejects invalid texture/mip
  (pal_gpu_n3ds.c:365-369), `in_vram` chooses staged vs direct path, band sizes
  never exceed STAGING (except top row counts capped by h), `GSPGPU_FlushDataCache`
  sizes match bytes written.
- `PAL_Gpu_Lasting` frees old lasting before allocating new and handles failure by
  returning 0 (gpu_scene falls back); no leak; `Gpu_Lasting` n>65536 rejected.
- `PAL_Gpu_Close` frees staging after `C3D_Fini` and clears PPF callback before
  closing; `C3D_Init` failure path frees `G` and sets NULL; `PAL_Shutdown` calls
  `PAL_Gpu_Close` first (pal_n3ds.c:446).
- `texels_5551`/`texels_8` calls with band `rows` multiple of 8 and `w` multiple
  of 8 (power-of-two >=8 from `gpu_size_ok`); `rows` computation never 0 for legal
  widths (w <= 1024, STAGING 32768).
- `scene_render_chip` passes `scene_lights_chip` result and `s_munge_map_sig` to
  `Gpu_Begin`, and `Gpu_End`/`Gpu_Show` order is unchanged; `Gpu_FitView` before
  `Gpu_Begin` (scene.c:4699-4705) as before.
- `liquid_read` partial-word handling, sequence amplitude clamping [1,16], speed 0
  default 10, `liquid_pixels` `TEX_ERR_MEMORY` retry flag, `liquid_warp` old buffer
  fallback, software `Tex_LiquidImage` still refreshes width/height.
- Resolution rows checked besides the four asked: "Sprite without memory" code
  matches; "L5 first picture" claim `PAL_Gpu_Open` sets size via `target` and
  `PAL_Gpu_Info` returns W/H 400x240 (pal_gpu_n3ds.c:291-300) is consistent for
  N3DS.
- Not checked/verified: no 3DS hardware/emulator run; citro3d/libctru PPF and
  `C3D_SyncTextureCopy` ordering; shipped LIQUID.TXT contents/speeds; all tests
  (no packs/binaries built); the rest of gpu_scene outside texture part.

## Resolution (author, after the audit)

| Finding | Result |
|---|---|
| F1 negative speed | **Fixed**: the number is wrapped as in the software's path, and `Tex_LiquidChipImage` refuses a number outside of the entry. `liquid_hostile_test` sends its whole list (speed -10 among it) through the chip's functions. |
| F2 size kept over a flush | **Fixed**: `Tex_LiquidFlush` clears it. Test. |
| F3 a liquid without room stays without | **Fixed**: it is asked for again, once in a picture however many faces wear it. Such a face has its corners made for each picture, for they depend on the texture's size and were made without it. Tests: refused and then given, how often it is asked for, and the corners' size when it comes late. The map's own textures are not asked for again: all of them are made at once while the map loads, and nothing gives room back later but sprites. |
| F4 no memory for a page | **Fixed**: every face whose page is not there gets the light of its corners, whatever was missing. Test: no heap for the page, all corners equal to those of the look without pages. |
| F5 the last picture shown again | **Fixed** in `Gpu_Show` and `Gpu_Forget`: a list of draws is shown once, and it goes with its textures. A picture that could not be begun shows the overlay on black. Tests for both ways in `gpu_scene_selftest`; the early return in `scene_render_chip` itself is not tested. |
| F6 pointer before the check | **Fixed**. |
| Question 2, three uploads in a row | **The wait covers texture copies**; see below. No change but the comment. |
| Question 5, the event does not say whose it is | No change. A copy begins when the queue is done, the picture's transfer included, so the picture's event comes first. The other way round, `C3D_FrameBegin` waits for the queue in the same way, and `G->buffer` is set only when the whole picture has been written into the command list. libctru's event thread takes note of the end of a copy (`gxCmdQueueInterrupt`) and calls us next, a few instructions later. Only if that thread stood still there for as long as `draw` takes would the picture be called ready too early. Not excluded by construction, not seen. |
| After a time-out memory is freed while the chip may read it | As written there, no change: it takes a chip that has not answered for a second. Not checked on a console. |
| `liquid_read` without memory; `tried` after an immediate purge | Older than this step and the same for the software; no change. |

### Does `C3D_SyncTextureCopy` wait for the copy before it?

Yes. `arm-none-eabi-objdump -dr` of the libraries the port is linked with (`libcitro3d.a`, `libctru.a` of devkitPro), offsets in each function:

1. `C3D_SyncTextureCopy`, not inside a frame (0x14 tests `inFrame`, 0x2c branches to 0x68):
   ```
   68  mvn r2, #0 ; 6c mvn r3, #0          timeout -1
   70  ldr r0, =__C3D_Context              its queue
   74  bl  gxCmdQueueWait                  the wait, BEFORE the new copy
   7c  bne c4 -> c8 bl gxCmdQueueStop, d0 bl gxCmdQueueClear, back to 80
   a4  bl  GX_TextureCopy                  the new copy goes into the queue
   ac  bl  gxCmdQueueRun                   and is started
   b0  mov r1, #0 ; b4 mov r0, #4 ; c0 b gspWaitForEvent      event PPF, an older one will do
   ```
   The last line is why the function may return before its own copy is over; the first wait is why the next call does not begin before that.
2. `GX_TextureCopy`: 0x24 loads `boundQueue`; if there is one (citro3d binds its own, `GX_BindQueue`), 0x50 `bl gxCmdQueueAdd`. A copy is an
   entry of the queue like a list of draws (`GX_ProcessCommandList`) or a transfer.
3. `gxCmdQueueWait`: 0x34 `ldrb r2, [isRunning]`; as long as it is not 0, `gspWaitForAnyEvent` and again (0x88 to 0x94); only then `mov r0, #1`.
   It does not look at what kind of entry is running.
4. `isRunning` is set by `gxCmdQueueRun` (0x44). While entries are left, only `gxCmdQueueInterrupt` clears it: it counts one entry as done (0x38 to 0x50, `curEntry + 1`), and
   if `numEntries` is higher (0x58 to 0x60, `bhi`) it starts the next one, else 0x6c `strb` clears `isRunning`. `gspEventThreadMain` calls it for each event of
   the chip (0xd4), the end of a copy (PPF) included, before our callback (0xfc) and the signal (0x108). Events 1 to 3 (PSC1, VBlank) are left out (0x10 to 0x18).

So for uploads C0, C1, C2: `C3D_SyncTextureCopy(C1)` returns only after C0's end has been counted, and C2's half, the one C0 read, is written after that.
Textures are loaded after `PAL_Gpu_Wait`, never inside a frame. Read, not measured on a console; in Azahar the pictures after six changes of level are right.

