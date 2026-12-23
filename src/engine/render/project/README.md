# RENDERER / project — face projection + polygon span emission (Phase 3)

Lane: `src/engine/render/project/` only. Prefix `Proj_`. GPL v2 derivative; the
decompiled `tnp.exe` bodies cited by address are specification only — nothing
here is copied from the binary. Evidence base: `research/notes/analysis/renderer.md`
(cited below as §n), `research/notes/types/vbm.md`, `research/notes/analysis/map-geometry.md`,
`src/engine/render/r3d.h`, `src/engine/render/span.h`, `src/engine/map/map.h`.

This is the front half of `R_DrawFace` `FUN_0048d890` (§6): the transform to
screen space (`FUN_0048f250`) plus the edge setup / span emission
(`FUN_0048ff60`, `FUN_00499120`, `VP_InsertSpan` 0x499430, §7), with the per-span
draw of `R_PolysetDrawSpans` `FUN_00499780` replaced by a direct call into this
port's span core.

Build/test:

```
make -C tests check     # 46 exact-value checks, headless, no assets
```

`project.c` also compiles unchanged under `src/engine`'s own include flags
(`-I. -I../pal -Iresource -Izone -I../asset`), because `project.h` includes its
siblings by relative path. Its undefined symbols are only `Ren_DrawSolidSpan`,
`Ren_DrawTexturedSpan`, `Ren_FixedFromWorld` and `__stack_chk_fail` — no libc,
no libm — so it adds nothing to the `make boundary` allowlist. Note that
`src/engine/Makefile`'s `SRCS := $(wildcard *.c) $(wildcard */*.c)` does **not**
reach `render/project/*.c`; wiring this lane into the engine build is a
coordinator edit outside this lane.

## Files / API

| file | contents |
|---|---|
| `project.h/.c` | `Proj_Face` (world→view→screen + near-plane clip → `Ren_ScreenVert[]`), `Proj_DrawFace` (convex scan conversion → `Ren_DrawTexturedSpan` / `Ren_DrawSolidSpan`), `Proj_SetCameraOrigin` / `Proj_CameraOrigin`, `PROJ_MAX_FACE_VERTS`, `PROJ_MAX_SCREEN_VERTS`, `PROJ_NEAR_W`, `PROJ_SOLID_COLOR`, `PROJ_REJECT` / `PROJ_ERR_*` |
| `tests/project_selftest.c` | hand-computed projection rectangles, rejection, near-plane straddle, exact span byte patterns, clip-rect advance, rounded affine step, guard buffer |
| `tests/Makefile` | standalone build of the lane + the span core |

## The projection formula

```
d  = p - eye
w  = dot(d, forward)          view depth (near test and divisor)
rx = dot(d, right)            view lateral
ry = dot(d, up)               view vertical

sx = centreX + xScale * aspect * (rx / w)
sy = centreY - yScale *        (ry / w)

out.w = 1 / w                 (r3d.h: "w is 1/depth (0 invalid)")
```

Arithmetic is `float`, matching the original's float transform under the
24-bit/chop bracket (§3, §13.1); the 24-bit mantissa half of that bracket is not
emulated, which is the same documented deviation `span.h` records.

Tested exactly (`tests/`): 320×240, aspect 1.0, camera at the origin looking
along +Z, a quad at z = 5 spanning ±5 in x/y projects to the rectangle
(0,240) (320,240) (320,0) (0,0) with `w = 0.2` at every vertex.

## uv → vertex mapping (PD-2)

The face record carries **no per-vertex texture coordinates**: `types/vbm.md`
pins `+0x2c` as 3 bytes/vertex of colour and `+0x30` as fan triangle indices,
and `MapFace.uv[4]` (+0x40) is a face-level field whose meaning the note marks
*open*. What §6 does pin is where the texture basis comes from:

> `face+0x20` is the S texture-system vector and `face+0x34` the T vector
> (matches `types/vbm.md`) — §6

and `map-geometry.md` §2 pins the two uv vectors of a texture-system record at
`texsys +0x00` and `texsys +0x0c` (`MapTexSys.uv[0..2]`, `uv[3..5]` in `map.h`).
So u/v are derived per vertex from that basis, offset by the face's own uv
origin (`map.h` names `uv[0]`/`uv[1]` `originU`/`originV`):

