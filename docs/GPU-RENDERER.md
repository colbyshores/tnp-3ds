# GPU renderer: design

A second renderer with coloured light, for OpenGL (desktop) and PICA200/citro3d (3DS). It is an option
(`--renderer gpu`, later in the menu). The software renderer stays as it is and stays the reference.
What retail's 3D-card mode did is in `research/notes/analysis/d3d-mode.md` ("the note" below); **PD**
marks a port decision, a departure from it or something it does not settle.

## 1. Who does what

```
scene.c      which faces, brushes, actors, effects and particles are to be seen, in which order   (both renderers)
gpu/         turns that into vertices, colours, textures and batches; no platform call, testable    (new)
pal.h §10    PAL_Gpu_*: textures, vertices, one list of draws a picture                            (new)
pal/desktop, pal/n3ds   OpenGL 2.1 through SDL; citro3d                                             (new)
```

`scene.c` keeps the BSP walk, brush merging, actor choice, effects and the list of see-through things. Where
the software path rasterises, a picture for the GPU goes to `gpu/` instead: `Gpu_World(faces)`,
`Gpu_Face(face, alpha)`, `Gpu_Actor(frame, corners, colour, alpha)`, `Gpu_Particle`, `Gpu_Line`. Coverage, depth
outlines, surface baking and the distance guess are not needed and not run.

HUD, console, menus and movies are still drawn by the existing code into an 8 bit picture and laid over the
finished 3D picture as one texture; index 0 stays free. That is retail's own "Blit Overlays" way (note 4.6).
Only the 8x8 tiles that changed are converted again.

## 2. The PAL interface

| Call | |
|---|---|
| `PAL_Gpu_Open`, `_Close` | 0 = there is none; the caller stays with software |
| `PAL_Gpu_Texture(w, h, mips, kind)`, `_TextureLoad(t, mip, pixels, palette)` | 8 bit in, the palette says colour and alpha; the backend chooses its format and order of texels |
| `PAL_Gpu_Light(t, x, y, w, h, bytes)` | a piece of a light texture, 8 bit grey |
| `PAL_Gpu_Buffer`, `_BufferWrite`, `PAL_Gpu_Scratch(bytes)` | lasting vertices; room for this picture's |
| `PAL_Gpu_Picture(view, lights, draws, n, overlay)` | everything of one picture at once |

One vertex format, 28 bytes: position (3 floats), texture place (2 floats), light place (2 x 16 bit), colour
(4 bytes). A draw: a range of indices, texture, light texture, blend (`SOLID`, `CUT`, `BLEND`), light
model (`WORLD` or `PLAIN` = the colour is final), shift of the texture place (liquids), up to 8 moving lights.

## 3. Light

The formula is the note's: `L = static + dimmers + sum(rgb * (1 - d2/R2))`, then `clamp(L, 32, 255)`, then the
gamma table, then `texel * L / 255`. Texels and overlay without gamma, as in retail.

| Part | Original look | Combined look (PD) |
|---|---|---|
| Static | corner colours after the stretch, spread per triangle; triangles cut as in note 5 | the same corner colours, times the lightmap's fine shape from a light texture |
| Dimmers | added to the corner colours on the CPU, for the few faces that have one, when they change | the same |
| Moving lights | **per pixel (PD)**, same formula, at most 8 of the 16 for a batch, the strongest first | the same |

- The light textures hold each face's samples side by side, one byte each. A sample lies on a cell corner, so a
  face needs no border. Which shape works best (the lightmap over its own smoothed version, or the software
  renderer's brightness with the corners' hue) is decided by pictures and then written here.
- **Nothing is rebuilt when a light moves**: position, radius and colour are uniforms. The software renderer's
  baking (its worst frames) is gone. A new GAMMA value is a new table, no more.
- Per pixel on the PICA200: its lighting unit computes the light's distance for each pixel and looks the
  falloff up in a table; the highlight term without its own table is `rgb * falloff`, without the
  angle to the surface. That is the formula. The sum is a second colour that the combiner adds. Flicker and "3D
  only" lights as in the note; brushes are not lit by moving lights, as in retail.
- The PICA's combiner has no table for the gamma after the sum. There it is a straight line fitted to it (PD); the
  desktop does it exactly.
- Night vision: only the green channel is written.

## 4. Geometry, order, depth

- At level start all BSP faces go into one buffer, with ready index lists. Each picture sorts the visible ones
  into batches by texture, light texture and lights: some 30 to 80 draws. Faces of brushes, and faces whose texture
  a script has changed, are written anew each picture.
- Order as in the note: solid world and brushes, solid actors (cut at index 0), particles, then the
  see-through faces, blended actors and shadows in the list order that `scene.c` already makes, then the overlay. Depth
  test "not farther", always written. Alpha 150 and 100 of 255; shadows black at 150.
- Projection as in the note (near 20, far 32020). Sizes 400 x 240 on the 3DS, the window's on the desktop.
- Textures: all four mips of the TEX, chosen and blended by the GPU for each pixel, linear (PD; retail: one of three
  mips for a whole face). They repeat, except for what `CLAMP.TXT` names (PD: retail lost that). Warped liquids:
  8 ready frames and a shift, as in retail.

## 5. Memory on the Old 3DS

| | Largest map | |
|---|--:|---|
| Textures with mips, 16 bit (5551) | 5.9 MB | DOWNTOWN; loaded when first seen |
| Light textures, 8 bit | 2 MB | 1.4 million samples (MDEPOT) in two of 1024 x 1024 |
| Vertices and indices | 1.9 MB | 59465 corners (CAMPUS), 33191 triangles |
| Sprite frames, 16 bit | 2 MB | kept while there is room |
| This picture's vertices, overlay, command list | 1 MB | |
| Colour and depth, 400 x 240 | 0.8 MB | VRAM |

Of the 6 MB of VRAM about 5 are left for textures; the rest goes to linear memory, whose heap grows from 4 to
about 12 MB. The surface cache (8 MB) is not used in this mode, so the total stays where it is.

## 6. What it should cost on the Old 3DS

The game's part of a picture stays (scripts, motion, effects: 7 to 12 ms on most maps). Of drawing, the BSP walk
stays (1 to 5 ms), and batching, sprites and the overlay should take 2 to 4 ms. Coverage, bakes, texels and sprite
filling go, today 10 to 30 ms over two processors. The GPU works beside that; at 400 x 240 with two textures I
expect it to be well inside 16 ms, but **that is a guess until it runs on hardware**: Azahar does not model
the GPU's time.

## 7. Steps

1. Desktop, one level: world, both looks, moving lights, actors, overlay. Pictures of NUCLEAR (-2522, 1737, -264) and
   MISSION (1203, 1561, 464) beside the software renderer's.
2. The same on the 3DS, with times on the four slow spots.
3. Liquids, effects, lines, particles, night vision; all levels; choice in the menu.

Tests that need no GPU: contrast stretch against values worked out by hand, triangle cutting, corner and moving light,
texture conversion, packing of the light textures, batching (every visible face once, right texture, right lights).
