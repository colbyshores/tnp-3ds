# RENDERER (subsystem R) — Phase 3 slice: span rasteriser core + frame structure

Lane: `src/engine/render/` only. Prefix `Ren_`. GPL v2 derivative; the decompiled
`tnp.exe` bodies cited by address are specification only — nothing here is copied
from the binary. Evidence base: `research/notes/analysis/renderer.md` (cited
below as §n), `docs/PHASE2-FINDINGS.md` §4, `src/pal/pal.h`.

Build/test:

```
make -C tests check     # 84 exact-byte checks, headless, no assets
make -C ../..           # the engine Makefile wildcard picks up render/*.c
```

## Files / API

| file | contents |
|---|---|
| `fb.h/.c` | `Ren_Framebuffer` (INDEX8 buffer + stride + width/height), `Ren_FramebufferBind` (caller-owned buffer → headless tests), `Ren_FramebufferFromPal` (`PAL_Video_GetFramebuffer`; `PAL_NOTREADY` when video is down), `Ren_Clear` |
| `span.h/.c` | the deliverable span core: `Ren_Texture` (baked surface + precomputed 16.16 clamp maxima), `Ren_DrawState` (fb + inclusive clip rect + optional 16-bit Z stage), `Ren_DrawSolidSpan`, `Ren_DrawTexturedSpan`, `Ren_FixedFromWorld` (span-start float→16.16 chop conversion), `Ren_MipClampMax`, `Ren_TextureInit` |
| `render.h/.c` | frame structure `Ren_RenderFrame(fb, zbuf, zstride, clearIndex)`, `Ren_Init`, `Ren_SetWorldPass`, `Ren_SetOverlayPass`, `Ren_FrameCount`, `REN_Z_FAR` |
| `video_sink.h/.c` | render-side consumers for the pinned Video sinks: `Ren_BlitOverlayGate`/`Ren_SetBlitOverlays`/`Ren_BlitOverlaysEnabled` (blit gate), `Ren_ScreenSubRect`/`Ren_FramebufferSubRect`/`Ren_SetScreenScale`/`Ren_ScreenScale`/`Ren_ScreenScaleEase`/`Ren_SetScreenSizeFlags`/`Ren_ScreenSizeFlags` (screen size) |


Not wired into the subsystem table or `engine_frame.c` (task constraint): the
coordinator calls `Ren_RenderFrame` from the render phase when ready.

## Frame structure (renderer.md §6, bracket scope per §0.4 / §13.1 / PHASE2-FINDINGS §4)

```
frame counter++                                   (DAT_006bc5d0 analogue)
[light-style animation loop]                     HOOK — map/dimmer lane
--- outside the bracket: 64-bit / nearest ---
clear framebuffer; clear Z to REN_Z_FAR
[view setup, row tables, span/Z init, visible set]  HOOK — out of scope
PAL_FpuBeginRender()                             VID_BeginFrame 0x47e360: 24-bit/chop
world pass (registered hook; calls ONLY the span core)
[entities / sprites / translucent]               HOOK — out of scope
overlay pass (registered hook, LAST, inside bracket)   Vp_main.c overlay
PAL_FpuEndRender()                               VID_EndFrame 0x47e380: 64-bit/nearest
```

The bracket covers BSP→entities→sprites→translucent→overlay ONLY; clears and
setup run at default 64-bit.

> **Overlay hook is the player/underwater overlay ONLY.** `Ren_SetOverlayPass` is the `Vp_main.c`
> player overlay drawn inside `FUN_00486670`. The **2D menu/console overlay** (`OVL_DrawList`, `CON_Draw`)
> is drawn OUTSIDE this bracket in the present path (`renderer.md` §12; `PHASE2-FINDINGS` §4) and must
> NOT be registered here -- wiring it into this hook would draw it under 24-bit/chop, which is wrong. The selftest proves
placement on x86 by reading the control word inside the passes: `0x0C00`
(24-bit+chop field) inside, `0x0300` (64-bit+nearest) after.

## Span core arithmetic — pinned vs port decision

**Pinned by renderer.md:**

| fact | cite |
|---|---|
| Main drawer is a pure affine byte copy from the baked surface cache — no per-pixel colormap, no lightmap read | §0.1, §8 |
| Texture coords are 16.16 fixed point, stepped per pixel | §13.7, §8 step 3 |
| Surface indexed row-major with a row stride | §8 step 3 (`DAT_006b5d4c`) |
| Span start `U = round(U_num * 65536 / w) + scroll`, clamped into `[0, clampMax]`; clamp maxima precomputed per face | §8 step 2, §6 (`DAT_006afc3c/44`) |
| Clamp max formula `(dim-1)*scale*0x10000 - 0x10000`, `scale = 0x10 >> mip` | §6 mip-select |
| Float→fixed at span start is an `(int)` cast under chop = truncation toward zero | §3 |
| Z buffer is 16-bit; Z-tested fills write where `z < zbuf` (strict), constant z per span, and store z | §0.2, §7, §10 (`FUN_0048d670`/`0048d6c0`) |
| Framebuffer writes are one INDEX8 byte per pixel into row `y` at `x` | §4, §8 step 3 |

