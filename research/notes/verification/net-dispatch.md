# Verification — netcode message-dispatch slice (`stat.*`, `dispatch.*`)

- **Subject:** `src/engine/net/stat.h/.c` (STATINFO state), `src/engine/net/dispatch.h/.c`
  (server→client dispatcher subset), `src/engine/net/tests/stat_test.c`, `dispatch_test.c`.
- **Verifier model:** `litellm/deepseek-v4.1-flash`, reasoning variant `high`
  (independent adversarial pass; read-only).
- **Scope basis:** netcode.md §5, §6.1, §7.1; decompiled `CL_StatInfo` `FUN_0041b220` @
  `0x41b220` (decomp 24334–24500) and the STATINFO writer `FUN_0047b850` @ `0x47b850`
  (decomp 107745–107943) in `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`.
- **Verdict: FAIL** — one high-severity wire-format defect (STATINFO reader field order) plus a
  coupled non-discriminating test. Everything else in the slice is sound and the build is clean.

---

## Evidence used

The authoritative wire order is the writer's emission order (netcode.md §6.3/§7.1, and the
decompiler's `CL_StatInfo` reads in the same order — the two retail halves agree exactly):

```
mask                     MSG_WL                    decomp 107890
0x0000001  health        MSG_WS                   107893
0x0000002  four shorts   MSG_WS ×4                107897-107900
0x0000004  flags         MSG_WL                   107904
0x0000080  stat8         MSG_WL                   107908
0x0008000  stat16        MSG_WS                   107912
0x8000000  item mask     MSG_WL                   107916
0x20000000 current item  byte                     107920
0x10000000 item idx+count byte + MSG_WS           107924-107925
0x1000000  weapon mask   MSG_WL                   107929
0x4000000  current weapon byte                    107933
0x2000000  weapon idx+ammo byte + MSG_WS          107936-107937
0x0000020  stat6         MSG_WL                   107940
0x0000040  stat7         MSG_WL                   107943
```

`CL_StatInfo` consumes the identical order: mask 24352; `0x80..0x4000` 24392–24420; `0x8000`
24424; `0x8000000` 24428; `0x20000000` 24432; `0x10000000` 24436; `0x1000000` 24441;
`0x4000000` 24445; `0x2000000` 24449; `0x20` 24454; `0x40` 24458.

---

## Findings

### F1 — HIGH — STATINFO reader order does not match the writer (protocol misparse)

**Location:** `src/engine/net/stat.c:70-102` (reader branch chain); the same wrong order is
asserted as "pinned by the writer" in `src/engine/net/stat.h:4-21`.

The port reads the conditional fields in this order:

```
0x1 health, 0x2 four, 0x4 flags, 0x20 stat6, 0x40 stat7,
0x80..0x4000 stat8, 0x8000 stat16,
0x1000000 weapon mask, 0x2000000 weapon ammo, 0x4000000 current weapon,
0x8000000 item mask, 0x10000000 item count, 0x20000000 current item
```

That is **not** the writer/reader wire order. Inversions that misparse any packet carrying more
than one of the affected bits:

| pair | wire emits | port reads |
|------|-----------|-----------|
| `0x20`/`0x40` vs `0x80`/`0x8000` | `0x80`,`0x8000`, … , `0x20`,`0x40` (last) | `0x20`,`0x40` **first** |
| item block vs weapon block | item (`0x8000000`,`0x20000000`,`0x10000000`) before weapon | **weapon first** |
| `0x4000000` vs `0x2000000` | current weapon **then** ammo | ammo **then** current |
| `0x20000000` vs `0x10000000` | current item **then** count | count **then** current |

The first mismatch and the block swap are not cosmetic: `0x20` (stat6) and `0x40` (stat7) are
emitted at the very end of the packet, but the port consumes them as if they came immediately
after `0x4`. Because `Msg_ReadLong` is a fixed 4-byte read, the port then walks the rest of the
packet off by the consumed bytes and every later field is read from the wrong offset.

**Reproduction** (built against the real `stat.c`/`sizebuf.c`, packet assembled in writer order):

