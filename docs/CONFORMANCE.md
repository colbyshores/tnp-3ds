# Conformance report

State of the tree on 2026-12-23, on top of commit `fbdfb73`. One section per subsystem
(PROJECT-SPEC 3.3). Every claim names its evidence; numbers marked † were measured again for
this report. What nobody checked is listed as such.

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
| Renderer | Retail (one frame) | **translucent faces are not drawn** |
| Scene, visibility | Self | moving lights missing |
| Sprites, HUD | Retail (one frame), Audited | random particle looks |
| Animation | Retail | - |
| Scripts, VM | Audited, Self | - |
| Entities, world | Retail (level start) | later course of a level not comparable |
| Physics | Retail (speeds), Audited | 15 of 40 compared speeds differ by more than 8 % |
| Camera | Retail (position) | **wrong default view: straight down instead of tilted** |
| Input | Self | no key remapping; mouse and joystick options do nothing |
| Console, config | Audited, Self | no `bind`, no `userdef.cfg`, `TNP.CFG` not run at start |
| Menu | Audited, Self | multiplayer, remapping and video modes are placeholders; nine options do nothing |
| Saved games | Self | own format; retail saves cannot be read |
| PDD | Audited (partly), Self | pictures do not move; no comparison with retail |
| Sound effects | Audited, Self | never compared with recorded retail sound |
| Music | Self | sound of the instruments is the port's own |
| Network, recordings | Retail (reading), Self (rest) | multiplayer play does not exist |
| PAL, desktop | Self; AVI decoding compared with ffmpeg | - |
| PAL, 3DS | Self (emulator) | never run on a console; sound untested |
| Asset tools | Retail | lighting simpler than FACIFY's; no MnuGen |

## Wrong in the port, found while writing this report

*Update, same day:* item 1 is fixed (the live start view on COMPANY now shows what the retail capture
shows) and item 5 is fixed (`tools/run_tests.sh` names every suite and fails on one that tests
nothing). Item 3 is fixed too: volume, mouse, joystick and the sensitivities work, the CD, video mode
and multiplayer entries are greyed out with the reason, keys can be remapped, `bind` exists, and
settings are kept in `userdef.cfg`. Item 2 is fixed (see-through faces and liquids, commit 96ce32a) and item 4 is resolved (the codec was written anew).
The cutscenes play on both backends, and CD tracks play on the desktop when `Music/TrackNN.ogg` is there; every
shipped movie decodes like ffmpeg (2516 pictures). 3DS sound and SD speed remain unverified. The text below, including the menu, input and
console sections, describes the state before that.

All open. Items 1 to 3 are visible to a player; 4 and 5 concern the project itself.

1. **The camera looks straight down and never turns.** Retail switches `looktoggle` on when input
   starts (`IN_Init`: bit 0 of `0x528134`, decomp 49929-49934), which sets command bit 28
   (decomp 51346-51354) and with it a view tilted by 25 degrees that turns with the player. The
   port sends that bit only while Alt is held (`Input_LookHeld`, `engine_frame.c`).
   - Retail recordings: the camera's pitch is 25 degrees in 2380 of 2388 samples and its yaw
     changes all the time†.
   - Running original at the COMPANY start, no input: yaw -90, pitch -65.29
     (`research/reference/SPAWN_CAMERA_LIVE.md`). Port, same place: yaw 90, pitch -90, in every
     frame logged on COMPANY, PRISON and MALL†. With the bit set: yaw -90.00, pitch -65.00†.
   - With the bit set the port's live frame lies within 2 levels of the retail capture for half
     of all pixels (median 2.3)†. Without it the two pictures show different views.
   - The frame times reported so far for the emulated 3DS come from the default view, so they must be
     measured again after the fix.
2. **Translucent world faces are not drawn.** `scene.c` skips them ("opaque only this slice") and
   nothing else draws them; retail does it in `0x493970`. In the 23 shipped maps 15,370 of 206,990
   faces are of this class (flags `0x80006`, without `0x10` and `0x11000`), and every map has some†;
   their textures include glass, bars, catwalks and water. In the first view of PRISON 38 % of the
   pixels change when these faces are drawn†: the moat is missing.
3. **Menu items without effect.** `SND_VOLUME`, `CD_ACTIVE`, `CD_VOLUME`, `JOYSTICK`, `MOUSE` and the
   four sensitivities are registered and can be changed, but nothing reads them†.
   `Audio_SetMaster`, made for the sound volume, has no caller.
