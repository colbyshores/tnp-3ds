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

The stored value spans rows **32..52** of the row law `row = (0xff - light) >> 2`; the raw
source would span rows **0..41**.

**Resolution.** Storage and consumer both follow retail. The `>>1` in the loader is what
the RLE format needs (bit7 is the run flag, types/vbm.md LightmapBlob), and
`MungeTexture` uses the stored 7-bit sample **as is** (decomp 124910). The brightness
returns in the palette: the 0.8 gamma table is applied after the bake. An earlier version
of this lane doubled the sample (`stored << 1`) to compensate for the missing gamma; that
was wrong and is gone. At the retail capture's own camera, undoubled light plus gamma
reproduces the floor and wall colours within about 2 levels.

## 2. The bake (munge.c)

```
row = (0xff - clamp(light, MINLIGHT, 0xff)) >> 2      ; 64 rows
light = decoded[ly*su + lx]                           ; the stored sample, not doubled
out[sy*outW + sx] = colormap[row*256 + mip0[((sy+offV)%texH)*texW + (sx+offU)%texW]]
```

Light samples sit on the corners of the 16-texel cells: each is turned into a row in 8.8
first and the row is interpolated along both cell axes; the last sample column and row
have no neighbour, so the surface's last 16 texels hold them.

Geometry (renderer.md §8): the mip-0 surface is `(0x10>>0) * lightWidth` by
`(0x10>>0) * lightHeight` = **16·su × 16·sv**, i.e. the lightmap upscaled 16×, which
is the face's texture-space extent (one lightmap sample per 16×16 texture texels).
The raw mip0 is wrapped into that surface; each surface texel is shaded by the
lightmap texel that covers it. Because the surface width equals the face's
texture-space extent, the texture-space UVs `Proj_Face` already produces index it
directly with the raw last-texel-inclusive clamp.

## 3. PORT DECISIONS (where the notes are silent or unpinned)

- **MINLIGHT (DAT_006b61d0) = 0x20**, its compiled default (`vp_ambientlight`,
  decomp 114918). The console variable that can change it is not wired.
- **Surface scale 16× (mip 0).** Pinned by renderer.md §8 (`0x10 >> mip`).
- **Lightmap→texture spatial alignment.** The exact basis is **unpinned**
  (types/vbm.md open question 3: the texSys six-float meaning is not recovered).
  The bake uses the faithful-to-geometry 16× upscale with the mip0 wrapped modulo
  its own size. This is an approximation of the mapping, not a recovered one; it is
  correct wherever the lightmap aligns to the texture grid and approximate
  otherwise.
- **Oversized textures.** `texH * (texW + 16) > 0x16900` (`MUNGE_STAGING_LIMIT`) is the
  size of retail's staging copy of the TEXTURE; retail stops with an error, the port falls
  back to the raw mip0. It is not a limit on the baked surface, which only has the sanity
  bound of 256 light samples per axis (4096 x 4096 texels at most, one allocation that may
  be refused).
- **Allocation.** The bake itself allocates nothing; `scene.c` keeps the surfaces in an
  LRU cache with a platform-set byte budget.

## 4. Synthetic exact-byte test

`tests/munge_selftest.c` (asset-less) pins the row law at the band edges and the
measured COMPANY values, the 16× surface dims and the sanity bound, and exact
output bytes for 1×1 and 2×2 lightmaps over a known colormap (mip0 wrap + per-texel
row). `make check` in `tests/`.

## 5. Files

- `munge.h` / `munge.c` — the bake (`Munge_LightToRow`, `Munge_SurfaceDims`,
  `Munge_Bake`). No libc, no allocation.
- `tests/lightmap_probe.c` — raw vs decoded lightmap histogram (needs a pack).
- `tests/colormap_orient.c` — COLORMAP.LMP row-brightness check (needs a pack).
- `tests/munge_selftest.c` — asset-less exact-byte bake test.
- `tests/Makefile` — `make`, `make probe MAPS=... MAP=...`, `make check`.
