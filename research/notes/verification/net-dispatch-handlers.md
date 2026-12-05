# Verification — net dispatcher simple-message extension (`dispatch.*`, 0x02–0x35)

- **Subject:** uncommitted changes to `src/engine/net/dispatch.h`, `src/engine/net/dispatch.c`,
  `src/engine/net/tests/dispatch_test.c` (the extension that promotes HNAME/KICK/PAUSE/INFO/
  LITERAL/MUSIC/TRANSITION/NEWLEVEL/SHOWSCORES/PDDOPEN/CANCELTRANS from "unimplemented" to
  parse-and-store handlers).
- **Verifier model:** `litellm/deepseek-v4.1-flash`, reasoning variant `high`
  (independent adversarial pass; read-only; created only this file).
- **Scope basis:** `research/notes/analysis/netcode.md` §7.1; retail client `CL_HandleMsgs`
  (`0x419f80`) and the corresponding server writers in
  `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`; `src/engine/net/sizebuf.c`
  (`Msg_ReadString`); prior audit `research/notes/verification/net-dispatch.md`.
- **Verdict: FAIL** — two high-severity wire-format defects (PAUSE and MUSIC omit the trailing
  `MSG_RL` that both retail halves send/read), a coupled pair of non-discriminating tests, and a
  medium-severity commit-before-validation problem. The rest of the extension (including the
  NEWLEVEL/TRANSITION payloads called out in the brief) is wire-correct, memory-safe, and builds
  clean.

---

## Evidence used

The authoritative wire order is the writer's emission order; the retail client reader must agree.
For the two failing types the two retail halves agree exactly, so this is not a decompiler artifact:

```
PAUSE   writer FUN_00477830  decomp 105179-105184: byte 0, byte 0x23, MSG_WL(paused)
        writer FUN_00477830  decomp 106520-106525: byte 0, byte 0x23, MSG_WL(paused)
        reader CL_HandleMsgs decomp 23155:           DAT_006c174c = MSG_RL(&sb)
MUSIC   writer FUN_0047c390  decomp 108193-108196: byte 0, byte 0x2a, MSG_WL(song)
        writer FUN_0047c400  decomp 108210-108213: byte 0, byte 0x2a, MSG_WL(song)
        reader CL_HandleMsgs decomp 23162:           DAT_006c1754 = MSG_RL(&sb)
```

Both writers emit a 4-byte long after the type byte; both client arms read a 4-byte long. The
port's handlers read nothing.

Contrast with the types that were verified correct (writer → client reader):

```
0x02 HNAME       reader decomp 23119  MSG_RSTR                         (no server writer; see F6)
0x21 KICK        writers decomp 105245,105263,105454,…  MSG_WSTR       reader 23148 RSTR
0x24 INFO        writer  decomp 108495-108497           WSTR + WL      reader 23152 RSTR + RL
0x25 LITERAL     writer  decomp 106040-106042           one MSG_WSTR   reader 23157 one RSTR
0x2f TRANSITION  writer  decomp 105961-105963           one MSG_WSTR   reader 23168 RSTR
0x30 NEWLEVEL    writers decomp 108038-108041, 108092-108095  WL,WL,WL,WSTR
                                                          reader 23175 RL,RL,RL,RSTR
0x33 SHOWSCORES  writer  decomp 106089-106090           byte (RC)      reader 23186 RC
0x34 PDDOPEN     writer  decomp 106063-106064           MSG_WL         reader 23189 RL
0x35 CANCELTRANS writer  decomp 108603-108604           no payload     reader 23192 no read
```

---

## Findings

### F1 — HIGH — PAUSE (0x23) and MUSIC (0x2a) omit the trailing `MSG_RL`

**Location:** `src/engine/net/dispatch.c:103-109` (`handle_pause`), `src/engine/net/dispatch.c:148-154`
(`handle_music`); asserted as "no payload" in `dispatch.c:102,147`.

