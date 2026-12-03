# COMPANY spawn camera, read from the live process

Run 2026-12-03 (fourth reference-capture session). Lane: `research/reference/` only, scratch in
`/tmp/kilo/cam`. Goal: replace the inferred spawn camera pose with **values read out of the running
original**, so the port's rig is pinned by measurement instead of by fitting a frame.

Harness: private `Xvfb :197 -screen 0 640x480x24`, `WINEPREFIX=/tmp/kilo/wine-tnp-cam`,
`WINEDEBUG=-all`, run dir `/tmp/kilo/cam/run` (retail `TC/` + `tnp.exe` + the `DEFAULT2.AVI` →
`TNP/DEFAULT.AVI` boot placeholder). Menu path as in `CAPTURE.md`. The game was driven to COMPANY
gameplay and then left with **zero input**, so the settled camera is the default spawn camera.
Memory was read with `ptrace(PTRACE_PEEKDATA)` from a separate sampler process attached to the Wine
`tnp.exe` PID; two independent runs were sampled (2370 records in run 2).

Image base confirmed from `/proc/<pid>/maps` of the game process (pid 2022683):

```
00400000-00401000 r-xp 00000000 103:05 18384132  /tmp/kilo/cam/run/tnp.exe
```

i.e. load base `0x400000`, so static addresses below are used unslid.

## 1. Headline — the spawn camera is a vertical boom, not a look-at-player cam

| quantity | value |
|---|---|
| eye (world) | `(960.0, -824.0, 432.457214)` |
| player actor origin | `(960.0, -824.0, 48.25)` |
| boom | **straight up**, horizontal offset `0`, length `384.207` (rig constant `384.0`) |
| view direction (unit) | `(0.0000000, -0.4179604, -0.9084653)` |
| view tilt from straight-down | **24.7059°** toward `-Y` (rig constant `25.0°`) |
| roll | `0` |
| look-at point on the player's z-plane | `(960.0, -1000.7, 48.25)` — **≈176.7 units ahead of the player**, not the player |

The camera sits **directly above the player** on a 384-unit vertical boom and then **tilts its view
24.7° off vertical toward `-Y`**, which is the direction the player is facing (player actor yaw
`-1.5646363 rad` = `-89.64°`). It does **not** aim at the player. The player therefore sits 24.7° off
the view axis, which is what puts the soldier near the bottom edge of the reference frame — the same
framing `CAMERA_SWEEP.md` §5 called "player small and low-centre".

This refines `CAMERA_SWEEP.md` §1/§5, which inferred "the camera always aims at the player" from
framing metrics alone. At the settled spawn it demonstrably does not: horizontal boom is exactly 0 and
the view axis passes ~177 units in front of the player. A port rig that aims at the player cannot
reproduce this frame; it needs a **fixed boom plus a fixed forward look-lead**.

Consistency check on the geometry (all from read values, no fitting):
`384.207 × tan(24.7059°) = 176.8` ≈ the measured lead, and
`atan2(0.4179604, 0.9084653) = 24.7059°` reproduces the read forward vector from the read positions.

## 2. Raw read values (run 2, settled record 2370, t = 481.574 s)

Little-endian IEEE-754 `float32`. Bytes are the literal 4 bytes at the address.

