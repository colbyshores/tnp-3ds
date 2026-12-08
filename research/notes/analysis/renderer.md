# Software renderer — `tnp.exe` (Vampire engine)

**Date:** 2026-11-30
**Target:** `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`, ImageBase `0x400000`).
**Workspace:** `~/tools/ws/tnp_snapshot_v1` (read-only snapshot of `~/tools/ws/tnp_analysis`, Ghidra 12.1.4,
retrokit 0.2.1, 4104 functions). Inspection only — `retrokit show` / `decomp/tnp_decompiled.c`,
`functions.csv`, `calls.txt`, `strings.txt`, `data_symbols.txt`. No `retrokit analyze` / `names` /
`reexport` was run, and nothing in this pass was applied to the live workspace.
**Evidence standard:** PROJECT-SPEC §0.4. `V` = anchored by an embedded log/assert string that names the
function (including asserts shared within a sibling family, provided the body independently pins the
identity); `G` = derived from call-graph, control flow, and arithmetic.
**Companion:** `analysis/map-geometry.md` (VBM load, face/plane/node runtime layout, lightmap build,
dimmers), `types/texture.md` (surface-cache records, `MungeTexture` field use), `types/vbm.md`
(on-disk container + runtime sizes), `analysis/loader-validation.md` (header/face validation),
`names/renderer.csv` (name proposals).
**Names are proposals only.**

---

## 0. Headline findings

1. **Lighting is baked into the surface cache, not applied per pixel.** `MungeTexture` composites the
   face's decoded lightmap into a per-texel *colormap row offset* and blits the texture through the
   colormap into `face->mipCache[mip]`. The main span drawer `FUN_0049d410` is therefore a **pure affine
   byte copy** with no per-pixel colormap or light lookup (§8). This is the single most load-bearing
   structural fact in the subsystem: it explains the `0x10000000 << mip` dirty-bit protocol, the
   `surfcache` zone, and why every light-style change costs a full re-munge.
2. **There is a real 16-bit Z-buffer in the software path.** `DAT_006b8448` is the Z base,
   `DAT_006b840c` is the per-row Z pointer array (parallel to the colour row table `DAT_00691560`), and
   `FUN_0048d670` / `FUN_0048d6c0` are Z-tested span fills. The Z buffer is cleared per frame from
   `FUN_00486670` under `_DAT_006b5c8c != 0` (§10).
3. **The renderer is dual-path behind one flag.** `DAT_00692720 == 0` means software; non-zero means the
   Direct3D path. The same face pipeline runs up to span generation, then `FUN_0048d890` branches to
   `FUN_0048db90` (D3D submit) instead of `FUN_00499780` (software span draw) (§3, §6).
4. **The software rasterizer depends on x87 FPU control-word state.** `FUN_0047e360` (frame begin) sets
   the FPU to **24-bit precision + round-chop** (`0x20300` under mask `0x30300`); `FUN_0047e380` (frame
   end) restores **64-bit precision + round-nearest** — it pushes `0`, which is `PC=11`/`RC=00`
   (CW `0x037F`), **not** 53-bit, and it does **not** preserve whatever control word was in effect
   before. This is the classic Quake `_control87(_PC_24, _MCW_PC)` /
   `_RC_CHOP` trick to make float→fixed conversion cheap. **Scope is narrower than "the whole render
   pass"**: the bracket is `0x486a85`→`0x486aaf` inside `FUN_00486670` (single `ret`), i.e. BSP →
   entities → sprites → translucent → overlay only. View setup, buffer/Z allocation, clears and the
   visible-set build all run at default 64-bit. It is a hard portability constraint (§13).
   Corrected per `verification/renderer-audit.md`.
5. **The subsystem's module boundaries are recoverable from embedded `__FILE__` strings.** `Vampire.c`
   owns the frame loop, `Vp_main.c` owns the view/overlay layer, `Vp_rend.c` owns the rasterizer,
   `dr_draw.c` owns the 2-D drawer, `ovl_man.c` owns overlays (§1).
6. **The broad inventory's address buckets mis-assign this subsystem in three places.** The
   `0x499–0x49e` cluster is *not* pcode opcode handlers — it is the span-drawer family. The
   `0x401–0x414` "CRT" low block contains video/renderer-object code. **Corrected:** `FUN_00403920`
   and `FUN_00403bb0`–`FUN_00403e80` only **read** the renderer-selection flag; the sole stores are
   `0x4a4213` (writes 0) and `0x4a4361` (writes 1), both inside `FUN_004a4310`, so the D3D path is
   conditionally live rather than unconditionally dead. And `FUN_004878f0` is not the
   frame loop — it is a 49-case effect dispatcher (§11). Subsystem membership must be decided per
   function, not by address range.

---

## 1. Module map

Recovered from `__FILE__`-style strings in `.rdata` and the functions that reference them
(`strings.txt` lines 826, 1292, 2179, 2320, 2327):

| string | address | referencing function(s) | interpretation |
| --- | --- | --- | --- |
| `Vampire.c` | `0x519f04` | `FUN_00480a10` (frame loop) | game/host module |
| `Vp_main.c` | `0x51a9b4` | `FUN_00487050` (player/water overlay) | view/overlay module |
| `Vp_rend.c` | `0x51ab80` | `FUN_00493560` (sprite model draw) | renderer module |
| `dr_draw.c` | `0x4f0734` | `FUN_00438ca0`, `FUN_00438d20`, `DR_DrawFont`, `FUN_004394d0`, `FUN_00439ac0` | 2-D drawer module |
| `ovl_man.c` | `0x5150ac` | `FUN_0044cba0`, `FUN_0044d030`, `FUN_0044d540` | overlay module |
| `Res_man.c` | — | `RES_*` cluster | resource manager (already documented) |

`FUN_00439c00(file, line, …)` is the resource-lookup helper that takes a `__FILE__`/`__LINE__` pair; it
is what pins these strings to their module. The renderer cluster (`0x483000`–`0x4a1200`) is therefore
`Vp_rend.c` plus an adjacent `Vp_main.c` slice (`0x486670`–`0x4874f0`), and the frame loop at
`0x480a10` is `Vampire.c`. Confidence: `V` for the five module attributions, `G` for the range
boundaries.

**Renderer-region function count:** 62 functions in `0x4860c0`–`0x493f00` plus 12 in
`0x483000`–`0x483ac0` (BSP traversal) plus 15 in `0x499000`–`0x49d9b0` (span drawers) plus 11 in
`0x49d9b0`–`0x4a1240` (span drawers + surface cache) ≈ **100 functions** in the render path proper.

---

## 2. Frame loop — `FUN_00480a10` (`Vampire.c`, 1260 B, 1 caller)

Called once per iteration from `WinMain` (`0x47f7f?`, inside the timed main loop). Confidence `G`.
`FUN_004493d0("…")` calls are profile markers and `FUN_0047eca0(zone, enter)` are named timing buckets;
they are kept inline below because they reveal the intended phase names.

