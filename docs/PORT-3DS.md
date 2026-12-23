# Nintendo 3DS port — decisions, controls, budgets

Status of commit `9fcedc9`, 2026-12-23. Everything here is measured or marked as not yet done.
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
| Renderer | Software, on the ARM11, into the engine's 8-bit frame | In the one pose compared with retail the lit floor agrees within one colour level (`CONFORMANCE.md`, Renderer), and with a coverage buffer it draws tens of faces per frame, not thousands. PICA would need every lit surface as its own texture. Revisit only if the frame target cannot be met. |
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
heap, in million bytes: 23.3 to 26.8 over the 23 maps (200 frames with movement and fire; MISSION is the
largest), 30.2 in a longer fight on COMPANY, 25.5 after five changes of level. The program itself adds 2.9
and the linear heap 4. That makes about 37 at most, of 64 MB.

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
| SELECT | accept |
| Touch drag | turn (mouse look) |
| Touch, a tab of the PDD | open that section |

No button drops things, chooses a weapon backwards, changes the camera or aims up and down, and there is
no text entry (saved games keep the suggested name). Saving and loading go through the menu.
`userdef.cfg` in `sdmc:/3ds/tnp/` keeps the settings; it can hold other bindings.

## Bottom screen

The PDD is always there and never covers the game. It starts with the area map. Its eight tabs are
touch buttons, and a script that opens a section turns to that page. At a level exit it shows the
choice of destinations. Because a redraw costs about 65 ms on an Old 3DS (emulated, `25beeac`), the page
is drawn only when it changes: at once for a new page, four times a second at an exit, and otherwise at
most every two seconds and only if its data differ (`Engine_SecondScreen`).

## Performance

Azahar, set to Old 3DS. Milliseconds per frame; the target of 30 frames per second is 33.3. Player standing
at the start of the level, mean of frames 61 to 180, sound off.

| Map | Mean | Worst | Map | Mean | Worst |
|---|---|---|---|---|---|
| COLOSSUS | 26.3 | 26.8 | MISSION | 36.6 | 37.2 |
| MALL | 27.0 | 27.6 | MCC | 38.4 | 45.4 |
| KAW1 | 27.9 | 29.6 | **COMPANY** | 38.7 | 41.0 |
| ILABS | 28.7 | 29.6 | CAMPUS | 39.8 | 43.1 |
| DOME | 30.9 | 43.5 | **SEWER** | 40.4 | 42.3 |
| **RIVER** | 33.7 | 42.4 | GENERATE | 40.6 | 52.1 |
| MDEPOT | 34.4 | 41.3 | BAMC | 41.6 | 43.7 |
| PROVING | 34.5 | 37.5 | **PRISON** | 43.5 | 46.7 |
| KAW3 | 35.5 | 36.6 | NUCLEAR | 43.8 | 47.9 |
| CATHEDRA | 35.8 | 37.0 | KAW2 | 46.5 | 50.6 |
| **TRANSIT** | 35.9 | 38.6 | ZOO | 47.5 | 48.2 |
| DOWNTOWN | 36.4 | 49.8 | | | |

| Other runs | Mean | Worst |
|---|---|---|
| COMPANY, scripted gunfight, 360 frames | 42.4 | 79.4 |
| DEMO1 played back, 1140 frames | 34.0 | 68.4 |
| COMPANY, standing, **with sound** | 40.7 | 43.7 |
| COMPANY, gunfight, **with sound** | 45.2 | 83.0 |

So 5 of 23 maps reach the target when nothing happens, and the game runs at 21 to 38 frames per second. The
emulator plays sound only if a file `dspfirm.cdc` is present; without it the mixer does not run. The two
runs with sound used an empty stand-in file. They cost 2 to 3 ms more, so all other figures are too low by
about that much.

From the start of the program until everything is loaded: 1.6 to 4.4 s (KAW1 and DOWNTOWN), emulated. The
emulator reads the card faster or slower than a real one; that is unknown.

| History, COMPANY standing | ms |
|---|---|
| 2026-12-22, before the work | 357 |
| `83b814d` | 70 |
| `c47cba9` | 61 |
| `fbdfb73` | 43.5 |
| `96ce32a`, right view and see-through faces | 37.9 |
| `9fcedc9` | 38.7 |

The older figures are from the commit messages. Those before `96ce32a` were taken with the camera looking
straight down and without see-through faces.

**Old 3DS hardware:** no figures. **New 3DS:** not measured.

## Never tested on a console

There has been no run on hardware at all. In particular nobody knows:

- the frame times, and whether the emulator's are right;
- **sound**: effects, music and the sound of movies through the real DSP and a real `dspfirm.cdc`;
- leaving through the **HOME** menu, sleep mode, and returning from either;
- the **D-pad**: next weapon, choosing and using an item (`2268ac8`);
- the **crash handler** and the log's last lines (simulated in the emulator only);
- the speed of the **SD card**: loading a level, reading a movie, writing the log and a saved game;
- the touch screen's tabs (a drag across one also turns the view, `bottom-screen-clock-outline.md` A1, open), the Circle Pad's dead zone, the `.cia`.

## Exit criteria of Phase 4 (PROJECT-SPEC 4.4)

| Criterion | State |
|---|---|
| A demo level playable on Old 3DS hardware at a stable target framerate, memory budget met | **Not met.** No hardware run; in the emulator most maps miss 30 frames per second. The memory budget holds in the emulator |
| No bundled assets; works on the user's copy | Met. The packs are read as they are, there is no packer |
| Both screens used without breaking the original's meaning | Done, tested in the emulator |
| Every substitution documented | Met: the table of decisions above |
