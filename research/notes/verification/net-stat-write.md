# STATINFO delta writer + dispatch event ring — adversarial verification

**Reviewer model:** `litellm/deepseek-v4.1-flash` (variant `high`).
**Date:** 2026-12-05.
**Scope (read-only):** `src/engine/net/stat_write.c`, `stat_write.h`,
`src/engine/net/stat_live.c`, `stat.h`, `src/engine/net/stat.c`,
`src/engine/net/dispatch.c`, `dispatch.h`, `src/engine/net/tests/stat_write_test.c`,
`tests/dispatch_test.c`, `tests/Makefile`.
**Pinned source:** `/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`
(read-only). No Ghidra workspace was opened or mutated and `/mnt/nas/Vaults` was not
touched. Only this file was written in the repository.
**Method:** line-by-line writer/reader/decompile comparison, removal/restore state
tracing, event-ring inspection, rebuild + full use of the shipped suites, engine build
and boundary check.

---

## Verdict

**PASS WITH FINDINGS.**

The writer's mask bits, field order, widths, type byte, zero-mask gate and
one-count/one-ammo-per-message rule match `FUN_0047b850` and `CL_StatInfo`, and the
loopback reaches the same client state. The one substantive finding is a wire-level
divergence on inventory/weapon chain **removals**: the port streams a zero count/ammo
for a bit that is no longer in the chain, which retail never does. Client state still
converges, so this is Low severity, not a blocker.

| # | Check | Verdict |
|---|---|---|
| 1 | Masks/widths/order vs retail writer (b) and reader (c) | **PASS** — exact for the mapped fields. |
| 2 | Previous-state / zero-mask semantics | **PASS** — mask 0 sends nothing; prev updates only emitted fields. |
| 3 | One item count + one weapon ammo, selection rule | **PASS WITH FINDING (F1)** — one per message, but removed bits can occupy the slot. |
| 4 | Loopback convergence | **PASS** — full-state deltas, class-0 and class-1, converge; identical state is empty. |
| 5 | Event ring boundaries / TakeEvent / commit-on-success | **PASS** — 32-slot FIFO, drop-oldest, events only on successful commit; tests cover it. |
| 6 | Test discrimination / net-engine-boundary runs | **PASS (gaps noted)** — net 372 checks, 0 failures; engine builds; `PAL boundary OK`. |

---

## Writer vs retail (b) and reader (c)

Retail emit section `decomp:107886-107944` and port `stat_write.c:108-141` agree
byte-for-byte on order:

| mask | field | retail | port |
|---|---|---|---|
| `0x1` | short health | `107892-107893` | `stat_write.c:111-112` |
| `0x2` | four shorts | `107896-107900` | `:113-115` |
| `0x4` | long flags | `107903-107904` | `:116-117` |
| `0x80` | long stat8[0] | `107907-107908` | `:118-119` |
| `0x8000` | short stat16 | `107911-107912` | `:120-121` |
| `0x08000000` | long item mask | `107915-107916` | `:122-123` |
| `0x20000000` | byte current item bit | `107919-107920` | `:124-125` |
| `0x10000000` | byte index + short item count | `107923-107925` | `:126-129` |
| `0x01000000` | long weapon mask | `107928-107929` | `:130-131` |
| `0x04000000` | byte current weapon bit | `107932-107933` | `:132-133` |
| `0x02000000` | byte index + short weapon ammo | `107935-107937` | `:134-137` |
| `0x20` | long stat6 | `107939-107940` | `:138-139` |
| `0x40` | long stat7 / armor | `107942-107943` | `:140-141` |

The port reader is in the same order (`stat.c:74-108`), so writer/reader round-trip is
correct. `stat_write_test.c:135` asserts the fixture's full mask `0x3F000063` and
`:137` asserts the 39-byte body; arithmetic checks out
(`5 + 2 + 8 + 4 + 1 + 3 + 4 + 1 + 3 + 4 + 4 = 39`).

Framing is correct: the body begins with type `0x27` (`stat_write.c:109`); the class
byte is added by `NetLive` (§5), not duplicated here.

Clamp semantics are as documented: the port compares/writes the clamped snapshot
(`stat_live.c:96-109`), whereas retail writes raw shorts (`decomp:107893,107897-107900`)
and the reader clamps (`stat.c:77,80`). For in-range values the bytes are identical;
out-of-range values diverge on the wire but converge to the same clamped client value.
This is disclosed in `stat_write.h:21-27`.

`stat6`/`stat7` are the last fields in both retail and the port, not before
`stat8`/`stat16`. The older block comment in `stat.h:7-18` lists them before
`stat8`/`stat16`; that comment is wrong (pre-existing, not introduced by this slice).
`stat_write.h:6-20` and `stat.c` are right.

