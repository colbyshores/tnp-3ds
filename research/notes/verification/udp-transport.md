# UDP transport audit — uncommitted PAL/NetTransport slice

- **Verifier:** `litellm/deepseek-v4.1-flash`, variant `high` (independent of the drafter).
- **Date:** 2026-12-08
- **Scope:** read-only review of the uncommitted UDP transport addition. No Ghidra, no
  workspace mutation. The only file written by this audit is this note.
- **Verdict:** **PASS WITH FINDINGS** — behaviour and the claimed measurements reproduce;
  four low-severity defects, none blocking.

## Artifacts reviewed (sha256)

| file | sha256 |
|---|---|
| `src/pal/pal.h` (modified) | `78571ac1…e8724` |
| `src/pal/desktop/pal_udp.c` (new) | `e2c05bef…158fad` |
| `src/engine/net/udp_transport.c` (new) | `877a4ad4…8fb374` |
| `src/engine/net/udp_transport.h` (new) | `5f56f77f…a5a9de` |
| `src/engine/net/tests/udp_transport_test.c` (new) | `76543002…a3909` |

Supporting (unmodified or trivially modified): `src/engine/net/transport.h` (18-slot struct),
`src/engine/net/net_live.h` (class 0/1/2 framing), `src/engine/net/tests/Makefile` (adds the
test), `src/pal/tests/selftest.c` (UDP seam smoke), `src/engine/Makefile` (`boundary`).

## Claim verification

### 1. PAL seam — PASS
- **Opaque, caller-owned storage.** `pal_udp_socket {int fd; int bound;}` and
  `pal_udp_addr {uint64_t storage[2];}` are plain value types; the PAL allocates and retains
  nothing. `pal.h:782-791`. Two endpoints coexist (proven by test part 1 and part 2).
- **16 B / alignment static asserts present.** `_Static_assert(sizeof(struct sockaddr_in) <=
  sizeof(pal_udp_addr))` and `_Static_assert(alignof(pal_udp_addr) >= alignof(struct
  sockaddr_in))` at `pal_udp.c:29-32`. `pal_udp_addr` is exactly 16 B, so the first assert is
  an exact-fit check on Linux; alignment (8) covers `sockaddr_in` (4). `pal.h` itself includes
  only `<stddef.h>`/`<stdint.h>` — no platform header leaks.
- **Non-blocking.** `PAL_UDP_Open` sets `O_NONBLOCK` (`pal_udp.c:55-57`); `Recv` maps
  `EWOULDBLOCK/EAGAIN/EINTR` to `0` (`pal_udp.c:132-134`). Confirmed by the "empty recv returns
  0" and "empty receive is 0" checks, which terminate immediately.
- **Size clamp.** `PAL_UDP_MAX_DATAGRAM` 1024; `Send` rejects `len<=0 || len>1024`
  (`pal_udp.c:107-108`), boundary 1024 accepted. Matches netcode.md §4 slot 6 / §9.2.
- **Close / error paths.** `Close` is idempotent (`fd>=0` guard, resets `fd=-1`, `bound=0`);
  post-close `Send`/`Recv` return error because `fd<0` (`pal_udp.c:93-98,105,126`). Verify:
  `recv on closed socket errors` passes.
- **Lifetime.** Storage is caller stack/heap only; `GetAddr`/`SetAddr` write into caller
  storage; no malloc, no static socket. Confirmed by inspection and by the two-endpoint test.

### 2. Driver — PASS
- **18-slot vtable, all slots wired.** `NetTransport` (`transport.h:24-46`) has exactly 18
  function pointers; `NetUdp_Init` assigns all 18 (`udp_transport.c:186-204`). Optional slots
  (`open_protocol`, `add_player`, `flush_outgoing`, protocol/name accessors) are explicit stubs.
- **Payload verbatim, no parsing.** `u_send`/`u_receive` copy bytes and never inspect the class
  byte (`udp_transport.c:62-100`). Test preserves the class-1 header
  (`{1, seq u32 LE, len u16 LE, body}`) byte-for-byte (`class-1 frame round-trips verbatim`,
  `class-1 header preserved`). Framing matches `net_live.h:12-15`.
- **`can_send == 0` / no driver retransmit.** `u_can_send` returns 0 and `send` ignores the
  `reliable` flag (`udp_transport.c:67,102-108`); no resend queue in the driver. Matches the
  claim that NetReliable takes the app-reliable path.
- **Source host:port -> player mapping.** `peer_lookup_by_addr` compares the full
  `sin_addr`+`sin_port` (`PAL_UDP_AddrEqual`, `pal_udp.c:163-168`); `peer_assign` reuses a
  registered slot or takes the first free slot; `receive` reports the mapped id as `from` and
  `local_player` as `to` (`udp_transport.c:17-39,94-98`). The test's `from/to` assertions are
  discriminating: an auto-assign regression would return `from=0` for the A->B frame and fail
  the `from==1` expectation.
