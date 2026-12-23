# Nintendo 3DS port — decisions, controls, budgets

Status as of 2026-12-22. Everything here is measured or marked as not yet done.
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
`src/pal/n3ds/`.

## Decisions (spec §4.1)

| Topic | Decision | Why |
|---|---|---|
| Renderer | Software, on the ARM11, into the engine's 8-bit frame | The renderer matches retail to within one colour level, and with a coverage buffer it draws tens of faces per frame, not thousands. PICA would need every lit surface as its own texture. Revisit only if the frame target cannot be met. |
| Resolution | 320x200 internal, scaled at present to the full 400x240 top screen (x1.25 by x1.2) | Within 4 % of uniform, no bars, and all pinned HUD coordinates stay valid |
| Colour | Palette lookup to RGB565 at present time | Gamma and palette effects cost nothing in the renderer |
| Assets | Read the original packs in place; no repacking | The packs are random access and members load on demand, so per-level subsetting saves SD space but no memory |
| Music | Software synth plays the original `.MDS` files (`src/pal/common/mds_synth.c`) | No MIDI hardware. All 21 tracks parse with no bad events |
| CD audio | Dropped | No drive; music comes from the MIDI score |
| Sound | One software mixer into a DSP stream, 22 050 Hz | Same voice rules as the desktop backend. Needs the console's `dspfirm.cdc`; without it the game runs silent |
| Cutscenes | Skipped (logged) | No AVI decoder |
| Networking | Not available | Single player only |

## Memory

Old 3DS homebrew has 64 MB (80 MB as an installed title). The heaviest map measured on
desktop with the console's cache budgets stays near 30 MB resident.

| Budget | Size |
|---|---|
| Main zone (map, textures) | 16 MB |
| Baked surfaces (`SCENE_MUNGE_CACHE_BYTES`) | 8 MB |
| Sprite sheets (`SPRITE_CACHE_BYTES`) | 4 MB |
| Linear heap (DSP buffers) | 4 MB |

## Controls

| Input | Action |
|---|---|
| Circle Pad / D-Pad | move, strafe; menu navigation |
| L / R | turn |
| A (or ZR) | fire; menu accept |
| B | jump |
| Y | use |
| X (or ZL) | run |
| START | menu |
| SELECT | accept |
| Touch drag | turn (mouse look) |

## Not done

- Performance: see the table in the tracker; the target is a stable 30 fps on Old 3DS.
- The bottom screen shows only a text banner; the map/PDD screen is not implemented.
- No hardware run, so real SD, DSP and frame timing are unknown.
