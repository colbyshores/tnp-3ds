# Engine net/stat loop — adversarial verification

- **Verifier:** `litellm/deepseek-v4.1-flash` (`variant: high`)
- **Date:** 2026-12-05
- **Scope:** the uncommitted loopback net wiring in `src/engine/engine_subsystems.c`
  and its read-only neighbours (`engine_frame.c`, `net/net_live.c`, `net/stat_write.c`,
  `net/stat_live.c`, `net/dispatch.c`, `net/transport.c`, `hud/hud_player.c`).
- **Method:** source read, gdb inspection of the built ELF, net unit tests, engine
  build, PAL boundary check, and headless runs. No Ghidra, no source edits; this
  file is the only artifact written.

## Verdict

**PASS WITH FINDINGS.** The wiring is live, the HUD source is the dispatched
`NetStatState`, and the measured state equals a fresh entity snapshot. The findings
are latent/undisclosed-sink issues, not failures of the current stat-only seam.

## Claims checked

| Claim | Result | Evidence |
|---|---|---|
| Loopback/live/baselines/prev/send-buffer are static; `ENT_Init` links them | **PASS** | `engine_subsystems.c:538-546`; conditional init at `:564-568`; `g_net_up` only set on success. |
| `Engine_UpdateStatState` builds a delta, sends reliable class 1, pumps, copies dispatch stat | **PASS** | `engine_subsystems.c:956-978`. Over 3 frames gdb counted `pumps=3`, `dispatches=1`, `NetLive_Send` hits `1` with third arg `1`. |
| Class-1 framing | **PASS** | Sent buffer at frame 3: `01 | 01 00 00 00 | 0f 00 | 27 03 00 00 00 57 02 c8 00` — class 1, seq 1, body length 15, `0x27` STATINFO, mask `0x3`, health `599`, stat0 `200`. `seqOut=1`, `lastClass=1`, `lastSeq=1`, `dispatched=1`. |
| HUD reads the dispatched state, not a stale/duplicate source | **PASS** | `engine_frame.c:605-616` chooses `Engine_StatState()` when populated, else direct `Hud_FromPlayer`, never both. 868-byte `g_stat_state` was byte-identical to a fresh `NetStat_SnapshotFromPlayer(&scratch, &g_entity_pool, 258)` at frame 3. |
| Health at spawn is carried through | **PASS** | `player_spawn rc=0 health=599`; entity `+0xec` = 599; HUD state health = 599; dispatch stat health = 599. |
| No player ⇒ unpopulated, direct fallback | **PASS** | No-map run: `g_stat_populated=0`, `g_stat_state.health=0`, `Engine_StatState()` returns NULL, HUD falls back. `Engine_UpdateStatState` else-branch (`:974-977`) zeroes the local state. |
| Event ring / effects | **PASS WITH DISCLOSURE** | `handle_stat` only reads into `d->stat` (`dispatch.c:396-400`); it pushes no event. The engine never calls `NetDispatch_TakeEvent`. The ring therefore has occupancy 0 in this seam (drop-oldest logic exists at `dispatch.c:38-48` but is not exercised), and no event effects are applied. |
| Init/shutdown/re-init | **PASS WITH FINDINGS** | `ENT_Shutdown` clears `g_net_up` (`:596`) but does not call `NetLoopback_Destroy`/`NetLive_Reset`; the next `ENT_Init` memsets the loopback (`transport.c:120-124`) and `NetLive`/dispatch (`net_live.c:9-21`, `dispatch.c:8-19`), and `NetStat_Init` zeroes `g_net_prev`. The shared `g_net_baselines` array is **not** zeroed on re-init (latent, entity-path only). |

## Findings

### F1 — `prev` advances before the send succeeds (latent, not currently reachable)

`NetStat_WriteDelta` commits each emitted field to `prev` while building the body
(`stat_write.c:145-178`); `Engine_UpdateStatState` only afterwards calls
`NetLive_Send` and discards its result (`engine_subsystems.c:965-967`). A send
failure would therefore lose the field permanently: `prev` says it was sent,
`dispatch.stat` never receives it, and future deltas omit it.

