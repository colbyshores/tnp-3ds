# Independent audit — pcode content/prim slice

**Auditor:** adversarial verifier (`litellm/deepseek-v4.1-flash`), read-only.
**Date:** 2026-12-04.
**Scope:** the new content prims in `src/engine/pcode/prims.c` / `prims.h`, the nested
`World_ScriptRunService` in `src/engine/world/world_script.c`, the `vm_entity_member`
clamp and alternate-self path in `src/engine/pcode/vm.c`, the observer and `PC_Init`
wiring in `src/engine/engine_subsystems.c`, and the corresponding selftests.
**Authority:** `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c` (retail) at the line
ranges named below, the names ledger, and a live 3-frame `COMPANY.VBM` run.
**Method:** decompiled bodies re-read against the C bodies; every claim checked for
direction (who saves/restores what), boundary (`<` vs `<=`), ordering, and lifetime.
Nothing was written outside this file.

## Commands run

```
make -C src/engine                         -> Nothing to be done for 'all'.
make -C src/engine boundary                -> "engine-object undefined symbols:" + "PAL boundary OK"
make -C src/engine/pcode/tests -f Makefile.prims -> nothing to do
./src/engine/pcode/tests/prims_selftest    -> prims_selftest: 317 checks, 0 failures
make -C src/engine/world/tests -f Makefile.world check
                                           -> world_selftest: 268 checks, 0 failures
                                              PASS; world_script_selftest: 13 checks, 0 failures
./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK \
    --map 'MAPS\COMPANY.VBM' --frames 3   -> EXIT=0; 3 frames; 258 map entities + player slot 258
```

Additional check (not in the required set, run because it is directly in scope for the
clamp change):

```
make -C src/engine/pcode/tests -f Makefile.vm && ./src/engine/pcode/tests/vm_selftest
    -> pcode vm: 1254 checks, 4 failures
```

---

## Verdict

**PASS WITH FINDINGS** — re-verified 2026-12-05; this supersedes the initial FAIL.

