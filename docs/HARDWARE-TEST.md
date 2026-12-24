# Testing on a real 3DS

For whoever holds the console. It must be able to start homebrew. All of it takes about 45 minutes; if there is
only time for one thing, do run 1. Everything below has so far only been seen in an emulator, and an emulator cannot say
how long the graphics chip takes or whether the memory is enough.

There are two renderers. The **old** one draws with the processor and is what the game starts with. The **new** one uses the graphics
chip and has coloured light; in the game it is under Options, Video, Video Modes ("3D CARD").

## 1. Copy

Copy the folder `3ds` of the test package onto the SD card (it goes into the card's own `3ds` folder). Then put
your own copies of `TNP.VPK` and `MAPS.VPK` (80 MB together) into `3ds/tnp`.

For sound, `3ds/dspfirm.cdc` must be on the card, too: made on the console itself with the homebrew "DSP1".
Without it the game runs silently.

What the package holds (it is not in the repository; `make -C src/pal/n3ds` builds the program):

| File | |
|---|---|
| `3ds/tnp/tnp.3dsx` | the game |
| `3ds/tnp/*.args` | one start line for each run below |
| `3ds/tnp/play.txt`, `spot.txt` | recorded keys for runs 4, 5 and `whole`; places to look at for runs 1 to 3 |
| `3ds/tu1/tu1.3dsx` | the small test of part 3 |
| `tnp.cia` | the game to install instead; never tried, not needed here |

Movies are not needed for these runs. To see them in a game played by hand, copy the folder `AVIS` of the original to `3ds/tnp/AVIS`.

## 2. Speed: nothing to press

For each run: copy the named file over `3ds/tnp/tnp.args`, start "Take No Prisoners" from the Homebrew Launcher, and wait
until it closes by itself. Then rename `3ds/tnp/tnp.log` as given, or the next start overwrites it.

| Run | File | Minutes | Keep the log as | What it tells |
|---|---|---|---|---|
| 1 | `run1.args` | 1 | `run1.log` | the new renderer with coloured light: how long the graphics chip takes |
| 2 | `run2.args` | 1 | `run2.log` | the same with the look of 1998 |
| 3 | `run3.args` | 1 | `run3.log` | the same places with the old renderer |
| 4 | `run4.args` | 8 | `run4.log` | the game plays itself from the menu into its first eight levels, by recorded keys; old renderer |
| 5 | `run5.args` | 8 | `run5.log` | the same with the new renderer |
| 6 | `run6.args` | 1 | `run6.log` | the level with the most textures (DOWNTOWN), new renderer: is there enough memory. In the emulator only 53 KB of the chip's own memory were left |

If there is time, `whole.args` plays the whole game to its ending with the new renderer. Expect 20 to 40 minutes.

These runs show pictures as fast as they come. Only play by hand (part 4) keeps to an even 30 pictures a second, 20 when it is late.

## 3. A small test of the graphics chip

Start "tu1" from the Homebrew Launcher. It shows six pictures for two seconds each. Keep the file `unit1.txt` from the
top of the SD card (not in a folder). If it stops, note which picture was the last.

## 4. By hand

Copy `play-new.args` over `tnp.args` and start again (later `play-old.args` for comparison). Please note what is wrong:

1. The menu, a new game, some minutes of play with sound. Is the picture whole and the right way up? Seams, flicker?
   Are pictures even? Does the sound crackle or lag?
2. Press **HOME**, wait, return. Then close the lid, wait, open it. Both screens must come back, and the sound.
3. The lower screen: touch the tabs, drag to turn.
4. All buttons, among them SELECT held with the D-Pad, L, R, A, B, X, Y (`docs/PORT-3DS.md` has the list).
5. Save, quit through the menu, start again, load.
6. Quit with HOME and "close". The Homebrew Launcher must come back.

Keep `tnp.log` as `play.log`. If the game crashes, the last line of the log says where.

## 5. Send back

The logs, `unit1.txt`, the model of the console, and the notes. In the logs: `PROF` lines are the processor's times in
milliseconds, `GPU: ... the chip took` is the graphics chip's (this number is the one nobody has yet), `PAL: second core N%` is how much of the second
processor the system gave, and the last lines say how long pictures stayed on the screen.
