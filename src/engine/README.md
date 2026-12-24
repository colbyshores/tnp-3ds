# src/engine — the portable engine

The game without a platform: everything here talks to the machine through `src/pal/pal.h` only.
`tools/run_tests.sh` checks that (suite `boundary`).

```sh
make -C ../pal && make -C ../asset && make     # ./tnp_engine
./tnp_engine --vpk TNP.VPK --vpk MAPS.VPK --menu --window
```

The game's data files are the user's own and are not part of this repository. `--help` lists the options.
Exit codes: 0 clean, 1 start-up failure, 2 wrong usage.

| Directory or file | What it holds |
|---|---|
| `engine_main.c`, `engine_frame.c`, `engine_subsystems.c` | options, the frame in retail's order (0x480a10), start and shutdown of the parts |
| `engine_level.c`, `engine_players.c`, `engine_camera.c` | level changes and saved games, the player, the camera's actor |
| `engine_flic.c`, `engine_demo.c`, `engine_script.c` | movies and the demo loop, recordings, `--script` runs |
| `resource`, `zone`, `config`, `console`, `net`, `save` | packs, memory, options, console, network layer, saved games |
| `map`, `physics`, `world`, `entity`, `clactors` | the level, its grids, everything that moves in it, the actors |
| `pcode` | the interpreter of the game's scripts and their primitives |
| `scene`, `render`, `tex`, `camera` | what is drawn and how; `render` is the software renderer, the default |
| `gpu` | the second renderer, for a graphics chip (`--renderer gpu`): `docs/GPU-RENDERER.md` |
| `anim`, `seq`, `hud`, `text`, `menu`, `input`, `audio`, `trace` | animation, status bar and lower screen, text, menus, keys, sound, state traces |

What is finished, what is missing and how it was checked: `docs/CONFORMANCE.md`. The tests lie in each
part's `tests/`; `PACKS=<directory with the packs> tools/run_tests.sh -j 4` runs all of them.
