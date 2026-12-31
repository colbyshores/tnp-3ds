# Nintendo 3DS port — decisions, controls, budgets

Status of commit `1c05d92`, 2026-12-24. Everything here is measured or marked as not yet done; tables name the
commit, the renderer and the machine they were measured with.
**Runs on a real Old 3DS since 2026-12-24**: the whole recorded game, menu to ending, with the 3D card. No play by hand is on record yet.

## Build and install

```
make -C src/pal/n3ds            # build/tnp.3dsx   (homebrew launcher)
make -C src/pal/n3ds cia        # build/tnp.cia    (needs makerom; the whole game, about 290 MB)
make -C src/pal/n3ds public     # build/public/tnp.cia (the same without anything of the game, 2 MB)
make -C src/pal/n3ds package    # build/3ds/tnp/   (all that goes to sdmc:/3ds/tnp/ but the two packs)
```

Needs devkitARM + libctru. There are three ways to have it on the console:

- **`tnp.cia`**, to install: complete. `make cia` puts your copy's packs, movies, music and recordings and the HD textures inside
  (`GAME=` directory, default `TC/`; `make romfs` alone makes the folder that goes in). Nothing has to be copied to the card.
- **`public/tnp.cia`**, to install: the program alone. It reads the game from `sdmc:/3ds/tnp/`: `TNP.VPK` and
  `MAPS.VPK`, and if they are there `DEMO1.DEM` to `DEMO3.DEM`, `AVIS/`, `Music/` and `Textures/`. If the first two are missing it says so. It is
  the same title as the complete one: installing one replaces the other.
- **`tnp.3dsx`**, for the Homebrew Launcher: the program alone, with the same files on the card.

All keep settings and saved games in `sdmc:/3ds/tnp/`, so they share them. `sdmc:/3ds/tnp/tnp.log` holds the last run's log, and an
optional one-line `tnp.args` overrides the command line (map, frame count, input script, `--renderer`).
What to try on a console, and in which order: `HARDWARE-TEST.md`.

The engine core and `src/asset` compile unmodified; everything console-specific is in
`src/pal/n3ds/`.

**Converted files are kept in `assets/cache/`** (215 MB: movies, music, both texture packs), for every build folder and through `make clean`; only
what is new or changed is converted again. With them `make cia` takes a minute or two instead of a good half hour. Git ignores the folder, because
most of it is the original game. `CACHE=` names another one.

**HD textures**: `package` makes the pack of the pictures in `assets/hd` (`tools/hd/packs.sh`; needs python3 with numpy and Pillow). The
first time takes some minutes, afterwards it is only made anew when a picture has changed.

**Movies and recordings** come from your copy of the game (`GAME=` a directory with `DEMO1.DEM` and `TNP/AVIS`, else `TC/`). Every
build makes the console's own kind of movie of the `.AVI` files that are new (`assets/cache/AVIS/*.moflex`, 20 MB for 29 movies; needs
ffmpeg), and `package` puts them and the three recordings beside the program. The recordings are what plays behind the menu; without
them the first level stands there. Movies that are missing are skipped. There are 29; the
Steam version (app 2057910) has them all (`GAME="…/steamapps/common/Take No Prisoners"`), some copies only 14: without the logos, half
of the intro and the flight to the prison.

## Updates

The published game (`make public`, not the `.3dsx`) looks for a newer version once a start, as the owner's other ports do and with the same
library (`src/third_party/3ds-updater`): at the archive.org item `tnp-3ds` first, and at the latest release of `colbyshores/tnp-3ds` on
GitHub only if that has no `tnp.cia` to offer. Without a wireless network or a newer version nothing is said. The complete `tnp.cia` does not
look, because what is offered has no game in it.

A line under the main menu offers it: **Y** installs, **B** breaks the download off, **A** starts the new version afterwards; touching
the line does the same. Meanwhile the menu is locked, and while the game is replaced the recording behind the menu and the music stop,
because they would be read from the file that is being replaced. Saved games and settings stay. `checked=0` in
`sdmc:/3ds/tnp/updater.cfg` switches it off; `updater.log` beside it has the reason of a failure.