Retail PAUSE carries a long (the pause value, `0x23` followed by `MSG_WL(paused)` in
`FUN_00477830`, decomp 105179-105184 and 106520-106525); retail MUSIC carries a long (the song
number, `0x2a` followed by `MSG_WL(song)` in `FUN_0047c390`/`FUN_0047c400`, decomp 108193-108196,
108210-108213). The retail client reads the long in both arms (decomp 23155 and 23162). The port
handlers read neither.

Consequence on the wire: a real PAUSE/MUSIC packet leaves its 4-byte long unread, so the dispatcher
returns `NET_DISPATCH_MALFORMED` from the leftover check (`dispatch.c:244-245`) for **every**
well-formed retail packet, while still setting the flag (see F3). The `paused` field also cannot
represent retail's value: the handler always stores `1`, so a retail pause value of `0` (unpause)
can never be represented.

**Reproduction** (real `dispatch.c`/`sizebuf.c`, packet built in writer order; harness in
`/tmp/kilo/netverify/repro_dispatch.c`, plain and ASan/UBSan builds):

```
PAUSE{RL=1}:   rc=-1 (MALFORMED)   PAUSE after: paused=1
MUSIC{RL=5}:   rc=-1 (MALFORMED)   MUSIC after: music=1
```

**Impact:** Two of the eleven newly implemented types are not wire-compatible with the retail
server; on a real stream both are rejected and never take effect. Severity high (latent only because
the dispatcher has no transport caller yet, same caveat as the prior STATINFO audit).

**Fix direction:** read and store the trailing `MSG_RL` in both handlers (`paused = Msg_ReadLong(sb)`
and record the song value instead of a boolean latch); update `netcode.md` §7.1, which currently
says MUSIC is "(no payload)" (the PORT faithfully copied the doc's error). Keep the strict leftover
check.

### F2 — HIGH (coupled) — the PAUSE/MUSIC tests encode the payloadless shape, so they cannot catch F1

**Location:** `src/engine/net/tests/dispatch_test.c:155-158` (PAUSE), `:182-185` (MUSIC).

Both fixtures write only the type byte and then assert the flag, matching the buggy handlers. They
pass only because fixture and handler share the defect.

**Proof the tests are not discriminating:** a corrected handler that consumes `MSG_RL` returns
`MALFORMED` for these fixtures (the fixture has no long), so the current assertions
(`d.paused == 1`, `d.music == 1`) would fail against a correct implementation. This is the same
failure mode as the prior audit's F1/F2 (fixture built in the reader's order): the test validates
the port's own assumption, not the retail wire. It will need rewriting together with F1 (add the
`MSG_WL`/`Msg_WriteLong` payload).

**Fix direction:** write `Msg_WriteByte(0x23); Msg_WriteLong(v);` (and the same for 0x2a), and add a
second assertion that the stored value equals the wire value, including `0`.

### F3 — MEDIUM — handlers commit state before the strict leftover check

**Location:** `src/engine/net/dispatch.c:94-101` (`handle_kick` sets `kicked` after the read),
`103-109`, `111-126`, `156-177`, `199-205`; the leftover check runs afterwards at
`dispatch.c:244-245`.

Every handler writes its destination fields and returns `NET_DISPATCH_OK`; `NetDispatch_ServerToClient`
then rejects the message if bytes remain. So a message that is *reported* `MALFORMED` has already
mutated the dispatcher. This is observable with the current code because the real PAUSE/MUSIC
packets are malformed (F1) yet still latch `paused`/`music`:

```
PAUSE{0x23, 0x00} (extra byte): rc=-1 (MALFORMED)   after: paused=1
```

The same ordering exists for KICK (`kicked` before leftover), INFO (`mapName`/`playerCount` before
leftover), NEWLEVEL (args/map before leftover), and the flag handlers. There is no rollback, and
the header does not document the non-atomic contract. This is inconsistent with the entity-delta
path, which stages and commits, and it means "MALFORMED" does not imply "state unchanged".

**Impact:** a caller that discards a malformed message can still observe its partial effect. Not a
memory-safety issue, but a correctness/contract issue, especially once F1 makes real packets fail.

**Fix direction:** validate the full payload first (read into locals, verify `readPos == len`), then
assign the struct fields; or explicitly document that decode is non-atomic and that the caller must
`NetDispatch_Init`/ignore state on failure. Add a test that asserts state is unchanged after a
leftover-byte rejection.

