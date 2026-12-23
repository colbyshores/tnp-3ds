# Parity with the retail server, measured on the shipped recordings

Oracle: `TC/DEMO1..3.DEM`, what the retail server of 1997 sent to its own client
(`formats/dem.md`). Tool: `python3 tools/parity/demo_parity.py --engine BIN --assets DIR`
(about three minutes; `--verify` takes about five more). Date 2026-12-22; no second model has audited these numbers.

**Method.** The port simulates the recorded map (`--demo-follow`) with the recording's frame
times, start level and skill. Its player's actor is placed on the recorded path every frame.
No shot, key or weapon change is replayed. Actors are paired by slot order and position; two
actors count as "same place" within 2 units.

Two builds were measured:

* **as is**: the working tree of this date;
* **with fixes**: the same tree plus the three corrections of section 2 marked (F), applied to a
  scratch copy only, because those files belong to other work in progress.

## 1. Verified matches

| Check | Result |
|---|---|
| C decoder and CLACTORS image against the Python decoder | 223,662 actor records sampled over three recordings (every tenth frame), 0 differ |
| 20 transmitted fields of every actor shown in the same place (flags, radius, height, centre, scales, sprite type, tint, +0x14c, +0x150, +0x178..+0x188, +0x18c, +0x1b8, angles) | with fixes 405 of 405 actors, 8100 of 8100 values; as is 402 actors, 8040 of 8040 |
| Live actors at t = 0.1 s, PRISON | with fixes 301 and 301; 299 pairs have the same slot number |
| Frame durations (median, seen 5+ times on both sides, one frame = 35 ms) | with fixes 262 of 266 transitions |
| Gravity: most common vertical acceleration of falling actors | -2400 units/s2 on both sides, all maps |
| Projectile speeds, units/s, retail / port | shuriken 1385.8 / 1385.9; crossbow 892.1 / 890.7; ptp 1088.2 / 1088.0; plasma 742.5 / 742.2 |
| Swinging doors (PRISON slots 36, 38, 39) | 90 degrees at 115 degrees/s on both sides |
| Sliding door (PRISON slot 42) | 128.0 units at 20 units/s on both sides |
| Mounted guns, skill 0 | 10.5 / 10.5 units/s at the muzzle |
| Walking speeds within 8%, retail / port | mate 60.6 / 61.9; beret 62.5 / 66.3; survivalist 74.6 / 74.7; pyro 139.7 / 137.7; rat 112.4 / 114.7; psycho running 260.0 / 250.1 |
| Player running forward | 296 / 297 units/s |

Limits of the field check: it covers only actors that are in the same place, and most of the 20
fields hold their default on most actors. The frame index is compared separately: 370 of 405
identical and 16 in another phase of the same animation with fixes. The other 19 are idle
variations that are drawn at random (`psycho_*`) or a walk/stand difference.

## 2. Differences traced to a cause

| # | Where | What is wrong | Evidence and fix |
|---|---|---|---|
| F1 | `src/engine/world/world_level.c`, `World_QueryService` | Reads the answer from `AMsgParm1`; retail loads `AMsg` (`fld ds:0x6d494c` at `0x47de48`). `netgame_NoAllowSin` therefore reads 0 and **every single-player level spawns its multiplayer-only actors**. | Live actors as is: MISSION 384 for 279, BAMC 404 for 326, PRISON 442 for 301. Read `AMsg`. |
| F2 | `src/engine/pcode/prims.c`, `prim_run_service` | Accepts only `PCV_STRING`. A name that went through a string local arrives as `PCV_STRING_INDEX` and the service is silently skipped, so the drivers in `usedby` (BAMC, MISSION) and other script-made actors are never constructed: no sprite, no weapon. | Slots empty in the port and live in retail. Resolve the index with `Object_String`. `keyValue`, `keyStringFor` and `manyKeyStringsFor` have the same type test and should be checked. |
| F3 | `src/engine/scene/scene.c`, `scene_try_load` | A texture whose pixels the zone has purged is never read again (`attempted` stays set). World faces turn flat within the first 30 s, with a 16 MB and with a 64 MB zone. | Playback of all three recordings: up to 167 untextured faces in a frame; none in 8,508 frames after freeing the handle and loading again when `Tex_GetMips` fails. |
| 4 | `src/engine/input/input.c:18` | `INPUT_KEY_TURN_DPS` is 120. Retail uses the cvar `in_TurnSpeed`, 160 (`0x42f910` registration, use in `0x43d520`). | Fastest sustained turn: retail 172 to 177 degrees/s, port 128. Not tested with 160. |
| 5 | default skill | The port starts at skill 2, as the retail cvar does; the recordings are skill 0. | Not a defect. The harness sets skill 0. |

## 3. Known differences without a traced cause

* **Player running backward:** retail 222 units/s at every frame time; the port alternates
  between 167 and 205 on successive frames. Retail's figure is 0.75 of its forward speed.