4. **The RLE codec was a port of a source without a licence. Replaced.** `src/asset/vpk.c` ported
   `VPACK.CPP`, a recovered Raven source (`research/notes/sources.md`) that PROJECT-SPEC 3.1 calls
   "not copyable into shipped code". The codec is now written from
   `research/notes/formats/rle-codec.md`, a description made from the shipped packs and from the
   output of the earlier codec, by an author who had read neither source, apart from single lines
   quoted in notes and search results. Both packs are reproduced byte for byte, and 420,000
   generated inputs give the same streams as before.
5. **Tests that pass without testing.** The collected run (`alltests.sh`, not in the repository)
   gives the map tests the wrong pack, so they report `0/0 .VBM entries ... ALL OK`; it only
   builds the scene, trace and two pcode harnesses; and it does not reach the tests of `zone`,
   `pal`, `asset`, `save`, level changes and `tools/`. All of these were run by hand for this
   report and pass†. `world_realtest` ends with exit code 0 although it counts 1135 script faults†:
   it lacks the providers the engine installs. It proves nothing today.

## Tests run for this report

With the shipped packs, on a copy of the working tree, 2026-12-23.

| What | Result |
|---|---|
| 31 test makefiles below `src/engine` | all pass |
| `map/tests` with `MAPS.VPK` | 23 of 23 maps load and validate |
| `tex/tests` | 1033 of 1033 `.TEX` load and validate |
| `scene/tests` `realtest`, `animtest`, `sinktest` | 71, 18 and 29 checks, 0 failures |
| `zone` | 178 checks, 0 failures; 32-bit layout holds |
| `src/pal` `check`, `mds_selftest` with all 21 tracks | pass; 34 checks, 0 failures |
| `src/asset` `test`, `check-core` | 104 checks, 0 failures; no file I/O in the core |
| `src/engine` `boundary` | only PAL and codec symbols are undefined |
| `engine_level_selftest`, `save_selftest` (50 rounds) | 147 and 423 checks, 0 failures |
| `save_resume.py` on COMPANY and PRISON | 0 differing lines of 102 each |
| `tools/assets` `test`, `author`, `verify` | 167, 1254 and 20 checks, 0 failures; tables in the asset section |
| `tools/parity` selftest and asset suite | 7 pass; 22 pass, 4 warnings, 1 skipped |
| `demo_parity.py` on all three recordings | 404 of 407 actors equal; details below |
| 23 maps, 200 frames with movement and fire | `faults=0`, `dropped=0` on every map |

---

## Resource and VPK — Retail

**Matches.** Both shipped packs open, all 2169 + 23 entries are found. `vpktool` unpacks both and
packs them again byte for byte (`verification/authoring-tools.md`, Resolution). The engine's reader
gives the same bytes as the tool for the entries it samples (`resource/tests`)†. The search order
was audited (`resource-zone-audit.md`, `phase3-res-mm-audit.md`).
**Port decisions.** Up to 8 packs, the first match wins. Names that leave the output folder are
refused by the tools.
**Not verified.** The retail program reading a pack made by these tools.

## Zone memory — Audited, Self

**Matches.** Header layout, first fit, tags and purging follow `0x43fdc0`/`0x440140`
(`resource-zone-audit.md`, `phase3-res-mm-audit.md`); 178 checks, 32-bit layout asserted†.
**Port decisions.** Sizes are checked for overflow. On 64-bit systems the records are wider.
**Not verified.** That allocations happen in the same order as in retail. Nothing depends on it.

## Textures and colour — Retail (one frame)

**Matches.** All 1033 textures load†. The gamma, brightness and contrast table follows `0x482350`;
154 of 157 colours of a port frame occur in the retail capture
(`verification/render-surface-mapping.md`, F6). Light is applied in the bake as `0x4a05e0` does
(`src/engine/render/munge/README.md`).
**Known difference.** `vp_mipdist` and `vp_ambientlight` are fixed at their defaults.
**Not verified.** Other settings of the three sliders against retail pictures.

## Maps — Retail

