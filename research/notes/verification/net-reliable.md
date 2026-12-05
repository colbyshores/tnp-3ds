# Adversarial verification — application-level reliable send and network tick

- **Subject:** `src/engine/net/reliable.h`, `src/engine/net/reliable.c`,
  `src/engine/net/tests/reliable_test.c`, and the `reliable_test` target in
  `src/engine/net/tests/Makefile`. All are an **uncommitted working-tree slice**
  (`reliable.c/.h` and `reliable_test.c` untracked, `Makefile` modified; `git status`).
- **Authority:** `research/notes/analysis/netcode.md` §5 (`NET_SendMsg` 0x449190,
  `FUN_004493d0` tick, 33×33 `DAT_00529110`, `clamp(cvar,10,5000)+50`, class byte 1 +
  u32 seq + u16 len, 25-retry drop/purge), cross-checked against the deeper
  `research/notes/verification/netcode-audit.md` §4 (record layout, expiry-tree drain,
  `expiry += timeout`, retry cap `uStack_34 < 0x19`, row zeroing on drop). Retail
  references only; no Ghidra workspace was touched.
- **Verifier:** `litellm/deepseek-v4.1-flash`, reasoning variant **high** (independent
  model from the drafter; a different model buys independence, not superiority).
- **Date:** 2026-12-05
- **Scope:** read-only in the repo. Exactly one file created (this one). No vault write,
  no Ghidra mutation, no git operation. Adversarial harnesses were built under
  `/tmp/kilo/relver/` only.
- **Knowledge base:** Obsidian MCP was live and used (`obsidian_search_notes`, both an
  unrestricted search and a `10-projects/take-no-prisoners` subtree search). Hits were
  `phase2-complete.md` ("type library has no netcode structs"), `phase3-slice1.md`, and
  unrelated `netload_stub`/`forsaken` notes. No prior reliable-send/retry implementation
  is stored, so this slice is not re-deriving a vault solution. No disk fallback was used.
- **Commands run:** `make -C src/engine/net/tests test`, `make -C src/engine boundary`,
  ASan/UBSan rebuilds of `reliable_test` and of hand-built harnesses, `nm -u
  src/engine/net/reliable.o`.

## Verdict

**PASS WITH FINDINGS.**

Every behaviour in the requested checklist (framing, 33×33 sequence matrix, tick/retry/
purge, caller-owned queue, disclosures) is present and correct, and no memory-safety
defect was found under ASan/UBSan or with hand-built adversarial sequences. Two
**LOW-severity, undisclosed fidelity deviations** against the deeper audit remain:
the retry deadline is re-anchored on `now_ms` instead of `expiry += timeout`, and the
dropped player's 33-entry sequence row is not zeroed. Neither breaks the stated
requirements or is observable without a receive/ack layer. The shipped test suite is
green but blind to both.

## Requirement results

| # | Requirement | Result |
|---|-------------|--------|
| 1 | Framing `{class=1, u32 LE seq, u16 LE len, payload}`, overhead 7, `len <= max-10` accept / `max-9` reject, raw paths unchanged | **PASS** |
| 2 | 33×33 per-`(from,to)` counters, app-path-only increment, `from==to` suppressed with success, seq survives resend/failure, no OOB at 0/32/-1/33 | **PASS** |
| 3 | Not due before `now+timeout`, due resends same seq/payload, retries count, 25→drop+purge from/to, due advance, no infinite loop/double purge | **PASS with LOW finding F1** (deadline anchor) |
| 4 | Caller-owned fixed queue, full rejects, failed send leaves no used slot, slot reuse, `len<=1024` data bound, null args, overflow SizeBuf | **PASS** (bound is implicit; INFO I2) |
| 5 | Disclosures: caller-owned queue, tree order, no ack/receive side; header does not claim acking | **PASS** (consequence stated) |
| 6 | `make … test`, `make … boundary`, ASan/UBSan, defeat retry/purge | **PASS** |

## 1. Framing (PASS)

