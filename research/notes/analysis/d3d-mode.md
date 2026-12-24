# The 3D-card (Direct3D) mode of Take No Prisoners

Written 2026-12-23 from `tnp.exe` (disassembly and decompilation) and the 23 shipped maps.
Drafted by Claude Opus 5.6. **Not yet checked by a second model** (project rule).

Marks: **P** proven (read in the machine code or measured in the data), **I** inferred, **U** unknown.
"3D" = Direct3D mode, "SW" = software mode. Addresses are virtual addresses in `tnp.exe`.
Later the same day the original was run in its 3D mode and measured; section 8.1 says what that confirmed.
Mark **M**: measured on the running original.

## 0. The answer in short

1. The 3D mode **does not use the lightmaps at all**. They hold one grey byte per sample. (P)
2. The maps hold a **second set of light: one RGB colour for each corner of each face**. The 3D mode
   draws with these: texture x corner colour, spread over the triangle (Gouraud), one pass. (P)
3. This light **is coloured in 22 of the 23 maps**. All but `KAW1` have it. (P)
4. The loader **stretches the contrast** of these colours for each map before use (section 2.2).
   Without that step the picture is wrong: much greyer. (P)
5. Moving lights add their colour to the corners, up to 16 at a time. The colour is in the upper three
   bytes of the light's number: `0xRRGGBBii`. (P)
6. First test level: **NUCLEAR**, at (-2522, 1737, -264): red, green and yellow walls in one room.
   For the single-player start of a level: **MISSION** (section 7).

## 1. How the mode is chosen, and what differs in the code

| Step | Where | What |
|---|---|---|
| List of modes | 0x403860, 0x40cb80, callbacks 0x40c450, 0x40b8d0, 0x40c090 | Asks DirectDraw for all drivers, their Direct3D devices and screen modes. Shapes near 4:3 or 16:10 only (0x40c090). Large modes are always taken; `-bigmodes` is read, but the call passes a constant in its place (0x4038a6). (P) |
| Which devices count | 0x40b8d0 | A hardware device must do RGB colour and RGB Gouraud shading. It notes: alpha blending, `MODULATEALPHA`, linear filter, "square textures only". Direct3D devices that are only emulated are left out (0x40cb80 gets 0 for that switch), so a "D3D" mode is always a real card. (P) |
| Depth of colour | 0x40c090 | 3D modes are 16 bit only, SW modes 8 bit only. (P) |
| Name of a mode | 0x40d080 | Starts with "D3D " for the primary display's 3D modes, or with the driver's name on another card. Bits: 2 = D3D, 4 = emulated (never offered), 8 = alpha, 0x10 = filter, 0x20 = Mode X, 0x40 = window, 0x80 = alpha compare or transparent textures. (P) |
| Player's choice | menu, `vid_setmodebydesc "name"` 0x482130, `vid_setmode n` 0x482010 | (P) |
| Default | 0x40d450 | The narrowest 8 bit mode, so always SW. (P) |
| Start of the mode | 0x4a4310, 0x403920 | Sets **`DAT_00692720`**: 0 = SW, 1 = 3D. It fails with less than 500000 bytes of texture memory (0x47f170) and goes back to SW. Then all textures are made (0x493b80). (P) |

`DAT_00692720` is the only switch. Its readers that matter for the picture:

| Function | What it does in 3D mode |
|---|---|
| 0x48d890 | Per face: same visibility test and span list as SW, then 0x48db90 instead of the span drawer 0x499780. Mip distances doubled |
| 0x48db90 | **Face to triangles with light**. The heart of the matter |
| 0x491000 → 0x48e520 | Sprite, shadow |
| 0x486b90 | Collects moving lights; other radius, takes coloured ones too |
| 0x48ca50 | Particles as triangles |
| 0x492270, 0x492820 → 0x491fb0 | Lines (beams, chains) as thin quads |
| 0x493b80 → 0x4a4610 → 0x403c00 | Uploads textures |
| 0x487050 | Names and "talk" signs over players, with depth |
| 0x4a4640 | Palette change: **does nothing in 3D** |
| 0x486670, 0x484a40, 0x4848e0, 0x484640 | No frame buffer or SW depth buffer to clear or set up |
| 0x43e280 | Screenshot writes no pixels from the SW buffer |

2D drawing has a second switch, `DAT_0051b834` (section 4.6).

Direct3D is version 2/3 with execute buffers and ready-projected vertices (`D3DTLVERTEX`: x, y, z,
1/w, colour, specular = 0, u, v). No Direct3D lights, materials or matrices do any work. (P)

## 2. Light

### 2.1 What a map stores

| Data | Format | Used by |
|---|---|---|
| Lightmap | 1 byte per sample, 16 units apart, halved at load, run-length packed (0x493f00) | SW only |
| Dimmer lightmap | 1 byte per sample, halved | SW only |
| **Corner colours** | `nV` x 3 bytes R, G, B in the face record, right after the corner numbers | **3D only** |
| **Dimmer corner colours** | `nDimmers` x `nV` x 3 bytes, after the negative dimmer count | 3D only |