### F4 — LOW — LITERAL "repeated RSTR to end" is more permissive than retail (and disables the leftover rule)

**Location:** `src/engine/net/dispatch.c:128-146` (`handle_literal`).

The retail writer emits exactly one `MSG_WSTR` (`FUN_00478c40`, decomp 106040-106042) and the retail
client reads exactly one `RSTR` (decomp 23157) before the global leftover check. `netcode.md` §7.1
says "repeated `RSTR`", and the port implements that loop.

For a well-formed single-string message the result is identical (`literal` == the string), so this
is wire-compatible in the common case. But the loop:

- accepts two or more strings, which retail would reject as leftover (`rc=OK, literalCount=2` in the
  repro vs retail `MALFORMED`);
- accepts an empty payload as `OK` with zero strings, whereas retail would short-read the required
  `RSTR`;
- makes the leftover rule vacuous for 0x25 (the loop always consumes to end), removing the
  validation that would otherwise catch a malformed packet.

**Reproduction:**

```
LITERAL{one "say hi"}: rc=1 OK  count=1 lit="say hi"
LITERAL{two "a","b"}:  rc=1 OK  count=2 lit="ab"   (retail: MALFORMED)
LITERAL{empty}:        rc=1 OK  count=0            (retail: SHORTREAD)
```

A single `RSTR` longer than the 256-byte local `piece` is silently truncated to 255 chars per piece
(`LITERAL{long600}` → `len=255, count=1`); this is bounded and NUL-safe (see Safety), but it is
data loss not disclosed by the header.

**Fix direction:** read exactly one `RSTR` (retail behavior) and let the leftover rule reject
extras; or, if the repeated form is an intentional port extension, document it and add a test for
the empty/multi-string arms. Correct §7.1 either way.

### F5 — LOW — test coverage gaps and a non-retail LITERAL fixture

**Location:** `src/engine/net/tests/dispatch_test.c` (whole file).

Present: one happy-path dispatch per type; truncation for HNAME and NEWLEVEL; leftover for PAUSE and
PDDOPEN; long HNAME; `Init` zeroing; the still-unimplemented set. Gaps:

- no truncation cases for INFO map / TRANSITION map / LITERAL; no leftover cases for HNAME, KICK,
  INFO, LITERAL, TRANSITION, NEWLEVEL (the generic leftover arm is only exercised via PAUSE/PDDOPEN);
- no assertion that a failed dispatch leaves state unchanged (F3);
- no assertion that `paused` can be cleared / stores the wire value (F1);
- the LITERAL fixture (`:171-180`) uses two strings, i.e. it encodes the §7.1 "repeated" shape that
  retail does not send, so it cannot detect F4;
- the KICK test's comment "(no transition)" is not actually asserted (there is no transition
  subsystem to observe), so it is vacuous rather than discriminating.

**Fix direction:** add the missing truncation/leftover/rollback cases and a single-string LITERAL
fixture; pair each with the F1/F3 fixes.

### F6 — INFO — items verified correct (non-defects)

- **Payloads that match retail exactly:** HNAME (`RSTR`), KICK (`RSTR`, reason; no transition, as
  documented), INFO (`RSTR` map + `RL` playerCount), TRANSITION (`RSTR` map), NEWLEVEL
  (`RL,RL,RL` + `RSTR` map, exact order), SHOWSCORES (byte), PDDOPEN (`RL`), CANCELTRANS (no
  payload). The brief specifically asked about NEWLEVEL/TRANSITION: both are exactly the §7.1 and
  decompiled order.
- **HNAME is dormant but shape-correct:** the retail client arm reads one `RSTR` (decomp 23119),
  but the server explicitly rejects a received 0x02 as illegal (decomp 108364) and no server writer
  for 0x02 exists in this binary. The port's `RSTR` read is correct; it simply has no producer.
