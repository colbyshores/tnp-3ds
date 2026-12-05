# Verification — render video-sink consumers (`video_sink.h/.c` + `Ren_RenderFrame` sub-rect)

- **Subject:** `src/engine/render/video_sink.h`, `src/engine/render/video_sink.c`, the
  `Ren_RenderFrame` changes in `src/engine/render/render.c`, and the render test
  additions in `src/engine/render/tests/render_selftest.c` / `Makefile`.
- **Verifier model:** `litellm/deepseek-v4.1-flash` (variant: `high`) — exact selection string
  `deepseek-v4.1-flash high`; independent adversarial verifier pass, read-only.
- **Scope:** the uncommitted render video-sink work only. The unrelated uncommitted camera,
  net, audio, and engine-frame changes were not reviewed.
- **Verdict: PASS WITH FINDINGS — conditional.** The stated implementation claims are
  substantially correct and all requested checks pass. However, the new frame integration has
  one high-severity latent defect at `scale < 1.0` when a Z buffer is attached (F1), plus a
  stride/width contract mismatch (F2) and a phase-placement issue (F3). F1 must be fixed before
  any caller wires the sub-rect path with a Z buffer. None of these affects the current engine,
  which still does not call `Ren_RenderFrame`.

---

## Evidence used

- `src/engine/render/video_sink.c` (all 157 lines) and `video_sink.h` (all 160 lines).
- `src/engine/render/render.c:35-102` (clear, sub-rect bind, pass dispatch, Z wiring) and the
  `git diff` for that file.
- `src/engine/render/span.c:43-84` (`Ren_DrawStateInit`, Z test/write indexing).
- `src/engine/render/fb.c:9-56` and `fb.h:13-36` (framebuffer bind/attach/clear contract).
- `src/engine/render/render.h:9-23,40-65` (pinned frame phases and Z contract).
- `src/engine/render/tests/render_selftest.c:419-616` (all new gate/sub-rect/ease/flags/letterbox
  checks) and `src/engine/render/tests/Makefile`.
- Retail decomp `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`:
  - `FUN_004a4310` gate rule and auto-detect at `:134371-134388`; `FUN_004a4680` at
    `:134557-134617`; software-mode init `FUN_004a4200` at `:134282-134284`.
  - `DAT_0051b830` read sites at `:2485`, `:2502`, `:2522`, `:2528`, `:109780-109781`, and
    `:134571`.
  - `FUN_00486670` easing at `:116304-116318`, `FUN_00484640` call at `:116319`, centering and
    row-table build at `:116321-116330`.
  - `FUN_00484640` render-size and Z allocation at `:115032-115057`.
- Disassembly of `/tmp/kilo/actor/run/tnp.exe` with
  `objdump -d -Mintel --start-address=0x484640 --stop-address=0x484680` and
  `--start-address=0x43e510 --stop-address=0x43e522` (read-only; no Ghidra workspace mutation).

## Checks run

| Check | Command | Result |
|---|---|---|
| Render selftest | `make -C src/engine/render/tests check` | `84 checks, 0 failures` |
| PAL boundary | `make -C src/engine boundary` | `PAL boundary OK` |
| Engine build/run | `make -C src/engine`; `./src/engine/tnp_engine --frames 3` | build up to date; 3 frames, exit 0 |
| Diff hygiene | `git diff --check` | clean |
| Production consumers | `grep` for `Ren_RenderFrame`, `Ren_ScreenScaleEase`, `Ren_SetScreenScale`, `Ren_SetBlitOverlays`, `Ren_BlitOverlaysEnabled` outside render/tests | none found |

## Claim-by-claim

