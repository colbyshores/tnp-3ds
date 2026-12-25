# Stereoscopic 3D verification (3DS port) — adversarial review

**Reviewed by:** `litellm/deepseek-v4.1-flash` (mandated adversarial verifier).
**Subject:** `evidence/change.diff` — stereoscopic 3D for the 3DS port, its options, and the chip-only menu.
**Inputs used:** `src/pal/n3ds/pal_gpu_n3ds.c`, `src/pal/n3ds/pal_n3ds.c`, `src/engine/gpu/gpu_scene.c`,
`src/engine/gpu/gpu_walk.c`, `src/engine/gpu/tests/gpu_scene_selftest.c`, `src/engine/menu/menu.c`,
`src/engine/menu/tests/menu_selftest.c`, `src/engine/engine_subsystems.c`, `src/engine/engine_frame.c`,
`src/pal/desktop/pal_gpu.c`, `evidence/MEASURED.md`.  I also checked the installed libctru/citro3d
headers and object code in `/opt/devkitpro/libctru` (only to confirm API semantics: `GPUCMD_Split`,
`C3D_SyncDisplayTransfer`, `C3D_FrameEnd`, `C3D_LightEnable`, `C3Di_LightEnvUpdate`, `gspPresentBuffer`).

No source files were edited; this note is the only file written.  No build was run.

---

## Summary of findings

| # | Severity | Area | Location |
|---|----------|------|----------|
| 1 | **high** | Stereo culling frustum under-widened near the camera — one eye's near side geometry is dropped | `gpu_scene.c:1512-1535`, `gpu_walk.c:54-69` |
| 2 | **high** | Raw-copied second eye leaves citro3d's light-enable mask shadow stale; next picture can render with wrong/missing lights | `pal_gpu_n3ds.c:577-601,664-682,806-808` |
| 3 | **medium** | Focus smoothing is applied *after* the 20-column clamp; during transitions the 20-column front limit is violated persistently | `gpu_scene.c:1488-1492` |
| 4 | **medium** | Command-buffer overflow guard is incomplete; the “no room” fallback emits more, not fewer, commands | `pal_gpu_n3ds.c:764-771,798-811` |
| 5 | **medium** | Desktop `PAL_Gpu_Info` leaves new `depth` field uninitialized (UB; can switch stereo math on for the PC) | `pal/desktop/pal_gpu.c:245-255`, `gpu_scene.c:1507,1526,1569-1574` |
| 6 | **medium** | Partial right-eye buffer allocation: only index 2 is checked; NULL buffer can be handed to the display transfer/present | `pal_n3ds.c:390-397`, `pal_gpu_n3ds.c:322,777,814` |
| 7 | **medium/low** | PPF event counter race/timeout path can count stale events or present before the right eye is ready | `pal_gpu_n3ds.c:87-113,795-797`, `pal_n3ds.c:773-780` |
| 8 | **low/medium** | Raw copy is disabled whenever there is no overlay (or overlay size is not a multiple of 8) | `pal_gpu_n3ds.c:806` |
| 9 | **low** | “Nearest tenth” actually uses the 5th-nearest of 40 rays (12.5 %), not 4 (10 %); test enforces the wrong count | `gpu_scene.c:1464,1488` |
| 10 | **low/medium** | NaN ray/camera handling: `on_a_face` treats NaN as a hit; focus drops to 40; `Gpu_SetFocus` silently ignores out-of-range distances | `gpu_walk.c:216-222`, `gpu_scene.c:1453-1457` |
| 11 | **low** | 2DS/no-slider: 3D menu rows remain visible and do nothing; `PAL_Gpu_Only` unconditionally returns 1 (also New 3DS) despite header comment | `menu.c:162-171`, `pal_gpu_n3ds.c:256-264,313-324,876`, `pal.h:1079-1081` |
| 12 | **low** | `test_depth` does not prove the claimed projection/limit properties and allows tolerated failures | `gpu_scene_selftest.c:428-526` |

---

## 1. `draw()`, `begin_eye()`, `rest_of_eye()`, `room()` — state and buffers

### 1.1 High — near-field culling loses faces visible to one eye

**Locations:** `src/engine/gpu/gpu_scene.c:1512-1535` (`Gpu_FitView`), used by
`src/engine/gpu/gpu_walk.c:30-77` (`set_view`/`cut`, called from `GpuWalk_Faces`).

`begin_eye` implements an off-axis projection with a laterally shifted apex:
`clipy = -s0 * X + s0 * aside * (1 - Z/focus)` (with `s0 = p->scale[0]`, `turn = aside/focus`).
Each eye's visible region is a cone through its **own** apex (`X = ±aside, Z = 0`),
with asymmetric half-tangents `h - turn` on the outside and `h + turn` on the inside
(`h = 0.5 * vp`).  `Gpu_FitView` instead builds symmetric side planes through the **centre**
origin with tangent `H = h + eye_slope` (`eye_slope = turn`).

That is only the far-field bound.  For the right eye:

```
upper bound: X <= aside + (h - turn) * Z
cone bound : X <= (h + turn) * Z
```

The eye's upper bound exceeds the culling cone whenever
`aside > 2 * turn * Z`, i.e. whenever `Z < focus / 2` (for `focus` from `glass()`).
The same holds symmetrically for the left eye on the other side.

**Concrete failing case (3DS 400×240, classic style, amount 1):**
`vpFov` after `Gpu_FitView` is `1.5 * 1.25 = 1.875`, so `h = 0.9375`,
`eye_slope = 0.05 * 0.5 * 1.875 = 0.046875`.  With `focus = 300`,
`aside = 0.046875 * 300 = 14.06`.  At `Z = 25`:
- right eye sees up to `X = 14.06 + (0.9375 - 0.046875) * 25 = 36.33`
  (a face at `X = 34, Z = 25` is inside the right-eye frustum: relative to the eye
  apex `Xe = 19.94`, `Xe/Z = 0.798 < 0.891`);
- the `Gpu_FitView` cone only covers `X <= (0.9375 + 0.046875) * 25 = 24.61`.

So a small wall/pillar patch 25 units ahead and 34 units to the right is **not** visible
to the left eye (its bound at `Z=25` is `X <= -14.06 + 0.984375*25 = 10.55`); it is
only visible to the right eye — and a node/leaf box for it (even after
`WORLD_BOX_SLACK = 2.25`, which is ~3.15 in this plane's dot-product units) is still
outside the widened centre cone (~`-6.0 + 3.15 < 0`) and is dropped by `GpuWalk_Faces`.
Near side geometry (any `Z < focus/2`, i.e. up to ~150 units for `focus=300`) can
therefore vanish from one eye, producing missing near walls/props and stereo popping.
The existing `test_fit` runs with `g_depth = 0`, so it never exercises this path.

**Proposed fix:** either (a) have `GpuWalk_Faces`/`cut` cull against both eyes' actual
shifted side planes (left plane `X + (h+turn)Z - aside >= 0`, etc., for each side),
or (b) at minimum widen `Gpu_FitView` for a centre-origin cone that contains both
shifted near planes:
`H = h + eye_slope * (focus / near - 1)` (using the GPU near plane `20`, or
`VIEW_NEAR_Z` if you want to be conservative for boxes straddling the near plane).
Option (a) is exact and avoids the large over-collection of (b).

### 1.2 High — raw copy leaves citro3d's light-enable shadow stale

**Locations:** `src/pal/n3ds/pal_gpu_n3ds.c:577-601` (`lamps`), `:664-682` (`set_over`),
`:806-808` (`GPUCMD_AddRawCommands` + `set_over`).

Verified in the installed citro3d (`light.o`, `lightenv.o`, `base.o`):
- `C3D_LightEnable` only sets the environment's `C3DF_LightEnv_LCDirty` bit when the
  light's cached enabled bit actually changes; if the shadow already says the same
  on/off value it returns immediately.
- `C3Di_LightEnvUpdate` only recomputes and writes the **global light-enable mask and
  configured-light count** when that `LCDirty` bit is set.  Per-light position/specular
  writes happen separately and do not fix the enable mask.

Sequence in the new code:
1. Left eye rest ends with `set_over` binding the light env to NULL; caches match GPU.
2. Right eye `begin_eye` + `one_draw(first, NULL)` sets the shadow/cached light state
   to the **first draw's** light mask `k_first`, and its draw flushes that to the GPU.
3. The raw copy then replays the left eye's rest-of-eye commands on the GPU, leaving
   the actual GPU light-enable mask and light count at the **last world draw's** mask
   `k_last` — but citro3d's cached lamp enable bits remain at `k_first`.
4. `set_over(p)` after the copy only calls `C3D_LightEnvBind(NULL)`, `stages`, `state`,
   `DepthTest`, `TexBind(0)`, `corners`; it never calls `C3D_LightEnable` or dirties the
   light-env mask.  The cached lamp enable mask stays `k_first`, actual GPU mask is `k_last`.

**Concrete failing case:** left eye's last world draw has 4 lights (`k_last = 4`), the
first draw of the picture has 1 light (`k_first = 1`).  Next picture's first draw also
has 1 light (`k_next = 1`).  `lamps()` calls `C3D_LightEnable(lamp[0], true)` (cached
already true → no `LCDirty`) and `C3D_LightEnable(lamp[1..7], false)` (cached already
false → no `LCDirty`).  `C3Di_LightEnvUpdate` skips the mask write, so the GPU keeps
4 lights enabled with the previous frame's stale light configuration while the shadow
and draw list say 1 light; three extra lights illuminate the scene.  The opposite
(`k_last < k_first = k_next`) drops lights.  This is common on static views whenever
the first and last draws of a frame use different light masks.

**Proposed fix:** after `GPUCMD_AddRawCommands` (and after the existing `set_over`
re-sync) force the light mask to be rewritten, e.g.
`G->env.flags |= C3DF_LightEnv_LCDirty;` (public enum in `<c3d/light.h>`), so the next
`C3Di_LightEnvUpdate` recomputes the mask/count from the lamp objects (which are then
updated by `lamps()` for the new draw).  Also do the same if you ever enable raw copy
without `over`.  An alternative is to avoid copying commands whose light-enable state
differs from the last emitted state.

### 1.3 Checked and found right in `draw()`/`begin_eye()`/`rest_of_eye()`

- **First draw of each eye** sets the full state it relies on: `corners`, `lamps`,
  `stages` (all six `TexEnv`s via `C3D_GetTexEnv`, which marks them dirty even if the
  values repeat), `state` (alpha test/blend), `TexBind(0)`, `TexBind(1)` when
  `d->light != 0`, and `uShift` (`was == NULL` forces every branch).  `begin_eye` sets
  `CullFace`, `DepthMap`, `DepthTest`, binds program, clears target, and sets all
  `uEye`/`uClip[0..3]` rows.  Removing `out->depth` layering from the projection: only
  `uClip[1]` (`clipy` — the horizontal screen axis because the 240×400 render target is
  sideways) and `uClip[0]` (vertical, using `up`) are involved; the vertical axis and
  near/far rows are eye-independent.
- **`first == NULL` (no draws):** both eyes still clear, `rest_of_eye` still draws the
  overlay in both eyes if present, and no NULL dereference occurs.
- **Overlay absent:** functionally handled (no overlay commands), though it disables
  raw copy — see finding #8.
- **Overlay state:** `set_over`/`make_over` overwrite all clip rows, `uEye`, `uShift`,
  bind NULL light env, set `PLAIN` TexEnv, disable depth test, bind overlay texture.
  The overlay vertices/index/texels are written once and identical for both eyes; the
  overlay is genuinely flat (clip projections independent of `aside`).
- **`uEye`/lamps for both eyes:** `p->eye` stays the centre eye for lighting; copied
  commands rely on this and it is consistent with the raw-copy design.
- **`from`/`to` and `GPUCMD_Split`:** in the installed citro3d, `C3D_SyncDisplayTransfer`
  inside a frame calls `C3Di_SplitFrame`/`GPUCMD_Split`, which advances `gpuCmdBuf` and
  shrinks `gpuCmdBufSize` but does not overwrite the already-used chunk.  The right-eye
  copy destination begins after the advanced base plus the right first draw, so source
  and destination do not overlap; `written()` returns `base + offset` in words, matching
  `GPUCMD_AddRawCommands`' word count.  This part is sound.
- **`first` does not exist but overlay exists:** left `from..to` includes the overlay
  commands; right eye takes the `else` branch and `rest_of_eye` redraws the overlay
  through citro3d rather than copying it; correct result.
- **Buffer chosen / target lifetime:** `C3D_FrameDrawOn` does not auto-link the target
  for `C3D_FrameEnd` output transfers (target was created without `SetOutput`), and the
  GX queue orders left command list → left display transfer → right command list →
  right display transfer, so clearing the single render target for the right eye cannot
  race the left transfer.  `C3D_SyncDisplayTransfer` inside a frame does not wait for
  PPF; the PPF events are counted by `on_copied`.  `C3D_FrameEnd(GX_CMDLIST_FLUSH)`
  skips citro3d's own `GSPGPU_FlushDataCache(linear_heap)` and the manual
  `n3ds_flush(__ctru_linear_heap, __ctru_linear_heap_size)` at line 820 supplies it.

---

## 2. Stereo mathematics and culling

### 2.1 High — see finding #1 (near-field frustum under-widening)

### 2.2 Medium — focus smoothing violates the 20-column front limit on transitions

**Location:** `src/engine/gpu/gpu_scene.c:1488-1492`.

`glass()` computes the hard bound correctly:

```
most = least[4] * (1 + DEPTH_FRONT / far);
want = min(want, most);
...
P->glass += (want - P->glass) * (P->glass > 0 ? 0.1f : 1.0f);
```

The smoothing is applied **after** the clamp.  When the previous glass is farther than
the new `most` (camera cuts, a wall/corner comes close, or a map change/look change
resets via `build()` only on the next map), the world can stay beyond the bound for an
arbitrarily long time (geometric decay toward `want` from above).

**Concrete failing case:** previous focus `500`, new nearest-tenth ray depth `d = 100`,
classic style (`far = 0.05`, width 400): `most = 100 * (1 + 0.05/0.05) = 200`.
After the transition frame, `glass = 500 + (200 - 500) * 0.1 = 470`.  A point at depth
`Z = 100` has right-minus-left separation
`width * amount * far * (focus/Z - 1) = 400 * 0.05 * (470/100 - 1) = 74 columns`
in front, far over the 20-column requirement.  Even after the system converges
asymptotically to 200 from above it stays `> 20` columns for a long time
(`glass = 200 + 300 * 0.9^n`, so `20 * (glass/100 - 1) > 20` for all finite `n`
until float rounding).  `test_depth` avoids this because it resets the map and glass
before each shot, so the first-frame snap (`factor = 1`) hides the bug.

**Proposed fix:** enforce the clamp after smoothing whenever moving nearer, e.g.
`if (P->glass > most) P->glass = most;` (and keep the 40 minimum), or smooth only
upward / use a much faster downward step; the requirement is a hard limit, not an
average.

### 2.3 Checked and found right in the maths

- **Point at `focus` seen alike:** `clipy(eye) - clipy(centre) = s0 * aside * (1 - Z/focus)`.
  At `Z = focus` this is zero for every `X`; both eyes map the plane `Z = focus` identically.
  The vertical axis (`uClip[0]`) and near/far rows do not depend on `aside`.
- **Far shift of the width:** at `Z -> infinity`, the **difference between the eyes** in
  columns is `width * amount * far` (20 columns for classic at 400 px, amount 1;
  12.8 for deep), matching the comments and `test_depth`'s `0.05/0.032` ratio.
  Per-eye shift from centre is half that (`10` / `6.4` columns).
- **Left/right direction:** `draw()` uses `side = -1` for the first eye and writes it to
  `n3ds_top_buffer(i)` (left), `side = +1` for the second eye and writes
  `n3ds_top_right(i)` (right).  For `side = +1` far points move toward negative `clipy`;
  with the 240×400 sideways target (`clipy` is the physical horizontal axis and
  `scale[0]` has the negating sign that compensates the panel rotation), the right eye
  image is to the right of the left eye's image for far points, i.e. uncrossed/behind
  the glass, and crossed/in front for nearer points.  That is the correct stereo sign.
- **`Gpu_FitView` aspect/FOV scaling:** `wider = width*3/(height*4)` gives 1.25 for
  400×240; `vpFov` and `aspect` scale consistently, and `eye_slope` is called with the
  same widened `vpFov` in both `Gpu_FitView` and `Gpu_Begin`.  Ray directions in
  `glass()` use `half = 1/scale`, which matches the widened horizontal/vertical
  frustum tangents; the 8×5 sample grid covers the same central region as `test_depth`
  assumes.
- **Minimum glass 40:** at the GPU near plane `p->near = 20`, `glass = 40` gives
  `20 * (40/20 - 1) = 20` columns, exactly the classic limit; for deep the limit is
  12.8.  Faces closer than 20 are clipped by the shader near plane (`p->near`), so the
  clamp is consistent for visible geometry.
- **`GpuWalk_Ray` structure:** local `Ray` state (not the global `W` used by
  `GpuWalk_Faces`), BSP front/back side mapping matches `GpuWalk_Faces` (`side 0` =
  front/positive), near-to-far early return, node indices clamped by `GpuWalk_Build`,
  empty tree returns `far`, and camera outside the map still traverses the tree.  A
  face's bbox test at the node-plane crossing is the documented conservative
  approximation (it can over-report a hit, pulling the glass nearer, which is safe for
  the front-limit requirement).  `GpuWalk_Ray` does not touch simulation/entity state
  or RNG, and reads only immutable map/tree data, so it is safe against the helper
  face sorter and cannot influence replays.

### 2.4 Low — “nearest tenth” is actually the fifth nearest of 40

**Location:** `src/engine/gpu/gpu_scene.c:1464` (`least[RAYS_X * RAYS_Y / 10 + 1]` = 5)
and `:1488` (`least[n - 1]` with `n` saturating at 5).

The comment and requirement say the nearest **tenth** of 40 rays (= 4 rays), but the
code keeps and uses the 5th nearest (12.5 %), which pulls the glass in more often than
specified.  `test_depth` even computes the “fifth nearest” and bakes that in.
**Fix:** use `leasts = RAYS_X * RAYS_Y / 10` (4) and update the test/comment; or update
the specification if the 5th ray was intentional.

---

## 3. `pal_n3ds.c` and `pal_gpu_n3ds.c` presentation path

### 3.1 Medium — partial right-eye buffer allocation

**Locations:** `src/pal/n3ds/pal_n3ds.c:390-397`; checks at
`src/pal/n3ds/pal_gpu_n3ds.c:322` and `:777`; use at `:814`.

`top_open` allocates `top.right[0]`, `[1]`, `[2]` independently with `linearAlloc` and
never checks any return.  `PAL_Gpu_Info` and `draw()` gate stereo only on
`n3ds_top_right(2) != NULL`.  If the heap can only satisfy two allocations (for example
`right[0]` or `right[1]` fails while `right[2]` succeeds), `draw()` sets `eyes = 2` and
passes `n3ds_top_right(i) == NULL` to `C3D_SyncDisplayTransfer` (DMA destination 0), and
`top_send(i)` passes a NULL `fb_b` to `gspPresentBuffer` with `TOP_MODE_DEEP`.

**Proposed fix:** allocate all three, free them all and leave stereo off if any fails
(or gate stereo on all indices being non-NULL and have each buffer use its own
availability).

### 3.2 Medium/low — PPF event counting / timeout / stale-event race

**Locations:** `src/pal/n3ds/pal_gpu_n3ds.c:87-113` (`on_copied`, `n3ds_gpu_idle`),
`:795-797` (`G->eyes`/`copied`/`buffer` setup).

- `on_copied` counts every PPF event while `G->buffer >= 0`.  PPF is also signalled by
  texture copies (`GX_TextureCopy`).  Normal ordering (left display transfer, right
  display transfer, later texture copy) makes the first two events belong to the
  picture; but if a picture is timed out in `n3ds_gpu_idle`, `G->copied = G->eyes;
  on_copied(NULL)` marks the buffer ready with `deep = G->eyes > 1` while the GPU may
  still not have written the right eye (or a stale PPF may be in flight).  A late PPF
  arriving after timeout can also be counted against the **next** picture's
  `G->copied`, causing it to be declared ready after one event and showing a stale
  right-eye buffer.
- `G->eyes`, `G->copied`, `G->buffer` are plain `volatile int` shared between the helper
  draw thread and the GSP event thread; `++G->copied` is not atomic and the timeout path
  writes `G->copied` from the main thread concurrently with the callback.
- `on_copied` sets `G->buffer = -1` before `n3ds_top_ready(i, G->eyes > 1)`.  A main
  thread polling `G->buffer` in `n3ds_gpu_idle` can leave the wait before the
  `n3ds_top_ready` call and before `G->eyes` is evaluated, and the next draw could reset
  `G->eyes` for the new picture; at minimum capture `deep = G->eyes > 1` before
  clearing `G->buffer`, and publish `n3ds_top_ready` before signalling completion.

**Proposed fix:** use an atomic `copied` and capture deep/eyes locally; order
`n3ds_top_ready` before releasing `buffer`/signalling `done`; tag or disarm events per
picture (e.g. a generation counter checked in `on_copied`); do not mark a picture ready
with `deep=1` on timeout unless the right transfer was confirmed (prefer falling back
to flat `deep=0` on timeout).

### 3.3 Checked and found right in presentation

- **TOP_MODE / TOP_MODE_DEEP:** I verified against libctru's `gfxPresentFramebuffer`:
  top-screen 3D disabled sets `BIT(6)`, 3D enabled sets `BIT(5)`, and `BIT(8)` selects
  linear framebuffer (matching `gfxInit(..., false)` which allocates linear).  The new
  constants are correct.
- **Right buffers memory management:** `top.right[0..2]` are freed in `PAL_Shutdown`
  and nulled; no leak found on normal shutdown.  `top.deep[i]` is per-buffer, set under
  `top.lock` in `n3ds_top_ready` (along with `newest` and `pace_ready`), and read under
  `top.lock` in `top_send`.  Software `present()` correctly calls `n3ds_top_ready(buffer, 0)`,
  so switching from GPU 3D to software clears the deep flag for that buffer.
- **2D↔3D changes under way:** `Gpu_Begin` resets `P->glass`/`apart` and `focus` to 0
  when `eye_slope` becomes 0 or `P->map == NULL`; `draw()` derives `eyes` from the
  picture's `apart`/`focus`; `G->eyes` is set before the buffer/transfers and
  `on_copied` waits for the matching number of PPF events; `top_send` uses the
  per-buffer `deep` flag.  First picture after switch works provided all right buffers
  exist (see 3.1) and events are not stale (3.2).
- **First picture after open:** `PAL_Gpu_Open` allocates right buffers during
  `PAL_Init` before opening the chip; `PAL_Gpu_Info` returns depth only when slider
  exists and `right[2]` exists; `Gpu_Start` sets `P->follow = 500` and `Gpu_SetDepth(1,1)`
  before `Engine_FollowRenderer` applies stored cvars.
- **Direct cache flush:** `flush_open()` closes the `hb:ldr` probe handle, `n3ds_flush`
  checks the return of `svcFlushProcessDataCache` and falls back to
  `GSPGPU_FlushDataCache` on any failure.  I verified why `C3D_FrameEnd(GX_CMDLIST_FLUSH)`
  is paired with the manual linear-heap flush: libctru/citro3d's `C3D_FrameEnd` with
  flags=0 performs its own `GSPGPU_FlushDataCache(__ctru_linear_heap, size)`; the new
  flag skips it, so line 820 is required and is placed before `C3D_FrameEnd` queues the
  GX command list.  (No correctness issue; note the whole-heap flush is still a
  per-picture cost.)
- **`n3ds_top_newest` / `PAL_Gpu_ReadPixels`:** returns the left buffer as before;
  left-eye readback is unchanged for stereo.
- **`PAL_Shutdown` order:** GPU close (which drains jobs/PPF) precedes freeing right
  buffers; allocations are static and nulled, so repeated shutdown is safe.

---

## 4. `gpu_scene.c` `glass()`, `Gpu_Begin`, `gpu_walk.c` `GpuWalk_Ray`

### 4.1 Medium — command-buffer overflow guard is too late and the fallback is larger

**Locations:** `src/pal/n3ds/pal_gpu_n3ds.c:764-771` (`room`), `:798-811` (`draw`).

`room()` is only consulted in the right-eye raw-copy branch, **after** the right eye's
`begin_eye()` has already emitted its clear/setup/first-draw commands.  The first eye is
never room-checked at all, and `C3D_SyncDisplayTransfer`/`C3D_FrameEnd` padding/extra
commands are only covered by an arbitrary 1024-word margin.  If `room()` returns false,
the code calls `rest_of_eye()`, which emits the right eye's remaining draws through
citro3d.  That is at least as many words as the copy (often more because citro3d's
cached state differs from the copied end-state), so a picture that could not fit the
copy will certainly not fit the fallback.  The buffer is sized `2 * C3D_DEFAULT_CMDBUF_SIZE`,
but both eyes together need ~`2 * (one eye's commands) + right first draw + duplicated
set_over uniforms + split padding`; a picture whose one-eye command list was near the
old default limit can exceed the doubled buffer even before the fallback.

**Concrete failing case:** a large lit map/view with ~1000 draws and frequent state
changes whose command list is near the old 0x40000-byte budget: after the left split
there is less room than `to - from`; `room()` returns false; `rest_of_eye()` emits the
right eye's draws again and overruns `gpuCmdBufSize` (libctru's `GPUCMD_Add` assumes
enough space; the comment itself notes “too many stop the program without a word”).