**Port decisions (note is silent — NOT reverse-engineered fact):**

1. **Texel extraction** `texel = pixels[(v>>16)*stride + (u>>16)]`. The note says
   "stepping U/V in 16.16 and indexing the baked surface" without the shift;
   `>>16` is the only reading consistent with 16.16 coordinates + the clamp
   formula.
2. **Per-pixel clamping.** The note pins the span-start clamp; clamping every
   pixel is the memory-safe generalisation (a stepped U can pass the clamp
   mid-span).
3. **Raw-texture default clamp** `(dim-1)*0x10000 + 0xFFFF` (last texel
   inclusive) via `Ren_TextureInit`. The pinned mip formula with `scale=1`
   evaluates to `(dim-2)*0x10000`, which never samples the last row/column and
   is negative for `dim==1` — it is meaningful for the mip-scaled munged
   surface, not raw caller textures. `Ren_MipClampMax(dim, 0x10>>mip)` gives
   the pinned value (guarded to ≥ 0) for the future munge path.
4. **Clipping advances texture coordinates** (`u = u0 + (clipX0-x0)*du`), i.e.
   the span's texture parametrisation is independent of the clip.
5. **Z far/clear value `0xFFFF`** (`REN_Z_FAR`). The note pins that Z is cleared
   per frame and that the test is `z < zbuf`, not the clear constant.
6. **`Ren_FixedFromWorld` saturates** at ±int32 instead of the original's
   `fistp` → `0x80000000` on overflow. The **24-bit mantissa** half of the x87
   bracket is *not* emulated (renderer.md §13.1 calls this the largest port
   risk; the PAL bracket is real on x86 and a documented no-op elsewhere).
7. **Inclusive integer span bounds** `{x0..x1, y}` passed explicitly. The
   original's span records are `{u,v,y}` 3-dwords with x bounds implicit in the
   per-row record (§7); explicit x is the simplest consistent carrier.
8. **Opaque world spans skip the depth test** (`z_pass` always true when no Z stage / opaque path). The
   note (§10) supports "Z is for translucent/sprite correctness", but "opaque fills never test or write
   Z" is the port's reading, not a quoted instruction -- reclassified from pinned after review.
9. **Clears are unconditional** (`render.c` clears `fb` and `zbuf` whenever both are non-null). The note
   pins that Z is *cleared per frame*, not that the clear is unconditional; treating it as always-clear is a
   port decision.
10. The original's **16-pixel unroll** (§8 step 3) is an optimisation, not
   semantics, and is not reproduced.

## Video sink consumers (`video_sink.h/.c`)

