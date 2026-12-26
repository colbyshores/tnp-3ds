# Multiplayer: design

Status 2026-12-25: steps 1 to 5 are done, and chat. A game is hosted, found and joined from the menu, the command line or the console. Between a PC and
an Old 3DS it was played over Wi-Fi in both directions, 30 pictures a second; the emulator hosted by touch alone, and a PC joined it. The
menu and the system's keyboard have not been used on a real 3DS yet. Step 6 is begun. The owner's wish: network games 3DS with 3DS and 3DS with PC, as in their N2O and Forsaken ports.

## What the original gives us

- The rules of every game type are in `SCRIPTS.RPC`, which the port runs already; `rule_netgame` chooses one, as its menu did:
  1 Kill at Will, 2 Strike Force (the maps' word for it is COOPERATIVE), 3 Assassin, 4 Arsenal, 5 Capture the Crystal, 6 Stockpile. Which map
  allows which game is written in the maps (`EnginePlayers_LevelAvailable`).
- Its server runs one simulation and tells each client what differs from what that client has; clients simulate nothing.
  `World_*` has the table of players (`world_players.h`), `net/` the messages, and `engine_demo.c` draws a game from such
  messages alone, because a recording is just that.

## Decisions

| | |
|---|---|
| ND-1 | One machine is the host and always right. No lockstep: ARM and x86 would have to agree to the last bit. |
| ND-2 | ENet 1.3.18, pinned as in N2O, over UDP; on the 3DS over its socket service, which is only started for a network page or game and given back after. One protocol for all machines: 3DS with PC is not a mode of its own. |
| ND-3 | Not compatible with the original program (DirectPlay, IPX). The original's message bodies are kept where they fit. |
| ND-4 | Where the actors are goes unreliably, as the difference from a state the client has confirmed; what happens (sounds, effects, text, score, level) reliably and in order. Nothing longer than 1,200 bytes in a datagram. |
| ND-5 | The client moves its own player at once and is corrected by the host; everything else is drawn a little in the past, between two states. |
| ND-6 | Before a game: protocol version and a checksum of the scripts and the map must be equal. |
| ND-7 | Everything from the network is hostile until checked: lengths, slots, numbers that are not finite. |
| ND-8 | A game is found by a broadcast in the local network, or by typing the address, on the 3DS with its keyboard. |
| ND-9 | No pause and no saved games in a network game; a menu opens over the running game. |
| ND-10 | After the end of a game the scores stay, and the next game starts by itself after 15 seconds when others are there. |

## Steps, each with its tests and an independent check

1. The link: ENet, sockets of both machines, hosting, joining, finding, losing somebody. No game in it.
2. More than one player in one simulation: a command block, a camera and a weapon list each; start spots, death and return.
   Tested on one machine with several bots, without a network.
3. The host's stream and the client's picture of it. Tested with two processes on one PC, with lost and late packets.
4. The client's own player at once, corrections, sounds and effects.
5. Menu: Host Game (type, map, limits), Join Game, players and score; also on the lower screen.
   (1 to 5: done.)
6. 3DS: cost of the host and of the client on an Old 3DS; a PC against the console, each as host; the console against the emulator.

Two consoles against each other can only be tried when two are at hand.

## The menu

**Multiplayer** has Host Game, Join Game and Player Name; during a game with others only Leave the Game. Everything works with the keys, the pad
and, on a 3DS, by touch: the left half of a row takes less, the right half more.

- **Host Game:** Start, the game, the level (only those that have this game, KAW1 to KAW3 first), Play Until score and minutes, computer
  players. One of these leaves when a person wants to come in and there is no room.
- **Join Game:** the games found in the local network with the host's name, map and players; or an address. On a 3DS the system's
  keyboard comes up for that, elsewhere the row is written in. The host announces his game while there is room for a person.
- What happens is said on a screen of its own: connecting, waiting, loading; then why not, or why it is over.
- **New Game** at the host asks nothing; the others are told "The host plays alone now" before it loads.
- **Scores:** a table at the end of a game, and with F1 (`showscore`) during it; on a 3DS a fifth button on the lower screen.
- Kept in `Save/settings.json`: `name`, `net_address`, `host_game`, `host_map`, `host_score`, `host_minutes`, `host_bots`.

## Chat

What somebody says stands as "Name: text" among the game's messages for four seconds and stays in the PDD, page Talk (the last 18 lines).

- **PC:** T opens a line ("Say: ..."), Enter sends it, Escape gives up. It is the original's key and place. The game goes on; letters do not move
  the player meanwhile, but arrows, mouse and Ctrl still do. With the PDD open the line is on its Talk page, where Enter opens one, too. Another
  key: Remap Controls, "Chat". Whoever kept his settings from before gets T as well, if nothing else is on it.
- **3DS:** the lit key "Chat" in the left lower corner of the pages Map and Scores, and "Write" on Data, Talk. The system's own keyboard comes up.
- **Console:** `say TEXT` to everybody, `sayteam TEXT` to one's own team ("[TEAM]" in front), `talktoggle` opens the line. As in the original, everybody has the same
  team number in a game without teams, which are all that the menu offers.
- 64 letters at most, plain ones; four lines at once, then one every 1.5 seconds. The host asks for the same again, and he knows by the connection who
  says it. No console command is made of the text at any machine (the original makes one of its own player's: `say %s`). The log has who and how many letters, not what.

**The 3DS's keyboard and the match.** The keyboard is a program of the system's: whoever calls it stands still until it is closed, and gives the graphics
chip away. In a network game a second thread calls it, and the game goes on without drawing: simulation, network, sound, files, also a change of level.
The top screen shows the last picture, darkened, so whoever writes does not see what happens to him, and his player stands. `PAL_Input_KeyboardOpen` (`pal.h`),
`PAL_Video_Away`, `EngineChat_Frame`, `Engine_Frame`.

Measured in the emulator, 2026-12-25, with a stand-in for the keyboard that gives the chip away for 20 or 45 seconds as the system's library does. The
emulator's own keyboard stops the whole emulated machine, so it cannot show this: a 3DS that hosts with two guests from a PC does 30 or 31 steps in each of the 20 seconds, as before and
after, and the guests notice nothing; as host through the end of a game and the next one's beginning; as guest through a change of level; a host that leaves meanwhile; a program that ends meanwhile
(it waits until the keyboard is closed). **Not tried on a real 3DS:** whether the system's keyboard leaves the game enough of the processor there, and HOME, POWER and the lid while it is up.

## From the command line

The options stand beside the usual ones (packs, renderer, `--frames N` to end); on the 3DS they come from the arguments file.

| Command line | |
|---|---|
| `--host MAP` | run a game on this map (`KAW1` to `KAW3` are made for it), with `--game 1..6`, `--players N`, `--score N`, `--minutes N`, `--bots N` |
| `--join A.B.C.D` | play in one; `--bot` lets the computer play this player |
| `--name NAME`, `--port N` | both sides; without: "Player" (kept in the settings), UDP 27150 |
| `--local` | only this machine; a silent peer is given up after 5 seconds |
| `--net-bad LOSS DELAY VARY`, `--net-trace` | for tests: loss in percent, milliseconds; a line for every player in every frame |

Console: `host MAP [game] [score] [minutes] [computer players]`, `connect A.B.C.D [port]`, `disconnect`, `name`, `showscore`, `say`, `sayteam`. A line `NET:` comes every second and `NET END:` at the end.

## The messages

`src/engine/net/net_message.h` and `net_state.h` have the layouts, `engine_net_local.h` the events.

| Message | Way | Reliable | What |
|---|---|---|---|
| HELLO, WELCOME | to the host, back | yes | protocol and checksums, name; his number. Refused: dropped with a reason |
| LEVEL, READY | to the client, back | yes | map, rules, the host's four speeds; loaded. Until then his actor is not in play, and nobody waits for him |
| INPUT | to the host | no | every frame: his last commands (up to four, against loss) and which states he has |
| STATE | to the client | no | where the actors are, as the difference from a confirmed state |
| OWN | to the client | no | every frame: his own actor exactly, with the number of the last command in it |
| ASK | to the host | yes | the answer at an exit, a key of the inventory, a weapon or an item chosen |
| SAY | to the host | yes | a line for the others, and whether for the team only; it comes back as a text among the EVENTS. Protocol 2 |
| EVENTS | to the client | yes | with the time they belong to: sounds, particles, texts, players and points, his camera and status bar, his own actor's script variables, PDD, exit pages, music, end of the game |

The client's own player: each frame's command runs the game's own movement script and the port's mover on a private copy of the actor, and
goes to the host with a number. When OWN comes, the copy starts from there and the commands the host has not seen run again; what is
left as a difference is faded out. The camera is the host's, moved and turned by as much as the player is ahead.

## Limits

- Moved at once: walking, crouching, swimming, floating. Not: a dead player, vehicles, and whatever a script holds; these are seen after
  the way to the host and back. So are the player's own shots.
- Lifts and doors under the player are drawn in the past while he is in the present; on a bad line he is corrected there most.
- When a level is loaded by the host, everybody loads; whoever is slower comes in later. A movie at the host would stop
  his game for everybody; none was seen to start in a network game.
- At an exit everybody waits for the player who chooses, for 30 seconds; then he stays, and is not asked again for 10. Computer players
  stay at once. Whoever wants to join meanwhile waits up to 20 seconds.
- Not in the menu: teams, handicap, skill, monsters and respawning (the usual ones of each game are taken).
- Names cannot be changed during a game. (The menu's keyboard on the 3DS stops everything else; the one for chat does not.)
- HOME on a 3DS still stops the game there, and with a 3DS as host the match, until the player is back.
- When a player leaves a Strike Force game, what he carries is lost: the original's script for handing it on never ends and is given up,
  as the original's interpreter did (`net-players.md`, Resolution).
- Nothing is encrypted, and there is no password: whoever reaches the port can join.

Measured on one PC, 60 frames a second: other players are drawn within 0.1 unit of where the host had them, also with 5 % loss and
40 to 50 ms delay; the own player is 0.3 units off on a good line, 1 to 4 on that bad one (62 at the worst). About 11 KB a second go to
each client and 5 come back.

On an Old 3DS (KAW3, 30 pictures a second, 2026-12-25): as guest the network code takes 2.3 ms of a picture's 33, and 696 of 701 pictures were on
time; as host with one guest 2.8 ms, 1947 of 1948 on time for a minute.

## Known risks

- An Old 3DS as host carries the whole simulation, which already takes most of a picture's time in the largest levels. How many
  players it can host is measured in step 6, not promised here.
- About 40 places in the engine ask for "the" player (`Engine_FindPlayerSlot`). Step 2 went through all of them.
- A PC that hosts must let UDP 27150 and 27151 in; many firewalls do not. A game hosted on a 3DS has no such trouble.