**Matches.** All 23 maps load, every index is in range, every light map decodes†. The layout comes
from the loader `0x493f00` and was audited (`phase3-map-audit.md`, `map-geometry-audit.md`).
**Dead header fields (PROJECT-SPEC 3.2.5).** Retail reads 104 of the 108 header bytes. It never uses
`lightMapOffset` (+48) and never reads `collDataOffset` (+104). A player cannot notice either: light
maps are found through each face, and there is no collision data in the format. In all 23 maps
`lightMapOffset` is exactly the offset of the first light map and `collDataOffset` is -1†. The port
checks this when a map loads and logs a mismatch; `--no-map-check` switches the check off, which is
retail's behaviour. The loaded map is the same either way (`map/tests/map_header_test.c`).
*The option needs the lines in `engine_main.c` that were handed over as a patch.*
**Port decisions.** Damaged files are refused with a message where retail stops the program.

## Collision — Audited

**Matches.** `world_collide.c` ports the mover `0x461700` and brush pushing `0x467c20`. The audit
(`actor-physics.md`) raised two objections that the machine code refuted, and four that were fixed.
Collision uses the face outline without inward corners, as the loader builds it (`31c1e33`).
**Known difference.** Results can differ in the last bits: retail computes with x87 at 24 bits.
**Not verified.** The clipping arithmetic case by case (`actor-physics.md`, "What I did NOT verify").

## Renderer — Retail (one frame)

**Matches.** One pose of the running original was captured with its camera values
(`research/reference/frames/company_spawn_t00s.png`, not in the repository). The port draws that pose
with the same room, objects and light. On the lit floor the mean colour differs by 0.2 levels or
less, single pixels by 1.3 to 2.9; on the patterned walls and the desk by 9 to 10†. A frame of the
running game with the right view (first item of the list above): median difference 2.3 levels, 50 %
of the pixels within 2, 76 % within 8, HUD included†. The capture is 640x480 and was reduced to
320x200, which accounts for part of that.
**Gaps.** Translucent faces (above). Moving lights are not added.
**Port decisions.** Coverage and depth are organised differently from retail's spans; pictures were
compared before and after each change (`83b814d`, `c47cba9`, `fbdfb73`). On the 3DS at most 64K
texels of light are computed per frame, and a coarser mip fills in.
**Not verified.** Any second pose, any other map, fog or underwater views against retail. No picture
of a fight, a door or an explosion was compared.

## Scene and visibility — Self

**Matches.** The order of the tree walk was audited (`phase3-render-audit.md`). The first 1794 frames of
DEMO1 play back without an untextured face†.
**Port decisions.** Extra culling of subtrees and hidden boxes. Tests show that it changes no picture,
not that the picture is retail's.
**Not verified.** The set of visible faces against retail.

## Sprites and HUD — Retail (one frame), Audited

**Matches.** Status bar, digits and icons sit where the capture has them; mean difference in the two
HUD corners 1.9 and 2.5 levels, with a different ammunition count†. An ammunition of -1 shows as `01`,
as in retail (`PARITY-REPORT.md` 3a). Weapon list, chat, text windows and icon selection were audited
(`hud-*.md`).
**Gaps.** Particle looks that retail draws at random are the port's own. The input side of the chat
panel is not ported.
**Not verified.** Chat, scores, weapon list and pickup messages against retail pictures. Sprite types
other than those in the one capture.

## Animation — Retail

**Matches.** Frame durations of the three recordings: 248 of 255 transitions seen at least 5 times on
both sides agree within one frame†. Of 407 actors in the same place 366 show the same frame, 23
another phase of the same animation and 18 another animation (idle variations are random)†.
**Not verified.** Animations that never occur in the recordings.

## Scripts and VM — Audited, Self

**Matches.** The opcode table agrees with the recovered compiler header and with the interpreter
`0x455a40` (`phase3-pcode-opcodes-audit.md`). Every one of the 136 primitives that `SCRIPTS.RPC` calls
exists in the port†. All 23 maps run 200 frames without a script fault†. Message pump and argument
names: `message-pump.md`, `analysis/pcode-messages.md`.
**Port decisions.** A faulty script stops its actor and is counted. Retail would read stray memory.
**Known difference.** Two latent cases of texts from outside the string table (`script-names-stack.md`,
F4 to F6).
**Not verified.** That each primitive does what retail's does: the audits took samples, and the fixes
that followed `script-prims.md` were not audited again.

## Entities and world — Retail (level start)

