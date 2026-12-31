# Testing on a real 3DS

For whoever holds the console. It must be able to start homebrew. The speed runs of the earlier edition are done: on 2026-12-24
an Old 3DS played the whole recorded game by itself, with the graphics chip (`PORT-3DS.md`, Performance). What is left needs
eyes, ears and hands, about 20 minutes. On a **New 3DS** the game starts and runs since the night of 2026-12-24; what is asked below has not been answered for either console.

## 1. Copy

Copy the folder `3ds` of the test package onto the SD card (it goes into the card's own `3ds` folder). Then put
your own copies of `TNP.VPK` and `MAPS.VPK` (80 MB together) into `3ds/tnp`. For the movies, copy the folder `AVIS` of the original
to `3ds/tnp/AVIS` as well (69 MB).

For sound, `3ds/dspfirm.cdc` must be on the card, too: made on the console itself with the homebrew "DSP1".
Without it the game runs silently.

| File in the package (it is not in the repository; `make -C src/pal/n3ds` builds the program) | |
|---|---|
| `3ds/tnp/tnp.3dsx` | the game |
| `3ds/tnp/Music/` | the CD's tracks as `.dsp`, made with `tools/assets/cdmusic.sh`; without them the MIDI score plays |
| `3ds/tnp/Textures/` | `Original.pak`, `HD.pak`, made with `tools/hd`; without them the game's own textures |
| `tnp.cia` | the whole game to install instead, with everything above inside; nothing else is needed. Not tried on a console yet |

The game draws with the graphics chip, with coloured light, and in 3D when the slider is up. A `tnp.args` of an earlier package can be deleted.

## 2. Play

Start "Take No Prisoners" from the Homebrew Launcher. The first level is there after about 7 seconds. Please note what is wrong:

1. The menu, a new game, some minutes of play with sound. Does the sound crackle or lag? Are the effects loud enough beside the music (Options, Audio)? Are the pictures even? Seams, flicker?
   Is it bright enough (Options, Video: Light "Bright")?
   **800px**: Options, Video, "800px Mode" ON with the slider down. Is the picture finer, of the same shape, and as fluent (`tnp.log`,
   "GPU: ... the chip took")? Move the slider up and down some times, press HOME and come back, close the lid, open the keyboard.
   Then **3D**, with the slider up: is it easy on the eyes, also between narrow walls? Does anything flicker or stand in only one eye's
   picture? Which is better, Options, Video, 3D Style "Deep" or "Classic", and at which 3D Depth?
2. Press **HOME**, wait, return. Then close the lid, wait, open it. Both screens must come back, and the sound.
3. The lower screen: the four buttons, a weapon, an item (twice: it is used), the map's key in the corner, the tabs under "Data", the menu
   by touch, drag on the map to turn. Is anything too small or in the wrong place? Is the map a help?
4. All buttons, among them SELECT held with the D-Pad, L, R, A, B, X, Y (`docs/PORT-3DS.md` has the list).
5. Save, quit through the menu, start again, load.
6. With `AVIS` on the card: the movies at the start, picture and sound together.
7. In a network game, best with the 3DS as host and somebody walking about on the PC: touch **Chat** on the lower screen. Does the system's keyboard come up as fast as usual, and
   does the other one go on moving smoothly while it is open? Leave it open for half a minute, then send a line. Do both screens come back, and does the line arrive? Then
   again, and press HOME while the keyboard is up; and again, and close the lid for a moment.
8. Quit with HOME and "close". The Homebrew Launcher must come back.

Keep `3ds/tnp/tnp.log`: the next start overwrites it. If the game crashes, its last line says where.

## 3. Send back

The log, the model of the console, and the notes.

## Unattended runs

`tnp.args` also takes the options of the desktop: `--menu --script play.txt --frames 64500 --profile --renderer gpu --look combined` plays
`tools/playthrough/routes/ending_recruit.keys` (copied to `3ds/tnp/play.txt`) to the ending in 27 minutes. In the log, `PROF` lines are the processor's
times in milliseconds, `GPU: ... the chip took` is the graphics chip's, and the last lines say how long pictures stayed on the screen.
