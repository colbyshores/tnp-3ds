# Conformance report

State of commit `9fcedc9`, 2026-12-23. One section per subsystem (PROJECT-SPEC 3.3). Every claim names
its evidence; numbers marked † were measured again on this commit. What nobody checked is listed as such.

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
| Renderer | Retail (one frame), Audited | see-through faces and liquids never compared with a retail picture |
| Scene, visibility | Self | moving lights missing |
| Sprites, HUD | Retail (one frame), Audited | random particle looks |
| Animation | Retail | - |
| Scripts, VM | Audited, Self | - |
| Entities, world | Retail (level start) | the later course of a level cannot be compared |
| Physics | Retail (speeds), Audited | 15 of 43 compared speeds differ by more than 8 % |
| Camera | Retail (start view) | heights, ceilings and death view not compared |
| Input, key bindings | Audited (partly), Self | default keys differ from retail on purpose |
| Console, settings | Audited (partly), Self | the `+%%name` forms are missing |
| Menu | Audited, Self | multiplayer and video modes are greyed out |
| Saved games | Self | own format; retail saves cannot be read |
| PDD | Audited (partly), Self | pictures do not move; no comparison with retail |
| Sound effects | Audited, Self | never compared with recorded retail sound |
| Music | Self | the synthesiser's instruments are the port's own |
| Cutscenes, demo loop | Pictures and sound equal to ffmpeg's; rest Audited, Self | - |
| Network, recordings | Retail (reading), Self (rest) | multiplayer play does not exist |
| PAL, desktop | Self | only Linux was built |
| PAL, 3DS | Self (emulator) | never run on a console |
| Asset tools | Retail | lighting simpler than FACIFY's; no MnuGen |
| Played through | Self (bot) | 14 of 15 levels reached were left again; no ending |

## Wrong or missing in the port

Nothing is known that stops the single-player game on the levels played so far. Open:

1. **Moving lights** (`0x6b82e0`) light neither walls nor sprites (`scene.c`, "PORT GAP").
2. **A sound is dropped when all 31 voices are busy.** Retail lets important sounds replace others.
3. **Particles that retail draws at random** look different.
4. **No multiplayer**, no video modes.
5. **Parity tool.** `asset_checks.py` still calls the format of the recordings unknown and gives four
   warnings, three of them for that. More under Network.
6. `world_realtest` ends with exit code 0 although it counts 1135 script faults†, because it lacks the
   providers the engine installs. It proves nothing, and `tools/run_tests.sh` does not run it.
7. **Three audits have no resolution yet**, and their findings were not checked for this report:
   `menu-options-bindings.md` (17 findings, verdict "fail": settings on the 3DS, damaged or large
   settings files, two video options not saved, keys stuck after the window loses focus),
   `playthrough.md` (7: among them the order in which actors and moving brushes are met) and
   `bottom-screen-clock-outline.md` (touch on a PDD tab also turns the view, the clock while paused).

Found by the first version of this report and fixed since: the default camera view, see-through faces
(15,370 faces on 23 maps), menu options without effect, a pack codec ported from a source without a
licence, and test suites that passed without testing.

## Tests run for this report

| What | Result |
|---|---|
| `tools/run_tests.sh` with both packs | 43 suites pass, none fails, 2 skipped for lack of movies and recordings† |
| the two skipped ones and `scene-demo`, with `TC/` | 3 pass: 14 of 14 movies equal to ffmpeg; demo loop 828 checks; 1799 frames of DEMO1 without an untextured face† |
| `assettool verify` on both packs, `vpktool repack` | see Asset tools† |
| `tools/parity` selftest and asset suite | 7 pass; 22 pass, 4 warnings, 1 skipped† |
| `demo_parity.py` on all three recordings | 405 of 408 actors equal; details below† |
| 23 maps, 200 frames with movement and fire | `faults=0`, `dropped=0` on every map† |
| the bot's recorded keys on the plain engine | 18 level entries, `faults=0`† |
| 3DS build of this commit in the emulator, 23 maps | runs, `faults=0`; times in `PORT-3DS.md`† |

