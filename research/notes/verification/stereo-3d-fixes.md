# Verification of stereoscopic 3D fixes (3DS)

**Reviewed by:** `litellm/deepseek-v4.1-flash` (mandated adversarial verifier).
**Scope:** the fixes since `evidence/stereo-3d.md`, against `evidence/change.diff`,
`evidence/since-first-review.txt`, the current source, and `/opt/devkitpro/libctru`
(headers plus disassembly of `allocateHeaps.o`, `ctru_init.o`, `stack_adjust.o`,
`light.o`, `lightenv.o`, `base.o`, `renderqueue.o`, `gpu.o`).  No source was edited;
no build was run.

---

## 1. `src/pal/n3ds/pal_n3ds_heap.c` — PASS (no defect found)

Verified against libctru 2.7.0 `allocateHeaps.o`:
- Same query: `svcGetResourceLimit(CUR_PROCESS_HANDLE)`, `RESLIMIT_COMMIT`, limit minus
  current value, 4 KiB mask (`pal_n3ds_heap.c:28-33`).
- Same calls and flags: linear `MEMOP_ALLOC_LINEAR` (0x10003) at 0, perm
  `MEMPERM_READWRITE` (3); heap `MEMOP_ALLOC` (3) at `OS_HEAP_AREA_BEGIN`, perm 3
  (`:35`, `:39`).
- Same tail: `mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END)` (0x10000000..0x14000000),
  `fake_heap_start = __ctru_heap`, `fake_heap_end = start + __ctru_heap_size`
  (`:44-46`).
- Strong override replaces libctru's weak `__system_allocateHeaps`; `__ctru_heap` still
  pulls `allocateHeaps.o` for the weak `__ctru_heap_size`/BSS storage.  Both 3DSX and
  CIA enter through `__libctru_init`, so the CIA case is covered the same way; the
  exheader's commit limit is what is honoured.
- Old 3DS arithmetic: with `left = 47800 KiB + 14336 KiB`, `left < MAIN_HEAP`, heap is
  exactly 47800 KiB.  New 3DS: cap 64 MiB avoids the refused 107 MiB request.

Intentional differences, none a defect here: linear is allocated before the heap (disjoint
areas; libctru does heap first); the heap is capped at 64 MiB and retried down to 32 MiB
on failure.  Low note only: a nonzero pre-set `__ctru_heap_size` is ignored (nothing in
this tree sets it), and `left <= LINEAR_HEAP`/failure below 32 MiB panics like libctru
does on its first failure.  The 64 MiB cap leaves ~43 MiB unused on New 3DS; measured
resident use is ~30 MiB, so acceptable.

## 2. `src/pal/n3ds/pal_gpu_n3ds.c`

**2.1 Medium — `draw()` room check is still after the right eye's `begin_eye()`**
(`pal_gpu_n3ds.c:797-814`, `room` at `:765-771`).
Concrete failing case: a large picture whose single-eye command list is ~131,050 words
(fits the doubled 2×0x40000-byte buffer).  After the left split only ~22 words remain;
the right `begin_eye()` emits its clear/uniforms/first draw and `GPUCMD_Add` calls
`svcBreak(0)` at the first overflow, before `room(to-from)` is ever reached.
Fix: check the remaining room **before** emitting `begin_eye` for the right eye (budget
`to-from` plus the fixed per-eye overhead), and leave a guard for an overfull left eye;
on failure fall through to the flat/one-eye path below.

**2.2 Medium/low — the no-room fallback presents a torn right eye as deep**
(`pal_gpu_n3ds.c:808-817`).
Concrete failing case: `room(to-from)` false; the right eye has only the clear plus the
first draw (no remaining draws, no overlay), yet `G->eyes` stays 2 and `on_copied` marks
the buffer `deep=1`.  The viewer sees a full left eye and a nearly empty right eye, worse
than flat.  Fix: when room is insufficient, present the picture flat (e.g. set
`G->eyes = 1`, skip the second transfer/copy left to both, or force `deep=0`).

**2.3 Low — timeout still leaves a PPF-stale-event race and a data race**
(`pal_gpu_n3ds.c:87-113`, `:795-797`).
The order fix is good: `n3ds_top_ready` now precedes `G->buffer = -1` and the signal.
But after a >1 s timeout, `n3ds_gpu_idle` sets `G->eyes = 1` and calls `on_copied`
from the main thread while the GSP callback may still be in flight; `++G->copied` and
`G->eyes` are non-atomic volatiles, so two `on_copied` calls can run concurrently and
the final `deep` flag is whichever `n3ds_top_ready` wins.  A late PPF delivered after
the timeout and after the next picture sets `G->buffer` is counted as that picture's
first eye, so the next picture can be marked ready with a stale right buffer.
Fix: tag events per picture (generation id checked in `on_copied`), make the release
path atomic/single-owner, and do not let a post-timeout event count for the next picture.

**Verified in this file:** raw copy without an overlay works (the copy covers only the
remaining world draws, then `set_over` resyncs citro3d); `first == NULL` clears both eyes
and draws the overlay through `rest_of_eye` without dereferencing; and forcing
`G->env.flags |= C3DF_LightEnv_LCDirty` **is sufficient** for the next picture's lights:
in `lightenv.o`, `C3Di_LightEnvUpdate` recomputes `numLights`/mask only when flag bit 2
is set, reading each lamp's `C3DF_Light_Enabled` bit; the bit survives
`SyncDisplayTransfer`/`FrameEnd`, and the next picture's `lamps()` updates the lamp
objects before the first `C3D_DrawElements` triggers `C3Di_UpdateContext`.

