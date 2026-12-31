# Conformance report

State of commit `8650fa3`, 2026-12-23; the lines on a real console are of `1c05d92`, 2026-12-24. One section per subsystem (PROJECT-SPEC 3.3). Every claim names
its evidence. What nobody checked is listed as such.

† = measured on `8650fa3`, most of it by its test run. ‡ = measured on `ad3479f`, earlier the same day, and not
repeated since. "Software" and "3D card" are the port's two renderers; the software one is what starts by default.

## How to read the ratings

| Rating | Meaning |
|---|---|
| **Retail** | Compared with something the original game or its tools produced: the shipped files, the three shipped recordings (`TC/DEMO1..3.DEM`), or values and pictures taken from the running original (`research/reference/`) |
| **Audited** | Compared with the decompiled program by a second model. The audits are in `research/notes/verification/`. They are readings, not measurements, and some findings turned out wrong |
| **Self** | Tests of this project against its own expectation. Shows that the code does what its author meant |
| **Unverified** | Nobody has checked |

A subsystem usually has parts in several classes. The rating in a heading is for its main behaviour.

## Summary

| Subsystem | Rating | Largest known gap |
|---|---|---|
| Resource, VPK | Retail | - |
| Zone memory | Audited, Self | - |
| Textures, colour | Retail (one frame) | - |
| Maps | Retail | - |
| Collision | Audited | last-bit equality with x87 never checked |
| Renderer, software (default) | Retail (one frame), Audited | see-through faces, liquids and moving lights never compared with a picture of retail's software mode |
| Renderer, 3D card (OpenGL, PICA200) | Retail (static light at five places), Audited | names over players, 2D and the screen flash not measured on the original |
| Scene, visibility | Self | - |
| Sprites, HUD | Retail (one frame), Audited | - |
| Particles, actor effects | Audited, Self | never compared with a retail picture |
| Animation | Retail | - |
| Scripts, VM | Audited, Self | operators on strings and a few other types stop a script; no shipped script does that |
| Entities, world | Retail (level start) | the later course of a level cannot be compared |
| Physics | Retail (speeds), Audited | 14 of 45 compared speeds differ by more than 8 % |
| Camera | Retail (start view) | heights, ceilings and death view not compared |
| Input, key bindings | Audited (partly), Self | default keys differ from retail on purpose |
| Console, settings | Audited (partly), Self | the `+%%name` forms are missing |
| Menu | Audited, Self | multiplayer's Choose Game and Host Options are one screen, without teams, handicap and skill |
| Saved games | Self | own format; retail saves cannot be read |
| PDD | Audited (partly), Self | pictures do not move; no comparison with retail |
| Sound effects | Audited, Self | never compared with recorded retail sound |
| Music | Self | the synthesiser's instruments are the port's own |
| Cutscenes, demo loop | Pictures and sound equal to ffmpeg's; rest Audited, Self | - |
| Network, recordings | Retail (reading), Self (rest) | network games: tried between PC processes and with an Old 3DS over Wi-Fi; not compatible with the original |
| PAL, desktop | Self | only Linux was built |
| PAL, 3DS | Self (emulator, console) | recorded keys on an Old 3DS to the ending; no play by hand on record |
| Asset tools | Retail | lighting simpler than FACIFY's; no MnuGen |
| Played through | Self (bot) | every level but KAW1 to KAW3, on Recruit; no harder skill played to the end |

## Wrong or missing in the port

Nothing is known that stops the single-player game on Recruit. Open:

1. **Multiplayer:** teams, handicap and the other rules of Host Options cannot be chosen; of the six games only Kill at Will was tested at length
   (`docs/MULTIPLAYER.md`).
2. **Names over players** are not drawn by the 3D-card renderer. Only network games have them.
3. **Scripts:** operators on strings, bit operators on floats, and POP and CALL with other types stop a
   script, where retail goes on with the bare value. No shipped script was found that does this
   (`state-jump.md` B2 to B4).
