# Nintendo 3DS port — decisions, controls, budgets

Status as of 2026-12-23. Everything here is measured or marked as not yet done.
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
| Renderer | Software, on the ARM11, into the engine's 8-bit frame | In the one pose compared with retail the lit floor agrees within one colour level (`CONFORMANCE.md`, Renderer), and with a coverage buffer it draws tens of faces per frame, not thousands. PICA would need every lit surface as its own texture. Revisit only if the frame target cannot be met. |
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
| Stack | 256 KB |

Light is baked at most 64K texels per frame (`SCENE_BAKE_BUDGET`); a coarser mip is shown until
the fine one is ready. The values are in `src/pal/n3ds/Makefile` and `main_n3ds.c`.

**Final numbers, to be filled in after the frame-time work:** peak use per map on the console:
`[open]`; free memory on an Old 3DS as `.3dsx` and as `.cia`: `[open]`.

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

No button chooses a weapon or an item yet, none looks up or down, and there is no text entry
(saved games keep the suggested name). Saving and loading go through the menu.

## Bottom screen

The PDD is always there and never covers the game. It starts with the area map. Its eight tabs are
touch buttons, and a script that opens a section turns to that page. At a level exit it shows the
choice of destinations. Because a redraw costs about 65 ms on an Old 3DS (emulated, `25beeac`), the page
is drawn only when it changes: at once for a new page, four times a second at an exit, and otherwise at
most every two seconds and only if its data differ (`Engine_SecondScreen`).

## Performance

Azahar, set to Old 3DS. Milliseconds per frame; 33.3 is the target of 30 frames per second.

| Date, commit | COMPANY | COMPANY, fight | PRISON | Other maps |
|---|---|---|---|---|
| 2026-12-22, before the work | 357 | - | - | - |
| 2026-12-23, `83b814d` | 70 | - | - | - |
| 2026-12-23, `c47cba9` | 61 | - | 34 | - |
| 2026-12-23, `fbdfb73` | 43.5 | 50.9 | - | - |
| **Final, emulated** | `[open]` | `[open]` | `[open]` | `[open]` |
| **Final, Old 3DS hardware** | `[open]` | `[open]` | `[open]` | `[open]` |

The figures are those of the commit messages. The default view was still the wrong one (straight
down) and translucent faces were not drawn (`CONFORMANCE.md`, first list), so they must be measured
again once these are fixed.

## Not done

- The frame-time target: see the table above; the work is still running.
- Sound has not been heard yet, neither in the emulator nor on a console.
- No hardware run, so real SD, DSP and frame timing are unknown, and leaving through the HOME menu is
  untested.
- A performance report per level (PROJECT-SPEC 4.3).