Record layout: `formats/vbm.md`. Colour `j` belongs to corner `j` of the file. The loader turns the order
of both lists round in the same way (0x494a04, vertices just before), so the pairing stays. (P)
That settles port decision PD-11 in `src/engine/map/map.c`: byte order is R, G, B, not turned round;
the port's `vertexColors` and `dimColors` can be used as they are.
FACIFY makes both sets from the same light sources. Lightmap and corner brightness go together
(correlation 0.78 to 0.92 on five maps). 51,51,51 is FACIFY's "no light" and by far the most common value.

### 2.2 Contrast stretch at load (0x494a04 to 0x49534f) - P

Done once for each map, over the plain corner colours of **all** faces (brush faces and faces without a
lightmap too), whatever the mode. Not over the dimmer colours. All arithmetic is in integers.

```
hist[0..255] = 0
for each corner colour:  hist[(R+G+B)/3] += 1
k = index of the largest entry (the first one, if equal)
hist[k] = 0;  hist[k] = largest entry of what is left       # the crowd at 51 must not count
sum = 0;  for i in 0..255:  sum += hist[i];  lut[i] = sum
for i in 0..255:  lut[i] = lut[i]*255 / (sum+1)
every R, G and B of every corner = lut[old value]            # each channel by itself
```

It raises contrast and **saturation** a lot, because each channel goes through a steep curve by itself.
NUCLEAR: 51 → 15, 64 → 77, 96 → 173, 128 → 216, 255 → 254. So (123,51,51) becomes (212,15,15).

### 2.3 Light of a face corner (0x48db90) - P

Calculated again in each picture, for each drawn face, in floating point:

```
c = corner colour after the stretch            (175,175,175 if the face has none)
for each moving light that reaches the face:   # section 2.4
    d2 = distance(light, corner)^2
    if d2 < R*R:  c += light.rgb * (R*R - d2) / (R*R)
for each dimmer of the face:
    c += dimmer.intensity * dimmer corner colour
each channel: c = max(c, 32);  round;  clamp to 0..255;  c = gamma[c]
c = c AND colour mask                          # section 4.7
alpha = 150 if flag 2,  else 100 if flag 4,  else 255
```

* 32 is `vp_ambientlight` (`DAT_006b61d0`, set 0x4842c6). It bounds **each channel**, so a deep red is
  never purer than (r,32,32) before gamma.
* `gamma` is the table at 0x6b6240, made by 0x482350 from GAMMA (0.8), BRIGHTNESS and CONTRAST (0.5).
  It is the table that the port has in `Tex_PresentPalette`. With the defaults 32 → 48, 64 → 84, 128 → 147, 255 → 254.
* Direction of a face to a light does not count. No shadows, no test for walls between.
* Dimmers: names, rates and swing as in SW (0x484480, 0x486670). Shipped are only `DIM_GLOW` in COMPANY
  (260 corners) and GENERATE (408), all grey.

### 2.4 Moving lights

Same list as SW: the first 16 actors, in slot order, with flags 0x80000000 (in use) and 0x20000 (0x486b90). A light counts only if its radius
is over 0, its number is not 0 and its box touches the map's grid. They light world faces
in the 256-unit grid and sprites; **brush faces (doors, lifts) are not lit**, as in SW, because the grid is filled
with the faces of the BSP only (0x493f00, calls to 0x496ad0). Differences: (P)

| | SW | 3D |
|---|---|---|
| Flag 0x100000 | light is left out | light is used |
| Radius for faces | the actor's number `r` | `r*1.5 + n`, new in each picture: `n` random -32..31 if `r*1.5 <= 150`, else -128..127. **This is the flicker** |
| Strength | low byte of the number ("intensity") | not used by 3D |
| Colour | none | upper 24 bits; if they are all 0 it is set to white (255,255,255) |
| Left out if | radius <= 0 or number 0 | radius after flicker <= 0 |

`r` reaches the drawer cut to steps of 16, rounded down, **in the local game too**: the client draws from what it reads out of
the message (0x41b8d0), never from the server's actor. (M: 10 → 0, 20 → 16, 92 → 80, 100 → 96, 200 → 192, 500 → 496.)
The script table below gives the scripts' own numbers.
A face is reached if its box touches the box of the light and its plane is not farther than R.

**The number** (actor +0x150, client +0x48) is `R<<24 | G<<16 | B<<8 | intensity`. The primitive
`setIntensityColor(actor, intensity, R, G, B)` (0x45c200) packs it and sets flags 0x120000, so such a light
exists **only in 3D** until the script takes flag 0x100000 away. Actor +0x14c (script field 0x53) is the radius. (P)

All colours in `SCRIPTS.RPC` (P; "both" = the script clears 0x100000, so SW shows the light too):

