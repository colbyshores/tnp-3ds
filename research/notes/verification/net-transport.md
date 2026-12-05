# Adversarial verification — net transport seam and loopback driver

- **Subject:** `src/engine/net/transport.h` (NetTransport seam, NetLoopback),
  `src/engine/net/transport.c` (loopback driver), `src/engine/net/tests/transport_test.c`,
  and the `transport_test` target in `src/engine/net/tests/Makefile`. All are an
  **uncommitted working-tree slice** (transport.c/.h untracked, Makefile modified).
- **Authority:** `research/notes/analysis/netcode.md` §4 (18-slot vtable, loopback queues,
  `clamp(protocolMax,256,1024)`) and the disclosed port decisions in the transport.h header
  comment. Retail references are the §4 table only; no Ghidra workspace was touched.
- **Verifier:** `litellm/deepseek-v4.1-flash`, reasoning variant **high** (independent model
  from the drafter; a different model buys independence, not superiority).
- **Date:** 2026-12-05
- **Scope:** read-only in the repo. Exactly one file created (this one). No vault write, no
  Ghidra mutation, no git operation. Temporary harnesses were built under `/tmp/kilo/` only.
- **Knowledge base:** Obsidian MCP was live and used (`obsidian_search_notes`,
  `obsidian_read_note`); no disk fallback. Relevant notes:
  `10-projects/take-no-prisoners/findings/phase3-slice1.md`,
  `10-projects/take-no-prisoners/findings/phase2-complete.md`,
  `30-architecture/patterns/instrument-selftest-a-deployable-adversarial-arm.md`.
  None records a prior transport/loopback implementation, so this slice is not re-deriving
  a stored solution.
- **Commands run:** `make -C src/engine/net/tests clean`, `make -C src/engine/net/tests test`,
  `make -C src/engine boundary`; plus ASan reproducers under `/tmp/kilo/`.

## Verdict

**FAIL.**

The 18-slot seam matches the §4 table in order and the port disclosures are honest, but the
loopback **receive path has a reachable memory-corruption bug**: when the read head sits at the
last two ring positions, `loop_pop` computes a payload copy width of the whole ring (`8096`) or
the ring minus one (`8095`) and `memcpy`s that many bytes into the caller's buffer, regardless of
the caller's `cap`. This is reachable on ordinary traffic — 63 round trips of a 512-byte message
place `head` at `Q-2 = 8094`, and the 64th receive overflows. ASan confirms a `WRITE of size 8096`
at `transport.c:59`. Fix required before anything builds on this driver.

## Requirement results

| # | Requirement | Result |
|---|-------------|--------|
| 1 | 18-slot order and semantics match §4 | **PASS with note** — order exact; only slot 3's signature/semantics were adapted (F3) |
| 2 | Queue logic, memory safety, wrapping, bounds | **FAIL** — `loop_pop` wrap-width bug (F1); zero-length return ambiguity (F2) |
| 3 | Test drives each slot through `t->ctx`, would catch a ctx mix-up | **PASS with note** — uses `t->ctx` throughout; an injected ctx↔transport swap segfaults the suite (F4) |
| 4 | Port disclosures (one queue, u16 framing) and no retail-framing fidelity claim | **PASS** |
| 5 | Caller-owned storage; no malloc/calloc/free/platform symbols; boundary | **PASS** |
| 6 | `make -C src/engine/net/tests test` counts | **PASS (suite green), but blind to F1** |

## 1. Slot-by-slot comparison with netcode.md §4

Struct order (`transport.h:23-41`) vs the §4 table:

| slot | header name | §4 name | role |
|-----:|-------------|---------|------|
| 0 | `init` | `Init()` | matches |
| 1 | `close` | `Close()` | matches |
| 2 | `send` | `Send(from,to,data,len,reliable)` | matches |
| 3 | `receive` | `Receive(&from,&data,&len)` | **shape differs** (F3) |
| 4 | `can_send` | `CanSend()` | matches |
| 5 | `is_connected` | `IsConnected()` | matches |
| 6 | `max_message` | `GetMaxMessageSize()` | matches (short name) |
| 7 | `timeout_ms` | `GetTimeoutMs()` | matches (short name) |
| 8 | `protocol_count` | `GetProtocolCount()` | matches (short name) |
| 9 | `open_protocol` | `OpenProtocol(index)` | matches |
| 10 | `close_protocol` | `CloseProtocol()` | matches |
| 11 | `session_name` | `GetSessionName()` | matches (short name) |
| 12 | `create_session` | `CreateSession()` | matches |
| 13 | `join_session` | `JoinSession(name)` | matches |
| 14 | `leave_session` | `LeaveSession()` | matches |
| 15 | `add_player` | `AddPlayer(event,isServer)` | matches |
| 16 | `flush_outgoing` | `FlushOutgoing()` | matches |
| 17 | `reset_players` | `ResetPlayers()` | matches |