| Claim | Result |
|---|---|
| Video-sink consumers reproduce the two retail sinks | **Verified structurally.** Gate rule and scale/easing formulas match the decomp; the module is not wired into production. |
| Blit Overlays gates presentation, not the in-frame overlay | **Verified.** `DAT_0051b830` is written by the present/mode paths and read by the blit/swap helpers; `FUN_00486670` does not read it. The selftest runs the overlay with the gate on and off. |
| Screen Size centres the sub-rect using `(stride-rw)/2`, `(height-rh)/2` | **Verified for `width == stride`.** At PAL `Ren_FramebufferFromPal` sets `width = stride` (`fb.c:40`), so the pinned formula is reproduced. A generic `width < stride` caller diverges (F2). |
| Exact scale→size rounding is lost in the decompile | **False.** The x87 sequence is pinned by disassembly; only the port's rounding approximation differs (F4). |
| Frame at scale 1.0 is byte-identical to the pre-consumer frame | **Verified by code path.** At 1.0 the sub-rect is `{0,0,w,h}`, `target == fb`, and the draw state is the same; the selftest's 1.0 case fills the full surface. |
| Full surface is cleared; passes draw only the centred sub-rect | **Verified for colour.** The 0.5 letterbox test asserts the border stays clear and the interior is filled. Z handling at scale <1.0 is broken (F1). |
| Animated-scale easing matches `FUN_00486670` | **Verified.** Branch structure and nudge/snap semantics match `:116309-116318`; the test covers nudge 0, overshoot, and partial steps in both directions. |
| 84 render checks pass | **Verified.** |

## Verified correct

- **Gate rule:** `decision == 1 -> 1`, `decision == 0 -> 0`, otherwise `auto_detect ? 1 : 0`
  (`video_sink.c:19-25`) is an exact encoding of the retail
  `force_off <= 0.5 ? (force_on > 0.5) : auto_detect` rule (`:134383-134388`,
  `:134561-134566`) for the three menu states produced by `Scene_BlitOverlayDecision()`.
- **Overlay is not gated:** the gate is stored separately and is never consulted by
  `Ren_SetOverlayPass` / `Ren_RenderFrame` (`render.c:67-68,100-101`); the selftest proves the
  overlay pass runs with the gate both off and on (`render_selftest.c:468-481`). This matches
  the retail read sites being presentation-side, not `FUN_00486670`.
- **Sub-rect geometry:** `Ren_ScreenSubRect(8,4,0.5)` yields `{2,1,4,2}` and the letterbox test
  matches the exact expected 8x4 byte image. `Ren_FramebufferSubRect` offsets by
  `y*stride + x` and preserves the surface stride (`video_sink.c:96-116`).
- **Sub-rect pixel addressing:** `Ren_DrawStateInit` clips to the sub-rect width/height, and the
  span core indexes the drawable buffer in local coordinates, so colour writes are contained.
- **Easing:** the port implements the exact retail branch order, including the `nudge == 0`
  early skip and the sign-dependent snap (`video_sink.c:130-157`); the tests discriminate all
  three behaviours.
- **Default path:** with no production caller and default scale 1.0, the pre-existing frame
  behaviour is preserved.

## Findings

### F1 (high — latent memory-safety / depth-correctness defect at scale < 1.0)

The new frame code has no consistent Z-buffer contract:

- `render.c:66-68` clears `fb->width * fb->height` Z entries (the full surface).
- `render.c:83-85` states: "a caller that attaches a Z buffer with scale < 1.0 sizes it for the
  sub-rect."
- `render.c:86-91` then binds `ds.zbuf = zbuf` (base) and leaves `ds.zstride = zstride`
  unchanged, while passes draw at sub-rect-local `(x,y)`; the span core indexes
  `zbuf[y*zstride + x]` (`span.c:76-84`).

These cannot all be right:

1. **If the caller follows the comment and allocates a sub-rect-sized Z** (`sub.w * sub.h`),
   `clear_z` writes `fb->width * fb->height` entries. At the 0.5 clamp that is 4x the buffer,
   an out-of-bounds write. This is the retail-like shape: `FUN_00484640` allocates
   `DAT_006b8448 = render_h * render_w * 2` and its row table steps by `render_w * 2`
   (`tnp_decompiled.c:115046-115057`), i.e. retail's Z is sub-rect-sized and local.