**Proposed fix:** check room before starting the right eye (using the left chunk size
plus a realistic extra margin), and on failure degrade to a single-eye/flat picture
(`eyes = 1`, `deep = 0`, copy/point right to left or leave right unused) rather than
emitting a full second-eye command stream; similarly guard the first eye or split its
command generation into chunks.  Also ensure `room()` accounts for the commands already
emitted by the right first draw by checking before `begin_eye`.

### 4.2 Low/medium — raw copy is skipped whenever there is no overlay

**Location:** `src/pal/n3ds/pal_gpu_n3ds.c:806`.

`else if (first != NULL && over && room(to - from))` requires `over` to be true.
When a caller presents with `over == NULL` (or non-multiple-of-8 dimensions — the
condition at line 778), the second eye is rendered through citro3d instead of copied.
This contradicts “remaining commands are copied raw” for those presentations, doubles
CPU command emission and command-buffer pressure (see 4.1) and applies to e.g.
`Gpu_Show(NULL, 0, 0)` and any no-HUD/screenshot path.  (Current in-game callers pass
the 320×200 overlay, so it does not trigger there today.)

**Proposed fix:** allow raw copy whenever `first != NULL && room(...)`; for the
no-overlay case resync citro3d's cached state explicitly after the copy (or at least
force the same dirty bits `set_over` would, including the light-env mask fix from #1.2).

