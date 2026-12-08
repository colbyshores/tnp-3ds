# Audit — `--netudp` transport swap (engine)

- **Reviewed by:** `litellm/deepseek-v4.1-flash` (variant `high`) — adversarial verifier, independent of drafter.
- **Date:** 2026-12-08
- **Scope:** uncommitted `src/engine/engine_main.c`, `src/engine/engine_subsystems.c/.h`,
  `src/engine/net/tests/net_udp_swap_test.c`, `src/engine/tests/engine_netudp_smoke.sh`,
  `src/engine/net/tests/Makefile`, `.gitignore`. No Ghidra. Read-only except this file.
- **Verdict:** **PASS WITH FINDINGS** — the stated swap contract holds in code and all runnable
  gates pass; one material behavioural consequence (loss of the local stat snapshot with no
  returning peer) is undisclosed, and the tests under-assert the swap itself.

## What was run

| Gate | Result |
|---|---|
| `make -C src/engine/net/tests test` (full net suite incl. `net_udp_swap`) | pass; `net_udp_swap: 16 checks, 0 failures` |
| `make -C src/engine` | clean build, no warnings |
| `make -C src/engine boundary` | `PAL boundary OK` |
| `sh src/engine/tests/engine_netudp_smoke.sh` | `engine_netudp_smoke: PASS` (6/6), exit 0 |
| `./tnp_engine --netudp 0 127.0.0.1:9 --frames 1` (headless) | exit 0, log `NET: UDP transport active, local port <eph> peer 127.0.0.1:9` |

Extra parse probes (all headless, `--frames 1`):

| Invocation | Exit | Note |
|---|---|---|
| `--netudp 0 127.0.0.1:65535` | 0 | selected |
| `--netudp 0 127.0.0.1:65536` | 2 | rejected |
| `--netudp 0 127.0.0.1:9x` | 2 | trailing junk rejected (`eng_parse_long` digits-only) |
| `--netudp 0 :9` | 2 | empty host rejected (`colon == s`) |
| `--netudp 65536 127.0.0.1:9` | 2 | local port range |
| `--netudp 0 127.0.0.1:0` | 0 | accepted → "no peer" branch (`have_peer=false`) |

## Findings by claim

### CLI parsing / usage — PASS
- `eng_parse_hostport` (engine_main.c:447) splits on the **last** colon, rejects empty host,
  requires a digits-only port `0..65535`; local port uses `eng_parse_long` + `0..65535`
  (engine_main.c:580-589). Malformed → `eng_usage` + `return 2`. Verified against the edge
  cases above. `i + 2 >= argc` correctly rejects a missing peer.
- Usage text added (engine_main.c:484-488) is accurate for parse/semantics.

### Applied after subsystem init — PASS
- Block runs **after** `Engine_InitSubsystems()` (engine_main.c:774) and before dump/frame paths
  (engine_main.c:784-797). Comment matches placement.

### Swap / failure / cleanup — PASS (code), under-tested
- `Engine_NetUseUdp` (engine_subsystems.c:1175): guards `!g_net_up`, repeat, port range;
  `NetUdp_Init` → `NetUdp_AddPeer(slot 0)`; on `AddPeer` failure it `NetUdp_Destroy`s and
  returns 0 **without touching** `g_net_live.transport` (loopback intact); on success it
  re-points `transport`, sets `from`/`to`, `NetLive_Reset`, sets `g_net_udp_up`, then
  `NetLoopback_Destroy` — i.e. loopback closed **only after** success, as claimed.
- Peer id/slot: `NET_UDP_PEER_SLOT 0`; `from = NetUdp_LocalPlayer() == 1`; `to = 0`.
  Confirmed `NetLive_Reset` preserves `nl->dispatch` and both SizeBuffs and only clears
  seq/ack/counters + `recv_state` (net_live.c). Buffers/dispatch preserved as claimed.
- Shutdown: `ENT_Shutdown` closes `g_net_udp` when `g_net_udp_up` (engine_subsystems.c:655-660),
  reached via reverse-order `Engine_ShutdownSubsystems`. No double-free (gated flag; loopback
  `Destroy` is a plain memset).