2. **If the caller passes a full-surface Z**, clearing is memory-safe, but the sub-rect pass at
   screen offset `(sub.x, sub.y)` reads/writes Z at `(0,0)`, not `(sub.x, sub.y)`; depth is
   sampled from the top-left of the surface and is wrong for the letterboxed image.

At scale 1.0 `sub == fb`, so both readings coincide and the current default path is safe. The
defect is latent only because `Ren_RenderFrame` has no production caller yet. The new letterbox
test passes `zbuf = 0` (`render_selftest.c:589`), so it cannot catch either case.

**Fix:** pick one contract. To match retail, compute `sub` before clearing, clear
`sub.w * sub.h` with `zstride = sub.w`, and bind `ds.zbuf = zbuf`, `ds.zstride = sub.w`; the
caller then allocates `sub.w * sub.h`. Alternatively keep a full-surface Z and bind
`ds.zbuf = zbuf + sub.y * zstride + sub.x` while clearing full size. Add an ASan test with a
non-null Z at scale 0.5. Do not wire scale <1.0 with Z until this is fixed.

### F2 (medium — horizontal centering uses drawable width, not stride)

Retail computes the horizontal centre from the **stride**:
`iVar4 = DAT_006bc608 - DAT_006b8320` and row offset `+ iVar4/2`
(`tnp_decompiled.c:116321-116330`), where `DAT_006bc608` is the surface stride. The port calls
`Ren_ScreenSubRect(fb->width, ...)` (`render.c:86`) and centres with
`(surface_w - rw) / 2` (`video_sink.c:73-84`).

At PAL this is faithful because `Ren_FramebufferFromPal` sets `fb->width = stride` (`fb.c:40`).
But `Ren_FramebufferBind` and `fb.h:33-36` explicitly allow `stride > width`; for such a caller
both the render width and the x offset use the drawable width, not the pitch, so the pinned
formula is not reproduced. Relatedly, `Ren_Clear` clears only `width` bytes per row (`fb.c:47-56`),
so the README's "clears the full surface" is true only when `width == stride`; stride padding is
not cleared.

**Fix:** either pass `fb->stride` as the horizontal extent in `Ren_RenderFrame` (and guard that
`sub.x + sub.w <= fb->width` for drawability), or document and enforce `fb->width == stride` for
the sub-rect path. Clarify "full surface" vs "drawable rectangle" in the README.

### F3 (medium — sub-rect setup runs inside the x87 chop bracket)

`render.c:76` opens the x87 bracket with `PAL_FpuBeginRender()`, then `render.c:86-87` computes
and binds the sub-rect. Retail's view setup (`FUN_00484640`, which computes the render size and
centres the row table) runs immediately after easing and **before** the clear/span phase
(`tnp_decompiled.c:116319-116330`), outside the 24-bit/chop bracket. The port's own phase comment
(`render.c:70-74`, `render.h:9-11`) says clears and view setup run outside. On the current
x86-64 build the `(int)` conversion is SSE truncation and the placement has no numerical effect,
but on any x87 build the scale multiply/convert runs at 24-bit/chop, contradicting the pinned
nearest-mode setup and potentially changing `rw`/`rh`.

**Fix:** move `Ren_ScreenSubRect` / `Ren_FramebufferSubRect` above
`PAL_FpuBeginRender()`, alongside the other view-setup work. Do not rely on the chop bracket to
make the `+0.5f` cast truncate; make the rounding explicit.

### F4 (low — "rounding is lost" is factually wrong)

`video_sink.h:58-60`, `video_sink.c:3-9`, and `README.md:134-136` say the exact scale→size
conversion is "LOST in the decompile" and "not pinned." Disassembly pins it:

- `0x484643-0x48465b`: `fld [DAT_006b81e4]` (animated scale), `fild [DAT_006bc608]` (stride),
  `fmul`, `call 0x43e510`.