- **Max 1024 / no fragmentation.** `u_max` returns `NET_UDP_MAX_MESSAGE` 1024; `send` rejects
  `len>1024` and `len<=0`, both with the test asserting the reject (`driver oversized send
  rejected`, `driver zero-length send rejected`). This mirrors the PAL clamp; no fragment path
  exists.
- **Player table.** `NET_UDP_MAX_PLAYERS` 33 (`udp_transport.h:41`), matching netcode.md §5
  (`33x33` matrix). Bounds checked in `send`, `AddPeer`, `SetLocalPlayer`.
- **Not wired.** No engine source outside `net/udp_transport.*` references `NetUdp_*`; the
  object is compiled into `tnp_engine` by the `*/*.c` wildcard but never called. Confirmed by
  `grep` and by `nm` (symbols defined, no call site).

### 3. Tests — PASS (one low-severity caveat)
- **Coverage matches the claim** (raw/class-0/class-1/order/short/oversized/empty/close) and the
  receive-side `from/to` mapping is checked in both directions.
- **Clean skip.** A probe `PAL_UDP_Open` at `udp_transport_test.c:89-93` prints `SKIP` and
  returns 0 if sockets are denied; part 2 additionally degrades to a reported partial count.
- **No fd/port leaks.** All four sockets are closed (`PAL_UDP_Close` x2, vtable `close`,
  `NetUdp_Destroy` x2); ASan `detect_leaks=1` reports no leaks.
- **Measured:** `udp_transport: 57 checks, 0 failures`. Reproduced.

### 4. Boundary — PASS
- `net/udp_transport.c` includes only `"net/udp_transport.h"` and `<string.h>`; it names only
  `PAL_UDP_*` + libc `memset/memcpy`. `pal.h`/`transport.h` include no platform headers. So no
  `<sys/socket.h>`/`<netinet/in.h>` reaches the engine core.
- `make boundary` prints `PAL boundary OK`; `net/udp_transport.o` undefined symbols are only
  `PAL_UDP_*`, `memset`, `__stack_chk_fail` (all allow-listed).

### 5. Builds/runs executed (all green)
| command | result |
|---|---|
| `src/engine/net/tests && ./udp_transport_test` | `57 checks, 0 failures`, exit 0 |
| `-fsanitize=address,undefined` rebuild of the same test | exit 0, no ASan/UBSan/leak report |
| `src/pal && make check` (PAL selftest incl. UDP seam) | `PAL link OK`, `udp seam … OK`, exit 0 |
| `src/engine && make boundary` | `PAL boundary OK`, exit 0 |
| `src/engine && make run` (`--frames 3`, headless) | 3 frames, clean shutdown, exit 0 |
| `src/engine/net/tests && make test` (full net suite) | all pass, ends `57 checks, 0 failures` |

## Findings (all low severity; none block)

- **F1 — `O_NONBLOCK` failure is silently swallowed.** `PAL_UDP_Open` ignores the return of
  `fcntl(F_GETFL)`/`fcntl(F_SETFL)` and still returns `PAL_OK` (`pal_udp.c:55-59`). If either
  call fails the socket can remain blocking while `pal.h` promises non-blocking, which would let
  a single-threaded frame loop stall in `recvfrom`. Fail closed (return `PAL_ERROR`) or assert.
- **F2 — Receive-side truncation is undetected / violates the vtable contract.** `PAL_UDP_Recv`
  uses `recvfrom` without `MSG_TRUNC` (`pal_udp.c:129-138`); a datagram larger than `cap` is
  truncated by the kernel and returned as a shorter positive length. `u_receive` then treats it
  as a valid frame, whereas `transport.h:13-14` documents `-1` for a too-small buffer. `cap` is
  caller-supplied and not clamped to `PAL_UDP_MAX_DATAGRAM` in `u_receive`. A non-compliant peer
  (>1024 B) is therefore silently truncated, not rejected. Recommend `recvmsg`+`MSG_TRUNC` (or
  reject when the returned length equals `cap`) and clamp/handle `cap < MAX` explicitly. Test
  only exercises oversized *send*, not oversized receive.
- **F3 — Tautological test check.** `PAL_UDP_Send(...) >= 0 || 1` at `udp_transport_test.c:151`
  is always true, so "send to closed peer does not hang" cannot fail and does not contribute
  discriminating signal (the 57 count is 56 meaningful + 1 tautology). Replace with a real
  assertion (e.g. succeeds or returns `PAL_ERROR`, and a following receive stays empty).
- **F4 — `PAL_UDP_Bind` reports success without the real port on `getsockname` failure.**
  `pal_udp.c:78-86` returns `PAL_OK` with `bound` left 0 and `*outPort = port` (which is `0`
  for an ephemeral bind) when `getsockname` fails, contradicting the doc that `*outPort`
  receives the actual port on success. Treat `getsockname` failure as `PAL_ERROR`, or at least
  do not report a bogus port. Very unlikely path.

Non-blocking observations, not defects: `timeout_ms` returns a constant 1000 rather than the
retail `clamp(cvar,10,5000)+50` (an undisclosed placeholder for a stub slot); the `bound` field
is written but never read; auto-assignment maps an unseen source to the first *free* slot index
(so its player id depends on prior registrations) — all consistent with the disclosed
port-to-player decision in `udp_transport.h`.