| Script routine | i | R, G, B | r | |
|---|--:|---|--:|---|
| MakeExplosion | 20 + 20 x size + random to 40 | 200,120,40 | same rule | both |
| SetFlashProperties (muzzle flash), by the flash's animation: 146, 147, 148, 153 | 60, 70, 100, 80 | 200,200,200 | 100 | both |
| - anim 151 | 60 | 200,0,0 | 100 | both |
| - anim 158 | 90 | 0,200,0 | 100 | both |
| - anim 150 | 50 | 0,0,200 | 100 | both |
| - anim 157 | 90 | 200,100,0 | 100 | both |
| - anim 156 | 200 | 150,150,200 | 100 | both |
| - anims 154, 155 | 120, 60 | 200,50,50 | 100 | both |
| - anim 152 | 100 | 200,200,100 | 100 | both |
| a_TempFlame, i_molotov_flame / i_molotov_thrown | 100 / 80 | 200,140,40 | 80 / 32 | 3D |
| w_flame_thrower_fire | 100 | 200,200,40 | 64 | 3D |
| FireRocket | 128 | 200,100,0 | 64 | both |
| FirePlasma (4 kinds), w_plasma_explosion | 100-250 | 200,125,50 | 64, 128, 92, 128; 256 | 3D |
| MakePlasmaNuke | 250 | 200,100,50 | 200 | both |
| FireTachyonShot | 250 | 150,150,200 | 128 | both |
| FireMPulseShot | 200 | 150,150,200 | 100 | both |
| w_laser_shot, MakeLaserBounceG, MakeLaserHitG | 200 | 200,0,0 | 64 | 3D |
| mounted_laser_shot | 100 | 200,0,0 | 128 | 3D |
| w_gauss_spark | 100 | 0,50,200 | 64 | 3D |
| w_grenade_radiation / zgren_ai | 100 / 200 | 0,200,0 | 64 / 128 | 3D |
| w_shadow_shot | 100 | 200,100,0 | 80 | 3D |
| i_gas_gren_gas | 120 | 160,200,80 | 96 | 3D |
| i_rocket_net_proj, AttachRNetChain / MakeRNetExplode | 80 / 200 | 200,200,80 | 96 | 3D |
| CreateBarrier | 80 | 40,200,80 | 96 | 3D |
| i_override_attached | 160 | 50,120,200 | 96 | 3D |
| AddFlareToCarry (flare) | 250 | each 75 + random up to 175 | 128 | both |
| AddAntiGravFlares | 150 | 0,100,200 | 96 | 3D |
| TurnOnRadShield | 120 | 80,200,80 | 96 | 3D |
| i_energyshield_in_use | 250 | 0,0,250 | 96 | both |
| i_dome_crystal_in_world | 200 | 200,0,0 | 160 | both |
| i_dome_device_in_world | 200 | 200,50,150 | 128 | both |
| DemoPakInworldAI | 200 | 200,0,0 | 64 | 3D |
| n_tempCrystal | 250 | 0,0,200 | 64 | 3D |
| MakeTempCrystal / MakeSaberResidue2 | 250 | 0,200,0 / 0,250,0 | as before / 32 | 3D |
| playerInitAttack (one weapon) | 100 | 0,200,0 | 96 | 3D |
| KillCreature (one kind of death) | 150 | 80,200,120 | 96 | 3D |
| Mystic_Init / Cultist_Init | 100 | 0,0,200 / 0,200,0 | 96 | 3D |
| Colossus_Init | 150 | 200,150,40 | 128 | 3D |
| NuclearRodAI | 200 | 200,150,150 | 500 | both |
| CTC crystals and goals: blue / green / third goal | 250 | 0,0,250 / 0,250,0 / 250,50,225 | 128, goals 256 | 3D |
| `Glow(radius, intensity)`: fragExplode, w_rocket, w_crocket | given | none = **white** | given | 3D |

Animation 149 sets no light. Which weapon has which animation was not looked up.

### 2.5 The lightmap as a texture

There is none. No light texture, no second pass, no update of a light texture. `MungeTexture` 0x4a05e0,
which lights the SW surfaces, has one caller, the SW drawer 0x499780. (P)

How it combines (render states set in 0x40b5b0, P): Gouraud shading; texture blend `MODULATEALPHA` if the
card has it, else `MODULATE`; so

```
pixel = texel * colour / 255        (never brighter than the texel: no doubling, no overbright)
```

The code has a branch for an emulated card (flat shading, texture copied, no light), but such a mode is never offered.

## 3. Textures

