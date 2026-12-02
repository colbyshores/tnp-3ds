# renderdiff — first real differential between the port renderer and the original

Compares `tnp_engine --dump-frame` output against the Wine reference frames in
`research/reference/frames/` (see `research/reference/CAPTURE.md`).

Lane: `src/engine/scene/`, `src/engine/engine_main.c`, `tools/renderdiff/`.
Nothing here edits render/map/config/tex/resource or `research/notes`.

## 1. The spawn camera, and how it was derived

Read directly out of `MAPS\COMPANY.VBM` through the port's own validated loader
with the new `--dump-actors` flag — no second parser, no guessing:

```
./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK \
    --map 'MAPS\COMPANY.VBM' --dump-actors
```

COMPANY has 275 world actors, 206 of them spawn points (`polyIndex < 0`).
Spawn identity comes from the key/value pairs, not from position:

* `actortype=startspot` marks a start spot (16 of them).
* `fromlevel=start` marks the ones used by the single-player entry
  (`map-geometry.md` §6.2 lists `actortype/startspot` and `fromlevel/start`
  as the game-rules filter inputs) — 4 of them.
* `netgame=nosingle` excludes a spot from single player (the `NoAllowSin` ↔
  `NOSINGLE` rule, same section). Three of the four `fromlevel=start` spots
  carry it.

That leaves exactly one single-player start:

| actor | name | origin | angle keys |
|--:|---|---|---|
| 125 | `STARTSPOT06` | `960, -824, 48` | `roll=-90` |

**There is no `angle` key anywhere in COMPANY** (0 occurrences across all 206
spawn actors; the only `pitch` key in the map belongs to a `cameraspotbox`).
The heading is carried by `roll`, which is consistent with the data — guards
carry `roll=0/90/180/270/45/315`, sprites carry `roll=90/225/45/190` — and with
`map-geometry.md` §6.3, which records `roll`/`angle` into the start-spot table.

So the derived camera is:

```
origin = (960, -824, 48)      yaw = -90 deg   pitch = 0 deg   roll = 0 deg
```

`yaw = -90` points forward `(0,-1,0)`, i.e. toward `-Y`, at the office-chair
sprite `c_office_chair2` at `(960,-1056,64)` and the desk — which matches
`CAPTURE.md`'s "facing the desk". Eye height is **not** applied: the actor
origin is used as-is, because no eye height is pinned in this lane.

The three rejected `fromlevel=start` spots were also rendered and scored
(`alt_STARTSPOT02/04/07`); they land in the same band as the candidate, so the
choice among them does not affect the verdict.

## 2. Camera override

`--camera x y z yaw pitch [roll]` (angles in **degrees**, r3d.h axes: yaw about
+Z, pitch about the right axis, roll about forward) places the `--dump-frame`
eye. Without it `--dump-frame` keeps the exterior AABB camera unchanged.
`Scene_RenderMapToIndex8Camera()` is the same world pass with the eye supplied
by the caller; FOV, near/far, collection order, texture resolution and fallback
are untouched, so the only difference between a default and an overridden render
is the eye pose.

```
./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK \
    --map 'MAPS\COMPANY.VBM' --camera 960 -824 48 -90 0 \
    --dump-frame /tmp/kilo/spawn.ppm
```

## 3. The metric, and why the first version was thrown away

The reference carries a HUD and a first-person weapon sprite; the port renders
neither, so a raw pixel diff measures the missing HUD, not the world. The
headline numbers are structural, over the world area only (HUD/view-model boxes
masked, 14.3 % of pixels, boxes drawn in red on the side-by-side):

| score | definition |
|---|---|
| `S_grad` | Pearson correlation of Sobel gradient **magnitude**, pixel-aligned |
| `S_density` | Pearson correlation of 8x8 block-mean gradient magnitude (tolerates a few px of misalignment) |
| `S_lum` | Pearson correlation of 16x16 block-mean luminance |
| `composite` | mean of those three |
| `S_orient` | blockwise edge-orientation histogram cosine — **measured and reported, excluded from the composite** |

`S_orient` was excluded because it failed the discriminator test: scored against
the main-menu frame — a screen known to be completely different — it returned
**0.984**. A metric that cannot separate a level from a menu cannot rank
anything, so it is reported for transparency and kept out of the number
(vault: `validate-the-discriminator-before-trusting-the-match`).

The script always prints a DISCRIMINATION block (positive controls + nulls +
margin) rather than a bare score.

## 4. Result

