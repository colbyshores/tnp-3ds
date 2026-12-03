# Screen projection — `tnp.exe` (Vampire engine) vs the port

**Date:** 2026-12-03
**Target:** `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`), workspace `~/tools/ws/tnp_analysis` (read-only inspection of `decomp/tnp_decompiled.c`, `functions.csv`).
**Lane:** recover the engine's world→screen projection and correct `src/engine/render/project/project.c`.
**Companion:** `analysis/renderer.md` §5 (view constants), §6 (`R_DrawFace` pipeline). This note supersedes the §5 reading of `DAT_006b82a8` as "view jitter" — see §3.

---

## 0. Headline

1. The engine's projection is a **true perspective divide by `w`**, with a focal length derived from a single FOV cvar `vp_fov` (`_DAT_006bc538`, compiled default `0x3fc00000` = **1.5**). It is **not** a fixed 90° FOV.
2. The port's `Proj_Face` hardcoded a **fixed ~90°×90°** projection (at 4:3), put the 4:3 aspect factor on the **wrong axis** (X instead of Y), omitted the **−0.5 rasteriser centre offset**, and **ignored `--fov` entirely**. The mismatch is real, not pose-only.
3. The engine's default FOV is **hFOV ≈ 73.74°, vFOV ≈ 58.72°** (derived from `vp_fov = 1.5`), not 90°.
4. Corrected `Proj_Face` to the recovered formula and threaded a real FOV through `Ren_View` so `--fov` now drives the projection.

---

## 1. The recovered projection — `R_TransformPoly` (`FUN_0048f250`)

`R_DrawFace` (`FUN_0048d890`) calls `R_TransformPoly(face, forced, dist)` as the "transform to screen space" step (renderer.md §6). Body at `decomp/tnp_decompiled.c:125164`. The per-vertex loop (`:125229`–`:125242`):

```c
local_918 = pfVar7[-2] - _DAT_006b8090;   // dx = vert.x - eye.x
local_914 = pfVar7[-1] - _DAT_006b8094;   // dy = vert.y - eye.y
local_910 = *pfVar7     - _DAT_006b8098;   // dz = vert.z - eye.z
R_LoadTexVec(&local_918, pfVar9);          // (rx,ry,w) = view rotation * (dx,dy,dz)
fVar2 = (1.0 / pfVar9[2]) * *pfVar9 * DAT_006b82a8 + DAT_006b61e4;        // sx
*pfVar8 = DAT_006b61e0 - pfVar9[1] * (1.0 / pfVar9[2]) * DAT_006b8388;    // sy
```

with `pfVar9[0]=rx`, `pfVar9[1]=ry`, `pfVar9[2]=w`. So, writing `inv_w = 1/w`:

```
sx = rx * inv_w * DAT_006b82a8 + DAT_006b61e4
sy = DAT_006b61e0 - ry * inv_w * DAT_006b8388
```

`sx` is then clamped to `[-0.5, DAT_006b8320-0.5]` and `sy` to `[-0.5, DAT_006b82b4-0.5]` (`:125243`–`:125258`), where `DAT_006b8320`/`DAT_006b82b4` are the render width/height. This is a genuine perspective divide (`inv_w` multiplies both lateral terms); there is no orthographic or fixed-scale shortcut.

### 1.1 The view rotation — `R_LoadTexVec` (`FUN_00485610`, `:120039`)

```c
out[0] = _DAT_0051a360*dx + _DAT_0051a364*dy + _DAT_0051a368*dz;   // rx
out[1] = _DAT_0051a370*dx + _DAT_0051a374*dy + _DAT_0051a378*dz;   // ry
out[2] =  DAT_0051a380*dx +  DAT_0051a384*dy +  DAT_0051a388*dz;   // w
```

A 3×3 matrix whose rows are the camera basis (right / up / forward), built per-frame in `R_BeginWorldFrame` (`:120106`–`:120114`) from yaw/pitch/roll via `fsin`/`fcos`. The axis-aligned shortcut (`DAT_006b7e49 != 0`, `:120048`) is `out = {dx, dy, -dz}`, i.e. forward = −Z. **The port's `rx = dot(d,right)`, `ry = dot(d,up)`, `w = dot(d,forward)` is structurally identical** — the view basis is not the defect.

### 1.2 The projection constants — `R_SetupView` (`FUN_00484640`, `:119223`)