No slot is reordered or repurposed. The only "different" names are the shortened
`max_message`/`timeout_ms`/`protocol_count`/`session_name` for the four `Get*` slots, which
preserve meaning. Slot 6 returns a constant `1024` (`lb_max`) instead of evaluating
`clamp(protocolMax,256,1024)`; with no protocol descriptor this is a fixed ceiling, consistent
with the value but not with the literal formula. Slot 7 returns `1000` (the VCR driver's value,
not the DirectPlay `clamp+50` value), which is a loopback choice, not a fidelity claim.

## Findings

### F1 — HIGH (memory corruption) — `loop_pop` computes a ring-sized payload width near the end

**Location:** `src/engine/net/transport.c:57-61` (width at `:57-58`, `memcpy` at `:59`).

```c
first = (*q->head + 2 + len <= LOOP_QUEUE_BYTES) ? len
                                               : LOOP_QUEUE_BYTES - (*q->head + 2) % LOOP_QUEUE_BYTES;
memcpy(out, q->ring + (*q->head + 2) % LOOP_QUEUE_BYTES, (size_t)first);
```

When `head == Q-2` (`8094`), the payload starts at `(head+2) % Q == 0`, and the else branch
yields `Q - 0 == 8096`. When `head == Q-1` (`8095`), the 2-byte header straddles the ring end
(byte `Q-1` then byte `0`), the payload starts at `1`, and the else branch yields
`Q - (Q+1)%Q == Q-1 == 8095`. In both cases the correct width is `min(len, Q - start)`, i.e. `len`
(≤1024). The guard only checks `len > cap`, so the copy ignores `cap` and writes ~8 KiB into the
caller's buffer. The condition also misclassifies `head == Q-1` for any `len ≤ Q-1`, which is every
legal message.

The header's own straddle handling in `loop_append` (`transport.c:31-40`) is correct
(verified); the defect is only in the pop-side width arithmetic.

**Reproduction (normal traffic, no zero-length frames):** build `transport.c` with
`-fsanitize=address`, then, through the public transport pointer:

```c
NetLoopback lb; NetTransport *t = NetLoopback_Init(&lb); void *ctx = t->ctx;
unsigned char msg[512], out[512];
memset(msg, 0x5A, sizeof msg);
for (int i = 0; i < 63; i++) {            /* head ends at 63*514 mod 8096 = 8094 = Q-2 */
    t->send(ctx, 0, 1, msg, 512, 0);
    t->receive(ctx, NULL, NULL, out, 512);
}
t->send(ctx, 0, 1, msg, 512, 0);
t->receive(ctx, NULL, NULL, out, 512);    /* <- overflows out */
```

Observed:

```
after 63 normal 512-byte round trips: head=8094 len=0
=================================================================
==ERROR: AddressSanitizer: stack-buffer-overflow ...
WRITE of size 8096 ... in memcpy
  #1 loop_pop /mnt/nas/.../src/engine/net/transport.c:59
  #2 lb_receive /mnt/nas/.../src/engine/net/transport.c:94
```

Other message sizes reach the bad head offsets too; `len=700` hits it at 2,641 round trips,
`len=100` at 3,413. A zero-length-only prefill also reproduces both `head=Q-2` and `head=Q-1`
(e.g. 4,047 zero-length sends then drain, then send one 1-byte message). The bug corrupts
callers using a buffer as large as `max_message` (the intended contract), not only tiny buffers.

**Minimal fix:** compute the start once and use it for both the width and the copy:

```c
int start = (*q->head + 2) % LOOP_QUEUE_BYTES;
first = (start + len <= LOOP_QUEUE_BYTES) ? len : LOOP_QUEUE_BYTES - start;
memcpy(out, q->ring + start, (size_t)first);
if (first < len)
    memcpy((uint8_t *)out + first, q->ring, (size_t)(len - first));
```

A regression test must force `head` to `Q-2` and `Q-1` before a receive (the current suite never
wraps; see F4).

### F2 — LOW (semantic) — zero-length frame is indistinguishable from an empty queue

