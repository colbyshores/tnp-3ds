# Adversarial verification: net_state / net_message (step 3)

Reviewed by: `litellm/deepseek-v4.1-flash` (model that actually performed the review)
Date: 2026-12-25
Subject: `evidence/change_state.diff` as applied in `src/engine/net/net_state.c/.h`,
`src/engine/net/net_message.c/.h`, `src/engine/net/tests/net_state_selftest.c`.
Method: full read of the four source files and the selftest, plus a standalone harness
compiled against the files with `cc -O1 -g -fsanitize=address,undefined` (no network, no
knowledge-base tools, nothing in `src/` modified; harness lives in `/tmp/kilo/nettest/`).
Packs/recordings were not available, so the demo/level parts of the selftest were not run;
the "made for it", malformed-input and hostile-input paths were exercised directly.

## Findings

| # | Severity | Location | Finding |
|---|---|---|---|
| 1 | High | `net_state.c:417-418` (with `421-428`) | Unsorted candidate path starves actors permanently when `n <= 142` and records are larger than ~8 bytes |
| 2 | Medium | `net_state.c:630-631` (with `358`, `370`) | 2-bit life and jump counters wrap after 4 unseen cycles/jumps; client interpolates across a rebirth/teleport (steps=0) |
| 3 | Medium | `net_state.c:715` (with `659-684`, `750-751`) | An accepted reordered/old ("behind") datagram feeds `hear_clock`; >3 s old resets the clock base and `shown` jumps backwards |
| 4 | Medium/Low | `net_state.c:705-709` | After a gap of >= 32768 datagrams (about 9 min at 60/s) every datagram is rejected until the number gap reaches 65536; no resync |
| 5 | Low/Medium | `net_state.c:393-395` (with `421-428`) | Nearest-first wait bonus caps at 40,000 units, less than the 65,534-unit maximum map distance, so a far actor can still starve behind budget-filling near actors |
| 6 | Low | `net_state.c:338`, `414`, `699`, `711` | Host 32-bit time wrap breaks `time != 0` and `newest > confirmed`; actors are then never resent. Requires ~49.7 days in one level |
| 7 | Low | `net_state.c:526`, `703` | 8-bit epoch has no wrap/generation protection: after 256 level changes a replayed old-epoch datagram/INPUT has the same epoch and can be accepted |
| 8 | Low | `net_message.c:137` (`sizebuf.c:112-117`) | `NetMsg_WriteEvents` with `bytes == NULL` returns 6 (success header) instead of 0 and emits a message the reader rejects |
| 9 | Low (needs caller check) | `net_message.c:53`, `41-57` | LEVEL map name path validator rejects `.`, so an extension-bearing map name (e.g. `COMPANY.VBM`) can never be carried by LEVEL |

### 1. Permanent starvation in the unsorted path (High)

