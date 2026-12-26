# Take No Prisoners for the Nintendo 3DS

A port of *Take No Prisoners* (Raven Software, 1997/98) to the Nintendo 3DS, by killprocess. The engine is written anew in C from a
study of the original program; the same code also runs on Linux, where it is developed and tested.

> [!IMPORTANT]
> **You need your own copy of the original PC game.** The download has none of its levels, textures, music or movies; the game reads them
> from your SD card.

- Stereoscopic 3D, coloured light, and the graphics chip of the Old and the New 3DS
- The bottom screen has the menu, a live map, weapons, items and the PDD, all of which can be touched
- Multiplayer over Wi-Fi, also between a 3DS and a PC
- Looks for updates itself

## Install

1. Your console needs custom firmware and [FBI](https://github.com/Steveice10/FBI).
2. Install `tnp.cia` with FBI, from [archive.org](https://archive.org/details/tnp-3ds) or this repository's
   [releases](https://github.com/colbyshores/tnp-3ds/releases).
3. Copy these from the folder of your PC game to the SD card, into `3ds/tnp`:

   | From the PC game | On the SD card | |
   |---|---|---|
   | `TNP.VPK`, `MAPS.VPK` | `3ds/tnp/` | needed |
   | `DEMO1.DEM`, `DEMO2.DEM`, `DEMO3.DEM` | `3ds/tnp/` | what plays behind the menu |
   | the folder `TNP/AVIS` | `3ds/tnp/AVIS` | the movies |

4. For sound the console needs `3ds/dspfirm.cdc` on the SD card. The homebrew "DSP1" makes it, once.

If a needed file is missing, the game says so when it starts.

The CD's music and the remade HD textures have to be converted first ([docs/PORT-3DS.md](docs/PORT-3DS.md)). Without them the game plays its
MIDI music and shows its own textures.

## Updates

The installed game looks for a newer version when it starts, at archive.org and, if that cannot answer, here. A line under the main menu offers
it: **Y** installs it, **B** cancels the download, **A** restarts into the new version. Saved games and settings stay. `checked=0` in
`3ds/tnp/updater.cfg` on the SD card switches it off.

## Controls

| | |
|---|---|
| Circle Pad | move |
| L, R | turn |
| A (ZR) | fire; accept |
| B | jump; back |
| X (ZL) | run |
| Y | use |
| D-Pad | up: next weapon; left, right: choose an item; down: use it |
| START | menu |

All of them can be changed in Options. The rest is in [docs/PORT-3DS.md](docs/PORT-3DS.md).

## Build

With devkitPro's `3ds-dev`, `3ds-curl` and `3ds-mbedtls`, and [makerom](https://github.com/3DSGuy/Project_CTR):

```
make -C src/pal/n3ds            # the .3dsx for the Homebrew Launcher
make -C src/pal/n3ds public     # the .cia without the game's files, as published
make -C src/pal/n3ds cia        # a .cia with your copy of the game inside. It is for yourself: do not pass it on
```

[docs/PORT-3DS.md](docs/PORT-3DS.md) has the details, [docs/MULTIPLAYER.md](docs/MULTIPLAYER.md) network games, `tools/run_tests.sh` runs the tests.

## Licence

The code is under the GNU General Public License, version 2 ([LICENSE](LICENSE)); what is in `src/third_party` has licences of its own. *Take No
Prisoners*, its name, pictures and sounds belong to their owners. This project is not connected with them.
