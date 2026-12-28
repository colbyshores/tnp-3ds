# The HOME Menu's banner

The cover of the comic as a pop-up book: the wall, the explosions, Slade, the title, laser beams, the flying blades and the blue burst are
flat pictures at seven depths. They spring up one after another, once, and stand still from then on; the 3D slider pulls them apart.

| File | |
|---|---|
| `banner.bnr` | what goes into `tnp.cia`: the scene and the sound in one file. Finished, so the build needs no tools for it |
| `banner.cgfx`, `../../banners/SHOTGUN_banner.wav` | the scene (at most 512 KB); the shotgun blast (made from `SOUNDS\SHOTGUN.WAV`, which stays as it is) once, in both speakers together, from the start as the pieces spring up: it plays through the animation and ends at 1.2 seconds, before all of them stand at 1.7 (`tools/banner/sound.sh` makes and checks it). The HOME Menu plays 3 seconds at most |
| `icon.png` | the program's picture in the HOME Menu, 48 x 48, from the game's box |
| `layers/` | the parts of the cover, cut out, with what they covered of one another filled in |

`tools/banner/make.sh` makes `banner.bnr` anew; where everything stands and when it comes is the table `STAGE` in `tools/banner/build.py`.

The cover was cleaned first: the barcode, the Red Orb logo, both stickers, the corner and the line under the title are gone. What was under
them was made up by LaMa (Apache-2.0) and by hand: the two green flashes behind the stickers are drawn after the one that is whole, with
their rays ending where the old tips stuck out. The parts were outlined with Segment Anything (Apache-2.0).

The comic is Red Orb's and Raven's, not this project's: keep this folder out of anything public.
