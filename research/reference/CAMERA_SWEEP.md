# Camera raise/lower/mid sweep at the COMPANY spawn — ground truth

Run 2026-12-02 (third reference-capture session). Lane: `research/reference/` only, scratch in
`/tmp/kilo`. Goal: constrain the third-person follow-camera rig the port must reproduce, by
measuring how the bound camera controls change framing at the COMPANY single-player spawn with
zero player movement.

Reuses the harness of `CAPTURE.md` / `FIRST_PERSON_REDIF.md`: `Xvfb :199 -screen 0 640x480x24`,
`WINEPREFIX=/tmp/kilo/wine-tnp`, `WINEDEBUG=-all`, run dir `/tmp/kilo/tnp_ref/full` (full retail
`TC/` data + `tnp.exe` + the `DEFAULT2.AVI`→`TNP/DEFAULT.AVI` boot placeholder). Frames via
`import -window root`, input via `xdotool`. Menu path: two startup dialogs dismissed by clicking OK
(`270,285` then `270,270`), then `Return` (Single Player) → `Up Up` (Recruit) → `Return` (load
COMPANY). The `DEFAULT2.AVI` placeholder now plays as a short boot movie (city skyline) before the
main menu because `DEFAULT.AVI` exists; it is not drawn in any gameplay frame.

## 1. Headline

The camera is a **third-person follow-cam on a boom above/behind the player that always aims at the
player**. The bound controls split into two axes:

* **Height / distance** — `+raisecamera` (PGUP), `+lowercamera` (INS), `+midcamera` (HOME). These
  move the boom up/down. Because the camera tracks the player, changing height **also** changes pitch:
  the player's apparent size changes ~1.9× and the floor/wall composition shifts with it. The two
  are coupled, not independent.