4. `0x463100`, which compares two command arguments and then moves actors, is not modelled. Who uses it is
   not known (`level-start.md`).
5. `world_realtest` ends without an error although its scripts fail in it, because it lacks what the engine
   provides. `tools/run_tests.sh` does not run it.
6. **Graphics chip of the 3DS:** settled on 2026-12-24 by the whole recorded game on a real console: textures lie in two kinds of
   memory side by side (`gpu-chip.md`, M4), and no picture had to be given up for want of the chip's answer (`gpu-step-fixes.md`, V4).

Not checked by a second model: the answers to the findings of `lights-particles.md` and `actor-effects.md`, and the
last answers to the reviews of the 3D-card renderer (`gpu-step-fixes.md`). Some of these fixes have no test; the notes say which.

Changed since `ad3479f`: the 3D-card renderer with coloured light (`5df780a`, `30ff42a`, `8650fa3`); IR goggles and the
remote monitors' picture (`30daf57`); upright faces count as walls when the mip is chosen (`879c8dd`); turning brushes
and rounded hulls (`6bac4a1`); MISSION's catapult and the scripts' square root (`bb848aa`); even pictures on the 3DS
(`bfa8523`), where the flamethrower is drawn in full again.

Found and fixed since `9fcedc9`: helper scripts of every level never ran (`a86ef72`: PROVING's blades,
GENERATE's setup); a destroyed actor left its weapons behind (`7750406`); no water, slime or acid in games
started from the menu (`d057fe7`); particles and actor effects were not drawn (`69b89b8`, `e453471`); a
crouching player could not fire (`b422cc3`); a diagonal jump was 0.71 as fast as it should be (`5f4863b`);
a player in actor slot 0 stood still (`3da466b`); brushes moved after the actors instead of before them
(`e6dc59b`).

## Tests run for this report

| What | Result |
|---|---|
| `PACKS=TC tools/run_tests.sh` on a clean export | 51 suites, 50 pass, none skipped†. `provenance` needs git and fails in an export; in the repository it passes†. Three suites were added since; on `1c05d92` in the repository 54 of 54 pass |
| `routes/ending_recruit.keys` on the plain engine | 64,500 frames; 27 level starts, 17 levels, `faults=0`† |
| `routes/ending_recruit_flics.keys`, movies on | 80,000 frames; 66,097 of them outside movies; all six end movies in full, then the demo loop, `faults=0`† |
| `routes/mission_sewer.keys` | 23,300 frames; 15 level starts, ends in NUCLEAR, `faults=0`† |
| `routes/river_mall.keys` | 65,400 frames; 12 level starts, ends in TRANSIT, `faults=0`† |
| 3DS build in the emulator, 3D-card renderer | times in `PORT-3DS.md`† |
| 3DS build of `1c05d92` on a real Old 3DS, `routes/ending_recruit.keys` | 64,500 frames to the ending, script counters equal to the desktop's, `faults=0`; times in `PORT-3DS.md` |
| `demo_parity.py` on all three recordings | 405 of 408 actors equal; details below‡ |
| 23 maps, 200 frames with movement and fire | `faults=0`, `dropped=0` on every map‡ |
| `assettool verify` on both packs, `vpktool repack` | see Asset tools; both packs come back byte for byte‡ |
| `tools/parity` asset suite | 22 pass, 1 warning, 1 skipped‡ |

---

## Resource and VPK — Retail

**Matches.** Both shipped packs open, all 2169 + 23 entries are found. `vpktool` unpacks both and
packs them again byte for byte‡. The engine's reader gives the same bytes as the tool for the entries it
samples (`resource/tests`)†. The search order was audited (`resource-zone-audit.md`,
`phase3-res-mm-audit.md`). The codec was written anew from `research/notes/formats/rle-codec.md`; a second
model found no text taken from the Raven source (`rle-codec-similarity.md`).
**Port decisions.** Up to 8 packs, the first match wins. The tools refuse names that leave the output
folder.
**Not verified.** The retail program reading a pack made by these tools.

## Zone memory — Audited, Self

**Matches.** Header layout, first fit, tags and purging follow `0x43fdc0`/`0x440140`
(`resource-zone-audit.md`, `phase3-res-mm-audit.md`); 179 checks†.
**Port decisions.** Sizes are checked for overflow. On 64-bit systems the records are wider.
**Not verified.** That allocations happen in the same order as in retail. Nothing depends on it.

## Textures and colour — Retail (one frame)

**Matches.** All 1033 textures load†. The gamma, brightness and contrast table follows `0x482350`;
154 of 157 colours of a port frame occur in the retail capture
(`render-surface-mapping.md`, F6). Light is applied in the bake as `0x4a05e0` does, with the mip chosen
by retail's rule (`src/engine/render/munge/README.md`).
**Known difference.** `vp_mipdist` and `vp_ambientlight` are fixed at their defaults.
**Not verified.** Other settings of the three sliders against retail pictures.

## Maps — Retail

**Matches.** All 23 maps load, every index is in range, every light map decodes†. The layout comes
from the loader `0x493f00` and was audited (`phase3-map-audit.md`, `map-geometry-audit.md`).
**Dead header fields (PROJECT-SPEC 3.2.5).** Retail reads 104 of the 108 header bytes. It never uses
`lightMapOffset` (+48) and never reads `collDataOffset` (+104). A player cannot notice either: light
maps are found through each face, and there is no collision data in the format. In all 23 maps
`lightMapOffset` is exactly the offset of the first light map and `collDataOffset` is -1‡. The port
checks this when a map loads and logs a mismatch; `--no-map-check` switches the check off, which is
retail's behaviour. The loaded map is the same either way (`map/tests/map_header_test.c`)†.
**Port decisions.** Damaged files are refused with a message where retail stops the program.

## Collision — Audited

**Matches.** `world_collide.c` ports the mover `0x461700` and brush pushing `0x467c20`. The audit
(`actor-physics.md`) raised two objections that the machine code refuted, and four that were fixed.
Collision uses the face outline without inward corners, as the loader builds it (`31c1e33`). Actors and
brushes are met in retail's order, by the time they were linked (`7c28a84`; `playthrough.md` F3, F4,
`visiting-order-round2.md`). Brushes move before the actors, as in `0x402b80`, and being in the actor grid
is a state as in `0x402980` (`brush-order.md`, `grid-birth.md`, `state-jump.md`). Turning brushes carry and push by
retail's own matrix (`0x4627e0`, `0x467c20`; `turn-rider.md`), and a rounded hull that has no nearest point on a face
is treated as in retail (`rounded-hull.md`).
**Port decision.** `world_collide.c` PD-WC4: an actor that stands exactly on the pivot of a turning brush is not pushed.
**Known difference.** Results can differ in the last bits: retail computes with x87 at 24 bits.
**Not verified.** The clipping arithmetic case by case (`actor-physics.md`, "What I did NOT verify").