```
  demo/time bookkeeping (DAT_006bc684 = frametime, DAT_006bc64c = total time)
  FUN_00449830()                     demo record/playback
  FUN_004493d0("DemoCmds")
  FUN_00419f80()                     tic / client tick pump
  if (DAT_00691458 == 0) { thunk_FUN_004a4d30(); FUN_0047e8e0(); }   ; not-minimized work
  FUN_004493d0("Input")
  FUN_00419f80(); FUN_0047c510()     input pump
  FUN_004493d0("CL_Update")          FUN_00419d30()  client state update
  FUN_004493d0("SV_Update")          FUN_00478de0()  server frame
                                     + HUD/menu: FUN_0044d930, FUN_00402b80, FUN_0047a0c0
  [D3D-only early frame: FUN_0042c9d0 / FUN_004852b0 / FUN_00414ff0(1)]
  FUN_0047e630()  FUN_004848e0()     VID service
  FUN_004493d0("Before Render")
  FUN_00476390()                     (zone 6)
  FUN_0048bd30()                     FX_DrawParticleThinkers (3226 B; HUD name was wrong)
  FUN_00416600()                     (zone 3)

  DAT_006b61cc = 0   faces visited      DAT_006b61d4 = 0  faces drawn
  DAT_006b73bc = 0   spans drawn        DAT_006bc60c = 0  MungeTexture calls
  if (FUN_00414ff0(0)) FUN_00486670()  *** R_RenderFrame ***   (zone 0)

  FUN_00449d00()
  if (_DAT_006914bc != 0)
      printf("%2.2f fps %u/%u/%u  S: %3u L: %3d\n",
             1/frametime, DAT_006b61cc, DAT_006b61d4, DAT_006b73bc,
             DAT_006bc60c, DAT_006b5cac)
  FUN_004493d0("Before Blit")
  FUN_00415c70()                     animated-frame ticker
  thunk_FUN_004a47a0()               *** present / page flip ***
     + console overlay: FUN_0044d030 / FUN_0042f320 / FUN_0042f720
  FUN_0042f110(); thunk_FUN_004a2380()   (alternate present path)
  FUN_004493d0("AfterBlit")
  FUN_0047c510()
```

The stat line decodes as: **fps**, `facesVisited/facesDrawn/spansDrawn`, `S:` = surface munges this
frame (`DAT_006bc60c`, incremented at the top of `MungeTexture`), `L:` = `DAT_006b5cac` =
`renderHeight * renderWidth` (total renderable pixels, set by `FUN_004990a0`) masked to 9 decimal
digits. Confidence `G` for every field except `L:`, which is `G` but the *displayed* value is a masked
pixel count rather than a light count — the format string's `L:` label is misleading.

---

## 3. Renderer selection and the FPU control word

`DAT_00692720` is the single selector: **0 = software rasterizer, non-zero = Direct3D**. It is written by
`FUN_00403bb0`, `FUN_00403c00`, `FUN_00403e10`, `FUN_00403e80` (the renderer-object lifecycle around
`DAT_00524620`), and read in ~15 render functions. The Direct3D 2.x error-string table at
`0x4eb65c`–`0x4ec2xx` (`D3DERR_SCENE_BEGIN_FAILED`, `D3DERR_TEXTURE_LOCK_FAILED`,
`D3DERR_EXECUTE_LOCK_FAILED`, `D3DERR_LIGHT_SET_FAILED`, …) plus the `D3D ` marker at `0x4eb65c` dates
the 3-D path to **Direct3D 2.x retained mode** (execute buffers, materials, lights — not Direct3D 7+
fixed-function device objects). Confidence `V` for the Direct3D identification (the error strings are
verbatim from the DX2 SDK), `G` for the flag semantics.

The branch point is `FUN_0048d890`:

```
FUN_00499120();                       reset span cursor
(*(code *)PTR_FUN_0051aac0)();         edge walk -> span list
if (DAT_00692720 == 0) FUN_00499780(); software: draw the span list
else if (spans changed || forced) FUN_0048db90(face, …); D3D: submit geometry
```

**FPU control word.** `FUN_004b0290(mask, value)` is a `_control87` wrapper: it reads the current word
via `FUN_004b0320`, applies `value & mask | ~mask & old`, and writes it back with `FUN_004b03c0`. The two
frame wrappers are:

| function | call | meaning |
| --- | --- | --- |
| `FUN_0047e360` (frame begin, software only) | `FUN_004b0290(0x20300, 0x300)` | set `_MCW_PC` = `_PC_24` (**`0x20000`**) and `_MCW_RC` = `_RC_CHOP` (**`0x300`**) — an earlier draft had these two constants swapped |
| `FUN_0047e380` (frame end) | `FUN_004b0290(0, 0x300)` | restore `_PC_53` + `_RC_NEAR` |

The mask `0x30300` is exactly `_MCW_PC | _MCW_RC`. This is the Quake idiom that lets the rasterizer use
`(int)` casts instead of `__ftol`: with chop rounding and 24-bit mantissa, float→int is a single
`fistp`. Confidence `G` (arithmetic + bit values), high.

Consequence: **the rasterizer's output is FPU-mode dependent.** Every float→int conversion inside
`FUN_0049d410` and friends (there are ~20 `ROUND()` sites that Ghidra renders as `(int)ROUND(...)`)
behaves differently under 53-bit/nearest. Any port must either reproduce 24-bit chop semantics or
re-derive the fixed-point setup. See §13.

---

## 4. Video modes, buffers, and the row-pointer tables

`VID_EnumModes` @ `0x443fc0` filters the mode list into `DAT_006c0e68` (count) and emits
`VID_SETMODE %d`. `FUN_0047e660` = **`VID_SetMode(mode)`** (`G`):

```
if (mode >= DAT_006c0e68) error "mode %d not available\n"
DAT_00691460 = 1
if (!FUN_004a45a0(mode, …)) error "Unable to switch to mode %d\n"   ; actual mode switch
FUN_004a4820(&DAT_006bc608, &DAT_006bc600)                          ; out: stride, height
MM_Free(DAT_006bc5f8)
DAT_006bc5f8 = MM_Malloc(DAT_006bc600 * 4, "vid_ScreenOffset")       ; row-offset table, zeroed
FUN_0042ca10(); FUN_0041c940(stride, height); FUN_004420b0(stride, height)
```

Buffer geometry globals:

| global | meaning |
| --- | --- |
| `DAT_006bc5f8` | per-row **byte offset** of each framebuffer row (allocated `"vid_ScreenOffset"`, `DAT_006bc600` entries) |
| `DAT_006bc600` | framebuffer **height** (rows) |
| `DAT_006bc608` | framebuffer **stride** (bytes/row) |
| `DAT_006b8320` | render **width** (the sub-rectangle actually drawn) |
| `DAT_006b82b4` | render **height** |
| `DAT_00691560` | per-row **colour** row-pointer table for the render rectangle |
| `DAT_006b840c` | per-row **Z** row-pointer table (16-bit entries) |
| `DAT_006b8448` | Z-buffer base (width × height × 2 bytes) |

`FUN_00486670` rebuilds `DAT_00691560` by centring the render rectangle in the framebuffer:

```
iVar4 = DAT_006bc608 - DAT_006b8320                       ; stride - width
iVar5 = ((DAT_006bc600 - DAT_006b82b4) / 2) << 2         ; vertical centre, as dword index
for row in 0..DAT_006b82b4:
    DAT_00691560[row] = DAT_006bc5f8[iVar5 + row] + iVar4 / 2
```