### 4.3 Low/medium — NaN and edge-case handling in the ray/glass path

**Locations:** `src/engine/gpu/gpu_walk.c:216-222` (`on_a_face`), `:228-270` (`ray`,
`GpuWalk_Ray`); `src/engine/gpu/gpu_scene.c:1453-1457` (`Gpu_SetFocus`).

- `on_a_face` uses the form `if (x < f->mins[k] - 1 || x > f->maxs[k] + 1) break;`.
  With `x = NaN`, both comparisons are false, so `k` reaches 3 and **every face on the
  node counts as a hit** at a NaN distance.  A NaN camera direction or NaN face/plane
  data can therefore make `GpuWalk_Ray` return NaN; in `glass()`, NaN comparisons then
  fall through the sort and ultimately clamp `want` to 40 for the affected rows (up to
  four frames per meter row while `P->met` retains it), causing an arbitrary focus pop.
  Fix: invert the test so NaN fails, e.g. `if (!(x >= f->mins[k] - 1.0f &&
  x <= f->maxs[k] + 1.0f)) break;`, and reject non-finite intersections in `ray()` /
  `GpuWalk_Ray` (`isfinite`), and/or ignore non-finite depths in `glass()`.
- A ray lying exactly in a node's plane (or starting exactly on a face plane and heading
  to the positive side) is treated as same-side (`(d0 >= 0) == (d1 >= 0)`), so faces on
  that plane are not tested at `t0`; this is a measure-zero but real exact-input case.