## Renderer, software — Retail (one frame), Audited

**Matches.** One pose of the running original was captured with its camera values
(`research/reference/frames/company_spawn_t00s.png`, not in the repository). The port's live game shows
the same view there: median difference 2.3 levels, 50 % of the pixels within 2, 76 % within 8, HUD and
player included‡. On the lit floor the mean colour differs by 0.2 levels or less, single pixels by 1.3 to
2.9; on the patterned walls and the desk by 9 to 10‡. The capture is 640x480 and was reduced to 320x200,
which accounts for part of that.
The figures of the live game are from frame 400. In the first seconds the port shows a message at the top
("Slade, read the Link file ..."), which the capture does not have.
See-through faces, textures with holes and moving liquids follow `0x4934c0`, `0x493970`, `0x4860c0` and
`TEXT\LIQUID.TXT`; faces nearer than 20 units are cut as in `0x48fc10`. An audit with 14 findings is
resolved (`see-through-faces.md`). Moving lights (up to 16, such as muzzle flashes) follow `0x486b90`, glowing
lightmaps `0x486430` (`lights-particles.md`). In the captured view hardly any of this is visible. Upright faces are
marked as walls by the loader (`0x496a10`) and choose their mip as such.
With the IR goggles warm actors glow (`0x486ac0`), and a remote monitor's picture is grey (`0x482550`); both renderers
have both, but green instead of grey on the 3D card, as in retail (`gpu-resolved.md`, section 5).
**Gaps.** Dimmers named `DIM_FLASH` and `DIM_FLICKER`: no shipped map has any.
**Port decisions.** Coverage and depth are organised differently from retail's spans; pictures were
compared before and after each change (`frame-time.md`, `see-through-faces.md`). On the 3DS at most 64K
texels of light are computed per frame, and a coarser mip fills in. A second processor draws bands of rows;
pictures are the same with and without it (`engine_twocores_selftest`, 32 checks†; `two-cores.md`).
**Not verified.** Any second pose and any other map against retail. No picture with water, glass, a
muzzle flash, a door or an explosion was compared. The figures above are from before the change to the walls' mips.

