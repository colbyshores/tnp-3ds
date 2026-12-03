# Phase 3 projection + live-camera verification

**Date:** 2026-12-03
**Reviewer model:** `litellm/deepseek-v4.1-flash` (priority-2 fallback; the preferred
`litellm/glm-5.3-flash-nvidia` was not the model that produced this pass).
**Subject:** independent audit of `research/notes/analysis/projection.md` and the live-camera
claims in `research/reference/SPAWN_CAMERA_LIVE.md` / `PAIRED_CAPTURE.md`.
**Drafter:** a different model (prior coordinator pass). This is an independent read, not a
re-derivation by the drafter.
**Method:** static read of the scoped decompile regions (`~/tools/ws/tnp_analysis/decomp/`),
`functions.csv`, and the port sources named below. No Ghidra, no `git`, no writes outside this
file, no build/run. Values are float32 as stored in the binary.
**Verdict legend:** **P** = claim holds on the cited evidence; **R** = refuted / defect;
**U** = under-evidenced, partially true, or true only with a material caveat.

**Artifacts:** this file only.

---

## 0. Executive verdict

* **Projection fix: substantively correct.** All four claimed defects are confirmed by the
  decompile body: X focal is `stride/vp_fov` (not `(height/2)*1.3333`), the 4:3 factor multiplies
  the **Y** focal, the centre is `dim/2 - 0.5`, and `vp_fov` defaults to `0x3fc00000` = 1.5 and
  feeds the projection, not only the frustum. `project.c` implements all four exactly, including
  the sign of the Y term and a true `1/w` divide.
* **One real implementation gap:** the engine clamps every projected `sx/sy` to
  `[-0.5, dim-0.5]` (`:125243`–`:125258`). `Proj_Face` does **not**; it clamps final spans to the
  clip rect instead. For in-front, on-screen vertices the result is identical; for off-screen
  vertices it is not bit-identical to the original (arguably more correct). If the bar is
  "reproduce the body exactly", this is the one missing step.
* **Camera read is right; `renderer.md` §5 is wrong.** `0x6b8090..98` is the eye
  (`CL_UpdateConsolePlayerCamera` writes it; `R_TransformPoly` subtracts it). `0x6b8270..78` is
  the **normalized view forward** (`R_RenderFrame` copies the depth-basis row `DAT_0051a380` into
  it and calls `VectorNormalize`). The port's own comments still repeat the old wrong attribution,
  even though its code is correct.
* **Live pose derivation is right.** `pitch = asin(fz)`, `yaw = atan2(fy, fx)` reproduces the read
  forward under `r3d.h`'s Z-up convention, with the correct signs, and round-trips.
* **Follow rig:** eye arithmetic reproduces the live eye to ~0.03 units (settling noise). The
  `384.457` constant is *not* the measured boom — it is `eye_z − map_spawn_z(48.0)`, folding in
  the 0.25 map-vs-live spawn-z difference. The pinned `-65°` reproduces the rig **target** (25°),
  not the paired **instant** (`-65.294°`), a 0.294° difference.
* **Label error:** `FUN_0043e720` is `VectorNormalize` (`functions.csv:922`), **not** the view
  build. The view basis/frustum is `R_BeginWorldFrame` `0x4856b0`; `R_SetupView` `0x484640` sets
  the metrics. `view.h:5` and the task label both carry this mistake.

---

## 1. Projection claims — adjudication