**Matches.** At 0.1 s MISSION has 285 live actors (retail 279), BAMC 335 (326), PRISON 301 (301)†.
Actors in the same place: 404 of 407 equal in all 20 transmitted fields; the other three are `mate`
actors caught in another state†. Doors open at retail's speeds (`PARITY-REPORT.md` 1).
**Known differences.** The surplus in MISSION and BAMC is put down to chance items; that is not proven.
Counts drift apart later because the port's player does not fight.
**Not verified.** Health, script variables and monster decisions: a recording does not contain them.
Whether levels can be finished.

## Physics — Retail (speeds), Audited

**Matches.** Gravity -2400 units/s2 and four projectile speeds agree (`PARITY-REPORT.md` 1). Player:
forward 297 (retail 296), backward 223 (222), turning 173 degrees/s (172 to 177)†.
**Known differences.** Of 40 animations with enough samples on both sides, 25 move within 8 % of
retail's median speed†. Most of the other 15 are attacks and jumps in fights that only the recorded
player fought. For `master_walk`, `beret_ready` and `beret_walk` this was shown
(`PARITY-REPORT.md` 3a). For the rest it is an assumption.
**Not verified.** Jump heights, swimming, conveyor and wind effects, falling damage.

## Camera — Retail (position), wrong default view

**Matches.** The game's own camera script runs. At the COMPANY start the eye is at 960, -824, 432.4;
the running original had 432.46†.
**Wrong.** The default view, see the list above.
**Port decisions.** Alt instead of Tab for the look mode; Tab opens the PDD.
**Not verified.** Camera spots, low ceilings and the death view against retail. The keys for the three
camera heights and for aiming up and down are not connected.

## Input — Self

**Matches.** Command bits for run, fire, jump and use follow `0x43d520`; the key turn rate is
retail's 160.
**Gaps.** Keys cannot be changed. The sensitivity and on/off options do nothing. No joystick on the
desktop.
**Not verified.** The feel of the mouse; its scale is the port's own.

## Console and configuration — Audited, Self

**Matches.** Separators, `wait`, variables and `exec` were audited (`console-core.md`, `console-ui.md`).
**Gaps.** There is no `bind`. `TNP.CFG` is not run at
start and `userdef.cfg` is neither read nor written, so settings are lost at the end. The arithmetic
forms `+%%name` are missing.
**Port decisions.** `MIDI_ACTIVE` starts at 1, retail's at 0, because there is no disc to play.

## Menu — Audited, Self

**Matches.** Order, texts, ranges and steps of the items (`menu-values.md`, `save-menu-pdd.md`);
121 checks†.
**Gaps.** Host game, join game, key remapping and video modes are placeholders. Nine options have no
effect (above).
**Not verified.** The look against the captured retail menu pictures.

## Saved games — Self

**Matches.** What is kept follows retail's writer `0x472c30` in content, all eleven rules included.
A saved game continues in a new process exactly as without saving†. Damaged files are refused.
**Port decisions.** Own format with a checksum; retail's files hold 32-bit memory images and cannot be
read. A save belongs to one script file.
**Not verified.** A full disk or a power cut. A comparison with a level resumed by retail.

## PDD — Audited (partly), Self

**Matches.** Sections, texts and pages follow the scripts and `save-menu-pdd.md`.
**Port decisions.** Still pictures instead of animations; Tab, `[` and `]` instead of retail's letters.
**Not verified.** Any page against a retail picture.

## Sound effects — Audited, Self

**Matches.** Distance and direction laws, 31 voices, the limits per actor and the 10 Hz refresh
(`audio-integration.md`, `audio-cap-refresh.md`, `audio-sndpow.md`).
**The two 16-bit files (PROJECT-SPEC 3.2.5).** Retail's loader `0x4a67a0` fills a fixed format (mono,
11025 Hz, 8 bit) and copies the bytes, so a 16-bit file plays as noise at half speed. All 427 shipped
files load; 425 are 8-bit, `ROCKS.WAV` and `SURVDETH.WAV` are 16-bit†. The port reads them correctly;
`snd_wav16 0` gives retail's behaviour (`audio/tests`, `test_wav16`). In the shipped game neither can
be heard: `SURVDETH.WAV` is not in the sound table, and for `ROCKS.WAV` (sound 219) no script names the
number for playing and no map asks for it†. An audit found no animation frame with it either
(`audio-audit.md`). *The console variable needs the lines in `engine_subsystems.c` that were handed
over as a patch.*
**Gaps.** With all voices busy a new sound is dropped; retail lets important sounds replace others. The
volume option does nothing.
**Not verified.** The sound itself against retail, by ear or by measurement.

