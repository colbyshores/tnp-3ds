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
out[sy*w + sx] = colormap[row*256 + tex[((sy+offV)%texH)*texW + (sx+offU)%texW]]
```

`tex` is the texture's mip `m`, and light samples sit on the corners of cells of
`s = 16 >> m` texels, so the surface has `(su-1)*s x (sv-1)*s` texels. Each sample is turned
into a row in 8.8 first. Down a cell the row starts at the upper sample; across it the LAST
texel has the right-hand sample's row and the others step away from it, because the
blitters (0x4a13f0, 0x4a15dc, 0x4a1750, 0x4a188a, one per mip) run from the right.

**Which mip** (`Munge_MipForDepth`, R_DrawFace 0x48d890, decomp 119904): by the depth of the
face's nearest corner on the screen against `vp_mipdist` = 250, or `vp_mipdistwall` = 160 for
faces flagged `FF_ISWALL`: 1 from once, 2 from twice, 3 beyond four times the distance;
liquids stay at 0. The game camera is over 400 units up, so nearly everything in a normal
frame is drawn from mip 1 or 2. Checked on the retail capture `company_spawn_t00s.png`: on
the lit floor the mean difference per channel falls from 3.5 (mip 0 throughout) to 1.3
levels, and the contrast (standard deviation 5.9) becomes retail's (6.0).

## 3. PORT DECISIONS (where the notes are silent or unpinned)

- **MINLIGHT (DAT_006b61d0) = 0x20**, its compiled default (`vp_ambientlight`,
  decomp 114918). The console variable that can change it is not wired.
- **`vp_mipdist`, `vp_mipdistwall`** are the compiled defaults (decomp 114924); the console
  variables are not wired.
- **One sample.** Retail bakes nothing for a face with a single light sample on an axis; the
  port gives it one cell of that light.
- **Oversized textures.** `texH * (texW + 16) > 0x16900` (`MUNGE_STAGING_LIMIT`) is the
  size of retail's staging copy of the TEXTURE; retail stops with an error, the port falls
  back to the raw mip0. It is not a limit on the baked surface, which only has the sanity
  bound of 256 light samples per axis.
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