---

## Resource and VPK — Retail

**Matches.** Both shipped packs open, all 2169 + 23 entries are found. `vpktool` unpacks both and
packs them again byte for byte†. The engine's reader gives the same bytes as the tool for the entries it
samples (`resource/tests`)†. The search order was audited (`resource-zone-audit.md`,
`phase3-res-mm-audit.md`). The codec was written anew from `research/notes/formats/rle-codec.md`; a second
model found no text taken from the Raven source (`rle-codec-similarity.md`).
**Port decisions.** Up to 8 packs, the first match wins. The tools refuse names that leave the output
folder.
**Not verified.** The retail program reading a pack made by these tools.

## Zone memory — Audited, Self

**Matches.** Header layout, first fit, tags and purging follow `0x43fdc0`/`0x440140`
(`resource-zone-audit.md`, `phase3-res-mm-audit.md`); 178 checks†.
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
`lightMapOffset` is exactly the offset of the first light map and `collDataOffset` is -1†. The port
checks this when a map loads and logs a mismatch; `--no-map-check` switches the check off, which is
retail's behaviour. The loaded map is the same either way (`map/tests/map_header_test.c`)†.
**Port decisions.** Damaged files are refused with a message where retail stops the program.

## Collision — Audited

**Matches.** `world_collide.c` ports the mover `0x461700` and brush pushing `0x467c20`. The audit
(`actor-physics.md`) raised two objections that the machine code refuted, and four that were fixed.
Collision uses the face outline without inward corners, as the loader builds it (`31c1e33`). Brushes are
swept in falling slot order (`9fcedc9`), which is retail's order as long as none was linked again. For
moving brushes and for actors a new audit says otherwise (`playthrough.md` F3, F4; open).
**Known difference.** Results can differ in the last bits: retail computes with x87 at 24 bits.
**Not verified.** The clipping arithmetic case by case (`actor-physics.md`, "What I did NOT verify").

## Renderer — Retail (one frame), Audited

**Matches.** One pose of the running original was captured with its camera values
(`research/reference/frames/company_spawn_t00s.png`, not in the repository). The port's live game shows
the same view there: median difference 2.3 levels, 50 % of the pixels within 2, 76 % within 8, HUD and
player included†. On the lit floor the mean colour differs by 0.2 levels or less, single pixels by 1.3 to
2.9; on the patterned walls and the desk by 9 to 10†. The capture is 640x480 and was reduced to 320x200,
which accounts for part of that.
See-through faces, textures with holes and moving liquids follow `0x4934c0`, `0x493970`, `0x4860c0` and
`TEXT\LIQUID.TXT`; faces nearer than 20 units are cut as in `0x48fc10`. An audit with 14 findings is
resolved (`see-through-faces.md`). In the captured view hardly any of this is visible.
**Gaps.** Moving lights are not added.
**Port decisions.** Coverage and depth are organised differently from retail's spans; pictures were
compared before and after each change (`frame-time.md`, `see-through-faces.md`). On the 3DS at most 64K
texels of light are computed per frame, and a coarser mip fills in.
**Not verified.** Any second pose and any other map against retail. No picture with water, glass, a
fight, a door or an explosion was compared.

## Scene and visibility — Self

**Matches.** The order of the tree walk was audited (`phase3-render-audit.md`). The first 1799 frames of
DEMO1 play back without an untextured face†.
**Port decisions.** Extra culling of subtrees and hidden boxes. Tests show that it changes no picture,
not that the picture is retail's.
**Not verified.** The set of visible faces against retail.

## Sprites and HUD — Retail (one frame), Audited

**Matches.** Status bar, digits and icons sit where the capture has them; mean difference in the two
HUD corners 1.9 and 2.5 levels, with a different ammunition count†. An ammunition of -1 shows as `01`,
as in retail (`PARITY-REPORT.md` 3a). Weapon list, chat, text windows and icon selection were audited
(`hud-*.md`).
**Gaps.** Particle looks that retail draws at random are the port's own. The keys of the chat panel are
not ported.
**Not verified.** Chat, scores, weapon list and pickup messages against retail pictures. Sprite types
other than those in the one capture.