- **No downstream effects added:** `dispatch.c` contains no `CON_`, `Cbuf`, `CL_`, `MID_`, map-load
  or audio calls (only comments naming them). KICK/TRANSITION/NEWLEVEL/LITERAL are parse-and-store,
  which the header states explicitly. `NET_DISPATCH_OK` means "consumed and stored", not "effects
  applied"; that is disclosed, so callers must inspect `kicked`/`paused`/etc.
- **Scope:** the diff only adds `lastType` and the new `case`s; the 0x27 STATINFO and 0x2d ENTITY
  arms are unchanged. The unimplemented set correctly shrinks to the 11 remaining types; 0x42/0x43
  arms unchanged; unknown types still return `MALFORMED`.
- **`lastType`:** set immediately after a successful type read (`dispatch.c:217`), so it is recorded
  for OK, MALFORMED, UNIMPLEMENTED and unknown types alike; only an empty buffer (type read fails)
  leaves it unset. This matches the "every dispatched type" claim.
- **Constants:** `NET_DISPATCH_NAME_MAX 64` equals `MAP_NAME_MAX` (`src/engine/map/map.h:160`);
  `NET_DISPATCH_TEXT_MAX 256` is disclosed as storage, not a wire constant. Neither is used as a
  protocol width, so no invented wire constant.
- **No per-message reset, only `Init`:** fields (and the flag latches) persist across dispatch until
  `NetDispatch_Init`. That is consistent with an accumulator-style struct, but it is why F1's
  `paused=1` latch can never return to 0. Documented by `Init`; not raised as its own defect.

---

## Safety analysis (truncation / long strings / loop termination)

- `Msg_ReadString` (`src/engine/net/sizebuf.c`) writes at most `cap-1` bytes and always
  NUL-terminates on success; on a missing terminator it sets the destination to `""`, poisons the
  buffer and returns 0. Each handler maps that to `NET_DISPATCH_SHORTREAD`. No overflow is possible
  from the bounded fields (64/256).
- `handle_literal` re-checks `readPos < len` each iteration; `Msg_ReadString` consumes at least one
  byte per call and consumes to end on failure, so the loop always terminates and never spins. The
  `strncat` room computation clamps at 0, so the accumulator cannot overflow and stays terminated.
- Verified with an ASan+UBSan build of the full `dispatch_test.c` (32/32 checks) and of the
  reproduction harness (including the 600-char literal): both exit 0 with no diagnostics.

---

## Commands run / counts

| command | result |
|---|---|
| `make -C src/engine/net/tests test` | 8 suites, **257 checks, 0 failures**; `dispatch: 32 checks, 0 failures` |
| `make -C src/engine` | `Nothing to be done for 'all'` (target up to date; no compile/link errors) |
| `make -C src/engine boundary` | `engine-object undefined symbols:` (none) → `PAL boundary OK` |
| ASan+UBSan `dispatch_test` (built in `/tmp/kilo`) | exit 0, 32/32, no diagnostics |
| ASan+UBSan repro harness | exit 0, no diagnostics |

Per-suite: huffman 33, sizebuf 27, transport 42, reliable 37, entity_delta 47, stat 14, stat_live 25,
dispatch 32 — all 0 failures. `dispatch.c` also compiled cleanly with `-Wall -Wextra` in the test and
ASan builds.

---

## Recommendation

FAIL. Fix F1 (read the PAUSE/MUSIC `MSG_RL`) and rewrite its tests (F2); address F3 (validate then
commit) while doing so; decide on F4 (retail single-`RSTR` vs documented repeat) and correct
`netcode.md` §7.1 for 0x2a/0x25/0x23. The remaining handlers, effect-freedom, bounds, constants and
scope are sound.

---

## Re-verify 2026-12-05 — updated tree (post-fix)

- **Verifier model:** `litellm/deepseek-v4.1-flash`, reasoning variant `high` (independent
  read-only pass; appended only this section, edited nothing else).
- **Verdict: PASS WITH FINDINGS.** The F1/F2/F3/LITERAL fixes are substantively correct and the net
  suite is green. One medium validation gap remains in exactly the two F1 handlers (a type-only
  PAUSE/MUSIC is accepted and latches), plus two low documentation/semantics nits and one
  documented entity-transaction residual.