| Matter | 3D mode | |
|---|---|---|
| Source | the 8 bit TEX, each mip by itself, turned to RGB through `VAMPIRE.PAL` | P |
| Gamma | **not** applied to texels. The mode is set with the raw palette (0x482010 → 0x47e660 → 0x403920), later changes are ignored (0x4a4640). Only corner colours, particle and line colours go through the gamma table. GAMMA works by the light alone | P |
| Index 0 | alpha 0 and black in every texture (all three makers of textures, 0x403c00, 0x4046b0, 0x404be0, ask for kind 1, the kind with a see-through index 0); all others alpha 255 (0x431870) | P |
| Where index 0 is see-through | faces with flag 0x80000, **all faces of brushes** (0x498200 gives each of them 0x80000), faces with alpha < 255, all sprites. In a plain face it is drawn **black** | P |
| Format | with Wine's driver A1R5G5B5, each channel cut to 5 bits without rounding (M). The rule: the card's best RGB with at least 4 bits a channel and 1 bit alpha, or paletted if offered (0x4050f0, 0x4051c0) | P |
| Size | sides 16, 32, 64, 128, 256. Others are resized by picking single texels, no smoothing (0x405580, 0x431870) | P |
| Mips | the TEX file's own mips 0, 1 and 2 as separate textures; mip 3 is never used (0x493b80) | P |
| Choice of mip | one for the whole face, by its nearest corner in view depth `w`: 1 from 500, 2 from 1000. Walls (flag 0x4000): 320 and 640. The loader sets that flag itself (0x496994 to 0x496a22) for faces with abs(normal.z) < 0.0001; brush faces lose it again (0x498200). M. That is twice the SW distance (`vp_mipdist` 250, `vp_mipdistwall` 160, 0x48d890) | P |
| Filter | linear inside a mip, if the card can; no blending of mips | P |
| Edge | faces repeat, sprites clamp: render state 3, `TEXTUREADDRESS`, 1 = wrap or 3 = clamp, set with each texture (0x43a4c0). (States 5 and 6, `WRAPU/V`, are something else and are 0.) M: faces repeat. The U/V clamp of `CLAMP.TXT` is passed on but dropped at 0x403c00, so it has no effect | P |
| Perspective | corrected | P |
| TRANSTBL, colormap, tint of a face | not used. Real alpha instead | P |
| Sprite tint (`tables\*.tbl`) | the 8 bit picture is changed through the table and uploaded as another texture (0x48e520) | P |

Texture place of a corner `p`, `d = p - surfaceOrigin` (0x48e2e5):
`u = dot(texsys.m, d)/width + originU`, `v = dot(texsys.n, d)/height + originV`. (P)

**Liquids** (`LIQUID.TXT`), face flag 8:

* Warped kinds (mud, oil, sludge, nitro, acid, ...): **8 ready-made frames** of the warp are uploaded
  (0x493b80: phase = frame x 8; the sine table has 128 entries and 64 of them are a full turn). Frame = `(round(2*speed*t) & 127) >> 4`
  (0x48628e), so it runs as fast as in SW. Texel (x,y) of frame f is the picture's texel
  `(x + (amp*S[(y+8f)&127] >> 16), y + (amp*S[(x+8f)&127] >> 16))`, wrapped, with `S[k] = round(65536*sin(k*PI/32))`. (P, M)
  SW warps anew in each picture. So the 3D warp is coarser in time. (P)
  Texture place of the warped kinds: `u = dot(m,p)/(2w) + fmod(scrollU*t*2/w, 1)/2`, `v = dot(n,p)/(2h) + fmod(scrollV*t*2/h, 1)/2`,
  with `m`, `n` as in the file and `p` the corner itself: **no surface origin and no originU/V** (the loader clears
  them, end of 0x493f00). The picture is twice as large as on other faces. A scroll jumps back after each half picture. (P, M)
* Frame kinds (teleporter, monitor, ...): one texture per frame, plain texture place, frame = `round(speed*t) mod count` (0x4860f4). (P, M)
* Mip 0 only. They **are lit** by the corner colours. (P)

## 4. Everything else

### 4.1 Render states

Set once (0x40b5b0): depth test LESS OR EQUAL, **depth write always on, also for see-through things**;
cull counter-clockwise; dither on; Gouraud; specular colour of the corners 0; fog never switched on; alpha test function GREATER, reference 0. (P)

| State set (0x43a620) | Blend | Alpha test |
|---|---|---|
| 0 | off | off |
| 2 (1 is made into 2, 0x40b190) | source x alpha + screen x (1 - alpha) | on: alpha > 0 |
| 3 | exists, no user found | on |

A card without alpha blending gets a dot pattern instead (stippled alpha). (P)

### 4.2 Order in a picture (0x486670)

1. Clear depth; the colour is cleared only while a map loads or no level is shown (0x480a10, 0x403d30; seen: where no face covers the screen, the
picture before stays). 2. World faces front to back through the BSP, then solid actors and brushes.
3. Particles (0x48ca50). 4. See-through faces, blended sprites and shadows, sorted from far to near by height
and plane (0x493970, the same list as SW). 5. Signs and names over players. 6. 2D. (P)

### 4.3 Sprites (0x48e520)

A quad in the world, the same corners as SW, z tested and written, state 2, texture clamped.

| Sprite | Colour | Alpha |
|---|---|---|
| Plain | light, see below | 255 |
| Flag 0x200 | 205,205,205, **no light** | 150 |
| Flag 0x1000 | 205,205,205, no light | 100 |
| Flag 0x10, pulsing | grey `100 + 64*sin(PI*fmod(t,2) + 0.349*slot)`, no light (0x4913ab) | 255 |
| Shadow | 0,0,0 | 150 |

A shadow is the same picture once more, in the sorted list of see-through things, at (x + h/8 + 4, y - 3 - h/6, z - h + 3), where h is
the height over the floor (0x493560); none over liquids or without a floor. (P, M)