| global | expression (decomp line) | role |
| --- | --- | --- |
| `DAT_006b82a8` | `stride / _DAT_006bc538` (`:119242`) | **X focal** `fx` (px per unit `rx/w`) |
| `_DAT_006b8080` | `(height/stride) * 1.3333334` (`:119243`) | 4:3 pixel-aspect `aspect` |
| `DAT_006b8388` | `DAT_006b82a8 * _DAT_006b8080` (`:119246`) | **Y focal** `fy = fx*aspect` |
| `DAT_006b61e4` | `stride/2 - 0.5` (`:119248`) | centre X (rasteriser origin) |
| `DAT_006b61e0` | `height/2 - 0.5` (`:119250`) | centre Y (rasteriser origin) |
| `_DAT_006bc538` | `0x3fc00000` = **1.5** (`:119136`) | `vp_fov` cvar, compiled default |

`vp_fov` is a live console variable: `VP_PrintFOV` (`FUN_004849a0`, `:119378`) prints `"vp_fov = %.2f\n"` and, when given an argument, writes `_DAT_006bc538` and calls `R_SetupView()` (`:119388`–`:119393`). So the focal scales as `1/vp_fov` at runtime — the FOV is genuinely adjustable, not baked.

Substituting, the engine projection is:

```
fx = stride / vp_fov
fy = fx * aspect = (height / vp_fov) * 1.3333334
sx = (rx/w) * fx + (stride/2 - 0.5)
sy = (height/2 - 0.5) - (ry/w) * fy
```

Note the aspect factor multiplies the **Y** focal (`fy = fx*aspect`), not the X focal.

### 1.3 Derived FOV (default `vp_fov = 1.5`)

The screen half-width `stride/2` maps to view lateral `(stride/2)/fx`, so

- `tan(hFOV/2) = (stride/2)/fx = vp_fov/2 = 0.75` → **hFOV = 73.74°**
- `tan(vFOV/2) = (height/2)/fy = vp_fov/(2·1.3333334) = 0.5625` → **vFOV = 58.72°**

Equivalently `vp_fov = 2·1.3333334·tan(vFOV/2) = 2·tan(hFOV/2)`. These angles are **derived** from the pinned focal formula and the pinned default `1.5`; the engine never stores an angle for the projection.

### 1.4 Cross-check — the frustum uses the same `vp_fov`

`R_BeginWorldFrame` builds the six frustum planes (`DAT_006b8128`) with `fpatan(_DAT_006b82b0 * (2.0/vp_fov) / DAT_006b82a8, 1)` for the horizontal pair (`:120123`) and `…(2.6666667/vp_fov)…` for the vertical pair (`:120145`), where `2.6666667 = 2·1.3333334`. The axis-aligned shortcut in `R_FrustumRejectFace` (`:125340`–`:125341`) uses `2·depth/vp_fov` and `2.6666667·depth/vp_fov` as the half-extents. The frustum is therefore **looser** than the projection (≈106° vs ≈74° horizontal at the default) — a deliberate conservative early-out; off-screen faces pass the frustum and are then clamped by the projection. The frustum construction is the view lane's concern and is **not** changed here.

---

## 2. The port's projection (before this fix) — `project.c:201`

```c
out[i].x = v->centreX + v->xScale * v->aspect * (clip[i].rx / w);   // centreX = w/2
out[i].y = v->centreY - v->yScale *            (clip[i].ry / w);    // yScale  = h/2
```

Expanding with the §5 constants (`xScale = stride/2`, `yScale = height/2`, `aspect = (height/stride)·1.3333334`):

```
fx_port = xScale*aspect = (height/2)*1.3333334 = height*0.6667
fy_port = yScale        = height/2
sx = (rx/w)*fx_port + stride/2
sy = height/2 - (ry/w)*fy_port
```

Effective FOV at 4:3: `tan(hFOV/2) = (stride/2)/fx_port = 1.0` → 90°; `tan(vFOV/2) = (height/2)/fy_port = 1.0` → 90°. A fixed 90°×90°.

---

## 3. Where they differ

| aspect | engine | port (before) | verdict |
| --- | --- | --- | --- |
| perspective divide | `1/w` on both axes | `1/w` on both axes | **same** |
| X focal | `stride/vp_fov` (scales with **stride**) | `(height/2)·1.3333334` (scales with **height**) | **wrong** |
| Y focal | `(height/vp_fov)·1.3333334` | `height/2` | **wrong** |
| aspect axis | multiplies **Y** (`fy = fx·aspect`) | multiplies **X** | **opposite** |
| centre | `stride/2 − 0.5`, `height/2 − 0.5` | `stride/2`, `height/2` | **off by 0.5 px** |
| FOV | `vp_fov` (default 1.5 → 73.74°/58.72°) | fixed 90°×90°, `--fov` inert | **wrong + inert** |