### What was checked against the updated code

- **F1 handler shape:** `handle_pause` and `handle_music` now store `(int)Msg_ReadLong(sb)`
  (`dispatch.c:105-109`, `:150-154`). For well-formed packets this consumes exactly the retail long
  (writer `MSG_WL(paused/song)`, reader `MSG_RL`; decomp 105179-105184/106520-106525, 108193-108196/
  108210-108213, readers 23155/23162). Repro: `PAUSE{RL=1}` → `OK, paused=1`; `MUSIC{RL=5}` →
  `OK, music=5`.
- **F2 fixtures:** PAUSE 0 and 1 and MUSIC 5 are now built with `Msg_WriteLong` and assert the
  stored value (`dispatch_test.c`); they are discriminating.
- **F3 transaction:** `tmp = *d;` then every `case` calls the handler with `&tmp`; the leftover
  check runs before `tmp.lastType = type; *d = tmp;`. `NetStatState` is an all-value struct (no
  pointers), so the copy is a sound staging buffer for STATINFO and the simple handlers. Repro:
  `PAUSE{RL=7,extra}` → `MALFORMED, paused=42` seeded-unchanged (test asserts this).
- **LITERAL:** one `RSTR` (`dispatch.c:130-136`); a second string is leftover. Repro: one → `OK,
  count=1, "say hi"`; two → `MALFORMED`.
- **Doc:** `netcode.md` §7.1 rows now read `0x23 MSG_RL pause value`, `0x25 one RSTR`,
  `0x2a MSG_RL song number`, and the 2026-12-05 correction block cites the correct writer/reader
  lines (105179-105184/106520-106525 @23155; 108193-108196/108210-108213 @23162; 106040-106042
  @23157). Accurate.

### (a) Both handlers consume the long, but a type-only truncation still latches — MEDIUM

The handlers consume the long when present, and a second trailing byte is rejected without commit
(F3 works). However, neither handler checks `sb->underread` after `Msg_ReadLong`. `msg_need` sets
`underread` and returns 0 **without advancing `readPos`** (`sizebuf.c:49-50,164-173`), so for a
message that is only the type byte (`len == readPos == 1`) the leftover check `readPos != len`
passes and the call commits a fabricated value:

```
type=0x23 payload=0 bytes: rc=1 OK      paused=0  lastType=0x23   <-- accepted, latched
type=0x2a payload=0 bytes: rc=1 OK      music=0   lastType=0x2a   <-- accepted, latched
type=0x23 payload=1..3     : rc=-1 MALFORMED          (no latch)
type=0x2a payload=1..3     : rc=-1 MALFORMED          (no latch)
type=0x23 payload=4       : rc=1 OK      paused=0x11111111
```

So check (a)'s "cannot latch on a malformed packet" holds for well-formed and partial (1–3 byte)
payloads but **not** for the degenerate 1-byte message: a truncated PAUSE is accepted as
"unpause" (`paused=0`) and a truncated MUSIC as song 0, and `lastType` is committed. Every other
long/byte reader (`handle_info`, `handle_newlevel`, `handle_showscores`, `handle_pddopen`) guards
with `if (sb->underread) return NET_DISPATCH_SHORTREAD;`; these two are the outliers.

**Fix:** add `if (sb->underread) return NET_DISPATCH_SHORTREAD;` after `Msg_ReadLong` in both
handlers (this also turns the 1–3-byte cases from `MALFORMED` into the correct `SHORTREAD`), and add
a type-only PAUSE/MUSIC test (the suite currently has a type-only case only for SHOWSCORES). No
memory-safety impact; ASan/UBSan clean.

### (b) Transaction covers every handled type's struct state; ENTITY pool is a documented residual

The commit is all-or-nothing for the `NetDispatch` struct: every handled `case` runs on `&tmp`, and
`*d = tmp` happens only after the leftover check. That includes STATINFO (staged in `tmp.stat`),
the flag handlers, and the string/long handlers. The 0x43/0x42/default arms return without
committing. This is correct and consistent.

