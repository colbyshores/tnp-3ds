# Verification — live net plumbing + parse-and-store dispatch

**Verifier:** independent adversarial pass (read-only)
**Model:** `litellm/deepseek-v4.1-flash` (variant: high) — standard adversarial verifier, not the drafter
**Date:** 2026-12-05
**Verdict:** **PASS WITH FINDINGS** (no behavioural defect in the audited claims; 4 low/informational items)

Scope (read-only):
- `src/engine/net/net_live.c`, `net_live.h` (new)
- `src/engine/net/dispatch.c`, `dispatch.h` (modified)
- `src/engine/net/tests/net_live_test.c`, `dispatch_test.c`, `tests/Makefile`
- `src/engine/net/reliable.c` (`build_frame`), `sizebuf.c` (reader semantics)
- `research/notes/analysis/netcode.md` §7.1
- `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c` (`CL_HandleMsgs` @ `0x419f80`, sub-readers,
  `CL_NotifyEntityEvent` @ `0x487860`)

No Ghidra workspace, vault, or source file was modified. The only file written is this audit.

---

## 0. Verdict tally

| Area | Result |
|---|---|
| 11 parse-and-store payload layouts vs decomp | **PASS** — 11/11 exact |
| CLASS-1 framing vs `reliable.c build_frame` | **PASS** — 7-byte `{1, u32 LE seq, u16 LE len}` |
| CLASS-1 bounds / short / overlong handling | **PASS** |
| Transactional commit (leftover/shortread) | **PASS for `NetDispatch` state; caveat F3** |
| Exactly-once dispatch | **PASS** (dedupe/ack disclosed absent) |
| Discriminatory tests | **PASS** |
| Unintended effects | **PASS** — handlers store only |
| Build / tests / engine / PAL boundary | **PASS** — 313 checks, 0 failures; engine exit 0 |

---

## 1. Executed evidence

```
make -C src/engine/net/tests test
  33 checks, 0 failures        (sizebuf)
  27 checks, 0 failures        (sizebuf extras)
transport:    42 checks, 0 failures
reliable:     37 checks, 0 failures
entity_delta: 47 checks, 0 failures
stat:         14 checks, 0 failures
stat_live:    25 checks, 0 failures
dispatch:     68 checks, 0 failures
net_live:     20 checks, 0 failures
                 ---------------------
                 313 checks, 0 failures   (sum; matches the claimed 313/0)
```

```
make -C src/engine -B -j4          # forced rebuild of dispatch.c + net_live.c
  exit 0, no warnings (-Wall -Wextra)
make -C src/engine boundary
  engine-object undefined symbols: PAL boundary OK
./src/engine/tnp_engine --frames 3
  frame 1..3 t_ms=0/15/32, map skipped, exit 0
```

The untracked `src/engine/net/tests/net_live_test` is a build artifact produced by `make test`.

---

## 2. Payload layouts vs `CL_HandleMsgs` @ `0x419f80`

Read order checked against the dispatcher and its per-type readers. All 11 new handlers match exactly.

| Type | Handler (decomp) | Wire order verified | Port |
|---|---|---|---|
| `0x01` | `CL_PlayerName` @ 24344 | `RL id, RL value, RSTR name` | `handle_pname` exact |
| `0x22` | inline (dispatcher) | `RL header, RL count, count×{RL,RL,RL,RL,RSTR}` | `handle_welcome` exact |
| `0x26` | inline | `RC type0, RC type1, RS,RS,RS, RF, <classifier block>` | `handle_particle` exact |
| `0x28` | `CL_StartSound` @ 24460 | `RS,RS,RS,RS,RS` | `handle_startsound` exact |
| `0x29` | `CL_StopSound` @ 24498 | `RS,RS` | `handle_stopsound` exact |
| `0x2b` | `CL_StatDown` @ 24619 | `RL,RL` | `handle_statdown` exact |
| `0x2c` | `CL_Score` @ 24574 | `RL id, RL score` | `handle_score` exact |
| `0x2e` | inline | `RF time, RC flags, RL channel, RSTR text` | `handle_text` exact |
| `0x31` | inline | `RC count, count×{RL,RL,RL,RL,RSTR}, RC n2, n2×{RC,RL,RSTR}` | `handle_playerinfo` exact |
| `0x32` | inline | `RL arg0, RC count, count×RC` | `handle_multitransition` exact |
| `0x36` | `CL_ActivePulse` @ 24819 | `MSG_RB(0x48)` raw block | `handle_activepulse` exact (`0x48` bytes) |

Signed-char counts: the port's `signed_char_count` (`(int)(int8_t)`) matches retail
`(int)(char)MSG_RC`, so counts ≥ 128 become negative and iterate zero times, matching retail.
The `> 33` rejection is an intentional, disclosed port bound (retail trusts the server and would
overrun its 33-entry table); it does not change any valid wire layout.

---

## 3. PARTICLE classifier (the §7.1 ambiguity)

`netcode.md` §7.1 line 475 says:
`RC,RC,RS,RS,RS,RF, then optional {RS,RS,RS,RF,RF,RF}`.

The decomp is **mutually exclusive**, not additive. The trailing block is selected by
`CL_NotifyEntityEvent(type0)` (`FUN_00487860`, decomp 121375–121398):

