# Adversarial review of step 1 (`net-link`)

Reviewed by model: **litellm/deepseek-v4.1-flash**  
Date: **2026-12-25**

Scope: `evidence/change_link.diff` as applied in `src/`: `src/engine/net/net_link.c/.h`,
`src/pal/common/net_find.c`, `src/pal/desktop/pal_netif.c`,
`src/pal/n3ds/pal_n3ds_net.c`, `src/engine/net/tests/net_link_selftest.c`.
ENet 1.3.18 in `src/third_party/enet` is treated as unmodified/out of scope as a deliverable,
but ENet behaviour reached through this change's configuration/API use is in scope.

Method: code reading against ENet 1.3.18 sources and libctru headers/library in
`/opt/devkitpro/libctru`; ASan+UBSan desktop build of the selftest; hostile programs kept in
`/tmp/kilo/netbuild` (loopback only, all sent traffic to 127.0.0.1 except a `getsockopt` read);
devkitARM compile of `pal_n3ds_net.c`. Nothing in the workspace was modified except this file.

---

## Findings

### 1. HIGH — a 27-byte fragment datagram makes ENet allocate a 128 KiB bitmap; `maximumWaitingData` does not bound it

Files/lines: `src/engine/net/net_link.c:19,43-45` (host sets `maximumPacketSize = 1150`,
`maximumWaitingData = 64 KiB` with comment "nobody makes us keep more");
root cause in ENet 1.3.18 at `src/third_party/enet/protocol.c:695-703` (unreliable-fragment
handler has **no** `totalLength < fragmentCount` check, unlike reliable fragments at
`protocol.c:578-582`) and `src/third_party/enet/peer.c:956,978,992` (bitmap sized by
`fragmentCount`, while `totalWaitingData` only adds `packet->dataLength = totalLength`).

Concrete input: complete the ENet handshake with `data = NET_LINK_PROTOCOL (1)` (any LAN host
accepts that with no further authentication), then send raw UDP datagrams from that peer's
socket/port with a 2-byte ENet header (`peerID` = server peer index, no SENT_TIME flag) followed
by `ENET_PROTOCOL_COMMAND_SEND_UNRELIABLE_FRAGMENT`:

- `header.reliableSequenceNumber = 1` (never delivered; this is what keeps the queued command
  out of the dispatched set), `channelID = 0`
- `startSequenceNumber = 1,2,3,...` (one per datagram)
- `dataLength = 1`, `fragmentCount = 1048576` (= `ENET_PROTOCOL_MAXIMUM_FRAGMENT_COUNT`,
  accepted because the check is `>`), `fragmentNumber = 0`, `totalLength = 1`,
  `fragmentOffset = 0`, plus 1 data byte. Total 27 bytes/datagram.

Result: each datagram allocates `ENetIncomingCommand` + a 1-byte packet + **131072-byte
fragment bitmap** (`(1048576 + 31) / 32 * 4`), and increments `peer->totalWaitingData` by only
**1**. Measured with the hostile program: **400 datagrams (10.8 KB of UDP) -> 400 queued
commands in `incomingUnreliableCommands`, `totalWaitingData == 400`, process RSS +61.8 MB**
(400 × 128 KiB payload = 52.4 MB plus allocator overhead/ASan). The 64 KiB cap would only stop
after 65536 datagrams (8 GiB of bitmaps). On a 64 MB Old 3DS, a few hundred packets exhaust
memory; on desktop 8 accepted peers can repeat this. The commands stay queued indefinitely
(peer keeps the connection alive through normal ENet ping ACKs), so this is persistent memory
pressure, not a transient burst.

This is an ENet internal bug, but it is reachable solely because of how this change uses ENet
(accepts any peer announcing protocol 1, relies on `maximumWaitingData` as the bound). Since ENet
is pinned unmodified, mitigating it needs an ENet-side fix or limiting admission/allocations; the
current comment at `net_link.c:19` is false.

### 2. HIGH (3DS memory) / MEDIUM (desktop) — zero-length reliable commands bypass `maximumWaitingData` accounting

Files/lines: `src/engine/net/net_link.c:45`; ENet `src/third_party/enet/peer.c:956,992`,
`src/third_party/enet/protocol.c:446-465`.