So the render target is a letterboxed/pillarboxed sub-rectangle of the primary surface, and the
`/2` gives horizontal centring. Confidence `G`.

**Page flipping.** `thunk_FUN_004a47a0` (= `FUN_004a47a0`) is the present call:

```
if (DAT_00692720 == 0) DAT_0051b834 = 1; else DAT_0051b834 = DAT_0051b830;
FUN_00403d80();
```

`DAT_0051b830` is the D3D back-buffer index and `DAT_0051b834` the "next target" index; `FUN_00403d80`
performs the flip or blit through the renderer object at `DAT_00524620`. `FUN_004a4200` registers
`d3d_blit2d` and `d3d_blit2dauto` as renderer vtable entries, i.e. the 2-D blit is itself polymorphic
between a hardware blitter and a software fallback. Confidence `G`.

**Screenshot.** `FUN_0043e280` = `M_ScreenShot` (`V`, string `"M_ScreenShot: Couldn't create a PCX"`):
it allocates `height*stride*2 + 1000` under tag `"screenshot"`, writes a 12-byte PCX header plus a
768-byte palette, and branches on `DAT_00692720` — software reads the palette-indexed surface directly
through `DAT_006bc5f8`, D3D reads RGB and quantises. It is the only place the framebuffer is read back
in full.

---

## 5. View setup and BSP traversal

`FUN_00484640` (661 B, 5 callers) = **`R_SetupView`** (`G`). It derives the projection constants from the
current buffer size:

| global | expression | meaning |
| --- | --- | --- |
| `DAT_006b6228` | `stride * 0.5` | screen centre X |
| `DAT_006b61f4` | `height * 0.5` | screen centre Y |
| `DAT_006b61e4` | `centreX - 0.5` | rasteriser X origin |
| `DAT_006b61f0` | `stride * 0.5` | X scale |
| `DAT_006b73c8` | `height * 0.5` | Y scale |
| `_DAT_006b8080` | `(height / stride) * 1.3333334` | **4:3 pixel-aspect correction** |
| `DAT_006b82a8` | `rand / _DAT_006bc538` | per-frame view jitter |
| `DAT_006b8388` | `DAT_006b82a8 * _DAT_006b8080` | jitter × aspect |

The explicit `1.3333334` is a pixel-aspect fix: the engine renders a non-4:3 buffer and rescales to
correct for non-square pixels. Confidence `G`.

`FUN_00486670` builds the view basis in `R_BeginWorldFrame` (`0x4856b0`): the camera **eye** is
`DAT_006b8090..98`, and the normalized **forward** vector is `DAT_006b8270..78` (built from the basis
row at `DAT_0051a380`; `FUN_0043e720` is `VectorNormalize`). The six frustum planes land at
`DAT_006b8128`. (Corrected 2026-12-03: an earlier draft mislabeled `0x6b8270` as the eye.)

BSP traversal is `FUN_00483230` → `FUN_00483000` (recursive, `0x483000`–`0x483ac0`):

```
node = BSPnodes + n * 0x5c
if (FUN_00482ee0(n, &pvs) == 0) return          ; PVS / portal reject
plane = VBMplanes + node->planeNum
if (plane->type & 8) front-then-back else back-then-front
for each of the node's two face lists:
    if (count > 2) for each face: FUN_0048d740(face, …)   ; emit
if (*stopFlag) return                            ; abort the whole traversal
```

Node layout confirmed against `types/vbm.md` + `map-geometry.md`: `+0x00` posChild, `+0x02` negChild,
`+0x04` planeNum, `+0x06` subtree face count, `+0x08/+0x0a` front first/num, `+0x0c/+0x0e` back
first/num. Face records are `BSPfaces + idx * 0x88` (136 B). The `stopFlag` is set by `FUN_0048d890`
when the per-frame face cap (`_DAT_006b842c`) or the span budget (`DAT_006b5cac < 1`) is hit — i.e.
**the renderer can truncate the world to hold a frame rate**. Confidence `G`.

`FUN_00486b90` (1213 B, 1 caller) builds the per-frame visible-set / PVS state before traversal;
`FUN_0047e360` is the FPU-mode frame-begin from §3.

---

## 6. Face pipeline, end to end

```
FUN_00486670   R_RenderFrame
 ├─ frame counter DAT_006bc5d0++
 ├─ light-style animation loop -> VP_DimmerSetIntensity (0x4a11f0)   [§8]
 ├─ FUN_0047e360  FPU -> 24-bit / chop
 ├─ rebuild DAT_00691560 row table; clear framebuffer if no new view
 ├─ FUN_0043e720  view matrix; FUN_00484640 view constants
 ├─ FUN_004990a0  init span + Z lists
 ├─ clear Z buffer (DAT_006b8448) when _DAT_006b5c8c != 0
 ├─ FUN_00486b90  visible-set build
 ├─ FUN_00483230  *** BSP traversal -> FUN_0048d740 per face ***
 ├─ FUN_00486ac0  R_DrawEntities (512 actor slots, stride 0xb0)
 ├─ FUN_0048ca50  sprite / beam pass
 ├─ FUN_00493970  *** translucent sort + draw ***
 ├─ FUN_00487050  player / underwater overlay (Vp_main.c)
 └─ FUN_0047e380  FPU -> 53-bit / nearest

FUN_0048d740   R_EmitFace(face)                       [dispatcher, chooses the rasteriser]
  flags = face->flags (+0x04)
  if (flags & 0x11000) return                         ; skip
  if (_DAT_006b828c == 0 && !(flags & 0x10)) {
      if (flags & 0x80006) {                          ; translucent classes
          if (DAT_006b61d8 > 0xff) warn "Warning:  MAX_TRANSLUCENT_FACES exceeded.\n"
          DAT_006b73e0[DAT_006b61d8] = face; DAT_006b7820[DAT_006b61d8] = dist
          DAT_006b61d8++; return                      ; deferred to FUN_00493970
      }
      if      (flags & 0x40000) DAT_006b5ca4 = FUN_0049f1c0   ; no-lightmap
      else if (flags & 0x100 && !DAT_006b7e49) DAT_006b5ca4 = FUN_0049dba0
      else if (flags & 0x001 && !DAT_006b7e49) DAT_006b5ca4 = FUN_004a01b0
      else                                      DAT_006b5ca4 = FUN_0049d410  ; default opaque
  } else {
      DAT_006b5ca4 = FUN_0049ea40                     ; full-screen light / cshift
      face->flags &= ~0x10
  }
  FUN_0048d890(face, …)

FUN_0048d890   R_DrawFace(face, …)
  if (face->vertexCount (+0x24) > 61) return
  if (face->textureId   (+0x38) == -1) return
  DAT_006b61cc++                                      ; faces visited
  DAT_006b5ca8 = face                                 ; "current face" (see types/texture.md)
  if (!forced && FUN_0048f460(face, &dist) == 0) return   ; frustum reject (6 planes @ DAT_006b8128)
  poly = FUN_0048f250(face, …)                       ; transform to screen space
  if (!poly) return
  if (!forced && FUN_0048fe80(poly)) return          ; bbox reject
  DAT_006b61d4++                                      ; faces drawn
  if (_DAT_006b842c <= DAT_006b61d4) { *stop = 1; return }   ; face cap
  FUN_0048ff60(poly)                                  ; edge setup
  ; ---- mip selection ----
  size = _DAT_006b620c   (or _DAT_006b7e2c if flags & 0x4000)
  if (DAT_00692720) size *= 2
  mip = 3 if size*4   < _DAT_00691590
      = 2 if size*2   <= _DAT_00691590
      = 1 if size     <= _DAT_00691590  else 0
  DAT_006afc38 = mip
  scale = 0x10 >> mip                                 ; 16.16 step
  DAT_006b5d4c = face->width  (+0x3a) * scale
  _DAT_006b5d50 = face->height (+0x3c) * scale
  DAT_006afc3c = (width  - 1) * scale * 0x10000 - 0x10000   ; U clamp max
  DAT_006afc44 = (height - 1) * scale * 0x10000 - 0x10000   ; V clamp max
  DAT_006afc34 = FUN_00484ab0(texid, bit3(flags))     ; surface lookup
  FUN_00484af0(texid, bit3(flags))                    ; ensure resident (may munge)
  FUN_00499120(); (*(code*)PTR_FUN_0051aac0)()        ; edge walk -> span list
  software: FUN_00499780()      D3D: FUN_0048db90(face, …)
  if (DAT_006b5cac < 1) *stop = 1                     ; span budget exhausted
  ; nearest-face bookkeeping -> (&DAT_006d4ca0)[i*0x4c]

FUN_00499780   R_PolysetDrawSpans()
  flags = DAT_006b5ca8->flags
  if (!(flags & 0x40000)) {                            ; has lightmap
      if (mipCache[mip] == 0 || (flags & (0x10000000 << mip)))
          if ((flags & 0x2000 && _DAT_006bc54c == 0) ||
              (!(flags & 0x2000) && _DAT_006b828c == 0))
              MungeTexture(DAT_006b5ca8)               ; *** bake ***
  } else if (flags & 8) FUN_004860c0(face->textureId)  ; liquid
  DAT_006b5cb0 = face->mipCache[mip]                   ; baked surface
  FUN_00490160()                                       ; affine S/T basis
  if (liquid && DAT_006b7e58[texid]) { UV jitter; DAT_006afc34 = FUN_00484ab0(texid, 1) }
  for (span in spanList) (*DAT_006b5ca4)(span.u0, span.v0, span.y)
```