- `0x484660-0x484676`: same with `[DAT_006bc600]` (height).
- `0x43e510`: `fistp QWORD PTR ds:0x4f0f4c` then return the low 32 bits.

So `render_w = round_x87(scale * stride)` and `render_h = round_x87(scale * height)` under the
control word in force at view setup. That phase is pinned to 64-bit/nearest (`pal_video.c:280-291`,
`renderer.md §0.4`; `PAL_FpuEndRender` restores `0x037F`), so the retail mode is
nearest-even, not the port's half-up single-precision
`(int)((float)surface * scale + 0.5f)` (`video_sink.c:73-74`). The difference appears only at
exact .5 ties (e.g. an odd width at scale 0.5: retail rounds 2.5 to 2, the port to 3) and in
float-vs-64-bit precision; no shipped table value on the common even 4:3 modes produces such a
tie, so runtime impact is low.

**Fix:** correct the header/README to say "formula pinned by `fistp`; the port approximates the
rounding mode," and either document the tie caveat or implement a precise nearest round. Add a
test at an intermediate scale (0.75) and, if odd surfaces are supported, a tie case.

### F5 (low — `DAT_0051b830` "read only" claim is false)

`video_sink.h:28` and `README.md:114` claim `DAT_0051b830` is read only in
`FUN_00403d30/d80/da0` (`:2485/:2502/:2522`). The decomp has additional reads:

- `:134571` in `FUN_004a4680`: `if (DAT_0051b830 != 0)` controls whether the presentation row
  table is built and whether the function returns early.
- `:109780-109781` in `thunk_FUN_004a47a0`: copies the flag to `DAT_0051b834` before the swap.
- `:2528` inside `FUN_00403da0` reads it again as the device argument.

All of these are still presentation-side, and `FUN_00486670` does not read the flag, so the
conclusion (not an in-frame overlay gate) stands. The absolute "only" wording does not.

### F6 (low — reset value is not the retail init value)

`Ren_VideoSinkReset` sets the gate to 0 and the header calls this "the retail init values"
(`video_sink.c:46-49`, `video_sink.h:152`). Retail's software init sets `DAT_0051b830 = 1`
(`:134282`), and the software fallback branch of the D3D init also sets it to 1
(`:134371-134373`); only the accelerated branch derives it from the menu/auto state
(`:134383-134388`). So 1 is a retail init value and 0 is not, on either init path. The test pins
the port value 0 (`render_selftest.c:453`). Since no production consumer reads the stored flag
yet, this is harmless; but the comment/test should either use the retail init value 1 or say
"port default off until the coordinator pushes the gate."

### F7 (low — stale documentation and test-coverage gaps)

- `fb.h:13-16` still says the sub-rect "is NOT modelled here" and that a "future view setup"
  will express it; `video_sink.c` and `render.c` now model it. `fb.c:40`'s "no letterbox
  sub-rect yet" comment is similarly stale.
- `render.h:42-43` still describes a "full-frame clip"; at scale <1.0 the draw state clip is the
  sub-rect, not the full frame.
- `README.md:11` and the test section call all 84 checks "exact-byte"; the gate/ease/flags checks
  are boolean/float assertions, not byte comparisons.
- The sub-rect test loops the scale table but asserts only centring, bounds, and monotonicity for
  indices 0.6-0.9 (`render_selftest.c:540-566`); it does not pin the expected dimensions at an
  intermediate scale (e.g. 0.75) or an odd-size tie. The Z-at-scale<1.0 path is completely
  untested.
- No production consumer exists: `engine_frame.c` does not call `Ren_RenderFrame`, push the
  screen scale, or read the blit gate. The module and its tests are the only users. This is
  consistent with the README's "coordinator wiring is out of lane," but it means the runtime
  claims are unexercised.

## Residual review