`reliable.c:28-42` builds `out[0]=1`, `out[1..4]` = seq LE, `out[5..6]` = len LE,
`out[7..]` = payload; returns `7+len`. `Net_SendMsg` uses the caller's `sb->base/sb->len`
verbatim as payload, so the caller's own class byte (`0`) rides **inside** the app frame,
matching §5's `MSG_WB(1); MSG_WL(seq); MSG_WS(len); MSG_WBUF(payload)`.

- `reliable.c:56-58` computes `max = transport->max_message()` and rejects `sb->len > max-10`.
  This is applied before the `from==to` and reliable branches, matching retail's assert
  order. On the 1024-max loopback this accepts 1014 and rejects 1015 (`max-9`).
- Unreliable (`reliable.c:63-64`) and driver-reliable (`:66-67`) pass `sb->base/sb->len`
  straight to `transport->send` with the caller's bytes untouched; the driver-reliable
  call sets the `reliable` flag, the frame remains the caller's.

Probe (ASan/UBSan, `/tmp/kilo/relver/probe.c`, 64 checks, 0 failures): confirmed overhead
7, class byte 1, seq/len little-endian, payload byte-exact, raw unreliable/driver-reliable
bytes unchanged, len=1014 accepted (frame 1021 ≤ 1024), len=1015 rejected with no send.

## 2. Sequence matrix (PASS)

`NetReliable.seq[33][33]` (`reliable.h:46`), indexed `seq[from][to]` after
`valid_player()` on both operands (`reliable.c:52`). It is incremented only on the
application-reliable path and only after the queue-slot search (`:70-76`); the
`from==to` return (`:59-60`) sits before both send branches, so loopback consumes no
sequence. On a transport failure the increment has already happened, so the next send
continues at the following value (retail increments `seqMatrix` before framing/send).

Probe: `from==to` returns 1 and leaves `seq[2][2]==0`; a failed send returns 0, leaves the
slot unused, consumes seq 1, and the next send uses seq 2; a tick resend leaves the queued
seq and counter unchanged; the next new send uses seq 3. `from=32`/`to=32` are accepted;
`from`/`to` = -1 or 33 are rejected. No ASan/UBSan report.

## 3. Network tick (PASS with F1)

`Net_Tick` (`reliable.c:106-132`) skips unused or future entries (`due_ms > now`), so an
entry is due at exactly `now+timeout`. A due entry with `retries >= 25` sets
`dropped[to]` and `purge_player(to)` (clears every entry with `from==to || to==to`), then
`continue`s; otherwise it rebuilds the **same** seq/payload, sends, increments `retries`,
and advances `due_ms`.

Boundary and exhaustion match the checklist: 25 resends occur at retries 0..24, and the
next due tick (retries already 25) drops. The loop is bounded by `queue_cap`; purge clears
`used`, so a second entry to the same peer cannot double-purge or resend.

Adversarial sequence (`/tmp/kilo/relver/probe.c`): two `0→1` entries driven to 25 retries,
plus a `1→2` entry and an unrelated `0→2` entry queued at a later time. One tick at the
later time:

- resends nothing to peer 1, sets `dropped[1]`, clears both `0→1` entries;
- also clears the `1→2` entry (correct `from/to` purge scope), even though it was not due;
- leaves the unrelated `0→2` entry used and peer 2 undropped;
- the purged slot is then reused, and the surviving entry resends on its own due ticks.

That exercise covers "two pending entries to the same peer" and "a due entry interleaved
with an undropped one"; no infinite loop or double purge.

### F1 — LOW (undisclosed fidelity) — retry deadline anchors on now, not previous expiry

**Location:** `src/engine/net/reliable.c:129` (`p->due_ms = now_ms + r->timeout_ms;`).

The deeper audit (`netcode-audit.md` §4) states the retail drain "refreshes
`expiry += timeout_seconds`", i.e. a fixed-cadence deadline. The port recomputes from the
tick's `now_ms`, so a late tick stretches the interval and pushes every later retry (and
the 25-retry drop) later than retail. The header lists the tree-order choice as a port
decision but does not disclose this scheduling anchor.

**Reproduction** (`/tmp/kilo/relver/timing.c`, ASan/UBSan clean):