Confidence `G` throughout; `MungeTexture` and `VP_InsertSpan` are `V`.

The affine transform block written by `FUN_00490160` (`R_SetupFaceTransform`, `G`) is the S/T basis:

| global | role |
| --- | --- |
| `DAT_006b5d00`, `DAT_006b5d04` | dU/dx, dV/dx |
| `DAT_006b5d08`, `DAT_006b5d0c` | dU/dz, dV/dz |
| `DAT_006b5d10`, `DAT_006b5d14` | dU/dy, dV/dy |
| `DAT_006b5d18`, `DAT_006b5d1c`, `DAT_006b5d20` | U/V/w constants |
| `DAT_006b5d24`, `DAT_006b5d28` | UV scroll offsets (animated textures, liquid jitter) |
| `DAT_006b5d3c`, `DAT_006b5d40`, `DAT_006b5d44` | per-16-pixel w/U/V deltas |
| `DAT_006b5d34`, `DAT_006b5d38` | screen-projected (sky) mode: random seed, distance × ±65536 |

`face+0x20` is the S texture-system vector and `face+0x34` the T vector (matches `types/vbm.md`).
`_DAT_006b7e54` / `_DAT_006b8224` are the screen X/Y scale factors. When `flags & 1` (or `0x100`) and
`DAT_006b7e49 != 0`, U/V gradients are zeroed and the face is **screen-projected** — the sky/screen
surface style. Confidence `G`.

---

## 7. Span pipeline and the rasteriser family

Three stages: **edge walk → span list → per-span draw**.

* `FUN_00499120` — reset the span cursor: `DAT_006b5d48 = &DAT_006afc60`.
* `PTR_FUN_0051aac0` — the edge-walk callback. Set to `VP_InsertSpan` by `FUN_0048d830` and
  `FUN_00493970`; the D3D build installs a different sink here.
* `VP_InsertSpan` @ `0x499430` (`V`, string `"VP_InsertSpan: Invalid span (%d, %d)\n"`) — appends
  3-dword spans `{u_fp >> 16, v_fp >> 16, y}` from the edge-walk output at `DAT_00691998` (pairs of
  16.16 fixed-point U/V). Bounds-checked against `DAT_006b82b4` (height) and against the fixed span
  arena (`(int*)0x6b5c5f` limit).
* `FUN_004990a0` — per-frame span/Z init. Per row `i`: a 0x60-dword (384 B) record at
  `DAT_00691e8c + i*0x180` seeded with `{zmin = -0x7fffffff, -1, zmax = width, 0x7fffffff}`, a row-width
  entry at `DAT_00691c30 + i*4`, and a next-row pointer at `DAT_00691f58 + i*4`. Sets
  `DAT_006b5cac = DAT_006b82b4 * DAT_006b8320` (the span/pixel budget).
* `FUN_00499700(y0, y1, row, rowEnd)` — Z-range early-out test over a row range.
* `FUN_00499780` — the span loop from §6.

**The five per-face rasterisers** selected into `DAT_006b5ca4`:

| address | size | role (inferred) |
| --- | --- | --- |
| `FUN_0049d410` | 1428 | default opaque affine copy — **the main inner loop** |
| `FUN_0049dba0` | 599 | variant for `flags & 0x100` (screen/sky-class) |
| `FUN_004a01b0` | 588 | variant for `flags & 0x001` |
| `FUN_0049f1c0` | 649 | no-lightmap (`flags & 0x40000`) faces |
| `FUN_0049ea40` | 204 | full-screen light / cshift (`_DAT_006b828c != 0` or `flags & 0x10`) |

`FUN_0049d410` is worth describing precisely because it settles the lighting question. Per span it:

1. Computes `w = DAT_006b5d04*y + DAT_006b5d00*x + DAT_006b5d18` and the matching U/V numerators.
2. Clamps `U = round(U * 65536/w) + DAT_006b5d24` into `[0, DAT_006afc3c]` and likewise V into
   `[0, DAT_006afc44]` — the mip-aware texture clamps from §6.
3. Unrolls **16 pixels at a time**, stepping U/V in 16.16 and indexing the baked surface at
   `DAT_006b5cb0` with row stride `DAT_006b5d4c`, writing 4 dwords (16 bytes) to the framebuffer row
   `DAT_00691560[y] + x`.
4. Handles the <16 tail with a per-pixel loop.
5. Calls `FUN_004a03fd(x0, x1, y)` to update the Z buffer for the span.

**There is no colormap lookup and no lightmap read in this loop.** The bytes copied out of
`DAT_006b5cb0` are already final palette indices. Confidence `G`, high.