The scene lane owns the two Video-menu type-4 **sinks** (`Scene_SetBlitOverlays`,
`Scene_SetScreenSize` + getters, `scene.h`); they store the pinned retail globals.
This module is the **consumer** that turns those globals into the render effect.
Because `scene.c` calls `Ren_*` (scene → render), render must NOT call `Scene_*`;
every consumer takes the sink **values** as arguments and the coordinator pushes
them in (engine_frame wiring is the coordinator's).

**Blit Overlays** — consumer rule at `tnp_decompiled.c:134383` / `:134560`:
`if (force_off <= 0.5) flag = (force_on > 0.5); else flag = auto_detect`. The
flag `DAT_0051b830` is read only in `FUN_00403d30/d80/da0` (:2485/:2502/:2522),
which drive the DirectDraw/D3D device `DAT_00524620` (surface lock/unlock) — the
**presentation flip/blit** path (renderer.md §4 :218-225), NOT the in-frame
`Vp_main.c` player overlay (`FUN_00486670` does not read it). So `Ren_BlitOverlayGate`
exposes the effective gate for the coordinator to wire to PAL presentation; the
player overlay pass is **not** suppressed by it (the selftest proves the overlay
runs with the gate on and off). `Ren_SetBlitOverlays(decision, auto_detect)`
stores it (`decision` = `Scene_BlitOverlayDecision()`: 1/0/-1).

**Screen Size** — the frame centres the render sub-rect in the surface at
`FUN_00486670:116321-116330` (renderer.md §4 :203-213, G): `horiz=(stride-rw)/2`,
`vert=(surface_h-rh)/2`. `Ren_ScreenSubRect` reproduces that centring; scale is
clamped to the pinned `[0.5,1.0]` bounds (`:115519`/`:115538`). `Ren_RenderFrame`
clears the full surface (letterbox border) then draws the passes into the centred
sub-rect (`Ren_FramebufferSubRect`); at the default scale 1.0 this is byte-identical
to the pre-consumer frame. `Ren_ScreenScaleEase` reproduces the animated-scale
easing at `:116309-116318`. The `0x41d8c0` statbar request is recorded
(`Ren_SetScreenSizeFlags`), not acted on (no statbar consumer here).

**Gaps (documented, not invented):** the exact scale→render_w/h rounding runs
through the x87 stack (`FUN_0043e510`, a float→int ROUND) outside the chop bracket
and the exact mode is not exposed by the decompile — the port rounds to nearest (half-up), a port
decision. No resampling: the sub-rect is a 1:1 pixel window. The presentation
gate's actual effect lives in PAL, not this lane.

## Deliberate hooks (clearly marked in source)

- **Translucency** (`transtbl.lmp` blend, `FUN_0048d6c0`): needs the transtbl
  table — tex/colour lane. The Z stage here already matches its test semantics.
- **Lightmap/colormap blending**: baked away for world faces (§0.1); sprites
  need the live 64×256 colormap — tex/colour lane.
- **1/z perspective stepping**: the per-span `U_num*65536/w` division is the
  edge-walker's job; this core consumes `u0/v0/du/dv` and provides
  `Ren_FixedFromWorld` for the conversion. The per-16-pixel w/U/V re-derivation
  (`DAT_006b5d3c..44`) is not implemented.
- Frame-level hooks: light-style loop, view setup/row tables, span/Z list
  init, visible set, entities/sprites/translucent passes.

## Boundary / integration note for the coordinator

`nm -u` on the objects: `render.o` -> `PAL_Video_GetFramebuffer`,
`PAL_FpuBeginRender`, `PAL_FpuEndRender`, plus internal `Ren_Clear`/
`Ren_DrawStateInit`; `span.o` is clean; `fb.o` -> `PAL_Video_GetFramebuffer`.
`make -C src/engine boundary` **passes** -- the allowlist already carries `Ren_`
and `Tex_`.

## Test output (all exact-byte cases)

`make -C tests check` → **86 checks, 0 failures**:

| case | asserted bytes |
|---|---|
| solid mid-row x2..5,y1=AB on 8×4 | full 32-byte fb: row1 `00 00 AB AB AB AB 00 00`, all else 0 |
| solid x=-3..20 clipped + off-rows + empty | row0 all `CD`, rows1–3 all 0 |
| 1×1 texture `5A`, zero step, x1..5,y2 | row2 `00 5A 5A 5A 5A 5A 00 00` |
| 2×2 `{11 22/33 44}` du=0.5 texel | `11 11 22 22` (repeating pattern) |
| 2×2 du=1 texel (clamp) | `11 22 22 22` |
| 2×2 dv=1 texel, u=0 (clamp) | `11 33 33` |
| 2×2 clipped x=-2..9, du=0.25 | `11 11 22 22 22 22 22 22` (coords advance with clip) |
| solid z=10 vs zbuf `{10,5,20,1}` | fb `00 00 EE 00`; zbuf `000A 0005 000A 0001` (strict `<`, write-on-pass) |
| textured z=10 same zbuf | fb `00 00 77 00`; zbuf col2→`000A` |
| `Ren_FixedFromWorld` | 1.5→98304, −1.5→−98304, 1/3→21845, −1/3→−21845 (chop), 1e9→0x7FFFFFFF, w=0→0 |
| `Ren_MipClampMax` | (64,16)→65994752, (64,2)→8257536, (64,1)→4063232, (1,1)→0, (0,16)→0 |
| headless `Ren_FramebufferFromPal` | `PAL_NOTREADY`, fb unbound |
| frame: clear 7F + world x1..4=11 + overlay x3..5=22 | `7F 11 11 22 22 22 7F 7F / 7F×8` (overlay-last wins on overlap); Z cleared to `FFFF`; counter=1 |
| x87 bracket (x86) | CW&0x0F00 = `0x0C00` inside world and overlay passes, `0x0300` after frame |
| blit gate | ON→1 / OFF→0 (ignore auto-detect), AUTO→auto-detect; stored state follows; overlay pass runs with gate on and off |
| screen sub-rect (8×4) | scale 0.5→`{2,1,4,2}`, 1.0→full; centring `x=(W-w)/2,y=(H-h)/2` holds for indices 0..6; monotonic; out-of-range clamps to `[0.5,1.0]` |
| screen ease | nudge 0 unchanged; rising/falling overshoot snaps to target + clears nudge; partial step eases + retains nudge |
| 0x41d8c0 flags | reset→-1; records 1 (idx5) / 0 (idx6) |
| letterbox frame (scale 0.5) | world fills centred sub-rect `{2,1,4,2}`, border stays clear; scale 1.0 fills whole frame |