`NetStateHost_Begin` builds `p->order` in slot order and returns early without sorting when
`n * 8 <= NET_STATE_BYTES - HEAD` (`n <= 142`). The comment assumes ~14 bytes per record,
but a live record is 2-byte head + 1-2 group bytes (+3 timed) + up to 61 group bytes, max 68
by my count (the writer's `RECORD_MAX` is 72). When the candidates fit the *guess* but not
the *actual bytes*, the first slots in ascending order fill both datagrams every frame.
Those slots remain candidates every frame because they change again, so higher slots are
never written, never confirmed, and stay wrong forever. "Whoever waits moves up" is skipped
precisely because of the early return.

Reproduced (`/tmp/kilo/nettest/starve.c`): 140 slots all in use, each frame every actor
changes position/yaw and its five params (record 38 bytes, even without fresh), `near=0`,
deliver both datagrams and confirm client `newest/bits` each frame:

```
N=63  big=1: never_delivered=1  (slot 62)          host_behind=1
N=140 big=1: never_delivered=78 (slots 62..139)    host_behind=78   after 300 frames
N=142 big=1: never_delivered=80                    host_behind=80
N=143 big=1: never_delivered=0                     (sorted path: waits work)
N=140 big=0: never_delivered=0                     (records ~14 bytes fit)
```

Input/sequence: at least 63 continuously changing actors with 38-byte records (or 34 with
fully-fresh 68-byte records), none ever confirmed for the high slots. Result: those actors
are permanently invisible/stale on the client. Evicting one near actor does not help; any
always-changed lower-slot set larger than one frame's byte capacity starves the rest.

### 2. Life/jump counter wrap defeats "steps, not glide" (Medium)

`serial` is 4 bits: bits 0-1 jump counter (`370`), bits 2-3 life counter (`358`). In
`use()` the client decides "this is another actor / a jump" from those bits only
(`630-631`). Four unseen rebirths add 4 four times, returning the life bits to their
previous value; four unseen `F_JUMPED` flags do the same to the jump bits. A FRESH record
after the wrap then has the *same* serial as the client's old actor, and `other`/`steps`
are false. `was->until` still holds the old state's time (no intermediate states arrived),
so `show()` interpolates smoothly between the dead actor's position and the new actor's
position (or across the teleport) instead of stepping.

Reproduced (`/tmp/kilo/nettest/audit.c`):
- Life wrap: actor model 7 at x=0 delivered at t=33 (serial=4). Then 4 cycles of death
  frame + `NetStateHost_Born` birth with positions 200/400/600/800 (model 7..10), no
  datagrams delivered; final birth delivered as FRESH (datagram 30 bytes). Client:
  `serial=4`, `steps=0`, next state x=800, previous x=0, times 33..297; forcing `shown=165`
  and calling `NetStateClient_Show` draws **x=400.00** (exact midpoint). Expected: step
  (x=0 or 800), never in between. Note the record is FRESH, so `other` should include
  `r.fresh`; this is a concrete fix independent of serial width.
- Jump wrap: actor at x=0 delivered, then 4 teleports with `0x08000000` to x=100,200,300,400
  with no delivery; final record (27 bytes) has `cserial == hostserial == 4`, `steps=0`;
  `shown=99` draws **x=200.00** between old x=0 and new x=400.
- Fewer than 4 cycles/jumps behave correctly (single rebirth/teleport has life/jump bit
  change -> `steps=1`), as `test_steps` also checks.

The state values themselves converge after the interpolation window; the defect is drawing
and/or clock-level wrong motion, worse when the silent gap is long. `sound()`'s life check
(`603`) is also bypassed for FRESH and cannot distinguish a 4-cycle wrap for non-fresh
records, though `steps` is the visible problem.

### 3. Reordered old datagram resets the client clock backwards (Medium)

`NetStateClient_Read` accepts `ahead < 0` datagrams with `time <= c->time` (`711`) and then
calls `hear_clock(c, time, own)` (`715`) for them. `hear_clock` treats an old timestamp as
"the host's clock was set" whenever `late` is outside [-1000,3000] ms (`672`): with
`offset=0`, an old datagram whose `time` is more than 3000 ms behind its expected value
gives `off <= -3000` and `late = -off*16 >= 48000`, so it runs `base = time - own; offset=0`.
`NetStateClient_Clock` then takes its reset branch (`750`) and sets `now = want`, which can
be *earlier* than the current `shown`. A zero-actor datagram (the host itself sends a
header-only first datagram every idle frame) is accepted by `sound()` (empty loop -> true),
so no malformed content is needed.

Reproduced (`/tmp/kilo/nettest/misc.c`): client epoch 5, own=100000; receives datagram
number 5, time=10000 (no actors) -> `shown=9940`. Then receives datagram number 4 (ahead=-1,
valid behind), time=6500 (3.5 s old, as if delayed/reordered; or crafted by a hostile host)
-> accepted, `shown=6440`: **the drawn time moves backwards 3500 ms in one frame**. The
selftest only checks `shown` monotonicity on benign traffic; a 3 s-plus reorder or a
hostile host hits this. (Even a 1 s-old behind datagram distorts `vary`/`offset` heavily;
see the 16ths calculation: `off=-1000` makes `late=16000`, `vary` jumps from 160 to 4120.)

### 4. 16-bit datagram number gap and recovery (Medium/Low)

`ahead` is computed as `int16_t(number - newest)` (`705`). Once a client has missed
32768 consecutive datagrams, every later number is interpreted as "behind" (`ahead in
[-32768,-1]`). For `ahead in [-32,-1]`, the time is newer than `c->time` so the monotonic
check (`711`) refuses it; for `ahead < -32`, the duplicate/late check (`706`) refuses it.
It cannot recover until the modulo-65536 difference becomes positive again, i.e. after
65536 numbers total.

Reproduced (`/tmp/kilo/nettest/audit.c`): after datagram number 1, time=100: numbers
#32769..#65535 (gaps 32768..65534) rejected (late/refused), #0..#1 (gap 65535..65536)
refused because time increased, #2 (gap 65537) accepted. In the game that is 32768
datagrams at 30-60/s = ~9-18 minutes of an outage (or a client frozen for that long) with
zeros on screen and no resync; the selftest's longest tunnel is 4 s (`test_come_and_go`),
so this is not covered. A resync rule or a wider/handshake-based number would be needed
if such outages matter; if not, document the limit.

### 5. Nearest-first wait bonus is smaller than the coordinate space (Low/Medium)

`rank_of` gives at most `10000 ms * 4 = 40000` units of priority for waiting
(`393-395`), added to `far` in world units. `NET_STATE_UNIT` positions range to +-32767
units (`whole(..., -(1<<19), (1<<19)-1)`), so maximum manhattan distance between two
actors is 4*32767 = 131068/16? In stored 16ths: dx,dy in +-524288, `far = (|dx|+|dy|)/16`
up to 65534 units. An actor at (32767,32767) with `near` at (0,0) has `far=65534`; a
continuously-changing near actor at (0,0) that has been sent recently has
`rank ~ 0 + 40000 - (frame_ms*4)` ~ 39868. Even at maximum wait the far actor's rank term
is `65534 + 40000 - 40000 = 65534 > 39868`, so it never moves ahead while near actors
saturate the byte budget. The same holds in the sorted path only when enough always-
changed closer actors fill both datagrams (as low as 62 actors with 38-byte records, or
400 with small records). `test_crowd` places actors within ~4800 units of `near`, so
the 40000 bonus dominates and the test passes. Severity depends on real map extents; the
arithmetic flaw is real at the declared coordinate limit.

### 6. Host time wrap (Low, theoretical)

`h->time = ms > h->time ? ms : h->time + 1` (`338`). After `h->time == 0xffffffff` and a
small `ms`, `h->time + 1` wraps to **0**, violating "times ... never 0": the next datagram
has `time=0` and the client rejects it (`699`: `time == 0u`). Independently, `confirmed[]`
and `newest[]` comparisons (`414`, `543`, and client `711`, `618`, `628`, `633`) are plain
unsigned `>`/`<` with no serial-number arithmetic. When time wraps, a slot with
`confirmed` from before the wrap (large) and a new small `newest` is never a candidate
(`newest > confirmed` false), so the client keeps the old actor forever. Requires
2^32 ms (~49.7 days) in one level; level-start reset makes this unlikely in practice, but
it is the failure mode if the level clock is allowed to wrap.

### 7. 8-bit epoch wrap (Low)

`epoch` is a single byte (`NetStateHost.epoch`, `NetStateClient.epoch`). `NetStateHost_Level`
just stores it; the client accepts any datagram whose epoch matches (`703`) and the host
accepts confirmations whose epoch matches (`526`). After 256 level changes an old captured
datagram/INPUT has the same epoch. A replayed old state datagram can be accepted as the
first datagram of the new level (`heard==0` sets `ahead=1` unconditionally at `705`), and
its `time` then becomes `c->time`, refusing current-level datagrams with smaller time
until the host catches up; a replayed old INPUT can confirm similarly-numbered open
datagrams in the new epoch (only that client's own `confirmed`/`trip` are touched). No
memory or cross-client issue; the epoch should be checked against a known level id or
generation, or the reconnection path should reject `heard==0` unsolicited states until
the LEVEL/READY exchange.

### 8. `NetMsg_WriteEvents` with NULL payload (Low)

`NetMsg_WriteEvents` calls `Msg_WriteBuf(&b, m->bytes, m->size)` (`net_message.c:137`).
`Msg_WriteBuf` returns silently on `data == NULL` without setting `overflow`
(`sizebuf.c:115`), so `done(&b)` returns 6 (the header) instead of 0. Reader rejects the
6-byte message (`m->size == 0` -> `152`). The header contract says writers return 0 when
they cannot send. Reproduced: `NetMsgEvents{epoch=5,time=1000,size=10,bytes=NULL}` ->
`NetMsg_WriteEvents` returns 6. Not reachable from network input; caller-caused only.

### 9. LEVEL map name charset rejects `.` (Low, needs caller confirmation)

`text(..., path=1)` (`net_message.c:53`) permits only `A-Z a-z 0-9 _`. A map name such as
`COMPANY.VBM` (as used in the selftest's own engine invocation, `net_state_selftest.c:326`)
cannot pass `NetMsg_ReadLevel`; the writer happily sends it and the reader rejects it. If
the caller strips extensions before building `NetMsgLevel.name`, this is fine; if not,
every LEVEL for an extension-bearing name will be refused. The selftest only round-trips
`"KAW3"` and checks `"..\\X"` is rejected, so it would not notice.

## Judged correct (checked, no finding)

- **Read bounds / malformed input.** `In`/`r8/r16/r32` guard every byte; `sound()` parses
  the whole datagram before anything is used, rejects duplicate slots, slots >=512,
  `GONE` with FRESH/TIMED, unknown group bits, and `G_PARAM` `which >= 32` and
  exponent-all-ones floats (inf/NaN). `NetStateClient_Read` rejects `size > 1150`,
  `time == 0`, and short headers. Cut-prefix test (0..len) matches the selftest's
  `cuts == 41` reasoning (header-only and each actor boundary accepted). A 300,000-iteration
  mutation fuzz (client read/clock/show) and 500,000-iteration message-reader fuzz under
  ASan+UBSan produced no overread, shift, overflow or sanitizer report. `NetMsg_ReadLevel`
  etc. reject trailing bytes via `all_read`.
- **Group encodings / max record.** All group encodings read back symmetrically (XY
  20+20 bits, Z 20 bits, angles 16-bit, PARAM bitmask + floats, link/effect). Max live
  record is 68 bytes <= `RECORD_MAX` 72, so `write_actor` never truncates a record; the
  datagram stays <= 1150; `NET_STATE_NAMED` caps 200 records per datagram.
- **Confirmation integrity.** `confirm()`/`lost()` look up `sent[number % 64]` and require
  `open && s->number == number`; `peer_clear` (called by Level/Join) clears `open` for all
  ring entries, so old-epoch, never-sent, overwritten-ring and duplicate confirmations do
  nothing. `confirmed[]` only grows; the time used is `s->time` (host frame time), never a
  value from the packet; `ms` used for `trip` is the host's argument. Confirmed datagrams
  for a slot carry a superset of changes since the previously confirmed time (per-group
  change timestamps are compared against `has`), so "a confirmation for a datagram that
  did not carry all" does not occur in this code. A hostile client's invented bits can
  only advance its own `confirmed`/`trip`; all per-peer state (`order`, `given`,
  `confirmed`, `sent`) is per peer, `client` is range-checked by `peer_of`, and the only
  shared statics (`g_empty`, `rank`) are read-only or recomputed inside one call; I found
  no path by which a hostile client harms another client's stream.
- **Two datagrams of one frame, reordering.** Both share `s->time`; the client accepts
  equal-time datagrams in either number order (`ahead < 0 && time > c->time` allows
  equality), `told[slot]` prevents an older state overwriting a newer one per actor, and
  `sound()` is run before use. Confirmed/`lost()` resend logic correctly resets `given`
  only for slots whose latest send time matches the lost datagram.
- **Death/birth while silent (< 4 cycles).** Birth sets `born=time`, `serial += 4`, all
  group changes at that time; `write_actor` sends FRESH while `confirmed < born`, which
  resets the client to `g_empty` + all groups; `other` sees the life-bit difference and
  sets `steps`. Verified in normal case by the selftest's same-frame reuse and by reasoning;
  only the 4-cycle wrap fails (#2).
- **Arithmetic / UB.** `whole()` maps NaN to 0, clamps +/-inf and huge values before any
  integer cast, and its bounds keep casts in `int32`. `read_groups` rejects NaN/inf
  params; `between()` differences are bounded (positions <= 1,048,574; t <= 101 during the
  100 ms onward extrapolation, so |d| <= ~106M, no int32 overflow); `use()` maintains
  `p->until < n->time` (sets `was->until = now.time - 1` if needed) and `show()` checks
  `went > 0`, so no divide-by-zero or negative cast. Angle interpolation uses signed
  16-bit delta (shortest way); `test_steps` catches the long-way bug. Clock arithmetic is
  64-bit where it can grow, `went` is clamped and `step` clamped to `went/10`; no shift
  UB (`-ahead-1` bounded by the `ahead < -32` check; `1u << (ahead-1)` for ahead<=32).
  Host `rank_of` difference/sum/distance stay within uint32 after taking abs of int32
  deltas (max 1,048,574, not INT_MIN).
- **Memory / alignment / stack.** Measured `sizeof`: host 317,132 B, client 237,628 B,
  peer 31,256 B, `NetStateKept` 76 B; within the selftest's 1.5 MB / 300 KB limits (client
  is close to the 300 KB check, ~238 KB). Wire parsing uses byte loads + `memcpy` for
  float bits; no unaligned struct access; Entity accessors use `memcpy`. Largest stack
  locals are the 444-byte `Entity` in `know_empty` and `sound`'s 64-byte `seen` +
  `NetActor`; no large local arrays (`rank` is static). No dynamic allocation.
- **`net_message.c` readers.** Bounds, `underread`/`poisoned`, `all_read`, text length/cap
  and path/name character checks, rules/command counts, team/client ranges, protocol fields
  all checked; malformed-input fuzz was clean. Writer validation is caller-side by design
  (e.g. `WriteInput` writes `ms=0`, which `ReadInput` rejects as `ms==0`; `WriteLevel`
  writes a path the reader rejects) — noted as a test/symmetry gap rather than a security
  bug, except #8 which returns a nonzero length for a NULL payload.
- **`NetStateClient_Show` pool contract.** Slots with `count == 0` (never heard of) are
  not written at all, despite the header sentence "empty slots get Defaults"; heard-gone
  and settled slots do get Defaults / are left standing. The header says the pool "holds
  nothing else", and the selftest pre-fills every slot with Defaults, so this is a caller
  obligation; if the pool is reused from a previous level/local game without resetting,
  stale actors remain.

## The test: what could be broken without it noticing

`net_state_selftest.c` is broad on benign game traffic (recordings/levels would exercise
loss, reorder within 10-25 ms jitter, 4 s tunnel, 400-actor crowd, angle seam, single
rebirth/jump, malformed fuzz) but has concrete holes matching the findings:

1. **Starvation boundary untested.** `test_crowd` uses 400 actors (>142), which takes the
   sorted path, and its records are ~16 bytes; it never runs 63..142 candidates with
   >8-byte records. Changing the `n * 8` heuristic (or deleting the sort's effect for
   `n <= 142`) passes every check while slots 62..139 are never delivered. Rank-distance
   >40,000 units is also untested (crowd spans 4,800).
2. **Counter wraps untested.** `test_steps` does exactly one same-frame rebirth and one
   jump; it would not catch a 4-bit life/jump counter wrap that turns `steps` off. Add
   4 silent rebirths and 4 silent `F_JUMPED` teleports and assert the drawn position is
   never strictly between old/new.
3. **No hostile/old datagram clock test.** Monotonic `shown` is asserted only in
   `game_frame` on benign traffic; the fuzz at `test_rubbish` calls `Clock` but never
   asserts monotonicity. A reordered >3 s behind datagram making `shown` jump backwards
   (finding #3) passes today. Also no test sends an old behind datagram at all (synthetic).
4. **Confirm semantics only fuzzed for crash.** `test_rubbish` calls `NetStateHost_Confirm`
   with random client/epoch/have/bits and asserts nothing about `confirmed[]`; it would not
   notice removing the epoch check, the `s->number == number` check, the `open` check, or
   `lost()`'s resend adjustment. The tests never directly check that confirming a subset
   of a datagram or an invented future/old number leaves other clients/state unchanged.
5. **`sound()` rejection gaps untested.** The only rejection check is `good[30]` without
   a prior state (unknown slot); there is no test that a non-fresh delta with a mismatched
   2-bit life (or a slot known only as GONE) is refused, nor that a duplicate slot in one
   datagram is refused. Deleting line 603's life check would likely still pass all checks
   (`taken` bound is loose: 1000..200000, finite check sampled only every 1000th iteration).
6. **Number/time/epoch wrap untested.** Client `own` is started at 4e9 to wrap the local
   clock, but host time starts at 0 and runs a few thousands ms; no 16-bit number gap
   >32 (test tunnel is 4 s, roughly 240 datagrams), no 256-level epoch cycle, no 32-bit
   host time wrap. Finding #4 and #7 are invisible to the test.
7. **Message writer/reader asymmetry.** `ROUND` checks round-trip for valid values and
   rejects truncations/type flips; it does not test `WriteEvents` with `bytes == NULL`
   (or other writer-invalid caller states), and only tests `..\X` and newline for map/name.
   It does not test extension-bearing map names (`COMPANY.VBM`).

## Reproduce

Harness files (not in the workspace): `/tmp/kilo/nettest/audit.c` (life/jump wrap,
number gap, fuzz), `starve.c` (starvation), `misc.c` (clock reset, NULL WriteEvents,
WriteInput ms=0). Build line used:

```
cc -O1 -g -fsanitize=address,undefined -Isrc/engine -Isrc/engine/zone -Isrc/engine/map \
  -o /tmp/kilo/nettest/audit /tmp/kilo/nettest/audit.c \
  src/engine/net/net_state.c src/engine/net/net_message.c \
  src/engine/net/entity_delta.c src/engine/net/sizebuf.c -lm
```

(`Entity_roleChanges` is defined in the harness, as `entity.c` was not linked.) No
sanitizer diagnostics occurred in any run; all findings above are logic/behaviour findings.

## Resolution (2026-12-25, by the author of steps 3b and 4; not checked by a second reviewer)

Tests: `test_review` in `src/engine/net/tests/net_state_selftest.c`.

| # | | What was done | Test |
|---|---|---|---|
| 1 | fixed | Candidates are left unsorted only when all fit at the longest record (72 bytes) | 141 actors with long records, all changing: none starves |
| 2 | fixed | After 500 ms without a confirmation an actor born again or moved by a jump is marked as jumped, whatever the 2-bit counters say | four births and four jumps while nothing arrives: never drawn between |
| 3 | fixed | A datagram overtaken by a newer one no longer feeds the clock, and the drawn time never goes back | a datagram four seconds old after its successor |
| 4 | documented | `net_state.h`, LIMITS: the link gives a silent peer up long before | - |
| 5 | fixed | The bonus for waiting grows for up to 30 s (4 a millisecond, 32 after the first second), more than the map is wide | the 141st actor at the far end is never older than 5 s |
| 6 | documented | LIMITS: 49 days in one level | - |
| 7 | documented | LIMITS: 255 levels | - |
| 8 | fixed | NULL bytes with a length: nothing is written, 0 | `net_state_selftest.c` |
| 9 | no fault here | The host sends the bare map name (`KAW3`), never one with `.VBM` | every match of `engine_net_match.py` |