`src/pal/n3ds/pal_n3ds_update.cpp` is the console's side, `src/engine/engine_update.c` the menu's. While it is up it takes 4.1 MB, so it goes as
soon as there is nothing to offer, before a level is loaded and before a network game.

For a release: raise `src/pal/n3ds/VERSION` (`1.01`; the counter goes to 15, then `2.00`), commit, `make cia`, install that file on a console and
start it, then

```
ia upload tnp-3ds build/tnp.cia --remote-name=tnp.cia
ia metadata tnp-3ds --modify version:1.01            # only when the file is there
```

The console refuses a version that is not newer, and the build checks that the file has the number in `VERSION`.

## Decisions (spec §4.1)

| Topic | Decision | Why |
|---|---|---|
| Renderer | The graphics chip (PICA200, citro3d), called **3D card** here; the 3DS offers no choice. The **software** renderer on the ARM11, into the engine's 8-bit frame, is the reference; it takes over if the chip cannot be opened, and `--renderer software` starts it for tests. The PC keeps the choice | In the one pose compared with retail the software's lit floor agrees within one colour level (`CONFORMANCE.md`). The chip takes the drawing off the processor and shows the original's 3D mode; on a console it is twice as fast as the software (Performance) |
| Second processor | The system's core draws bands of rows, turns the finished picture into the panel's colours beside the next frame, and mixes sound (`src/pal/common/jobs.c`). With the 3D card it hands the picture to the chip and then prepares the next one's faces while the game does the actors (`console-two-cores.md`) | An Old 3DS lends up to 80 % of it. The port asks for 80, 50, then 30 %; without it the game does everything itself. While a level is read it is content with 30: the card's service runs on that core, and a read takes 26 ms beside 80 %, 11 beside 30 (`console-speed.md`). Pictures are the same either way (`two-cores.md`) |
| Pace | In an ordinary game a picture stays for two refreshes, 30 a second, and for three when the next one is late, 20 a second. Test runs with `--profile` or a script go as fast as they come | Even steps look calmer than a rate that jumps (`src/pal/n3ds/pace.h`, `pacing.md`) |
| Coloured light | With the 3D card only. Options, Video: Light "Original" as in 1998 or "Bright" (starts so, a port decision); Shadows "Original" or "Fine", with the light maps' shadows (starts so). At most 8 moving lights for a draw, the strongest | The original has it only on a 3D card, too |
| Stereoscopic 3D | With the 3D slider. Options, Video: "3D Style" Deep (starts so) or Classic, "3D Depth" 0 to 10 (starts at 10), after the N2O and Turok ports. The world is walked once; the second eye gets a copy of the first one's commands with one row of the projection changed. The status bar lies flat in the screen. The screen's plane lies near the player; between walls that rise right past the camera it comes nearer, so that at most about a tenth of the picture is more than 20 columns in front | A camera that looks down between walls had half of the picture 33 columns or more in front of the screen, which no eye can join. Not on a 2DS: its two rows in the menu do nothing |
| 800px mode | Options, Video: "800px Mode", off at first, kept in the settings as `wide_800`. While the 3D slider is all the way down the top screen shows one picture of 800 x 240 dots, half as broad and of the same shape; with the slider up it is 3D as always. The kind of picture changes when the slider has stayed for three pictures. Movies and what the software draws stay at 400. Grey on an Old 2DS and on a console that does not say which it is; a New 2DS XL has no slider and shows it always | The owner's wish (issue #1). The chip's target, its commands and the screen's buffers have room for two eyes anyway, which is the same 800 x 240: nothing is allocated or freed when the slider moves, and it takes no more memory. It draws as many pixels as 3D does; **the time on an Old 3DS, and the look, are not measured on a console yet** |
| Resolution | Software: 320x200, scaled at present to the full 400x240 top screen (x1.25 by x1.2). 3D card: 400x240 directly, with more to see at both sides; status bar and menus still 320x200, scaled | Within 4 % of uniform, no bars, and all pinned HUD coordinates stay valid |
| Colour | Software: palette lookup to RGB565 at present time. 3D card: textures of 16 bits, the gamma after the light is a straight line | Gamma and palette effects cost nothing in the software renderer; the chip has no table for the last step |
| Assets | Read the original packs in place; no repacking | The packs are random access and members load on demand, so per-level subsetting saves SD space but no memory |
| Music | Software synth plays the original `.MDS` files (`src/pal/common/mds_synth.c`) | No MIDI hardware. All 21 tracks parse with no bad events |
| CD music | `sdmc:/3ds/tnp/Music/TrackNN.dsp`, 32 kHz, one channel, in the chip's own format (DSP-ADPCM); `tools/assets/cdmusic.sh` makes them from the disc's image or from rips. A thread on the second core reads 18 KB a second, seven seconds ahead; the chip unpacks. Which track when is the original's rule. Without the files the MIDI score plays, made in software on the second core | The owner's wish; the original's own way |
| Wall and floor textures | ETC1 and ETC1A4 from packs in `sdmc:/3ds/tnp/Textures/`: `Original.pak`, the game's own (8 MB), and `HD.pak`, remade ones. Options, Video: Textures "Original" or "HD". Up to 256 texels a side on an Old 3DS, 512 on a New one, smaller where memory does not reach, first for what covers least of the map. Without packs the game's own files, 16 bits a texel | The owner's wish. A quarter of the memory; the chip is not faster for it (measured: its time goes into pixels, neither into texels nor into geometry). `tools/hd/README.md` |
| Sound | The sound chip (DSP) does the work: 21 of its voices play the effects, 8-bit samples as the game has them, at twice the desktop's level for the small speakers | Costs the processors nothing. The first version mixed in software at half the level, and the owner could hardly hear the effects. Needs the console's `dspfirm.cdc`; without it the game runs silent |
| Cutscenes | The console's own kind of movie, `.moflex` (MobiClip pictures at 400 columns, IMA-ADPCM sound), made of the game's `.AVI` files by the build (`tools/moflex/make.py`: 121 MB become 20); the console's converter (Y2R) makes pixels of them. The `.AVI` files themselves play as well (`src/pal/common/avi.c`) | Every picture and all sound as ffmpeg plays them, `.moflex` and `.AVI`, on the desktop; seen in the emulator. The speed on an Old 3DS is not measured |
| Networking | ENet over the socket service, started only for Join Game and a network game (`docs/MULTIPLAYER.md`). Names, addresses, the titles of saved games and chat are written with the system's keyboard; for chat a thread of its own calls it, and the match goes on without a picture | Played over Wi-Fi with a PC as host and as guest, 30 pictures a second; the menu and the keyboard have not been tried on a console |