**The `0x499–0x49e` cluster** (`FUN_00499ba0`, `0x49a1c0`, `0x49a800`, `0x49ab50`, `0x49aed0`,
`0x49b250`, `0x49b870`, `0x49beb0`, `0x49c4f0`, `0x49c7e0`, `0x49cb50`, `0x49ce90`, `0x49d410`,
`0x49de00`, `0x49e420`, `0x49eb10`, `0x49f450`, `0x49f750`, `0x49fa50`) — 15–19 functions of 500–1600 B
each, all with **zero direct callers** and exactly one outgoing call — are a function-pointer table of
sibling rasterisers (scaled/translucent/Z-tested variants). The subsystem inventory classified this range
as pcode opcode handlers; that is refuted by the fact that `FUN_0049d410` is installed into
`DAT_006b5ca4` by `FUN_0048d740` and by the shared framebuffer/Z globals. Confidence `G`.

**Flat and blended span fills** (used by the Z-tested paths):

* `FUN_0048d670(x0, x1, y, z)` — fill with a flat colour where `z < zbuf`: reads the colour index from
  `FUN_0048cfc0()`, writes `*puVar3 = (char)uVar1; *puVar4 = z;`.
* `FUN_0048d6c0(x0, x1, y, z)` — **translucent blend** where `z < zbuf`:
  `*pbVar2 = transtbl[src * 256 + *pbVar2]` where `transtbl` = `DAT_006b7e50` and `src =
  FUN_0048cfc0() & 0xff`. This is the `transtbl.lmp` consumer (loaded per `map-geometry.md` §8.3 by
  `FUN_00470090("transtbl.lmp", &DAT_006b7e50)`). Confidence `G`.

**`FUN_0048cfc0` = surface-style colour selector** (`G`). It reads a style record at `DAT_006b5ca8`-adjacent
`DAT_0069157c`: `+0x18` base palette index, `+0x1c` float threshold, `+0x28` **style byte**. A switch over
the style byte returns either the base index or a **jittered index**
`(&DAT_0051a9c0)[style_row*0x10 + ((rand & 0xff) >> 4)]` — a 512-byte noise table at `0x51a9c0` (note:
immediately before the `Vp_main.c` string at `0x51a9b4`… actually immediately *after* `0x51a9b4`; the table
is `0x51a9c0`–`0x51abc0`). Styles `0xd, 0xf, 0x11, 0x1b, 0x1e, 0x21, 0x29, 0x2a, 0x2c` use a 4-bit
quantised random index; `0x17`, `0x2e`, `0x31` use a full random index; `0x24` and several others fall
through to the base colour. This is the **animated/flaming/flickering surface colour** mechanism (lava,
fire, force-fields). Confidence `G`; the exact style enum is an open question (§14).

---

## 8. Lighting — hand-off and the bake model

Per PROJECT-SPEC §0.4 and the tracker, lightmap *decoding* and the *dimmer* table are owned by
`analysis/map-geometry.md` §8 and are **not re-derived here**. What this pass adds is the renderer-side
consumption contract:

**Two independent channels reach the rasteriser.**

1. **Per-face lightmaps** (`face+0x54`, `ushort *`). Decoded in `MungeTexture`: `puVar5[0]` is a header
   size, `puVar5[height]` is the end offset, and the payload between them is **RLE** — a byte with bit7
   clear is one literal sample, a byte with bit7 set is followed by a run-length count
   (`map-geometry.md` §8 documents the producer; the RLE form is confirmed here on the consumer side).
2. **Dimmers / light styles.** `VP_DimmerSetIntensity` @ `0x4a11f0` (`V`). **The anchor is the pcode
   registration site, not the assert string.** `PC_RegisterCorePrims` registers `PC_Prim_dimmerSetIntensity`
   (`0x454040`), whose body passes an **int index** (`*param_2`) straight to this function, and
   `R_RenderFrame` calls it for the light-style animation loop — so this is the live setter. The string
   `"VP_DimmerSetIntensity:  Invalid dimmer #%d\n"` is shared across the dimmer family and is *not* the
   anchor; an earlier ruling here wrongly put the clean name on `0x4a1260` because that one takes a
   `byte *` name, but `0x4a1260` and `0x4a1360` have **zero callers and zero references** and are dead
   (`verification/coordinator-review.md` 2). The live getter is `0x4a1320`, registered as
   `PC_Prim_dimmerGetIntensity` (`0x454090`):
   ```
   rec = DAT_006b5db0 + dimmer * 0x30          ; rec[0]=faceStart, rec[1]=faceCount, rec[10]=intensity
   rec[10] = value
   for (i in rec[0] .. rec[0]+rec[1]):
       *(uint*)(DAT_006b5d58[i] + 4) |= 0xf0000000      ; dirty all four mip bits
   ```
   `DAT_006b5dcc` = dimmer count, `DAT_006b5d58` = the `VbmFace*` index array.

**The animation driver is in the frame function, not the loader.** `FUN_00486670` walks a table of
light-style records at `DAT_006b80a4`, stride 6 floats, each `{value, rate, target, …}` with a NaN
sentinel meaning "unused". Each record is integrated (`value += rate * frametime`, clamped to `[0,1]`,
rate negated at the bounds — a **ping-pong/spline style**), then `FUN_004a11f0(styleIndex, value)` is
called. A second table at `DAT_006bc4c4` (stride 6, count bounded by `0x6bc53c`) handles one-shot
fading styles with a countdown at `+1`. Two special-cased slots (`DAT_006b82c0`, `DAT_006b8340`)
implement **random flicker**: `FUN_004aed40()` (the MSVC LCG) feeds a value like
`1.0 - (rand & 0xff) * -0.00390625` and `0.4 - (rand & 0xff) * -0.0013020834` with 0.1 s / 0.125 s
periods — i.e. torch/candle flicker. Confidence `G`.

**The dirty-bit protocol, resolved.** `0x10000000 << mip` in `face->flags` means "mip `mip` is stale".
`VP_DimmerSetIntensity` sets all four with `|= 0xf0000000`; `MungeTexture` clears exactly one with
`&= ~(0x10000000 << mip)`; `FUN_00499780` tests `flags & (0x10000000 << mip)` and re-munges lazily, one
mip at a time, only when that mip is actually drawn. So a light change dirties everything but only pays
for what is visible. This confirms and sharpens the note in `types/texture.md`.

**The bake itself** — `MungeTexture` @ `0x4a05e0` (`V`), 1076 B:

```
DAT_006bc60c++                                        ; "S:" stat
face->flags &= ~(0x10000000 << mip)                  ; clear this mip's dirty bit
DAT_006afc00 = 0x10 >> mip                           ; 16.16 texel step
_DAT_006992e4 = 4 - mip
DAT_006b5d4c = (0x10>>mip) * face->width  (+0x3a)    ; munged width
_DAT_006b5d50 = (0x10>>mip) * face->height (+0x3c)
if (face->mipCache[mip] == 0)
    MM_TagMallocFromZone(DAT_006920c8, w*h, 0xd, &face->mipCache[mip], "surfcache")
DAT_006afc14 = face->mipCache[mip]
; --- 1. RLE-decode the lightmap into DAT_006b5d7c (int per texel) ---
; --- 2. if face->+0x68 (jitter count) > 0: add (rand & 0xff) to every texel, that many passes ---
; --- 3. if face->+0x74 (changed stamp) && face->+0x78 != DAT_006bc5d0: FUN_004a0d50(face); clear +0x74 ---
; --- 4. clamp and convert to colormap row offsets ---
for each texel v:
    if (v < 0x100) v = max(v, DAT_006b61d0)          ; DAT_006b61d0 = minimum light level
    else           v = 0xff
    v = ((0xff - v) & 0x3ffffff) >> 2) << 8          ; *** colormap row offset, 64 levels x 256 ***
; --- 5. delta-transform along the row: [i] -= [i - width] ---
; --- 6. build the staging atlas at &DAT_00699300 (texture rows + wrapped duplicate rows) ---
;     animated textures (texrec flags & 1 / & 2) get +0x20 extra rows and a scroll offset
; --- 7. for each source row: (*PTR_FUN_0051b4e8[mip])(height - 1) ---
```

Step 4 is the answer to "where does lighting become colour": a lightmap sample becomes a **colormap row
offset** `(255 - light) >> 2 << 8`, i.e. 64 brightness levels at 256 bytes each — the standard Quake
`colormap.lmp` geometry, confirming `map-geometry.md`'s finding that `colormap.lmp` is consumed
renderer-side in `R_InitMaterials`. Step 5's row-delta transform is a stride optimisation for the
per-mip blit routines in step 7. Step 7's `PTR_FUN_0051b4e8[mip]` is the per-mip blit table already
recorded in `types/texture.md`.

> **Corrected — this is NOT the only place the colormap is dereferenced.** `VP_RenderSpriteQuad`
> computes a per-object colormap row at `0x6b7364` (`0x4916cf`, sine/random), and **seven live sibling
> drawers read `colormap[row + texel]` per pixel**, Z-tested (`0x499fa2`/`0x499fac`). The baked
> surface-cache path applies to **world faces only**; a port must keep the 64×256 colormap table live
> for sprites. See `verification/renderer-audit.md`.

`face+0x68` (jitter count) is a **per-face random light jitter** applied at munge time — combined with
the dimmer flicker from §8 this gives animated firelight without any per-pixel cost. `face+0x74/+0x78`
are a change stamp compared against the frame counter `DAT_006bc5d0`. Confidence `G`.

**Two suppression globals** gate the whole bake: `_DAT_006b828c` (a global full-brightness / cshift value
— when non-zero, faces take the `FUN_0049ea40` full-screen path and munge is skipped) and
`_DAT_006bc54c` (the same role for `flags & 0x2000` faces). `DAT_006b61d0` is the minimum-light clamp,
which is what makes "fullbright" textures work. Confidence `G`.

---

## 9. Surface cache and texture animation

* Zone: `DAT_006920c8`, tag `0xd`, allocation label `"surfcache"`. Created by `VP_InitSurfaceCache`
  @ `0x4a0570` (already named). Purged by `FUN_004a05c0(0,0)` — see `names/map.csv` `VP_FreeLevel`.
* `FUN_00484ab0(texid, variant)` = surface lookup, `FUN_00484af0(texid, variant)` = ensure-resident.
  `variant` is `bit3(face->flags)` for normal faces and hard-coded `1` for animated/liquid faces — i.e.
  **variant 1 is the animated duplicate** of a texture.
* `FUN_004860c0(texid)` = `InitClampTextures`-adjacent liquid warm-up (401 B, 10 callees), called from
  `FUN_00499780` for `flags & 0x40000 && flags & 8` faces and from `FUN_00486480`.
* `FUN_00486570` = `VP_PolyChangeTexture` (already named) — swaps a running texture and dirties faces.
* Texture record base `DAT_006b61c8`, stride `0x20`, indexed by `face->textureId`. `+0x00` flags:
  **bit0 = scroll U**, **bit1 = scroll V**. `DAT_006afc40` / `DAT_006b5c60` are the U and V wrap moduli
  for the scroll offsets (`local_24 = rand % DAT_006afc40`, `local_28 = rand % DAT_006b5c60`).
* `DAT_006b7e58[texid]` = per-texture liquid/scroll enable, tested in `FUN_00499780` and `FUN_0048db90`.
* `DAT_006b6240` = a 256-entry byte table indexed by a clamped float (`FUN_0048db50`), used by the D3D
  path — probably a light→alpha or light→fog LUT. Confidence: low, open question.
* Staging buffer `&DAT_00699300`, size `_DAT_006afc24`, end `DAT_006992e8`. `MungeTexture` errors with
  `"MungeTexture:  Invalid texture size (%d, %d)\n"` if `w*(w+h) > 0x16900`.

Confidence `G` for all of the above except the `DAT_006b6240` guess.

---

## 10. Translucency and the Z buffer

`FUN_0048d740` defers faces with `flags & 0x80006` (any of bit 1, bit 2, bit 19) into two parallel
arrays — `DAT_006b73e0[]` (face pointers) and `DAT_006b7820[]` (sort distances) — with the count in
`DAT_006b61d8`, capped at 256 (`"Warning:  MAX_TRANSLUCENT_FACES exceeded.\n"`).

`FUN_00493970` (`Vp_rend.c`, `G`) then:
1. Builds an index array `DAT_00691598[0..DAT_006b73c0)` (a *sprite* list, separate from faces) and
   sorts it with `FUN_004ae850` (qsort) using comparator `FUN_00493920`.
2. Walks the translucent face array back-to-front from `&DAT_006b73e0 + (DAT_006b61d8-1)*4`, sets the
   UV sign from `flags & 0x20`, installs `VP_InsertSpan` into `PTR_FUN_0051aac0`, and draws each face
   through the blended path.

The Z buffer is 16-bit, base `DAT_006b8448`, row pointers `DAT_006b840c`, cleared per frame in
`FUN_00486670` when `_DAT_006b5c8c != 0` (a "full redisplay / no Z reuse" cvar). `FUN_004a03fd` is the
per-span Z update called at the tail of `FUN_0049d410`. `FUN_0048d670` / `FUN_0048d6c0` are the
Z-tested flat/blended fills. Confidence `G`.

Note the Z buffer is **not** used for opaque BSP ordering (that is the BSP traversal order plus the
`DAT_006b61f8` nearest-face distance); it exists to make the translucent and sprite passes depth-correct.

---

## 11. Sprites, actors, and effects

* `FUN_00486ac0` = **`R_DrawEntities`** (`G`): walks the actor array at `DAT_005253cc`, stride `0xb0`,
  bound `0x16000` (= 512 slots — matches the `CLACTORS` pool from `names/map.csv` `CL_LoadLevel`).
  Tests `ent.flags` (at `+0x28` relative, bit 31 = present), skips `0x20`-flagged actors unless
  `0x40000` is also set, honours a cvar at `DAT_005258c0 + 0x44 & 1` for `0x80000`-flagged actors, and
  calls `VP_RenderActor`. For `0x40000` actors it temporarily forces `ent+0x2d = 9` (a render-type
  override) and sets flag `0x400000`. Ends with `FUN_00421a10()`.
