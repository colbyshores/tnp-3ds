# Verification — network game, steps 3b and 4

Reviewer: **litellm/deepseek-v4.1-flash**
Date: **2026-12-25**

Scope: `docs/MULTIPLAYER.md` steps 3b and 4, `src/engine/engine_net.c`,
`engine_net_host.c`, `engine_net_client.c`, `engine_net_local.h`, and their
hooks in `engine_*.c`, `world/*.c`, `pcode/vm.c`, `audio/engine_audio.c`
against `evidence/change.diff`. Read-only static review; packs are not present,
no network or knowledge-base tools were used, and no binaries/tests were built.

Prior reviews referenced by the task: `research/notes/verification/net-players.md`
and `net-state.md` **do not exist** in this tree (the directory was empty at
review start). The only "Resolution" claim in the tree is
`docs/MULTIPLAYER.md:88` ("what he carries is lost ... as the original's
interpreter did (`net-players.md`, Resolution)"). I could not check that note,
and the claim about the original script's infinite loop cannot be checked
without packs. Code-level check of that claim is at the end.

## Findings

### 1. High — failed map load on a second LEVEL leaves the client half-closed and permanently stuck in `L.client`

Files: `src/engine/engine_net_client.c:183-190`, `src/engine/engine_net_client.c:130-138`,
`src/engine/engine_level.c:1321-1337`, `src/engine/engine_net.c:407-439`.

Sequence:
1. Client joins successfully: `NetClient_Load` sets `N->level = 1` (line 198);
   `EngineLevel_Follow` sets `L.client = 1` and `L.net.type = 1..6` (lines 1334-1337).
2. A malicious (or mismatched) host sends a syntactically valid `LEVEL` whose
   map name passes `NetMsg_ReadLevel` (`text(..., path=1)` only allows letters,
   digits, `_`, 1..15 chars) but is not present on the client, e.g. `ZZZZ` with
   `rules == NETRULE_COUNT`. `NetClient_Data` accepts it and sets `N->named = 1`
   (engine_net_client.c:536-538).
3. On the next frame `NetClient_Load` loads `N->next`, sets `N->level = 0`
   (line 183), then `EngineLevel_Follow` fails in `swap_map` and returns 0
   before touching `L.client`/`L.net` (engine_level.c:1332-1333).
4. `EngineNet_Over` → `EngineNet_Stop` → `NetClient_Close`. `NetClient_Close`
   computes `played = N && N->level`, which is now **0** (line 132), so it frees
   `N` and returns at line 137-138 without calling `table_clear`,
   `Engine_SetPlayerSlot(-1)`, audio stop, `EntityPool_Init`, `Clactors_Init`,
   `Ren_ParticleInit`, `Hud_Effects_Reset`, `Hud_Icons_SetStat(NULL)`, or
   `EngineLevel_FollowNoMore`.
5. Result: `L.client` stays 1, `L.net.type` stays the old network type, and the
   old client world/player table/HUD/audio remain visible under the menu.
   `EngineLevel_Frame` then returns immediately every frame while
   `L.client && req == REQ_NONE` (engine_level.c:1394-1396), so the
   `L.disconnected && L.net.type != 0` rule reset at lines 1403-1407 never runs.
   `EngineLevel_Accept` with `L.client == 1` (engine_level.c:1507-1513) routes
   exits to `EngineNet_Answer` instead of requesting a local warp, and
   `EngineLevel_Load/Save` remain blocked as if still in a network game.
   The intended cleanup is visibly known to the author by the adjacent branch:
   the checksum-mismatch path explicitly sets `N->level = 1; /* so that it is
   cleared away */` at lines 193-196, but the `EngineLevel_Follow` failure path
   does not.

Note the first-ever load fails when `L.client` was 0, so the stuck-`L.client`
form requires a client already in a network level (or any prior successful
`Follow`).

### 2. Medium — a guest who never sends READY holds a player slot, an actor, and a peer forever

Files: `src/engine/engine_net_host.c:438-465` (`let_in`), `390-394`
(`level_send`), `468-478` (`ready`), `646-647` (`NetHost_Commands`);
`src/engine/engine_net_host.c:546-547` (`input` early return);
`src/engine/net/net_link.c` silence handling (`lastReceiveTime`).

Sequence:
1. Guest connects, sends a valid `HELLO` (`g->hello = 1`).
2. `NetHost_Commands` calls `let_in`; `EnginePlayers_Join` allocates a player
   slot and spawns an actor; host sends `WELCOME` + `LEVEL`, then
   `level_send` sets `g->ready = 0` and `EnginePlayers_SetReady(player, 0)`.
3. Guest never sends `READY`. There is no deadline anywhere for `g->ready`:
   `NetHost_Commands` just hits `if (!g->ready) continue;` (line 646-647).
   `ROOM_MOST` (20 s) applies only while `g->player < 0`; `HELLO_MOST` (6 s)
   applies only before `HELLO`. `input()` returns on `!g->ready` (line 546)
   **after** ENet has already updated the peer's `lastReceiveTime`, so one
   `INPUT` packet every <20 s keeps the link from declaring `NET_LINK_SILENT`.
4. Outcome: the attacker holds one of the 8 player slots and one link peer
   indefinitely; the spawned actor stays in the host entity pool and is
   broadcast in `NetStateHost_Frame` to other clients even though the player is
   not ready. Once enough guest peers do this, `EnginePlayers_Join` returns
   "Player limit reached" and legitimate joiners are dropped `NETGONE_FULL`.
   At the end of a round, `EnginePlayers_Others()` is true for an unready
   guest, so ND-10's 15 s automatic next game starts with the same unready
   slot still occupied (host `NetHost_Commands:668`). `NetHost_Close` and
   link-level loss are the only cleanup paths.

### 3. Low/Medium — hostile `BODY` / `EVENTS` data bypasses the "everything is checked" rule for own-actor fields other than position

File: `src/engine/engine_net_client.c:385-416` (`ev_body`), `376-383`
(`word_in`), `589-658` (`compare`), `661-686` (`step`), `835-866`
(`own_show`).

Sequence:
1. `ev_body` whole-body branch (kind bit 0x80) copies all 111 entity words
   straight into `N->own.e.bytes` with no finite/range checks (lines 390-399).
   The partial branch accepts any word for which `EngineNet_BodyWord(at)` is
   true (line 409) and writes the raw 32-bit value with `word_in` (line 414).
   Only `ENTITY_O_FLAGS` and `ENTITY_O_PCSAV_FLAG` have masks.
2. `EngineNet_BodyWord` excludes only the movement words listed at
   `engine_net.c:177-181`; it does **not** exclude e.g. `ENTITY_O_PITCH`/
   `ENTITY_O_ROLL` (only yaw is listed), `ENTITY_O_RADIUS`, `ENTITY_O_HEIGHT`,
   `ENTITY_O_SCALE_*`, `ENTITY_O_HEALTH`, `ENTITY_O_SPAWNER`, or the many
   other words a whole body carries (with its grid/PCSAV/carry fields).
3. Next frame, a hostile host can send a fresh `OWN` so `compare()` sets
   `N->own.valid = 1`; `compare()` overwrites only origin, velocity, input and
   smoothing. The hostile `yaw`/pitch/roll/radius/height/other words remain in
   `N->own.e`, are copied into the engine pool by `step()` (`*e = N->own.e`),
   and are fed to `PlayerControl`, the mover and rendering. `step()` checks
   only that the resulting **origin** is finite (lines 684-685); NaN/infinite
   yaw/pitch/roll/radius/height or extreme values can propagate to
   `camera_show`/`N->view` and to the collision mover for the frame. Concrete
   wrong result: host sends whole `BODY` with NaN yaw and fresh valid `OWN`;
   client's own view (`N->view` from `turned(NaN)`) becomes NaN and the mover
   computes NaN heading/position until the post-step origin check discards the
   state; a partial BODY can do the same for pitch/roll/radius/height without
   clearing `valid`.
   I did not prove a memory-corruption path (the mover catches NaN velocity,
   and `Entity_ConstAt` bounds slot indices), so this is stated as an
   input-validation gap with concrete visual/movement corruption, not as a
   proven crash.

### 4. Low — client ignores the host's protocol and scripts checksum in WELCOME

File: `src/engine/engine_net_client.c:529-535`, `src/engine/net/net_message.c:234-247`.

`NetMsg_ReadWelcome` fills `m.protocol` and `m.scripts`, but `NetClient_Data`
checks only `m.client < ENGINE_PLAYERS_MAX`. ND-6 requires protocol version and
script checksum equality before a game; the host checks the client's `HELLO`
(`engine_net_host.c:610-613`), but the client never rejects a host with a
different protocol/`TNP.VPK` checksum. A rogue/mismatched host can make the
client enter a level with different local scripts (then its local
`PlayerControl` runs different code from the host's). No crash was
demonstrated; it is a missing ND-6 check on the client side.

## What I checked and found correct

- **Message framing and lengths**: `net_message.c` `open()` enforces
  `1 <= size <= NET_STATE_BYTES` and type byte; every reader checks
  `underread`/`all_read`, command count `<= NETMSG_COMMANDS`, `ms != 0`,
  finite/bounded axes (`sane`), name/team/map path (`text`: printable ASCII
  for names, alnum/`_` + non-empty for map path, NUL within 24/16), `rules <=
  NETMSG_RULES`, finite rules, `Ask.what < NETASK_COUNT`, `Own` finite and
  bounded `at/speed/clock/yaw`. `Msg_ReadString` bounds and
  zero-terminates; `Msg_ReadString` on no NUL poisons the buffer.
- **Pre-HELLO / twice / wrong-state / dropped peer**: `INPUT`, `ASK`, `READY`
  require `g->ready`/`g->player >= 0` (`input` 546, `ask` 578,
  `NetHost_Data` 616); second `HELLO` is ignored by `!g->hello`; second
  `READY` by `!g->ready`; stale-epoch `INPUT`/`READY` are ignored or
  rejected; `throw_out` nulls the link peer before `NetHost_Gone`, so
  subsequent ENet events for that peer are ignored by `number_of`; guest
  state is `memset` on next `MET`. ENet link bounds peers to 0..7.
- **Names**: `NetMsg_ReadHello` rejects control characters and non-printable
  bytes; host `name_him` truncates to 15 chars and uniquifies with a bounded
  suffix; client `ev_players` replaces non-printable with `?`; all log/display
  paths use fixed formats (`PAL_Log` takes a plain string, not printf).
  Format signs in names are data only.
- **Speed / command spam**: `NetHost_Commands` calls
  `EnginePlayers_SetCommand` once per guest per host frame regardless of how
  many `INPUT` datagrams arrive; `use()` only updates held state, taps,
  camera and a 4-entry impulse queue; `EnginePlayers_SetCommand` clamps axes,
  turn/angle, flags, camera, impulse and aim. Extra commands cannot give extra
  turns. Duplicate/old command numbers are ignored (`number <= g->input`).
- **ASKS / guest harm**: `ASK` requires ready and a live actor; `ANSWER` only
  works for the current chooser and offers in `L.choice`; `KEY` is restricted
  to the two valid inventory key ranges; weapon/item/use bits are 0..31 and
  require health > 0 / not frozen; `EnginePlayers_Choose` only cycles the
  guest's own inventory. No console command, file path or cvar is reachable
  from a client packet. No cross-guest identity in the protocol (the host
  keys everything by ENet peer index).
- **Finite state/OWN/particle/sound inputs**: `NetStateClient_Read` bounds slot
  indices, refuses duplicate slots and non-fresh updates for unknown slots,
  and refuses non-finite params (`read_groups`); `ev_particle` checks `type`
  classification, finite `f`/`vec`, short `pos`; `ev_sound` checks slot and
  mode, audio layer bounds `soundIndex`; `ev_text` checks finite time in
  (0,60], sanitises text; `ev_stat` bounds its sub-buffer and validates index
  bytes via `NetStat_Read`; `ev_players` validates `at`, duplicate, team,
  slot; `ev_you` validates slots and part count; `ev_page` bounds page count
  and only maps/notes arrays; `ev_game` validates state/count and
  `World_LevelName` bounds level ids; `ev_pdd` only accepts section < 16 and
  HUD/Pdd draw bounds its section.
- **Memory growth / queues**: client `later` is a fixed 48 KiB buffer with
  reset on overflow (engine_net_client.c:486-521); `N` is one fixed allocation;
  host per-guest event buffers are two fixed `NETMSG_EVENT_BYTES` buffers,
  flushed/split by `tell`/`events_send`; `H->list`/`game` are fixed; PDD pages,
  HUD rings, particles and voices are bounded; ENet receive queues are bounded
  by `MOST_WAITING`/`MOST_QUEUED` in `net_link.c`; `bad_take` late queue is
  fixed 512 entries. I found no unbounded growth from a peer.
- **Level change / join / host quit**: `NetHost_NewLevel` bumps the epoch,
  resets state, calls `level_send` for active guests, and drops
  `!active` guests with `NETGONE_ACTORS`; `let_in` waits while not RUNNING and
  times out after `ROOM_MOST`; a join racing a pending `REQ_WARP` gets the old
  LEVEL in `let_in` and the new LEVEL in `NetHost_NewLevel` the same frame
  (reliable order; client `N->next` is overwritten before `NetClient_Load`),
  so it loads the new map. The checksum-mismatch branch does set `N->level = 1`
  to force cleanup. `EngineNet_Over` on host close and link silence calls
  `EngineNet_Stop` and `EngineLevel_LeaveGame`; `NetClient_Close` clears pools,
  players, audio, HUD and calls `EngineLevel_FollowNoMore` when `played` is
  true (the exception is finding 1).
- **Slot reuse / stale entity slots**: host `NetStateHost_Frame` marks gone
  slots and `NetStateHost_Born`/`reborn` increments the two-bit life counter
  and sends `G_ALL`; `EnginePlayers_Leave` clears the table slot and seat;
  client `ev_you` resets own state on slot change; `actors_show` only reads
  `N->was`; `N->slot`/camera are slot-checked and `Entity_IsPresent`-checked
  before use. `step`/`own_show` are guarded by `N->slot >= 0` and `moves`.
- **Client saves/settings**: `EngineLevel_Save`/`Load` block when
  `L.net.type != 0` (engine_level.c:1291-1294, 1311-1314); `EngineLevel_Follow` sets
  `L.net.type` to 1..6; network events don't call console/settings writes;
  PDD pages/text/music/sound are bounded display/audio operations; map names
  cannot traverse paths (`text` path charset).
- **`player_leave` instruction limit**: `EnginePlayers_Leave`
  (engine_players.c:786-794) sets `w->vm.maxSteps = PCVM_RETAIL_STEPS` (19999)
  around `World_RunService(..., "player_leave")` and restores 0; `vm_run`
  honors `maxSteps` (vm.c:1726-1733); the fault is recorded and the next
  `vm_enter` resets transient VM state. There is no engine-side lockup or
  dangling `maxSteps`; shared script globals/nats are left as the aborted
  routine wrote them (consistent with the documented "given up after 19999"
  behavior), and `EngineLevel_DestroyTree` then destroys the tree. The test
  `engine_netgame_selftest.c:552-573` checks exactly one step-limit fault and
  that later players still work. I could not verify with packs that
  `DistributeCoopItems` truly never ends.
- **Bad-line test option**: `bad_take`/`bad_deliver` bounded (512 entries,
  peer index from link); `data[0]` safe because `NetLink_Next` only returns
  DATA for size > 0.
- **Single-player / recordings**: No network role means all hooks are no-ops:
  `EngineNet_Before` clears `g_cost` and returns when `role == NONE`;
  `EngineNet_After`, `EngineNet_NewLevel`, `EngineNet_Sound`, `EngineNet_Born`,
  `EngineNet_ReadInput`, `EngineNet_ClientFrame`, `EngineNet_View/Stat` are
  gated by role/client-in-level; `EngineLevel_Rules` returns when
  `L.net.type == 0`; `rules_apply` is only entered from network paths or when
  `L.next.type != 0`; `EngineBots_Frame` returns when `NetGame() == 0`;
  `EnginePlayers_LeaveAll`/`rules_apply(one)` only after `L.net.type != 0`;
  `EnginePlayers_Think` is selected only when `EnginePlayers_Others()` (false
  with only the local player); `EngineSecond take()` uses
  `EnginePlayers_Choose` with the same first-snapshot/lit semantics as the old
  loop; `Engine_SpawnPlayerActor` writes `-1 - 0 == -1` to spawner in SP and
  uses the same netId/name path; camera changes for player 0 are equivalent
  for the single local camera. `EngineDemo_Frame` still runs before
  `EngineNet_Before`, and demo frames return before the net hooks. The only
  unconditional single-player/recording-visible additions are new console
  commands (`host`, `connect`, `hostmap`, `bots`) and the archived `name`
  cvar added by `EngineNet_Init` (default "Player"); no gameplay/recording
  state changes. I did not find a determinism change in recordings.

## Prior-note check

`research/notes/verification/net-players.md` and `net-state.md` were absent,
so their "Resolution" statements could not be checked. The only unresolved
document reference is the Strike Force `player_leave` claim at
`docs/MULTIPLAYER.md:88`; code matches the 19999-instruction give-up, but
whether the original's script truly never ends and whether the port leaving
partial script globals is exactly equivalent could not be verified without
the packs and those missing notes.

## Resolution (2026-12-25, by the author of steps 3b to 5; not checked by a second reviewer)

Tests: `src/engine/tests/engine_net_selftest.c`, `test_review`, unless another place is named.

| # | | What was done | Test |
|---|---|---|---|
| 1 | fixed | `N->level` stays 1 while a level is loaded, so a failure clears away everything of the game (`NetClient_Load`) | a second LEVEL names the map ZZZZ: menu, no network game left, New Game starts |
| 2 | fixed | READY has 45 s from LEVEL (15 s with `--local`), then he is dropped: "The level took too long to load" | `test_host`: still there after 40 s, gone after 50 |
| 3 | fixed | `body_ok`: what the movement reads as a number must be finite and below a million, sizes 0 to 4096, angles below 1000. A body that is not so is refused, and the player is shown as the host has him until a whole one comes. Queue and suspended script of the host's lists are cleared | four bodies with NaN, infinite or huge values: each counted once, the view stays finite |
| 4 | fixed | Protocol and scripts in WELCOME are compared; the game is left if they differ | a WELCOME with another checksum |

The first version of `body_ok` also looked at members that only brushes use. In a player 0x110 counts from -4 up and is no number, so real bodies
were refused, in some matches. Found by counting refused messages in whole matches, which `engine_net_match.py` checks (`nonsense=0`).

Found while doing this:

- The player's name was written to the settings and never read again: the variable was made after they had been read
  (`EngineNet_Variables`; `test_network` in `settings_selftest.c`).
- A corrected position after a return to life counted as an error of the prediction, up to 1,900 units. It no longer does.
