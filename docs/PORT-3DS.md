# Nintendo 3DS port — decisions, controls, budgets

Status of commit `ad3479f`, 2026-12-23. Everything here is measured or marked as not yet done.
Verified in the Azahar emulator only; **no run on console hardware has happened yet**.

## Build and install

```
make -C src/pal/n3ds            # build/tnp.3dsx   (homebrew launcher)
make -C src/pal/n3ds cia        # build/tnp.cia    (needs makerom)
```

Needs devkitARM + libctru. Copy your own `TNP.VPK` and `MAPS.VPK` to `sdmc:/3ds/tnp/`.
Neither package contains game data. `sdmc:/3ds/tnp/tnp.log` holds the last run's log, and an
optional one-line `tnp.args` overrides the command line (map, frame count, input script).

The engine core and `src/asset` compile unmodified; everything console-specific is in
`src/pal/n3ds/`. For cutscenes, copy the movies to `sdmc:/3ds/tnp/AVIS/` (69 MB); without them they are
skipped.

## Decisions (spec §4.1)

| Topic | Decision | Why |
|---|---|---|
| Renderer | Software, on the ARM11, into the engine's 8-bit frame | In the one pose compared with retail the lit floor agrees within one colour level (`CONFORMANCE.md`, Renderer), and with a coverage buffer it draws tens of faces per frame, not thousands. PICA would need every lit surface as its own texture. The graphics chip is not used at all. |
| Second processor | The system's core draws bands of rows, turns the finished picture into the panel's colours beside the next frame, and mixes sound (`src/pal/common/jobs.c`) | An Old 3DS lends up to 80 % of it. The port asks for 80, 50, then 30 %; without it the game does everything itself. Pictures are the same either way (`two-cores.md`) |
| Effects | Half of the flamethrower's glow and smoke is left out | Its sprites lie on top of each other and cost the most (`actor_fx.h`) |
| Coloured light | Not there | As far as found, the original has it only on a 3D card |
| Resolution | 320x200 internal, scaled at present to the full 400x240 top screen (x1.25 by x1.2) | Within 4 % of uniform, no bars, and all pinned HUD coordinates stay valid |
| Colour | Palette lookup to RGB565 at present time | Gamma and palette effects cost nothing in the renderer |
| Assets | Read the original packs in place; no repacking | The packs are random access and members load on demand, so per-level subsetting saves SD space but no memory |
| Music | Software synth plays the original `.MDS` files (`src/pal/common/mds_synth.c`) | No MIDI hardware. All 21 tracks parse with no bad events |
| CD audio | Dropped | No drive; music comes from the MIDI score. The desktop's `TrackNN.ogg` files are not played either |
| Sound | One software mixer into a DSP stream, 22 050 Hz | Same voice rules as the desktop backend. Needs the console's `dspfirm.cdc`; without it the game runs silent |
| Cutscenes | Played from the original `.AVI` files (`src/pal/common/avi.c`) | The decoder equals ffmpeg's output on all 14 movies, checked on the desktop |
| Networking | Not available | Single player only |

## Memory

Old 3DS homebrew has 64 MB (80 MB as an installed title).

| Budget | Size |
|---|---|
| Main zone (map, textures) | 16 MB |
| Baked surfaces (`SCENE_MUNGE_CACHE_BYTES`) | 8 MB |
| Sprite sheets (`SPRITE_CACHE_BYTES`) | 6 MB |
| Linear heap (DSP buffers) | 4 MB |
| Stack | 256 KB |

Light is baked at most 64K texels per frame (`SCENE_BAKE_BUDGET`); a coarser mip is shown until
the fine one is ready. The values are in `src/pal/n3ds/Makefile` and `main_n3ds.c`.

**Measured** in the emulator with a build that writes the heap's size in front of every log line. Largest
heap, in million bytes: MISSION 27.4, ZOO 26.9, DOWNTOWN 26.6, GENERATE 25.4, KAW1 24.7 (200 frames with movement
and fire), and 30.8 in a fight on COMPANY. The program itself adds 3.2 and the linear heap 4. That makes about
38 at most, of 64 MB. The other maps were not measured on this commit.

From the start of the program until everything is loaded: 1.6 s (KAW1) to 4.3 s (DOWNTOWN) on these maps,
emulated. How fast a real card is, is unknown.

*Open:* free memory on a real Old 3DS, as `.3dsx` and as `.cia`; memory during a cutscene; a session of
an hour.

## Controls

| Input | Action |
|---|---|
| Circle Pad | move, strafe; menu navigation |
| D-Pad | up: next weapon; left/right: choose item; down: use item; in menus: navigation |
| L / R | turn |
| A (or ZR) | fire; menu accept |
| B | jump |
| Y | use |
| X (or ZL) | run |
| START | menu |
| SELECT, pressed alone | accept |
| SELECT held + D-Pad | up: previous weapon; down: medkit; left: crouch; right: stand up |
| SELECT held + L / R | aim down / up |
| SELECT held + B / A | aim level / drop weapon |
| SELECT held + Y / X | camera mode / run lock |
| SELECT held + START | quick save |
| Touch drag | turn (mouse look); not when the drag begins on a tab |
| Touch, a tab of the PDD | open that section |

There is no text entry (saved games keep the suggested name). Quick load is in the menu. `userdef.cfg` in
`sdmc:/3ds/tnp/` keeps the settings; it can hold other bindings, and Remap Controls works.

## Bottom screen