Concrete input: accepted peer sends raw `ENET_PROTOCOL_COMMAND_SEND_RELIABLE | ACK` packets
(8 bytes each on the wire: 2-byte header + 6-byte command) on channel 0 with
`dataLength = 0` and `reliableSequenceNumber = 2,3,4,...`, while **never sending sequence 1**.
Each command is allocated an `ENetIncomingCommand` and an `ENetPacket`
(`enet_packet_create` with `dataLength == 0` returns a packet with `data = NULL`,
`dataLength = 0`) and stays in `incomingReliableCommands` because of the gap. `totalWaitingData`
is incremented by `packet->dataLength`, i.e. **0**, so the 64 KiB check never trips.

Measured: **20000 datagrams (160 KB) -> 20000 queued commands, `totalWaitingData == 0`, RSS
+6.8 MB** with ASan. ENet's reliable window accepts sequences in windows 0..6
(`ENET_PEER_FREE_RELIABLE_WINDOWS = 8`, 4096 each), so about 28671 commands per channel per
peer; with 2 channels and 8 accepted peers that is roughly 458k queued commands (tens of MB on
3DS, more with allocator overhead on desktop). Again persistent while the peer stays alive.
Even 1-byte payloads have the same problem for allocator overhead because only payload bytes are
counted, though the window limits it sooner (~57 KiB counted per peer).

### 3. MEDIUM — 12 unauthenticated CONNECTs or a few refused peers occupy all ENet peer slots; no refusal/join is possible until ENet timeout

Files/lines: `src/engine/net/net_link.c:16` (`SPARE = 4`), `:57` (`NET_LINK_PEERS + SPARE = 12`),
`:94-95` (`Drop` uses graceful `enet_peer_disconnect_later`), `:170-180` (`refuse` uses graceful
`enet_peer_disconnect`). ENet keeps a peer slot non-DISCONNECTED until the reliable DISCONNECT is
ACKed or default timeout fires (`ENET_PEER_TIMEOUT_MAXIMUM = 30000` ms,
`ENET_PEER_TIMEOUT_LIMIT = 32`); `host->duplicatePeers` is not lowered so one IP may fill all 12.

Verified two sequences:

1. **Pre-handshake flood:** 12 ENet hosts each send one CONNECT datagram to the host port and then
   never service/ACK. All 12 host peers are stuck in `ENET_PEER_STATE_ACKNOWLEDGING_CONNECT`
   (state 2). A legitimate `NetLink_Join` gets **no MET**, and after its patience timeout gets
   `NET_LINK_GONE` with reason 3 (`NET_LINK_SILENT`), not `NET_LINK_FULL`/VERSION.
2. **Refused peer that stays:** 12 clients complete the ENet handshake with
   `data = NET_LINK_PROTOCOL + 1`, then stop reading their sockets. Host `welcome()` refuses all
   12 via `enet_peer_disconnect(VERSION)`; all 12 host ENet peers remain in
   `ENET_PEER_STATE_DISCONNECTING` (state 7) because the clients never ACK the DISCONNECT.
   Only 5 such peers are needed to reduce the promised 8-player host to 7 usable places (and to
   consume all 4 SPARE slots). The attacker can re-establish each connection every ~30 s
   (or use the bogus-ACK path in ENet's `handle_acknowledge`, which still updates state before
   rejecting the ACK) for a persistent low-rate LAN DoS.
   `NetLink_Drop` has the same property for any peer that withholds the DISCONNECT ACK: its
   NetLink slot is immediately reusable, but its ENet slot stays occupied up to timeout.

Using `enet_peer_disconnect_now` for refusals (still sends the reason in the DISCONNECT datagram
but resets the local peer immediately) would avoid the refused-peer stay; a larger/duplicate-aware
admission limit would make the pre-handshake flood harder.

### 4. MEDIUM — listen socket opened with an explicit port never gets `SO_BROADCAST` on desktop; LAN announcements silently fail

File/lines: `src/pal/common/net_find.c:34-37` and error ignored at `:65`.

`PAL_NetFindOpen(port != 0, local = 0)` takes the `if (port != 0)` branch (sets only
`SO_REUSEADDR`); the `SO_BROADCAST` call is in the `else if (!local)` branch, so it only runs
when `port == 0`. `NetFind_Open(listen = 1, port = 0, local = 0)` always passes the default
`NET_FIND_PORT` (27151), hence a host's listen handle has `SO_BROADCAST == 0`. If that handle is
then used with `NetFind_Announce(f, 0, 0, ...)`, `PAL_NetFindSend` sends to
`ENET_HOST_BROADCAST` (255.255.255.255); Linux `sendmsg` returns `EACCES` without
`SO_BROADCAST`, and `PAL_NetFindSend` discards the return value. The host believes it announced;
no listener receives it.