**Location:** `transport.c:50-51` (empty → `0`) and `transport.c:62-64` (zero-length frame also
returns `0` after consuming 2 header bytes); `lb_send` accepts `len == 0` (`transport.c:81`).

`send` admits a zero-length payload, but `receive` returns the payload length, so a queued
zero-length frame returns `0` — the same value used for "queue empty" (and asserted as such by
`transport_test.c:48`). A caller draining with `while ((n = receive(...)) > 0)` stops after the
zero-length frame and never reads the messages behind it. Reproduced:

```
send(len=0); send("hello");
first receive -> 0   (zero-length frame consumed; queue still holds "hello")
second receive -> 5
```

The retail slot-3 contract is `0=empty, 1=message, 2=system`, which does not have this ambiguity;
the port's length-return convention introduced it. Either reject `len==0` in `send`, document
that zero-length frames are not used, or return a distinct sentinel for a consumed frame.

### F3 — LOW (seam fidelity) — slot 3 signature/semantics diverge from §4 and are undisclosed

**Location:** `transport.h:27`; header claim `transport.h:5-8` ("models the same 18 slots …
the seam shape matches the retail abstraction").

The §4 table gives `Receive(&from, &data, &len) -> {0=empty, 1=message, 2=system message}`.
The port gives `receive(ctx, int *from, int *to, void *data, int cap)` and returns `len`, `-1` on
malformed/too-small, or `0` on empty. It adds a `to` out-parameter and replaces the
length-out-pointer with a capacity-in, and it has no path that returns `2`. The header discloses
the framing and queue as port decisions but not this receive reshaping, while simultaneously
claiming the seam shape matches retail. This does not affect the loopback's in-process behaviour,
but it is an undisclosed semantic adaptation and should be stated in the header (or the receive
slot made to mirror the retail contract).

### F4 — LOW (test coverage) — the suite cannot catch F1 and leaves 7 slots unexercised

**Location:** `transport_test.c:25-74`.

- The test never wraps the ring: its largest workload is 11 × 702 = 7,722 bytes, then it drains
  and closes. `head` never reaches `Q-2`/`Q-1`, so F1 ships green.
- 7 of the 18 slots are never invoked — `init` (the test relies on `NetLoopback_Init` instead),
  `close_protocol`, `create_session`, `join_session`, `add_player`, `flush_outgoing`,
  `reset_players`. A ctx mix-up confined to those no-op slots is undetectable.
- The test does use `t->ctx` consistently (requirement 3): every call passes `ctx`, and an
  injected `t->ctx = (void *)t` (transport pointer instead of `NetLoopback`) makes the suite
  **segfault**, so a full ctx↔transport swap is caught (though by crash, not a graded failure).
  It does not assert `t->ctx == &lb` directly.

Add a wrap regression (F1 reproduction above), a zero-length case, and at least a smoke call of
every slot.

### F5 — INFO — minor robustness

- `lb_connected`, `lb_create`, `lb_leave` dereference `ctx` without the NULL check that
  `lb_init`/`lb_send`/`lb_receive` use (`transport.c:97,104,106`). Unreachable from
  `NetLoopback_Init` (ctx is always `lb`), but inconsistent.
- `lb_receive` does not reject a NULL `data` when a message is pending (it only checks `c`),
  unlike `lb_send`, which rejects NULL. A caller passing NULL crashes in `memcpy`.
- A malformed header length (`len+2 > *q->len`) returns `-1` without consuming, so the same
  message would return `-1` forever (permanent stall). Not reachable through the public API
  because the ring is private and lengths are only written by `loop_append`, but the "malformed"
  path is a stall rather than a drop.

## 3. Ring-wrap evidence (append side is correct)

Hand-built wrap tests under ASan/UBSan, through the public API, confirmed the parts of the queue
that are correct:

- **Header straddling the ring end** (tail = `Q-1`, `head=8095`, `len=0`): after a 1-byte send,
  `ring[Q-1]=0x01`, `ring[0]=0x00`, `ring[1]=payload`, `len=3` — the little-endian u16 header and
  payload wrapped exactly as intended.
- **Payload wrapping at head = `Q-3`** (`8093`): a 5-byte message with a 1-byte first fragment
  round-tripped byte-for-byte (`n=5`, contents equal). No UBSan report.
- **Legitimate draining** through `head` values below `Q-2` is correct; only `Q-2` and `Q-1`
  trigger F1.

Capacity accounting (`len+2`), the `>1024` reject, exact-fit/queue-full rejection, and the
"too-small cap must not consume" behaviour all matched the test's expectations. `int` arithmetic
is safe because `len` is checked to `[0,1024]` before `loop_append`, and a packed header length
is at most 65,535, so no `len+2` overflow is reachable through the API.

## 4. Port disclosures (PASS)

`transport.h:10-13`:

> "The framing (u16 length + bytes) and the queue size are PORT DECISIONS; the retail loopback
> driver has two 0x1fa0-byte queues and its internal framing is not pinned."

This matches netcode.md §4's "loopback driver (`0x514e98`, string `"LOOPBACK"`, … two `0x1fa0`
queues)" and the code uses one ring of `0x1fa0` bytes (`NET_LOOP_QUEUE_BYTES 8096`) with
little-endian u16 framing (`transport.c:26-35`). No claim of retail framing fidelity is made
anywhere in the header, source, test, or tracker; the only "same shape" claim is about the
18-slot struct, which is accurate except for slot 3 (F3).