- `GpuWalk_Ray` with an empty map and `map->faces == NULL` still evaluates
  `&r->map->faces[n->first[side]]` only if count > 0 (so normally not executed), but the
  empty-map path is otherwise safe (`tree->count == 0` → returns `far`).
- `Gpu_SetFocus` ignores distances `<= 50` or `>= 5000`.  If the camera boom zooms beyond
  5000 units or a scripted camera gets within 50 units, `P->follow` silently keeps the
  stale previous distance (potentially wrong glass scale by an arbitrary factor).
  Fix: clamp to valid range instead of dropping the update, or record the distance and
  clamp in `glass()`.

### 4.4 Checked and found right in `Gpu_*` state / order

- `Gpu_Begin` clears the whole `pal_gpu_picture` with `memset(p, 0, sizeof *p)` before
  filling it, so `apart`/`focus` are zero unless `PAL_Gpu_Info` succeeds and stereo is
  active; when stereo is off or `P->map == NULL`, `P->glass` and `p->apart` are reset to
  0.  `build()` resets `P->glass = 0` on map/look/brighter changes, and the first
  `glass()` call (`P->glass == 0`) refreshes all 40 rays with full gain, so the first
  picture of a new map does not use stale rays.  `P->ray` cycles 0..4 and `P->met` is
  overwritten before use; no out-of-bounds index exists in `glass()` or `GpuWalk_Ray`.