```
Case A  mask=0x4|0x80|0x20, wire: flags, stat8, stat6
        reader => flags=AAAA0004 stat8[0]=66660020 stat6=88880080   (stat8/stat6 swapped)
Case B  mask=0x1000000|0x8000000, wire: itemMask, weaponMask
        reader => weaponMask=0000000A itemMask=00000005             (masks swapped)
Case C  mask=0x4000000|0x2000000, wire: currentWeapon=3, ammoIdx=3, ammo=77
        reader => currentWeaponBit=0, weaponAmmo[3]=19715           (current=0, ammo=0x4D03)
```

**Impact:** The STATINFO decoder is not wire-compatible with the retail server. Since the writer
sets one mask bit per *changed* field and sends them all in one message, realistic packets set
several of these bits and will misparse. This is a decoding failure of the slice's primary
deliverable, not an edge case. Severity high (not currently live only because the dispatcher has
no transport callers yet — see F6).

**Fix direction:** reorder `NetStat_Read` to the writer/reader order above; the clamps, `rebuild()`
and index handling are correct and can stay.

### F2 — HIGH (coupled) — the STATINFO test encodes the same wrong order, so it cannot catch F1

**Location:** `src/engine/net/tests/stat_test.c:22-42`.

The multi-field packet is hand-built in the *reader's* order — mask includes
`0x20|0x40|...|0x8000000` (lines 22–24), then it writes flags, **stat6 (line 31), stat7 (line 32)**,
stat8 (line 33), stat16 (line 34), then **weapon** (35–38), then **item** (39–42). That is exactly
the buggy decode order, so the test passes only because reader and fixture share the defect.

**Proof the test is not discriminating:** compiling the unmodified `stat_test.c` against a
corrected (writer-order) reader produces **8 failures / 13** on the very packet it claims to
validate ("stat packet reads", "flags/stat6/stat7", "stat8[0] and stat16", weapon list, ammo,
current ammo helper, item list, armor popcount). A correct implementation fails this test; the
incorrect one passes it.

`dispatch_test.c:47-53` compounds this: its STATINFO case is health-only (`mask=0x1`), so the only
end-to-end dispatch test never exercises more than one conditional field and cannot reveal the
reordering either.

**Fix direction:** build the fixture in writer order (stat6/stat7 last, item before weapon, current
before count/ammo) and add a packet with ≥4 fields set. The current test would then fail as it
should until F1 is fixed.

### F3 — LOW/MEDIUM — `stat.h` documents an order the writer does not emit

**Location:** `src/engine/net/stat.h:4-21`.

The header comment lists "…flags; 0x20 stat6; 0x40 stat7; 0x80..0x4000 …; weapon …; item …", and
attributes that order to `FUN_0047b850`. The decomp (107890–107943) shows stat6/stat7 last and the
item block before the weapon block. This is the likely root cause of F1 and will mislead any
reimplementation or future audit that trusts the header over the binary.

### F4 — LOW — "recognized but unimplemented" set omits CL cases `0x42`/`0x43`

**Location:** `src/engine/net/dispatch.c:20-31`.

netcode.md §7.1 documents `0x42` (JOINREQ; the client arm clears the buffer and the note says the
client never legitimately receives it) and `0x43` (a real, distinct empty case distinct from the
`default:` arm) as recognized CL switch targets. `known_unimplemented()` lists neither, so both are
reported `NET_DISPATCH_MALFORMED` (unknown) rather than `NET_DISPATCH_UNIMPLEMENTED`. Low severity
because both are non-payload/no-op cases, but it is a fidelity gap in the type classification and
the header says unknown types are malformed, which these are not.

### F5 — LOW — `NetStat_Read` mutates live state before a truncation is known

**Location:** `src/engine/net/stat.c:59-107`.

Fields are written into `s` as they are read; a short read part-way through leaves `d->stat`
partially updated even though the function returns 0. Unlike the entity-delta reader (which stages
into `tmp`/`btmp` and only commits on success, `entity_delta.c:286-352`), there is no rollback. Not
a wire bug and retail also writes into the live `DAT_005258c0`, but worth noting because the
dispatcher treats `SHORTREAD` as a recoverable return.

### F6 — INFO/LOW — ENTITY header extras discarded; ownership/frac not modelled (disclosed-ish)

**Location:** `src/engine/net/dispatch.c:46-48`.