| meaning | address | bytes | value |
|---|---|---|---|
| **eye** `DAT_006b8090` | `0x6b8090` | `00 00 70 44` | `960.0000000` |
| | `0x6b8094` | `00 00 4e c4` | `-824.0000000` |
| | `0x6b8098` | `86 3a d8 43` | `432.4572144` |
| **view forward** `DAT_006b8270` | `0x6b8270` | `57 ef 1c b3` | `-0.0000000` |
| | `0x6b8274` | `e8 fe d5 be` | `-0.4179604` |
| | `0x6b8278` | `2e 91 68 bf` | `-0.9084653` |
| forward (pre-normalise source) `DAT_0051a380` | `0x51a380..78` | *(identical to above)* | same |
| view right `DAT_0051a360` | `0x51a360..68` | `00 00 80 bf` / `2e bd bb 33` / `00 00 00 00` | `-1.0000000`, `0.0000001`, `0.0000000` |
| view up `DAT_0051a370` | `0x51a370..78` | `ea 8d aa b3` / `2e 91 68 bf` / `e8 fe d5 3e` | `-0.0000001`, `-0.9084653`, `0.4179604` |
| camera yaw field | `0x6b8088` | `db 0f 49 c0` | `-3.1415927` (−180°) |
| camera pitch field | `0x6b811c` | `20 c6 dc 3e` | `0.4311991` rad = **24.7059°** |
| camera roll field | `0x6b808c` | `00 00 00 00` | `0.0000000` |
| camera actor origin (idx 355) | `0x2436b60..68` | as eye | `960.0`, `-824.0`, `432.4572144` |
| camera actor angles | `0x2436b6c..78` | `db 0f 49 c0` / `20 c6 dc 3e` / `00 00 00 00` | `-3.1415927`, `0.4311991`, `0.0` |
| player actor origin (idx 351) | `0x24368a0..a8` | `00 00 70 44` / `00 00 4e c4` / `00 00 41 42` | `960.0`, `-824.0`, `48.2500000` |
| player actor angles | `0x24368ac..b8` | `01 46 c8 bf` / `00 00 00 00` / `00 00 00 00` | `-1.5646363`, `0.0`, `0.0` |
| rig boom distance | `0x4ed440` | `00 00 c0 43` | `384.0000000` |
| rig angle mode | `0x4ed444` | `02 00 00 00` | `2` |
| rig distance mode | `0x4ed448` | `01 00 00 00` | `1` |
| rig pitch target | `0x4ed44c` | `f3 66 df 3e` | `0.4363323` rad = **25.0000°** |
| rig pitch (deg form) | `0x4ed450` | `19 00 00 00` | `25` |
| rig camera actor index | `0x4ed454` | `63 01 00 00` | `355` |

Run 1 (independent process, independent boot) read eye z = `432.460144` (`e6 3a d8 43`) — a 0.003
difference from run 2, i.e. the rig eases and the residual is settling noise, not a different pose.
All other values above reproduced identically across both runs.