- Turning 3D off via slider/depth/style resets focus/apart in `Gpu_Begin`; new maps
  reset glass via `build()`.  `Gpu_Forget()` alone does not clear `P->glass` or the
  old `P->picture.apart/focus` (so a `Gpu_Show` immediately after `Gpu_Forget` with no
  new `Gpu_Begin` can present stale stereo fields with 0 draws); minor, but worth
  clearing in `Gpu_Forget` if that path is reachable on 3DS.
- `GpuWalk_Ray` is thread-safe against the helper face sorter (no shared `W` state, no
  writes), does not consume RNG or mutate entities, and therefore cannot alter
  simulation or replays.  `GpuWalk_Faces` still uses the global `W` and is not
  re-entrant, but it is not called concurrently with `glass()`.
- `GpuWalk_Ray` skips the same `WORLD_EMIT_SKIP_MASK` / `WORLD_NO_TEXTURE` faces that
  the draw path skips, and the BSP node side lists match `GpuWalk_Build`/`visit`.

---

## 5. Menu and cvars

**Checked and found right:**
- `stereo_style` and `stereo_depth` are registered in `CON_Init`
  (`engine_subsystems.c:2404-2405`) with `CON_FLAG_CLAMP | CON_FLAG_ARCHIVE`, ranges
  `0..1` and `0..10`; `Userdef_Save()` walks every archived cvar and writes `%g`, so
  saving/loading works by inspection (though no selftest covers these two variables).