## Music — Self

**Matches.** All 21 tracks are read without a bad event†; packed files are refused as in retail
(`pal-n3ds-mds.md`, F07).
**Port decisions.** A small synthesiser replaces the MIDI device, so instruments sound different. The CD
tracks play on the desktop from `Music/TrackNN.ogg`; retail's rule holds (`0x41b010`: MIDI while
`MIDI_ACTIVE`, CD while `CD_ACTIVE`), and the first time tracks are found MIDI is switched off, retail's
default. The 3DS plays the MIDI score only.
**Not verified.** Whether each level gets the track retail plays.

## Network and recordings — Retail (reading), Self (rest)

**Matches.** All three recordings decode to the last byte, by two decoders that agree on 223,662 actor
records (`PARITY-REPORT.md` 1). They play back in the port, also in
retail's demo loop (menu, title picture, `DEMO1..3.DEM`, `0x416200`); a game started from it equals one
started without it in every byte of every actor after two seconds (`engine_demo_selftest.c`).
**Gaps.** There is no multiplayer game: no hosting, joining or other players. DirectPlay and IPX are
gone; a UDP link exists (`--netudp`) and is tested only against itself. Recording is not possible.
**Open audit findings.** `demo-parity.md` F3 to F5, F7, F8, F11 and F12 are not examined; F6 (rounding in
the writer) is open. The parity tool's own text still calls
the format of the recordings unknown†.
**Not verified.** Any exchange with the original program.

## PAL, desktop — Self

**Matches.** The engine uses no platform call outside the PAL (`make boundary`)†.
Cutscenes: all 14 shipped movies, 2516 pictures and 3,700,397 samples, decode as in ffmpeg
(`tests/avi_ffmpeg.py`). Two pictures read off the window were equal to ffmpeg's.
**Port decisions.** `engine_flic.h` PD-FL1 to PD-FL8, among them: any key skips a movie, effects are
silent during one.
**Not verified.** Windows and macOS builds. Sound latency.

## PAL, 3DS — Self (emulator)

**Matches.** The same engine sources build and run in the Azahar emulator set to Old 3DS
(`4644395`, `25beeac`, `pal-n3ds-mds.md`).
**Not verified.** Anything on a real console: speed, SD card, memory, HOME menu, sound. Sound was not
tested in the emulator either. The build was not repeated for this report.
See `PORT-3DS.md`; the frame-time work is still running.

## Asset tools — Retail

**Matches.** Shipped files taken apart and rebuilt: 1033 of 1033 `.TEX` from their mips, 650 of 650
`.SFD`, the `.SEQ`, 21 of 21 `.MDS`†, 23 of 23 `.VBM` (`verification/authoring-tools.md`). The engine loads
what they make.
**Known differences.** Smaller mips made anew match 213 of 1033 files and 94.06 % of the texels†.
FACIFY's lighting is simplified. MnuGen is not built. The 3ds Max exporter has no replacement; `.ra1` is
the way in.
**Not verified.** The original tools' output for the same input, except `DEMO1`. The retail game
loading a file made here.

---

## Provenance

`python3 tools/provenance_check.py` lists every source file whose header does not say where it comes
from. Before this report 327 of 373 files had no statement. Now 75 are left; other work was open on
them, and the lines for them were handed over as a patch. No file is marked
`source-derived` any more, see item 4 above. `src/engine/net/huffman.c` contains 256 numbers read
out of `tnp.exe`; without them no packet of the game can be decoded.

## Exit criteria of Phase 3 (PROJECT-SPEC 3.4)

| Criterion | State |
|---|---|
| Demo levels play to completion with replay parity | **Not met.** Parity is measured at level start and for speeds and timing. No level has been shown to be finished; work on that is running |
| No platform API outside the PAL, core compiles unmodified elsewhere | Met (`make boundary`†; 3DS build in the emulator) |
| Provenance per source file | Nearly: 75 files wait for a patch |
| Full asset set loads from the user's copy, nothing bundled | Met for `.VBM`, `.TEX`, `.SFD`, `.SEQ`, `.MDS`, `.WAV`, `.AVI` and `SCRIPTS.RPC`†. No game file is in the repository† |