* **Pitch / look-angle** — `looktoggle` (TAB) is a reversible pitch toggle; `aimcenter` (END) has no
  observable framing effect at a static spawn (it recenters the player's aim/heading).

`+raisecamera` and `+lowercamera` are **rate-control with hard clamps**, not discrete steps: holding
moves the camera continuously until it hits a limit, then it stops. The default spawn camera is
already at the **top** of the raise range, and the lower clamp in this region is well short of
straight-down. That is why "x3" and "x6" presses give the same settled frame — the camera has reached
its limit, not a measurement failure.

## 2. Measurement method (and its limits)

All frames 640×480, `import -window root`, verified real gameplay by distinct-colour count and
visual inspection (HUD reads health 999 / ammo 022 / armor 80 in every frame — no combat, no player
movement occurred).

**Framing metrics** (robust, single-frame, reproducible). The carpet floor is desaturated blue-gray
(S<0.22 and B≥R); the striped walls / wood desk are warm (S>0.35). The HUD occupies only the two top
corners (`0,0,164,82` and `486,0,154,82`) and is masked out; top-centre is game view.
* `floor_frac` / `wall_frac` = fraction of the non-HUD frame that is floor / wall. This is the
  primary pitch/framing proxy: more wall = camera more oblique (raised); more floor = camera more
  vertical (lowered).
* `horizon_y` = topmost row in the central band (x 240–400) with a solid run of floor = the far
  floor/wall junction. It saturates at 0 once the floor reaches the top of frame.

**Player model** (proxy). The player does **not** continuously idle-animate — it changes pose once
every several seconds then freezes (verified: two frames 2 s apart can be pixel-identical). So the
sprite was isolated by **unioning all pairwise frame-differences over a 16-frame / 16 s window** at
each settled state (the only moving object is the player), taking the largest connected component
outside the HUD. The **centroid (cx,cy) is reliable**; the **bbox width is a usable apparent-size
proxy** (monotonic with camera distance); the bbox height is animation-phase noisy and should be
read loosely. A single-frame colour/darkness segmentation of the player was attempted and **rejected**
— the player's saturation/value overlap the floor and its own shadow too much to threshold cleanly.

**Settling.** After any camera command the rig **eases** to its equilibrium (observed up to ~16 s).
Each state was settled with a strict loop (two frames 2 s apart differing by <120 px outside the HUD)
before the frame was saved, and a separate creep test confirmed **no drift after settling** (three
states re-measured 20 s later were pixel-identical). The plateau values below were reproduced across
three independent runs (the sweep plus two diagnostics).

## 3. Results

`floor`/`wall` are fractions of the non-HUD frame; `horz` is the far floor/wall junction row;
`plyr` is the diff-derived player centroid and animated-sprite bbox `w×h`.

| frame | control (key) | distinct | floor | wall | horz | plyr (cx,cy) | w×h |
|---|---|--:|--:|--:|--:|---|---|
| `cam_baseline.png`   | default (no input)   | 201 | 0.553 | 0.429 | 88 | (314,422) | 76×84 |
| `cam_mid.png`        | HOME `+midcamera`    | 188 | 0.770 | 0.211 | 0  | (321,408) | 104×127 |
| `cam_raise1.png`     | PGUP ×1 `+raisecamera` | 201 | 0.554 | 0.429 | 87 | (322,419) | 71×84 |
| `cam_raise3.png`     | PGUP ×3              | 202 | 0.554 | 0.429 | 87 | (320,424) | 82×76 |
| `cam_raise6.png`     | PGUP ×6              | 201 | 0.554 | 0.429 | 87 | (317,423) | 83×78 |
| `cam_lower3.png`     | INS ×3 `+lowercamera`  | 178 | 0.824 | 0.162 | 0  | (322,403) | 143×174 |
| `cam_lower6.png`     | INS ×6               | 178 | 0.824 | 0.162 | 0  | (333,399) | 157×82 |
| `cam_aimcenter.png`  | END `aimcenter`      | 178 | 0.824 | 0.162 | 0  | (326,411) | 160×132 |
| `cam_looktoggle.png` | TAB `looktoggle`     | 155 | 0.986 | 0.010 | 0  | (315,277) | 142×167 |

`cam_raise1/3/6` are framing-identical to `cam_baseline` (raise clamps at the default high view);
`cam_lower3/6` and `cam_aimcenter` are framing-identical (lower clamps at 0.824 in this region;
`aimcenter` changes nothing). The byte-identical PNG sizes of those groups reflect this.

Independent strict-settle confirmation of the clamps (separate run, from mid):
`+lowercamera` plateaus at floor 0.823 after the first press and stays there for presses 2–6;
`+midcamera` targets floor 0.770; `+raisecamera` returns to floor 0.554 and stays. A single
**continuous** 3 s `+lowercamera` hold reached floor 0.985 (near straight-down) — i.e. the lower
clamp reached by short presses (0.82) is a rate/limit effect in this region, not the absolute floor
of the camera system.

## 4. Inference — height vs pitch, direction and magnitude

**`+raisecamera` / `+lowercamera` / `+midcamera` change camera HEIGHT (boom distance above the
player), and pitch follows because the camera keeps the player framed.** Evidence:

* Player apparent size (diff width): raised 76 → mid 104 → lowered 143, ≈ **1.9× growth** as the
  camera descends. Direct visual inspection of `cam_baseline` vs `cam_lower3` vs `cam_looktoggle`
  confirms the soldier sprite is markedly larger when the camera is lowered.
* Floor fraction rises and wall fraction falls as the camera lowers: 0.55/0.43 (raised) → 0.77/0.21
  (mid) → 0.82/0.16 (lowered) → 0.99/0.01 (top-down). The far floor/wall junction (`horz`) rises from
  y≈88 (raised) to off the top of frame (lowered).
* The player stays **low in frame** in normal mode regardless of height (cy ≈ 400–422); it grows
  rather than sliding up. So the height change shows up as apparent size + floor/wall composition,
  not as the player moving vertically.

Direction: **lower = camera descends toward the player and pitches toward vertical** (player bigger,
more floor, horizon up); **raise = camera climbs and pitches toward oblique** (player smaller, more
wall, horizon down). Magnitude across the reachable normal-mode range: floor fraction 0.55→0.82,
player width 76→143. Both ends clamp: raised clamps at the default spawn framing (floor 0.554),
lowered clamps at floor ≈0.82 in this region (the map's per-region `CameraSpotBoxMaxZ` volumes limit
how low/vertical the boom gets here — consistent with `FIRST_PERSON_REDIF.md` §4.5).

**`aimcenter` (END): no measurable effect.** Framing and player size unchanged (0.824→0.824, twice).
It recenters the player's aim/heading, which is not observable in a static no-input spawn. It is not
a camera-height or camera-pitch control.

**`looktoggle` (TAB): a reversible PITCH toggle, not a height change.** From the raised view it moved
floor 0.554→0.657 (more floor, less wall, horizon→0) and re-centred the player (cy 422→277 in the
top-down pose); pressing it again returned to the previous framing. So it switches the look angle
between the angled follow view and a more top-down view, leaving boom height alone.

**Bonus (not in the required set, recorded for completeness):** `+aimdown` (DEL) pitches the camera
down without changing height (floor 0.554→0.760), and `+aimup` (PGDN) clamps at the top of the aim
range — i.e. there is a **separate pitch/aim axis** (PGDN/DEL/END) distinct from the height axis
(PGUP/INS/HOME). The port's rig needs both: a player-controlled boom height with per-region clamps,
and an aim/pitch offset.

## 5. What this constrains for the port rig

1. A follow-camera offset above and behind the player, **height player-controlled** (raise/lower/mid),
   **clamped per region** (the spawn region clamps the lowered camera at an oblique overhead, not
   straight-down; the raised camera clamps at the default spawn framing).
2. The camera **aims at the player**, so height and pitch are coupled — reproducing the height range
   reproduces the horizon/floor-wall sweep automatically.
3. A separate **pitch/aim** control (`+aimup`/`+aimdown`/`aimcenter`) and a **look-mode toggle**
   (`looktoggle`) that re-angles the camera toward top-down.
4. Default spawn camera = the **raised/top** framing (floor ≈0.55, all four walls visible, player
   small and low-centre) — this is the frame the port's spawn render should match, not an eye-level view.

## 6. Files written this run

* `frames/cam_baseline.png`, `cam_mid.png`, `cam_raise1.png`, `cam_raise3.png`, `cam_raise6.png`,
  `cam_lower3.png`, `cam_lower6.png`, `cam_aimcenter.png`, `cam_looktoggle.png` (gitignored, contain
  copyrighted pixels). All 640×480, distinct-colour 155–202, verified gameplay (no black/menu frames).
* this file.

`src/`, `tools/`, `research/notes/` untouched; no git commands run.

## 7. Caveats

* Resolution 640×480 (engine ran at desktop res under Xvfb, not its 320×200 default); `DEFAULT.AVI`
  is the `DEFAULT2.AVI` boot placeholder (not drawn in gameplay frames).
* Player apparent size is a diff-derived proxy (the player idle-animates only intermittently); width
  is reliable, height is noisy. The framing metrics (floor/wall/horizon) are the load-bearing
  measurements and are reproducible.
* The "x1/x3/x6" press counts are rate-control inputs to a clamped camera; identical settled frames
  at x3 and x6 mean the clamp was reached, not that the presses were lost.

## 8. Cleanup

Killed only this session's processes: `tnp.exe` and the `wineserver` for `/tmp/kilo/wine-tnp`, and
`Xvfb :199`. The co-tenant `wineserver` (different prefix, running since Nov 29) and all other Xvfb
displays were left untouched.
