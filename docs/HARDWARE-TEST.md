# Testing on a real 3DS

For whoever holds the console. It must be able to start homebrew. The speed runs of the earlier edition are done: on 2026-12-24
an Old 3DS played the whole recorded game by itself, with the graphics chip (`PORT-3DS.md`, Performance). What is left needs
eyes, ears and hands, about 20 minutes.

## 1. Copy

Copy the folder `3ds` of the test package onto the SD card (it goes into the card's own `3ds` folder). Then put
your own copies of `TNP.VPK` and `MAPS.VPK` (80 MB together) into `3ds/tnp`. For the movies, copy the folder `AVIS` of the original
to `3ds/tnp/AVIS` as well (69 MB).

For sound, `3ds/dspfirm.cdc` must be on the card, too: made on the console itself with the homebrew "DSP1".
Without it the game runs silently.

| File in the package (it is not in the repository; `make -C src/pal/n3ds` builds the program) | |
|---|---|
| `3ds/tnp/tnp.3dsx` | the game |
| `3ds/tnp/tnp.args` | starts it with the graphics chip and the finer light ("combined") |
| `tnp.cia` | the game to install instead; never tried, not needed here |

There are two renderers. The **3D card** one uses the graphics chip and has coloured light; the package starts with it. The **software** one draws with the processor and
is what the game starts with when `tnp.args` is missing; on an Old 3DS it is about half as fast. In the game: Options, Video, Video Modes.

## 2. Play

Start "Take No Prisoners" from the Homebrew Launcher. The first level is there after about 7 seconds. Please note what is wrong:

1. The menu, a new game, some minutes of play with sound. Does the sound crackle or lag? Are the pictures even? Seams, flicker?
   Is it bright enough (Options, Video: Light "Bright")?
2. Press **HOME**, wait, return. Then close the lid, wait, open it. Both screens must come back, and the sound.
3. The lower screen: touch the tabs, drag to turn.
4. All buttons, among them SELECT held with the D-Pad, L, R, A, B, X, Y (`docs/PORT-3DS.md` has the list).
5. Save, quit through the menu, start again, load.
6. With `AVIS` on the card: the movies at the start, picture and sound together.
7. Quit with HOME and "close". The Homebrew Launcher must come back.

Keep `3ds/tnp/tnp.log`: the next start overwrites it. If the game crashes, its last line says where.

## 3. Send back

The log, the model of the console, and the notes.

## Unattended runs

`tnp.args` also takes the options of the desktop: `--menu --script play.txt --frames 64500 --profile --renderer gpu --look combined` plays
`tools/playthrough/routes/ending_recruit.keys` (copied to `3ds/tnp/play.txt`) to the ending in 27 minutes. In the log, `PROF` lines are the processor's
times in milliseconds, `GPU: ... the chip took` is the graphics chip's, and the last lines say how long pictures stayed on the screen.