## Animation — Retail

**Matches.** Frame durations of the three recordings: 250 of 255 transitions seen at least 5 times on
both sides agree within one frame†. Of 408 actors in the same place 364 show the same frame, 27
another phase of the same animation and 17 another animation (idle variations are random)†.
**Not verified.** Animations that never occur in the recordings.

## Scripts and VM — Audited, Self

**Matches.** The opcode table agrees with the recovered compiler header and with the interpreter
`0x455a40` (`phase3-pcode-opcodes-audit.md`). Every one of the 136 primitives that `SCRIPTS.RPC` calls
exists in the port†. All 23 maps run 200 frames without a script fault†, and so does the bot's run of
17 minutes over 15 levels†. Message pump and argument names: `message-pump.md`,
`analysis/pcode-messages.md`.
**Port decisions.** A faulty script stops its actor and is counted. Retail would read stray memory.
**Known difference.** Two latent cases of texts from outside the string table (`script-names-stack.md`,
F4 to F6).
**Not verified.** That each primitive does what retail's does: the audits took samples, and the fixes
that followed `script-prims.md` were not audited again.

## Entities and world — Retail (level start)

**Matches.** At 0.1 s MISSION has 285 live actors (retail 279), BAMC 335 (326), PRISON 301 (301)†.
Actors in the same place: 405 of 408 equal in all 20 transmitted fields; the other three are `mate`
actors caught in another state†. PRISON's four measured doors open at retail's speeds†.
**Known differences.** The surplus in MISSION and BAMC is put down to chance items; that is not proven.
Counts drift apart later because the port's player does not fight.
**Not verified.** Health, script variables and monster decisions: a recording does not contain them.

## Physics — Retail (speeds), Audited

**Matches.** Gravity -2400 units/s2 and four projectile speeds agree†. Player: forward 297 (retail 296),
backward 223 (222), turning 173 degrees/s (172 to 177)†.
**Known differences.** Of 43 animations with enough samples on both sides, 28 move within 8 % of
retail's median speed†. Most of the other 15 are attacks and jumps in fights that only the recorded
player fought. For `master_walk`, `beret_ready` and `beret_walk` this was shown
(`PARITY-REPORT.md` 3a). For the rest it is an assumption.
**Not verified.** Jump heights, swimming, conveyor and wind effects, falling damage.

## Camera — Retail (start view)

**Matches.** The game's own camera script runs, with `looktoggle` on from the start as in retail. At the
COMPANY start the eye is at 960, -824, 432.4, yaw -90.0, pitch -65.0†; the running original had 432.46,
-90 and -65.29. The recordings have the same tilt of 25 degrees in 2380 of 2388 samples†.
**Port decisions.** The 0.29 degrees are taken for retail still easing towards 25; that was not proven.
**Not verified.** Camera spots, low ceilings, the three camera heights and the death view against retail.

## Input and key bindings — Audited (partly), Self

