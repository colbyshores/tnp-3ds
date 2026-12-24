# playthrough — can the port be played?

A bot that plays the game with the keyboard and writes down what it pressed. The proof of a
playthrough is not the bot's word: its record is an ordinary `--script` file with nothing but
key presses in it, and the plain engine replays it from the main menu to the last level.

```
make ENGINE=/path/to/src/engine          # needs libengine.a (make -C src/engine libengine.a)

# one route, several attempts per level, the healthiest goes on
./play.py --bot ./playbot --vpk TNP.VPK --vpk MAPS.VPK --out OUT new_game_0 COMPANY PRISON MDEPOT

# the proof: same keys, plain engine, no bot
tnp_engine --vpk TNP.VPK --vpk MAPS.VPK --menu --keys-only --frames 64500 \
           --script tools/playthrough/routes/ending_recruit.keys
```

The engine's log names the first level as `LEVEL: started COMPANY` and every later one as
`LEVEL: entered NAME`; its last lines give the script faults. `--keys-only` makes the engine refuse a script that holds
anything but `down` and `up` lines (no `warp`, no `cmd`).
For a new route, `--frames` is the last frame in the file plus a few hundred, so that the log shows what comes after it. With `--script` the engine
takes fixed steps of 1/30 s (the first two frames are 1/10 s), plays no movies and loads no user
settings. With `--flics` it plays them, and then the game runs differently: movies take frames, and a
level that opens with one skips part of a frame. So a script fits the mode it was recorded in; give
the bot `--flics` to record one with movies (it skips them with Enter, except the ending). Runs repeat exactly, on the same build. A change to the engine's simulation shifts every fight,
so play the route again rather than expecting old keys to work.

| file | |
|---|---|
| `bot.c` | the driver: called once per frame (`EngineScript_SetDriver`), reads the game state, presses keys |
| `nav.c` | walkability and path search, from the map's polygons; it takes constants and entity offsets from the engine, but not its movers |
| `play.py` | plays a list of plans, trying seeds |
| `plans/` | the walkthrough of each level: where to go and what to press |
| `routes/` | recorded key scripts; the first line of each names the commit it was made on and its `--frames` |

**What it may do.** It reads everything (actors, brushes, polygons). It plays through
`Engine_HandleKey` alone and never writes an entity, a variable or a console command. No saves
are used. Beside the keys it does two things to the run: it asks the engine to quit when the
plan is done or has failed, and with `--shots` (or a `shot` step) it puts `shot` lines into its
record. So record a proof without them; `play.py` refuses a record that is not keys only. It also refuses
an attempt that ran into its time limit, whose process did not end cleanly, or whose last `faults=` is
not 0 or missing. The bot prints `BOT ... FAILED` with its surroundings when it gives up.

## Plans

One step per line, `#` comments. Coordinates are world units.

| step | |
|---|---|
| `newgame SKILL` | start from the main menu, 0 Recruit to 3 Legionnaire |
| `goto X Y Z [R]` | walk there; opens doors, fights and picks things up on the way |
| `hurry X Y Z [R]` | the same without stopping for anything |
| `use X Y Z [R]` | go within R, face the point, press use |
| `straight X Y [R]`, `leap X Y [R [1\|2]]` | just there, without a path; the same, jumping: with 1 at a walk (a running jump goes 150 far), with 2 also until he lands |
| `face X Y` | stand still, turned that way |
| `glide X Y [TX TY [Z]]` | jump off the edge towards X Y and use the selected Float Disk in the air, with Z as late as still reaches that height; turn to TX TY meanwhile |
| `press X Y` | the same from where it stands |
| `enter X Y Z`, `enter NAME G [N]` | walk into a teleporter or an exit field; the teleporter NAME01, NAME02 ... that script global G names, or the next one of N |
| `ride NAME Z` | wait until the named brush is at height Z |
| `kill NAME`, `fetch NAME` | find it, kill it, walk over what it leaves; do not go on without this item (where no way leads up to it, from 28 units off straight at it) |
| `saber NAME` | kill him hand to hand, from behind |
| `gap NAME X V`, `swing NAME` | wait until a crusher that rests at X opens (slower than V), until a hammer starts |
| `crouch 0\|1` | stand up, crouch |
| `shoot NAME N [X Y]`, `weapon N`, `item NAME` | fire at a thing; take a weapon; select an item and use it (`select NAME`: only select) |
| `hold KEY N`, `sweep left\|right N` | bare keys, for machines such as the ILABS crane |
| `drive X Y Z [R [V]]` | steer the vehicle one sits in to there, at speed V; `mount NAME` gets into one, `hold e 2` out |
| `bounce X Y TX TY Z` | jump on the trampoline at X Y until he is over the floor at height Z, then across to TX TY; done when he stands there (within 24). Coming down short he goes back to the trampoline |
| `wait N [1]` | N frames; with 1, without fighting (0 is the same as nothing) |
| `exit LEVEL` | choose LEVEL at the exit just used and accept |
| `end` | wait until the game has ended by itself and shows the menu |
| `grenades 0\|1` | throw frag grenades and molotovs in a fight |
| `fight 0\|1`, `loot R`, `drop N`, `avoid X Y Z R`, `opens NAME` | fight back or not; how far to go for items; how far down it may jump; stay away; a brush that opens by itself |
| `map`, `column`, `touching`, `near`, `probe`, `from`, `carries`, `global N`, `shot` | look around (for writing plans); `from X Y Z` is where the next `probe`s start; `global N` prints global N (0 to 255) of the scripts by its type |

