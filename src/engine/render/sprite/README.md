# `render/sprite` — SPRITE billboard primitive (Phase 3)

Standalone, testable lane: the `.SFD` frame loader and the billboard quad
drawer for actors/props/the player model. Nothing here depends on the
actor→sprite resolution lane; nothing outside this directory was touched.

## Files

| File | Role |
|---|---|
| `sprite.h` / `sprite.c` | `.SFD` loader + billboard drawer (evidence map in the headers) |
| `tests/sprite_selftest.c` | synthetic, asset-less validation (113 checks, exact bytes) |
| `tests/sfd_probe.c` | loads REAL `.SFD` sheets from a user-supplied VPK |
| `tests/Makefile` | `make check` / `make probe VPK=…` / `make census VPK=…` |

## What is PINNED (evidence-backed, do not "simplify")

- **`.SFD` container** (`formats/sfd.md` §1, §5):
  `{int32 frameCount; int32 frameOffset[count]; frames}`; each frame
  `{int16 w,h,originX,originY; byte pixels[w*h]}`; little-endian; offsets
  absolute from blob start; `frameOffset[0] == 4+4*count`; records tile
  contiguously; last frame ends exactly at EOF. The loader enforces all of
  it — a successful parse *is* the tiling check. Validated against the real
  pack: **650/650 files, 6730 frames, frameCount 1..97, max dim 625,
  1955 negative-origin frames, 26,061,215 total pixels — every census
  figure in `sfd.md` §5 reproduced exactly, 0 failures** (`make census`).
- **Index 0 is transparent** (`sfd.md` §1.4): a transparent texel writes
  neither colour nor Z.
- **Per-pixel colormap** (`renderer.md` §8 correction): sprites read
  `colormap[colormapRow*256 + texel]` per pixel (0x499fa2/0x499fac), NOT
  the baked world-munge path. The table is injected by the caller
  (`Sprite_SetColormap(Tex_Colormap())`); `NULL` = documented raw fallback.
- **Strict Z** (`renderer.md` §0.2/§7/§10): a pixel writes iff
  `z16 < zbuf` (strict less), same rule as the span core. Z is optional
  (`ds->zbuf == NULL` disables the stage).
- **Spritetype names** (`renderer.md` §11, `SetupRenderSprite` 0x4909f0
  cases 0–4): 0 full / 1 vertical / 2 floor / 3 vector / 4 camera-facing.
  The names and the fact that spritetype controls *orientation* are pinned.

## World actors

`Sprite_DrawActor` is what the running game uses, and it follows `0x4907a0` /
`0x491000`: one world unit per texel times hscale/vscale, the frame origin as anchor
raised by height x centre fraction, mirroring, tint table, light row, the two blend
orders and floor shadows. `Sprite_Z16` is retail's encoding (`0x499c3b`) complemented;
an equal depth draws. The decisions below concern the older `Sprite_DrawQuad` calls.

## What is PORT DECISION (documented, revisitable)

