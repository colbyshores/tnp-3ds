# Definitive paired capture — original frame + its exact camera, same instant

Run 2026-12-03 (fifth reference-capture session). Lane: `research/reference/` only, scratch in
`/tmp/kilo/paired`. Goal: remove the camera-state ambiguity that made every earlier renderdiff
inconclusive. `SPAWN_CAMERA_LIVE.md` read the camera at t≈481 s but diffed it against
`company_spawn_t40s.png` (t≈40 s) — **two different instants**, so a non-match could never be
attributed. Here the screenshot and the memory read are taken at the **same instant**, bracketed so
the camera provably did not move during the grab.

## Verdict (read this first)

**The camera pose is validated; the renderer geometry is NOT yet validated.** Pinning the camera to the
exact paired instant moved `S_grad` from the old unmatched-reference ≈ **-0.04** to **-0.007** (≈ zero)
and the exact camera beats every perturbed camera on composite and `S_lum` — so the camera-state
mismatch was a real, now-eliminated contributor. But `S_density` is **still negative (-0.107)** and
`S_grad` does not go positive. The residual is **render content / projection-aspect**, not camera pose:
the port dumps 16:10 (320×200) against a 4:3 (640×480) reference, draws only 3 sprites, no player
model, and a different lighting bake. A FOV sweep shows the port's default FOV is already optimal
(widening it makes the score *worse*), so the residual is **not** a FOV scalar. Next lever: matched
aspect (render the port 4:3) + content parity (player sprite, full prop set, lighting).

## 1. Harness

- Private display **`Xvfb :196 -screen 0 640x480x24`** (`:196` was free; the user's inherited
  `$DISPLAY=:1` was never used — every launch/screenshot forced `DISPLAY=:196` behind an explicit
  assertion that aborts otherwise).
- Isolated prefix `WINEPREFIX=/tmp/kilo/paired/wineprefix`, `WINEDEBUG=-all`, Wine 9.0.
- Run dir `/tmp/kilo/paired/run` = retail `TC/` + retail `tnp.exe` (sha256 `1b67aba5…`, the same build
  `SPAWN_CAMERA_LIVE.md` measured) + the `DEFAULT2.AVI`→`TNP/DEFAULT.AVI` boot placeholder.
- Menu path as in `CAPTURE.md`: dismiss the two startup dialogs (movies-not-found, 256-colour), Single
  Player → **Recruit** → load COMPANY. Zero input after load, so the settled camera is the spawn camera.

### Memory read under `ptrace_scope=1`

`/proc/<pid>/mem` and `gdb -p` both fail from a sibling process (yama `ptrace_scope=1` allows only an
**ancestor** to read a target). The sampler `pairsam.c` therefore **fork/exec's `wine tnp.exe` as its own
child** and reads the descendant's `/proc/<pid>/mem` (the same trick as the prior session's `camrun2`).
It samples `eye` (3 floats @ `0x6b8090`) and `fwd` (3 floats @ `0x6b8270`) every 100 ms with a
`CLOCK_REALTIME` stamp. Image base confirmed `0x400000` from `/proc/<pid>/maps`; `0x6b8090` lies in the
`004eb000-006eb000 rwxp` data segment, so the static addresses are used unslid.

## 2. The paired capture (same instant)

The camera was first confirmed **settled**: 60 consecutive samples over ~6 s were byte-identical. Then a
single `import -window root` grab was bracketed by wall-clock stamps and the sampler log queried for the
samples inside/around that window:

```
screenshot window: T0=1796317108.398  T1=1796317108.634
wall=1796317108.375  eye=960.0000000 -824.0000000 432.4845581  fwd=-0.0000000 -0.4179604 -0.9084653   (before)
wall=1796317108.475  eye=960.0000000 -824.0000000 432.4845581  fwd=-0.0000000 -0.4179604 -0.9084653   (inside)
wall=1796317108.575  eye=960.0000000 -824.0000000 432.4845581  fwd=-0.0000000 -0.4179604 -0.9084653   (inside)
wall=1796317108.675  eye=960.0000000 -824.0000000 432.4845581  fwd=-0.0000000 -0.4179604 -0.9084653   (after)
```