- No blocking / no fragmentation: `PAL_UDP_Recv` non-blocking (udp_transport_test "empty recv
  returns 0"); send/frame capped at 1024 in both `u_send` and `NetLive_SendBytes`.

### from/to and stat/effect flow — FINDING (undisclosed)
- The engine's only `NetLive_Send` is the per-frame stat delta in `Engine_UpdateStatState`
  (engine_subsystems.c:1039). On **loopback** the net wraps to itself, `Pump` dispatches it,
  and `g_stat_state = g_net_live.dispatch.stat` is refreshed from that round-trip — this is
  how the HUD gets live health/ammo.
- After the UDP swap, the send goes to the peer and nothing returns (no peer / remote-only).
  `dispatch.stat` stays at its `NetDispatch_Init` zero/default, yet `g_stat_populated` is still
  set to 1, so `Engine_StatState()` returns a **non-NULL zeroed stat** and `Hud_Draw` uses it
  instead of the `Hud_FromPlayer` fallback (engine_frame.c:1005-1021). Net effect: under
  `--netudp` with no answering peer the stat bar renders empty rather than from the live entity.
- **Not disclosed.** The usage text says only "with no packets the engine still runs its frames
  and exits 0"; the `Engine_NetUseUdp` header says NetDispatch is "preserved" (structurally true)
  but never states the local stat refresh is gone. The headless smoke cannot observe this
  (rendering only). Effects are unaffected: `NetEffects_Drain` consumes events, and the engine
  emits no local event frames over loopback, so there is no effect regression — only stat.
- Secondary semantic caveat (design, not a defect vs the stated single-peer contract): with two
  symmetric engines each sends its **own** stat to the other, so each `dispatch.stat` (and thus
  displayed stat) reflects the **remote** sender, not the local player. Worth a one-line
  disclosure alongside the above.

### Loopback default unchanged — PASS
- `ENT_Init` still wires `g_net_loop` → `g_net_live`; the swap block is gated on
  `netudp_requested` and `Engine_NetUseUdp` is never called otherwise. `--frames 1` default
  exits 0, smoke confirms.

### Tests discriminate — FINDING (partial)
- `net_udp_swap` proves the primitives well (state preserved across re-point+Reset, real UDP
  class-1 dispatch, no-peer send rejected / pump empty), 16/0.
- But its "FAILURE KEEPS LOOPBACK" check is **vacuous**: it calls `NetUdp_Init(NULL,0)` and
  asserts the pointer is unchanged — it never invokes `Engine_NetUseUdp`'s failure path. The
  actual function (registry/`g_net_up`/AddPeer-failure/loopback-destroy ordering) is covered
  only by exit-code smoke.
- Smoke asserts **exit codes only**. The "UDP selected" case would still exit 0 if the swap
  silently fell back to loopback, and the fallback case does not assert the loopback still
  round-trips. Selection is only visible in the log, not asserted.
- The smoke script is untracked and wired into no Makefile/CI target (grep found no reference);
  it is manual-only. `net_udp_swap` **is** wired into `net/tests/Makefile test` and its binary is
  gitignored — correct.

## Minor / informational
- `NetLive_Reset` also clears dispatch-independent counters and `recv_state`, so "transport
  seq/ack only" is slightly broad wording; the dispatch struct and buffers are genuinely
  preserved, so no defect.
- Parser accepts peer port `0`, which routes to the "(no peer)" branch; usage does not document
  port 0 as "no peer". Harmless, but a doc nit.
- `--netudp` is applied even on `--dump-frame`/`--dump-actors` paths that never use the net;
  it opens/binds a socket and destroys loopback unnecessarily, then closes it at shutdown.
  Harmless.
- `.gitignore` correctly ignores the new `net_udp_swap_test` binary.

## Bottom line
The implemented contract is correct and all gates pass. Ship-blocking item: **document (or
synthesise a fallback for) the lost local stat snapshot in no-peer UDP mode**, since it silently
zeroes the HUD stat while the header claims state is "preserved". Test hardening is recommended:
assert swap selection/fallback via the log or a probe, and add a non-vacuous failure-path check.
