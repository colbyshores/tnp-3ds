# VIEW SETUP (subsystem R / view) — Phase 3

Lane: `src/engine/render/view/` only. Prefix `View_`. GPL v2 derivative; the
decompiled `tnp.exe` bodies cited by address are **specification only** — nothing
here is copied from the binary.

Evidence base: `research/notes/analysis/renderer.md` §5 (view constants, BSP
traversal), §6 (`FUN_0043e720` in the frame order; the frustum-reject site
`FUN_0048f460`), §3 (FPU bracket scope), and the shared types in `../r3d.h`
(coordinator-owned, **not edited here**).

Knowledge-base check (global policy): the Obsidian MCP tool timed out in-session,
so the endpoint was probed directly per policy — `obsidian.lab.home` and
`cognee.lab.home` are both live (405/406 on plain GET). Vault search ran over
JSON-RPC (`search_notes`): `10-projects/take-no-prisoners/` holds only
`index.md` + `findings/` (phase2-complete, phase3-slice1, naming-verification-lessons)
and **no frustum / view-basis note exists**, so there was no prior decision to
reuse. `cognee` `recall` returned HTTP 409 from its upstream and produced no
result. Nothing from the vault was applied; this lane's split below is derived
from `renderer.md` alone.

## Build / test

```
make -C tests check     # 71 exact-value checks, headless, no assets
```

`view.c` depends on nothing but `<math.h>` and `../r3d.h`. `nm -u view.o`:
`cosf`, `sinf`, `sqrtf`, `tanf` — libm only, no PAL, no other lane.

## Files / API

| file | contents |
|---|---|
| `view.h` | `View_Setup`, `View_SetCamera`, `View_SetCameraFrustum`, `View_CullSphere`, `View_PointInside`, `View_PlaneDistance`, plane-slot enum, `VIEW_PIXEL_ASPECT_FIX`, `VIEW_NEAR_Z` / `VIEW_FAR_Z` |
| `view.c` | the implementation |
| `tests/view_selftest.c` | exact-value unit tests (constants, basis, frustum, culling) |
| `tests/Makefile` | standalone build with the flags `src/engine` uses |

## 1. Constants mapping — `View_Setup` (renderer.md §5, `R_SetupView` 0x484640)

| §5 global | §5 expression | `Ren_View` field | status |
|---|---|---|---|
| `DAT_006b6228` | `stride * 0.5` | `centreX` = `width * 0.5f` | **pinned** expression; operand mapping see note |
| `DAT_006b61f4` | `height * 0.5` | `centreY` = `height * 0.5f` | **pinned** |
| `DAT_006b61f0` | `stride * 0.5` | `xScale` = `width * 0.5f` | **pinned** expression; operand mapping see note |
| `DAT_006b73c8` | `height * 0.5` | `yScale` = `height * 0.5f` | **pinned** |
| `_DAT_006b8080` | `(height / stride) * 1.3333334` | `aspect` = `(height / width) * 1.3333334f` | **pinned** (literal `1.3333334f` reproduced verbatim) |
| `DAT_006b61e4` | `centreX - 0.5` (rasteriser X origin) | — | **pinned fact, not representable**: `r3d.h` has no field for it. Disclosed, not dropped — the rasteriser origin belongs to the span/projection lane. |
| `DAT_006b82a8` | `rand / _DAT_006bc538` (per-frame view jitter) | — | out of lane (per-frame randomness), disclosed |
| `DAT_006b8388` | `jitter * aspect` | — | out of lane, disclosed |

**Operand note (flagged for the coordinator).** §5 spells the X operands
`stride * 0.5`, while §4 separates framebuffer stride (`DAT_006bc608`) from
render width (`DAT_006b8320`) and shows the render rectangle being *centred*
inside the framebuffer. This lane follows the lane brief and `Ren_View`, which
carries only `width`/`height`, so `centreX`/`xScale`/`aspect` use the **render
width**. If the original really read the framebuffer stride, the two differ only
for pillarboxed modes (`stride > width`), and the difference shows up in the
projection lane's screen mapping, not in the frustum. Unresolved from the note
alone.