- `Engine_FollowRenderer` maps cvar values correctly:
  `style != 0` → deep (`k_depth[1]` {0.032,1.25}), `depth * 0.1` → amount 0..1;
  `Gpu_SetDepth` clamps to 0..1.  `Gpu_Start` initialises `follow=500`, depth deep/1.0
  before the first `FollowRenderer`.
- Menu items: `k_video_chip` has Light, Shadows, 3D Style, 3D Depth, Gamma, Brightness,
  Contrast, Back; `chip_only()` selects it only when `host.chipOnly()` is true
  (`PAL_Gpu_Only()`; desktop returns 0), so the **PC does not show the 3D rows**.
  On PC, `k_video` contains only GAMMA/BRIGHTNESS/CONTRAST/Screen Size/Blit
  Overlays/Light/Shadows/Back.  `Menu_OnVideoScreen()` is false on chipOnly, and
  `phase_input`'s Screen Size/Blit overlays index handling is only used on the normal
  Video screen, so the chip-only screen has no index-mismatch issue.
- `3D Style` is a type-4 two-choice item; `activate_value_item` switches it via
  `Menu_Adjust` because `hi == 1`; `3D Depth` has `hi == 10`, so Enter does nothing and
  Left/Right step by 1; `Menu_Adjust` composes `"stereo_depth N"` with pending type 4,
  which `apply_menu_command` routes through the console.  The menu selftest's pending
  command strings match the implementation.
- `Menu_ItemNote` greys `gpu_*`/`stereo_*` rows with the “no card” note when
  `noChip`, and greys `gpu_*` rows on PC when `gpu_renderer == 0`; Back/navigation
  counts match `k_video` (9) and `k_video_chip` (8).  `Menu_Activate` on chipOnly index 0
  toggles Light (not Video Modes), matching the test.

**Finding 5.1 (low/medium) — 2DS still offers 3D Style/Depth; `PAL_Gpu_Only` is unconditional:**
- `src/pal/n3ds/pal_gpu_n3ds.c:256-264` detects `2DS`/`N2DSXL` and
  `:322` returns `depth = 0` for them, so stereo is flat, but
  `src/engine/menu/menu.c:162-171` (`k_video_chip`) still shows “3D Style” and
  “3D Depth” on a 2DS because the menu only knows `chipOnly()`; changing them has no
  effect.  There is no API exposing “has a depth slider” to `MenuHost`.  Fix: expose a
  `PAL_Gpu_HasDepth()`/slider-present flag (or put it in `pal_gpu_info`) and hide or
  grey the 3D rows when absent.