Light of a plain sprite, at its middle `q`:

```
face under the actor (0x483ac0), corner colours c_j at p_j, dimmers added:
    c = sum(c_j / |q-p_j|^2) / sum(1 / |q-p_j|^2)      # or c_j itself, if closer than 1
no such face:  c = 150,150,150
flag 0x400000 (glowing):  c += 150, or only += 50 when a moving light is within its flickering R of the
                          actor's origin (the mask of 0x486b90; tested at 0x48eae2), whatever it adds itself
each moving light within R (section 2.4, with flicker) of the actor's origin AND d2 < r*r, r the plain radius, d from `q`:
    c += light.rgb * (r*r - d2)/(r*r)
then as for corners: max(32), clamp, gamma, mask.  One colour for the whole sprite.
```
(P)

### 4.4 See-through faces

Alpha 150 (flag 2) or 100 (flag 4), state 2, texture x corner light. SW draws them through TRANSTBL without
light. (P) Faces without flags 2 and 4 but with 0x80000 are drawn in state 2 with alpha 255: cut out, not blended.

### 4.5 Particles and lines

* Particle: with the centre at (x+0.5, y+0.5) and half size `a`: below `a` = 2 a triangle, **point up**: (x-a, y+a), (x, y-a), (x+a, y+a);
  from 2 on six corners: (x, y-a), (x+a, y-a/2), (x+a, y+a/2), (x, y+a), (x-a, y+a/2), (x-a, y-a/2). (P, M) It has no texture; colour from
  the palette index of 0x48cfc0 through gamma, no light; half size = `1.5*S/w`, held to 0.5..4 pixels.
  `S` is 480 for effects 6, 7, 0x0d, 0x19, 0x1c, 0x1d, 0x2d, 0x2f, 0x30, 0x31; 320 for 4; else screen width / 4.
  Alpha is 128 for these (and 0x0a, 0x11), but 255 for 0x0d, 0x31 and all others. (P)
* Line: the quad between the line A-B and its copy moved by `(-k*g, k*dx)`, `dx = Bx-Ax`, `k = 2/sqrt(dx*dx + g*g)`, in pixels from
  the middle of the screen, y down. A right angle would need `g = By-Ay`, but the code takes **`g = Bx-Ay`** (0x492152 to 0x492158 reads the
  wrong word). So the copy is 2 pixels away in a direction that depends on the place on the screen, and lines come out
  1 to 2 pixels wide, to one side. (P, M) For a new renderer 2 pixels are good enough. Palette colour through gamma, alpha 255. SW lines with flags 0x200 and 0x1000
  blend, **3D lines do not** (0x491fb0 does not look at the flags). (P)

### 4.6 Status bar, menus, text

`DAT_0051b834` chooses in every `DR_...` function (0x434510 to 0x4394d0) between two ways:

| 0: textured quads | 1: copy ("Blit Overlays") |
|---|---|
| each picture is a texture; z = 0; colour palette 255; alpha 255, or 150 / 100 for the blended ones | drawn by the SW code into an 8 bit picture, turned to 16 bit through the raw palette and copied over the finished 3D picture; index 0 stays free (0x40a2f0) |

Menu "Blit Overlays": AUTO (`d3d_blit2dauto` 1) copies unless the card reports alpha blending together with bit 0x80
(alpha compare or transparent textures); ON and OFF = `d3d_blit2d` (0x4a4310, 0x4a4680). (P)
Pictures wider than 256 are cut in two halves (0x434140). (P)

### 4.7 Screen flashes and palette effects

* `blackandwhite 1` (0x482550; it is the picture of a **remote monitor**: `RemoteMonitorThink` sets bit 2 of the player's powers with
  `setPower`, and 0x41b220 makes the command of it; the IR goggles are bit 1, below; the mask is on faces, sprites, shadows, particles and lines): the status panels are hidden (0x41cd00). SW shows a grey palette. 3D sets the colour mask
  `DAT_006bc4a8` to 0xff00ff00: **only green light is left**, so the world is green. 2D is not changed. (P)
* **IR goggles** (`TurnOnGoggles`, power bit 1; 0x486ac0, both modes): an actor with flag 0x80000 is drawn with sprite tint 9 (`redtint`) and
  the glowing flag 0x400000, and is seen even if it has 0x1000000, "only through the goggles". Nothing else changes. (P)
* Every other palette change has no effect in 3D (0x4a4640). No separate screen flash was found. (P / U)

## 5. Geometry

Same camera, same faces, same corners as SW. (P)

```
x = cx + rx/w * fx,   y = cy - ry/w * fy        fx = width/vp_fov (1.5), fy = fx * (height/width)*4/3
z = 1.000625 - 20.0125/w                        near 20, far 32020
rhw = 1/w
```