```
port render                S_grad S_density  S_orient    S_lum composite
calib_top600                 0.11      0.25     0.97      0.19     0.18
null_yaw0                   -0.02     -0.05     0.86      0.60     0.18
spawn  <== candidate       -0.02     -0.04     0.84      0.25     0.07
alt_STARTSPOT07              0.01      0.02     0.87      0.36     0.13
alt_STARTSPOT02              0.04      0.10     0.89     -0.13     0.00
alt_STARTSPOT04             -0.02     -0.07     0.92      0.05    -0.01
calib_pitchdown             -0.02     -0.05     0.89     -0.01    -0.02
null_exterior               -0.09     -0.21     0.96      0.05    -0.08
NULL ref vs menu_main       -0.06     -0.13     0.98     -0.25    -0.15
POSITIVE ref vs itself       1.00      1.00     1.00      1.00     1.00
```

**No structural match.** The derived spawn camera scores `composite = 0.066`,
below the best known-wrong view and inside the band occupied by a
known-different reference pair (level vs main menu = -0.15). Nothing rises
above the nulls, so the port's spawn view does **not** structurally resemble the
captured original.

The reason is directly visible, not inferred: **the reference frame is an
overhead, near-top-down view of the spawn office** — floor in the middle, all
four wallpapered walls around it, the U-shaped desk and the chair seen from
above. The derived player pose is eye level (`z = 48`, `pitch = 0`), so it
cannot produce that framing.

Two calibration probes were run to localise the difference. Both are **camera
nudges, i.e. calibration, not verification**:

* `calib_pitchdown` — same origin, `pitch = -90` (looking straight down). This
  is the hypothesis that the start spot's only angle key, `roll = -90`, is
  applied to the pitch axis rather than the yaw axis. It reproduces the
  reference's central content — grey floor, the same U-shaped desk opening
  toward the viewer, the keyboard object — but not the walls, because at eye
  height 48 the floor fills the frame.
* `calib_top600` — `(960,-900,600)`, `pitch = -90`, i.e. a camera above the room
  looking down. This is the closest of everything tried (`composite = 0.18`,
  still far below any plausible match band) and it reproduces the reference's
  composition: floor rectangle, walls all around, desk inside.

Neither reaches a match, and neither is claimed as one. What they do establish,
as a **direct visual observation rather than a score**: the port's COMPANY
geometry is in the right place — the overhead render shows the same room, the
same desk footprint and the same keyboard position as the reference. The map
data is not the problem; the view is.

## 5. Dominant remaining differences

1. **Camera / view mode.** The reference is an overhead view; the derived spawn
   pose is eye level. This is the whole story and it is unresolved: either the
   original applies the start spot's `roll` to a different axis than the port
   assumes, or the captured frame is a scripted/overhead camera rather than the
   player eye. The entity `+0xa4/+0xa8/+0xac` yaw/pitch/roll axis assignment is
   an open, undisputedly-unadjudicated item in this project, and this result
   lands squarely on it.
2. **Lighting.** The port samples raw mip0 with no lightmap, no colormap and no
   dimmers, so walls render as dark brown `(44,24,15)` where the original's
   baked lighting renders lit orange-brown wallpaper. 42 % of the port's spawn
   frame is one dark grey floor texel colour.
3. **Missing sprites.** The office chair, both potted plants and the framed
   pictures are `def_sprite` world actors. The world pass draws brushes only,
   so all of them are absent from the port frame.
4. **Missing view model and HUD.** Masked out of the metric, but they are real
   content the port does not have.
5. **Resolution / aspect.** The original was captured at 640x480 and nearest-
   resampled to 320x200 as specified, which is not an aspect-preserving
   resample (4:3 -> 16:10); the port renders 320x200 with the view lane's
   4:3 pixel-aspect correction. This inflates every disagreement and is a
   known, disclosed distortion, not a port defect.
6. **FOV.** The port uses a fixed 90° full vertical FOV (`SCENE_FOVY_RAD`); the
   original's spawn FOV is not pinned. Not tuned here.

## 6. Files

* `renderdiff.py` — the comparison tool (numpy + Pillow).
* `research/reference/compare_company.png` — original | port, derived
  spawn camera, masks drawn.
* `research/reference/compare_company_calib_pitchdown.png` — same,
  `pitch = -90` calibration probe.
* `research/reference/compare_company_calib_top600.png` — same, overhead
  probe.

The compare PNGs contain pixels from the copyrighted original.
`research/reference/frames/` is gitignored for exactly that reason;
`research/reference/` itself is not, so these three files are currently
trackable and the coordinator may want to extend the ignore rule.
