# Verification — Screen Size letterbox present + overlay gate

- **Subject:** uncommitted presentation lane: `PAL_Video_PresentSubRect`,
  `PAL_Video_SupportsOverlayBlits`, the `phase_render` reduced-sub-rect world
  present, and the Blit Overlays gate push.
- **Verifier:** `litellm/deepseek-v4.1-flash` (`variant: high`) — adversarial pass.
  This is a different model from the drafter; independence, not superiority.
- **Date:** 2026-12-06
- **Scope (only files inspected for the change):**
  `src/engine/engine_frame.c`, `src/pal/pal.h`,
  `src/pal/desktop/pal_video.c`, `src/pal/tests/selftest.c`
  (+220 / −33; `git diff --check` clean).
- **Retail oracle (read-only):** `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`
  plus `objdump -d` of `/tmp/kilo/actor/run/tnp.exe`. No Ghidra, no repo edits
  outside this file.
- **Verdict:** **PASS WITH FINDINGS** — the letterbox geometry, easing,
  auto-detect value, present safety and gate deferral all verify; **F1** (HUD and
  console are scaled into the sub-rect) is a visible fidelity regression that must
  be fixed or explicitly accepted before the Screen Size feature is called
  faithful.

---

## What was verified

| Claim | Result | Evidence |
|---|---|---|
| World renders at `round(scale*W) × round(scale*H)`, centred by retail's `/2` rule | PASS (ties differ, disclosed) | `Ren_ScreenSubRect` (`video_sink.c`), engine call `engine_frame.c:797`; retail `FUN_00484640` and row-table build at `:116321-116330` |
| Animated scale eases on the menu nudge and snaps on overshoot, then nudge clears | PASS | `Ren_ScreenScaleEase` vs `FUN_00486670:116309-116318` (skip on `nudge==0`; `animated += nudge*dt`; snap to target + clear nudge on crossing) |
| Present is a 1:1 copy of the packed sub-rect, not a resample | PASS | `PAL_Video_PresentSubRect` (`pal_video.c:276`), engine passes `(rw,rh,x,y)` (`engine_frame.c:919`); world buffer is packed (`Ren_FramebufferBind(&framebuf, fb, w, w, h)`, `scene.c:1635`) |
| At scale 1.0 the frame is byte-identical to the pre-letterbox full present | PASS | scale 1.0 ⇒ `sub={0,0,320,200}`; `PresentSubRect` clears then copies the full surface; PAL selftest "full present (scale 1.0)" |
| `PAL_Video_SupportsOverlayBlits()` returns the software value 1 | PASS | `pal_video.c:64`; retail `FUN_004a4200:134283` and `FUN_004a4310:134372`; hardware caps branch is unreachable on SDL and correctly not modeled |
| Gate is pushed only at the real Blit Overlays decision site; PAL stays at retail-init 1 before any decision | PASS | `engine_frame.c:648-649`; `render.c:128` sets `g_present_pushed`, `render.c:140` no-op until then; AUTO→1, ON→1, OFF→0 |
| AUTO defers to the video-layer auto-detect | PASS | `Ren_Present_PushBlitGate(decision, auto)` → `Ren_SetBlitOverlays`; render selftest "push AUTO+auto / AUTO+!auto" |
| Border is cleared to the world's clear colour | PASS in normal play | retail clears the full surface to `(uint8)ftol(_DAT_006b5c8c)` (`0x48676a`); the global is a fade alpha, 0.0 in normal play; port uses `bg=0` |

### Geometry cross-check

PAL/render selftests (8×4, half-up): `0.5 → {x=2,y=1,w=4,h=2}`,
`0.9 → {x=0,y=0,w=7,h=4}`, `1.0 → {0,0,8,4}`. Retail at the shipping 320×200
surface: `rw=round(320·s)`, `rh=round(200·s)`, `x=(320−rw)/2`, `y=(200−rh)/2`.
The engine passes `(stride, height)` and clamps `rw/rh` to `LIVE_W/H`; at the
fixed 320×200 8-bpp surface this matches retail exactly except at `.5` ties.

### Present safety

`PAL_Video_PresentSubRect` clips destination writes to `[0,vid.width) ×
[0,vid.height)`, reads `src[row*srcW+col]` only for in-range destination pixels,
and does not require `src` to be surface-strided. With `srcW=rw`, `srcH=rh` and
the packed `live_fb` the engine feeds it, there is no shear and no out-of-bounds
access.

### Easing state

`screen_scale_step()` runs before the menu/no-map early returns, so the ease
advances every rendered frame like `FUN_00486670`. The scene sink stores the
target and the menu-set nudge; the frame owns the live (clearable) nudge. The
scene's stored nudge is never cleared, but it is only re-read on a Screen Size
adjust, and a same-scale move (index 5↔6 both 1.0) overshoots and snaps in one
frame, so there is no stuck animation. `_DAT_006b81e4`/`DAT_006bc5d4` both
initialise to 1.0 (`:114907-114908`), matching `g_screen_animated = 1.0f`.

---

## Findings

### F1 — HUD and console are scaled into the reduced sub-rect (medium; visible at scale < 1.0)

`engine_frame.c:909` and `:913` pass the **reduced** dimensions to the overlay
draws:

```c
Hud_Draw(live_fb, rw, rh, &st);                    /* :909 */
ConsoleUI_Draw(live_fb, rw, rh, ...);              /* :913 */
```

Both treat `w,h` as layout extents, not just clipping:

- `hud.c:253-254`: `hud_sx(v,w) = v*w/HUD_VIRT_W`, `hud_sy(v,h) = v*h/HUD_VIRT_H`
  — panel/digit positions shrink toward the sub-rect centre.