## 5. Boundary (PASS)

`make -C src/engine boundary` rebuilt `net/transport.o` and printed `PAL boundary OK`.
`nm -u src/engine/net/transport.o`:

```
U memcpy
U memset
U __stack_chk_fail
```

No `malloc`/`calloc`/`realloc`/`free`, no OS/platform calls, no DirectPlay symbols. Storage is
the caller's `NetLoopback` (`ring`+`head`+`len`+`connected`), and `NetLoopback_Destroy` only
zeroes — no ownership transfer. `lb_*` entry points use only the caller-provided `ctx`.

## 6. Test run (suite green but incomplete)

`make -C src/engine/net/tests test`:

| suite | result |
|-------|--------|
| Huffman | **33 checks, 0 failures** |
| sizebuf | **27 checks, 0 failures** |
| transport | **22 checks, 0 failures** |

The transport suite passing does not clear F1: it never drains far enough to wrap the queue, and
its small-buffer test (`cap=2`) exercises the `len > cap` guard, not the width computation that
fails at `head ∈ {Q-2,Q-1}`.

## Required changes before re-verification

1. Fix `loop_pop`'s start/width computation (F1) and add a regression that forces `head` to
   `Q-2` and `Q-1` before draining.
2. Decide and document zero-length semantics (F2).
3. Disclose the slot-3 adaptation or restore the retail receive contract (F3).
4. Extend the test to invoke all 18 slots and to wrap the ring (F4).

---

# Re-verification — 2026-12-05

Scope, model, and method are unchanged: read-only review of the NetTransport seam and loopback
driver against `netcode.md` §4; the only tree write is this appended section. Reviewed model:
`litellm/deepseek-v4.1-flash`, reasoning variant **high**.

## Verdict

**PASS WITH FINDINGS** — the blocking F1 memory-corruption defect is fixed and the new test
demonstrably fails the old code. Residual items are informational only (unreachable robustness
paths and minor test-rigor nits); none blocks the seam.

## Changes observed

- F1: `loop_pop` now computes `start = (*q->head + 2) % Q`,
  `first = (start + len <= Q) ? len : Q - start`, reads the two header bytes individually, and
  rejects `len <= 0` as malformed (`transport.c:47-61`).
- F2: `lb_send` rejects `len <= 0` and the header documents why (`transport.c:81`, `transport.h:16-17`).
- F3: `transport.h:12-17` now states the C `receive` convention (payload length > 0, `0` empty,
  `-1` malformed/too-small) as a port decision and contrasts retail slot 3's `0/1/2`.
- F4: the test re-inits the driver, drives `head` to `Q-2`/`Q-1`, sends wrapping frames, and invokes
  all 18 slots (`transport_test.c:73-119`).

## (a) Does the test actually reach `head = 8094` / `8095`?

Yes. The test resets with `NetLoopback_Init` at `transport_test.c:76` and `:93` (which memsets
`head`/`len` to 0), then per profile sends and immediately drains, so `head` advances by
`len + 2` per message:

- Both profiles: 7 × (1023 + 2) = 7175.
- Wrap 1 (`:83-85`): + (917 + 2) = **8094 = Q − 2**.
- Wrap 2 (`:100-102`): + (918 + 2) = **8095 = Q − 1**.

Instrumented replay of the exact sequence printed `head=7175 → 8094` and `head=7175 → 8095`
(`/tmp/kilo/head_trace`, ASan/UBSan build). The 6-byte follow-up frame at 8095 splits its header
across `ring[8095]` / `ring[0]`, so both the header-straddle and the payload-wrap pop paths run.
Note: the check labels "head reaches Q-2/Q-1" assert the 917/918 round-trip, not `head` directly;
the offset is established by the arithmetic above and confirmed by instrumentation, not by a
direct `head` assertion.