## Memory

Old 3DS homebrew has 64 MB (80 MB as an installed title). The main heap takes what is left, 47 MB there, and at most 64 MB: on a New 3DS, where
124 MB are to be had, the system refused 107 MB in one piece, and the program stopped before `main()` (crash dump of 2026-12-24).

| Budget | Size |
|---|---|
| Main zone (map, textures) | 16 MB |
| Baked surfaces (`SCENE_MUNGE_CACHE_BYTES`) | 8 MB |
| Sprite sheets (`SPRITE_CACHE_BYTES`) | 6 MB |
| Linear heap (sound, and the 3D card's textures, corners and lists) | 14 MB; on a New 3DS what the main heap leaves, about 43 MB |
| Stack | 256 KB |

Light is baked at most 64K texels per frame (`SCENE_BAKE_BUDGET`); a coarser mip is shown until
the fine one is ready (software renderer). The values are in `src/pal/n3ds/Makefile` and `pal_n3ds_heap.c`,
the main zone's in `src/engine/config/config.h`.

**3D card, on the console**, `1c05d92`, look "combined", the whole recorded game (27 level starts, 17 levels):

| | Least free |
|---|--:|
| Heap (47.9 MB of it) | 7.5 MB |
| Linear memory | 3.1 MB |
| Video memory | 53 KB (DOWNTOWN, ZOO); what finds no room goes to linear memory |

**Software renderer**, on `ad3479f`, when the linear heap was 4 MB, measured in the emulator with a build that writes
the heap's size in front of every log line. Largest heap, in million bytes: MISSION 27.4, ZOO 26.9, DOWNTOWN 26.6, GENERATE 25.4, KAW1 24.7 (200 frames with movement
and fire), and 30.8 in a fight on COMPANY. The program itself adds 3.2, and the linear heap now 14.7. That makes about
49 at most, of the 67 million that 64 MB are. The other maps were not measured.

