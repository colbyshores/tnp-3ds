# Saved games: retail layout and the port's file

Evidence: decompilation of `tnp.exe` (addresses below) and the two real slots shipped in `TC/0`, `TC/1`.
Implementation: `src/engine/save/save.{c,h}`, `src/engine/engine_level.c` (`do_save`, `do_load`).

## Retail

| What | Where |
|---|---|
| commands | `savegame <slot> <description>` 0x473a80 -> 0x472c30, `loadgame <slot>` 0x473ad0 -> 0x473670, `quicksave` 0x473d00, `quickload` 0x473d30, `reload` 0x473db0; registered in 0x4717c0 |
| slots | directories `<root>/0..9`: 0 is the running game, 1..8 the menu's (0x473c80), 9 the quicksave |
| keys | `TNP.CFG`: F6 quicksave, F8 quickload |

A slot holds, per visited level, `<level>.sav`, plus `respawn.sav`, `levname`, `descript`, `protocol`, `gameinfo`, `respinfo`.

- `.sav` (0x472200): `"5\n"`, player name, 0x1a, 11 rule floats (0x47db10), the clock, 512 actors of 444 bytes, 512
  messages of 24 bytes, then 0x810 bytes for every suspended script process (0x454be0). `TC/0/company.sav` is 239673 bytes.
- `gameinfo` / `respinfo` (0x471cc0): script globals (0x454b60), the PDD page lists (0x4216b0), player records as text.
- Saving first runs the script service `saving_pre`, loading runs `loading_pre`.
- Loading spawns no actors and runs no `_post` service (level flags 3, 0x472500), then 0x473b00 claims brushes, drops
  cameras and links actors that were linked.
- `levname` is written with the arrival level as its second line, so `reload` finds the start spot.

Death: `PlayerThink` (scripts) calls `SetupRespawn` when a dead player presses USE; in single player and coop that
stuffs `reload`. Five seconds after death `PlayerFollowCorpse` prints "Hit USE to continue"; USE works before that.

## The port's file (PORT DECISION)

`TNPSAVE<slot>.SAV`, one file per slot, little-endian, written to `TNPSAVE<slot>.TMP` and renamed.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | `TNPS` |
| 4 | 2 | version, 2 (1 kept five rules; it is refused) |
| 6 | 2 | 0 |
| 8 | 4 | payload bytes |
| 12 | 4 | CRC-32 of the payload |
| 16 | 4 | CRC-32 of the whole script object, tables included; any other object is refused |
| 20 | 32 | description |
| 52 | 32 | level name |
| 84 | 4 | level clock, float |
| 88 | 4 | CRC-32 of bytes 0..87 |

The payload is described at the top of `save.c`. Actors are stored as differences from a fresh actor; string values as
string ids (or their text when the scripts do not hold it); entity pointers in suspended processes are rebuilt.
Two processes given the same input write identical bytes, so no address reaches the file.

Beyond retail's content: world face flags and textures, the camera actor, the song and the random state. Saving draws a
new random seed for both the running and the saved game, so saving changes which random numbers follow.

The rules are retail's eleven (0x47db10, order of 0x47dbf0): skill, monsters, friendlyfire, respawn, teammode, gameflags,
maxplayers, netgame, timelimit, scorelimit, handicap.

Script naturals are not saved. In the shipped scripts the only naturals written are `AMsg*`, the per-frame `p_Cmd*` block
and `burninhell` (cleared by `common_pre` on every level entry); `gData1..4` and `gString3/4` are neither read nor
written, `cameraCode` is only read.

Score: every level load zeroes it (0x479460), so `reload` does too; retail writes it to `respinfo` and `gameinfo` but no
code reads it back. The port's disk load restores it.

Not saved: particles, playing sounds, centre-screen text, the camera height kept in `engine_camera.c`.