---

## F1 (Low) — removed chain entries emit a zero count/ammo retail never sends

`first_changed` scans all 32 array slots (`stat_write.c:46-55`, called at `:86,93`)
without asking whether the bit is still in the current mask. The snapshot zeroes the
whole count/ammo arrays before the walk (`stat_live.c:89` via `NetStat_Init`) and only
fills bits present in the chain (`stat_live.c:72-75`), so a removed entry looks like a
count change from a stale non-zero `prev` value to `0`.

Retail only compares counts inside the chain walk
(`decomp:107821-107843` items, `107851-107873` weapons), and its removal path only
clears the leftover mask bits (`107844-107846`, `107874-107876`); it never compares or
writes the removed entry's count/ammo.

Concrete trace using the shipped fixture (I1 bit1 count 3 -> I2 bit3 count 5, W1 bit0
ammo 42, W2 bit2 ammo 7) after the full state has been streamed and I2 is unlinked:

- current item mask `0xA -> 0x2`, so `0x08000000` is emitted by both.
- port: `prev.itemCount[3]` is `5`, `cur.itemCount[3]` is `0`, so `first_changed`
  returns 3 and the same message also carries `0x10000000`, index 3, count 0.
  Body: `1 + 4 + 4 + 1 + 2 = 12` bytes.
- retail: the walk sees only I1; the leftover mask bit is cleared, no count is
  compared. Body: `1 + 4 + 4 = 9` bytes.
- On restore, the port's `prev[3]` is now 0, so it re-emits `0x10000000` with count 5;
  retail's `prev[3]` has stayed 5, so it emits only the mask.

`stat_write_test.c:193-215` executes exactly this sequence, but only asserts the mask
bits and the restored count; it does not assert the extra `0x10000000`/count field on
removal, and its restore assertion actually encodes the divergent behavior. Convergence
is unaffected: while the bit is absent the count is unused, and on restore both sides
report 5. The visible defect is only wire size/timing (one present entry's pending
count can be delayed by one message; a mass removal drains one zero per message).

**Fix sketch:** restrict `first_changed` to bits set in `cur.itemMask` /
`cur.weaponMask`, and do not update/clear `prev` counts for absent bits. That matches
retail exactly (stale prev counts for absent bits are never compared while absent, and
match on re-add). Alternatively, clear absent prev counts without emitting. Since the
port has no production caller of `NetStat_WriteDelta` yet (only the test), impact today
is latent.

---

## F2 (Info) — first-delta current-bit byte may differ for bit 0

`NetStat_Init` sets `prev.currentItemBit/currentWeaponBit = -1` (`stat.c:25-26`), while
retail's per-player previous record is plausibly BSS-zero (`decomp:107838,107868`
compare against the previous byte, so a fresh zero record suppresses the byte for bit 0).
If a player's first current bit is 0, the port emits `0x20000000`/`0x04000000` with
byte 0 on the first delta where retail would not. The client's default is also 0, so the
result is identical; this is a one-byte wire difference only. Not counted as a defect
because the retail record's initialization was not pinned, but it is another case where
"byte-identical" (`stat_write.h:27`) is not literally true.

---

## F3 (Info) — build artifact not ignored

`src/engine/net/tests/stat_write_test` is built by the suite but is not listed in
`.gitignore` (the other nine net-test binaries are, `.gitignore:118-130`). It currently
shows as an untracked file. Add the path or clean it; no functional impact.

---

## Dispatch event ring

- 32 slots (`dispatch.h:97`), FIFO from `evHead`, count bounded; full ring drops the
  oldest and advances `evHead` (`dispatch.c:38-49`). Order remains correct after
  overwrite because the new event lands in the freed oldest slot.
- `TakeEvent` returns the oldest, decrements count, advances head; empty/null returns 0
  (`dispatch.c:51-59`).
- `ServerToClient` parses into a working copy and commits `*d = tmp` only after the
  success + leftover checks (`dispatch.c:575,609-616`). A short read or leftover byte
  discards all events and parse state from that message.