*Open:* free memory as `.cia` and with the software renderer; memory during a cutscene.

## Controls

| Input | Action |
|---|---|
| Circle Pad | move, strafe; menu navigation |
| D-Pad | up: next weapon; left/right: choose item; down: use item; in menus: navigation |
| L / R | turn |
| A (or ZR) | fire; in menus and at a level exit: accept, go |
| B | jump; in menus: back; at a level exit: stay |
| Y | use |
| X (or ZL) | run |
| START | menu; at a level exit: go |
| SELECT, pressed alone | accept |
| SELECT held + D-Pad | up: previous weapon; down: medkit; left: crouch; right: stand up |
| SELECT held + L / R | aim down / up |
| SELECT held + B / A | aim level / drop weapon |
| SELECT held + Y / X | camera mode / run lock |
| SELECT held + START | quick save |
| Touch drag | turn (mouse look); not when the drag begins on something that can be pressed |
| Touch | everything on the bottom screen, below |

A saved game is named with the console's own keyboard (the level's name is there already), and so are players and addresses; everything else waits for it.
Options has "Remastered Rules", off at first: what the port mends in the original's own levels (`src/engine/engine_rules.c`). It counts from the
next level that is loaded. So far that is the locked terminal in the first level's library: used four times it sets the guards on Slade, those at the
helipad too, and the original never says why. With the remastered rules it says so, twice and then for the last time, and a press while the
warning stands does not count.

In a network game "Chat" on the bottom screen brings it up beside the running game (`docs/MULTIPLAYER.md`, Chat). Quick load is in the menu.

The game makes the folder `sdmc:/3ds/tnp/Save/` when it first starts (on the PC: `Save` in the working directory). In it are
`settings.json`, the settings and what every button does, which can be changed with any text editor, and the saved games
`TNPSAVE1.SAV` to `TNPSAVE8.SAV`; `TNPSAVE9.SAV` is the quick save. To take saved games along, copy the folder. A mistake in
`settings.json` costs only what stands after it, and the file is kept as `settings.bad`. Settings and saved games of versions
before 2026-12-25, which lay beside the game, are moved into the folder at the first start.

## Bottom screen

The top screen shows the game and nothing else (but at a level exit which button to press, blinking, and the console, which nothing on a 3DS opens by itself). Health, ammunition, the item in hand, the armour lamps and what the game has to say
are along the upper edge of the bottom screen, right below it. Under them is one of four pages, with a button for each, and in a network game a fifth, Scores.
There Map and Scores have a lit key "Chat" in the left lower corner, and the Talk tab under Data has the last lines and a key "Write":

| Page | What it shows | Touch |
|---|---|---|
| Map | The level around the player, made from the map itself while they walk; only what they have come near to. It turns with the view: up here is up there | The key in the corner: farther, nearer |
| Weapons | What is carried, with ammunition | A field takes it in hand |
| Items | The same | A field takes it in hand; the lit one is in hand already and is used. "More..." when there are over twelve kinds |
| Data | The original's PDD with its eight tabs | The tabs; below it "Previous" and "Next", for the letters "Open" as well |

