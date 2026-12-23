# Testing on a real 3DS

For whoever holds the console. It must be able to start homebrew. The whole test takes about half an hour.
Everything below has so far only been seen in an emulator.

## 1. Copy

Make the folder `3ds/tnp` on the SD card and put these files into it:

| File | From |
|---|---|
| `tnp.3dsx` | `make -C src/pal/n3ds` (or the test package) |
| `TNP.VPK`, `MAPS.VPK` | your own copy of the game, 80 MB together |
| `tnp.args`, `in.txt` | the test package, for part 2 only |

For sound, `3ds/dspfirm.cdc` must be on the card, too: made on the console itself with the homebrew "DSP1".
Without it the game runs silently.

## 2. Speed (about 8 minutes, nothing to press)

Start "Take No Prisoners" from the Homebrew Launcher, with `tnp.args` and `in.txt` in place. The game plays
itself through the first four levels and into the fifth, then closes. **Keep the file `3ds/tnp/tnp.log`**: rename it to
`speed.log` before the next start, or it is overwritten.

## 3. By hand

Delete `tnp.args` (or rename it) and start again. Please try, and note what is wrong:

1. The menu, a new game, some minutes of play with sound. Are pictures even? Does the sound crackle or lag?
2. Press **HOME**, wait, return. Then close the lid, wait, open it. Both screens must come back, and the sound.
3. The lower screen: touch the tabs, drag to turn.
4. All buttons, among them SELECT held with the D-Pad, L, R, A, B, X, Y (`docs/PORT-3DS.md` has the list).
5. Save, quit through the menu, start again, load.
6. Quit with HOME and "close". The Homebrew Launcher must come back.

Keep `tnp.log` again as `play.log`. If the game crashes, the last line of the log says where.

## 4. Send back

`speed.log`, `play.log`, the model of the console, and the notes. In the logs: `PROF` lines are times in
milliseconds, `PAL: second core N%` is how much of the second processor the system gave, and the last lines
say how long pictures stayed on the screen.
