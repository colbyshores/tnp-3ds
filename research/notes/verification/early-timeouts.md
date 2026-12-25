# Early-timeout fix verification

Reviewed by: **deepseek-v4.1-flash** (mandated adversarial verifier).
Scope: `evidence/change.diff`, `evidence/MEASURED.md`, `src/pal/n3ds/pal_gpu_n3ds.c`, `src/pal/n3ds/pal_n3ds.c`; libctru was checked by disassembling `libctru.a` (no build).

## Findings

### F1 — Persistent early timeout becomes a busy-spin (Medium)
`src/pal/n3ds/pal_gpu_n3ds.c:110-118`, `src/pal/n3ds/pal_n3ds.c:452-461`

Failing case: if the chip really hangs, or PPF/VBlank delivery stops during HOME/sleep, and the kernel returns `RD_TIMEOUT` immediately on every retry, `n3ds_gpu_idle` retries `LightEvent_WaitTimeout` at full speed for ~900 ms on the game thread instead of sleeping for 1 s; `G->early++` also counts every retry, so the final diagnostic is inflated. `top_wait` has the same spin for up to ~83 ms in the 1/12 s window. This is bounded, not endless, but pegs a core and starves other app work.

Fix: do not `continue` immediately. Sleep a short slice/backoff before retrying (e.g. `svcSleepThread(1000000)`), or count one early event per `n3ds_gpu_idle`/`top_wait` call rather than per retry; retain a single deadline.

### F2 — Retries re-arm the full timeout; 900 ms and 1/12 s accept early timeouts as real (Medium/Low)
`src/pal/n3ds/pal_gpu_n3ds.c:113-118`, `src/pal/n3ds/pal_n3ds.c:452-461`

Failing case: a spurious `RD_TIMEOUT` at 899 ms (`ms < 900`) does `continue`, then the next wait gets a fresh 1 s timeout, so recovery can take ~1.9 s. In `top_wait`, a spurious return at 80 ms (under 83.3 ms) retries with a fresh 100 ms timeout, delaying the no-refresh break to ~180 ms. Conversely, a genuine return at 900–999 ms (`n3ds_gpu_idle`) or 83.3–99.9 ms (`top_wait`) is accepted without retry, shortening the documented 1 s / 0.1 s limits; a persistent failure breaks `top_wait` at 83.3 ms, not the documented 0.1 s.

Fix: compute one absolute deadline (`from + timeout_ticks`) and pass the remaining time to each `LightEvent_WaitTimeout` call; compare against the requested timeout (or a much smaller tolerance), not arbitrary 900 ms / 1/12 s constants.

### F3 — Timeout path does not re-check completion before giving up (Low/Medium)
`src/pal/n3ds/pal_gpu_n3ds.c:112-122` (with `on_copied`, `:88-101`)

Failing case: the picture completes at the timeout boundary. libctru's `LightEvent_WaitTimeout` returns 1 immediately when `svcArbitrateAddress` reports `0x09401BFE`, without rechecking the event state. If `on_copied` has already set `G->buffer = -1` and signalled, `n3ds_gpu_idle` still logs "no answer for a second"; if it is racing, the waiter sets `G->eyes = 1` and calls `on_copied(NULL)` concurrently with the event thread, racing `copied`/`eyes`/`buffer` and possibly double-signalling/double-marking ready.

Fix: after any nonzero return, re-read `G->buffer` (or take a lock/atomic state snapshot) before declaring a timeout; if `G->buffer < 0`, simply consume the stale signal and return. Serialize the timeout path's `on_copied` call against the event-thread `on_copied`.

## Checked, not findings

- **New 3DS 804 MHz units:** `SYSCLOCK_ARM11` is the `svcGetSystemTick` rate per `libctru/include/3ds/os.h:16-17`; libctru's `osGetTime` divides ticks by 268111856 even when the CPU runs at LGR2/804 MHz, so the tick units are correct on New 3DS.
- **App-side LightEvent misuse / second waiter:** `G->done` is waited only from `n3ds_gpu_idle` (game thread paths); `top.room` only from `top_wait`; the helper thread only runs `draw`/`present` and does not call `n3ds_gpu_idle`. Disassembly confirms `LightEvent_WaitTimeout` returns 1 only when `svcArbitrateAddress` returns timeout code `0x09401BFE`; signals/condition-false take the loop and return 0 (after clearing a one-shot state). A lost signal would produce a late timeout after 1 s/0.1 s, not an immediate nonzero. The only app-side residue is a stale signalled event after the timeout path's `on_copied`, which costs one extra zero-return loop iteration, not a false timeout.
- **No unbounded loop found:** the 900 ms / 83.3 ms checks bound both loops as long as `svcGetSystemTick` advances; the stale-event path cannot spin forever because `G->buffer` is set to `-1` before `LightEvent_Signal`.

Verdict: **NEEDS CHANGES** — the 0 ms false-timeout workaround is directionally plausible but must avoid the busy-spin, use a remaining-time deadline instead of re-arming/full-threshold checks, and re-check completion before the timeout path declares failure.

## Resolution (after the review)

| | |
|---|---|
| F1 | Fixed: a pause of 0.1 ms before the wait is taken up again |
| F2 | Accepted: at worst a chip that hangs is given up after 1.9 s instead of 1 |
| F3 | Fixed: nothing is given up that has arrived |