* `VP_RenderActor` @ `0x4907a0` (588 B, already named) → `SetupRenderSprite` @ `0x4909f0` (1530 B) →
  `VP_RenderSpriteQuad` @ `0x491000` (2522 B, 2 callers).
* `FUN_00493560` (`Vp_rend.c`, 946 B) resolves a model via `SEQ_ModelFromHandle` and sets up a sprite
  from `DAT_006b6360` records (stride `0x10`).
* `FUN_00492820` (813 B) is a **full-screen span drawer** — it uses `DAT_00691560` and `DAT_006b840c`
  directly and calls `FUN_00491fb0`; `FUN_00492b50` / `FUN_00492da0` / `FUN_00493020` are its
  screen-effect variants and all funnel into `FUN_00492270` (1451 B, **13 parameters**) which is the
  **screen-warp / distortion blit** (used for the underwater and teleport effects).
* `FUN_00487050` (`Vp_main.c`, 1009 B) = the player-state overlay: requires `DAT_006c1758 == 3`
  (in-level), reads the console player index from `DAT_005258c0 + 0x40`, and if that actor has flag
  `0x4000000` (submerged) fetches a full-screen texture with
  `FUN_00439c00("Vp_main.c", 0x8f4, RES_GetData(DAT_006e8f24), …)` and draws it via `FUN_00434510`.
  Confidence `G`.