- Tests cover empty, FIFO, saturation (37 pushes -> first kept is #5), commit-on-success
  for a leftover/short STARTSOUND/STOPSOUND, and all 10 event payloads
  (`dispatch_test.c:692-899`).
- Gaps: no test reuses the ring after a partial drain (wrap with non-zero `evHead`);
  logic is correct by inspection. `handle_statdown` stores `statDown[2]` but pushes no
  event even though retail's `FUN_0041b1e0` calls a downstream routine
  (`decomp:24325-24327`); the header's blanket "each ... downstream effect" sentence is
  broader than the enumerated 10 event types. Informational only (no event consumer
  exists; same is true of other stored-only types).

---

## Test / build evidence (run this slice)

```
set -o pipefail; make -C src/engine/net/tests test 2>&1 | grep -E "checks, [0-9]+ failures"
33 checks, 0 failures            (huffman)
27 checks, 0 failures            (sizebuf)
transport: 42 checks, 0 failures
reliable: 37 checks, 0 failures
entity_delta: 47 checks, 0 failures
stat: 14 checks, 0 failures
stat_live: 25 checks, 0 failures
stat_write: 42 checks, 0 failures
dispatch: 85 checks, 0 failures
net_live: 20 checks, 0 failures
= 372 checks, 0 failures; pipeline_rc=0
```

`make -C src/engine` -> builds and links `tnp_engine` cleanly (exit 0), including
`net/stat_write.o`. `make -C src/engine boundary` -> `PAL boundary OK` (exit 0; the two
pre-existing `engine_frame.c` unused-variable warnings remain).

Writer tests are discriminating on exact masks, width, round-trip, clamps, zero delta,
one-per-message, current-bit suppression, seeded unmapped fields, invalid args, short
buffer, and full class-0/class-1 loop convergence. Remaining gaps: F1's removal field,
weapon removal, a non-ascending chain order (the fixtures all use chains whose order
equals bit order, so the documented lowest-index deviation is never distinguished), and
negative int16 counts.

---

## Bottom line

The dispatch ring is correct at its boundaries and commit-on-success behavior is real.
The STATINFO writer reproduces retail's masks, order, widths and one-per-message rule;
the only substantive divergence is extra zero count/ammo fields on chain removal
(F1), which converges client-visible state but is not byte-identical and is not
disclosed. With F1 fixed (or explicitly documented), I would call this slice exact.

---

## 2026-12-05 — Re-verification after fixes

**Reviewer:** `litellm/deepseek-v4.1-flash` (variant `high`), same scope/method.
**Verdict: PASS.** F1, the `stat.h` ordering comment, and F3 are fixed; no new
defect found. Only this note was written.

**F1 fixed — removal and re-add now match retail.** `first_changed` takes the
current mask and only compares bits still present (`stat_write.c:48-56`; callers
`:88,:95`), so an absent bit can no longer be mistaken for a count/ammo change to
zero. Trace of the shipped fixture after I2 (bit 3, count 5) has been streamed and
is then unlinked: item mask `0xA -> 0x2`, current bit unchanged (1 == 1), and no
present-bit count differs, so the emitted mask is `0x08000000` only. Body width is
`1 + 4 + 4 = 9` bytes, matching retail's 9. On restore (`0x2 -> 0xA`) the count is
still 5 against `prev`'s retained 5, so the message is again `0x08000000` only, 9
bytes, with no `0x10000000`. `prev` is intentionally not cleared for absent bits,
which is what makes a re-add with a *changed* count still stream; a re-add with the
same count relies on the client's retained count. Both widths and masks were
confirmed on a `-g` build in `/tmp` (repo untouched) under gdb at
`stat_write_test.c:200/210`: `removal n=9 mask=0x08000000`,
`readd n=9 mask=0x08000000`.

**Re-add test now correct.** The clamp check parses into `got2`, so `got` stays at
the post-second-delta state (`itemCount[3] == 5`); the removal/re-add reads update
only the mask. `stat_write_test.c:210-218` asserts no `0x20000000`, no
`0x10000000`, restored mask `0xA`, and `got.itemCount[3] == 5`. That is the
retail-consistent assertion and preserves client state across the clamp check, as
claimed (the old test encoded the divergent re-send).

**Other fixes.** `stat.h:6-20` now lists stat6/stat7 last, matching the writer and
reader. `.gitignore:131` ignores the `stat_write_test` binary; `git check-ignore`
matches it and it no longer appears untracked (the `.c` source remains untracked by
design).

**Runs.** Net suite: 33+27+42+37+47+14+25+42+85+20 = **372 checks, 0 failures**
(`stat_write` 42/0). `make -C src/engine` links `tnp_engine` cleanly including
`net/stat_write.o`; `make -C src/engine boundary` -> `PAL boundary OK`.

**Residual, informational.** The shipped test still does not assert the removal or
re-add widths (confirmed externally above); weapon removal, non-ascending chain
order, and negative int16 counts remain untested. F2 (a first-delta current bit 0
byte that a fresh BSS-zero retail prev would suppress) is unchanged and still
unpinned; the earlier dispatch `STATDOWN` note is also unchanged. None of these
affect the verdict.

**Bottom line:** F1 is fixed exactly and the re-add test now matches retail:
**PASS**.