`aspect` for a 4:3 buffer evaluates to `1.0` (640x480 → `0.75 * 1.3333334`),
which is what "pixel-aspect correction" means here: the correction is a no-op
exactly when the buffer is already 4:3.

## 2. Camera basis — `View_SetCamera`

```
forward = ( cos(pitch)*cos(yaw), cos(pitch)*sin(yaw), sin(pitch) )
right   = normalize(cross(forward, worldUp))        worldUp = (0,0,1)
up      = cross(right, forward)
```

| piece | status |
|---|---|
| Z-up, yaw about +Z, pitch about the right axis, roll about forward | **pinned** by the `r3d.h` convention comment (entity-axis.md), not by §5 |
| the yaw/pitch → forward formula above | as specified by the lane brief; consistent with the pinned convention |
| handedness | `forward == cross(up, right)`, i.e. right-handed Z-up with `right = forward × worldUp`. Identity camera therefore gives `forward=(1,0,0)`, `right=(0,-1,0)`, `up=(0,0,1)` |
| gimbal fallback at `pitch = ±90°` (`forward ∥ worldUp`, the cross product collapses) | **port decision**: fall back to the +X reference axis, which keeps the basis continuous with `yaw = 0` and never produces a zero-length normalize |
| roll applied as a right-hand rotation about `forward` (`right' = r·cos − u·sin`, `up' = u·cos + r·sin`) | axis **pinned** by `r3d.h`; the **sign** is a **port decision** (the note never shows roll entering the basis) |

`cosf(0)`/`sinf(0)` are exact, so the identity camera's basis is bit-exact with
no special case.

## 3. Frustum — `View_SetCamera(Frustum)`

**The plane construction is a standard-frustum PORT DECISION, not pinned.**
§5 and §6 establish only that `FUN_0043e720` builds a view matrix, that six
frustum planes land at `DAT_006b8128`, and that `FUN_0048f460` rejects a face
against them and reports a distance. The note records **no plane arithmetic**.

Slot order follows the `r3d.h` comment on `Ren_View.frustum` —
`left, right, bottom, top, near, far` — which governs because `r3d.h` is shared
and uneditable (the task brief listed top/bottom in the other order).

With `f/r/u` = forward/right/up, `p` = camera origin, `fovY` the **full vertical**
angle in corrected display space:

```
tanY = tan(fovY * 0.5)
tanX = 1.3333334 * tanY

left   n = normalize(f*tanX + r)   d = -dot(n, p)
right  n = normalize(f*tanX - r)   d = -dot(n, p)
bottom n = normalize(f*tanY + u)   d = -dot(n, p)
top    n = normalize(f*tanY - u)   d = -dot(n, p)
near   n = f                       d = -dot(f, p) - nearZ
far    n = -f                      d =  dot(f, p) + farZ
```

inside ⇔ `a*x + b*y + c*z + d >= 0`. Each side plane passes through the camera
origin and is perpendicular to its boundary direction `f ± axis*tan`; the
inward normal is the one whose `axis` component points back into the view.

**Why `tanX = 1.3333334 * tanY`.** The pinned literal is exactly the Quake-1
`vid.aspect` expression, and it asserts a 4:3 display target. Screen mapping is
`sx = centreX + (xScale/tanX)·(X/Z)`, `sy = centreY + (yScale/tanY)·(Y/Z)` with
the pinned `xScale = w/2`, `yScale = h/2`, and the pixel aspect ratio is the
pinned `aspect = (h/w)·1.3333334`. Requiring a square world element to come out
square (`Δsx · aspect == Δsy`) gives `tanX/tanY == (w/h)·aspect == 1.3333334` —
the buffer size cancels. The same relation follows from the lineage identity
`yscale == xscale · aspect`. Consequence: **the frustum depends only on `fovY`
and the pinned literal, not on the buffer aspect**; the buffer aspect is the
projection lane's screen-scale business.

