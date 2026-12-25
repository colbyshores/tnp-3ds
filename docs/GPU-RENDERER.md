# GPU renderer: design

A second renderer with coloured light, for OpenGL (desktop) and PICA200/citro3d (3DS). It is an option
(`--renderer gpu`, with `--look original|combined`, `--light N` in percent and `--texel-gamma`; in the menu under Options, Video, Video Modes). The software
renderer stays as it is and stays the reference.
What retail's 3D-card mode did is in `research/notes/analysis/d3d-mode.md` ("the note" below); **PD**
marks a port decision, a departure from it or something it does not settle.

## 1. Who does what

```
scene.c      which faces, brushes, actors, effects and particles are to be seen, in which order   (both renderers)
gpu/         turns that into vertices, colours, textures and batches; no platform call, testable    (new)
pal.h §10    PAL_Gpu_*: textures, vertices, one list of draws a picture                            (new)
pal/desktop, pal/n3ds   OpenGL 2.1 through SDL; citro3d                                             (new)
```

`scene.c` keeps the choice of brushes, actor choice, effects and the list of see-through things. Where
the software path rasterises, a picture for the GPU goes to `gpu/` instead: `Gpu_Static` (the
BSP, with a walk of its own that looks at no single face), `Gpu_World` (faces that change), `Gpu_Face` (see-through or
cut out), `Gpu_Sprite`, `Gpu_Particle`, `Gpu_Line`. Coverage, depth
outlines, surface baking and the distance guess are not needed and not run.

HUD, console, menus and movies are still drawn by the existing code into an 8 bit picture and laid over the
finished 3D picture as one texture; index 0 stays free. That is retail's own "Blit Overlays" way (note 4.6).
Only the 8x8 tiles that changed are converted again.

## 2. The PAL interface

| Call | |
|---|---|
| `PAL_Gpu_Open`, `_Close`, `_Info` | 0 = there is none; the caller stays with software |
| `PAL_Gpu_Texture(w, h, mips, flags)`, `_TextureLoad(t, mip, pixels, rgba)`, `_TextureFree` | 8 bit in, the table says colour and alpha; the backend chooses its format and order of texels |
| `PAL_Gpu_LightTexture(w, h, bytes)` | 8 bit grey, all at once |
| `PAL_Gpu_Lasting(corners)`, `PAL_Gpu_Vertices(n)`, `_Indices(n)` | corners that stay; room for this picture's |
| `PAL_Gpu_Show(picture)`, `_Wait` | everything of one picture at once: view, lights, gamma, draws, overlay. On the 3DS the second core hands it to the chip while the game goes on |

One vertex format, 28 bytes: position (3 floats), texture place (2 floats), light place (2 x 16 bit), colour
(4 bytes). A draw: a range of indices, texture, light texture, blend (`SOLID`, `CUT`, `BLEND`), light
model (`LIT`, or `PLAIN` = the colour is final), shift of the texture place (liquids), a bit for each moving light. When a chip
takes fewer lights for a draw than reach a face (3DS: 8), the strongest at the face's nearest place stay.

## 3. Light

The formula is the note's: `L = static + dimmers + sum(rgb * (1 - d2/R2))`, then `clamp(L, 32, 255)`, then the
gamma table, then `texel * L / 255`. Texels and overlay without gamma, as in retail.

| Part | Original look | Combined look (PD) |
|---|---|---|
| Static | corner colours after the stretch, spread per triangle; triangles cut as in note 5 | the corners' hue, the lightmap's brightness |
| Dimmers | added to the corner colours on the CPU, for the few faces that have one, when they change | the same |
| Moving lights | **per pixel (PD)**, same formula, at most 8 of the 16 for a batch, the strongest first | the same |

- **Combined look**. The corner's hue is its colour with the largest channel at 1. A lightmap sample is turned into
  brightness by a curve that is learnt from the map itself: for each stored value the mean brightness of all corners that
  lie on a sample with it, made rising. A texel of the light texture is that brightness over the mean of the hue at its place, so
  light has the hue of the "original" look and the lightmap's shadows and pools. At 255 the texel ends, not a channel: too
  bright means darker by one factor, never another colour. Tried and dropped: corner colour x lightmap over its own mean
  (pools inside a face with dark corners stayed dark). Faces with a dimmer have no light texture and look like "original".