* **Actor count, with fixes:** MISSION 279 / 285 and BAMC 326 / 334. The extras include
  carried items and weapons, which scripts hand out by chance, and in MISSION the monsters of the
  level-start spawner. Whether chance explains all of them is not established.
* **`master_*` (MISSION):** walking 104 / 137, jump kick 104 / 281, back flip 159 / 198 units/s.
  The recorded player fights these actors and the port's does not, so this may be the situation
  and not the mover.
* **`beret_ready` 12 / 28, `beret_turn` 19 / 12, `rat_jump_land` 109 / 59**: same reservation.
* **Four frame durations** outside one frame, each from 5 to 7 samples on the retail side.
* **HUD:** ammunition -1 (unlimited) is drawn as `01`. What retail draws was not checked.

## 3a. Follow-up (2026-12-22, later)

* F1, F2 and the turn rate are fixed in the tree; F3 is with the renderer work.
* **Running backward: fixed.** `PlayerControl` scales `p_CmdForward` by 0.75 in place; the port did not
  hand the scripts' write back to the console, so an unchanged command was scaled twice. Now 222.8.
* **Props breaking at level start: fixed.** Retail limits a frame to 0.1 s and every recording opens with
  two such frames, so low props land without speed. PRISON: 57 chunks before, none now; 303 live.
* **`master_*`, `beret_*`: the situation, not the mover.** Counting the same actors only while retail
  shows them: `master_walk` 104.3 / 105.7, `beret_ready` 12.8 / 14.0, `beret_walk` 62.3 / 61.4.
* **Ammunition -1 as `01`: matches retail** (`%03d` in a font without a minus sign).
* The VM truncated floats stored in integer variables; retail rounds. Fixed.

Sections 1 and 2 give the numbers as first measured.

### Rerun with exact comparison (same date, on the tree with these fixes)

An audit pointed out that whole-number fields were compared with a 0.1 % tolerance, which hides
single flag bits. They are now compared exactly.

| | MISSION | BAMC | PRISON |
|---|---|---|---|
| Live at 0.1 s, retail / port | 279 / 285 | 326 / 335 | 301 / 301 |
| Actors in the same place, all 20 fields equal | 107 of 107 | 145 of 145 | 152 of 155 |
| Frame durations within one frame | 98 of 101 | 71 of 74 | 79 of 80 |

The three PRISON actors differ in flag bits 0x8 (gravity) and 0x2000 (ledge stop). In the recording every
`mate` switches between these states as it starts thinking, is hit or jumps; two were sampled before
their first think and one in a fight. Player: forward 296 / 297, backward 222 / 223 units/s, key turn 172 to
177 / 173 degrees/s. Later in a level the live counts drift apart (PRISON at 36 s: 440 / 370), because the
port's player does not fight.

## 3b. Rerun on commit `ad3479f` (2026-12-23)

| | MISSION | BAMC | PRISON |
|---|---|---|---|
| Live at 0.1 s, retail / port | 279 / 279 | 326 / 324 | 301 / 302 |
| Same slot number as on the retail server | 251 | 100 | 301 |
| Actors in the same place, all 20 fields equal | 108 of 108 | 145 of 145 | 152 of 155 |
| Frame durations within one frame | 98 of 101 | 77 of 80 | 89 of 91 |
| Median speeds within 8 % | 13 of 20 | 10 of 15 | 8 of 10 |

Player: forward 297 (retail 296), backward 223 (222), key turn 173 degrees/s (172 to 177). The slot numbers
found two faults that the comparison of fields had not shown: helper scripts of the levels did not run
(`a86ef72`), and destroyed actors left their weapons behind (`7750406`). In MISSION and BAMC scripts give out
equipment by chance, which moves the numbers. The three PRISON actors are the ones of section 3a.

## 4. What cannot be compared

* **Anything the recorded player caused:** shots, gore, dropped items, deaths, and every actor
  that reacts to them. The number of live actors diverges after the first seconds for this reason.
* **Random choices:** idle variations, chance items, and the choice among the start spots of one
  origin (the port took 3776,-32 in MISSION, retail 3584,-32).
* **Actors out of view:** retail sends nothing about them. 457 of the 893 pairs (with
  fixes) were never shown, so only their existence is confirmed.
* **Server state that is never sent:** health and behaviour of monsters, script variables,
  velocities, animation state (only the frame index travels).
* **Speeds of rubble, gore, sparks and shells:** thrown at random; excluded from the counts.
* **The picture:** a recording has no pixels. Playback was looked at (rooms, actors, camera, HUD
  plausible at about 40 moments), which is not a comparison with a retail frame.

## 5. Repeating it

```
tnp_engine --vpk TNP.VPK --vpk MAPS.VPK --playdemo DEMO1.DEM --window
python3 tools/parity/demo_parity.py --engine tnp_engine --assets DIR --work OUT
python3 tools/parity/demo_parity.py --engine tnp_engine --assets DIR --work OUT --verify
make -C src/engine/net/tests test DEMOS="DEMO1.DEM DEMO2.DEM DEMO3.DEM"
```