**Matches.** Actions, key names and the capture of a new key follow `0x43b4d0`, `0x4f0760`, `0x444390`;
mouse and joystick use retail's variables and law; the turn rate is retail's 160. Tests: 102 checks†.
**Port decisions.** `bind.h` PD-B1 to PD-B3: WASD and Space as jump by default (`bind LoadRetail` gives
retail's set), P for the PDD. `input.c` PD-I2: a mouse movement turns equally far at every frame rate.
**Open.** `menu-options-bindings.md`, see the list above.
**Not verified.** The feel of the mouse against the original.

## Console and settings — Audited (partly), Self

**Matches.** Separators, `wait`, variables and `exec` were audited (`console-core.md`, `console-ui.md`).
`TNP.CFG` and `userdef.cfg` are read at start; settings are written on exit and when the menu closes
(`settings_selftest`, 55 checks†).
**Gaps.** The arithmetic forms `+%%name`.
**Port decisions.** Settings are read and written only in a game somebody watches, not in tests.

## Menu — Audited, Self

**Matches.** Order, texts, ranges and steps of the items (`menu-values.md`, `save-menu-pdd.md`);
138 checks†. Volume, mouse, joystick and the sensitivities work; keys can be remapped.
**Gaps.** Multiplayer and video modes are greyed out. CD entries are too when no tracks are there.
**Not verified.** The look against the captured retail menu pictures.

## Saved games — Self

**Matches.** What is kept follows retail's writer `0x472c30` in content, all eleven rules included.
A saved game continues in a new process exactly as without saving (COMPANY and PRISON)†. Damaged files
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
**Gaps.** With all voices busy a new sound is dropped; retail lets important sounds replace others.
**Not verified.** The sound itself against retail, by ear or by measurement.

## Music — Self

**Matches.** All 21 tracks are read without a bad event†; packed files are refused as in retail
(`pal-n3ds-mds.md`, F07). On the desktop the CD tracks play from `Music/TrackNN.ogg` by retail's rule
(`0x41b010`).
**Port decisions.** A small synthesiser replaces the MIDI device, so instruments sound different. The
3DS plays the MIDI score only.
**Not verified.** Whether each level gets the track retail plays.

## Cutscenes and demo loop

**Matches.** All 14 shipped movies, 2516 pictures and 3,700,397 samples, decode as in ffmpeg†. The queue,
the fades and the endings follow `0x414660` to `0x416290`; 166 checks†. Audit resolved (`cutscenes.md`).
The demo loop shows menu, title picture and the three recordings (`0x416200`); 828 checks†.
**Port decisions.** `engine_flic.h` PD-FL1 to PD-FL8, among them: any key skips a movie, and effects are
silent during one.
**Not verified.** An ending reached by playing: the tests start them by command.

## Network and recordings — Retail (reading), Self (rest)

**Matches.** All three recordings decode to the last byte, by two decoders that agree on all 232,515
actor records compared†. They play back in the port, also across a level change
(tested with DEMO1 and DEMO2 joined).
**Gaps.** There is no multiplayer game: no hosting, joining or other players. DirectPlay and IPX are
gone; a UDP link exists (`--netudp`) and is tested only against itself. Recording is not possible.
**Findings of `demo-parity.md` that were left**, checked against the code:

| Finding | State | Where |
|---|---|---|
| F2 old layout in the tool's text | open, harmless | `tools/parity/DESIGN.md:87-94`, `asset_checks.py:685-734` |
| F3 Python decoder ignores reliable framing | open; the shipped files have none: all 11,957 messages are class 0, the longest is 861 bytes† | `demo_stream.py:176-195` |
| F4 the decoders treat damaged counts differently | open, damaged files only; no shipped message has type 0x42† | `demo_stream.py:133-173`, `dispatch.c:70, 108, 314, 370, 433` |
| F5 two fields should be floats | refuted: retail stores the integers unchanged (`0x41bd28`, `0x41bd40`) | `clactors_entity.c:83-109` |
| F6 the writer cuts off, retail rounds | open; only the tests call the writer | `sizebuf.c:120-149`, `entity_delta.c:266` |
| F7 one-shot flag cleared in one case less | open in the text, without effect: after every write the baseline lacks the flag, so a set flag always shows as a change | `entity_delta.c:270` |
| F8 a damaged message is applied in part | not a defect: retail applies it record by record as well. The comment on `tmp` is misleading | `dispatch.c:447, 594` |
| F11 choice of the recorded player, `--map` not compared with the recording | open, `--demo-follow` only; right for the three shipped files | `engine_demo.c:210-217, 580-592, 620` |
| F12 old bytes in a client record after an actor is removed | open, without effect: nothing reads them | `clactors_entity.c:95-112` |

Two findings of `level-players-camera.md` are open too: F9, the comment `engine_frame.c:20-67` still says that
the camera's script cannot run; F11, `engine_script.c:55-90, 204`: a word longer than 7 letters or a line
longer than 127 is misread without a warning, and `shot` does not refuse a row length of 0 or less. Both
concern readers and testers, not players.
**Not verified.** Any exchange with the original program.

## PAL, desktop — Self

**Matches.** The engine uses no platform call outside the PAL (`make boundary`)†.
**Not verified.** Windows and macOS builds. Sound latency. The window's size and full screen on more
than one monitor.

## PAL, 3DS — Self (emulator)

**Matches.** The engine sources of this commit build unmodified and run all 23 maps in the Azahar
emulator set to Old 3DS†. Damaged card writes and crashes were simulated there (`see-through-faces.md`,
F-08).
The sound mixer starts and runs when the emulator is given a stand-in for the DSP firmware†; nobody
listened to it for this report.
**Not verified.** Anything on a real console. The list is in `PORT-3DS.md`.

## Asset tools — Retail

**Matches.** Shipped files taken apart and rebuilt: 1033 of 1033 `.TEX` from their mips, 650 of 650
`.SFD`, the `.SEQ`, 21 of 21 `.MDS`, 23 of 23 `.VBM`†. The engine loads all of them†. A second model found
no function, comment or message taken from the Raven sources (`level-tools-similarity.md`).
**Known differences.** Smaller mips made anew match 213 of 1033 files and 94.06 % of the texels†.
FACIFY's lighting is simplified. MnuGen is not built. The 3ds Max exporter has no replacement; `.ra1` is
the way in.
**Not verified.** The original tools' output for the same input, except `DEMO1`. The retail game
loading a file made here.

## Played through — Self

A recording of key presses, 13,194 lines with nothing but `down` and `up`, starts at the main menu,
picks Recruit and plays on the plain engine without the bot. Replayed for this report: 18 level entries
after COMPANY, no script fault, no dropped message, 17 minutes of game†
(`tools/playthrough/README.md`; the keys were not in the repository at this commit, they are being added).

*What it shows.* The way from COMPANY to GENERATE can be played: doors, lifts, keys, exits, vehicles and
fights work well enough, across 15 of the 23 maps, without a script fault.

*What it does not show.*
- That a person could do it. The bot reads the whole state of the game: every actor, brush and polygon.
  It tries each level several times and goes on with its healthiest result. The run has fixed steps of
  1/30 s, no movies and no saved settings.
- That the levels play as in retail. There is nothing to compare with: the shipped recordings hold what
  the server sent, not the keys, and each covers about 90 seconds of one level.
- MISSION and PROVING: the bot only passes through. PROVING's gauntlet and MISSION's station were not
  played, and TRANSIT and ZOO are partly crossed again on the way back.
- The end of the game. It stops at GENERATE. COLOSSUS, CATHEDRA, SEWER, RIVER and MALL have not been
  entered in play; the three KAW maps are for several players. Work on the ending is running.
- The other skills. Mercenary was played on COMPANY and PRISON only (README, not repeated here).

---

## Provenance

`python3 tools/provenance_check.py`: 411 source files, none without a statement, none marked
`source-derived`†. The script reads what a file claims; it cannot know whether the claim is true.
`src/engine/net/huffman.c` contains 256 numbers read out of `tnp.exe`; without them no packet of the game
can be decoded.

## Exit criteria of Phase 3 (PROJECT-SPEC 3.4)

| Criterion | State |
|---|---|
| Demo levels play to completion with replay parity | **Not met.** The recordings are on MISSION, BAMC and PRISON. *Completion:* the bot crosses PRISON and BAMC from an entry to an exit; MISSION is only passed through. *Replay parity:* measured at the start of these levels and for speeds, timing and doors. No recording covers a whole level or contains keys, so parity over a level's course has not been shown and cannot be shown with this material |
| No platform API outside the PAL, core compiles unmodified elsewhere | Met: `make boundary`†, 3DS build of the same sources† |
| Provenance per source file | Met as far as a statement in every file goes† |
| Full asset set loads from the user's copy, nothing bundled | Met for `.VBM`, `.TEX`, `.SFD`, `.SEQ`, `.MDS`, `.WAV`, `.AVI` and `SCRIPTS.RPC`†. No game file is in the repository† |

The first criterion needs either a decision that level start, speeds and timing are enough, or traces
from the running original over a whole level.