```
timeout = 1000 ms, app send at t=0        -> due_ms = 1000
Net_Tick(t=1500) (late)                   -> due_ms = 2500
retail `expiry += timeout` would give     -> due_ms = 2000
```

Impact is bounded by tick lateness (a per-frame tick makes it sub-frame); it does not
affect which entries are due, only when. Suggested fix: `p->due_ms += r->timeout_ms` (or
disclose the now-anchored choice in `reliable.h`).

## 4. Queue and bounds (PASS; I2)

The queue is caller-owned (`NetReliable_Init` stores the caller array; `:16-24`), fixed
capacity, and a full queue returns 0 before consuming a sequence (`:70-74`). The used bit
is set only **after** `transport->send` succeeds (`:81-92`), so a failed send leaves the
slot free; the next send reuses the first free slot. `Net_SendMsg` rejects `r==NULL`,
`sb==NULL`, invalid players (`:52-53`) and `sb->overflow` (`:54-55`); `Net_Tick(NULL)` and
`Net_PlayerDropped(NULL/invalid)` are handled. Probe confirms all of these, plus slot
reuse after purge and empty/overflowed SizeBuf rejection.

### I2 — INFO — the 1024 payload bound is implicit and enforced after seq consumption

`NetPending.data` is `uint8_t[NET_RELIABLE_MAX]` = 1024, but there is no explicit
`len <= NET_RELIABLE_MAX` check. Safety comes from `build_frame`'s stack cap
(`sizeof frame == 7+1024`): for a transport that reports `max_message > 1034`, a payload of
1025..(max-10) passes the `max-10` check and consumes a sequence, then is rejected by
`build_frame` (`cap < 7+len`) before the `memcpy` into `data`. ASan confirms no overflow at
len=1024 (exact fit), len=1025 (rejected, no slot, seq consumed), and len=2038.

Also note the effective app payload on the 1024-max loopback is **1014** (`max-10`), not
1024; `NET_RELIABLE_MAX`'s "transport payload bound" comment is about the data array, not
the transport limit.

## 5. Disclosures (PASS) and the no-ack consequence