The PDD is always there and never covers the game. It starts with the area map. Its eight tabs are
touch buttons, and a script that opens a section turns to that page. At a level exit it shows the
choice of destinations. A redraw costs 22 ms on an Old 3DS (emulated, `e453471`; 63 before). The page
is drawn only when it changes: at once for a new page, four times a second at an exit, and otherwise at
most every two seconds and only if its data differ (`Engine_SecondScreen`).

## Performance

Azahar, set to Old 3DS. Milliseconds per frame; the target of 30 frames per second is 33.3.

**What these figures are worth.** As far as known the emulator has no model of the caches and puts no limit
on the second processor, which a real console does; this was not checked for this document. Sound is off unless said otherwise. So a console can be slower, and
nobody knows by how much.

**Four places a map**, standing and then turning while shooting, 1411 frames each. "Before" is the build
without the second processor, on the morning of the same day.

| Map | Before, mean | Mean | Within 33 ms | Worst |
|---|---|---|---|---|
| COMPANY | 55.8 | 27.4 | 93 % | 73 |
| BAMC | 60.4 | 31.1 | 68 % | 62 |
| PRISON | 49.4 | 25.3 | 92 % | 76 |
| MISSION | 53.4 | 27.3 | 74 % | 98 |
| SEWER | 41.1 | 20.6 | 96 % | 72 |

**With sound** (an empty stand-in for the DSP firmware, so the mixer runs but nothing is heard): COMPANY 28.5,
BAMC 32.2. That is about 1 ms more.

**Every map**, player standing at the start, mean of frames 61 to 180:

| Map | Mean | Worst | Map | Mean | Worst |
|---|---|---|---|---|---|
| COLOSSUS | 10.3 | 11.4 | PRISON | 20.4 | 30.4 |
| KAW1 | 12.3 | 17.2 | GENERATE | 20.5 | 32.4 |
| ILABS | 12.4 | 14.0 | MISSION | 20.5 | 21.8 |
| MALL | 16.6 | 17.5 | PROVING | 21.2 | 25.6 |
| CATHEDRA | 16.8 | 18.5 | KAW2 | 21.9 | 24.7 |
| KAW3 | 17.1 | 19.6 | NUCLEAR | 25.5 | 28.0 |
| DOWNTOWN | 17.9 | 27.2 | CAMPUS | 26.4 | 29.4 |
| BAMC | 19.5 | 21.2 | DOME | 26.9 | 30.6 |
| TRANSIT | 19.6 | 21.7 | MDEPOT | 28.1 | 31.4 |
| COMPANY | 19.6 | 46.3 | SEWER | 28.2 | 33.0 |
| RIVER | 20.2 | 23.2 | ZOO | 32.8 | 41.9 |
| MCC | 20.2 | 32.5 | | | |

All 23 maps stay below 33.3 ms on average when nothing happens; ZOO is the closest. A scripted gunfight on
COMPANY (360 frames) takes 21.5 on average, 46.5 at worst; DEMO1 played back (1140 frames) 22.6 and
41.7.

**The whole game on the emulated 3DS.** The recorded game (`tools/playthrough/routes/ending_recruit.keys`, 68,078
frames, menu to ending, 27 level starts, 17 different levels) was run in Azahar set to Old 3DS, on the code of `ad3479f`,
without sound or movies. It reaches the ending without a crash, a script fault or a failed allocation, and the
script counters at the end are those of the desktop run (843,619 routine runs, 400,555 messages).

Mean over all frames: 33.6 ms, of which about 6 ms are the test's own (it searches the 32,000 lines of the key script in
every frame), so about 28 ms for the game. By level, less those 6 ms: COLOSSUS 20, NUCLEAR 22, MISSION 26, BAMC 27,
MCC 29, COMPANY 30, GENERATE and PROVING 34, PRISON 40, ZOO 41 (only 540 frames). PROVING spent 14 ms in the movement
of actors, three times as much as other levels; since `f565ffc` it is 3 ms (whole frame, less the test's 6 ms: 23), and
the mean over the whole game is about 26 ms instead of 28. The longest frames are level loads (up to 5.6 s, emulated card).
The largest heap was not logged.

**Old 3DS hardware:** no figures. **New 3DS:** not measured.

## Never tested on a console

There has been no run on hardware at all. In particular nobody knows:

- the frame times, what the caches cost, and how much of the second processor the system gives;
- **sound**: effects, music and the sound of movies through the real DSP and a real `dspfirm.cdc`;
- leaving through the **HOME** menu, sleep mode, and returning from either;
- the **D-pad** and the combinations with SELECT;
- the **crash handler** and the log's last lines (simulated in the emulator only);
- the speed of the **SD card**: loading a level, reading a movie, writing the log and a saved game;
- a write to the card that is cut short (the recovery of settings and saves is tested on the desktop only);
- the touch screen's tabs, the Circle Pad's dead zone, the `.cia`.

## Exit criteria of Phase 4 (PROJECT-SPEC 4.4)

| Criterion | State |
|---|---|
| A demo level playable on Old 3DS hardware at a stable target framerate, memory budget met | **Open** until there is real hardware. In the emulator five levels run at 20 to 31 ms on average, with 4 to 32 % of the frames over 33 ms; the memory budget holds there |
| No bundled assets; works on the user's copy | Met. The packs are read as they are, there is no packer |
| Both screens used without breaking the original's meaning | Done, tested in the emulator |
| Every substitution documented | Met: the table of decisions above |