## (b) Is the wrap `memcpy` bounded by `cap` in every path?

Yes. `loop_pop` returns `-1` before any copy when `len <= 0`, `len + 2 > *q->len`, or `len > cap`
(`transport.c:55-56`). The first fragment is `min(len, Q - start) <= len <= cap`; the second is
`len - first <= len <= cap`, so total bytes written never exceed `cap`. `loop_append` remains
bounded by the queue's remaining capacity (`len + 2 <= Q - *q->len`, `transport.c:23`).

Corroboration: a 300,000-op randomized send/receive fuzz using **exactly-`cap` heap buffers**
(including `cap == 0` and `cap > 1024`) under ASan+UBSan reported no error, kept
`0 <= head < Q` and `0 <= len <= Q` after every op, reached the full `qmax = 8096`, and drained to
`len == 0` (`/tmp/kilo/fuzz`). A cap smaller than the frame returns `-1` without writing.

## (c) Remaining queue-accounting or disclosure gap?

No material gap.

- Accounting is symmetric: append adds `len + 2`, pop subtracts `len + 2`, and the capacity test is
  `len + 2 > Q - *len`. The fuzz drove the queue to exactly 8096 bytes and drained cleanly, and the
  in-tree cap test (11 × 702 = 7722, 12th rejected) still passes.
- Disclosure: `transport.h:12-17` now covers framing, single queue, the `receive` convention, the
  retail slot-3 `0/1/2` difference, the retail two-0x1fa0-queue layout, and zero-length rejection.
  The earlier F2/F3 disclosure gap is closed.
- Residual INFO (unchanged, not introduced by this fix): `lb_connected`, `lb_create`, and
  `lb_leave` dereference `ctx` without a NULL check, and `lb_receive` does not reject NULL `data`
  when `cap >= len` (`transport.c:86-97,106,111`). Not reachable through `NetLoopback_Init`
  (`ctx` is always the caller's struct), but a defensive caller passing NULL still crashes.
- Residual INFO: a malformed/oversized header returns `-1` without consuming, so it would stall
  subsequent pops. Still unreachable because `lb_send` rejects `len <= 0` and the ring is private.
- Residual INFO (test rigor): the second wrap loop (`:95-99`) ignores send/receive return values,
  and the "head reaches" labels assert round-trips rather than `head`. Arithmetic and
  instrumentation make this benign, but a direct `head` assertion would make the regression
  self-evident.

## (d) Would the F1 fix fail the old code?

Yes. In a temp copy outside the tree (`/tmp/kilo/old/net/transport_old.c`), only the `loop_pop`
width computation was reverted to the pre-fix form; the tree was untouched. Compiling the **new**
test against that copy:

- ASan/UBSan: `stack-buffer-overflow ... WRITE of size 8096` at `loop_pop` (the `Q-2` pop).
- Plain build: `*** stack smashing detected ***: terminated`.

So the new regression genuinely distinguishes the fixed code from the old code, rather than merely
passing.

## Re-run evidence

- `make -C src/engine/net/tests test`: Huffman **33/0**, sizebuf **27/0**, transport **40/0**.
- Same `transport_test.c` rebuilt with `-fsanitize=address,undefined`: **40 checks, 0 failures**,
  clean.
- `make -C src/engine boundary`: `PAL boundary OK`.
- `nm -u src/engine/net/transport.o`: `memcpy`, `memset`, `__stack_chk_fail`; no allocation or
  platform symbols introduced.

## Finding status after re-verify

| # | Finding | Status |
|---|---------|--------|
| F1 | `loop_pop` unbounded wrap copy | **Fixed and regression-covered**; new test overflows old code |
| F2 | Zero-length frame ambiguity | **Fixed/disclosed** — send rejects `len <= 0` |
| F3 | Slot-3 return-contract difference | **Disclosed** as a port decision in `transport.h` |
| F4 | Tests did not wrap or invoke all slots | **Fixed** — reaches Q-2/Q-1, all 18 slots called |
| F5 | NULL-`ctx`/NULL-`data` robustness | Remains **INFO**, unreachable via `Init` |

No blocking changes remain. Optional follow-ups: NULL-guard the remaining slot dereferences, and
add a direct `head` assertion in the wrap tests.