`reliable.h:11-19` discloses exactly the three requested port decisions: caller-owned
queue with fixed capacity, expiry-tree order not reproduced (slot order used), and **no
receive/ack side** ("The receive/ack side … is not in §5 and is not implemented here;
entries therefore expire by the 25-retry cap until the message layer adds
acknowledgement"). The header does **not** claim acking works, and does not claim the
driver-reliable path is app-acked.

Consequence, as requested: with `can_send()` false, every application-reliable message is
retried 25 times and then its destination peer is flagged dropped and its queue purged,
because nothing on a receive path ever clears an entry. In this slice all app-reliable
peers therefore eventually time out even if alive. That is disclosed and is expected until
the ack/receive layer lands. (Note that the port's production loopback returns
`can_send()==1`, so the app path is only reached with a driver that does not advertise
reliable send.)

Minor wording note: the audit pins the retail queue as an **expiry-ordered splay tree**, so
"retail's tree order is not pinned" slightly understates the evidence; the header's claim
that order "does not change which entries are due" is true, and only intra-tick wire order
can differ, which is a safe thing to have disclosed.

## 6. Command evidence

`make -C src/engine/net/tests test` (exit 0):

| suite | result |
|-------|--------|
| Huffman | 33 checks, 0 failures |
| sizebuf | 27 checks, 0 failures |
| transport | 42 checks, 0 failures |
| reliable | 31 checks, 0 failures |

`make -C src/engine boundary` (exit 0): `PAL boundary OK`. `nm -u
src/engine/net/reliable.o` shows only `memcpy`, `memset`, `__stack_chk_fail` — no
allocation, OS, or DirectPlay symbols.

ASan/UBSan (`-fsanitize=address,undefined -g -O1`) on `reliable_test.c` plus
`reliable.c/sizebuf.c/transport.c`: **31 checks, 0 failures, no sanitizer report.**
The same build of the 64-check adversarial probe: **0 failures, no report.**

## 7. Test-rig observations (INFO, non-blocking)

The in-tree `reliable_test.c` covers the framing, the basic tick, exhaustion, and the
full-queue reject, and it genuinely distinguishes the app path from the raw paths. It does
not assert: direction independence of the sequence matrix (e.g. `0→2` not moving `0→1`),
purge **scope** with a second peer, both-sides `-1/33` rejection, the accept side of the
`max-10` boundary (1014), send-failure/slot-reuse, or `SizeBuf.overflow`. The external
probe exercises all of these and passes, so this is a coverage nit, not a defect.

Other INFO: `dropped[]` is advisory — `Net_SendMsg` does not refuse a send to a flagged
peer and there is no clear/re-add API, so the message layer must consult
`Net_PlayerDropped`; `Net_Tick` increments `retries` even when the resend's transport send
returns 0, so a local send failure can also march a peer toward the 25-retry drop (this
matches the audit's unconditional "increments a retry count", but is worth knowing);
internal-only NULLs (`r->queue == NULL` with `queue_cap > 0`, or `sb->base == NULL` with
`len > 0`) would crash, but neither is reachable through `NetReliable_Init`/`Msg_*`.

## Finding status

| # | Severity | Finding | Status |
|---|----------|---------|--------|
| F1 | LOW | Retry deadline re-anchored on `now_ms` instead of `expiry += timeout`; undisclosed | Open (disclose or switch to `due_ms += timeout`) |
| F2 | LOW | Dropped player's 33-entry sequence row is not zeroed on exhaustion (retail does, `netcode-audit.md` §4); undisclosed | Open (zero `seq[*][to]`/the dropped row, or disclose) |
| I2 | INFO | 1024 payload bound implicit via `build_frame`; oversize consumes a seq; loopback effective limit 1014 | Note only |
| — | INFO | Advisory `dropped`, unconditional retry increment, internal NULL robustness, test coverage nits | Note only |

No blocking changes: the slice matches the §5 behaviours it claims and is memory-safe.
F1/F2 are fidelity gaps that only become observable once a re-add path or receive/ack
layer exists.

---

Verifier model for this audit: **`litellm/deepseek-v4.1-flash`, reasoning variant high.**

## Re-verify — 2026-12-05 (updated tree)

- **Verifier:** `litellm/deepseek-v4.1-flash`, reasoning variant **high** (same independent
  model). Read-only; this section is the only edit. No vault/Ghidra writes.
- **Delta under test:** retry advance is now `due_ms += timeout` (saturating);
  exhaustion zeroes the dropped peer's sequence **row and column** before purging;
  `sb->len > NET_RELIABLE_MAX` is rejected before the sequence increment; tests grew
  to 37 (`late-tick cadence`, `max-10 accept`, `per-direction independence`,
  `unrelated-pair survives purge`).

### Re-verify verdict: **PASS**

F1 and F2 are **RESOLVED**. The mandatory checks (a)–(d) hold; one bookkeeping-only
asymmetry (O1) and three test-coverage notes remain, none a defect.

| Check | Result | Evidence |
|-------|--------|----------|
| (a) now far past due → one resend per tick, no catch-up storm | **PASS** | 3 queued entries, `Net_Tick(1e6)` returns exactly 3, each `retries=1`, `due=2000`; a second tick at the same `now` again returns 3 and advances each `due` to 3000. `reliable.c:112-140` is a single pass over the fixed queue; the due update cannot re-enter the same entry in one tick. |
| (b) saturation | **PASS** | `reliable.c:138-139` clamps with `due > UINT64_MAX - timeout`; probe set `due=UINT64_MAX-500` and `Net_Tick(UINT64_MAX)` left `due=UINT64_MAX` (no wrap to 499), one resend/tick; 25 retries then a drop, no loop. |
| (c) row/column reset not masking a reconnect bug | **PASS (with O3)** | `reliable.c:120-128` zeroes `seq[player][*]` and `seq[*][player]` before `purge_player`. Probe made `seq[1][0]=1` and `seq[0][1]=2` *before* exhaustion; both are 0 after the drop, and a `2→3` pair survives. No reconnect/dedupe path exists in this slice, so nothing is masked; coordination with the future ack layer is O3. |
| (d) new tests reach the paths | **PASS (with O2/O4)** | Late-tick assertion (`due==2000`) fails under the old `now+timeout` (would be 2500), so it is discriminating. `max-10` (1014) and reverse-direction seq are reached. Purge-scope `2→3` survives. Caveats: the column half of the reset assertion is vacuous in-tree, and the new `> NET_RELIABLE_MAX` branch is not reached in-tree. |

### Command evidence (re-run independently)

- `make -C src/engine/net/tests test` (exit 0): huffman 33/0, sizebuf 27/0, transport 42/0,
  **reliable 37/0**.
- ASan/UBSan (`-fsanitize=address,undefined -g -O1`) rebuild of `reliable_test.c` +
  `reliable.c/sizebuf.c/transport.c`: **37/0, no sanitizer report.**
- `make -C src/engine boundary` (exit 0): `PAL boundary OK`.
- New adversarial probe `/tmp/kilo/relver/probe2.c` (ASan/UBSan, mock driver):
  **27 checks, 0 failures** (far-past cadence, saturation, both-axis reset with a nonzero
  column, and the explicit 1024 bound on a 2048-max driver).

### Finding status after re-verify

| # | Prior severity | Status |
|---|----------------|--------|
| F1 (deadline anchored on `now`) | LOW | **RESOLVED** — retry advance is `due_ms += timeout` with saturation; late tick at 1500 now yields `due=2000` (was 2500). |
| F2 (dropped row not zeroed) | LOW | **RESOLVED** — row *and* column are zeroed; probe confirms both axes with a nonzero incoming counter. |

### New observations (non-blocking)

- **O1 — INFO — initial scheduling is `now + timeout`, not saturating.** `reliable.c:91`
  still computes the first deadline as `now_ms + r->timeout_ms` (correct for a *first*
  send), while only the retry advance saturates. At `now=UINT64_MAX-500`, timeout 1000,
  the initial `due` wraps to 499; the entry is then immediately due, but still resends at
  most once per tick and is dropped at the retry cap. Requires `now` within one timeout of
  2^64 (≈5.8×10^8 years), so it is unreachable in practice; noted only for symmetry.
- **O2 — INFO (coverage) — the explicit `> NET_RELIABLE_MAX` branch is not reached by the
  in-tree suite.** `NetLoopback`'s `max_message` is 1024 (`transport.h:52`), so
  `max-10 = 1014` rejects 1015 first and `sb->len > 1024` can never be the binding check.
  Probe E used a 2048-max driver: len 1024 accepted (`seq=1`, one slot), len 1025
  rejected with **no** sequence and **no** slot consumed — the new branch works and is
  ordered before the increment (`reliable.c:57`, `:76`). A mock-max in-tree test would
  cover it if that is required.
- **O3 — INFO (forward-looking) — resetting both directions is a superset of the audit's
  row-only reset.** It is the correct fresh-start semantics here. But drops are triggered
  by 25 local retries, and `retries` increments even when `transport->send` returns 0
  (`reliable.c:134-137`), so a local send failure can drop a peer that is actually alive.
  Once a dedupe/ack layer exists, a reset-to-1 for a still-live remote could desynchronize
  or look like a replay; the drop decision must then be tied to a real ack timeout and the
  reset coordinated with a session/epoch. Not observable in this slice.
- **O4 — INFO (test strength).** The in-tree `seq[1][0] == 0` check is vacuous (no reverse
  send precedes the drop); only the row half (`seq[0][1]` was 2) is exercised. Probe D
  supplied the missing nonzero column and confirms the implementation, so this is a test
  nit, not a code gap. The per-direction test is also weak (single send per direction after
  a re-init); it still catches an axis swap.

F1/F2 are closed; no blocking change is required. The slice now reproduces the audit's
deadline and reset semantics.

Verifier model for this re-verify: **`litellm/deepseek-v4.1-flash`, reasoning variant high.**