- **Brightness**. 100 % light is the original's 3D mode, which is darker than its software mode for two reasons: its light, and textures
  without GAMMA. `--light N` multiplies all light before it is cut at 255; alone it does not reach the software picture, since a pixel
  is never brighter than its texel. `--texel-gamma` sends the textures through GAMMA too. Mean brightness, look "combined":

  | | Software | 100 | 450 | 170 with `--texel-gamma` |
  |---|--:|--:|--:|--:|
  | NUCLEAR | 52.8 | 31.1 | 39.2 | 53.3 |
  | SEWER | 47.2 | 23.8 | 49.5 | 47.4 |
  | MISSION, street and yard | 47.8, 46.1 | 19.8, 17.3 | 30.8, 27.1 | 31.4, 29.8 |

  MISSION stays darker: its light is deep blue and red, and colour costs brightness.
- The light textures hold each face's samples side by side, one byte each. A sample lies on a cell corner, so a
  face needs no border.
- **Nothing is rebuilt when a light moves**: position, radius and colour are uniforms. The software renderer's
  baking (its worst frames) is gone. A new GAMMA value is a new table, no more.
- Per pixel on the PICA200: its lighting unit computes the light's distance for each pixel and looks the
  falloff up in a table; the highlight term without its own table is `rgb * falloff`, without the
  angle to the surface. That is the formula. The sum is a second colour that the combiner adds. Flicker and "3D
  only" lights as in the note; brushes are not lit by moving lights, as in retail.
- The PICA's combiner has no table for the gamma after the sum. There it is a straight line fitted to it (PD); the
  desktop does it exactly.
- **Prepared textures** (`gpu_pack.c`, PD): a pack beside the game's own files replaces wall and floor textures by their names, in full colour;
  the maps' coordinates stay those of the original's size. GAMMA goes through each texel on the desktop, through the blocks' colours on the
  3DS. No `.TBL` ever touches these textures, so one picture for each is enough. Black (index 0) is a hole on faces with FF_COLORZERO, on
  see-through ones and on all of brushes, elsewhere it is black: ETC1A4 for the 289 textures that need it.