* `cx`, `cy` are width/2 and height/2; SW has them half a pixel less.
* World faces are clipped to the view's planes, corner colours too (0x48f810); clipped brush and sprite likewise.
* Triangles: **not a fan**. The loader cuts corners off, one by one, always the one whose triangle with its two
  remaining neighbours is largest; of equal ones the first (0x496267 to 0x4963e7, list at face +0x30). It counts in its own corner
  order, which is the file's order turned round. This matters, because colour is spread per triangle: the
  port's fan (`triangleIndices`, PD-11) gives other colour runs inside faces with 4 or more corners. (P, M)
  "Largest" is decided on rounding, because equal areas are common: with `a = previous - corner`, `b = next - corner`
  as 32 bit floats, the square of the cross product is `x*x + y*(float)y + z*(float)z` in double, and the best so
  far is kept as a 32 bit float. For the last triangle the first corner that beats -1 is taken. Done like this the
  list is equal to the original's in 16876 of 16879 faces; plain float or double arithmetic missed 1666 of 8281.
* A face with more than 61 corners is not drawn. The largest that ships has 32. (P)
* World faces are drawn only if the SW span test finds them visible; for a GPU with a depth buffer this has no effect on the picture. (M: our pictures without that test agree)
* The picture is as large as the mode; the field of view does not depend on the mode.

## 6. What only one of the modes shows

| Only in SW | Only in 3D |
|---|---|
| Fine light: a sample each 16 units, sharp shadow edges and light spots inside large faces | Coloured light, static and moving |
| | The lights marked "3D" in 2.4: lasers, plasma, flames, gas, crystals, enemies |
| Fluent liquid warp | Flicker of moving lights in reach |
| Texture clamp of `CLAMP.TXT` | Smooth textures, real alpha, dither |
| Mip 3 | See-through faces and liquids with light on them |
| Blended lines | A remote monitor's picture is green (SW: grey) |
| Gamma on everything | Gamma on light, particles and lines, not on textures and 2D |

In 3D light is known only at corners, so a muzzle flash in the middle of a big floor lights nothing until a
corner is within R. That is a fault of the original which a new renderer need not copy (section 9).

## 7. Which maps hold coloured light

Method: all face records of `unpacked/MAPS/MAPS/*.VBM` read by a script (`$S/d3d/census.py`, `eq.py`, `near.py`).
"Coloured corners" = largest minus smallest channel over 32 in the file. "Coloured area" = part of the surface
with that difference over 60 after the stretch. (P)

| Map | Corners | Coloured corners | Coloured area | | Map | Corners | Coloured corners | Coloured area |
|---|--:|--:|--:|---|---|--:|--:|--:|
| BAMC | 53387 | 12.9 % | 2.2 % | | MALL | 50765 | 9.6 % | 14.1 % |
| CAMPUS | 59465 | 11.5 % | 11.0 % | | MCC | 49869 | 4.5 % | 3.4 % |
| CATHEDRA | 32943 | 7.6 % | 5.9 % | | MDEPOT | 45414 | 6.1 % | 3.6 % |
| COLOSSUS | 30988 | 6.5 % | 3.5 % | | **MISSION** | 47633 | 16.1 % | 16.6 % |
| COMPANY | 53049 | 5.3 % | 3.3 % | | **NUCLEAR** | 46255 | 19.0 % | 17.5 % |
| **DOME** | 47391 | 17.5 % | 20.7 % | | PRISON | 44699 | 8.1 % | 1.4 % |
| DOWNTOWN | 42934 | 8.3 % | 1.1 % | | PROVING | 41933 | 17.7 % | 10.7 % |
| GENERATE | 27791 | 14.4 % | 4.0 % | | RIVER | 51645 | 4.1 % | 4.4 % |
| ILABS | 30035 | 8.1 % | 2.8 % | | SEWER | 50902 | 7.1 % | 5.8 % |
| KAW1 | 5734 | 0 | 0 | | TRANSIT | 46735 | 9.1 % | 1.8 % |
| KAW2 | 9714 | 19.9 % | 11.6 % | | ZOO | 49700 | 2.3 % | 0.3 % |
| **KAW3** | 5939 | 36.0 % | 53.2 % | | | | | |

Brush faces have colour as well: 5072 of 29611. Dimmer colours: 668 corners, all grey.

Best places (at the feet; add about 64 for the eye in a free view). The share is the coloured part of all surface within 900 units:

| Map | Position | Share | Colours |
|---|---|--:|---|
| **NUCLEAR** | -2522, 1737, -264 | 61 % | red walls, green and yellow doors, neutral floor: the best single test |
| NUCLEAR | 2022, -1463, 18 | 57 % | red |
| **MISSION** | 1203, 1561, 464 | 59 % | blue street, magenta, yellow, red at the end |
| MISSION | 2427, 217, 464 | 52 % | blue, yellow, magenta, red |
| DOME | -365, -2119, 66 | 25 % | red bars, green pillars |
| KAW3 (deathmatch) | -13, -1447, 0 | 74 % | red, some magenta |
| CAMPUS | 2216, -360, -560 | 48 % | green |
| MALL | -640, 992, 130 | 53 % | cyan |
| PROVING | 480, 4736, 706 | 51 % | magenta, yellow |
| RIVER | -1725, -1111, -200 | 55 % | magenta |
| ZOO, COMPANY | | < 20 % | poor tests |