- `ui.c:233`: `panel_h = h*2/3` and `fb[y*w+x]` — the console panel becomes
  smaller and rides the sub-rect.

Retail does **not** do this. The statbar/overlay blit `FUN_00434510`
(`tnp_decompiled.c:44017`) culls against the full-surface `DAT_006bc608`/
`DAT_006bc600` and writes through the **base** row table `DAT_006bc5f8`
(`:44061`), at absolute screen coordinates. The console `FUN_0042f320`
(`:39827`) draws its text with `FUN_00434a10`/`FUN_00436290` at absolute
coordinates, with `DAT_004eff14` = width/8 − 1 (`:36855`). Neither uses the
temporary sub-rect row table `DAT_00691560` built at `:116321-116330`; they are
full-surface overlays, independent of the render rectangle.

The code comment at `engine_frame.c:892-894` ("like the retail in-frame overlay
that rides the render rectangle") is therefore unsupported by the decomp and is
wrong. Effect: at scale 0.5–0.9 the statbar and an open console shrink and
centre instead of staying at fixed full-screen positions. The pre-diff code drew
them at `LIVE_W × LIVE_H`, which was closer to retail.

Fix direction (not applied): rasterise the world into the packed sub-rect,
present it, then draw the HUD/console full-surface on `dst`/`vid.pixels` with
`w=stride`, `h=height` (or at minimum pass `LIVE_W/LIVE_H`, not `rw/rh`). The
HUD art is still a placeholder, but its geometry should not follow the world
scale.

### F2 — Sub-rect centring uses surface pitch; retail centres on width (low; latent)

`engine_frame.c:797` computes the rect from `stride` (the SDL pitch,
`pal_video.c:110`) and clamps `rw` to `LIVE_W` (`:904-905`). Retail's
`FUN_00484640` scales `DAT_006bc608`, which the decomp uses as the **width**
(`DAT_004eff14 = width/8 − 1`, `:36855`; `FUN_0041c940(width,height)`, `:25339`).
When pitch == width (the 320×200 8-bpp SDL surface rounds to 320) the two are
identical. If a backend ever pads the pitch, `sub.x` is computed against the
pitch while `rw` is clamped to 320, so the visible image would be off-centre.
Pass the visible width (or assert `stride == width`) to keep the retail
invariant explicit.

### F3 — Documentation drift on rounding and on "clamped" sources (low)

1. `video_sink.c:71-72` and `video_sink.h:57-60` still say the decompile does not
   expose the x87 rounding; the prior `render-video-sinks.md` F4 pinned it by
   disassembly (nearest-even under the view-setup control word). The port's
   half-up is a disclosed approximation, but the "not exposed" wording is stale
   and should say "retail is nearest-even; ties can differ by 1 px".
2. `pal.h:309` says out-of-range **sources** are clamped; the implementation
   clips destination writes and does not validate the source allocation. The
   engine passes a consistent `(rw,rh)`, so no bug today, but the contract should
   say "destination writes are clipped".

---

## Checks executed

| Check | Result |
|---|---|
| `make -C src/pal check` | pass — "present letterbox + auto-detect OK", "present gate default=1 normalize=0/1 OK", "PAL link OK" |
| `make -C src/engine/render/tests check` | **105 checks, 0 failures** (gate bridge, sub-rect table, easing, statbar mirror); `render_fx_selftest` 2127/0 |
| `make -C src/engine boundary` | `engine-object undefined symbols:` empty, `PAL boundary OK` |
| `make -C src/engine -j2` | up to date |
| Headless `SDL_VIDEODRIVER=dummy ./src/engine/tnp_engine --frames 3` | exit 0; frames 1–3, 16 ms cadence, clean shutdown |
| `git diff --check` on the four files | clean |

### Coverage gap

No test drives `phase_render` at scale < 1.0: headless runs with no map and takes
the `map == NULL` early return, and the render unit tests exercise
`Ren_ScreenSubRect`/`Ren_ScreenScaleEase` in isolation. The F1 HUD/console
placement is therefore untested. A test that sets `Scene_SetScreenSize(0)` with a
map mounted and asserts a full-surface HUD pixel would catch it.

---

## Disclosures / seams (accepted)

- Half-up vs retail nearest-even rounding: disclosed in `video_sink.c:5-9`,
  `video_sink.h:57-60`, and the prior audit; ties can shift the rect by 1 px.
- Hardware D3D caps path of `DAT_00692724` is unreachable on the SDL software
  backend and is not modeled; the software value 1 is the pinned one.
- The menu ON/OFF force flags are modeled as the `Scene_SetBlitOverlays`
  decision; the PAL gate is a no-op for the software present path (`GetBlitGate`
  has no rendering consumer), so AUTO/ON/OFF produce the same pixels.
- Border colour: retail clears to the fade alpha (`_DAT_006b5c8c`), 0 in normal
  play; the port has no fade pass, so `bg=0` matches in normal play.
- `Ren_ScreenSubRect` is computed on the menu/no-map paths but unused there;
  harmless dead work, not a defect.

## Verdict

**PASS WITH FINDINGS.** The claimed deliverables verify: the world letterbox,
scale easing, 1:1 present, software auto-detect value and gate deferral are
correct and safe, and the PAL/render/boundary/headless checks pass. The blocking
condition for "faithful" is **F1**: at scale < 1.0 the statbar and console are
drawn at `rw × rh` and scaled/centred, while retail draws them full-surface at
absolute coordinates (`FUN_00434510`, `FUN_0042f320`). If the lane's acceptance
standard treats overlay placement as in scope, F1 escalates to **FAIL**; as a
presentation implementation with placeholder HUD art, it is a documented
deviation to fix before the Screen Size feature is called complete. F2/F3 are
low-severity hardening/doc items.