```
u = dot(p, texSys->uv[0..2]) + f->uv[0]
v = dot(p, texSys->uv[3..5]) + f->uv[1]
```

converted to 16.16 with the pinned span-start chop (`Ren_FixedFromWorld`, §3) at
`w = 1`. A face with `texSys == NULL` gets the constant `(uv[0], uv[1])`, i.e.
one texel everywhere. **This is the port decision the note invites**: the basis
is pinned, the origin-offset role of `uv[0]`/`uv[1]` is not. If a later pass
shows the translation lives in the texsys record instead (Quake 2 keeps it in
`texVecs[i][3]`), only these two lines change.

## Affine vs perspective (PD-4)

`Proj_DrawFace` interpolates u/v **affinely** across each span: the two edge
crossings give `(uL,vL)` at `xLeft` and `(uR,vR)` at `xRight`, and

```
du = round((uR - uL) / (xRight - xLeft))      (nearest integer 16.16 step)
u0 = chop(uL + (x0 - xLeft) * du_exact)       (span start at the first pixel)
```

The original was perspective: per span it computed
`w = DAT_006b5d04*y + DAT_006b5d00*x + DAT_006b5d18` and re-derived
`U = round(U_num * 65536 / w)` every 16 pixels (§7 steps 1–3, the
`DAT_006b5d3c/40/44` per-16-pixel deltas). **That is explicitly deferred to a
later slice.** Two consequences are stated rather than hidden:

* `Ren_ScreenVert.w` is still filled with `1/depth`, so the perspective slice
  needs no API change.
* Because `du` is an integer, the residual `|du - du_exact| ≤ 0.5/65536`
  accumulates across a span (≤ ~0.5 texel over a 32768-pixel span, far less over
  a screen-width one). The original's per-16-pixel re-derivation exists exactly
  to remove that drift. `tests/` pins the rounding with a non-integral step
  (`100000/3 = 33333.333 → 33333`).

Rounding uses `floor()`, which is exact and therefore independent of the x87
rounding direction; `lrintf()` would change behaviour between a headless test
and a live frame inside `PAL_FpuBeginRender` (24-bit/chop, §3).

## Span emission

Scanline coverage is half-open `[top, bottom)`, sampled at INTEGER coordinates: the
transform puts the view axis at `centre - 0.5` and clips to `[-0.5, dim - 0.5]`, so pixel
`c` sits at `c`. A vertex shared by two edges is counted once:

```
yFirst = ceil(yMin)                x0 = ceil(xLeft)
yLast  = ceil(yMax) - 1            x1 = ceil(xRight) - 1
```

Each row walks every edge, keeps the leftmost and rightmost crossings, clamps
both ends to `ds`'s inclusive clip rectangle **in double before any integer
cast**, and emits one span call. Horizontal edges are skipped; a row with fewer
than two crossings is skipped. Non-finite vertex coordinates reject the whole
polygon. Because the span is the min/max of the crossings rather than a strict
edge pair, a concave polygon fills its per-row extent instead of writing out of
bounds — the memory-safe generalisation, asserted by the guard tests.

## Pinned (§6/§7) vs port decision

**Pinned by the notes**

| fact | cite |
|---|---|
| `R_DrawFace` rejects `vertexCount > 61` | §6, §13.6 |
| 192 screen verts/poly is the original's screen-array bound | §13.6 (`local_300[192]`) |
| Projection constants `centreX/centreY = stride*0.5, height*0.5`, `xScale = stride*0.5`, `yScale = height*0.5`, `aspect = (height/stride)*1.3333334` | §5 (`DAT_006b6228/61f4/61f0/73c8/8080`) |
| The aspect factor multiplies the lateral term (`DAT_006b8388 = jitter * aspect`) | §5 |
| Texture basis comes from the face's texture-system vectors | §6 |
| The two uv vectors live at `texsys +0x00` and `+0x0c` | map-geometry.md §2 |
| Texture coordinates are 16.16, float→fixed at span start is a chop | §13.7, §3, span.h |
| Spans are `{u>>16, v>>16, y}` triples appended per row | §7 `VP_InsertSpan` (`V`) |
| The span core consumes `u0/v0/du/dv` and clips + advances coordinates consistently | span.h |
| `Ren_ScreenVert.w` is 1/depth | r3d.h |
| The camera position is a per-frame global set before traversal | §5 (`DAT_006b8270..78`) |