Colour check on NUCLEAR, file values and after the stretch:

| Face | Texture | A corner | File | Stretched |
|--:|---|---|---|---|
| 6606 | Warn01 | -2208, 1560, 8 | 85,54,54 | 145,35,35 |
| 6710 | NPW01 | -2240, 1688, 112 | 123,51,51 | 212,15,15 |
| 11079 | Turb_01 | -2738, 1743, -189 | 210,148,148 | 245,225,225 |

`$S/d3d/nuclear.png` and `$S/d3d/mission_a.png` are pictures made by a small script with the formulas of
this note (static light only, views to 0, 90, 180 and 270 degrees, 90 degrees field of view, no brush offsets
and no see-through faces). They show that the reading makes sense; they are not pictures of the original.

## 8. Open questions

1. Not measured on the running original: names over players, 2D by quads.
2. Cards differed: 16 bit, 4 or 5 bits a texel channel, dither. Which look is "right" is a decision.
3. Effects 0x4efc08 (54 actor effects) draw through the functions above; they were not read one by one for 3D.
4. Users of blend state 3 (0x43a620), and any full-screen flash, were not found. A search by calls only.
5. Which weapon uses which muzzle flash.

### 8.1 Measured on the running original (2026-12-23) - M

The original runs in its 3D mode under Wine 9.0 with a software OpenGL (how: `research/reference/CAPTURE.md`, last part).
Its memory was read, and its picture (1024x768, 16 bit) was compared with a small renderer of ours, made only from
the formulas of this note, with the same camera. Our result was cut to 5-6-5 bits like the original's screen; one step
of that is 8 for red and blue and 4 for green. "Off" is the mean absolute difference, in 0..255.

**Compared exactly, in memory**

| What | Result |
|---|---|
| Corner colours after the stretch (2.2) | NUCLEAR 46255 and MISSION 47633 corners: **no difference at all** |
| Gamma table | GAMMA 0.8 and 0.4: no difference |
| Triangle lists | NUCLEAR 8281 of 8281, MISSION 8595 of 8598 faces with 4 or more corners. A fan differs in 4009 and 4303 |
| Radius of a moving light (2.4), some 400 pictures each | r 64: 64..127, r 96: 112..175, r 128: 65..315. Expected: 64..127, 112..175, 64..319 |
| A light number without colour | becomes 0xffffffii: white |

**Pictures.** Static world:

| View (eye, direction) | Off | Same picture without the stretch | with gamma on texels too |
|---|--:|--:|--:|
| NUCLEAR -2522, 1737, -200, east (1) | 0.9 | 7.4 | 10.1 |
| NUCLEAR, same place, south (1) | 0.7 | 5.6 | 8.3 |
| the same at GAMMA 0.4 (1) | 1.1 | | |
| MISSION 1203, 1561, 528, west | 0.55 | 8.6 (2) | 9.0 (2) |
| MISSION 2427, 217, 528, east | 0.45 | 12.3 (2) | |
| MISSION face 6575 (flag 2, alpha 150) | 0.9 on the face | | |

(1) with whole 8 bit texels; the 5 bit texels were found after it. (2) only where the two differ by more than 12.
Also worse where they differ: no gamma 4.9 against 0.5, no lower bound of 32 6.4 against 0.4 (MISSION west).
Triangle cut: face 5922 off 2.7 with our cut and 11.0 with a fan, face 3611 0.5 and 7.7.

Moving light, held at its smallest radius, at the corners it reaches: number 0x00c80064 r 96 off 0.4 (without the
light 4.2), 0xc8782864 r 96 0.5 (7.1), white r 96 0.7 (10.8), 0x00c80064 r 208 0.4 (4.9). So the light works from corner to
corner only, as section 6 says.

Sprites: the player's picture was put on the blue street of MISSION and compared with itself at flag 0x400000
(ratio of the mean brightness, red / green / blue):

| Case | Measured | Formula |
|---|---|---|
| plain | 0.256 / 0.481 / 0.744 | 0.274 / 0.476 / 0.753 |
| red light, r 128 | 1.115 / 0.481 / 0.744 | 1.145 / 0.476 / 0.753 |
| the same, glowing (+50) | 1.352 / 0.669 / 0.909 | 1.374 / 0.661 / 0.918 |
| light 40,40,200, r 96 | 0.346 / 0.598 / 1.000 | 0.369 / 0.601 / 1.000 |
| flag 0x200, mean colour | 45.8 / 46.5 / 40.0 | 47.3 / 46.9 / 41.7 |
| flag 0x1000, mean colour | 30.4 / 36.3 / 34.4 | 32.9 / 37.3 / 36.7 |
| flag 0x10, range of the pulse | 0.23 to 0.80 | 0.24 to 0.81 |

Remote monitor: red and blue are 0 in the whole picture, with the player, a line and particles in it; green off 0.2.

**Second round** (same day; things were put into the running game through its own drawing functions):