| # | Claim in `projection.md` | Verdict | Decisive evidence |
|---|---|---|---|
| A1 | X focal is `stride / vp_fov`, not `(height/2)*1.3333` | **P** | `R_SetupView` `:119236-119242`: `uVar8 = (int)(float)DAT_006bc608` (render width/stride), `DAT_006b82a8 = uVar8 / _DAT_006bc538`; used as the X multiplier at `:125240`. |
| A2 | The 4:3 aspect multiplies **Y** (`fy = fx*aspect`) | **P** | `:119243-119246`: `_DAT_006b8080 = (height/stride)*1.3333334`, `DAT_006b8388 = DAT_006b82a8 * _DAT_006b8080`; `:125241` applies `DAT_006b8388` to `pfVar9[1]` (ry). |
| A3 | Centre is `dim/2 - 0.5` | **P** | `:119244-119250`: `0x6228 = stride*0.5`, `0x61e4 = 0x6228 - 0.5`; `0x61f4 = height*0.5`, `0x61e0 = 0x61f4 - 0.5`; added/subtracted at `:125240-125241`. |
| A4 | `vp_fov` default 1.5 → hFOV 73.74° / vFOV 58.72° | **P** | `:119136` `_DAT_006bc538 = 0x3fc00000`; algebra in §1.3 of the note checks out to 73.7398°/58.7156°. |
| A5 | `project.c` now implements "exactly this" | **U** | Formula, sign, centre and `1/w` are exact (`project.c:210-223`). The per-vertex `[-0.5, dim-0.5]` clamp is absent. See §2. |
| A6 | True `1/w` divide present | **P** | `:125240-125241` `(1.0/pfVar9[2])`; `project.c:217-220` `inv_w = 1.0f/clip[i].w`. A near clip is added as a port decision (PD-3). |
| A7 | Missing / differing clamps | **R** (code vs body) | Engine clamps X `:125243-125250`, Y `:125251-125258` to `[-0.5, dim-0.5]`. `Proj_Face` does not; `Proj_DrawFace` clips spans to `clipX0..clipX1` instead. |
| A8 | `vp_fov` is a live runtime input | **P** | `VP_PrintFOV` writes `_DAT_006bc538` and calls `R_SetupView` (`projection.md` §1.2, `:119388-119393`). Registered via `CON_AddCommand("vp_fov", …, 1)` `:119135` — a command, not `CON_AddVariable`; functionally a live cvar. |
| A9 | `vp_fov` affects projection, not only frustum | **P** | `:125240-125241` consume `DAT_006b82a8`/`DAT_006b8388`; the frustum also consumes it at `:120123`/`:120145`. |

### 1.1 The stale decompiler header is the trap

The decompiler's own annotation directly above `R_SetupView` says:

```
:119220  DAT_006b82a8=rand/_DAT_006bc538 (per-frame view jitter), DAT_006b8388=jitter*aspect.
```

That is **false for this body**. `:119236-119242` sets `uVar8` from `(float)DAT_006bc608` (the
render width, also used as the row stride) and divides by `vp_fov`; `:119244` reuses the same
`uVar8` as `width/2` for the centre. There is no random source in the function. The note's §3
correction is right; the *body* is authoritative, not the header comment. Anyone re-deriving from
the header alone will reproduce the old "jitter" error.

### 1.2 FOV arithmetic (independent recompute)

```
hFOV = 2*atan(vp/2)              = 2*atan(0.75)   = 73.7398°
vFOV = 2*atan((vp/2)/1.3333334)  = 2*atan(0.5625) = 58.7156°
vp   = 2*1.3333334*tan(vFOV/2)   -> 1.5 at vFOV = 58.7156°
```