```
case 0x00,0x0f,0x11,0x31 -> 1   => read 3 × MSG_RS
case 0x01,0x02,0x04,0x06,0x08,0x09,0x2e -> 0 => read nothing
default -> 2                    => read 3 × MSG_RF
```

The dispatcher (decomp 24055–24058) calls it on `(type0 & 0xff)` and reads exactly one block.
`particle_classify()` (dispatch.c:90–101) reproduces the switch verbatim, and
`handle_particle()` reads 3 shorts for kind 1, 3 floats for kind 2, nothing for kind 0.
**Port is correct; the analysis row is merely ambiguous** (see F1).

---

## 4. CLASS-1 framing and bounds

`reliable.c::build_frame` (lines 28–42): `out[0]=1; u32 LE seq; u16 LE len; payload`.
`NetLive_SendBytes` (net_live.c:50–57) emits the same layout and `NET_LIVE_FRAME_OVERHEAD == 7`
(net_live.h:55). Body budget: `len > max-7` rejected, so a class-1 body of `max-7` is accepted and
`max-6` rejected. This matches the class-1 tests.

`live_dispatch` (net_live.c:91–121):
- reads `long seq` then `short len`; `Msg_ReadShort` sign-extends, so `len < 0` catches
  lengths ≥ 0x8000;
- `readPos + len > sb->len` catches a frame declaring more than was received;
- dispatch is scoped by temporarily setting `sb->len = frameEnd`, so the dispatcher's
  leftover arm applies inside the frame;
- `frameEnd < saved` counts trailing bytes as `overlongFrames` but still dispatches once.

Exactly one dispatch per received frame. Duplicate-sequence suppression and acknowledgement are
**explicitly not modelled** and disclosed in `net_live.h:23–28`; the audit confirms no hidden
dedupe/ack was added. The `net_live` tests cover class-0/1 accept, truncated header, oversized len,
overlong trailing bytes, unknown class, and max-body boundaries.

`NetLive_SendBytes` increments `seqOut` before the transport call, so a failed send still consumes
a sequence number. This is internal to the new layer (own counter, not `NetReliable`'s matrix) and
is informational only (F4).

---

## 5. Transactional parsing / unintended effects

`NetDispatch_ServerToClient` copies `*d` into `tmp`, runs the handler on `tmp`, then commits only
after `rc == OK`, `!underread`, and `readPos == len`. For all 11 new handlers the only writes are to
`tmp` fields (or `tmp.stat` via `NetStat_Read`), so a short/leftover message leaves `*d` unchanged.
The tests assert this for PAUSE and PDDOPEN; the same mechanism covers the others.

No handler invokes a downstream subsystem (transition, console, audio, particle spawn, score,
player-record, map load). Confirmed by inspection: every new handler body contains only
`Msg_Read*` and field stores.

Caveat F3: the commit-after-leftover comment is true for `NetDispatch` state, but `handle_entity`
(`0x2d`, pre-existing) writes `d->pool->slots[idx]` during parsing. A trailing-garbage ENTITY frame
therefore returns MALFORMED after already mutating the pool. This is outside the 11 new handlers and
predates this change; noted so the transactional claim is not read as covering the entity pool.

---

## 6. Findings

**F1 — Low (documentation).** `netcode.md` §7.1 line 475 renders the PARTICLE trailing block as
`{RS,RS,RS,RF,RF,RF}`, which reads as six optional fields. It is two mutually exclusive branches
(3×RS for kind 1, 3×RF for kind 2, none for kind 0). The port implements the decomp correctly;
the note should split the branches to avoid a future reimplementation reading six values.

**F2 — Low (stale comments in `dispatch.c`).** The implementation was corrected to carry a long, but
the comments are stale:
- line 353: `0x23 PAUSE: no payload` — actually reads `MSG_RL` (line 356);
- line 388: `0x2a MUSIC: no payload` — actually reads `MSG_RL` (line 391);
- lines 371–377: "consume every `RSTR` and accumulate them" — actually reads exactly one string
  (`literalCount = 1`), which agrees with the §7.1 correction that LITERAL is a single `RSTR`.
Behaviour is correct; comments should be updated so the next reader is not misled.

**F3 — Low (scope caveat).** As above: `handle_entity` mutates the shared entity pool before the
leftover check, so the transactional guarantee covers `NetDispatch` fields only, not `0x2d`.
Pre-existing; outside this change's claimed handlers.

**F4 — Informational.** (a) Duplicate class-1 `seq` is re-dispatched; this is disclosed, but no test
locks the disclosure. (b) `seqOut` advances before the transport send succeeds. (c) Each dispatch
copies the whole `NetDispatch` struct (several KiB) for the commit-on-success guard — correct but a
stack/copy cost worth knowing for the target that runs this path.

No finding changes measured wire behaviour or contradicts the decomp; none is a blocker.

---

## 7. Conclusion

The 11 claimed parse-and-store layouts, the class-1 framing/overhead, the PARTICLE classifier, the
short/overlong handling, and the exactly-once/commit-on-success behaviour are all upheld by the
decomp and by 313 passing checks. Build, engine smoke run, and PAL boundary all pass. The residual
items are documentation/staleness and two disclosed limitations, at Low/Informational severity.