Note on the camera actor's **yaw field**: it reads `-180°`, but the actual view heading is `-Y`
(`-90°` in a yaw-from-+X convention, matching the player's `-89.64°`). The camera entity's yaw field
is therefore **not** the view heading; the view basis is built elsewhere from the rig. Do not wire a
port camera off that field.

## 3. Address correction — `0x6b8270` is not the eye

`research/notes/analysis/renderer.md` records `DAT_006b8270` as the eye position. That is wrong, and
the live read disproves it cheaply:

* `0x6b8270..78` holds `(0, -0.4179604, -0.9084653)` — a **unit-length** vector (norm = 1.0000000).
  A world position of `(0, -0.42, -0.91)` is not in the COMPANY map, and the value never leaves the
  unit sphere across the whole capture.
* The producer is `FUN_0043e720`, which **normalises its input**; its input `DAT_0051a380` holds the
  same value here because the source vector was already unit length.
* The live eye is `DAT_006b8090..98`, which tracks the camera actor's origin and moves with the
  camera slew (see §4). `0x6b8270` is the **view forward vector**; `0x51a360/0x51a370` are the
  companion right/up basis vectors (all three are orthonormal in the read data).

Any earlier calibration that treated `0x6b8270` as a position should be re-derived.

## 4. Causality — the globals were poked, not just correlated

Reading a plausible float is not proof it drives the picture, so each value was poked and the frame
compared (`import -window root` on `:197`):

1. **Eye height.** Wrote `250.0` over the eye z at `0x6b8098`: the framing changed immediately
   (camera visibly lower, player larger). Wrote the original bytes `86 3a d8 43` back: framing
   returned to the original. Restored frame differed from the pre-poke frame by **58 pixels**, which
   is the player's idle-animation phase, not a camera difference.
2. **Pitch.** Wrote `0.0` over the camera pitch at `0x6b811c`: the view went straight down and the
   player moved to frame centre. Restored `20 c6 dc 3e` and the oblique framing returned.
3. Both pokes were written back before the sampler detached; the settled values in §2 are the
   post-restore values, confirming a clean restore.

So `0x6b8090` (eye) and `0x6b811c` (pitch) are causally the render camera, not adjacent bookkeeping.

## 5. Port-side equivalent angles

The port's `--camera` takes **degrees** with pitch measured from the horizontal plane, whereas the
original's camera pitch field is measured from **straight down**. Converting the read forward vector
`f = (0, -0.4179604, -0.9084653)`:

* port yaw = `atan2(f.y, f.x)` = **`-90°`**
* port pitch = `asin(f.z)` = **`-65.294°`** (equivalently `-(90° − 24.7059°)`)
* eye = `(960, -824, 432.457214)`

Rendered the port at exactly that pose: `frames/live_pose_port_render.png`.

**Qualitative result — the pose is right.** The port render reproduces the reference frame's room
content and arrangement: the two plants above the desk, the V-shaped desk with the chair inside it,
wood floor, same left/right wall ordering, same relative placement. The framing is *not* a pixel
match: the port's projection is noticeably wider (stronger wall convergence / fisheye feel) and the
port does not draw the player sprite, so the bottom of frame differs. That points the remaining
discrepancy at **projection/FOV**, not at the camera pose — useful for the projection lane.

**Structural scores** (`tools/renderdiff/renderdiff.py`, vs `frames/company_spawn_t40s.png`):

| pose | masked `S_grad` | masked `S_density` |
|---|--:|--:|
| exact read pose `(960,-824,432.457)`, yaw `-90°`, pitch `-65.294°` | `-0.0203` | `-0.1458` |
| previous nominal spawn pose (inferred) | `-0.0197` | `-0.0480` |
| exact read pose, unmasked | `-0.0404` | `-0.1805` |

The exact pose did **not** improve the structural score over the inferred pose, and that is expected
rather than a refutation: `renderdiff`'s gradient/density metrics are dominated by texture and
content differences (missing player sprite, missing HUD, different FOV, different lighting), and the
two poses differ only modestly in projection. Two nulls confirm the metric's limits —
`company_spawn_t40s.png` scored `0.9906` against itself (it *is* the reference, so it is not a valid
"known-different" control), while `menu_main.png` was the genuinely-different null. **Do not use
renderdiff to adjudicate camera pose**; use it for gross framing only. The memory read in §2 is the
authoritative evidence.

## 6. What the port rig must reproduce

1. Boom length **384** (rig constant `0x4ed440`), placed **vertically** above the player — horizontal
   offset `0` at the settled spawn.
2. View pitched **25°** from straight down (rig target `0x4ed44c` = `0.4363323` rad; live settled
   value `24.7059°`, i.e. still easing toward 25°), rotated about the player's facing axis, roll `0`.
3. A **forward look-lead** of `boom × tan(pitch)` ≈ **177** units along the player's heading, instead
   of aiming at the player.
4. Modes: `angle mode = 2`, `distance mode = 1` (`0x4ed444`, `0x4ed448`) — the rig has discrete
   distance/angle modes, consistent with the clamped raise/lower/mid behaviour in `CAMERA_SWEEP.md`.
5. The camera is a **real actor** (index `355`, `0x4ed454`) in the entity array, sibling of the player
   actor (index `351`), with the same origin/angle field layout — so the port can model it as an actor
   rather than a special-cased struct.

## 7. Files written this run

* `SPAWN_CAMERA_LIVE.md` (this file).
* `frames/live_pose_port_render.png` — port render at the exact read pose.
* `frames/live_pose_diff_masked.png`, `frames/live_pose_diff_unmasked.png` — renderdiff overlays.
  Frames are gitignored and contain copyrighted pixels.

`src/`, `tools/`, `research/notes/` untouched; no git commands run.

## 8. Caveats

* 640×480 under Xvfb, not the engine's 320×200 default; `DEFAULT.AVI` is the boot placeholder.
* Values are single-process reads from the retail `tnp.exe` (sha256 `1b67aba5…`) at base `0x400000`.
  The demo sibling build (`c8f95768…`) was **not** measured and may differ.
* The settled pitch (24.7059°) is marginally below the rig target (25.0°); treat 25° as the design
  constant and 24.7059° as the sampled instantaneous value.
* `0x4ed444` / `0x4ed448` are reported as raw integers; their enum meanings ("angle mode 2",
  "distance mode 1") are **not** yet decoded — only that they are the rig's mode fields.
* The look-lead is derived from read positions plus the read forward vector, not read directly from a
  named look-at global.

## 9. Cleanup

Killed only this session's processes: the sampler/runner and the `tnp.exe` it launched, the
`wineserver` for `/tmp/kilo/wine-tnp-cam` (confirmed by prefix, exited with the game), and
`Xvfb :197`. The co-tenant `wineserver` (prefix `/tmp/kilo/wineprefix`, running since Nov 29) and all
other Xvfb displays were left untouched. Scratch (`s2.bin` sample log, sampler sources, screenshots)
remains in `/tmp/kilo/cam/`.