`scene.c:92` now defines `SCENE_FOVY_RAD 1.0247789f` (= 58.7156°), so the no-`--fov` path lands
on `vpFov = 1.5`. This **resolves** `projection.md` §6.2 ("SCENE_FOVY_RAD = 90° … should be
updated"); that flag is stale as written.

### 1.3 What the note gets right about the frustum

`projection.md` §1.4: the engine frustum is looser than the projection. Confirmed in principle:
`R_SetupView` picks `_DAT_006b82b0 = max(fx, fy)` (`:119251-119254`), and `R_BeginWorldFrame`
builds the horizontal half-angle from `atan(0x82b0*(2/vp)/fx)` (`:120123`). At 4:3 this is
`atan(2/vp) = atan(1.3333) = 53.13°` half → **106.26°** full, versus the projection's 73.74°.
The note's "deliberate conservative early-out" reading is consistent. The port's `view.c` frustum
is instead built to match the projection exactly (`tanX = 1.3333*tanY`, `tanY = tan(fovY/2)`),
which is a tighter port decision; it culls no *visible* geometry, so it is not a visual defect,
but it is not the engine's frustum. `projection.md` §6.3 already discloses this.

---

## 2. Does `project.c` implement the recovered formula exactly?

`project.c:209-224`:

```c
const float vp = (v->vpFov > 0.0f) ? v->vpFov : 1.5f;
const float fx = (float)v->width / vp;
const float fy = fx * v->aspect;
const float cx = v->centreX - 0.5f;
const float cy = v->centreY - 0.5f;
...
const float inv_w = 1.0f / clip[i].w;
out[i].x = cx + fx * (clip[i].rx * inv_w);
out[i].y = cy - fy * (clip[i].ry * inv_w);
out[i].w = inv_w;
```

Against `:125240-125241`:

```c
fVar2      = (1.0/pfVar9[2]) * pfVar9[0] * DAT_006b82a8 + DAT_006b61e4;   // sx
pfVar8[0]  = DAT_006b61e0 - pfVar9[1] * (1.0/pfVar9[2]) * DAT_006b8388;   // sy
```

* X: `cx + fx*(rx/w)` ≡ `rx/w*fx + (width/2 - 0.5)` — **match**.
* Y: `cy - fy*(ry/w)` ≡ `(height/2 - 0.5) - ry/w*fy` — **match**, sign included.
* `v->aspect = (h/w)*1.3333334` (`view.c:81`), so `fy = (w/vp)*(h/w)*1.3333334 =
  (h/vp)*1.3333334` — **match**.
* `v->centreX = w*0.5f`, `v->centreY = h*0.5f` (`view.c:77-78`), then `-0.5` in `Proj_Face` —
  **match**.

**The one omission:** after computing `sx/sy`, the engine clamps:

```c
:125243-125250   if (-0.5 <= sx) { if (width-0.5 <= sx) sx = width-0.5; } else sx = -0.5;
:125251-125258   same for sy against height-0.5 / -0.5
```

`Proj_Face` does not. Its `Proj_DrawFace` clamps the *final span* `x0/x1` to `ds->clipX0..clipX1`
(`span.c:66-69`), which for a convex, in-front polygon yields the same covered pixels but not the
same *edge geometry/interpolation* when a vertex is far off-screen: the engine projects the vertex
onto the rectangle boundary (per-axis clamp), the port keeps the true off-screen vertex and clips
the span. The port's approach is geometrically cleaner; the engine's is the thing being
reproduced. **This is a deliberate-or-accidental divergence, not documented in §4 of the note.**
`projection.md:39` states the clamp exists; §4's "The fix" and the code do not include it.

### 2.1 Dead-eye API

`Proj_SetCameraOrigin` (`project.c:22`) stores `g_projEye`, but `Proj_Face` uses `v->origin`
(`project.c:169`), never `g_projEye`. So the call at `scene.c:884` is inert with respect to
projection. That is harmless (both are the same `camPos`), but the header rationale at
`project.h:118-124` ("`Ren_View` carries … no eye point, so it is supplied separately") is false:
`Ren_View` **does** carry `origin` (`r3d.h:43`, set at `view.c:127`). The API is now redundant.

### 2.2 FOV plumbing is self-consistent

`view.c:135-149` sets `tanY = tan(fovY/2)`, `tanX = 1.3333334*tanY`, and
`vpFov = 2*1.3333334*tanY`. Substituting into the projection gives implied half-tangents
`(w/2)/fx = vp/2 = 1.3333334*tanY = tanX` and `(h/2)/fy = (vp/2)/1.3333334 = tanY`. So the
port's frustum and its projection agree exactly. This is the strongest part of the fix.

---

## 3. Camera address adjudication (Part B)

### 3.1 Which address is the eye?

**`0x6b8090..98` is the eye. Verdict: P.**

* `CL_UpdateConsolePlayerCamera` (`:19207`) writes `_DAT_006b8090 = _DAT_006b824c + pfVar9[0]`,
  and likewise `:94/:98` with the Y/Z view offsets and actor origin (`:19312-19314`). It also
  writes the camera angles (`:19315-19317`) from the same record. That is the camera actor pose.
* `R_TransformPoly` subtracts it from each vertex before the view rotation:
  `local_918 = pfVar7[-2] - _DAT_006b8090` etc. (`:125233-125235`).
* `SPAWN_CAMERA_LIVE` §4 poked `0x6b8098` (height) and `0x6b811c` (pitch) and the frame changed,
  then restored — causal, not just correlated.

**`0x6b8270..78` is the normalized view forward. Verdict: P.**

* `R_RenderFrame` (`:120606`) does `_DAT_006b8270 = DAT_0051a380; … ; VectorNormalize(&0x6b8270)`
  at `:120680-120683`. `DAT_0051a380` is the depth-basis row written in `R_BeginWorldFrame`
  (`:120106`), i.e. the same row `R_LoadTexVec` uses for `w` (`:120045`).
* The live value is unit length (`(0, -0.4180, -0.9085)`), which a world position cannot
  coincidentally be across a whole capture.

**Therefore `renderer.md` §5 is wrong and `SPAWN_CAMERA_LIVE` §3 is right.** But the port still
carries the wrong citation in three places — code is correct, comments are not:

* `project.c:17` — "renderer.md §5: DAT_006b8270..78" for the camera origin.
* `project.h:119-121` — "`FUN_00486670` copying the camera position from `DAT_0051a380` into
  `DAT_006b8270..78`". `FUN_00486670` is `R_RenderFrame`, and what it copies is the **forward
  basis row**, not a position.
* `r3d.h:43` — "camera eye (DAT_006b8270..78)".

These must be corrected even though the runtime path uses `v->origin` correctly.

### 3.2 Is `FUN_0043e720` the view build?

**No. Verdict: R (label).** `functions.csv:922` names `0043e720,VectorNormalize`; the decompile
header at `:53870` is `// VectorNormalize @ 0043e720`. The view basis and frustum are built in
`R_BeginWorldFrame @ 004856b0` (`:120064-120164`), and screen metrics in
`R_SetupView @ 00484640` (`:119223`). `view.h:5` ("view basis / frustum built by FUN_0043e720
(planes land at DAT_006b8128)") is wrong on the producer; the planes at `DAT_006b8120..` are built
in `R_BeginWorldFrame` (`:120131-120145`). This mislabel is likely where the task's
"(view build)" came from.

### 3.3 Is `pitch = asin(fz), yaw = atan2(fy, fx)` correct?

**Yes. Verdict: P.**

`r3d.h` / `view.c:108` define `forward = (cosP·cosY, cosP·sinY, sinP)` with Z up. Inverting:

```
pitch = asin(f.z)
yaw   = atan2(f.y, f.x)      (valid because cos(pitch) > 0)
```

For the paired read `f = (-3.65e-8, -0.4179604, -0.9084653)`:

```
pitch = asin(-0.9084653)                 = -65.2941°
yaw   = atan2(-0.4179604, -3.65e-8)      = -90.0000°
```

Reconstructing `(cosP·cosY, cosP·sinY, sinP)` returns the same vector; the signs are consistent
(pitch down ⇒ `fz < 0`; `-90°` yaw ⇒ `-Y` heading). No mirroring or sign flip is needed.
This matches `PAIRED_CAPTURE` §3.

---

## 4. Does the follow rig reproduce the live eye?

**Eye: P, with a definitional caveat. Pitch: U (0.294° off the paired instant).**

`scene.c:123-125` with `boom = 0`:

```
origin = playerOrigin - (cosY, sinY, 0)*boom + (0,0,1)*height
       = (960, -824, 48.0 + 384.457)
       = (960, -824, 432.457)
```

* vs `SPAWN_CAMERA_LIVE` run 2 eye `432.457214`: **exact to the printed precision**.
* vs `PAIRED_CAPTURE` eye `432.484558`: **0.0276 low**, which is the documented settling
  difference between instants (run 1 was `432.460144`). So the rig is within settling noise.
* The live **player actor** z is `48.25`, and the live eye is `384.207–384.234` above it. The port
  uses map spawn z `48.0` (`scene.h:101`) plus `384.457`, so `384.457` is
  `eye_z − 48.0`, **not** the measured rig boom (`0x4ed440 = 384.0`). It is a calibrated
  absolute-height constant that absorbs the 0.25 map-vs-live spawn-z delta and the residual.
  `scene.h:138-143` describes it as "at +384.457 Z" of the shipping camera, which conflates the
  two baselines. Numerically fine for the paired frame; mislabeled as a rig constant.

**Pitch.** `scene.c:130` pins `-(90 - 25) = -65.0°`. The paired instant's forward is
`-65.2941°` (24.7059° from straight down); the rig target `0x4ed44c` is `0.4363323 rad = 25.0000°`
→ `-65.0°`. So the rig reproduces the **design target**, not the **sampled instant**. If the goal
is to match the paired frame, use `-65.2941` (as the `PAIRED_CAPTURE` `--camera` command did);
if the goal is the settled rig, `-65.0` is right. The 0.294° difference is real but small.
The actual paired `--dump-frame` used the override, not the follow rig, so the comparison table
is not evidence about the follow rig's pitch.

**`scene.c:127-128` comment is wrong.** It claims the pitch is "`-atan2(height, boom)`". With
`boom = 0` that formula is `-90°` (straight down), not `-65°`. The code pins a fixed tilt off
vertical, which is what the live rig has; the comment describes a look-at rule the code does not
use. Fix the comment, not the pin.

---

## 5. `SPAWN_CAMERA_LIVE` §2 note about the yaw field

The note (`:82-85`) says the camera yaw field `0x6b8088` is "not the view heading; the view basis
is built elsewhere from the rig." **The mechanism is wrong. Verdict: R.**

`R_BeginWorldFrame` reads exactly `DAT_006b8088` (yaw), `DAT_006b811c` (pitch) and `DAT_006b808c`
(roll) and builds the rotation via `fsin/fcos` + `VP_InitBoxBounds`
(`:120086-120114`). The field **is** consumed. What is true is that its numeric convention is not
the port's yaw-from-+X: it reads `-180°` for a `-90°` heading, because `VP_InitBoxBounds` and the
row negations (`DAT_0051a380 = -local_30`, `:120106`) apply their own axes/signs. So the practical
advice ("don't wire the port camera off the raw field") stands, but the stated reason does not.
The port correctly derives yaw/pitch from the forward vector instead.

---

## 6. Numbered corrections

1. **`project.c` — add the engine's per-vertex clamp** (or document its deliberate omission).
   After computing `sx/sy`, clamp `x` to `[-0.5, v->width - 0.5]` and `y` to
   `[-0.5, v->height - 0.5]`, matching `:125243-125258`. Today only final spans are clipped
   (`span.c:66-69`). Cite this as either a port decision or a fix; do not leave §4 of
   `projection.md` implying the full body is reproduced.
2. **`project.c:17`, `project.h:118-124`, `r3d.h:43` — correct the eye citation.** The eye is
   `DAT_006b8090..98`, not `DAT_006b8270..78`. `DAT_0051a380` is the forward basis row;
   `R_RenderFrame` normalizes it into `0x6b8270`. `Proj_SetCameraOrigin` is redundant because
   `Ren_View.origin` already carries the eye; either remove it or correct the rationale and stop
   implying `Proj_Face` reads `g_projEye`.
3. **`view.h:5` — correct the producer.** `FUN_0043e720` is `VectorNormalize`; the view
   basis/frustum is `R_BeginWorldFrame` (`0x4856b0`), metrics are `R_SetupView` (`0x484640`).
4. **`scene.h:138-143` / `scene.c:127-130` — fix the rig description.** `384.457` is
   `eye_z − map_spawn_z(48.0)`, not the measured boom (`0x4ed440 = 384.0`; live separation
   `384.207–384.234` above actor z `48.25`). The pitch is a fixed `-(90−25)`, not
   `-atan2(height, boom)` (which would be `-90°` at `boom = 0`). State that `-65.0` is the rig
   target and `-65.294` is the paired instant.
5. **`projection.md` §6.2 — mark resolved.** `SCENE_FOVY_RAD` is now `1.0247789f` (58.72°);
   the "still 90°" flag is stale.
6. **`SPAWN_CAMERA_LIVE` §2 note — fix the mechanism.** The basis *is* built from `0x6b8088/811c/808c`
   in `R_BeginWorldFrame`; the field's convention, not a different producer, is why it reads
   `-180°` for a `-90°` heading. Keep the "don't wire off the raw field" advice.
7. **Do not re-open the projection formula on the strength of the old 90° reading.** The
   decompiler header at `:119218-119220` ("rand/jitter") is stale; the body at `:119236-119250`
   is the X focal. `projection.md` §3 is correct to override the header.

---

## 7. Limits of this pass

* Static audit only: no build, no render, no Ghidra. I did not independently re-measure the live
  process; the live values are taken from the two reference notes.
* I did not re-audit `renderer.md` beyond the §5 eye claim; the wrong attribution may appear in
  other §5-derived notes and should be grepped for `6b8270`.
* The demo-sibling binary (`c8f95768…`) was not measured; these addresses are for the retail
  `1b67aba5…` build at base `0x400000`.
* The `--dump-frame` path is hardcoded 320×200 (16:10) while the paired reference is 640×480
  (4:3); this audit does not attempt to attribute residual diff to aspect vs content.

**Verdict tally (projection): 7 P, 1 U, 1 R (clamp). Camera: 4 P, 1 U, 4 R (all label/doc, not
runtime math).** The runtime math under review is sound; the remaining work is one clamp decision
and a set of wrong evidence citations.