Reachability in this wiring is nil: the loopback is the only sender, it queues at
most one ≤1024-byte frame per frame, the 8096-byte ring is pumped in the same
frame, and `NetLive_Send` only fails on bad arguments, a >1017-byte body, or a
transport error — none reachable for the ~15-40-byte STATINFO body. `NetLive_Pump`
would have to fail after a successful queue to expose it. Treat as a hardening
item: build into a scratch `prev`, send, then commit on success (or copy `prev`
back on failure).

### F2 — one item-count and one weapon-ammo entry per message (disclosed)

`stat_write.c` emits only the lowest changed bit for each array and updates only
that entry in `prev`. Several simultaneous ammo/count changes therefore converge
over successive frames. This is documented in `net/stat_write.h:33-38` and matches
the pinned retail quirk, so it is not a defect of this wiring; HUD may lag one
frame per additional changed entry.

### F3 — absent/dead player handling is presence-based, not death-based

The update branch tests `Entity_IsLive` (`engine_subsystems.c:961`), and
`Entity_IsLive` is exactly `Entity_IsPresent` / `ENTITY_FLAG_IN_USE`
(`entity.c:405-408`, `:757-762`). The comment at `:950-952` says a dead player
drives the fallback, but the predicate only observes presence. If death keeps the
slot in use, the stat path sends the clamped zero snapshot; if death clears the
flag, no delta is sent and `g_net_prev` stays at the pre-death values. On respawn
with values equal to `prev` no message is emitted, and the HUD is filled from
`dispatch.stat`, which still equals `prev`/current — correct while every send
succeeded, stale only under F1. No separate stale-state defect was observed in
the 3-frame run.

### F4 — baselines not reset on re-init (latent, entity-path only)

`NetDispatch_Init` resets the dispatch struct but not the caller-owned
`g_net_baselines` array. A second `ENT_Init` after prior entity traffic would
compare against stale baselines. The current seam sends only STATINFO, so this is
inert here; it would matter if entity deltas are later routed through this loop.

## Commands run

```
(cd src/engine/net/tests && make -s test)
  10 suites, 372 checks, 0 failures
  (sizebuf/msg 33+27, transport 42, reliable 37, entity_delta 47, stat 14,
   stat_live 25, stat_write 42, dispatch 85, net_live 20)

(cd src/engine && make -s)                         BUILD_OK
(cd src/engine && make -s boundary)                "engine-object undefined symbols:" (empty)
                                                   + "PAL boundary OK"
(cd src/engine && ./tnp_engine --frames 3)         exit 0; frames 1-3; 0 players
(cd src/engine && ./tnp_engine --vpk ../../TC/TNP.VPK --vpk ../../TC/MAPS.VPK \
    --map MAPS/COMPANY.VBM --frames 3)             exit 0; MAP loaded; player health 599;
                                                   frames 1-3; faces 0/5266
```

gdb checks used the built, unstripped ELF only to read static state; no debugger
writes were made.

## Conclusion

The uncommitted loopback wiring behaves as described for the exercised path:
a live player produces one class-1 STATINFO delta when state changes, it is pumped
back through loopback and dispatched, and the HUD state is byte-for-byte the live
entity snapshot (health 599 at spawn). The remaining issues are the pre-send
baseline commit (unreachable in this seam), the disclosed one-entry-per-message
delta rule, the presence-vs-death predicate, and the unreset entity baselines on
re-init.

## Re-audit — send baseline / init fixes (2026-12-05)

- **Verifier:** `litellm/deepseek-v4.1-flash` (`variant: high`) — same model as the first pass.
- **Change under review:** commit `7893cf0`; `git diff -- src/engine/engine_subsystems.c` was empty
  (the fix is committed, not outstanding working-tree state).
- **Method:** source + disassembly of the built ELF, corrected gdb forced-failure probe, normal
  3-frame flow, no-player run, baseline dirtied before `ENT_Init`, net tests/build/boundary.
- **Only artifact written:** this section.

### Verdict