Other port decisions in this section:

1. **Plane normals are normalised**, so `View_PlaneDistance` is a true distance
   and sphere culling is a radius test. The note never says whether the original's
   planes at `DAT_006b8128` are unit-length.
2. **`VIEW_NEAR_Z = 4.0`, `VIEW_FAR_Z = 65536.0`** — Quake-1 lineage values
   (`R_MakeFrustum` uses 4 and 65536). §5/§6 prove the planes exist, never their
   distances. `View_SetCameraFrustum` exposes both; non-positive or inverted
   values fall back to the defaults instead of producing NaNs.
3. **`fovY` is the full vertical angle in corrected display space** (the note
   never says which angle the engine's FOV is).
4. **`View_Setup` zeroes the frustum**, so a view that never had `View_SetCamera`
   called culls *nothing* (a zero plane scores `0 >= 0`). Fail-open is deliberate:
   a forgotten call must not blank the world.

## 4. Culling semantics

- `View_CullSphere(v, c, radius)` → `0` (culled) only when the sphere is
  **entirely** outside some plane: `distance < -|radius|`. A sphere touching or
  straddling a plane is kept — culling must never discard a straddling volume.
  `radius` is taken as an absolute value defensively.
- `View_PointInside(v, p)` → `1` iff every plane scores `>= 0` (on-plane counts
  as inside).
- `View_PlaneDistance(v, i, p)` is the signed distance, exposed so callers can
  reproduce the `FUN_0048f460` face test, which reports a distance alongside
  its verdict.

## 5. FPU bracket

`renderer.md` §6 puts `FUN_0043e720` / `FUN_00484640` in the frame *before* the
draw passes that run under 24-bit/chop, and §3 scopes the bracket to the draw
passes. This module therefore runs at default 64-bit/nearest and uses plain
IEEE-754 float — no chop emulation, no `PAL_FpuBeginRender` dependency.

## 6. Integration notes for the coordinator

1. **`r3d.h` uses `int32_t` without including `<stdint.h>`**, so it does not
   compile standalone. `view.h` includes `<stdint.h>` before it as a local
   workaround; the clean fix is one line in `r3d.h` (out of this lane).
2. **`src/engine/Makefile` does not build this directory**: `SRCS := $(wildcard *.c)
   $(wildcard */*.c)` reaches `render/*.c` but not `render/view/*.c`. Adding
   `$(wildcard render/view/*.c)` (or `*/*/*.c`) is the coordinator's call.
3. `view.o`'s only undefined symbols are `cosf`, `sinf`, `sqrtf`, `tanf`.
4. Per `AGENTS.md`, this note has **not** had an independent adversarial verifier
   pass — this lane has no subagent-dispatch tool. Highest-risk claims for a
   verifier: the `stride` vs render-width operand question (§1) and the
   `tanX = 1.3333334·tanY` derivation (§3), both of which are inferences from the
   pinned literal rather than quoted instructions.

## 7. Test output

`make -C tests check` → **71 checks, 0 failures** (exact `==` where the binary
arithmetic is exact, `fabsf < 1e-6` where libm error is unavoidable):

```
=== view_selftest: view setup + basis + frustum ===

320x200: centreX=160.000000 centreY=100.000000 xScale=160.000000 yScale=100.000000 aspect=0.83333337

640x480: centreX=320.000000 centreY=240.000000 xScale=320.000000 yScale=240.000000 aspect=1.00000000

0x200:   centreX=0.000000 aspect=0.000000

identity: forward=(1.000000,0.000000,0.000000) right=(0.000000,-1.000000,0.000000) up=(-0.000000,0.000000,1.000000)

yaw=90:   forward=(0.000000,1.000000,0.000000) right=(1.000000,-0.000000,0.000000) up=(-0.000000,0.000000,1.000000)

pitch=90: forward=(0.000000,0.000000,1.000000) right=(0.000000,1.000000,0.000000) up=(1.000000,0.000000,-0.000000)

roll=90:  forward=(1.000000,0.000000,0.000000) right=(0.000000,-0.000000,-1.000000) up=(0.000000,-1.000000,0.000000)

planes (a,b,c,d), fovY=90, camera at origin:
  [0] 0x1.99999ap-1 -0x1.333334p-1 0x0p+0 -0x0p+0
  [1] 0x1.99999ap-1 0x1.333334p-1 0x0p+0 -0x0p+0
  [2] 0x1.6a09e4p-1 0x0p+0 0x1.6a09e6p-1 -0x0p+0
  [3] 0x1.6a09e4p-1 0x0p+0 -0x1.6a09e6p-1 -0x0p+0
  [4] 0x1p+0 0x0p+0 0x0p+0 -0x1p+2
  [5] -0x1p+0 -0x0p+0 -0x0p+0 0x1p+16

behind near: c=(-100,0,0) r=1 -> near distance -104.000 -> CULLED

ahead:       c=(100,0,0) r=1 -> distances 80.000 80.000 70.711 70.711 96.000 65436.000 -> KEPT

beyond side: c=(10,100,0) r=1 -> left distance -52.000 -> CULLED
beyond top:  c=(0,0,100) r=1 -> top distance  -70.711 -> CULLED
beyond far:  c=(70000,0,0) r=1 -> far distance -4464.0 -> CULLED

straddle:    c=(6,8,0) r=0.5 -> left distance 0.000000 -> KEPT
just out:    c=(6,8.5,0) r=0.1 -> left distance -0.300000 -> CULLED

camera (0,50,0): (100,50,0) -> KEPT ; (10,-100,0) -> CULLED
camera yaw=90: (100,0,0) -> CULLED

near=10:     c=(5,0,0) r=1 -> near distance -5.000 -> CULLED

=== 71 checks, 0 failures ===
```

Case coverage:

| group | asserted |
|---|---|
| 320x200 | centreX/xScale `== 160` exactly, centreY/yScale `== 100` exactly, `aspect` matches `(h/w)*1.3333334` and `0.8333334` |
| 640x480 | `== 320/240/320/240` exactly, `aspect == 1.0` (4:3 buffer needs no correction) |
| degenerate | `width == 0` → zero x metrics, `aspect == 0` (no division by zero), unbuilt frustum culls nothing |
| identity basis | `forward == (1,0,0)`, `right == (0,-1,0)`, `up == (0,0,1)` **bit-exact**; unit, mutually orthogonal, `up == cross(right, forward)` |
| yaw=90 | `forward == (0,1,0)`, `right == (1,0,0)`, `up == (0,0,1)`, orthonormal |
| pitch=90 | `forward == (0,0,1)`, fallback `right == (0,1,0)`, `up == (1,0,0)`, still unit/orthogonal, near plane follows forward (no NaN) |
| roll=90 | forward unchanged, `right == (0,0,-1)`, `up == (0,-1,0)`, orthonormal |
| planes | all six normals unit length; left/right `== (±0.8, 0.6, 0)` (3-4-5, exact); near `== (f, -4)`, far `== (-f, 65536)`; a point on the near plane scores exactly 0 |
| behind near | `(-100,0,0) r=1` culled (distance −104); same centre with `r=200` kept |
| ahead | `(100,0,0) r=1` kept, all six distances positive |
| beyond side/top/far | `(10,100,0)`, `(0,0,100)`, `(70000,0,0)` each culled by the named plane |
| straddling | `(6,8,0)` lies exactly on the left plane (distance `== 0`), kept at `r=0.5` and counted inside; `(6,8.5,0)` culled at `r=0.1`, kept at `r=0.5` |
| follows camera | translated frustum keeps `(100,50,0)` and culls `(10,-100,0)`; yaw=90 frustum culls `(100,0,0)` and keeps `(0,100,0)` |
| explicit near/far | `near=10` culls a sphere at 5 units and reaches the plane coefficients; invalid `(-1, 0)` falls back to the defaults |
