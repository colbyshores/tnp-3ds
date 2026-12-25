# Multiplayer: design

Status 2026-12-25: step 1 is done, also on a real Old 3DS over Wi-Fi (`research/notes/verification/net-link.md`); nothing can be played yet. The owner's wish: network games 3DS with 3DS and 3DS with PC, as in
their N2O and Forsaken ports.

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

## Steps, each with its tests and an independent check

1. The link: ENet, sockets of both machines, hosting, joining, finding, losing somebody. No game in it.
2. More than one player in one simulation: a command block, a camera and a weapon list each; start spots, death and return.
   Tested on one machine with several bots, without a network.
3. The host's stream and the client's picture of it. Tested with two processes on one PC, with lost and late packets.
4. The client's own player at once, corrections, sounds and effects.
5. Menu: Host Game (type, map, limits), Join Game, players and score; also on the lower screen.
6. 3DS: cost of the host and of the client on an Old 3DS; a PC against the console, each as host; the console against the emulator.

Two consoles against each other can only be tried when two are at hand.

## Known risks

- An Old 3DS as host carries the whole simulation, which already takes most of a picture's time in the largest levels. How many
  players it can host is measured in step 6, not promised here.
- About 40 places in the engine ask for "the" player (`Engine_FindPlayerSlot`). Step 2 goes through all of them.
- A PC that hosts must let UDP 27150 and 27151 in; many firewalls do not. A game hosted on a 3DS has no such trouble.