- `blackandwhite` (a remote monitor's picture, note 4.7): only the green channel of the world is written.

  In the menu "Light" has two steps: "Original" is 100 %, "Bright" is 165 % with GAMMA for the textures (PD). "Shadows" is the look: "Original"
  or "Fine". Both start at the second; a `userdef.cfg` from before 2026-12-24 keeps the old values it holds. The choices are the variables `gpu_renderer`, `gpu_shadows`, `gpu_light`; they are saved with the settings and hold from the next
  picture on. `--renderer` and `--look` hold for one run and are not saved, unless the entry is then changed
  in the menu. Without a chip the software draws; the menu goes on showing what is chosen and saved, with a line below that says
  that there is none, and the choice can be taken back.

## 4. Geometry, order, depth

- At level start all faces go into one buffer, with ready index lists and a batch for each state (texture, light texture).
  Each picture walks the BSP by boxes, near to far, and adds the indices of what it finds to its batches: 50 to 200 draws. Brushes that
  stand where they stood go with them. Faces that move, glow, have a new texture or a moving light go their own way.
- Order as in the note: solid world and brushes, solid actors (cut at index 0), particles, then the
  see-through faces, blended actors and shadows in the list order that `scene.c` already makes, then the overlay. Depth
  test "not farther", always written. Alpha 150 and 100 of 255; shadows black at 150.
- Projection as in the note (near 20, far 32020). Sizes 400 x 240 on the 3DS, the window's on the desktop. On a screen wider
  than 4:3 (3DS, 5:3) things keep their shape and the picture shows more at both sides (PD).
- Textures: the mips of the TEX (four; fewer when a side would fall below 8 texels), chosen by the GPU for each pixel and blended (PD; not blended on the 3DS, where that cost 2.5 ms of a picture in 3D; retail: one of three
  mips for a whole face). They repeat, except for what `CLAMP.TXT` names (PD: retail lost that). Warped liquids:
  8 ready frames and a shift, as in retail. Those that are a row of pictures (teleporter, monitor) show number `round(speed * t)`,
  half a picture's time ahead of the software, as measured on the original.
- What finds no room is not lost for the level: a sprite's or a liquid's picture is asked for again with the next picture (until then the
  map's own texture stands in for the liquid). Without room for a page of light its faces have the light of their corners. A picture
  that cannot be begun at all is black under the overlay, never the last one again.
- Sprites: the light of the note's section 4.3 (floor's corners, moving lights). A light counts when its flickering radius reaches the
  actor's origin; a glowing sprite then gets 50 instead of 150. How much the light itself adds goes by the plain radius
  and the sprite's middle.

## 5. Memory on the Old 3DS

| | Largest map | |
|---|--:|---|
| Textures with mips, 16 bit (5551) | 5.9 MB | DOWNTOWN; all made at level start |
| Light textures, 8 bit | 2 MB | 1.4 million samples (MDEPOT) in two of 1024 x 1024; none in the "original" look |
| Corners that stay | 1.6 MB | 59465 (CAMPUS), 28 bytes each |
| Sprite pictures, 16 bit | 4 MB | the oldest go when there is no room; with 2 MB MISSION made seven anew for every picture |
| Two pictures' own corners and indices, overlay, commands | 1.9 MB | |
| Colour and depth, 400 x 240 | 0.8 MB | video memory |

5.4 MB of video memory are left for textures; the rest goes to linear memory, whose heap is 14 MB now instead of 4. That holds for the
software renderer too, which does not miss them. The log says at each new map what is free.

At a change of level the old map's textures are given back before the new ones look for room. Before that rule they lay side
by side, and in the whole recorded game 1.0 MB of linear memory was left at the worst (ZOO, TRANSIT, DOWNTOWN). In a run through
CAMPUS, ZOO, TRANSIT, DOWNTOWN, COLOSSUS, MISSION and MDEPOT it was 6.6 MB afterwards. On `8650fa3` DOWNTOWN alone (run 6 of `HARDWARE-TEST.md`) leaves 53 KB
of video memory and, at the least, 5.7 MB of linear memory; COMPANY 965 KB and 6.8 MB. The ordinary heap had 44 to 52 MB free of 81 over the
whole game; **Azahar gives more than an Old 3DS has**, whose 64 MB hold everything.

Texels go to video memory by way of 64 KB in two halves; nobody waits for the chip's "copied" event, since citro3d begins a copy
only when the one before it is over.

## 6. What it costs on the Old 3DS

**On a real one**, `1c05d92`, the whole recorded game: 21.7 ms a picture in the median; the chip itself takes 9.2 on average and 22.3 at most, beside
the game. All figures, and what the emulator hides: `PORT-3DS.md`, Performance. The table below is older and from the emulator.

Milliseconds a picture in Azahar with an earlier build (`5df780a`; `8650fa3` in `PORT-3DS.md`), at the four places of `spots` on each map, standing and turning while shooting. **The game's
processor only: Azahar does not model the chip's time**, so this is no frame rate. The log says at
the end how long the chip took; in the emulator that number means nothing.

| | Software: mean, worst | GPU, combined: mean, worst |
|---|--:|--:|
| COMPANY | 27.1, 56.6 | 15.5, 26.1 |
| PRISON | 25.9, 58.3 | 10.8, 21.0 |
| BAMC | 30.2, 45.3 | 16.0, 27.7 |
| MISSION | 26.3, 54.0 | 14.6, 27.5 |
| SEWER | 22.5, 72.2 | 6.8, 16.1 |

What is left is mostly the game (scripts, motion: 5 to 12 ms), then finding faces (2 to 7) and sprites (1 to 5).

The whole recorded game with the chip, an earlier build and the recording of that day, 68578 pictures: mean 18.5 ms, by level 12 to 22, with 3 to 5 ms of measuring in it; 1.7 % of the
stretches of 60 pictures were over 33.3. MDEPOT alone took 29.7: its liquid's texture was thrown out of the full zone and
read again twice a picture, only for its size. The size is kept now, and finding faces there takes 2 to 3 ms instead of 13.

## 7. State

| | |
|---|---|
| Against the original (note, 8.1; its cameras, 1024 x 768, without sprites and status bar) | mean difference 0.7 to 1.4 of 255 at five places, look "original" |
| 3DS against desktop | 2.8 to 2.9 of 255, nearly all of it the panel's 5-6-5 bits; straight line for gamma |
| Done | world, brushes, liquids, sprites, shadows, particles, lines, moving lights, overlay, menus, both looks |
| Not measured on the original | names over players, 2D by quads, a separate screen flash (none was found in its code) |
| On a real Old 3DS | the same pictures as in the emulator but for rounding; textures in both kinds of memory work side by side (`gpu-chip.md`, M4) |
| Open | names over players (network games only) |

Tests without a GPU: `gpu/tests/gpu_light_selftest.c` (stretch, triangles, light, hue and brightness, places in the light
textures), `gpu/tests/gpu_scene_selftest.c` (a chip that only writes down what it is given: every face once, with the right
state; the walk against the software's; sprites, liquids, brushes), `pal/tests/texels_selftest.c` (order of texels for the 3DS).