The three HIGH findings of the first pass are resolved. F1 was adjudicated a **false
positive** (retail `runService` snapshots the value stack and exec/call stack, not the
per-object globals/nats, so nested global/nat writes persist — the port's copy-back is
correct). F2's clamp test and comments are updated and green (`vm_selftest` 1253/0).
F3's two named prims (`angleSubactor`, `manyKeyStringsFor`) are registered, match
retail, and are tested (`prims_selftest` 324/0). F4 is now documented as the NoGrid
pool-order approximation; F5/F6 and the actor-motion boundary (user's F7 / audit F8) are
fixed. Remaining items are LOW: audit F7 (squared-distance bounds), F9 (CALLAS still
faults + stale comment), F10 (stale `prims.c` header), F11 (unverified `particle`
arity), F12 (self-bound pool dependency), plus the residual
`moveActor`/`findAllActorsNamed` unregistered names (distinct follow-on content, not
the two named in F3). Evidence and per-finding statuses in "Pcode fixes
re-verification" below.

---

## Findings

### F1 — HIGH — `runService` commits nested global writes; retail discards them

Retail `PC_Prim_runService` (decomp 71949–72023) snapshots the **globals** array
`DAT_006d4a68` into `local_808[257]` and the value stack `DAT_006d4924` into
`local_404[257]` *before* `PC_Interpret`, then restores **both** from the snapshots
after it returns. `DAT_006d4a68` is the G (global) namespace — e.g. the `EX`/`DP` G-op
body reads `DAT_006d4a68[bVar4 + param_2]` (decomp ~80060–80075). So a nested service's
global writes are **rolled back**.

The port does the opposite: `World_ScriptRunService` copies the parent's globals and
nats *into* the nested VM (`world_script.c:64–65`), runs, then copies nested globals and
nats *back* into the parent (`world_script.c:72–73`). Nested G writes are **committed**.
`prims.h:455` ("sharing globals/naturals") and `prims.c:78` codify the wrong direction.

Impact: any service reached through `runService` that writes a global leaves the caller
in different state than retail. The nested run also has no mechanism to discard the
writes on fault. This is a state-divergence bug, not a stylistic choice.

### F2 — HIGH — the new entity-index clamp ships with a failing, stale test

`vm_entity_member` now clamps an out-of-range popped index to entity 0
(`vm.c:1251–1262`), which does match retail (decomp 80068–80070: `if idx<0 || 0x1ff<idx
idx=0`). But `vm_selftest.c:3509–3545` (`test_member_entity_index_range`) still asserts
`PCVM_ENTITY_RANGE` for popped `512` and `-1`, with a comment that says "the port
faults instead." Rebuilt against the current `vm.c`:

```
pcode vm: 1254 checks, 4 failures
FAIL vm_selftest.c:286: expected a nonzero return, got 0
FAIL vm_selftest.c:289: fault is "clean-stop", expected "entity-index-out-of-range"  (x2 cases)
```

The checked-in `vm_selftest` binary was stale (built 08:16, `vm.c` modified 17:11), so
the regression was invisible to the required command set (which does not run `Makefile.vm`).
Stale comments remain at `vm.c:35` and `vm.c:1244–1248` ("entity index outside the
512-slot pool faults `PCVM_ENTITY_RANGE`" / "the port faults instead"), directly
contradicting the clamp comment two lines below.

The clamp behavior is correct; the test and comments were not updated with it.

### F3 — HIGH — "no unregistered prims" is false; two retail prims are missing

The 3-frame COMPANY run logs exactly:

```
INFO: VM: unregistered prim angleSubactor
INFO: VM: unregistered prim manyKeyStringsFor
```

Both are genuine retail registrations, both arity 2: `angleSubactor` at decomp 84437
(`PC_Prim_angleSubactor`, 83249) and `manyKeyStringsFor` at decomp 74384
(`PC_Prim_manyKeyStringsFor`, 76801); both are in `names/scripting.csv` (rows 25 and 167).
The port registers **neither** (`prims.c:2001–2013`, `2023–2029`). It registers
`manyKeyValuesFor` — a *different* retail prim (decomp 74361) — and
`linkSubactor`/`offsetSubactor` but not `angleSubactor`.

Impact: any service that calls either name faults `PCVM_PRIM_UNREGISTERED` and aborts
(silently for a nested `runService`, see F6). The run still exits 0 and renders three
frames, but the headline integration claim is wrong on both counts: the log reports
**258 map entities spawned**, not 258 entity *ticks*, and there are two unregistered prims.

### F4 — MEDIUM — `findActorsInRange` is the NoGrid scan, not the grid scan

Retail `findActorsInRange` (decomp 72726–72840) computes a grid cell range
(`Grid_CellRangeForSphere`) and walks the intrusive actor lists at `+0x1a8`, pushing in
**grid-cell order**. Retail `findActorsInRangeNoGrid` (decomp 72843–72927) scans all 512
pool slots in **index order**. The port registers **both** names to the same pool-scan
`prim_find_actors_in_range` (`prims.c:2028–2029`; body 1895–1955). NoGrid is faithful;
`findActorsInRange` differs in ordering and in membership (live pool slots vs
grid-linked actors). The comment "the grid range is the same sphere"
(`prims.c:1891–1893`) is an overstatement: the sphere test bounds distance, not grid
membership or traversal order.

Impact: scripts that take the first match or depend on order can diverge; an unlinked
live actor can be returned where retail's grid would not. Not observed in the 3-frame
run (no `findActorsInRange` log path), but it is a semantic difference.

### F5 — MEDIUM — `getPlayerHandicap` is a constant 0

`g_handicap[4]` is static zero (`prims.c:1797`) and is never written anywhere: no setter
prim, no provider, no native path. `getPlayerHandicap` therefore always pushes 0
(`prims.c:1827`). Retail reads `DAT_006d4c38` (decomp 86004–86035), which native code
populates (e.g. the client-join path writes it via `ClampInt(local_360,0,3)` at decomp
112276). `prims.h:466–468` claims the prims "keep a small per-player record (handicap
int, assassin target int)"; the handicap half is a constant, not a record.

Impact: scripts branching on handicap always see 0. Likely benign for a default
single-player run, but it is an unimplemented value presented as a seam.

### F6 — MEDIUM — unregistered-prim observer stores borrowed pointers across shutdown

`pc_unregistered_observer` keeps a `static const char *seen[32]` of names **borrowed from
the object blob** and compares with `strcmp`, never resetting (`engine_subsystems.c:117–133`).
`PC_Shutdown` frees `g_scripts_blob` (`engine_subsystems.c:584–592`). A later `PC_Init`
(map reload / subsystem re-init) leaves dangling pointers in `seen[]`; the next
unregistered-name comparison is a use-after-free read. Dedup is also global across maps,
so a name first seen in one map is not re-logged in another. In the single-map CLI run
this is not exercised, but the lifetime is wrong.

`prims.h:592` says the observer is "NULL (the only state a shipped build ever has)", but
`PC_Init` installs it in the shipped engine (`engine_subsystems.c:577`).

### F7 — LOW — find-range compares squared distance to a squared bound

The port compares `d2` to `minD*minD` / `maxD*maxD` (`prims.c:1909–1910, 1917–1921`).
Retail NoGrid computes `VectorLength` and compares `minD <= len <= maxD`
(decomp 72900–72908). They agree for non-negative bounds. A **negative minD** excludes
near entities in the port but includes them in retail; a **negative maxD** never matches
in retail but matches `|maxD|` in the port. Low-probability input, real difference.

### F8 — LOW — `actorAlreadyMoving` boundary at exactly ±0.001

Retail tests `ABS(f) <= 0.001` for "not moving" (decomp 96093–96120), i.e. moving is
strictly `> 0.001`. The port tests `!(f > -0.001f && f < 0.001f)` (`prims.c:1878–1879`),
so `f == ±0.001` is **moving**. The comment "exceeds 0.001" (`prims.c:1860–1862`)
matches neither the retail `<=` nor the port's `>=`. Offsets `0x74/0x78/0x7c` and
`0xc4/0xc8/0xcc` are correct (note decomp's `200` is `0xc8`).

### F9 — LOW — stale CALLAS comment after the clamp

`vm.c:2351–2356` still says an out-of-range alternate self faults, "matching its existing
member-op posture (a bad index is a bug, not a silent fallback)." Member ops now clamp
(F2), so the stated posture no longer exists. The CALLAS fault itself is unchanged.

### F10 — LOW — `prims.c` header says `runService`/`setIntensityColor` are unregistered

`prims.c:78–83` and `prims.c:133` state that `runService` and `setIntensityColor` stay
"UNREGISTERED". Both are now registered in `k_builtins` (`prims.c:2007–2008`). Stale.

### F11 — LOW — `particle` arity is not evidence-backed

The only authority is the registration line `PC_RegisterPrim("particle",0x4542d0)`
(decomp 74390); it carries no arity. The port registers arity 4 and ignores `argc`
(`prims.c:2013, 1959–1966`). Dispatch uses the object record's `aux`, so behavior is
unaffected, but the registered arity is an assumption, not a pinned fact.

### F12 — LOW — entity prims depend on `vm->entityPoolBase`, not a pool provider

`setIntensityColor`, `actorAlreadyMoving`, and `findActorsInRange` all require
`vm->entityPoolBase` and `selfPoolCount` (`prims.c:1770–1775, 1869–1874, 1902`), which are
set only by `PcodeVm_SetSelf`. A VM with no self bound (e.g. a console service) cannot
touch the actor pool, whereas retail's prims read the global actor array directly. Entity
ticks and spawn services always bind self, so the run does not expose it.

---

## Verified

- **`setIntensityColor` pack/flags is exact.** Pack
  `b1 | b4<<8 | b3<<16 | b2<<24` and `+0x11c |= 0x120000` match decomp 85326–85390;
  the selftest asserts `0x02030401` (`prims_selftest.c:1956–1965`).
- **`actorAlreadyMoving` offsets are correct.** `0x74/0x78/0x7c` linear and
  `0xc4/0xc8/0xcc` angular; decomp's `200` = `0xc8` (decomp 96085–96120).
- **Assassin-target prims match.** Player-gated write (`prim_player_index`), non-player
  `getAssassinTarget` pushes `-1`, `setAssassinTarget` is void (decomp 86068–86138;
  `prims.c:1806–1857`).
- **`findActorsInRangeNoGrid` is faithful.** Pool scan, live bit 31 at `+0x11c`, masks at
  `+0x54`/`+0x58`, self excluded, push entity tag 5 then count tag 1,
  `maxResults == 0` unlimited (decomp 72843–72927; `prims.c:1895–1955`).
- **`runService` dispatch mechanics match.** arg0 self (float→int or int), string arg1
  required, parent self restored afterwards, entry at `codeAddr+1`, one-byte locals
  header consumed as the entry window, values stack reset to 0 (decomp 71949–72023;
  `vm.c:1748–1758`; `world_script.c:43–75`). Only the **globals direction** is inverted
  (F1).
- **Entity member clamp matches retail.** Popped `idx < 0 || idx > 0x1ff` → 0
  (decomp 80063–80120, 80330–80372); `PcodeVm_SetSelf` accepts 512 slots
  (`vm.c:1670–1686`).
- **Subsystem order is right.** MAP #3, ENT #7, PC #8, so `g_map` exists before
  `ENT_Init`, providers are installed before `PC_Init`, and `PcodePrims_Init` runs before
  any tick (`engine_subsystems.c`).
- **Observer is reachable on the miss path.** `vm_call_prim` reports before faulting
  (`vm.c:928–952`), and the engine observer is installed in `PC_Init`.
- **Baselines are green.** `prims_selftest` 317/0, `world_selftest` 268/0,
  `world_script_selftest` 13/0, `PAL boundary OK`; engine run exits 0 with 3 rendered
  frames and player at slot 258.

## Not verified

- **`player_spawn` `rc=6` and "258 entity ticks".** No `player_spawn` line appears in the
  required run; the log reports `PLAYER: spawned at startspot slot 258` and
  `world: 258 entities spawned, ticking each frame` (map entities, not tick invocations).
  The prior harness observation is not reproducible from the required commands.
- **Nested `runService` end-to-end.** `world_script_selftest.c:36–37` stubs
  `Object_FindService` and the VM and says nested dispatch "is exercised by the engine's
  player_spawn run"; no such dispatch is evidenced by this run. The globals bug (F1) is
  therefore untested by the suite.
- **Grid membership and ordering.** Whether every live entity is grid-linked (F4's set
  difference) was not measured.
- **Deep recursion (>8) and nested-fault propagation.** The cap is a port hardening; the
  behavior beyond it is not compared to retail.
- **`spawn`/`setAnim`/audio/KV host seams and the remaining `prims.c` surface** were not
  re-audited beyond what is cited here.

## Overstated

- **"258 entity ticks with no unregistered prims."** False: the run spawns 258 map
  entities (plus a player), and it logs **two** unregistered prims (`angleSubactor`,
  `manyKeyStringsFor`).
- **"the grid range is the same sphere"** (`prims.c:1891–1893`). It bounds distance, not
  grid membership or traversal order (F4).
- **"sharing globals/naturals"** (`prims.h:455`). Retail rolls globals back after the
  nested call (F1).
- **"keep a small per-player record (handicap int, assassin target int)"**
  (`prims.h:466–468`). The handicap half is never written (F5).
- **Observer "NULL (the only state a shipped build ever has)"** (`prims.h:592`). The
  shipped `PC_Init` installs it (F6).
- **`runService`/`setIntensityColor` "stay UNREGISTERED"** (`prims.c:78–83, 133`). Both
  are registered (F10).
- **`world_script_selftest.c:36–37`'s claim that nested dispatch is exercised by the
  player_spawn run.** Not evidenced by the required run.

---

## Pcode fixes re-verification

**Date:** 2026-12-05. **Scope:** the fixes listed above, re-run against the same
authority. **Commands:** `make -C src/engine` (no-op, current), `make boundary`
(`PAL boundary OK`), `prims_selftest` **324 checks, 0 failures**, `vm_selftest`
**1253 checks, 0 failures**, world check **268/0** + **13/0**, 3-frame COMPANY
**EXIT=0**, 3 frames, 258 map entities + player slot 258.

### F1 — adjudicated FALSE POSITIVE (closed)

My first-pass inference was wrong: `DAT_006d4a68` is **not** the globals array.

- `research/notes/analysis/scripting.md:52–55` names `DAT_006d4924` the
  **value-stack block base** and `DAT_006d4a68` the **exec-stack block base**
  (saved/restored by `I_SUS`), not either script namespace.
- `scripting.md:121,123`: the per-object image carries `nats` (51 / 30) and
  `globals` (143 / 24) as **separate tables**, so neither stack block is the
  globals/nats store.
- `PC_RegisterCorePrims` allocates exactly two `0x404`-byte blocks,
  `pc_estk` → `DAT_006d4924` and `pc_cstk` → `DAT_006d4a68` (decomp 74028–74029).
- `PC_Prim_runService` (decomp 71949–72023) copies `0x101` dwords of **each of
  those two stacks**, saves `self` (`DAT_006d4a64`), dispatches, then restores both
  stacks (72007–72023) and `self` (72027–72028). It never touches the object
  globals/nats tables.

Therefore retail does **not** discard nested global/nat writes; they persist in the
object tables, and `World_ScriptRunService`'s copy-in/copy-back is the correct
emulation. My earlier citation of `DAT_006d4a68[bVar4 + param_2]` (decomp
80043–80061) was a frame-local/arg read from the call stack, not a global-table
access. **F1 closed; the port's behavior is correct and no change is required.**

### Per-finding status

| ID | Status | Evidence |
|---|---|---|
| F1 | **FALSE POSITIVE — closed** | see adjudication above |
| F2 | **FIXED** | `vm_selftest.c:3513–3545` expects clamp-to-0 for popped 512 (deposit stores entity 0) and −1 (EXMI reads 50); `vm.c:35,1247–1258` updated; `vm_selftest` 1253/0 |
| F3 | **FIXED (the two named prims)** | `angleSubactor` arity 2 (`prims.c:2101`) writes `+0x19c`, matching `FUN_00403020` (decomp 1569–1573); `manyKeyStringsFor` multi/2 (`prims.c:2118`) pushes float ids + int count, non-string key → float 0, matching decomp 76801–76870; `prims_selftest` 324/0. COMPANY no longer logs either name |
| F4 | **ADDRESSED (documented)** | `prims.c:1908–1915` documents pool order as the NoGrid approximation, same set. Residual: set equality assumes every live actor is grid-linked (not measured); emission order still differs from retail's grid walk |
| F5 | **FIXED** | `PcodePrims_SetHandicapProvider` + `engine_handicap` (`engine_subsystems.c:641–646`, cvar `RULE_HANDICAP` 0..100 default 0 at `:926–928`); prim uses the provider (`prims.c:1844–1845`); test provider 25 (`prims_selftest.c:2013–2018`). Note: the only evidenced retail writer clamps `0..3` (decomp 112278), and `RULE_HANDICAP` is not a decomp string — the 0..100 seam range is a port choice |
| F6 | **FIXED** | owned `char pc_unreg_names[32][64]` copies + dedup (`engine_subsystems.c:117–137`); reset+install at init (`:587–588`), clear+reset at shutdown (`:601–602`) |
| F8 (user's F7) | **FIXED** | strict `f > 0.001f || f < -0.001f` (`prims.c:1899`), matching retail `ABS(f) <= 0.001` not-moving (decomp 96093–96120) |
| F7 | **UNCHANGED (LOW)** | still squared bounds `minD*minD` / `maxD*maxD` (`prims.c:1933–1934`); differs only for negative bounds |
| F9 | **UNCHANGED (LOW)** | `vm.c:2352–2355` still says "the port faults instead, matching its existing member-op posture"; member ops now clamp, and CALLAS still faults `PCVM_ENTITY_RANGE` where the comment says retail clamps to entity 0 |
| F10 | **UNCHANGED (LOW)** | `prims.c:78–83,133` still says `runService`/`setIntensityColor` "stay … UNREGISTERED"; both are registered (`prims.c:2094–2095`) |
| F11 | **UNCHANGED (LOW)** | `particle` still registered arity 4 (`prims.c:2100`); the authority carries no arity |
| F12 | **UNCHANGED (LOW)** | entity prims still require `vm->entityPoolBase`/`selfPoolCount` (e.g. `prims.c:1922,2000`) |

### Residual integration note

The 3-frame COMPANY run now logs two **different** unregistered prims — `moveActor`
(log line 52) and `findAllActorsNamed` (line 131) — not the `angleSubactor` /
`manyKeyStringsFor` pair. Those are follow-on content outside the two prims named in
F3; the run still exits 0 and renders three frames with 258 map entities plus the
player at slot 258.