Residual: `handle_entity` calls `NetEntityDelta_Read(..., &d->pool->slots[idx], &d->baselines[idx])`
(`dispatch.c:64-72`) where `d` is `&tmp`; `tmp.pool`/`tmp.baselines` are shallow copies of the
pointers, so deltas are applied **in place to the live pool**. A short/malformed ENTITY that fails
mid-record does not roll back already-applied records. Repro (count=2, valid first delta, 3-byte
truncated second): `rc=0 SHORTREAD, lastEntityCount=0` (not committed) but the first slot's yaw is
already mutated (`0.234`). This is acceptable/consistent **if** documented: it is the pre-existing
streaming semantics of the entity-delta reader and matches retail's read-and-apply loop; full
atomicity would need staged slots or a two-pass parse. The stale contract to state is: "dispatch
failure leaves the struct fields unchanged, except ENTITY, which may leave already-read deltas
applied to the pool/baselines." (The prior non-transactional code had no such mixed contract; this
is a documentation gap, not a new fault in the entity reader.)

### (c) LITERAL matches the single-string writer; stale comments remain — LOW

Behavior is correct (one `RSTR`; a second string is leftover and the test catches it). But the
comment above `handle_literal` still says "repeated RSTR to end of buffer … consume every RSTR and
accumulate them into a bounded buffer", and `dispatch.h` still labels `literal` as
"(bounded concat)". Both now describe the pre-fix implementation. Update the comments to "one
`RSTR`" and drop the concat wording.

### (d) Doc correction is accurate — PASS

The §7.1 rows and the dated correction block match the decompiled writers/readers (line ranges and
register/reader sites verified above). No inaccuracy found.

### (e) No other regression — one semantics change to reconcile

- Net suite: all green, `dispatch: 34 checks, 0 failures` (up from 32; the two new PAUSE-value
  assertions). Full suite: huffman 33, sizebuf 27, transport 42, reliable 37, entity_delta 47,
  stat 14, stat_live 25, dispatch 34 — 0 failures.
- `make -C src/engine boundary` → `engine-object undefined symbols:` (none) → `PAL boundary OK`.
- `lastType` semantics changed: it is now assigned only inside the successful commit
  (`dispatch.c:233-234`). A `MALFORMED`/`UNIMPLEMENTED`/unknown message leaves `lastType` stale
  (repro: seeded `0x99` stays `0x99` after a malformed PAUSE; after `Init` it stays `0x00`). The
  header still says `/* last message type byte dispatched */`, which no longer matches. Either set
  `lastType` before the switch (diagnostic semantics, outside the parsed-state transaction) or
  reword the comment to "last successfully dispatched type".

### Re-verify findings

| id | sev | finding |
|----|-----|---------|
| R1 | MEDIUM | type-only PAUSE/MUSIC missing `sb->underread` guard → `OK` + latch (`paused=0`/`music=0`), `lastType` committed. Add the guard; add a type-only test. |
| R2 | LOW | `lastType` now success-only; header comment says "last … dispatched". Reconcile code/comment. |
| R3 | LOW | stale LITERAL comments (`dispatch.c` "repeated RSTR"/"accumulate"; `dispatch.h` "bounded concat"). |
| R4 | INFO | ENTITY deltas apply in place and are not rolled back on mid-record failure; acceptable/consistent with the entity-delta design, but document the mixed transaction contract. |

### Re-verify command log

| command | result |
|---|---|
| `make -C src/engine/net/tests test` | 8 suites, **dispatch 34/0**, all suites 0 failures |
| `make -C src/engine boundary` | no undefined symbols → `PAL boundary OK` |
| ASan+UBSan repro (valid / truncated / leftover PAUSE+MUSIC, LITERAL, ENTITY) | exit 0, no diagnostics |

**Re-verify verdict: PASS WITH FINDINGS.** F1/F2/F3 and the LITERAL/doc corrections are verified
for well-formed packets and for the leftover path. R1 is the one substantive residual (a 1-byte
truncated PAUSE/MUSIC is accepted and latched); R2/R3 are wording/semantics reconciliations; R4 is
an acceptable entity-delta limitation that should be stated in the header.
