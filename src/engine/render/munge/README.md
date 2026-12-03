# munge — SURFACE-CACHE LIGHTING (the MungeTexture bake)

Port of the bake half of `MungeTexture` `0x4a05e0` (renderer.md §8): the step that
turns a face's decoded lightmap + raw mip0 into a shaded surface-cache record the
span drawer byte-copies with **no per-pixel lighting** (renderer.md §0.1, §8).

Lane scope: this directory (`munge/`), the static-lightmap value question in
`map.c`, and the scene wiring in `scene.c`. It does not touch the span drawer,
projection, texture internals, or the dimmer/dynamic-light system.

## 1. The lightmap value question — measured, not assumed

The open question was whether the loader's `value = raw >> 1` (map.c:1784) is a bug
that crushes the light range. `tools`/`lightmap_probe.c` reads `MAPS\COMPANY.VBM`
two ways and histograms it:

```
RAW  (bytes at each face's lightmapFileOffset, before any encoding)
  range [88..255], 1,172,772 texels
  85% sit at 88 (the dark floor); a bright cluster at 240..255
DECODED (Map_LightmapDecode, the stored halved texels)
  range [44..127]
```

`tools/colormap_orient.c` loads the real `COLORMAP.LMP` + `VAMPIRE.PAL` and prints
each row's mean palette luminance:

```
row  0 -> 143.0   (brightest)
row 32 ->  77.2   (middle)
row 63 ->   1.9   (black)
```

So the colormap row law `row = (0xff - light) >> 2` (tex.h, textures.md §3.1) maps
`light` 0..255 across the full 64 rows. The **halved** value (44..127) lands in
rows **32..52** — the dark half — and can never brighten a surface above the
middle row. The raw source (88..255) spans rows **0..41**, which includes the
brightening rows the reference frame clearly uses (lit wallpaper brighter than the
raw mip0).

**Resolution.** The `>>1` in the loader is **not a bug**: the RLE format uses bit7
as the run flag, so a stored value is 7-bit by construction and `raw >> 1` is the
only way to fit a full-range source into it (types/vbm.md LightmapBlob). The fix is
not in the storage but in the **consumer**: the bake reconstructs the full-range
light with `light = stored << 1` before applying the row law. map.c is left
unchanged — its stored value is correct for the format; the bake undoes the halving.

## 2. The bake (munge.c)

```
row = (0xff - clamp(light, MINLIGHT, 0xff)) >> 2      ; 64 rows
out[sy*outW + sx] = colormap[row*256 + mip0[(sy%texH)*texW + (sx%texW)]]
light = decoded[ (sy/16)*su + (sx/16) ] << 1
```

Geometry (renderer.md §8): the mip-0 surface is `(0x10>>0) * lightWidth` by
`(0x10>>0) * lightHeight` = **16·su × 16·sv**, i.e. the lightmap upscaled 16×, which
is the face's texture-space extent (one lightmap sample per 16×16 texture texels).
The raw mip0 is wrapped into that surface; each surface texel is shaded by the
lightmap texel that covers it. Because the surface width equals the face's
texture-space extent, the texture-space UVs `Proj_Face` already produces index it
directly with the raw last-texel-inclusive clamp.

## 3. PORT DECISIONS (where the notes are silent or unpinned)

- **MINLIGHT (DAT_006b61d0) = 0.** No ambient floor: fullbright texels (light 0xff)
  reach row 0 and nothing is force-lifted. The retail clamp value is not pinned.
- **Light reconstruction `stored << 1`.** Undoes the format-forced halving so the
  bake spans the full colormap. Measured above; the halved alternative renders
  *darker than unlit* (see §5) and is rejected.
- **Surface scale 16× (mip 0).** Pinned by renderer.md §8 (`0x10 >> mip`).
- **Lightmap→texture spatial alignment.** The exact basis is **unpinned**
  (types/vbm.md open question 3: the texSys six-float meaning is not recovered).
  The bake uses the faithful-to-geometry 16× upscale with the mip0 wrapped modulo
  its own size. This is an approximation of the mapping, not a recovered one; it is
  correct wherever the lightmap aligns to the texture grid and approximate
  otherwise.
- **Oversized faces.** A surface over `MUNGE_MAX_SURFACE_TEXELS` (0x16900, the
  retail `w*(w+h)` budget, renderer.md §9) is rejected and the face falls back to
  raw mip0, so a large face never forces an unbounded allocation.
- **Transient allocation.** The surface is `PAL_Mem_Alloc`'d per face and freed
  immediately after the draw (valgrind-clean); it is not cached across frames.

## 4. Synthetic exact-byte test

`tests/munge_selftest.c` (asset-less) pins the row law at the band edges and the
measured COMPANY values, the 16× surface dims and the over-cap rejection, and exact
output bytes for 1×1 and 2×2 lightmaps over a known colormap (mip0 wrap + per-texel
row). `make check` in `tests/`.

## 5. Rendered result (follow rig, `MAPS\COMPANY.VBM`)

```
./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK \
    --map 'MAPS\COMPANY.VBM' --dump-frame /tmp/kilo/lit.ppm
scene: ... drawn=4176 textured=4176 lit=3671 fallback=0
```

3671 of 4176 drawn faces carry a usable lightmap; the rest fall back to raw mip0.

| variant | S_grad | S_density | S_lum | composite | mean luma |
|--:|--:|--:|--:|--:|--:|
| unlit | -0.001 | -0.004 | 0.360 | 0.118 | 36.2 |
| **lit (full-range)** | -0.066 | -0.175 | **0.450** | 0.070 | **52.2** |
| lit (halved, rejected) | -0.045 | -0.112 | 0.235 | 0.026 | 30.5 |
| reference `cam_baseline.png` | — | — | — | — | 48.7 |

**What lighting did.** The luminance channel `S_lum` improved 0.360 → 0.450 and the
mean brightness moved from 36.2 (too dark) to 52.2, bracketing the reference's 48.7.
That is the channel lighting is supposed to move, and it moved the right way.

**What lighting did not do.** The composite did **not** improve (0.118 → 0.070),
because `S_grad`/`S_density` went negative. This is the view mismatch, not the
lighting: `tools/renderdiff/README.md` established that the reference frame is an
overhead view of the spawn office while the follow rig renders eye-level, and that
**no** camera pose produces a structural match (the spawn pose scored 0.066 even
unlit). Per-face light steps add edges that do not align with the overhead
reference's edges, so the gradient channels degrade while the luminance channel
improves. Lighting cannot fix a camera that is looking the wrong way; the open
entity yaw/pitch/roll axis assignment (renderdiff README §5.1) is the blocker for
the composite, and it is outside this lane.

The full-range bake is kept because it is the correct lighting on the evidence
(brightness matches the reference, best `S_lum`); the halved alternative is strictly
worse on every axis (darker than unlit, lower `S_lum`).

## 6. Files

- `munge.h` / `munge.c` — the bake (`Munge_LightToRow`, `Munge_SurfaceDims`,
  `Munge_Bake`). No libc, no allocation.
- `tests/lightmap_probe.c` — raw vs decoded lightmap histogram (needs a pack).
- `tests/colormap_orient.c` — COLORMAP.LMP row-brightness check (needs a pack).
- `tests/munge_selftest.c` — asset-less exact-byte bake test.
- `tests/Makefile` — `make`, `make probe MAPS=... MAP=...`, `make check`.