The `(seq<<2)|flags` byte and the `frac8` are read and discarded; header bit0 ("is my own entity")
is not propagated to the delta. `entity_delta.h` says mask `0x200` "uses the caller's isOwn flag",
but `NetEntityDelta_Read` takes no such flag, so ownership semantics cannot be applied and no
interpolation uses `frac`. This is consistent with a decoder-only subset but is not stated in
`dispatch.h`'s disclosure block. No live transport wiring exists (`NetDispatch_ServerToClient` has
no callers outside the header/tests), and the header does not claim full dispatch — see the
Passes section.

---

## Verified correct (non-findings)

- **Clamps match retail.** health `(int16)` clamped 0..999; four stats `(int16)` clamped 0..2000;
  stat16 raw short; flags/stat6/stat7 raw longs (`stat.c:70-83` vs decomp 24352-24458).
- **Rebuild semantics (modulo F1).** `rebuild()` walks bits 0..31 ascending exactly like retail's
  `uVar1` loop; list stores the bit value and the per-bit count/ammo; current index is captured
  before the increment, matching `currentIndex = count; count++`; counts reset to 0 each call;
  state arrays persist across packets like the retail `DAT` arrays. Arrays are `[32]` and the loop
  is 32, so the 32-bit mask/array bounds are correct (`stat.c:31-57` vs decomp 24465-24495).
- **Out-of-range index.** Rejected (`>=32`/`<0`) rather than reproduced as an OOB write; this is a
  disclosed, intentional safety divergence (`stat.h:19-21`, `stat.c:86-101`).
- **Dispatcher type-first.** Reads the type byte directly; the class byte is stripped by the
  transport per §5 (`dispatch.c:79-90`, `dispatch.h:3-6`). Unknown→MALFORMED,
  recognized-unimplemented→UNIMPLEMENTED (does not touch the payload; leftover not enforced on
  that arm, as documented).
- **Strict leftover check.** After a successful handler, `readPos != len` → MALFORMED
  (`dispatch.c:94-95`); matches the retail leftover-bytes error arm.
- **ENTITY framing.** seq byte, signed count short, frac8, in that order; underread after the
  header → SHORTREAD; `count` bounded to `[0, ENTITY_MAX_SLOTS]` (`dispatch.c:46-52` vs §6.1).
- **Delta index peek bounds.** Checks `readPos+6 <= len`, peeks the s16 at `p[4..5]`, rejects
  `idx<0 || idx>=ENTITY_MAX_SLOTS` before calling the delta reader on `&pool->slots[idx]` — so it
  cannot index the pool out of bounds or apply to a scratch copy (`dispatch.c:54-68`).
- **Live-entity apply + unsent-field preservation.** Delta is applied to the real pool slot with
  the real baseline; `dispatch_test.c:75-100` confirms yaw is applied while the unsent origin is
  preserved.
- **Delta commit/rollback.** `NetEntityDelta_Read` stages into `tmp`/`btmp` and commits only on
  success; a short read leaves the entity untouched (`entity_delta.c:286-352`).
- **NULL args.** `NetDispatch_ServerToClient(NULL,·)` and `(·,NULL)` → MALFORMED; `NetStat_Read`
  with NULL → 0; `handle_entity` rejects a NULL pool/baselines (`dispatch.c:44-45,64,77-78`).
- **Disclosures.** No live transport wiring (no callers of `NetDispatch_ServerToClient`); the
  header does not claim full dispatch (only `0x27`/`0x2d` implemented); the class-byte and
  unimplemented-buffer contract are stated. Only gaps are F4 (classification) and F6 (header).

---

## Commands run (all from repo root)

| command | result |
|---------|--------|
| `make -C src/engine/net/tests test` | all green: huffman 33, sizebuf 27, transport 42, reliable 37, entity_delta 47, stat 13, dispatch 11 — **0 failures** (but see F2: the stat/dispatch suites are not probative) |
| `make -C src/engine` | builds `tnp_engine` |
| `make -C src/engine boundary` | `PAL boundary OK` |
| ASan+UBSan build of `stat_test` (`stat.c`, `sizebuf.c`) | 13/13, exit 0, no sanitizer reports |
| ASan+UBSan build of `dispatch_test` (`dispatch.c`,`stat.c`,`entity_delta.c`,`sizebuf.c`,`entity.c`) | 11/11, exit 0, no sanitizer reports |
| writer-order repro (`/tmp/kilo/netverify/wireorder.c` vs real `stat.c`) | cases A/B/C misparse as shown in F1 |

