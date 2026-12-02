# Was the "overhead" reference an intro camera? — first-person capture attempt and re-diff

Run 2026-12-02 (second reference-capture session). Lane: `research/reference/` only, plus
scratch in `/tmp/kilo`. Reuses `tools/renderdiff/renderdiff.py` unchanged, including the
exclusion of `S_orient` from the composite.

## 1. Headline

**First-person gameplay was NOT reached, because the original does not show a first-person
view at the COMPANY spawn.** The overhead frame captured earlier (`frames/level_company_start.png`)
was **not** a level-intro camera. It is the persistent, player-controlled **third-person
gameplay camera**, and it is still the live view ~40 s after the level finishes loading with
zero input.

The earlier inference ("the reference is an overhead view, so it must be a scripted camera
rather than the player eye") is therefore **refuted for the "scripted intro" half and
confirmed for the "not the player eye" half**: it is not the player eye, but it is also not an
intro — it is the game's default camera rig, which sits above and behind the player.

Consequently the port's eye-level spawn render cannot structurally match the original's
spawn frame, and it does not: **composite 0.0719** against a positive control of 1.0 and a
known-wrong null band of −0.144 … +0.178.

## 2. How it was run

Same harness as `CAPTURE.md`: `Xvfb :199 -screen 0 640x480x24`, `WINEPREFIX=/tmp/kilo/wine-tnp`,
`WINEDEBUG=-all`, run dir `/tmp/kilo/tnp_ref/full` (full retail `TC/` data + `tnp.exe` +
the `DEFAULT2.AVI`→`TNP/DEFAULT.AVI` boot placeholder). `-playdemo` ignored as before.

Menu path: two startup dialogs dismissed by clicking OK (`270,285` then `270,270`), then
`Return` (Single Player) → `Up` `Up` (Recruit, matching the earlier capture) → `Return`
(load COMPANY). Frames via `import -window root`, input via `xdotool key/key/mousedown
--window 10485761`.

## 3. Frames captured (all 640x480, `import -window root`, verified by reading back)

| file (in `frames/`) | screen | distinct colours | notes |
|---|---|--:|---|
| `company_spawn_t00s.png` | COMPANY, first grab after load | 202 | overhead office, HUD live, player model bottom-centre |
| `company_spawn_t20s.png` | same, +20 s, **no input** | 202 | framing identical |
| `company_spawn_t40s.png` | same, +40 s, **no input** | 202 | framing identical, player idle-animating |
| `company_skillselect_behind.png` | SELECT SKILL menu | 106 | **live overhead gameplay renders behind the menu** |
| `company_skillselect_recruit.png` | SELECT SKILL, Recruit | 104 | |
| `company_cam_mid.png` | after holding `Home` (`+midcamera`) | 189 | camera lowered to mid distance |
| `company_cam_lowest.png` | after holding `Insert` (`+lowercamera`) | 159 | camera at its **minimum**: directly above the player, still looking down |
| `company_cam_raised_after_move.png` | after `+raisecamera` + a forward tap | 200 | camera back to spawn height; player has moved |
| `company_inventory.png` | status/inventory screen (`grave`) | 189 | WEAPON/ARMOR/ITEMS/ENEMY + MAP/LINK/NOTES/TALK, M3 "WARTHOG" 12-gauge description |

No black, dialog-only or fabricated frame is used as a reference anywhere below.

## 4. Evidence that the overhead view is gameplay, not an intro

1. **It does not time out.** 26 grabs over ~40 s with zero input are framing-identical.
   Against the earlier reference frame: `compare -metric AE` = **4355 of 307200 px (1.4 %)**,
   `RMSE` = **1.2 %** — the only differences are the player's idle animation. So the earlier
   "overhead" frame and these spawn frames are the same camera at the same pose.
2. **The game is under player control while the camera stays overhead.** After `Enter`
   (`useitem`), `Space` (`+use`) and `mouse1` (`+attack`), the HUD changed: armour
   **80 → 20**, ammo **022 → 021**. Live simulation, not a cutscene.
3. **The camera is bound to player commands.** The install's own `userdef.cfg` binds
   `HOME +midcamera`, `PGUP +raisecamera`, `INS +lowercamera`, `END aimcenter`,
   `PGDN +aimup`, `DEL +aimdown`, `TAB looktoggle`. Holding them moves the camera
   continuously; holding `PGUP` returns it to the spawn framing (distinct colours back to 201).
4. **The engine registers those commands.** In the retail binary's input-init block:
   `CON_AddCommand("+raisecamera", …)`, `"+midcamera"`, `"+lowercamera"`, `"looktoggle"`,
   `"aimcenter"`, `"+aimup"`, `"+aimdown"` (`decomp/tnp_decompiled.c` ≈ 51013-51027).
5. **The map carries a camera rig, not an intro path.** `MAPS\COMPANY.VBM` contains
   `CameraSpotBoxMaxZ` volume actors (`BOX16`, `BOX62`, `BOX70`, `MAXZ_CAMERA`) that clamp
   camera Z per region, plus a `cameraspotbox` (`CO_HELICAM`) — a persistent camera system
   with per-region height limits.
6. **The skill-select screen renders the same overhead camera live behind the menu**
   (`company_skillselect_behind.png`), i.e. the overhead view is the running view, not a
   one-shot.

**Was the intro skippable?** There was no intro to skip. The level went straight from the
skill select into this camera and stayed there.

**Is there a first-person view at all?** Not reachable from the bound controls.
`+lowercamera` bottoms out with the camera directly above the player looking straight down
(`company_cam_lowest.png`) — the player model is fully in frame at every camera height, which
is impossible in a first-person view. `looktoggle` and `aimcenter` do not change this. This is
a negative over the reachable control surface, not a proof that no such mode exists in the
binary; no cvar exposing one was found in the string table.

## 5. Re-diff — eye-level spawn render vs the gameplay frame

Reference `frames/company_spawn_t00s.png`, native 640x480 → nearest 320x200.
Masks (reference pixels, drawn red on the side-by-side, 13.9 % of pixels):
`hud_left=0,0,164,82`, `hud_right=486,0,154,82`, `player_model=250,365,140,115`.
The third box masks the player sprite (the original's on-screen avatar), which the port does
not render at all — same rationale as the old "view model" box. These rects were re-measured
from this frame, so they are close to but not identical to the previous run's 14.3 % mask.

Port renders: `--dump-frame` at 320x200, `--camera` as listed.

```
port render                S_grad S_density  S_orient    S_lum composite
POSITIVE (ref vs itself)     1.00      1.00     1.00      1.00     1.00   positive-control floor
NULL   ref vs menu_main     -0.06     -0.12     0.98     -0.25    -0.14   known-wrong reference pair
NULL   ref vs skillselect    -0.00     -0.01     0.98      0.06     0.02
NULL   null_exterior        -0.09     -0.21     0.95      0.04    -0.09   known-wrong view
NULL   alt_STARTSPOT04      -0.02     -0.07     0.93      0.04    -0.02
NULL   alt_STARTSPOT02       0.03      0.09     0.89     -0.12     0.00
NULL   alt_STARTSPOT07       0.01      0.02     0.88      0.36     0.13
NULL   calib_pitchdown      -0.01     -0.04     0.90      0.00    -0.02   startspot roll applied as pitch
CAND spawn_eye              -0.02     -0.04     0.86      0.27     0.07   <-- --camera 960 -824 48 -90 0
NULL   null_yaw0            -0.02     -0.05     0.87      0.59     0.17
NULL   calib_top600          0.11      0.25     0.97      0.18     0.18   best of everything tried
```

* **Positive control:** 1.0000.
* **Candidate** `spawn_eye` (`--camera 960 -824 48 -90 0`): **composite 0.0719**.
* **Known-wrong band:** −0.1442 (level vs main menu) up to **+0.1778** (`calib_top600`).
* **Margin over the best known-wrong view: −0.1059.** The candidate is *below* the null
  ceiling, i.e. not separable from views known to be wrong. The script's verdict:
  *"the candidate is NOT separable from views known to be wrong. No match may be claimed."*
* This reproduces the previous run's number (0.066 → 0.072) on a freshly captured frame.

Side-by-side: `compare_company_gameplay.png` (original | port at the eye-level spawn pose).

## 6. Calibration probes (calibration, **not** verification)

Per the task, the startspot `roll = -90` was also applied as **pitch**, plus nearby yaws, and
— because the reference is demonstrably a *raised* camera — a bounded height sweep. Every row
here is a camera nudge chosen to look at the reference, so none of it is a match claim.

| probe | camera | composite |
|---|---|--:|
| `calib_pitchdown` | `960 -824 48 -90 -90` (roll→pitch on the player eye) | −0.0169 |
| `calib_pitch-60` | `960 -824 48 -90 -60` | −0.1222 |
| `calib_pitch-45` | `960 -824 48 -90 -45` | −0.1450 |
| `calib_z350_pitch-70` | `960 -824 350 -90 -70` | 0.0657 |
| `calib_z350_yaw0` | `960 -824 350 0 -90` | 0.1204 |
| `calib_z350_yaw180` | `960 -824 350 180 -90` | 0.1203 |
| `sweep_z440_p-90_dy0` | `960 -824 440 -90 -90` | 0.1723 |
| `sweep_z520_p-90_dy0` | `960 -824 520 -90 -90` | 0.1646 |
| **`calib_top600`** | `960 -900 600 -90 -90` | **0.1778** (best of everything) |

28-point height/pitch/lateral sweep (`z ∈ {120…600}`, `pitch ∈ {−90, −65}`, `Δy ∈ {0, +90}`)
put the whole family in **−0.055 … 0.172**; nothing reached the null ceiling set by
`calib_top600`, and nothing came near the positive floor.

**Best camera found: `calib_top600` = `--camera 960 -900 600 -90 -90`, composite 0.1778**,
i.e. **+0.106 over the eye-level candidate** and **+0.322 over the level-vs-menu null**, but
still 0.82 below the positive control. It is the only family that reproduces the reference's
*composition* — floor rectangle, walls all round, the U-shaped desk inside it (see
`compare_company_gameplay_best_calib.png`) — and it is a camera 552 units above the startspot,
a height no startspot key provides.

## 7. What this says about the startspot-KV → camera-axis question

* The **heading** derivation survives. In the reference the desk (`c_office_chair2` at
  `y = −1056`) is at the top of frame and the player at the bottom, so the view direction is
  toward −Y, which is exactly `yaw = −90` in the port's r3d axes. `roll = −90` read as **yaw**
  is consistent with the captured frame.
* The **roll→pitch hypothesis is not supported.** Applying the startspot's `roll` as the
  player-eye pitch (`calib_pitchdown`, pitch −90 at z = 48) scores **−0.017**, *below* the
  eye-level candidate and in the same band as the exterior null: at eye height the floor fills
  the frame and none of the walls appear, whereas the reference shows all four walls.
* What the reference actually requires is a **separate camera rig above the player**, not a
  different axis on the player's own eye: the original's camera is a follow-camera whose height
  is a camera-system parameter (`+raisecamera`/`+midcamera`/`+lowercamera`, clamped per region
  by `CameraSpotBoxMaxZ` volumes), and its default at spawn is high. The startspot's `roll`
  therefore has no reason to encode the camera's pitch at all.
* Net: the open `Entity +0xa4/+0xa8/+0xac` axis dispute is **not** resolved by this material,
  and this run should not be cited as resolving it. What is now settled is upstream of it —
  **the reference frame is a third-person follow camera, so no assignment of the startspot's
  angle keys to the player eye can reproduce it.**

## 8. Remaining differences (unchanged or sharpened)

1. **View mode — now the dominant one.** Original: third-person follow camera above the player,
   player model on screen. Port: an eye-level camera at the actor origin. These are different
   view modes, not a mis-set camera. Reproducing the original needs a camera rig (offset above
   and behind the player, player-controlled height, per-region Z clamp), not a startspot fix.
2. **FOV.** The reference fits all four walls of the office into one frame from a modest height
   — a much wider field than the port's fixed 90° full vertical (`SCENE_FOVY_RAD`). Not tuned.
3. **Resolution / aspect.** Original captured at 640x480 (the install's own
   `vid_setmodebydesc "640x480x8"`) and nearest-resampled to 320x200 as specified, which is not
   aspect-preserving (4:3 → 16:10); the port renders 320x200 with its 4:3 pixel-aspect
   correction. Disclosed distortion, inflates every disagreement. A native 320x200x8 capture was
   not attempted (mode changes under single-mode Xvfb are unreliable).
4. **Lighting.** Port samples raw mip0 with no lightmap/colormap/dimmers; walls render dark
   brown where the original's baked lighting renders lit orange-brown wallpaper.
5. **Missing sprites.** Office chair, both potted plants, framed pictures — and the **player
   model itself**, which is the most prominent object in the reference frame — are all
   `def_sprite`/actor content the brush-only world pass does not draw.
6. **HUD.** Masked out of the metric, but the original's stat bar (health/ammo, armour, weapon
   slots, weapon picture, status tube) is real content the port has none of.

## 9. Files written this run

* `frames/company_spawn_t00s.png`, `company_spawn_t20s.png`, `company_spawn_t40s.png`,
  `company_skillselect_behind.png`, `company_skillselect_recruit.png`, `company_cam_mid.png`,
  `company_cam_lowest.png`, `company_cam_raised_after_move.png`, `company_inventory.png`
  (gitignored, contain copyrighted pixels)
* `compare_company_gameplay.png` — original | port at the eye-level spawn pose, masks drawn
* `compare_company_gameplay_best_calib.png` — original | best calibration probe (**calibration**)
* this file

`src/`, `tools/`, `research/notes/` untouched; no git commands run.

## 10. Cleanup

Killed only this session's processes: `tnp.exe`, the `wineserver` for
`/tmp/kilo/wine-tnp`, and `Xvfb :199`. The co-tenant `wineserver` (different prefix, running
since Nov 29) and all other Xvfb displays were left untouched.