**PASS — F1 and F4 are resolved.** A send failure no longer advances `g_net_prev`, the retry
emits the identical delta, the re-init clears `g_net_baselines`, and the measured stat flow and
no-player fallback still hold. F2 (one entry per message) and F3 (presence-vs-death) are unchanged
and remain disclosures, not regressions.

### Claims checked

| Claim | Result | Evidence |
|---|---|---|
| Failed send does not advance `prev` | **PASS** | `Engine_UpdateStatState` now builds into scratch `next`, sends, and commits only on `NetLive_Send(...) > 0` (`engine_subsystems.c:967-970`). Disassembly confirms the commit copy is guarded: `call NetLive_Send; test %eax,%eax; jle` past the 868-byte copy. Forced-failure gdb run (call skipped at its exact entry, so nothing queued): frame 1 attempted the unchanged 15-byte body with `prev=0`, then `pop=1 hud=0 disp=0 prev=0`. |
| Retry emits the same delta | **PASS** | Next frame's send attempt was again length 15 with the same body bytes (`27 03 00 00 00 57 02 c8 00 64 00 00 00`) and `prev=0` at entry; after the successful send `prev=599 hud=599 disp=599`. Frame 3 made no send and stayed at 599. |
| `g_net_baselines` clean on re-init | **PASS** | Dirtied the first four bytes to `de ad be ef` at `ENT_Init` entry; after the memset at `engine_subsystems.c:567`, bytes 0-15 were all zero. |
| Measured stat flow still holds | **PASS** | Normal 3-frame run: `pumps=3 dispatches=1 sends=1`; send buffer `01 01 00 00 00 0f 00 27 03 00` (class 1, seq 1, len 15, STATINFO, mask `0x3`); `seqOut=1 lastClass=1 lastSeq=1 dispatched=1`; 868-byte HUD state byte-identical to a fresh `NetStat_SnapshotFromPlayer`; health 599. |
| No-player fallback | **PASS** | No-map 3-frame run: `g_stat_populated=0`, `g_stat_state.health=0`. |
| Regression suite | **PASS** | Net tests 10 suites / 372 checks / 0 failures; `BUILD_OK`; `PAL boundary OK` with empty undefined-symbol list; headless no-map and `MAPS/COMPANY.VBM` runs exit 0. |

### Finding updates

**F1 — resolved.** The scratch-`next` plus success-only commit removes the pre-send mutation. The
forced-failure probe validates the caller's commit guard and identical retry body; it does not
independently re-exercise `NetLive_Send`'s internal argument/overflow/transport failure branches,
but those all return `<= 0` before the guarded commit.

**F4 — resolved, with an ordering note.** `ENT_Init` calls `NetLoopback_Init`/`NetLive_Init` and
then `memset(g_net_baselines, 0, ...)` inside the success block (`engine_subsystems.c:564-567`).
The clear therefore happens *after* `NetLive_Init`, not before it. This is safe in the current
wiring: `NetDispatch_Init` only stores the baseline pointer and does not read or pump, so no code
observes the array before the memset. If initialization fails, `g_net_up` stays 0 and the net path
is not entered. A future init that reads baselines earlier would need the memset moved ahead of
`NetLive_Init`.

**F2 / F3 — unchanged.** The one-lowest-entry-per-array emission rule and the
`Entity_IsLive` presence predicate are the same as the first audit.

### Re-audit commands

```
(cd src/engine/net/tests && make -s test)           10 suites, 372 checks, 0 failures
(cd src/engine && make -s)                          BUILD_OK
(cd src/engine && make -s boundary)                 PAL boundary OK; undefined symbols empty
(cd src/engine && ./tnp_engine --frames 3)          exit 0; 0 players
(cd src/engine && ./tnp_engine --vpk ../../TC/TNP.VPK --vpk ../../TC/MAPS.VPK \
    --map MAPS/COMPANY.VBM --frames 3)              exit 0; health 599
gdb: normal flow counts / state-vs-snapshot / forced failed send / baseline re-init
```

The forced-failure gdb run skipped `NetLive_Send` at its exact entry by restoring the caller
return address, so no message was queued; all other gdb runs were read-only inspections.
