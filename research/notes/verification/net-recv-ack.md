# Net receive-side reliable + class-2 ack — adversarial audit

- Verifier model: `litellm/deepseek-v4.1-flash` (`variant: high`) — independent of the drafter.
- Scope (read-only): `net/net_recv.{c,h}`, `net/net_peer.{c,h}`, `net/net_live.{c,h}`,
  `net/reliable.{c,h}`, `net/tests/{net_recv_test.c,net_peer_test.c,Makefile}` and the
  pre-existing `net_live_test.c` regression. No Ghidra.
- Uncommitted set also contains `pcode/prims.*`, `hud/*` (camera work) — **out of scope**, not reviewed here.

## Verdict: PASS WITH FINDINGS

Core receive-side logic (in-order delivery, contiguous dedupe, gap/style/stale/out-of-window classification,
wrap-safe `<32`/`>=32` window, explicit class-2 ack, `Net_Ack` retirement) is correct and discriminative tests
pass. Findings are adversarial/edge robustness plus one doc/code mismatch; none break the covered happy paths or
class-0.

## Evidence (all run locally)

- `net/tests` `make test` → every suite green: net_live 20/0, **net_recv 39/0**, **net_peer 18/0**,
  reliable 37/0, transport 42/0, stat/dispatch/effects all 0 failures.
- ASan+UBSan rebuild of `net_recv_test`, `net_peer_test`, `net_live_test`, `reliable_test`: exit 0, no
  `ERROR`/`runtime error`, same check counts.
- `src/engine` `make boundary` → `PAL boundary OK`; `make run` → 3 headless frames, exit 0.
- No compiler warnings in the net TUs.
- Controlled-transport probe (edge cases the suites miss) results quoted under findings.

## What checks out (mapped to the claims)

1. **Window / wrap / dedupe / gap / stale / bounds** — `net_recv.c:57-100` correct:
   `diff = (int32_t)(seq - next_seq)`; `diff==0` deliver+advance; `diff>0 && diff<32` gap with
   `win_bits` forward-dedupe (`idx = seq - win_base`, `win_base==next_seq`); `diff>=32` out-of-window;
   below `next_seq-32` stale else duplicate. Delivered set is contiguous `[baseline,next_seq)` so
   "behind within window ⇒ duplicate" is sound. First contact baselines (`:44-55`). Wrap through 0 verified
   (`net_recv_test` 0xFFFFFFFE→0xFFFFFFFF→0→1). Boundary discrimination `<32` vs `>=32` and `-32` vs `-33`
   both asserted. `1u<<idx` is only reached with `idx∈[1,31]`, safe.
2. **Ack emission/flush + Net_Ack** — `NetLive_FlushAcks` (`net_live.c:210`) emits `{2, u32 LE}` 5 bytes,
   one per peer with `ack_pending`, from `nl->from` to peer id; `NetRecv_TakeAck` pops once.
   `Net_Ack` (`reliable.c:145`) frees `(int32_t)(p->seq-ack_seq)<=0` for the exact `(from,to)`; the
   wrap-safe compare also guards against a far-future forged ack (only half-space-behind entries match).
   Peer test proves ack retires `queue[0].used` and a late ack after ack-loss retires too.
3. **Dispatch class 2 vs 1/0, malformed/oversized, from/to** — class 0 dispatches directly (`:104`);
   class 1 runs the gate then dispatches; class 2 reads a u32 and does **not** dispatch; other bytes → `badClass`.
   Truncated class-2 sets `underread` via `Msg_ReadLong`→`msg_need` → `malformed` (probe confirmed).
   `NET_LIVE_SUPPRESSED 100` cannot collide with `NET_DISPATCH_*` (0,1,2,-1).
4. **No class-0 regression** — class-0 path untouched; peer test asserts identical class-0 frames dispatch
   twice and leave `recv_state.delivered==0`.
5. **Tests discriminate** — `feed()` asserts classification *and* dispatch bit per frame; boundary/wrap cases
   have adjacent negative controls. Peer test forces app-reliable via `view_can_send()==0` and asserts a resend
   entry is queued.

## Findings

**F1 (moderate, correctness/claim mismatch): zero-length class-1 payload is accepted into the sequence gate.**
`live_dispatch` (`net_live.c:117`) validates `len<0` but not `len==0`, contrary to `net_recv.h:14-15`
("`len >= 1` … NetLive rejects an empty body"). Probe: raw class-1 `{1,seq=7,len=0}` →
`delivered=1 shortReads=1 next_seq=8 ack_seq=7`: the seq is consumed and acked while the body never
dispatches. A real frame with that seq is then classified duplicate and dropped, and `Net_Ack` retires it —
silent loss. Reachable in-process because `Net_SendMsg` also does not reject `len==0`. Fix: reject `len < 1`
as `SHORTREAD`/malformed *before* `NetRecv_Seen`.

**F2 (moderate, robustness/adversarial): out-of-range `from` is silently remapped to peer 0.**
`net_live.c:126-128`: `peer = nl->recvFrom; if (peer<0||peer>=33) peer = 0;`. Probe: frame `from=40` →
`delivered=1 peer0.next=2 bad_seq=0`. An invalid/spoofed `from` mutates **peer 0's** `next_seq`/`ack_seq`
(and can shadow real peer-0 traffic) instead of being rejected. Fix: on out-of-range `from`, count
`bad_seq`/`malformed` and drop, do not coalesce onto index 0.

**F3 (low): oversized class-2 ack silently accepted.** Probe: `{2,ack,0xAA,0xBB}` (7 bytes) → `acks=1`,
`overlong=0`. Class-1 counts trailing bytes (`overlongFrames`); class-2 ignores them. Truncated class-2 is
correctly `malformed`. Fix (optional): count/reject trailing bytes for symmetry.

