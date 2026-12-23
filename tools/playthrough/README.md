# playthrough — can the port be played?

A bot that plays the game with the keyboard and writes down what it pressed. The proof of a
playthrough is not the bot's word: its record is an ordinary `--script` file with nothing but
key presses in it, and the plain engine replays it from the main menu to the last level.

```
make ENGINE=/path/to/src/engine          # needs libengine.a (make -C src/engine libengine.a)

# one route, several attempts per level, the healthiest goes on
./play.py --bot ./playbot --vpk TNP.VPK --vpk MAPS.VPK --out OUT new_game_0 COMPANY PRISON MDEPOT

# the proof: same keys, plain engine, no bot
tnp_engine --vpk TNP.VPK --vpk MAPS.VPK --menu --keys-only --frames 31260 \
           --script tools/playthrough/routes/company_generate.keys
```

The engine's log names the first level as `LEVEL: started COMPANY` and every later one as
`LEVEL: entered NAME`; its last lines give the script faults. `--keys-only` makes the engine refuse a script that holds
anything but `down` and `up` lines (no `warp`, no `cmd`).
For a new route, `--frames` is the last frame in the file plus 60. With `--script` the engine
takes fixed steps of 1/30 s (the first two frames are 1/10 s), plays no movies and loads no user
settings. Runs repeat exactly, on the same build. A change to the engine's simulation shifts every fight,
so play the route again rather than expecting old keys to work.

| file | |
|---|---|
| `bot.c` | the driver: called once per frame (`EngineScript_SetDriver`), reads the game state, presses keys |
| `nav.c` | walkability and path search, from the map's polygons; it takes constants and entity offsets from the engine, but not its movers |
| `play.py` | plays a list of plans, trying seeds |
| `plans/` | the walkthrough of each level: where to go and what to press |
| `routes/` | recorded key scripts, each with the commit it was made on |

**What it may do.** It reads everything (actors, brushes, polygons). It plays through
`Engine_HandleKey` alone and never writes an entity, a variable or a console command. No saves
are used. Beside the keys it does two things to the run: it asks the engine to quit when the
plan is done or has failed, and with `--shots` (or a `shot` step) it puts `shot` lines into its
record. So record a proof without them; `play.py` refuses a record that is not keys only. The bot prints `BOT ... FAILED` with its surroundings when it gives up.

## Plans

One step per line, `#` comments. Coordinates are world units.

| step | |
|---|---|
| `newgame SKILL` | start from the main menu, 0 Recruit to 3 Legionnaire |
| `goto X Y Z [R]` | walk there; opens doors, fights and picks things up on the way |
| `hurry X Y Z [R]` | the same without stopping for anything |
| `use X Y Z [R]` | go within R, face the point, press use |
| `straight X Y [R]`, `leap X Y [R]` | just there, without a path; the same, jumping |
| `press X Y` | the same from where it stands |
| `enter X Y Z` | walk into a teleporter or an exit field |
| `ride NAME Z` | wait until the named brush is at height Z |
| `kill NAME`, `fetch NAME` | find it, kill it, walk over what it leaves; do not go on without this item |
| `gap NAME X V`, `swing NAME` | wait until a crusher that rests at X opens (slower than V), until a hammer starts |
| `crouch 0\|1` | stand up, crouch |
| `shoot NAME N [X Y]`, `weapon N`, `item NAME` | fire at a thing; take a weapon; select an item and use it |
| `hold KEY N`, `sweep left\|right N` | bare keys, for machines such as the ILABS crane |
| `wait N [1]` | N frames; with 1, without fighting |
| `exit LEVEL` | choose LEVEL at the exit just used and accept |
| `fight 0\|1`, `loot R`, `drop N`, `avoid X Y Z R`, `opens NAME` | fight back or not; how far to go for items; how far down it may jump; stay away; a brush that opens by itself |
| `map`, `column`, `touching`, `near`, `probe`, `carries`, `shot` | look around (for writing plans) |

`--prefix KEYS` starts from a recording, which is how to work on a late level. `--verbose`
also says what was near whenever the player lost health; `--trap N` stops in a debugger at frame N
with `g_trap_health` pointing at the player's health, to watch who changes it.

## Where it stands

On Recruit one unbroken run (17 min 22 s of game, health 504 at worst on leaving a level) goes

`new_game_0 COMPANY PRISON MDEPOT MCC TRANSIT_BAMC BAMC_ZOO ZOO_NUCLEAR NUCLEAR_CAMPUS
CAMPUS_ZOO ZOO_TRANSIT TRANSIT_DOWNTOWN DOWNTOWN_MISSION MISSION_ILABS ILABS_PROVING
PROVING_ILABS ILABS_TRANSIT TRANSIT_DOME DOME_GENERATE`

That is `routes/company_generate.keys`, recorded on commit 1a48511: one `started` and 18
`entered` lines, so 19 level starts, in 15 different levels. Commit 9fcedc9, which tests the
brush linked last first, replays it with the same levels and without a script fault.

`routes/mission_sewer.keys` (commit 1dd68d1, `--frames 20110`) goes the same way to MISSION and
then finishes that level on foot, health 879: past the masters into their gym, a grenade through
the mat on its floor, down the shaft, and by boat to SEWER (`MISSION_SEWER` instead of
`MISSION_ILABS`).

On Mercenary (`new_game_1`) COMPANY and PRISON have been played; the two harder skills have not
been tried.

Not all of it is play. In that route MISSION and PROVING are only passed through: we leave by
the vehicle that brought us. The later visits to ZOO, TRANSIT and ILABS are short crossings. Without a plan so far:

- PROVING's gauntlet, and COLOSSUS behind it;
- GENERATE: its defence grid kills on touch. The device that COLOSSUS's boss carries is the
  likely key, and with GENERATE's crystal and COMPANY's basement it leads to the ending;
- MISSION's station and CATHEDRA: over the catapult onto the roof of the soup kitchen;
- SEWER, RIVER and MALL (the river tunnels need both turbines of NUCLEAR running).