- **`Ren_ScreenSubRect` clamps to [0.5, 1.0]**, while retail's adjust path clamps only above
  1.01 and then snaps to 1.0 (`:115519-115538`). The difference is unreachable because the sink
  table supplies only 0.5..1.0, and the easing snaps to the target; no action required.
- **No resampling:** the port correctly treats the sub-rect as a 1:1 window. The retail colour
  row table confirms the same interpretation (`:116321-116330`).
- **Gate storage vs presentation:** the module deliberately stores a value for a future PAL
  presentation consumer; it does not itself flip or blit. That is the right lane boundary, but
  the value is currently dead.
- **Clear ordering:** retail computes the sub-rect before clearing; the port clears first. For
  colour this is harmless (full-surface clear), but it is the root of F1 and should be reordered
  with the Z fix.

## Recommendation

1. **Fix F1 before wiring:** choose the retail-style sub-rect-sized Z contract, compute `sub`
   before the clears, clear `sub.w * sub.h` with `zstride = sub.w`, and set `ds.zstride =
   sub.w`; or keep a full-surface Z and offset `ds.zbuf` by `sub.y * zstride + sub.x`. Add an
   ASan coverage case with `zbuf != NULL` at scale 0.5.
2. **Move the sub-rect setup outside `PAL_FpuBeginRender()`** (F3) and decide the
   width-vs-stride contract explicitly (F2).
3. Correct the three documentation claims: the rounding is pinned (F4), the gate read sites are
   wider than "only" (F5), and the reset value is not retail's 1 (F6). Update `fb.h` /
   `render.h` stale comments (F7).
4. Add the missing tests: 0.75 geometry, odd-width tie behavior, Z at scale<1.0, and (if
   supported) `stride > width`.

**Bottom line:** the video-sink module itself is a correct, well-tested encoding of the pinned
gate/easing/centring rules. The frame integration is safe at the default scale 1.0 but is not
correct for the scale<1.0 feature it adds once a Z buffer is present; F1 is the blocker.

---

## Re-verification after fixes — 2026-12-05

- **Verifier:** `deepseek-v4.1-flash` high (same independent read-only pass; no source edits).
- **Verdict: PASS WITH FINDINGS.** F1/F2/F3 are fixed for the documented full-surface contract.
  F4 is only partially fixed. The remaining findings are low-severity contract, test-coverage, and
  documentation gaps; none blocks the current unwired path.

### Checks run

| Check | Command | Result |
|---|---|---|
| Render selftest | `make -C src/engine/render/tests check` | `85 checks, 0 failures` |
| PAL boundary | `make -C src/engine boundary` | `PAL boundary OK` |
| Engine build/run | `make -C src/engine -j2`; `./src/engine/tnp_engine --frames 3` | build OK; frames 1–3, exit 0 |
| Diff hygiene | `git diff --check` | clean |
| ASan Z sweep (independent) | harness over stride/height 1..80, scales 0.5–1.0, `zstride=fb->stride` and +0..3 padding | 0 failures, no ASan report |
| ASan stride check (independent) | stride 16, width 8, height 4, scale 0.5 | sub-rect `{x=4,y=1,w=8,h=2}`; ASan clean |

### F1 — fixed for the documented contract; residual precondition

The current code computes `sub` before the clears (`render.c:72`), offsets both the Z clear and the
pass Z base by `sub.y * zstride + sub.x`, and keeps `zstride` (`render.c:74-80`, `render.c:94-96`).
The new 8×4 test seeds a full zeroed Z, runs at scale 0.5, and asserts only the centred
`{2,1,4,2}` region is `REN_Z_FAR` while the border remains 0 (`render_selftest.c:596-612`). That
test discriminates the old full-surface clear: the old code would have set the border to `FFFF`.

Memory safety holds for a valid full-surface buffer. With `S=fb->stride`, `H=fb->height`,
`Z=zstride`, `rw=sub.w`, `rh=sub.h`, `x=(S-rw)/2`, `y=(H-rh)/2`:

- `0 <= x`, `x+rw <= S`, `0 <= y`, `y+rh <= H`, `1 <= rw <= S`, `1 <= rh <= H`.
- The highest cleared/accessed index is `(y+rh-1)*Z + (x+rw-1)`.
- With `Z >= S` and a `Z*H` buffer, that is `<= (H-1)*Z + Z-1 = H*Z-1`; the lowest is `>= 0`.
  No underflow or overflow.
- The independent z-writing harness (sets `zTest`/`zWrite`, fills the sub-rect) confirmed reads
  and writes land only in the offset region and the border stays 0.

Residual (low): `zstride < fb->stride` is neither rejected nor clearly excluded by the public
contract. Because `sub.x` comes from `fb->stride` while rows step by `zstride`, an inconsistent
caller can go out of bounds. Example: `S=8, H=2, scale 0.9` gives `sub={0,0,7,2}`; passing
`zstride=4` with an 8-entry buffer writes row 1 at indices 4..10, past the allocation. The
implementation comment says "at least stride×height entries" (`render.c:75-78`), but `render.h:60-65`
still only says "optionally attach" and does not state the full-surface requirement or
`zstride >= fb->stride`. Enforce or document that precondition.

Test gap (low): `fill_pass` never sets `zTest`/`zWrite` (`render_selftest.c:565-571`), so the repo
test exercises the Z clear but not the `ds.zbuf` offset. A regression that cleared the sub-rect
but left `ds.zbuf` at the base would still pass. The independent harness covers that path and the
current code is correct, but the in-repo test should use a Z-writing pass.

### F2 — fixed; test gap and drawable-width note

`render.c:72` now passes `fb->stride`, matching `DAT_006bc608`. The independent stride-16/width-8
check produced the stride-centred `{4,1,8,2}` rather than the width-centred `{0,1,4,2}`, so the
implementation is correct. The repo tests still only use `width == stride`; none would catch a
revert to `fb->width`. Add a `stride > width` frame test.

At `width < stride`, the stride-centred sub-rect can extend past `fb->width` (columns 8..11 in
the check). That stays inside the stride allocation, so it is memory-safe, and it is faithful at
PAL where `width == stride`; but `fb.h:33-36` says only the first `width` bytes are drawable.
`Ren_Clear` likewise clears only `width` bytes, so the README's "clears the full surface"
(`README.md:127`) remains conditional on `width == stride`. This is a contract/documentation
residual, not an F2 regression.

### F3 — fixed for the rounding-sensitive work

`Ren_ScreenSubRect` is called at `render.c:72`, before `PAL_FpuBeginRender()` at
`render.c:89`. The scale multiply and `(int)` conversion therefore run outside the 24-bit/chop
bracket, as the retail view setup does. `Ren_FramebufferSubRect` remains inside the bracket
(`render.c:91`), but it is pure integer pointer/geometry arithmetic with no floating-point
conversion, so it does not reintroduce the rounding exposure. Pass.

### F4 — partially fixed; header still says "lost"

`README.md:133-136` and `video_sink.c:5-9` now say the decompile does not expose the exact mode.
However, `video_sink.h:57-60` still says the conversion "is LOST in the decompile" and "the precise
formula is not pinned." The claimed wording fix is therefore incomplete. The stronger correction
from F4 also still applies: the disassembly pins `fistp` and the view-setup control word, so the
formula is pinned; the port approximates the rounding mode. State that in the header and remove
"lost/not pinned." Minor: `video_sink.c:7` has a duplicated "the the."

### F5–F7 — unchanged

The four fixes do not touch F5 (gate "read only" wording), F6 (reset value 0 vs retail 1), or F7
(stale `fb.h`/`render.h` comments and test-coverage claims). A spot-check shows those prior
findings remain accurate and low-severity. The README still says `84 checks` in two places
(`README.md:11,162`) although the suite is now 85; the "exact-byte" description also still covers
boolean/float assertions.