**F4 (design residual, disclosed-worthy): gate is keyed on frame arrival, not dispatch success.** A class-1
frame whose body the dispatcher later rejects (`MALFORMED`/`UNIMPLEMENTED`) has already advanced `next_seq`
and will be acked, so it is never resent. Reasonable for transport-level reliability, but should be stated
(the current header only says "dispatch exactly once", not "arrival ⇒ delivered").

**F5 (nit): `NetPeer_Reset` does not clear `NetReliable.dropped[]`** (`net_peer.c:106-119`) nor re-init the
transport pointer; a prior 25-retry drop stays sticky across Reset. No test triggers it.

**Doc nuance:** `net_recv.h` says state is per-`(from,to)`, but it is keyed by sender id only (receiver is a
single local `to`), which is equivalent for one NetLive endpoint; note it if reused multi-`to`.

**Integration note:** `NetLive_FlushAcks`/`Net_Ack`/`net_recv` are wired only into the peer test harness, not
the engine frame loop — the receive/ack behavior is API + tests today, not live-simulated. Consistent with the
"test seam" framing, but the claim "Net_Ack retires resend entries" is exercised only via `net_peer_test`.

## Test-coverage gaps (why F1–F3 pass clean)

- No test feeds a `len==0` class-1 payload through `NetLive_Pump`.
- No test delivers a frame with `from` outside `[0,32)`.
- No NetLive-level test for truncated/oversized **class-2** (only class-1 malformed).
- No assertion that a stale/duplicate frame leaves `ack_seq`/`next_seq` unchanged (classification is asserted,
  state invariance is not).

## Re-verification of F1/F2/F3/F5 — 2026-12-08

**Verifier:** `deepseek-v4.1-flash` (`variant: high`). Read-only: no source edits, no Ghidra.

### Fixes that landed and are correct

- **F1 (empty class-1 payload) — FIXED, but untested.** `live_dispatch` now checks
  `len == 0` (`net_live.c:133-136`) and returns `NET_DISPATCH_MALFORMED` *before*
  `NetRecv_Seen` (`net_live.c:137`), so the dedupe gate no longer advances. Probe
  (below) confirms `recv_state.peer[0].active == 0` after a zero-length frame.
- **F2 (out-of-range sender) — FIXED, unreachable in tests.** `live_dispatch` checks
  `peer < 0 || peer >= NET_RECV_MAX_PEERS` (`net_live.c:128-132`) and rejects
  instead of coalescing onto peer 0. Loopback hardcodes `*from = 0`
  (`transport.c:91`), so no harness can exercise `from != 0`; verified by code only.
- **F3 (oversized class-2 ack) — FIXED.** `NetLive_Pump` reads the ack long and
  flags `overlongFrames++` + `malformed++` when `readPos != len`
  (`net_live.c:204-206`); such frames are not counted in `acks`. Matches the test
  `oversized class-2 ack is rejected` (`acks==0 && malformed==1 && overlong==1`).
- **F5 (`NetPeer_Reset` sticky `dropped`) — FIXED, untested.** `NetPeer_Reset`
  now `memset`s `a.rel.dropped` and `b.rel.dropped` (`net_peer.c:118-119`).
  No test drives `Net_Tick` to 25 retries / `NetPlayerDropped` first, so this is
  code-verified only.

### Evidence run (2026-12-08, `-Wall -Wextra -Wno-unused-parameter`)

- `net_live_test` 22 checks / 0 fail; `net_recv_test` 39 / 0; `net_peer_test`
  18 / 0; full `make test` passes.
- Engine builds, `make boundary` → `PAL boundary OK`, `./tnp_engine --frames 3` exits 0.

### New findings

- **N1 (P3, metric): `malformed` is double-counted on the F1/F2 reject paths.**
  `live_dispatch` does `nl->malformed++` (`net_live.c:130,134`) then returns
  `NET_DISPATCH_MALFORMED`; `NetLive_Pump` does `nl->malformed++` again on that rc
  (`net_live.c:195`). One rejected frame increments `malformed` by 2. Confirmed
  with a standalone probe (zero-length class-1 frame → `malformed=2,
  dispatched=0`). The test hides it with `nl.malformed >= 1`
  (`net_live_test.c:134`). Fix: drop the `live_dispatch` increments (let Pump
  count once) or bypass the Pump increment. Behaviour (reject-before-gate) is
  unaffected; the diagnostic counter is wrong.
- **N2 (P4, test-validity): the zero-length test does not check the gate it claims
  to.** `net_live_test.c:135` asserts `recv_state.peer[1].active == 0`, but loopback
  reports `from = 0`, so the gate that would mutate is `peer[0]`; `peer[1]` is
  never touched and is 0 regardless. Probe prints both as 0. Assert
  `peer[0].active == 0` (and ideally `recv_state` `delivered`/`next_seq` unchanged)
  and `malformed == 2` (or fix N1 to `== 1`).
- **N3 (P4, build): dead helper emits a warning.**
  `net_live_test.c:38` `raw_send_from` is defined but unused (the from-range path is
  unreachable via loopback), producing `-Wunused-function` under the suite's flags.
  Not `-Werror`, so the build still passes. Remove it or wire it once a
  from-reporting transport exists.

### Verdict

**PASS WITH FINDINGS.** All four requested behaviours are implemented correctly;
F1/F3 are test-backed, F2/F5 are code-verified only (loopback cannot express
`from != 0`; no drop-exhaustion test). Remaining items are a double-counted
diagnostic, a non-discriminating assertion, and an unused-function warning.