| What | Result |
|---|---|
| Mip, upright world wall 7291 (NUCLEAR) | nearest corner at 312: mip 0; 328 and 632: mip 1; 648: mip 2. Off 0.3 with the right mip, 0.8 and more with another |
| Mip, other face 9857 | 489: mip 0; 505 and 989: mip 1; 1005: mip 2. Off 0.3 to 0.9 against 3 to 5 |
| Face with alpha 100 (NUCLEAR 7227) | off 1.0; as an opaque face 3.9 |
| Acid with alpha 150 (NUCLEAR 1767) | frame 0 and 5: off 1.1; with phase 16 x frame 5.3; opaque 12.2 |
| Opaque acid (COLOSSUS 5588), light on it | off 0.4; without its light 8.1; with phase 16 x frame 12.7 |
| Scrolling acid (COLOSSUS 1512) at two times | off 0.5; without scroll 12 to 13; with phase 16 x frame 3.6 to 5.1 |
| Frame liquid (MISSION 415, `elec0%d`) at two times | the frame of the formula: off 0.6; every other frame 7.5 to 12; without corner light 25.6 |
| Glowing sprite, light with r = 96, R held at 144 | light up to 140 away: +50 (0.474 / 0.662 of the brightness against 0.469 / 0.661); 148 and 160 away: +150 (1.000). The plain radius 96 changes nothing in this |
| Dimmer (COMPANY 7899) at 0, 0.5, 1 | off 0.7, 0.8, 0.7; without the dimmer 0.7, 9.6, 17.6 |
| Particle, half size 1.5 / 1.92 / 3 / 4 | rows from the top 1,2 / 2,2,4 / 2,6,6,6,6,2 / 2,6,8,8,8,8,6,2 pixels; alpha 0.51 for the 128 kinds, 1 for the 255 kinds |
| Lines | place and width as the formula with `g = Bx-Ay` gives; flags 0x200 and 0x1000 change nothing |
| Shadow | leaves 0.40 to 0.45 of the light (1 - 150/255 = 0.41), at the place given in 4.3 |
| `vp_ambientlight 100` | off 0.55 with 100 as the lower bound, 2.4 with 32 |

Limits: this is Wine's Direct3D on a software driver, not a card of 1997. Filter, dither and texture format depend on that.
Wine showed no dither. What the program itself computes (all of the first table) does not depend on it.

## 9. For the GPU renderer

Minimum to be like the original:

1. **Load**: take `vertexColors` (R,G,B, corner order of the file). Cut faces into triangles as in section 5. Build the table of 2.2 for the map over all faces and
   replace each channel. Keep `dimColors` unchanged.
2. **Corner data**: position, u, v, static colour, dimmer colour(s).
3. **Light**: `L = static + sum(dimmer.intensity * dimmer colour) + sum(light.rgb * max(0, 1 - d2/R^2))`, in 0..255.
   `R = 1.5*r + random` per light and picture (range in 2.4), `r = radius & 0xff0` (also in the local game). At most 16 lights, slot order.
   Colour = `number >> 8`; 0 means white. Take **both** kinds of light, with and without 0x100000. Not on brushes.
4. `L = clamp(L, vp_ambientlight, 255)` per channel (32 unless the console changes it), then the gamma table (Tex_PresentPalette's curve, a 256-entry lookup).
5. **Pixel** = texel (raw `VAMPIRE.PAL`, no gamma) x L / 255. Alpha = 1, or 150/255 (flag 2), or 100/255 (flag 4).
   To look like a card of the time, cut texels to 5 bits a channel and the screen to 5-6-5; that is a matter of taste.
6. **Texel** index 0: alpha 0. Discard for flag 0x80000 and for all brush faces, for flags 2 and 4 and for sprites; black elsewhere.
7. **States**: depth test <=, depth write on for all; blend source alpha for see-through. Order as in 4.2.
8. **Sprites**: one colour, formulas in 4.3. Shadow black with 150/255.
9. **Particles, lines**: palette colour through gamma, no light.
10. **2D**: over the finished picture, without the light, raw palette.
11. **Remote monitor** (`blackandwhite`): keep only the green channel of every corner colour: faces, sprites, shadows, particles, lines. Not 2D.
12. **Mip**: per face, by the nearest visible corner's depth: 320 / 640 for upright world faces, 500 / 1000 for all others.
13. **Liquids**: 8 warped pictures and their own texture place, section 3.

Port decisions to take, each a departure from the original and to be written down as such:

| Choice | Original | Possible improvement |
|---|---|---|
| Moving light | per corner | per pixel, same formula: no "dead" big floors. Same result at the corners |
| Static light | corners only, coarse | colour from the corners x fine shape from the lightmap, for example `L * lightmap / (lightmap smoothed to the corners)`. Not in the original; needs care where the two differ |
| Filter | linear in one mip per face | trilinear by the GPU |
| Depth write of see-through things | on | keep, or shadows and glass may sort differently |
| Clamp of `CLAMP.TXT` | lost | honour it as SW does |
| Gamma on texels | none | keep, else dark walls differ from the original |