Verified (no broadcast sent): `getsockopt(SO_BROADCAST)` on the socket from
`NetFind_Open(1, g_port+10, 0)` = **0**; on `NetFind_Open(1, 0, 0)` (default port) = **0**; on
`NetFind_Open(0, 0, 0)` = **1**. The selftest uses `local = 1` and two separate handles
(`in` listener + `out` sender), so it never exercises this. Set `SO_BROADCAST` whenever
`!local` (independent of the port).

### 5. LOW — join patience (`NET_LINK_PATIENCE`) can be bypassed by ENet ACK packets; `NetLink_Join` stays "joining" indefinitely

File/lines: `src/engine/net/net_link.c:198-201`. The `most` calculation applies `PATIENCE` to a
joining client, but the timeout condition is OR-covered by `lastReceiveTime` freshness for the
same slot. `lastReceiveTime` is updated by `enet_protocol_handle_acknowledge` (`protocol.c:913`)
on **any** ACK received, even in `ENET_PEER_STATE_CONNECTING` and even for an unknown reliable
sequence; the client accepts such a packet from the target address because before
VERIFY_CONNECT its `outgoingPeerID == ENET_PROTOCOL_MAXIMUM_PEER_ID`, so the session-ID check is
skipped (`protocol.c:1040-1052`).

Verified: `NetLink_Join(..., 127.0.0.1, port, 1)` with `j.silence = 600`, raw UDP socket bound to
the target port replying with a 10-byte packet (2-byte header `peerID = 0`, `ACK` command,
channel `0xFF`, zero sequence/sentTime) every 100 ms. After 3 seconds: **MET count 0, GONE count
0** — no SILENT despite `silence = 600`. Same works for the default 20 s because
`PATIENCE = 8000` is the `most` value while joining. A malicious host (or broken ENet responder)
can hold a client in "joining" forever; only explicit `NetLink_Close` ends it.

### 6. LOW — 3DS `PAL_NetStart` calls `acExit()` even when `acInit()` failed, corrupting libctru's AC refcount

File/lines: `src/pal/n3ds/pal_n3ds_net.c:45-47`.

`acInit()`'s return value is ignored. Disassembly of the installed libctru
(`/opt/devkitpro/libctru/lib/libctru.a`, `acInit`/`acExit`) shows: `acInit` increments a static
refcount, and on service acquisition failure decrements it back to 0 and returns an error;
`acExit` unconditionally decrements the refcount and only calls `svcCloseHandle` if the new value
is exactly 0. So on a failed `acInit`, the unconditional `acExit()` changes the refcount 0 ->
0xFFFFFFFF (no close). The next `acInit` increments -1 -> 0 and, seeing the old value was
non-zero, **returns success without opening the AC service**, so `ACU_GetWifiStatus` keeps
failing/using an invalid handle and 3DS networking can never start in that process even if the
service becomes available. Check `R_SUCCEEDED(acInit())` and only call `acExit()` after success.
(Not runtime-tested on a console; derived from libctru binary.)

### 7. LOW — `NetLink_Address` reports a peer as present while still joining, unlike `NetLink_IsThere`/`RoundTrip`

File/lines: `src/engine/net/net_link.c:250-256` uses `there()` (which ignores `l->joining`)
while `NetLink_IsThere` (`:88`) and `NetLink_RoundTrip` (`:248`) exclude a still-joining peer.
Sequence: `NetLink_Join(&l, ip, port, local)`; before any `NET_LINK_MET`, `NetLink_IsThere(&l,0)`
returns 0 but `NetLink_Address(&l,0,out)` returns 1 and fills in the target host's address. The
header says Address returns 0 when "nobody there"; caller treating an address as a connected
member would see a not-yet-met peer.

### 8. LOW (outside the listed net files, but in the same diff) — new provenance gate fails because `src/third_party/enet/LICENSE` and `SHA256SUMS` are absent

Files/lines: `tools/provenance_check.py:1375-1379` requires each `src/third_party/*` folder to
contain `LICENSE` and `SHA256SUMS`; `src/third_party/enet/` in this tree contains only `.c` files
and `include/` (verified by `ls`). `third_party()` therefore reports
`src/third_party/enet: no LICENSE or no SHA256SUMS` and the checker returns 1. The diff adds
the check but not the metadata files.