## Renderer, 3D card — Retail (static light at five places), Audited

A second renderer, for OpenGL on the desktop and the PICA200 of the 3DS. It draws what retail draws on a 3D card
(Direct3D), coloured light included. It is chosen under Options, Video, Video Modes, or for one run with
`--renderer gpu`. How it works: `GPU-RENDERER.md`. What retail does: `research/notes/analysis/d3d-mode.md`.

**Matches.** The original ran in its 3D mode, and its memory and pictures were read (`d3d-mode.md`, 8.1). By the rules found
there the corner colours of NUCLEAR and MISSION, 93,888 corners, come out without any difference. The port's own pictures, look "original"
(`--look original`; in the menu both choices on "1998"), differ from the captures by 0.7 to 1.4 of 255 on average at five places
(measured on `5df780a`; 1024x768, without sprites and status bar).
Tests with a chip that only takes notes: 146,525 and 74 checks†.
**Port decisions.** All marked PD in `GPU-RENDERER.md`. The main ones: moving lights work per pixel, not per corner (at most 8 for
a draw on the 3DS); textures are filtered per pixel; a wide screen shows more at the sides; the look "combined" (menu: Shadows
"Fine") has the corner colours' hue with the light maps' shadows; Light "Bright" is 165 % light with GAMMA on the textures.
**Known differences.** Names over players are not drawn. On the 3DS the gamma curve after the light is a straight line.
**Not verified.** On the original: names over players, 2D drawn by quads, and a separate screen flash, for which no code
was found. Its capture ran on a software Direct3D, not on a card of 1997, and cards differed. No capture with an
explosion or a crowd was compared. On the 3DS: everything the real chip does, above all its time and its memory.

## Scene and visibility — Self

**Matches.** The order of the tree walk was audited (`phase3-render-audit.md`). 1799 frames of
DEMO1 play back without an untextured face†.
**Port decisions.** Extra culling of subtrees and hidden boxes. Tests show that it changes no picture,
not that the picture is retail's.
**Not verified.** The set of visible faces against retail.

## Sprites and HUD — Retail (one frame), Audited

**Matches.** Status bar, digits and icons sit where the capture has them; mean difference in the two
HUD corners 1.9 and 2.5 levels, with a different ammunition count‡. An ammunition of -1 shows as `01`,
as in retail (`PARITY-REPORT.md` 3a). Weapon list, chat, text windows and icon selection were audited
(`hud-*.md`).
**Gaps.** The Talk page is written on with T or Enter, not with any key (`engine_chat.h`).
**Not verified.** Chat, scores, weapon list and pickup messages against retail pictures. Sprite types
other than those in the one capture.

## Particles and actor effects — Audited, Self