## 3. `src/engine/gpu/gpu_scene.c`

**3.1 Medium — finding 3 is not fixed: 0.3 smoothing is still not a hard clamp**
(`gpu_scene.c:1488-1492`).
Concrete failing case: previous `P->glass = 500`, fifth-nearest depth `d = 100`, classic
style (`far = 0.05`, `DEPTH_FRONT = 0.05`), so `most = 200`.  After the frame
`P->glass = 500 + (200 - 500) * 0.3 = 410`; a point at `Z = 100` has separation
`400 * 0.05 * (410/100 - 1) = 62` columns, far over 20.  Thereafter
`P->glass = 200 + 300 * 0.7^n`, still `> 200` for every finite `n` (more than 20 columns
for ~20 frames), so the stated hard front limit is still violated through transitions.
Fix: after smoothing, enforce `if (P->glass > most) P->glass = most;` (or snap whenever
`want < P->glass`); keep the 40 floor.

**3.2 Side planes — PASS for the geometry (with the 3.1 caveat)**
(`gpu_scene.c:1528`, `:1536`).
With `a = slope * focus_actual`, the right eye spans
`[a - (h+slope)Z, a + (h-slope)Z]`; the new left/right planes give
`|X| <= (h+slope)Z + aside`.  With `aside = slope * max(k*glass*follow, P->glass)` this
contains both eyes for every `Z >= p->near = 20` (even the 40-floor case keeps a
`2*slope*20` margin); moving the vertex `plane[3]` by `+aside` widens both sides
symmetrically because the two normals have opposite `right` components.  I found no
visible point outside either plane once 3.1 is fixed.

## 4. `n3ds_top_right` and desktop depth — PASS

`pal_n3ds.c:767-770` makes all three right buffers all-or-none; both `PAL_Gpu_Info`
(`pal_gpu_n3ds.c:322`) and `draw()` (`:777`, `:817`) gate on it, so a partial allocation
disables stereo safely and shutdown frees any allocated ones (`pal_n3ds.c:522-525`).
`pal/desktop/pal_gpu.c:254` sets `depth = 0.0f`, eliminating the uninitialised field.

## 5. `test_depth_fit` — useful but does not cover the new hard branch

`src/engine/gpu/tests/gpu_scene_selftest.c:455-491` (called at `:1202`).
It would fail for the original unshifted planes (classic, Z=21, outer edge ~41.7 >
~20.7) and covers both eyes, both edges, both styles.  However it only runs
`deep = 0` then `1` after `Gpu_Forget`, with `P->glass = 0` or lower than the new
`most`, so the `max(most, P->glass)` branch (`gpu_scene.c:1528`) that exists for
smoothed down-transitions (e.g. deep→classic or a previous large focus) never dominates;
a regression there passes.  It also never tests consecutive-frame smoothing, so 3.1
passes.  Fix: add a deep→classic (or large-old-`P->glass`) pass and a two-frame
camera/geometry-change check of the 20-column limit; optional cleanup:
`Gpu_SetDepth(1, 0.0f)` after `:490` (the test leaves `P->deep=1, P->depth=1`).

## Rejected findings

- **9 — agree.** `least[4]` is the 5th-nearest of 40; placing it at `focus = 2*d5`
  makes the four nearer rays the tenth allowed beyond 20 columns, and the 5th is exactly
  at 20 ("more than" is not met).  Ties at `d5` are also at exactly 20, not over.
- **10 — agree on NaN** (shipping camera/entity/map data are finite; the `on_a_face` NaN
  path is not reachable), **but** the range part of finding 10 remains: `Gpu_SetFocus`
  (`gpu_scene.c:1453-1457`) silently drops `distance <= 50` or `>= 5000`; a scripted
  camera/eye or large-coordinate view beyond 5000 leaves `P->follow` stale (wrong glass
  scale), low severity.  Fix: clamp into range instead of ignoring.
- **11 — partly agree.** The 2DS rows are inert (slider false → `PAL_Gpu_Info.depth = 0`
  → flat); UI noise only.  But `PAL_Gpu_Only()` (`pal_gpu_n3ds.c:879`) still returns 1
  on New 3DS while `pal.h:1080` documents "(Old 3DS)"; fix the comment or return
  `!isNew` if New 3DS software mode is intended (low).

---

**Verdict: Request changes — the heap override, light-state dirty fix, all-or-none buffers, desktop depth, and the widened side planes check out, but the 20-column hard front limit is still only softened (0.3), the command-buffer no-room guard still runs after the right eye starts and presents a torn eye when it fires, and the timeout path still has stale-PPF/data races; add the missing test coverage for those branches.**

## Resolution (after the review)

| | |
|---|---|
| 2.1, 2.2 | Fixed: the room is checked before the second eye begins; without it that picture is flat |
| 2.3 | Accepted: it takes a chip that gives no answer for a second, and the next picture begins only when its queue is empty |
| 3.1 | On purpose: with a hard limit the world would jump at every cut of the camera. After 7 pictures nine tenths of the way are done |
| 5 | Accepted |
| 10 | Fixed: a distance out of range counts as the nearest one within |
| 11 | Fixed: the comment. A New 3DS offers only the chip, too |
