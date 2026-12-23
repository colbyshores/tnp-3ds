# playthrough — can the port be played?

A bot that plays the game with the keyboard and writes down what it pressed. The proof of a
playthrough is not the bot's word: its record is an ordinary `--script` file with nothing but
key presses in it, and the plain engine replays it from the main menu to the last level.

```
make ENGINE=/path/to/src/engine          # needs libengine.a (make -C src/engine libengine.a)

# one route, several attempts per level, the healthiest goes on
./play.py --bot ./playbot --vpk TNP.VPK --vpk MAPS.VPK --out OUT new_game_0 COMPANY PRISON MDEPOT

# the proof: same keys, plain engine, no bot
tnp_engine --vpk TNP.VPK --vpk MAPS.VPK --menu --script OUT/route.keys --frames N
```

Look for `LEVEL: entered NAME` in the engine's log, and check that the script holds only
`down` and `up` lines (no `warp`, no `cmd`): `cut -d' ' -f2 OUT/route.keys | sort | uniq -c`.
Runs repeat exactly, on the same build. A change to the engine's simulation shifts every fight,
so play the route again rather than expecting old keys to work.

| file | |
|---|---|
| `bot.c` | the driver: called once per frame (`EngineScript_SetDriver`), reads the game state, presses keys |
| `nav.c` | walkability and path search, from the map's polygons; shares no code with the engine's movers |
| `play.py` | plays a list of plans, trying seeds |
| `plans/` | the walkthrough of each level: where to go and what to press |

**What it may do.** It reads everything (actors, brushes, polygons). It acts through
`Engine_HandleKey` alone and never writes an entity, a variable or a console command. No saves
are used. The bot prints `BOT ... FAILED` with its surroundings when it gives up.

## Plans

One step per line, `#` comments. Coordinates are world units.

| step | |
|---|---|
| `newgame SKILL` | start from the main menu, 0 Recruit to 3 Legionnaire |
| `goto X Y Z [R]` | walk there; opens doors, fights and picks things up on the way |
| `hurry X Y Z [R]` | the same without stopping for anything |
| `use X Y Z [R]` | go within R, face the point, press use |
| `press X Y` | the same from where it stands |
| `enter X Y Z` | walk into a teleporter or an exit field |
| `ride NAME Z` | wait until the named brush is at height Z |
| `kill NAME` | find it, kill it, walk over what it leaves |
| `shoot NAME N [X Y]`, `weapon N` | fire at a thing; take a weapon |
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

The keys of that run were recorded on commit 1a48511. They also reach GENERATE, by the same
18 levels and without a script fault, on the build that tests the brush linked last first.

On Mercenary (`new_game_1`) COMPANY and PRISON have been played; the two harder skills have not
been tried.

Three of these legs only pass through: MISSION and PROVING are left by the vehicle that brought
us, and ZOO and TRANSIT are crossed again on the way back. Without a plan so far:

- PROVING's gauntlet, and COLOSSUS behind it;
- GENERATE: its defence grid kills on touch. The device that COLOSSUS's boss carries is the
  likely key, and with GENERATE's crystal and COMPANY's basement it leads to the ending;
- MISSION's station and CATHEDRA: over the catapult onto the roof of the soup kitchen;
- SEWER, RIVER and MALL (the river tunnels need both turbines of NUCLEAR running).