**Matches.** The particle pool, its movement and effects follow `0x487450`, `0x48bd30` and `0x4878f0`. The 26 actor
effects that the shipped scripts use (flames, laser beams, smoke, trails) follow the table `0x4efc08`.
Audits: `lights-particles.md`, `actor-effects.md`. 2295 checks†.
**Port decisions.** Both use random numbers of their own, so that a picture cannot change a fight; retail has
one generator for everything. An actor's trail
begins anew after a jump that its speed does not explain.
**Not verified.** Any effect against a retail picture. Not every particle effect was compared one by one.

## Animation — Retail

**Matches.** Frame durations of the three recordings: 264 of 272 transitions seen at least 5 times on
both sides agree within one frame‡. Of 408 actors in the same place 366 show the same frame, 20
another phase of the same animation and 22 another animation (idle variations are random)‡.
**Not verified.** Animations that never occur in the recordings.

## Scripts and VM — Audited, Self

**Matches.** The opcode table agrees with the recovered compiler header and with the interpreter
`0x455a40` (`phase3-pcode-opcodes-audit.md`). Every one of the 136 primitives that `SCRIPTS.RPC` calls
exists in the port‡. All 23 maps run 200 frames without a script fault‡, and so did the whole game
from the menu to the ending‡ (for this commit see Played through). A jump on zero looks at the bare value whatever its type, as cases `0x76` and
`0x77` do. Message pump and argument names: `message-pump.md`,
`analysis/pcode-messages.md`. The square root comes from retail's table (`0x46d090`, `0x46d100`): 130,048 inputs, no
difference (`table-sqrt.md`).
**Port decisions.** A faulty script stops its actor and is counted. Retail would read stray memory.
**Known differences.** Two latent cases of texts from outside the string table (`script-names-stack.md`,
F4 to F6); the types in the list above.
**Not verified.** That each primitive does what retail's does: the audits took samples, and the fixes
that followed `script-prims.md` were not audited again.

## Entities and world — Retail (level start)

**Matches.** At 0.1 s MISSION has 279 live actors (retail 279), BAMC 324 (326), PRISON 302 (301)‡. In
PRISON all 301 recorded actors have the slot number they had on the retail server, in MISSION 251, in BAMC
100‡. Actors in the same place: 405 of 408 equal in all 20 transmitted fields; the other three are `mate`
actors caught in another state‡. PRISON's four measured doors open at retail's speeds (`PARITY-REPORT.md` 1).
Destroying an actor destroys what it carries (`0x402660`).
**Known differences.** BAMC's and MISSION's different numbers are put down to equipment that scripts give out
by chance; that is not proven. Counts drift apart later because the port's player does not fight.
**Not verified.** Health, script variables and monster decisions: a recording does not contain them.

## Physics — Retail (speeds), Audited

**Matches.** Gravity -2400 units/s2 and four projectile speeds agree (`PARITY-REPORT.md` 1). Player: forward 297 (retail 296),
backward 223 (222), turning 173 degrees/s (172 to 177)‡. Forward and sideways
add up without a common limit, as in `0x43d520`.
**Known differences.** Of 45 animations with enough samples on both sides, 31 move within 8 % of
retail's median speed‡. Most of the other 14 are attacks and jumps in fights that only the recorded
player fought. For `master_walk`, `beret_ready` and `beret_walk` this was shown
(`PARITY-REPORT.md` 3a). For the rest it is an assumption.
**Port decision.** `world_motion.c` PD-WM4: MISSION's catapult throws with a step of at least 1/20 s, however short the frame. In the running
original the shot depends on the frame rate: at 15 and 20 one lands unhurt, at 30 and 45 one strikes the edge, from 50 on
one falls short and is badly hurt. In the port 73 shots at 13 rates from 10 to 144 landed unhurt (`catapult-throw.md`).
**Not verified.** Jump heights, swimming, conveyor and wind effects, falling damage.

## Camera — Retail (start view)