`--prefix KEYS` starts from a recording, which is how to work on a late level. `--verbose`
also says what was near whenever the player lost health; `--trap N` stops in a debugger at frame N
with `g_trap_health` pointing at the player's health, to watch who changes it.
`--verbose` also watches the brushes, over a `--prefix` too: `RIDE` is a stretch the player stood on a
moving one (his height over it, frames without ground, health), `INSIDE` somebody deeper than 6 units
in one. `BOTWATCH=NAME` prints a brush and the player every frame.

## Where it stands

On Recruit the game has been played to its end in one unbroken run of 35 min 35 s of game time,
`routes/ending_recruit.keys`, recorded on commit bb848aa. The plans, in order (MCC the first time by
`plans/hard/MCC`):

`new_game_0 COMPANY PRISON MDEPOT MCC TRANSIT_BAMC BAMC_ZOO ZOO_NUCLEAR NUCLEAR_CAMPUS
CAMPUS_ZOO ZOO_TRANSIT TRANSIT_DOWNTOWN DOWNTOWN_MISSION MISSION_ILABS ILABS_PROVING
PROVING_COLOSSUS COLOSSUS_TRANSIT TRANSIT_MCC MCC_MAJOR TRANSIT_ILABS ILABS_MISSION
MISSION_CATHEDRA CATHEDRA_TRANSIT TRANSIT_DOME DOME_GENERATE GENERATE_DOME DOME_COMPANY
COMPANY_END`

`routes/ending_recruit_flics.keys` is a second run with the same plans, 37 min of game time, recorded
with the movies on: `--flics --frames 80000`, and packs that have `TNP/AVIS` beside them. It skips
the movies on the way and lets the ending play.

`routes/mission_sewer.keys` (`--frames 23300`) goes the same way to MISSION and then finishes that level
on foot: past the masters into their gym, a grenade through the mat on its floor, down the
shaft, and by boat to SEWER (`MISSION_SEWER` instead of `MISSION_ILABS`). `SEWER_NUCLEAR` goes on
through SEWER and leaves it by boat to NUCLEAR.

### What the ending needs

Offsets are into the scripts.

1. **The passcode** of MCC's energy barrier (`MCC_EnergyBarrier` 0x3e464): a red mech in BAMC
   carries it (`BAMC_MechPDD` 0x3e0d6).
2. **The stealth device**: the Major in MCC, behind that barrier. GENERATE's defence grid ignores
   who wears it (0x45fff); touching one of its moving electrodes still kills.
3. **The Dome Device**: the third boss in COLOSSUS (`LastColossus` 0x30293), behind PROVING's gauntlet.
   It puts GENERATE's crystal bed to sleep for 20 s (0x1b9d3); awake, the bed kills within 40.
4. **The Hover Belt**: Rhoid in CATHEDRA (`RhoidAI` 0x2ddb5). The first way there is MISSION's
   station: robbers' tunnel, bank, catapult (`Mission_CatFire` 0x3bd19), over the roofs with the
   Muscle Enhancers, soup kitchen. The belt carries one over the lakes of nitrogen in GENERATE and
   COMPANY; Float Disks (`glide`) also did in GENERATE, but there are too few of them for both.
5. **The guardian** in GENERATE heals unless a class 0x801 weapon hits him, so the energy saber, with
   the Muscle Enhancers (`SaberFire` 0x1e79e).
6. **The crystal**, by DOME's subway to COMPANY (`Exit_Dome_Car2` 0x44fe5), into the bed over the
   second lake, used between 41 and 64 away from it (0x1b7e0); then the green selector in the
   basement (`Company_Dome2` 0x395ef) and the control panel (`co_DomeControl` 0x3914f).

The game then plays its last movies, disconnects and is back at the menu (`co_End` 0x392da).

### RIVER and MALL

`routes/river_mall.keys` (`--frames 65400`, 36 min of game time) goes from the menu through both, on Recruit, and ends in
TRANSIT. The story does not need them. Their first entrance is the boat from CAMPUS or CATHEDRA, and
that runs once NUCLEAR's pump has cleared the tunnels (`Nuclear_Pump` 0x404a0). The plans:

`new_game_0 COMPANY PRISON MDEPOT MCC TRANSIT_BAMC BAMC_ZOO ZOO_CODE NUCLEAR_RODS
NUCLEAR_PUMP CAMPUS_RIVER RIVER_MALL MALL_TRANSIT`

- `ZOO_CODE`: the park's train breaks the barrier before a passcode (`Zoo_KeyCode` 0x3f13a), which
  starts NUCLEAR's utility carts.
- `NUCLEAR_RODS`: the carts carry four fuel rods to the slots of their colours (`NuclearRodSlotState`
  0x37b19). `NUCLEAR_PUMP`: the reactor and both turbines, with
  the med station of the control room in between.
- `CAMPUS_RIVER`: over a barricade with the Muscle Enhancers (`Campus_Block` 0x40af5).
- `RIVER_MALL`: a boulder, set off by a plank, breaks the walls (`River_RockStart` 0x41099). The field
  over the plank notices only who comes in through a side of it: a move is tried one step height
  (32.5) higher first, and falling or rising into a field is not noticed (0x461700; the traces 0x45eee0
  and 0x45f130 skip faces with flag 0x800, only the sweep 0x45fec0 records them).
- `MALL_TRANSIT`: up a trampoline. On a floor whose key `trampoline` is 1 he leaves with 2.5 times the
  speed he lands with, at most 1500 (`player_ai` 0x9285 to 0x92a8).

### Harder skills

How far the recordings in `routes/hard/` go, on commit bb848aa. The bot aims badly, and from Mercenary
on that is what stops it: every attempt that did not get through ended with the player dead, but for two
of PRISON on Commando (the gate below, and a mistake of the bot since mended).

| skill | file, `--frames` | levels played through | stopped at |
|---|---|---|---|
| Mercenary | `mercenary_bamc.keys`, 11500 | COMPANY, PRISON, MDEPOT, MCC, TRANSIT | BAMC, 10 attempts, entered with health 488 |
| Commando | `prison_commando.keys`, 5100 | COMPANY, PRISON | MDEPOT not tried; PRISON took 40 attempts, one of them played on by hand-written steps with a second press on its gate |
| Legionnaire | `company_legionnaire.keys`, 1900 | COMPANY | PRISON, 32 attempts |

The plans in `plans/hard/` are for PRISON, MCC, BAMC and NUCLEAR. On the movement before, Mercenary came
as far as PROVING, which did not get through with 18 attempts. PRISON's gate shuts again after some
seconds; whoever is held up in a fight there opens it once more.

### Frame time

The catapult of MISSION depends on the length of a step in the original. Measured there from the
same place in the bucket, health 2000, the player set down without being linked twice:

| steps a second | the original |
|---|---|
| 15, 20 | lands on the mattress, unhurt |
| 30, 45 | strikes the front edge of it, loses 810, 829 |
| 50, 60, 72 | trips over the rim of the bucket (248, 254, 258), falls short of the roof and dies |

From 50 on the rim touches him again two steps after the shot. The script takes that for a landing (it
counts speed upwards like speed downwards, `player_ai` 0x924b), which costs about 250 health and 9 to
13 per cent of his speed. The port did the same, to the digit. It no longer does: here the arm throws
him as in a step of 1/20 s when the step is shorter (PD-WM4 in `world_motion.c`), and he landed on
the mattress unhurt in every run at 10 to 144 steps a second and with uneven ones. The game itself
makes about 60 at most. That holds for the places from
which the original gets there at 15 and 20. Nearer to the arm's pivot than about x -1450 the script
throws him with less than full speed, and he falls short in both.

Other things measured from the same start each, at 20, 30, 60, 120 and 144 steps a second (n/a: not measured):

| | 20 | 30 | 60 | 120 | 144 |
|---|---|---|---|---|---|
| walking, ground covered a second | 99 | 99 | 99 | 99 | 101 |
| running, the same, start included | 287 | 283 | 282 | 280 | 284 |
| running jump, height | 60 | 65 | 70 | 72.5 | 72.9 |
| running jump, length | 134 | 139 | 144 | 144 | 144 |
| the same with Muscle Enhancers, length | 297 | 297 | 307 | 307 | n/a |
| flamethrower on a cart, health a second | 185 | 180 | 179 | 185 | 189 |
| lift coming down on the player, health a second | 629 | 943 | 1879 | 3787 | 4517 |
| caught in NUCLEAR's revolving door, health a second | 20 | 30 | 0 | 0 | 0 |
| riding a lift down, share of steps off its floor | 0 % | 50 % | 75 % | 87 % | 90 % |

Brushes that are held up do their damage once a step. The revolving door stops holding him where its
movement at his place falls below 1 unit a step.

### Not played

What MISSION, SEWER and CATHEDRA hold beside these routes, and on the harder skills everything after the
levels above.