---

## Checked and found correct

- **Packet/peer lifetimes (no UAF found in net-link):** every `ENET_EVENT_TYPE_RECEIVE` packet
  is destroyed exactly once, including zero-length, oversized-for-`l->data`, and unknown-sender
  packets (`net_link.c:227-239`). Peer lookup by pointer (`number_of`) is used consistently;
  after `NetLink_Drop` clears a slot while ENet still holds the peer, late RECEIVE/DISCONNECT
  events map to -1 and are ignored. A new peer reusing that NetLink number cannot be confused
  with the old `ENetPeer` because ENet resets/frees the old peer's queued commands when it emits
  the DISCONNECT event, and reset happens before the slot can be reallocated. ENet resets are
  either followed synchronously by event dispatch or followed by clearing the slot in
  `Close`/`silent`/`Drop`. No stale event for a reused `ENetPeer` pointer was found.
- **Double close / closed links:** `NetLink_Close` is idempotent (`host == NULL`), zeroed
  structs are safe for `Next`/`Send`/`Drop`/`Flush`/`Address`/`RoundTrip`/`Totals`/`Close`;
  `NetLink_Close` flushes then resets each peer and destroys the host; all `l->peer` pointers
  point into `host->peers` (not freed until `host_destroy`), so the loop is safe. `NetLink_Drop`
  while joining resets the CONNECTING peer via ENet (`enet_peer_disconnect` falls into its
  non-connected branch) and clears the slot; no stuck state found.
- **Lengths/API guards:** `NetLink_Send` rejects `size <= 0`, `size > 1150`, non-existent,
  joining, and out-of-range peers; failed `enet_peer_send` destroys the packet. The static assert
  margin is valid: `sizeof(ENetProtocolHeader)=4`,
  `sizeof(ENetProtocolSendFragment)=24`, 1200-28=1172 >= 1150; ENet's send loop splits ACKs from
  a 1150-byte payload if the sum would exceed MTU. Receive copies only `0 < size <= 1150`.
  A hostile peer can advertise `mtu = 576` in CONNECT, in which case ENet fragments an outgoing
  1150-byte NetLink message (and for an UNSEQUENCED packet it uses reliable `SEND_FRAGMENT`;
  observed in ENet code at `peer.c:123-178`). This is not a memory-safety bug, but it means the
  comment/assert's "always fits into one datagram / sent unreliably" is peer-controlled, not
  guaranteed.
- **Other ENet fragment checks:** reliable fragments validate `totalLength < fragmentCount`,
  `fragmentLength <= maximumPacketSize`, `totalLength <= maximumPacketSize`, offset/count bounds;
  `maximumPacketSize = 1150` rejects ENet-API 20k messages before allocation; selftest's
  legitimate 1150-byte reliable/unreliable messages pass. The gaps are the unreliable-fragment
  bitmap (finding 1) and `maximumWaitingData` accounting (findings 1-2), not overread/overflow in
  the net-link receive path.
- **Peer numbers reused while old events pending:** traced ENet dispatch/reset ordering
  (`protocol.c:60-118`, `peer.c:382-435`, `host.c:178-215`); `DISCONNECT` is built from the
  peer's `eventData` before reset, reset clears dispatched/incoming commands and queue flags,
  and NetLink clears its slot before any new connect can be accepted. `NetLink_Next` handles
  unknown-peer CONNECT (refuse) and DISCONNECT (continue) without emitting wrong `MET`/`GONE`.
  Selftest's coverage weakness is noted below, not a proven wrong result.
- **Silence/time arithmetic:** `met`/`word` are unsigned 32-bit differences, safe across the
  ~49.7-day wrap; ENet uses its wrap-safe `ENET_TIME_*` macros; 3DS `clock_ms()` derives from the
  monotonic system tick (`SYSCLOCK_ARM11 / 1000`; integer truncation is ~3 ppm) and
  `enet_time_get` subtracts a base. `hurry()`'s `2 * roundTripTime` overflow cannot escape its
  `[100, 800]` clamp; its list cast is valid because `ENetOutgoingCommand.outgoingCommandList`
  is the first member. Only theoretical edge: `lastReceiveTime == 0` is also a valid timestamp
  at wrap/boot, so the `!= 0` exemption can misfire for one millisecond in ~49.7 days; not a
  practical attack.