## Conclusion
The implementation matches every functional claim in the request, and all reported measurements
(57/0, ASan/UBSan clean, PAL/net/engine/boundary/headless green, not wired) reproduce exactly.
The four findings are defensive-robustness and test-quality issues (blocking fallback on
`fcntl` failure, silent receive truncation, one tautological assertion, a `bind` port edge
case); none changes observed behaviour on a healthy Linux loopback. **PASS WITH FINDINGS.**

---

# Re-audit — F1–F4 after fixes

- **Verifier:** `litellm/deepseek-v4.1-flash`, variant `high` (same independent verifier).
- **Date:** 2026-12-08
- **Scope:** read-only re-check of the four findings against the patched sources; only this note
  appended. No Ghidra, no source edits.
- **Verdict:** **PASS** — all four findings resolved; oversized datagrams are dropped,
  non-blocking is now enforced, and the tests discriminate. One residual (informational) test
  gap noted below.

## Patched hashes

| file | sha256 |
|---|---|
| `src/pal/desktop/pal_udp.c` | `c4e75333…90c961` |
| `src/engine/net/udp_transport.c` | `e925bb41…f7283a` |
| `src/engine/net/tests/udp_transport_test.c` | `f8df715d…d21c35` |

## Finding-by-finding

- **F1 — RESOLVED.** `PAL_UDP_Open` now checks both `fcntl` calls: `if (flags < 0 ||
  fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) { close(fd); return PAL_ERROR; }`
  (`pal_udp.c:55-59`). The non-blocking contract is enforced or the open fails closed; no fd is
  leaked on the failure path.
- **F2 — RESOLVED (and empirically verified).** `PAL_UDP_Recv` now passes `MSG_TRUNC` and
  returns `-1` when the reported datagram length exceeds `cap`, dropping the datagram instead of
  returning a truncated positive length (`pal_udp.c:128-136`). The driver clamps
  `cap > PAL_UDP_MAX_DATAGRAM` down to 1024 before calling the seam (`udp_transport.c:89-90`).
  Scratch verification (100-byte datagram into `cap=16`): `PAL_UDP_Recv → -1`, and a following
  `cap=256` receive returned the *fresh* 100-byte send, proving the oversized datagram was
  consumed/dropped rather than left queued or delivered truncated.
- **F3 — RESOLVED.** The tautological `PAL_UDP_Send(...) >= 0 || 1` assertion is gone; the
  closed-peer send is now a non-asserted `(void)PAL_UDP_Send(...)` with a "must not hang"
  comment (`udp_transport_test.c:151`). No `||1`-style always-true check remains; the suite
  drops from 57 to **56 real checks**, matching the removal of exactly one tautology.
- **F4 — RESOLVED.** `PAL_UDP_Bind` now returns `PAL_ERROR` when `getsockname` fails and only
  sets `bound`/`*outPort` on success (`pal_udp.c:80-85`). `NetUdp_Init` closes the socket on that
  failure, so no fd leak. (Informational: a *direct* PAL caller that ignores the `Bind` error
  must still `Close` the successfully-bound fd itself; the driver does the right thing.)

## Non-blocking contract & tests — confirmed
- `O_NONBLOCK` is mandatory at open (F1 fix), and `Recv` still maps `EWOULDBLOCK/EAGAIN/EINTR`
  to `0`; the "empty recv returns 0 (no block)" and "driver empty receive is 0" checks pass
  without delay.
- Tests remain discriminating: `from/to` mapping, class-0/class-1 verbatim round-trips, ordering,
  short/exact-length, oversized-send rejection, empty, and close-after-failure all assert real
  values. Residual (low, informational): the suite still exercises oversized datagrams only via
  *send* rejection; the new receive-side drop (`n > cap → -1`) is not asserted in
  `udp_transport_test.c` and was confirmed here only by a scratch probe. Adding a small
  "send >cap datagram, expect -1 then empty" case would lock it in.

## Re-run results (all green)
| command | result |
|---|---|
| `udp_transport_test` | `56 checks, 0 failures`, exit 0 |
| ASan+UBSan rebuild/run (`detect_leaks=1`) | exit 0, no report |
| `src/pal && make check` | `udp seam … OK`, `PAL link OK`, exit 0 |
| `src/engine/net/tests && make test` | all pass, ends `56 checks, 0 failures` |
| `src/engine && make boundary` | `PAL boundary OK`, exit 0 |
| `src/engine && make run` (headless, 3 frames) | clean shutdown, exit 0 |

Boundary unchanged: `net/udp_transport.o` still references only `PAL_UDP_*`, `memset`,
`__stack_chk_fail`; no `<sys/socket.h>`/`<netinet/in.h>`/`MSG_TRUNC` in `engine/net`. The
tautological check is gone; the 57→56 delta is exactly that one removed assertion.

**Re-audit verdict: PASS.** F1–F4 resolved, oversized receive is dropped, the non-blocking
contract is enforced, and the suite still discriminates. Only remaining item is the optional
receive-side-oversize test noted above.