## Bottom line

`FAIL`. The green test run is a false positive for STATINFO: the reader and the fixture agree on a
field order that neither the writer (`FUN_0047b850`, decomp 107890–107943) nor the retail reader
(`FUN_0041b220`, decomp 24352–24458) uses. Fix `stat.c`'s branch order to the writer order, rebuild
`stat_test.c`'s fixture in that order, and re-run; the dispatcher/entity side otherwise passes
adversarial review.

---

## Re-verification (dated 2026-12-05)

- **Verifier model:** `litellm/deepseek-v4.1-flash`, variant `high` (read-only).
- **Change under review:** `stat.c` `NetStat_Read` reordered; `stat_test.c` multi-field fixture
  rebuilt in writer order.
- **Verdict: PASS** — F1 and F2 are resolved; no new findings.

### (a) Field order now matches retail writer *and* reader — PASS

`stat.c:70-104` now consumes, in order: mask, `0x1` health, `0x2` four shorts, `0x4` flags,
`0x80..0x4000` (eight, ascending), `0x8000`, item mask `0x8000000`, current item `0x20000000`,
item idx+count `0x10000000`, weapon mask `0x1000000`, current weapon `0x4000000`, weapon
idx+ammo `0x2000000`, stat6 `0x20`, stat7 `0x40`. This is byte-for-byte the writer emission order
(`FUN_0047b850`, decomp 107890–107943) and the `CL_StatInfo` branch order (`FUN_0041b220`, decomp
24352–24458). Every previously inverted pair — stat6/stat7 vs stat8/stat16, item-vs-weapon block,
`0x4000000`-before-`0x2000000`, `0x20000000`-before-`0x10000000` — is now correct.

Writer-order repro re-run against the updated `stat.c`:
```
A mask=0x4|0x80|0x20  => flags=AAAA0004 stat8[0]=88880080 stat6=66660020   (correct)
B mask=0x1000000|0x8000000 => weaponMask=5 itemMask=A                     (correct)
C mask=0x4000000|0x2000000 => currentWeaponBit=3 ammo[3]=77               (correct)
```

### (b) Fixture is now discriminating — PASS

The fixture (`stat_test.c:22-44`) is assembled in writer order (…flags, stat8, stat16, item mask,
current item, item idx+count, weapon mask, current weapon, ammo idx+ammo, stat6, stat7).
Mutation check: compiling the **new** fixture against a reconstructed **old-order** reader fails
**6/13** checks, including `flags/stat6/stat7`, `stat8[0] and stat16`, `ammo and current weapon
index`, `current ammo helper`, `item list and current item`, `armor popcount` (exit 1). A
regression to the old order is therefore caught rather than passed.

### (c) Rebuild / current-index semantics unchanged — PASS

`rebuild()` (`stat.c:31-57`) is untouched: ascending bit walk, `weaponCount`/`itemCount_used`
reset each call, current index captured before increment, per-bit count/ammo carried into the list.
The fixture asserts `currentWeaponIndex == 1` (weapon bit 2 is second in the ascending list) and
`currentItemIndex == 0`, both green. Clamp/out-of-range/truncation arms unchanged.

### (d) Dispatcher side and gates — PASS

| command | result |
|---------|--------|
| `make -C src/engine/net/tests test` | huffman 33, sizebuf 27, transport 42, reliable 37, entity_delta 47, **stat 13**, **dispatch 11** — 0 failures |
| `make -C src/engine boundary` | builds, `PAL boundary OK` |
| ASan+UBSan `stat_test` (updated `stat.c`) | 13/13, exit 0, no reports |
| new fixture vs old-order reader (mutation) | 6/13 failures, exit 1 (expected) |

Dispatcher, ENTITY framing, count bound, index peek, live-entity apply and leftover/NULL arms are
unchanged and still green. F3 (header comment) is also obsolete now that `stat.c`/`stat.h` order
line up; F4/F5/F6 remain as low/info notes, untouched by this change.

**Updated bottom line: PASS.** The STATINFO reader and its fixture now encode the writer/retail
wire order, and the ordering defect is caught by mutation. Net suite, boundary, and sanitizers are
clean.