- **Address byte order:** desktop `address_of`/`NetLink_Address`, `net_find.c` `this_machine`,
  `PAL_NetAddress`'s `sin_addr.s_addr` copy, and 3DS `to_socket`/`from_socket`
  (`htons`/`ntohs` around the port, raw network-order `s_addr`) are mutually consistent.
  3DS `gethostid()` byte order could not be confirmed at runtime without a console; libctru
  returns the raw service value, and the code stores its bytes directly.
- **Blocking calls:** desktop ENet sockets are nonblocking; `NetFind` sets `O_NONBLOCK` before
  bind; 3DS sets `O_NONBLOCK` via `fcntl` (`O_NONBLOCK = 0x4000`, matching libctru's `fcntl`
  implementation). `NetLink_Next` always calls `enet_host_service(..., 0)`, which returns before
  `enet_socket_wait` when timeout is 0; `PAL_NetFindReceive` loops at most 32 nonblocking reads.
  No blocking send/receive found.
- **3DS socket service start/stop and errno:** `memalign(0x1000, 0x100000)` satisfies
  `socInit`'s page-aligned, multiple-of-0x1000 contract; `socInit` failure frees and nulls
  `g_soc`; `PAL_NetStop` calls `socExit` before `free`; repeated start returns 1; repeated stop
  no-ops. Nonblocking `EAGAIN`/`EWOULDBLOCK` map to 0 (matching ENet unix.c and ENet's receive
  loop, which treats 0 as "no data"); other errors return -1; `-2` is used for oversized
  datagrams and `PAL_NetFindReceive` skips up to 32 of them. `pal_n3ds_net.c` compiles cleanly
  with the installed devkitARM/libctru (`-Wall -Wextra`). Runtime behaviour on a console was
  not tested. Minor caveats: `SOC_SIZE` comment says "two sockets at most", but host link +
  find listener + find sender can be three; on 3DS a datagram larger than the 4097-byte
  `g_datagram` is silently truncated by `recvfrom` (no `MSG_TRUNC`), only observable if a caller
  passes a `cap >= 4097` to `PAL_NetFindReceive`; `PAL_NetStop` does not enforce the
  "all sockets closed first" contract and ignores `socExit` return.
- **Broadcast address itself:** `ENET_HOST_BROADCAST (0xFFFFFFFF)` is the correct
  limited-broadcast value; desktop send path uses it as network-order bytes; loopback mode uses
  127.0.0.1 correctly. The defect is only the missing `SO_BROADCAST` option (finding 4).
  `PAL_NetAddress` returns the first UP non-loopback IPv4 interface; it does not exclude
  VPN/docker/point-to-point interfaces, so the shown "own address" may be the wrong interface
  on multi-homed desktop, a display/join-help issue rather than a safety bug.

---

## Judgment of the selftest: what could be broken without it noticing

The selftest itself passes: **707 checks, 0 failures** under ASan+UBSan on this machine
(`ASAN_OPTIONS=detect_leaks=0`); no ASan error. UBSan does report two existing ENet 1.3.18
left-shift-of-1-by-31 UBs at `src/third_party/enet/protocol.c:503,509` during
`test_loss` (triggered by ordinary unsequenced traffic every 32nd message; ENet is out of
scope, but it means a sanitized test run is not clean and the test suite does not build
with sanitizers).

What it cannot catch:

1. **Both memory-amplification vectors (findings 1-2)** — `test_lengths` only uses a
   well-behaved ENet stranger sending 20000-byte packets through ENet's API; ENet's own
   `maximumPacketSize` check rejects those before any bitmap is allocated. It never crafts a
   raw fragment with small `totalLength` and huge `fragmentCount`, nor zero-length reliable
   commands with a sequence gap, and it never checks RSS / ENet queue sizes /
   `totalWaitingData` for hostile input. `test_rubbish` sends random bytes without a valid
   session/peer header, so it mostly never reaches the accepted-peer command handlers.
2. **Peer-slot exhaustion (finding 3)** — `test_version` uses one stranger that runs its own
   ENet service, so it ACKs the host's DISCONNECT and frees the slot; `test_many`'s ninth
   joiner is a full `NetLink` that also processes events and ACKs. No test leaves a CONNECT
   unacked, stops a refused peer from reading, or checks that a full host can still refuse or
   accept after 4-5 refused peers. `sh.gone == 0` in `test_version` only shows the host app did
   not emit GONE, not that the ENet peer slot was reclaimed.