- **Orientation math.** The decomp `SetupRenderSprite` 0x4909f0 cases 0–4 are
  transcribed in `Sprite_OrientationBasis` / `Sprite_DrawQuadOriented` (cited
  per case in `sprite.c`): case 0 FULL and case 1 VERTICAL are full 3-angle
  Euler rotations of the entity's angles (record floats [3],[4],[5]); case 2
  FLOOR is flat in the world XY plane (normal +Z) spun by angle[3]; case 3
  VECTOR orthonormalises about a supplied normal (the decomp adds +0.25 to the
  normal's Z before normalising — a cited quirk); case 4 CAMERA is cylindrical
  (up = world +Z, normal = horizontal toward the eye). These need inputs the
  legacy `Sprite_DrawQuad` does not carry (entity angles / a normal), so the
  legacy entry point keeps documented fallbacks and the decomp orientation is
  reached through the oriented entry point:
  - `FLOOR` (2): flat in world XY, normal +Z — matches decomp case 2 at yaw 0.
  - `VERTICAL` (1): the port's cylindrical upright (roll-invariant), NOT the
    decomp case 1 (an entity rotation that is flat at zero angles). Kept
    because the legacy API has no angles and the existing tests lock it.
  - `FULL` (0) / `VECTOR` (3): fall back to camera-facing in the legacy entry
    point (no angle/normal input); the decomp orientation is in the oriented
    entry point.
  Note: the decomp cases 0/1 carry **no camera term** — they are entity-frame
  rotations, so "full/vertical faces the camera" is not what the decomp does.
- **Size convention**: `size` is the full world-space HEIGHT; width
  preserves the frame aspect. The original's size→world-units mapping is
  not pinned.
- **Perspective-correct interpolation** of texel coords (`u*r`, `v*r`, `r`
  interpolated across the clipped polygon), matching the world path's
  intent (`renderer.md` §7). The original's sprite blitters are
  per-pixel-skip blits, not a quad rasteriser; this is the port's shape.
- **Near plane** at 20 units, retail's, as for world faces (`REN_NEAR_W`, r3d.h).
- **`colormapRow` clamped to 63** (the row is computed by callers, not
  authored; out-of-range is contained, not fatal).
- **Origin anchor**: `worldPos` is the quad centre; the frame's
  `originX/originY` (screen-space anchor subtracted by the original's
  blits, `sfd.md` §1.3) is the caller's to apply — the billboard has no
  screen-space draw origin to subtract from.

## Exactness (why the selftest can assert exact bytes)

The camera-facing quad at a power-of-two depth makes every step dyadic:
`w = depth` exactly, `r = 1/w` exact, screen positions and the
perspective attributes are exact float products. The test recomputes the
expected rectangle and every pixel with the same expressions
(`sx = centreX + xScale*aspect*(rx/w)`, pixels at integer
coordinates, `x0 = ceil(xL)`, texel `= floor(size * (x - edge)/extent)`) and
compares byte-for-byte — including the colormap row and the transparent
holes. Screen clipping is half a pixel beyond the outer pixels,
`[clipX0 - 0.5, clipX1 + 0.5]`, as for world faces; clipping at the outer pixels
themselves would drop the last row and column, whose coverage is half-open (caught by
the full-screen-clip test). A sprite and a world face with the same corners cover the
same pixels, which the selftest checks against `project.c`.

## API sketch (see `sprite.h` for contracts)

```c
Sprite *Sprite_LoadSFD(const char *name);        /* via Resource_LoadFile */
Sprite *Sprite_LoadSFDBlob(const void *, size_t);/* zero-copy, caller-owned */
int     Sprite_GetFrame(const Sprite *, int, SpriteFrame *);
int     Sprite_FrameToTexture(const Sprite *, int, Ren_Texture *);
void    Sprite_SetColormap(const uint8_t *table); /* Tex_Colormap() */
int     Sprite_DrawQuad(Ren_DrawState *, const Ren_Texture *,
                        Ren_Vec3 worldPos, float size, int spritetype,
                        uint8_t colormapRow, const Ren_View *v);
```

Drawing goes through the caller's `Ren_DrawState` (fb + inclusive clip +
optional 16-bit Z), exactly the span core's target model. The per-pixel
colormap filler is local to this lane — `span.c` stays the pure-copy world
path (`renderer.md` §8).

## Build & test

```
make check                          # synthetic selftest, no assets
make probe  VPK=/path/TNP.VPK       # named real sheets
make census VPK=/path/TNP.VPK       # all 650 sheets vs census
```

Nothing is bundled; the pack path is a required argument (PROJECT-SPEC
§0.3). `libpal.a` / `libasset.a` must be built first
(`make -C ../../../../pal`, `make -C ../../../../asset`).

## Open items for the next lane

- Wire `Sprite_SetColormap(Tex_Colormap())` at engine init (tex lane).
- Replace FULL/VECTOR fallbacks once actor angles exist (SEQ lane).
- Decide the size→world-units convention against `SetupRenderSprite`'s
  size operand (renderer.md §11 open question).
- Negative-origin authoring semantics (`sfd.md` §6 open item 3) only
  matters once the SEQ lane feeds anchors.