* **`FUN_004878f0` is not the frame loop.** 15 973 B, **23 callers** (an earlier draft said "23
  parameters" — it has 5), a 49-case switch on `param_2 & 0xff`,
  heavy use of `FUN_004aed40` (random) and `FUN_0048bb00`. It is the **particle / effect event dispatcher**
  (one case per effect id). Refuting the inventory's frame-loop guess is `V`-adjacent: `FUN_00480a10` is
  the only per-frame caller and is anchored by `Vampire.c`. Confidence `G`.
* `FUN_0048bd30` (3226 B, 1 caller from the frame loop, before `R_RenderFrame`) is FX_DrawParticleThinkers (the earlier 2-D HUD/status
  composition pass; `FUN_0048ca50` (1383 B) is the sprite/beam pass inside `R_RenderFrame`.

---

## 12. 2-D drawer, console, and the present path

* `dr_draw.c` cluster at `0x438c00`–`0x439b00`: `DR_DrawFont` @ `0x438f10` (1459 B, 37 params — a
  formatted draw-string routine), `FUN_00438ca0`, `FUN_00438d20`, `FUN_004394d0`, `FUN_00439ac0`.
  `FUN_00439c00(file, line, …)` is the resource lookup with `__FILE__`/`__LINE__`; `FUN_00434510` and
  `FUN_00434a10` are the blit entry points used by the overlay layer.
* `ovl_man.c` cluster at `0x44cb00`–`0x44d580`: `FUN_0044cba0` (9 params), `FUN_0044d030`, `FUN_0044d540`.
  `FUN_0044d030` / `FUN_0042f320` bracket the console overlay in the present path.
* Console text output goes through `FUN_0042f020` (non-fatal) and `FUN_0047f190` / `FUN_0047f210`
  (fatal/assert-style). These are the string anchors used throughout this note.
* Present: `FUN_00415c70` (animated-frame ticker over 0x54-byte records with vtable calls) then
  `thunk_FUN_004a47a0` → `FUN_00403d80` (flip/blit through the renderer object at `DAT_00524620`).
  `FUN_004a4200` registers `d3d_blit2d` and `d3d_blit2dauto` as the polymorphic 2-D blits.

Confidence `G`; this area is shared with the UI subsystem and is deliberately shallow here.

---

## 13. Portability constraints

Ordered by how much work they cost:

1. **x87 FPU control word** (§3). `_control87(_PC_24 | _RC_CHOP)` for the BSP-through-overlay span
   only (not the whole pass), restored to **64-bit/nearest** rather than to the previous word. A port
   must reproduce the 24-bit/chop error budget over exactly that span, or reproduce its absence
   deliberately.
   Not expressible on ARM/RISC-V; on x86-64 SSE defaults already give IEEE double so the *fast* path is
   gone and every `(int)` cast in the rasterisers becomes a real `cvttsd2si`. Either emulate 24-bit
   precision (slow) or re-derive the setup in integer arithmetic. This is the single largest port risk in
   the subsystem.
2. **Direct3D 2.x retained mode.** The `D3DERR_*` table and `FUN_004a4200`'s `d3d_blit2d` registration
   show execute buffers, retained materials and lights. There is no modern equivalent; the D3D path must
   be replaced wholesale, not ported. The good news is the software path is complete and independent.
3. **`MM_TagMallocFromZone` / `"surfcache"` zone tag 13** — already documented in `types/texture.md`; the
   renderer assumes it can purge the whole cache with one `MM_FreeTags` and that `mipCache[]` pointers
   go null under it.
4. **Fixed 64-level colormap geometry.** `(255 - light) >> 2 << 8` hard-codes a 256×64 `colormap.lmp`.
   Any true-colour port must keep the 64-level quantisation or change the munge contract.
5. **Hard-coded 4:3 pixel aspect** (`* 1.3333334` in `FUN_00484640`).
6. **Hard-coded limits**: 61 verts/face (`> 0x3d` reject), 192 screen verts/poly (the `local_300[192]` /
   `local_604[193]` / `local_900[190]` stack arrays in `FUN_0048f250` and `FUN_0048e520`), 256 translucent
   faces, 512 actors, 384 B/row span arena, `w*(w+h) <= 0x16900` texture staging bound, mip levels 0..3.
7. **16.16 fixed-point texture coordinates** with clamp maxima precomputed per face
   (`DAT_006afc3c` / `DAT_006afc44`). Large textures at mip 0 can overflow.
8. **MSVC LCG** `FUN_004aed40` (`seed * 0x343fd + 0x269ec3`, `(seed >> 16) & 0x7fff`) is used for view
   jitter, light flicker, and surface colour jitter. Reproducible, so demo-record determinism is
   portable — but only if the FPU mode is also ported, since the jitter feeds float→int conversions.

---

## 14. Open questions

1. **The surface-style enum.** `FUN_0048cfc0` switches on ~20 distinct byte values
   (`1,4,6,7,8,9,0xd,0xf,0x10,0x11,0x17,0x19,0x1b,0x1e,0x21,0x24,0x25,0x26,0x27,0x28,0x29,0x2a,0x2c,0x2e,0x31`).
   The jittering ones are clearly fire/lava/water, but the mapping from value to name needs the
   `surfflags` producer in the VBM parser. Next step: cross-reference `ParseVBMFile`'s face-flag build.
2. **What exactly is `_DAT_006b828c`?** It forces every face down the `FUN_0049ea40` full-screen path and
   suppresses munging. Candidates: a cshift/gamma value, a "full light" debug cvar, or a palette-rotate
   mode. Needs its writer traced.
3. **`DAT_006b6240`** (256-byte LUT via `FUN_0048db50`) and `DAT_006b61c8` texture-record layout beyond
   `+0x00` flags — only `&3` is read here.
4. **The `PTR_FUN_0051aac0` default.** Both software callers overwrite it with `VP_InsertSpan`; the
   original table entry (and whether the D3D build swaps it at init) is unconfirmed.
5. **`FUN_0048e520`** (3361 B, 11 params) — it transforms face verts into a 192-entry screen array and
   has 488+192-float scratch arrays, so it is a clipped polygon rasteriser of some kind, but its callers
   and its relationship to `FUN_0048f250`/`FUN_0048ff60` are unresolved.
6. **`FUN_0041dad0`** (3831 B) and **`FUN_00441220`** (3460 B) from the inventory work queue were not
   reached in this pass; both are outside the `0x483–0x4a1` renderer cluster and may belong to other
   subsystems.
7. **Is the D3D path ever actually taken?** `DAT_00692720` is written by four functions in the
   `0x403b–0x403e` range; whether it can be non-zero at runtime (vs. always falling back to software)
   needs a trace of `FUN_00403920`'s init result. This determines whether `FUN_0048db90` is live code.
8. **`FUN_0048db50` / `FUN_0048d830` callers.** Both take no Ghidra-visible parameters and are called
   through pointers; their real signatures need the vtable they belong to.

---

## 15. Function inventory (renderer cluster)

`V`/`G` per §0. Addresses are Ghidra `FUN_` names unless a real name is shown.

| address | size | proposed name | conf | role |
| --- | --- | --- | --- | --- |
| `0x480a10` | 1260 | `VP_Frame` | G | frame loop (`Vampire.c`) |
| `0x484640` | 661 | `R_SetupView` | G | projection/aspect constants |
| `0x486670` | 1098 | `R_RenderFrame` | G | render entry, light-style driver |
| `0x486ac0` | 205 | `R_DrawEntities` | G | 512-slot actor loop |
| `0x486b90` | 1213 | `R_BuildVisibleSet` | G | PVS/visible-set build |
| `0x487050` | 1009 | `VP_DrawPlayerOverlay` | G | underwater/full-screen overlay (`Vp_main.c`) |
| `0x4878f0` | 15973 | `FX_DispatchEffect` | G | 49-case effect dispatcher (**not** the frame loop) |
| `0x48bd30` | 3226 | `FX_DrawParticleThinkers` | G | particle thinker update; HUD_ComposeFrame name was wrong |
| `0x48cfc0` | 465 | `R_SurfaceStyleColor` | G | animated surface colour / jitter LUT |
| `0x48d670` | 78 | `R_FillSpanZ` | G | Z-tested flat span fill |
| `0x48d6c0` | 126 | `R_BlendSpanZ` | G | Z-tested `transtbl.lmp` blend |
| `0x48d740` | 238 | `R_EmitFace` | G | face dispatcher, picks rasteriser, defers translucent |
| `0x48d830` | 84 | `R_DrawPolySpans` | G | span-list draw helper |
| `0x48d890` | 689 | `R_DrawFace` | G | reject → transform → mip select → draw |
| `0x48db90` | 2439 | `D3D_SubmitFace` | G | Direct3D face submit |
| `0x48e520` | 3361 | `R_ClipAndDrawPoly` | G | 11-param clipped poly rasteriser (open) |
| `0x48f250` | 577 | `R_TransformPoly` | G | world→screen vertex transform, ≤192 verts |
| `0x48f460` | 270 | `R_FrustumRejectFace` | G | 6-plane frustum test |
| `0x48fe80` | 214 | `R_BBoxRejectPoly` | G | screen bbox reject |
| `0x48ff60` | 508 | `R_SetupPolyEdges` | G | edge table setup |
| `0x490160` | 896 | `R_SetupFaceTransform` | G | affine S/T basis |
| `0x4907a0` | 588 | `VP_RenderActor` | — | already named |
| `0x4909f0` | 1530 | `SetupRenderSprite` | — | already named |
| `0x491000` | 2522 | `VP_RenderSpriteQuad` | — | already named |
| `0x492270` | 1451 | `SCR_WarpScreen` | G | 13-param screen warp/distortion blit |
| `0x492820` | 813 | `R_DrawFullScreenSpans` | G | full-screen span drawer |
| `0x493560` | 946 | `R_DrawSpriteModel` | V | sprite model draw (`Vp_rend.c`) |
| `0x493970` | 437 | `R_DrawTranslucentFaces` | G | sort + blended draw |
| `0x493b80` | 885 | `VP_BuildTextureCache` | — | already named |
| `0x4990a0` | 117 | `R_InitSpanLists` | G | per-row span/Z header init |
| `0x499120` | 11 | `R_ResetSpanCursor` | G | `DAT_006b5d48 = &DAT_006afc60` |
| `0x499430` | 146 | `VP_InsertSpan` | V | already named; span emitter |
| `0x499700` | 125 | `R_ZRangeTest` | G | row-range Z early-out |
| `0x499780` | 321 | `R_PolysetDrawSpans` | G | span loop + lazy munge |
| `0x49d410` | 1428 | `R_PolysetDrawSpans8` | G | default opaque affine span drawer |
| `0x49dba0` | 599 | `R_DrawSpans_Screen` | G | `flags & 0x100` variant |
| `0x49ea40` | 204 | `R_DrawSpans_FullLight` | G | cshift / `flags & 0x10` variant |
| `0x49f1c0` | 649 | `R_DrawSpans_NoLightmap` | G | `flags & 0x40000` variant |
| `0x4a01b0` | 588 | `R_DrawSpans_1` | G | `flags & 0x001` variant |
| `0x4a03fd` | 208 | `R_UpdateSpanZ` | G | per-span Z update |
| `0x4a0570` | 80 | `VP_InitSurfaceCache` | — | already named |
| `0x4a05e0` | 1076 | `MungeTexture` | V | already named; lightmap bake |
| `0x4a0a20` | 802 | `R_BuildScrollAtlas` | G | animated-texture staging build |
| `0x4a0d50` | 914 | `R_RebuildFaceLight` | G | per-face light rebuild on stamp change |
| `0x4a11f0` | 49 | `VP_DimmerSetIntensity` | V | live setter; anchored on the pcode registration site, not the shared assert |
| `0x47e360` | 28 | `VID_BeginFrame` | G | FPU → 24-bit / chop |
| `0x47e380` | 28 | `VID_EndFrame` | G | FPU → 53-bit / nearest |
| `0x47e660` | — | `VID_SetMode` | G | mode switch + row table rebuild |
| `0x47e640` | 5 | `VID_SwapBuffers` | G | present / page flip |
| `0x4b0290` | — | `Sys_SetFPUControl` | G | `_control87` wrapper |
| `0x43e280` | 543 | `M_ScreenShot` | V | PCX framebuffer dump |
| `0x483000` | — | `R_RecursiveWorldNode` | G | BSP traversal |
| `0x483230` | — | `R_RenderWorld` | G | BSP traversal entry |
| `0x482ee0` | — | `R_PVSCheck` | G | PVS/portal test |
| `0x4aed40` | — | `qrand` | G | MSVC LCG |
| `0x43e510` | — | `d2i_x87` | G | float→int conversion helper |

The `0x499ba0`–`0x49fa50` sibling rasterisers (15 functions, 500–1600 B, zero direct callers, one
outgoing call each) are deliberately left unnamed: they are a function-pointer table and each variant's
exact blend/scale/Z combination needs individual confirmation before naming.