3. **Announcement without `local` (finding 4)** — `test_finding` only exercises `local = 1`
   (no broadcast permission needed) and always uses a separate `out = NetFind_Open(0,0,1)`
   sender; it never opens a listener with `local = 0`, never checks `SO_BROADCAST`, never tests
   announcement from a listen handle, and never tests a non-loopback address (the only checked
   address is 127.0.0.1).
4. **Joining patience bypass (finding 5)** — `test_silence`'s "nobody there" case sends no
   packets at all; it never sends ENet ACKs from the target without VERIFY_CONNECT. A change
   that removed the joining patience or made `lastReceiveTime` refresh `joining` indefinitely
   would pass.
5. **Peer-number reuse with old events pending** — `test_many` frees slot 2 by a clean
   `Close` (host sees GONE), drops slot 5 and waits until the joining side sees GONE, then the
   new peer takes slot 2 (`sh.last == 2`), not slot 5. It never forces a newcomer into the same
   number while old RECEIVE/DISCONNECT events for the dropped peer are still queued, so a
   wrong-peer attribution bug in `number_of` / event skipping could pass.
6. **Loss test direction and Drop edge cases** — only host-to-joiner loss is exercised in
   `test_loss`; joiner-to-host loss, reliable traffic from a dropped peer that refuses to ACK,
   `NetLink_Drop` on a joining peer, double `Drop`, and `NetLink_Close` while joining are not
   tested. `test_many` verifies the dropped peer gets "bye" but not that its old ENet peer
   lingered or that a new peer can reuse its number before that peer resets.
7. **API consistency** — `NetLink_Address` while joining (finding 7), `NetLink_RoundTrip` on
   closed/invalid indices, `NetFind_Next` with `cap <= 0`, `PAL_NetFindSend` direct sizes up to
   512, zero-length datagrams, and oversized (>512 / >MTU) announcements are untested.
8. **Entire 3DS backend** — `run_tests.sh` builds the desktop selftest only; `pal_n3ds_net.c` is
   not compiled or run by any test, and `pal_netif.c` has no test. The `acInit`/`acExit`
   failure path (finding 6), fcntl/errno results, `gethostid` byte order, and the
   `PAL_NetStart`/`PAL_NetStop` lifecycle could all be broken on hardware without the test
   noticing.
9. **Time wrap / silence from fresh lastReceiveTime == 0** — no test manipulates
   `enet_time_set` near a wrap, or a peer that never ACKs but only sends data (where
   `lastReceiveTime` stays stale and the host drops an actively-sending peer after `silence`).
10. **Build/sanitizer** — `run_tests.sh`'s `net-link` target compiles without
    `-fsanitize=address,undefined`, so the UBSan reports in ENet and any future ASan issue in
    this code would go unnoticed unless someone builds it manually as done here.

## Resolution (2026-12-25, added by the author of the change; tested, not reviewed again)

| | |
|---|---|
| 1, 2 | Fixed: datagrams with pieces, plain unreliable or empty messages are not shown to ENet (`not_ours`), and who has more than 1,024 messages waiting is thrown out. `test_costly`. |
| 3 | Fixed as far as it goes: who only knocks, or does not take his refusal, is gone after 4 s, and there are 8 spare places. `test_knocking`. Somebody in the same network who keeps on can still keep others out. |
| 4 | Fixed. Announcements now go to each network's own broadcast address. |
| 5, 6, 7 | Fixed. |
| 8 | Not a fault: the copy for the review lacked the two files. |

## On an Old 3DS over Wi-Fi (same day)

A PC and the console, 900 bytes one way and 60 the other 30 times a second, 5 reliable messages a second.

| | |
|---|---|
| Console hosts | 18 s: at most 1 of 539 states lost, longest gap 68 ms, round trip 38 ms; 0.15 ms a frame in the game's thread |
| Console joins | 16 s: met after 0.1 s, at most 6 of 479 inputs lost, longest gap 134 ms, round trip 75 ms; 0.22 ms a frame |
| Announcements | the console heard 16 of the PC's in 16 s. The other way is not shown: this PC's firewall lets nothing in that it did not ask for |

What the first tries showed, and is changed: with 80 % of the second core for the game the socket service took 51 s to start and
up to 3 s for a call (now 45 % while a network is in use, and a thread of its own for the calls); no "any free port"; a joiner's
socket must be bound; 255.255.255.255 did not arrive. The PC could only host because it sent to the console first: for others the
firewall needs UDP 27150 and 27151 open. Two consoles against each other: not tried.