Every read bracketing the grab is identical ⇒ the frame corresponds to exactly this camera. The frame is
genuine (640×480, 203 distinct colours, full HUD + player sprite), not black/error.

**Raw read values (float32):**

| quantity | value | bytes (LE) |
|---|---|---|
| eye `0x6b8090` | `960.0000000` | `00 00 70 44` |
| | `-824.0000000` | `00 00 4e c4` |
| | `432.4845581` | `06 3e d8 43` |
| fwd `0x6b8270` | `-0.0000000` (≈ -3.65e-8) | `57 ef 1c b3` |
| | `-0.4179604` | `e8 fe d5 be` |
| | `-0.9084653` | `2e 91 68 bf` |

(eye z `432.4846` vs the prior run's `432.4572` — same rig, different settling instant; fwd identical.)

## 3. Derived port pose (r3d.h: forward = (cosP·cosY, cosP·sinY, sinP), Z up)

- `pitch = asin(fz) = asin(-0.9084653)` = **-65.2941°**
- `yaw   = atan2(fy, fx) = atan2(-0.4179604, -3.65e-8)` = **-90.0000°**
- Sanity: pitched down ⇒ `fz < 0` ✓. Reconstructing forward from `(yaw,pitch)` reproduces
  `(0, -0.4179604, -0.9084653)` exactly — no sign flip, no mirroring needed.

Port render command (headless, no display touched):

```
./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM' \
  --camera 960.0 -824.0 432.4845581 -90.0000 -65.2941 --dump-frame /tmp/kilo/paired/port_render.ppm
```

Engine reported `facesDrawn=5282 distinctColors=125 sprites=3` (not black).

## 4. renderdiff vs the paired frame

`tools/renderdiff/renderdiff.py`, `--size 320x200`, masks (640×480 px) `hud_tl=0,0,140,95`,
`hud_tr=500,0,140,95`, `player=250,390,150,90`; null = the main menu (`shot_menu2.png`).

| pose | S_grad | S_density | S_lum | composite |
|---|--:|--:|--:|--:|
| **exact paired camera** | **-0.0073** | **-0.1066** | 0.4136 | 0.0999 |
| prior unmatched-ref baseline (tracker) | ≈ -0.04 | — | — | — |
| prior matched-pose / wrong-instant (`SPAWN_CAMERA_LIVE` §5) | -0.0203 | -0.1458 | — | — |

Margin over the menu null = **0.258** (candidate beats the null), but it sits far below the positive
floor — the views do **not** align structurally. Pinning the camera lifted `S_grad` from ≈ -0.04 to ≈ 0
and `S_density` from -0.146 to -0.107: the camera was a real contributor, but not the whole story.

### 4a. FOV sweep (diagnostic — not tuning-to-match)

Same exact camera, `--fov` swept (full vertical FOV, default 58.72):

| fov | S_grad | S_density | composite |
|--:|--:|--:|--:|
| **58.72 (default)** | **-0.0075** | **-0.1064** | **0.0999** |
| 70 | -0.0255 | -0.1021 | 0.0676 |
| 80 | -0.0566 | -0.1660 | -0.0003 |
| 90 | -0.1030 | -0.2776 | -0.0859 |
| 110 | -0.1116 | -0.2769 | -0.1362 |

The default FOV is already best; widening it monotonically **hurts**. So the visible "port looks zoomed
in vs the reference" is **not** a fixable FOV scalar — it is the 4:3-vs-16:10 aspect coupling (the port's
hFOV at 16:10 is narrower than the reference's at 4:3 for the same vFOV, and renderdiff nearest-squashes
the 4:3 reference into 16:10, vertically compressing its geometry).

### 4b. Camera-perturbation control (proves the pose is the right one)

Same eye, perturb yaw/pitch; the exact read pose must win if the camera is correct:

| camera | S_grad | S_density | S_lum | composite |
|---|--:|--:|--:|--:|
| **exact (yaw -90, pitch -65.294)** | -0.0073 | -0.1066 | **0.4136** | **0.0999** |
| pitch -80 | -0.0242 | -0.0912 | 0.2715 | 0.0520 |
| yaw -60 | -0.0668 | -0.1862 | 0.3427 | 0.0299 |
| yaw -120 | -0.0722 | -0.1832 | 0.3160 | 0.0202 |
| pitch -50 | -0.0310 | -0.0854 | 0.1545 | 0.0127 |
| eye-level (pitch -10) | -0.0006 | -0.0145 | 0.0461 | 0.0103 |

The exact camera maximises composite and `S_lum` (the layout metric least fooled by content gaps) ⇒
**the read pose is the correct one.** The eye-level row has the least-negative `S_grad`/`S_density` only
because a near-empty floor/wall view has few edges to mismatch — the metric-spoofing the tracker already
warned about, not a better view.

## 5. What this decides

- **Camera-state mismatch was real and is now eliminated.** `S_grad` ≈ 0 at the exact paired camera vs
  ≈ -0.04 unmatched, and the exact pose beats all perturbed poses. The earlier inconclusive diffs were
  partly camera-state.
- **The renderer geometry is NOT validated by this.** `S_density` stays negative and `S_grad` does not
  go positive even with the exact camera and optimal FOV. The residual is **content + projection-aspect**:
  1. **Aspect (biggest pixel-alignment lever):** reference is 4:3 (640×480), port dumps 16:10
     (320×200). The comparison squashes the reference vertically. Render the port at 4:3 (e.g. 480×360)
     or capture the original at its native 320×200 to remove this. `--dump-frame` is hardcoded 320×200
     (out of this lane).
  2. **Missing content:** port draws 3 sprites, no player model, no HUD (HUD masked here, but the player
     sprite and surrounding floor still differ), and a different lightmap/colormap bake. The reference
     shows both side-wall framed pictures + keyboard + full props; the port crops/omits several.
- **Not the cause:** camera pose (validated), and FOV scalar (default already optimal).

## 6. Next thing to check

1. **Match the aspect.** Add a 4:3 `--dump-frame` size (or render at 640×480) and re-diff this exact
   paired frame. If `S_density` moves toward 0 with aspect fixed, the residual was aspect; if it stays
   negative, it is content.
2. **Content parity at the fixed pose:** draw the player sprite and the full COMPANY prop set, and apply
   the lighting bake, then re-diff. These are the known renderer gaps (tracker "Remaining content").
3. The projection *math* is fixed (tracker 2026-12-03) and FOV is near-optimal, so do not re-open the
   projection-convention lane on the strength of this diff — the gap is aspect + content.

## 7. Files written this run

- `research/reference/PAIRED_CAPTURE.md` (this file).
- `research/reference/frames/paired_company_t120s.png` — the paired original frame (t≈120 s, exact camera).
- `research/reference/frames/paired_port_render.png` — port render at the exact camera (320×200).
- `research/reference/frames/paired_sxs.png` — side-by-side (original | port), red boxes = masked HUD/player.
- `research/reference/frames/paired_sxs_camctrl.png` — camera-perturbation control side-by-side.
  Frames are gitignored and contain copyrighted pixels.

`src/`, `tools/`, `research/notes/` untouched; no git commands run.

## 8. Caveats

- 640×480 under Xvfb (engine's 4:3 desktop mode), not its 320×200 default; `DEFAULT.AVI` is the boot
  placeholder (not drawn in any frame).
- Values are a single-process read from retail `tnp.exe` (`1b67aba5…`) at base `0x400000`.
- The player idle animation advances between grabs; that is the only thing that changes — the camera is
  provably static across the bracketed reads.

## 9. Cleanup

Killed only this session's processes: the `pairsam` sampler (which SIGTERM/SIGKILLs its own `wine tnp.exe`
descendants), the `wineserver` for `/tmp/kilo/paired/wineprefix`, and `Xvfb :196`. Co-tenant wineservers
and all other Xvfb displays were left untouched. Scratch (sampler source, sample log, screenshots, port
renders) remains in `/tmp/kilo/paired/`.