The §5 note labelled `DAT_006b82a8` "per-frame view jitter" (`rand/_DAT_006bc538`). That reading is **wrong**: `DAT_006b82a8 = stride/vp_fov` is the X focal, and it is used as the screen-x multiplier in `R_TransformPoly` (`:125240`). The `rand` jitter is a *different* quantity (`DAT_006b82a8` is overwritten by the focal in `R_SetupView`; the jitter that feeds float→int is elsewhere). This note corrects that.

---

## 4. The fix

`Proj_Face` now computes the engine focal from a threaded `vp_fov` and applies it with the aspect on Y and the −0.5 centre:

```c
fx = width / vpFov;            // = stride/vp_fov
fy = fx * aspect;              // = (height/vp_fov)*1.3333334
sx = (rx/w)*fx + (centreX - 0.5);
sy = (centreY - 0.5) - (ry/w)*fy;
```

`vpFov` is carried on `Ren_View` (new field, `r3d.h`), defaulted to the engine's `1.5` in `View_Setup` and recomputed from the threaded vertical FOV in `View_SetCameraFrustum` as `vpFov = 2·VIEW_PIXEL_ASPECT_FIX·tan(fovY/2)` (so `--fov 58.72` reproduces the engine default exactly). No libm is added to `project.c` — the `tan` lives in `view.c`, which already uses `<math.h>`.

**PINNED vs PORT DECISION**
- PINNED: `fx = stride/vp_fov`, `fy = fx·aspect`, centre `−0.5`, perspective divide, `vp_fov` default `1.5` — all cited above.
- PORT DECISION: carrying `vp_fov` on `Ren_View` and the `fovY → vp_fov` conversion (the engine has one cvar; the port's CLI speaks vertical degrees, so the conversion is the port's bridge). The near-plane clip (`PROJ_NEAR_W`) is unchanged (still PD-3).

---

## 5. Verification

Pose `--follow 300 900` (calibration lane's best pose, player at COMPANY spawn `960,-824,48,-90`), reference `research/reference/frames/cam_baseline.png` (640×480→320×200), calibration mask `hud_left=0,0,164,82 hud_right=486,0,154,82 player_model=260,365,110,110`. Load-bearing channels only.

| render | S_grad | S_density | S_lum |
| --- | --- | --- | --- |
| pre-fix (fov inert, 90°×90°) | −0.0560 | −0.1519 | 0.6161 |
| post-fix `--fov 58.72` (engine default) | **−0.0377** | **−0.0960** | 0.1619 |
| post-fix `--fov 90` (isolates formula change) | −0.0616 | −0.1380 | 0.6117 |

A FOV sweep at the fixed pose (40/48/55/58.72/65/75/90/105) keeps every `S_grad`/`S_density` **negative** (best fov 40: −0.030/−0.065).

**Reading.** At the engine's true FOV the fix moves both load-bearing channels toward zero (S_grad −0.056→−0.038, S_density −0.152→−0.096) — the right direction, but **no positive structural alignment**. The pose (300,900) was calibrated by the camera lane *against the old, wrong projection*, so it is no longer optimal; and `S_lum` (not load-bearing) drops because the corrected FOV changes overall framing brightness. The projection was genuinely wrong and is now correct, but it was **not the dominant cause** of the misalignment. The dominant residual is the camera pose (the README's overhead-vs-eye-level framing question and the unadjudicated `+0xa4/a8/ac` yaw/pitch/roll axis assignment) plus the disclosed missing lighting/sprites. The pose and FOV should be re-calibrated under the corrected projection (camera lane).

---

## 6. Cross-lane flags (not fixed here — out of lane)

1. **`sprite.c:637-638`** duplicates the old projection (`centreX + xScale*aspect*(rx*r)`, `centreY - yScale*(ry*r)`) for billboard sprites. It now diverges from `Proj_Face` and needs the same focal/centre/aspect correction. Owned by the sprite lane.
2. **`scene.c` `SCENE_FOVY_RAD = 90°`** is the calibration lane's placeholder ("the original's spawn FOV is not pinned"). This note **pins** the engine default to `vp_fov = 1.5` → **58.72° vertical**. The scene default should be updated to `58.72°` (or `--fov 58.72` passed) so the no-`--fov` path matches the engine. Out of the projection lane.
3. **Frustum vs projection**: the engine frustum (≈106°) is looser than the projection (≈74°) by design; the port's `view.c` frustum is a separate port decision and was not reconciled here.