**Matches.** The game's own camera script runs, with `looktoggle` on from the start as in retail. At the
COMPANY start the eye is at 960, -824, 432.4, yaw -90.0, pitch -65.0‡; the running original had 432.46,
-90 and -65.29. The recordings have the same tilt of 25 degrees in 2380 of 2388 samples‡.
**Port decisions.** The 0.29 degrees are taken for retail still easing towards 25; that was not proven.
**Not verified.** Camera spots, low ceilings, the three camera heights and the death view against retail.

## Input and key bindings — Audited (partly), Self

**Matches.** Actions, key names and the capture of a new key follow `0x43b4d0`, `0x4f0760`, `0x444390`;
mouse and joystick use retail's variables and law; the turn rate is retail's 160. Tests: 103 checks†.
The findings of `menu-options-bindings.md` and `menu-fixes-round2.md` are fixed, refuted or declared.
**Port decisions.** `bind.h` PD-B1 to PD-B3: WASD and Space as jump by default (`bind LoadRetail` gives
retail's set), P for the PDD. `input.c` PD-I2: a mouse movement turns equally far at every frame rate.
**Not verified.** The feel of the mouse against the original.

## Console and settings — Audited (partly), Self

**Matches.** Separators, `wait`, variables and `exec` were audited (`console-core.md`, `console-ui.md`).
`TNP.CFG` and the player's settings are read at start; settings are written on exit and when the menu closes
(`settings_selftest`, 269 checks†).
**Gaps.** The arithmetic forms `+%%name`.
**Port decisions.** Settings are read and written only in a game somebody watches, not in tests. They are `Save/settings.json`,
no longer retail's `userdef.cfg` (which is read once).

## Menu — Audited, Self

**Matches.** Order, texts, ranges and steps of the items (`menu-values.md`, `save-menu-pdd.md`);
153 checks†. Volume, mouse, joystick and the sensitivities work; keys can be remapped.
**Gaps.** Host Options lacks Zoners, Skill, Handicap, Team Play, Team and Respawning. CD entries are greyed out when no tracks are there.
**Port decision.** Options has a fourth row, Remastered Rules, off at first (issue #2, `engine_rules.c`). Off, no script is treated differently.

**Port decision.** Video Modes offers the renderer and its light instead of screen modes. Without a 3D chip the choice is
kept and a line says that there is none.
**Not verified.** The look against the captured retail menu pictures.

## Saved games — Self

**Matches.** What is kept follows retail's writer `0x472c30` in content, all eleven rules included.
A saved game continues in a new process exactly as without saving (COMPANY and PRISON)†; also on an Old 3DS (PRISON, 2026-12-25). Damaged files
are refused; 623 checks†.
**Port decisions.** Own format with a checksum; retail's files hold 32-bit memory images and cannot be
read. A save belongs to one script file.
**Not verified.** A full disk or a power cut. A comparison with a level resumed by retail.

## PDD — Audited (partly), Self

**Matches.** Sections, texts and pages follow the scripts and `save-menu-pdd.md`.
**Port decisions.** Still pictures instead of animations; P, `[` and `]` instead of retail's keys.
**Not verified.** Any page against a retail picture.

## Sound effects — Audited, Self

**Matches.** Distance and direction laws, 31 voices, the limits per actor and the 10 Hz refresh
(`audio-integration.md`, `audio-cap-refresh.md`, `audio-sndpow.md`).
**The two 16-bit files (PROJECT-SPEC 3.2.5).** Retail's loader `0x4a67a0` fills a fixed format (mono,
11025 Hz, 8 bit) and copies the bytes, so a 16-bit file plays as noise at half speed. Of the 427 shipped
files 425 are 8-bit; `ROCKS.WAV` and `SURVDETH.WAV` are 16-bit. The port reads them correctly;
`snd_wav16 0` gives retail's behaviour (`audio/tests`, `test_wav16`)†. In the shipped game neither can be
heard: `SURVDETH.WAV` is not in the sound table, and for `ROCKS.WAV` (sound 219) no script names the
number for playing and no map asks for it. An audit found no animation frame with it either
(`audio-audit.md`).
With all voices busy an important sound replaces another, by retail's rule (`0x476600`, `69b89b8`).
**Not verified.** The sound itself against retail, by ear or by measurement.

## Music — Self

**Matches.** All 21 tracks are read without a bad event‡; packed files are refused as in retail
(`pal-n3ds-mds.md`, F07). On the desktop the CD tracks play from `Music/TrackNN.ogg` by retail's rule
(`0x41b010`).
**Port decisions.** A small synthesiser replaces the MIDI device, so instruments sound different. The
3DS plays the MIDI score only.
**Not verified.** Whether each level gets the track retail plays.

## Cutscenes and demo loop

**Matches.** All 14 shipped movies, 2516 pictures and 3,700,397 samples, decode as in ffmpeg†. The queue,
the fades and the endings follow `0x414660` to `0x416290`; 166 checks†. The ending was also
reached by playing. Audit resolved (`cutscenes.md`).
The demo loop shows menu, title picture and the three recordings (`0x416200`); 862 checks†.
**Port decisions.** `engine_flic.h` PD-FL1 to PD-FL8, among them: any key skips a movie, and effects are
silent during one.
**Known difference.** Retail's game time runs on during a movie shown over a level; the port holds it
(`bottom-screen-clock-outline.md`, B1).
**Not verified.** The order and the fades against a recording of the original.

## Network and recordings — Retail (reading), Self (rest)

**Matches.** All three recordings decode to the last byte, by two decoders that agree on all 232,515
actor records compared (on `9fcedc9`). They play back in the port, also across a level change
(tested with DEMO1 and DEMO2 joined).
**Network games.** The port's own protocol over ENet (`docs/MULTIPLAYER.md`); the rules are the original's scripts. Tested between
processes on one PC, also with lost and late packets: joining late, leaving, level changes, a host that quits or dies
(`engine_net_match.py`, `engine_net_selftest.c`). Kill at Will was tested most; of the other five kinds only Strike Force was run
through the network, and briefly.
**Gaps.** DirectPlay and IPX are gone, so the original program cannot join. Recording is not possible.
All findings of `demo-parity.md` and `level-players-camera.md` are fixed, refuted or accepted as limits of the
method (their second Resolution tables).
**Not verified.** Any exchange with the original program.

## PAL, desktop — Self

**Matches.** The engine uses no platform call outside the PAL (`make boundary`)†.
**Not verified.** Windows and macOS builds. Sound latency. The window's size and full screen on more
than one monitor.

## PAL, 3DS — Self (emulator, console)

**Matches.** The engine sources of this commit build unmodified and run in the Azahar emulator set to Old
3DS†, with either renderer. The second processor and the caches were audited (`two-cores.md`, `day-fixes.md`), and so were
the even pictures (`pacing.md`) and the graphics chip's part (`gpu-chip.md`, `gpu-step-chip.md`). Damaged card writes and crashes were simulated
there (`see-through-faces.md`,
F-08).
The sound mixer starts and runs when the emulator is given a stand-in for the DSP firmware‡; nobody
listened to it for this report.
**On a real Old 3DS** (`1c05d92`, 2026-12-24): the recorded game runs to its ending with the desktop's script counters; the chip's pictures
are the emulator's but for rounding. `console-two-cores.md`, `console-speed.md`, `console-fixes.md`.
**Not verified.** What needs a person at the console: sound by ear, HOME and sleep, buttons and touch, movies. The list is in `PORT-3DS.md`.

## Asset tools — Retail

**Matches.** Shipped files taken apart and rebuilt: 1033 of 1033 `.TEX` from their mips, 650 of 650
`.SFD`, the `.SEQ`, 21 of 21 `.MDS`, 23 of 23 `.VBM`‡. The engine loads all of them‡. A second model found
no function, comment or message taken from the Raven sources (`level-tools-similarity.md`).
**Known differences.** Smaller mips made anew match 213 of 1033 files and 94.06 % of the texels‡.
FACIFY's lighting is simplified. MnuGen is not built. The 3ds Max exporter has no replacement; `.ra1` is
the way in.
**Not verified.** The original tools' output for the same input, except `DEMO1`. The retail game
loading a file made here.

## Played through — Self

Four recordings in `tools/playthrough/routes/`, made on `bb848aa`. They hold key presses and releases and nothing
else, which `--keys-only` checks before the start. Each begins at the main menu and picks Recruit; the plain engine replays them.

| Recording | Key events | Frames | What happens |
|---|--:|--:|---|
| `ending_recruit.keys` | 29,402 | 64,500 | menu to ending through 17 different levels, about 36 minutes |
| `ending_recruit_flics.keys` | 31,660 | 80,000 | the same with the movies: the ending's `END1_1` to `END1_6`, then the demo loop |
| `mission_sewer.keys` | 11,098 | 23,300 | leaves MISSION for SEWER, and SEWER by boat for NUCLEAR |
| `river_mall.keys` | 22,978 | 65,400 | goes from CAMPUS through RIVER and MALL to TRANSIT, about 36 minutes |

Replayed for this report: all four on a clean export, frame for frame as on `bb848aa`, without a script fault; both `ending_recruit` runs reach the ending. These two
were replayed with the compiler's checks for memory errors and undefined behaviour on, and nothing was reported†.
The script of the ending also asks for a movie `type2mon`, which is not among the shipped files; it is skipped.

*What it shows.* The game can be finished on Recruit: passcodes, the bosses' devices, the crystal, the last
control panel. Every level except the three KAW maps can be entered and left. All three levels of the shipped
recordings have been played to an exit.

*What it does not show.*
- That a person could do it. The keys come from a bot that reads the whole state of the game: every actor,
  brush and polygon. It tried levels several times and went on with its healthiest result. The run has fixed
  steps of 1/30 s and no saved settings.
- That the levels play as in retail. There is nothing to compare with, see below.
- The three KAW maps (made for several players), and what MISSION, SEWER and CATHEDRA hold beside these routes.
- The harder skills, beyond their first levels. Recorded and replayed (`routes/hard/`): Mercenary through COMPANY, PRISON,
  MDEPOT, MCC and TRANSIT; Commando through COMPANY and PRISON; Legionnaire through COMPANY, all without a script fault†. The bot
  dies after that: it aims badly. No error of the port was found there, but nobody has shown that the rest can be won
  (`tools/playthrough/README.md`).

---

## Provenance

`python3 tools/provenance_check.py`: 442 source files, none without a statement, none marked
`source-derived`†. The script reads what a file claims; it cannot know whether the claim is true.
`src/engine/net/huffman.c` contains 256 numbers read out of `tnp.exe`; without them no packet of the game
can be decoded.

## Exit criteria of Phase 3 (PROJECT-SPEC 3.4)

| Criterion | State |
|---|---|
| Demo levels play to completion with replay parity | **Not met as it is written; half of it is shown.** *Completion:* shown. The recordings are on MISSION, BAMC and PRISON; all three are played to an exit, and the game to its end, by recorded keys. *Replay parity:* shown at the start of these levels and for speeds, timing and doors, **not over a level's course**. The recordings are about 90 s long and contain no keys, so it cannot be shown with them |
| No platform API outside the PAL, core compiles unmodified elsewhere | Met: `make boundary`†, 3DS build of the same sources† |
| Provenance per source file | Met as far as a statement in every file goes† |
| Full asset set loads from the user's copy, nothing bundled | Met for `.VBM`, `.TEX`, `.SFD`, `.SEQ`, `.MDS`, `.WAV`, `.AVI` and `SCRIPTS.RPC`‡. No game file is in the repository† |

The first criterion needs either a decision that level start, speeds and timing are enough, or traces
from the running original over a whole level.