**Port decisions (note silent or explicitly open)**

| # | decision | why |
|---|---|---|
| PD-1 | The arrangement of the §5 constants (`sx = centreX + xScale*aspect*rx/w`, `sy = centreY - yScale*ry/w`, Y negated). §6 names `FUN_0048f250` as the transform but does not decompile it, and §14.5 leaves `FUN_0048e520` unresolved. | With the pinned `xScale = stride*0.5`, `yScale = height*0.5`, `aspect = (height/stride)*1.3333334`, applying aspect to the lateral axis gives `xScale*aspect == yScale*1.3333334` for **every** buffer size — a stride-independent 4:3 ratio, which is the only reading under which the constant is a pixel-aspect correction at all. The test asserts that identity. Applying it to Y instead yields `(4/3)*(height/stride)²`, which is not a constant. |
| PD-2 | uv→vertex mapping (above): basis from `texSys`, origin from `f->uv[0]/uv[1]`. | §6 pins the basis; `types/vbm.md` marks the meaning of `uv[0..3]` open and there are no per-vertex texture coords in the record. |
| PD-3 | Near-plane clip against `w >= PROJ_NEAR_W` (0.001), Sutherland–Hodgman, interpolating x/y/u/v; a straddling face is **clipped to ≥3 vertices** rather than rejected; a fully-behind face returns `PROJ_REJECT`. | §6 is silent on the near plane and §14.5 leaves the clipped rasteriser unresolved. The epsilon only keeps `1/w` away from zero; the real near plane is the view lane's `Ren_View.frustum[4]` (§5 `DAT_006b8128`), and replacing this constant with that plane is the intended follow-up. |
| PD-4 | Affine-only u/v with an integer-rounded per-pixel step; perspective deferred. | Task constraint + §7's per-16-pixel machinery is unpinned in detail. Drift is bounded and documented above. |
| PD-5 | Row/column `c` is covered iff `c` itself is inside, and the texel is sampled at `c`. | Follows from the pinned transform (`centre - 0.5`, clamp to `[-0.5, dim - 0.5]`): with `c + 0.5` the last row and column could never be lit, and retail lights them. The half-open rule keeps shared vertices counted once. Pinned by the exact tests. |
| PD-6 | `Proj_SetCameraOrigin` carries the eye point. | `Ren_View` has a basis and screen metrics but **no origin**. §5 pins that the original kept the camera position in globals (`DAT_006b8270..78`) written once per frame, so a per-frame setter mirrors the original rather than inventing a new channel. Flagged to the view lane / coordinator: if `origin` is added to `Ren_View` in `r3d.h`, this becomes a one-line change. |
| PD-7 | `PROJ_SOLID_COLOR = 0xFF` for the `tex == NULL` path. | The original's flat colour came from the surface-style selector `FUN_0048cfc0` (§7), which is another lane. |
| PD-8 | Concave input fills the per-row min/max extent; non-finite input rejects the polygon; finite-but-absurd coordinates are clamped to the clip rectangle **in double before any integer cast** (an out-of-range float→int conversion is UB, and `proj_finite` admits up to 1e18); `maxOut` too small returns `PROJ_ERR_SMALL` rather than truncating. | The note's polygons are convex; the alternatives all risk either an out-of-bounds write, UB, or a silently wrong shape. Guard tests pin all three (1e6, 1e17 and NaN/inf cases), and the suite is clean under `-fsanitize=address,undefined`, which includes `float-cast-overflow`. |
| PD-9 | No libc beyond `<stdint.h>` (own `floor`/`ceil`/finiteness), even though `<math.h>` was permitted. | Keeps the object free of libm so `make boundary` is unaffected, matching `span.c`'s stated discipline. |

## Out of scope for this lane

Whole-face frustum reject (`FUN_0048f460`) and bbox reject (`FUN_0048fe80`) — the
view lane; mip select and the clamp maxima (§6, `DAT_006afc3c/44`) — the caller
sets them on `Ren_Texture`; `MungeTexture` / surface cache / lightmap bake (§8);
translucency and the Z stage beyond what `Ren_DrawState` already does (§10);
the per-16-pixel perspective re-derivation (§7); the span/pixel budget and face
cap (`DAT_006b5cac`, `_DAT_006b842c`, §5/§6).