- `PAL_Gpu_Only()` (`pal_gpu_n3ds.c:876`) returns 1 for **every** 3DS model, while
  `pal.h:1079-1081` documents it as “processor too slow… (Old 3DS)”.  If New 3DS is
  intended to keep the software choice, this is a model-independent regression; if all
  3DS models are intentionally chip-only, the header comment should be corrected.
  Low severity because the port may deliberately be chip-only everywhere.

---

## 6. `gpu_scene_selftest.c` `test_depth`: does it prove what it says?

**No, not fully.**  It is a useful smoke test but leaves the important claims
unproven and allows real failures.

**Location:** `src/engine/gpu/tests/gpu_scene_selftest.c:428-526` (plus `test_fit` at
`:244-272`, call at `:1161`).

1. **Projection claims are not tested at all.**  `test_depth` only inspects
   `g_picture.apart / g_picture.focus` and checks the ratio between classic and deep is
   `0.05/0.032`.  It never projects a point at `Z = focus` through `begin_eye`/the clip
   rows, never checks that left/right are assigned to the left/right buffers, never
   checks the far-point separation in columns, and never calls `Gpu_FitView` in the
   depth loop (the view is a plain 320×200 / 4:3 view, fake chip 640×480).  `test_fit`
   runs with `g_depth == 0`, so the new `eye_slope` widening term in `Gpu_FitView` is
   never exercised; the near-field culling bug (#1) is invisible to the suite.
2. **`ray_by_hand` is not an independent oracle.**  It iterates all tree nodes and
   tests the **same** node-side face lists with the **same** ±1 bounding-box test as
   `on_a_face`, only at each node's infinite plane crossing.  It cannot detect wrong
   BSP-side assignment, `on_a_face`'s box approximation/false positives, NaN
   behaviour, rays parallel/on a plane, or a missed child.  It does not test against
   actual face polygons or against `GpuWalk_Faces`.
3. **Tolerances admit failures:** `same >= 1560` allows up to 40 of 1600 rays (2.5 %) to
   disagree with the hand ray by ≥0.5; `nearer == 0` only catches hits that are too
   near (`t < hand - 0.5`) and says nothing about missed/too-far hits (`t > hand + 0.5`)
   beyond the `same` allowance; `order <= 4` allows up to 4 of 80 cases where
   `focus > fifth_nearest * factor + 1`, i.e. cases that **violate** the very
   bound the test claims to enforce.  `held` requiring `> 5 && < 75` is arbitrary:
   a perfectly conservative implementation that holds back glass in all 80 random
   views would fail the `< 75` check.
4. **Only the first-picture path is tested.**  `Gpu_Forget()` before each
   `Gpu_Begin` forces `build()` and resets `P->glass = 0`, so every test is the
   full-40-ray first frame with gain 1.  The actual per-frame path (one row of 8 rays
   updated round-robin from stale `P->met` rows), the `0.1` smoothing, downward
   transitions and hysteresis are never exercised — so the smoothing violation (#3)
   and any stale-row bug would pass.  There is no test for empty map, camera outside
   the world, NaN, slider toggle sequences, or changing style mid-run.
5. They do prove one useful thing: a ray never returns **nearer** than the hand
   plane/box intersection (`nearer == 0`), which matches the conservative “pulls the
   glass nearer, never farther” design, and `met > 800` ensures the random sample
   actually hits many faces.

---

## Verdict

**Request changes.**  The core stereo projection, far-point convergence, left/right
assignment, overlay flattening, swap/buffer handoff, 2D/3D mode switching, cache-flush
pairing, PC menu hiding, and cvar ranges/defaults all check out.  However, the port has
two high-severity correctness defects (near-field stereo culling loses faces visible to
one eye, and the raw-copied second eye desynchronizes citro3d's light-enable mask for
the next picture), plus a hard front-limit violation during focus smoothing and several
buffer/NaN/presentation edges that should be fixed before sign-off.

## Resolution (after the review)

| | |
|---|---|
| 1 | Fixed: the side planes start from as far out as the eye can be. `test_depth_fit` fails without that |
| 2 | Fixed: the lights that are on are written anew after a copy |
| 3 | Partly: towards something nearer the plane now moves three times as fast (0.3 of the way at each picture). A hard limit would make the world jump at each cut of the camera |
| 4 | Fixed: without room for the second eye that picture is flat. The commands took 16 % of their room in four heavy places |
| 5 | Fixed |
| 6 | Fixed: three buffers for the right eye or none |
| 7 | Fixed: order of the two steps; a picture that was given up is shown flat. A late event meets no picture: the next one begins only when the chip's queue is empty |
| 8 | Fixed: copied without the status picture, too |
| 9 | Not changed: with the fifth nearest of 40 at the limit, four, a tenth, lie beyond it |
| 10 | Not changed: the camera is never NaN |
| 11 | Accepted: on a 2DS the two rows do nothing |
| 12 | `test_depth_fit` is new |

Beyond the review: the chip's early depth test was tried and taken out. It saved 2 ms, but on the console far faces that are in sight were
missing at two of four places. Checked by a second review: `stereo-3d-fixes.md`.