The weapon and the item in the upper corners lead to their pages as well. At a level exit the area map opens with "Previous", "Next",
"Travel" and "Stay"; afterwards the page from before is back. A script that opens a section of the PDD turns to "Data". The menu is on
the bottom screen too: touch an item, on a slider the left half for less and the right one for more, "Back" in the corner. A new key for
Remap Controls and its question need the buttons. The buttons work as before. During a movie the bottom screen is dark.

The art is the original's (STATBAR, the PDD's letters, its colours). Code: `engine_second.c` (touch, what is drawn when),
`hud/hud_lower.c` (gauges, fields, buttons), `hud/automap.c`. Map and gauges are looked at every third picture, the PDD every two
seconds (four times a second at an exit), and drawn when something is different; the menu every second picture. The strip of gauges and the
page go to the screen apart from each other, by the second core after it has started the chip.

Cost on an Old 3DS, 6,000 pictures of the recorded game in 3D, not paced: 26.3 ms a picture against 25.8 when the gauges were on the top
screen; the chip takes 11.3 ms instead of 12.5. Drawing the map takes 2.8 ms each time (5.0 before it went in strips of 16 pixels: the
processor's cache holds only 32 rows of the sheet).

## Performance

Milliseconds per picture; the target of 30 pictures per second is 33.3.

### On a real Old 3DS

**With network games in it**, `416805e`, the same run on 2026-12-25: 63,279 of 64,499 pictures (98.1 %) stayed for two refreshes, 1,078 for three, 142
longer; the script counters are the same to the last one.
With 206 remade textures instead of 19 in the HD pack, the same build and run: 63,290 on time (98.1 %), 1,075 for three refreshes, 134 longer, the worst
stretch of 60 pictures 50.1 ms; no sound refused, no script fault, never less than 16 KB of linear memory and about 6 MB of heap free.

**Before that**, `108f02b`, on an Old 3DS: in 3D with the slider all the way up, paced as in play, HD textures (19 remade ones, the
others the game's own), CD music, the lower screen's map. Of 64,499 pictures 63,338 (98.2 %) stayed for two refreshes, 1,023 for three, 138 longer. No sound
refused, the music never interrupted, no script fault, the script counters those of the desktop. The worst stretches of 60 pictures: COMPANY 50 ms,
MISSION 48, TRANSIT 38. Without the lower screen's map, with the gauges over the game (`81aea17`), it was 63,106 (97.8 %). Some older figures:

**In 3D, paced as in play** (30 a second at most), `0a12bfe`, slider all the way up, the whole recorded game, 64,499 pictures: 62,450 (96.8 %)
stayed for two refreshes, 1,863 for three, 186 longer. By stretches of 60 pictures the worst are COMPANY (52 ms), TRANSIT (50) and MISSION (49).
Drawing alone, unpaced: 25.9 ms a picture on average, the chip 14.9. Since then both eyes are drawn into one target: at the four heavy
places in COMPANY the chip takes 18.1 ms instead of 21.8, and 1,090 of 1,440 pictures are on time instead of 1,069.

Two findings about the console: the system's services get only what is left of the second core, even while the program does not use its share.
With 80 % lent, each call to the graphics service costs more than a millisecond, so there are as few as possible (one clearing, one list,
one copy). And `LightEvent_WaitTimeout` can say "timeout" at once.


`1c05d92` unless another commit is named, 3D card, look "combined", with sound. The whole game is
`tools/playthrough/routes/ending_recruit.keys`, 64,500 pictures, as fast as they come. The script counters at the end are
those of the desktop run (760,394 routine runs, 353,009 messages), no script fault, no failed allocation.

| The whole game | `8650fa3` | `1c05d92` |
|---|--:|--:|
| Stretches of 60 pictures without a load: median | 37.2 | **21.7** |
| ... nine of ten are under | 51.3 | 28.9 |
| ... the slowest | 89.6 | 47.1 |
| ... over 33.3 | 765 of 1035 | 35 of 1045 |
| Longest level load, seconds | 18.4 | 8.9 |
| The chip itself, mean and most | 9.1, 24.0 | 9.2, 22.3 |

About 12 ms of each picture in the first column were the test's own: it searched the key script from the beginning every time.
By level, mean and slowest stretch: DOME 15, 26; PROVING 19, 23; CATHEDRA 20, 27; NUCLEAR 20, 24;
ZOO 20, 22; COLOSSUS 20, 28; PRISON 21, 27; ILABS 22, 31; MDEPOT 22, 27; GENERATE 22, 30; TRANSIT 23, 34; DOWNTOWN 24, 30; BAMC 25, 31;
MCC 25, 34; COMPANY 26, 44; CAMPUS 27, 31; MISSION 27, 47. The slow places are fights with 130 to 180 sprites and many particles in view.

| Four places in COMPANY, 1381 pictures | `8650fa3`: mean, slowest stretch | `1c05d92` |
|---|--:|--:|
| 3D card, "combined" | 32.4, 47.0 | 27.1, 34.6 |
| 3D card, "original" | 31.3, 45.2 | not measured |
| Software renderer | 53.6, 78.6 | 53.1, 76.8 |

**At a player's pace** (30 a second): a minute standing in COMPANY, 1792 of 1799 pictures stayed for exactly two refreshes. **Pictures:**
the chip's are the emulator's but for rounding (mean difference 0.7 and 1.2 of 255 at two moments in COMPANY); the status bar, stretched from
320 to 400 columns, takes the other neighbour in some columns.

**A level load** (COMPANY from the start of the program, before and after the reads were changed): 14.4 and 7.0 s; sprite sheets 3.9 and 0.95 of it, textures
4.3 and 1.1, light textures 1.3 both. The card answers a request after 3 to 7 ms and then gives about 10 MB a second; one that does not begin on a block of
512 bytes costs 4 ms more. Now and then a card that is being written to stops for 0.7 to 3.8 s, and the game waits when it wants to read then: seen in 4 of 11 short
runs with a write every second, on a card that had taken dozens of programs that day, and never in the two last runs of the whole game. The log is therefore written
every ten seconds only (`958e855`): one pause of 0.18 s in six runs. That is too few to be sure.

**What the emulator hides.** The same build took 14.5 ms in COMPANY in Azahar and 32.4 on the console. What waits for memory is the difference:
a walk through the BSP 2.6 against 8.7 ms, floors under sprites 0.7 against 4.5. So the figures below compare builds with each other, no more.

### In the emulator

Azahar, set to Old 3DS.

Sound is off unless said otherwise. **It does not model the graphics chip's time either:** the line `GPU: ... the chip took` in a log
from the emulator means nothing.

**3D card, commit `8650fa3`,** look "combined":

| | Mean | Worst | Same places, software |
|---|--:|--:|--:|
| COMPANY, four places, 1381 frames | 14.47 | 49.3 | 27.4 (`ad3479f`) |
| DOWNTOWN, at the start, 540 frames | 11.20 | 19.6 | 17.33 (`8650fa3`) |

Other levels with an earlier build of the 3D card: `GPU-RENDERER.md`, section 6 (7 to 16 ms).

**The software renderer, commit `ad3479f`.** The tables from here to the whole game were not measured again.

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

**The whole game on the emulated 3DS, 3D card, `8650fa3`:**
`tools/playthrough/routes/ending_recruit.keys`, 64,500 frames, look "combined", without sound or movies. It reaches the
ending: 27 level starts in the same order as on the desktop, no crash, no script fault, no failed allocation, and the script
counters at the end are those of the desktop run (760,394 routine runs, 353,009 messages).

From that run's log (the first 60 frames are not counted). Mean, level loads included: 19.4 ms, of which 2.8 are the test's own (it searches the key script in every frame).
7 of 1,048 stretches of 60 frames in play were over 33.3 ms on average. By level, loads left out, less those 2.8 ms: DOME 10, NUCLEAR 11,
CATHEDRA 12, ZOO, PRISON, TRANSIT, COLOSSUS and PROVING 13, GENERATE and MDEPOT 14, ILABS 15, COMPANY, DOWNTOWN and CAMPUS 16,
MCC and BAMC 17, MISSION 20. The slowest single frames in play took 80 to 92 ms (DOWNTOWN, MISSION, COMPANY, GENERATE). A level load takes 3.1 to
7.1 s (emulated card); three times a level exit held the picture for 0.5 to 1 s before the load. Linear memory: 4,257 KB free
at the least; video memory 53 KB (ZOO). The chip's own time is not in any of this.

**The same with the software renderer, `ad3479f`, and the recording of that day** (since replaced). The recorded game (68,078
frames, menu to ending, 27 level starts, 17 different levels) was run in Azahar set to Old 3DS,
without sound or movies. It reached the ending without a crash, a script fault or a failed allocation, and the
script counters at the end were those of the desktop run (843,619 routine runs, 400,555 messages).

Mean over all frames: 33.6 ms, of which about 6 ms are the test's own (it searches the 32,000 lines of the key script in
every frame), so about 28 ms for the game. By level, less those 6 ms: COLOSSUS 20, NUCLEAR 22, MISSION 26, BAMC 27,
MCC 29, COMPANY 30, GENERATE and PROVING 34, PRISON 40, ZOO 41 (only 540 frames). PROVING spent 14 ms in the movement
of actors, three times as much as other levels; since `f565ffc` it is 3 ms (whole frame, less the test's 6 ms: 23), and
the mean over the whole game is about 26 ms instead of 28. The longest frames are level loads (up to 5.6 s, emulated card).
The largest heap was not logged.

**New 3DS:** not measured. The first start on one, on 2026-12-24, crashed (Memory, above). The repaired program (`ec298f6` but for two repairs
of the 3D picture) runs there: "runs fine", the owner, the same night. No figures yet.

## Not tested on a console yet

All runs there were recorded keys; the lid was closed, but the test console keeps running then. What needs a person at the console (`HARDWARE-TEST.md`):

- **sound**: it plays through the real DSP without an error in the log, but nobody has listened;
- leaving through the **HOME** menu, sleep mode, and returning from either. Until chat came the top screen stood still for good
  after the system's keyboard, seen in the emulator: citro3d took the screen's refresh for itself on the way back. HOME comes back the same way. Repaired, seen for the keyboard only;
- the **keyboard beside a running match** (`docs/MULTIPLAYER.md`, Chat), as host and as guest;
- the **D-pad**, the combinations with SELECT, the Circle Pad's dead zone, the touch screen's tabs;
- saving and loading, and a write to the card that is cut short;
- **movies** (their files were not on that card), and the software renderer over a whole game;
- the **crash handler** and the log's last lines (simulated in the emulator only);
- the `.cia`.

## Exit criteria of Phase 4 (PROJECT-SPEC 4.4)

| Criterion | State |
|---|---|
| A demo level playable on Old 3DS hardware at a stable target framerate, memory budget met | Measured with recorded keys and the 3D card, **it holds**: the 17 levels of the recording run on an Old 3DS at 15 to 27 ms on average, 97 % of all stretches within 33.3, memory to spare. (Not measured there: RIVER, MALL, SEWER, KAW1 to KAW3.) With the software renderer it is not: 53 ms at the four places in COMPANY. To be confirmed by playing |
| No bundled assets; works on the user's copy | Met. The packs are read as they are, there is no packer |
| Both screens used without breaking the original's meaning | Done, tested in the emulator; both screens' pictures fetched from the console |
| Every substitution documented | Met: the table of decisions above |
