# Corrections audit — independent verification of the naming-ledger corrections

**Subject:** the coordinator's ledger corrections (`2030f14`) and the rulings in
`verification/coordinator-review.md`.
**Verifier:** `litellm/deepseek-v4.1-flash` — **FALLBACK**. The preferred verifier
`litellm/glm-5.3-flash-nvidia` timed out on this task; this pass was produced by the fallback model and
the evidence chain is labelled accordingly.
**Date:** 2026-11-30.
**Evidence:** `~/tools/ws/tnp_analysis/decomp/` (post-apply export: `functions.csv`, `fixups.txt`,
`strings.txt`, `tnp_decompiled.c`), pre-apply snapshot `~/tools/ws/tnp_snapshot_v2/decomp/`, the live
CSVs under `research/notes/names/`, and commits `b055dbc` / `2030f14` / `HEAD` via `git show`.
**Scope:** name correctness, grade (`V`/`G`) correctness, ledger arithmetic, cross-subsystem ownership,
physics census. **Not** a re-audit of every one of the 354 `V` rows: the live-`V` sample is the 15 rows
named in the dispatch.
**Constraints honoured:** no writes to `/mnt/nas/Vaults`; no mutation of `tnp_analysis`, its backup, or
the snapshot; only this file was created.

**Verdict legend:** *upheld* = evidence supports the applied state; *corrected* = the applied state is
wrong or under-documented and this file states the fix; *refuted* = the claim is contradicted by the
binary or by the ledger itself.

---

## 0. Verdict at a glance

| # | Item | Verdict |
|--:|---|---|
| 1 | Dimmer names: `0x4a11f0` setter, `0x4a1320` getter, `0x4a1260`/`0x4a1360` `ByName`+dead | **upheld** |
| 2 | Dimmer grades: both live dimmer functions applied as `V` although the review recommended `G` | **corrected** (definition drift — see §2.3) |
| 3 | Seven `V`→`G` demotions (shared-anchor sweep) | **upheld** (all seven) |
| 4 | 15-row live-`V` sample | **12 upheld, 3 contested** (§5) |
| 5 | Ledger totals: 885 rows / 805 live / 80 `SUPERSEDED` / 354 `V` / 451 `G` | **upheld** (exact delta in §3) |
| 6 | "Clean 1:1 bijection": 805 distinct addresses, 805 distinct names, 0 duplicate live pairs | **upheld** |
| 7 | `DEDUP.md` "Refreshed ledger" table | **corrected** — table is stale even though the header is right (§3.3) |
| 8 | Class D / script-visible aliases | **upheld**; two comment defects **corrected** (§3.4) |
| 9 | Physics: four new named helpers and four boundary-hole rows | **upheld** for names; **corrected** for counts (§6) |
| 10 | Physics "boundary is actually reconciled" | **refuted** — self-contradicted two sentences later (§6.3) |
| 11 | `Grid_CellRangeForSphere` → `map.csv` | **upheld** with a census caveat (§7.1) |
| 12 | `VP_BuildScrollAtlas` → `renderer.csv` | **upheld** within the ledger partition; analysis notes overlap (§7.2) |
| 13 | `0x452160` / `0x4542d0` live rows | **corrected** — not function starts, not flagged (§8) |

---

## 1. Method

* Counts were computed by parsing all 13 CSVs, dropping exactly one header row per file, and treating a
  name beginning `SUPERSEDED_` as non-live. This avoids the header-row trap that inflates a naive row
  count by 13.
* Anchor ownership was computed from `fixups.txt` as the set of distinct `from_func` values for a `DATA`
  fixup to the string address; reference count is the number of fixup lines. This measures *static*
  references only — no debugger, no runtime.
* Arithmetic and block layout were read from Ghidra disassembly; decompiled C was used only as a
  cross-check and is explicitly **not** trusted where it disagrees with the disassembly (§2.2).
* Per-file `V` sets were diffed between `b055dbc` and `HEAD` with `git show`, not inferred from prose.

---

## 2. The dimmer ruling

### 2.1 Names — upheld

The live registration chain is confirmed in the binary:

```
PC_RegisterCorePrims            0x450e20
  PC_RegisterPrim("dimmerSetIntensity", PC_Prim_dimmerSetIntensity)   ; 0x454040
  PC_RegisterPrim("dimmerGetIntensity", PC_Prim_dimmerGetIntensity)   ; 0x454090
PC_Prim_dimmerSetIntensity      0x454040  -> calls 0x4a11f0  (int index in *param_2)
PC_Prim_dimmerGetIntensity      0x454090  -> calls 0x4a1320
```

`VP_DimmerSetIntensityByName` (`0x4a1260`) and `VP_DimmerGetIntensityByName` (`0x4a1360`) have **0
callers and 0 static references**; they are the name-taking variants and the `ByName` suffix is correct.
The previously stranded clean name on `0x4a1260` was the review's central catch, and the correction is
right.

### 2.2 The getter's decompiled body is misleading; the disassembly is not

`0x4a1320` loads the intensity with `fld dword ptr [EDX + EAX*0x4 + 0x28]` at `0x4a134c`, where
`EDX = DAT_006b5db0 + index*0x30`. Ghidra renders this as `(float10 *)(param_1 * 0x30)`, silently dropping
the base and the `+0x28`; its exported signature `float10 *VP_DimmerGetIntensity(...)` is likewise wrong
(the function returns in `st(0)`). The CSV comment ("Returns the intensity float at `rec+0x28`") is the
accurate record; the C and the signature are compiler artefacts. Do not cite the C body as evidence
against the name.

### 2.3 Grades — corrected (this is the real defect)

The review recommended `G` for both live dimmer functions; the applied ledger made both `V`
(`renderer.csv` setter, `map.csv` getter). The applied rationale is honest about the anchor — "the pcode
registration site, not the assert string" — but that anchor class is **not** what the project's `V`
definition admits. `map-geometry.md` defines `V` as an *embedded* log/assert string, optionally shared
inside a sibling family when the body pins the function. A two-hop registration chain
(`PC_RegisterCorePrims` → wrapper → target) is stronger than `G` but is not an embedded string.

This is not two isolated rows: the same looser standard is what keeps `MM_Malloc` (`0x440220`) and the
`PC_Prim_*` wrappers at `V` with no embedded self-naming string, while the seven shared-anchor rows were
demoted to `G`. The ledger currently has **two incompatible `V` bars**. Pick one and write it down:

* **Option A (registration counts):** amend the `V` definition to rank anchor classes
  (`unique embedded string` > `registration-site binding + unique body` > `shared family string + body
  pin` > `body only = G`). Then both dimmer rows are legitimately `V`, and the seven demotions must be
  reopened because several of them also have body evidence.
* **Option B (string only):** demote both dimmer rows to `G` per the review. Then `MM_Malloc` and the
  stringless `PC_Prim_*` wrappers need the same treatment, and the 354 count falls further.

What is not acceptable is the present state: `SC_GetFloat` (§5) and its demoted sibling `SC_ExpectFloat`
share one 2-owner literal, one is `V` and one is `G`, and no CSV comment records why.

### 2.4 A surviving prose error: the Set/Get assert lists are still crossed

`map-geometry.md:365` says the assert `"VP_DimmerSetIntensity:  Invalid dimmer #%d\n"` is shared by
`0x4a1170`/`0x4a11b0`/`0x4a11f0`/`0x4a1320`. Fresh `fixups.txt` says otherwise:

| string | addr | owners |
|---|---|---|
| `VP_DimmerSetIntensity:  Invalid dimmer #%d\n` | `0x51b568` | `0x4a1170`, `0x4a11b0`, `0x4a11f0`, `0x4a1260` |
| `VP_DimmerGetIntensity:  Invalid dimmer #%d\n` | `0x51b594` | `0x4a1320`, `0x4a1360` |

`0x4a1320` belongs to the **Get** assert, not the Set assert. The "six functions / two asserts mixed"
error that the review flagged in `renderer.md` §2 was fixed there (`renderer.md:467-478` now says the
assert is shared and is not the anchor) but survives in `map-geometry.md:365`. Replace the parenthetical
with the two owner lists above.

---

## 3. Ledger arithmetic

### 3.1 Current state (verified)

| metric | value |
|---|---:|
| CSV files | 13 |
| data rows | 885 |
| live rows | 805 |
| `SUPERSEDED_` rows | 80 |
| live `V` | 354 |
| live `G` | 451 |
| distinct live addresses / names | 805 / 805 |
| duplicate live `(addr, name)` pairs | 0 |
| `SUPERSEDED_` names in `functions.csv` / `tnp_decompiled.c` | 0 / 0 |

Per-file `V`: scripting 215, netcode 74, renderer 7, physics 0, console 10, audio 5, menu 2, resource 14,
map 4, zone 14, actor 5, animation 1, textures 3. Sum = 354.

### 3.2 Why 360 → 354 is not "360 − 7 + 2"

The exact `V`-set diff between `b055dbc` and `HEAD` is **8 removed, 2 added**. One of the eight is not a
demotion: `MM_ChangeTag` (`0x440b50`) was live `V` in **both** `map.csv` and `zone.csv` pre-apply (a
duplicate V row); the map copy was superseded and the zone copy remains live `V`. So:

```
360 V rows pre-apply
 − 1  duplicate V row (MM_ChangeTag map copy superseded; zone copy stays V)
 = 359 distinct V functions
 − 7  real demotions (DR_PtrFromAnimIndex, DR_DrawFont, VP_GetPolyFromActor,
                      MSG_WB, MSG_RC, RES_GetData, NETVCR_ResetPlayers)
 + 2  promotions (VP_DimmerSetIntensity, VP_DimmerGetIntensity)
 = 354
```

Anyone who writes "seven demotions and two promotions, 360 → 354" without the duplicate-row term is off
by one. Use the line above.

### 3.3 `DEDUP.md`'s refreshed table contradicts its own header

The header (`DEDUP.md:3-6`) correctly says 805 live / 805 addresses / 805 names / 80 superseded. The
table below it (`DEDUP.md:10-23`) is stale:

| file | table rows | actual rows | table `V` | actual `V` |
|---|---:|---:|---:|---:|
| physics | 74 | **82** | 0 | 0 |
| menu | 52 | **53** | 2 | 2 |
| map | 43 | **44** | 7 | **4** |
| netcode | 117 | 117 | 77 | **74** |
| renderer | 82 | 82 | 9 | **7** |
| resource | 52 | 52 | 15 | **14** |
| animation | 18 | 18 | 2 | **1** |
| other 6 files | — | match | — | match |

Table totals: 875 rows / 364 `V`; actual: 885 / 354. The review's §5 already flagged this table; the
correction commit fixed the header and the CSVs but not the table. Replace the table with the per-file
counts in §3.1 and delete the "clean bijection" claim's implied arithmetic from the table — the bijection
itself is true, the table is not.

### 3.4 Class D aliases — upheld, with two comment defects

The aliasing is intentional and binary-provable. Registration sites:

* `stuffCmd`/`2`/`3` → three `PC_RegisterPrim` calls in `PC_RegisterCorePrims` (`0x451bbb/bcd/bdf`),
  all to `0x4541a0`.
* `crashGame`/`2`/`3` → three `PC_RegisterPrim` calls in `FUN_0045b340` (`0x45b7e7/f9/0b`), all to
  `0x45bdb0`; `FUN_0045b340` is called by `PC_RegisterCorePrims`.
* `dprint`/`2`/`3` and `sysprint`/`2`/`3` are **not** three independent `PC_RegisterPrim` calls. The base
  primitive is registered once (`0x45102d` → `0x452280` for dprint; `0x45134c` → `0x452160` for
  sysprint) and the numbered slots are filled by direct table writes of the same function pointer. This
  preserves the aliases; it is a different mechanism, and `DEDUP.md:93`'s "the same for dprint/..." wording
  implies `PC_RegisterPrim` for all four families.

Each aliased address has exactly one live row plus `SUPERSEDED_PC_Prim_*2/3` rows, so the bijection is not
violated and the script-visible names are preserved. Two fixes:

1. Say "base registered by `PC_RegisterPrim`; numbered variants by direct slot write" for
   dprint/sysprint.
2. Delete "Needs address re-derivation" from the alias rows (`scripting.csv:69-70, 87-88, 233-234,
   237-238`, etc.). The addresses are proven by the registration table; what is open is only whether the
   numbered variants differ in *compiler argument handling*, which is exactly what the live row already
   says.

---

## 4. The seven shared-anchor demotions — all upheld

| function | addr | self-naming string owners | verdict |
|---|---|---:|---|
| `DR_PtrFromAnimIndex` | — | 6 | upheld: a 6-owner string cannot pin one function |
| `DR_DrawFont` | — | `NULL string` 3 owners; `dr_draw.c` 5 | upheld |
| `VP_GetPolyFromActor` | — | 3 | upheld |
| `MSG_WB` | `0x42b7f0` | 7 | upheld (contrast `MSG_WS`, 1 owner) |
| `MSG_RC` | `0x42bd30` | 7 | upheld |
| `RES_GetData` | `0x46fd50` | 9 | upheld |
| `NETVCR_ResetPlayers` | `0x44ca70` | only shared `client`/`server`, 4 each | upheld |

Counts are static fixup owners; the CSV's "N refs" figures are larger because one owner can reference a
string more than once. No correction needed. The demotion is only coherent, however, if the `V` bar is
applied to §2's registration-anchored rows too — see §2.3.

---

## 5. Fifteen-row live-`V` sample

| # | addr | name (file) | decisive evidence | verdict |
|--:|---|---|---|---|
| 1 | `0x401310` | `EntityFromIndex` | `imul ...,0x1bc` at `0x401320`; 155 callers | upheld |
| 2 | `0x4754d0` | `SEQ_Load` | unique `"anims.seq"`, version-mismatch fatal | upheld |
| 3 | `0x4a19a0` | `CD_Init` | unique `"CD_Init: No CD with audio tracks found\n"` | upheld |
| 4 | `0x475290` | `SC_GetFloat` (console) | literal `0x517f9c`, refs 2, owners `{SC_GetFloat, SC_ExpectFloat}` | **contested** |
| 5 | `0x4a1320` | `VP_DimmerGetIntensity` (map) | registration `0x454090`; `fld [base+idx*0x30+0x28]` at `0x4a134c` | name upheld; **grade contested** |
| 6 | `0x443130` | `MNU_KillMenuCmd` | `MNU_Init` pushes `0x443130` + `"killmenu"` at `0x440c5b/c60` | upheld |
| 7 | `0x44ca00` | `NETVCR_AddPlayer` | unique `"VCR can't create a server player\n"` | upheld |
| 8 | `0x42b830` | `MSG_WS` | unique `"MSG_WS: Buffer Overflow\n"` | upheld |
| 9 | `0x4a11f0` | `VP_DimmerSetIntensity` (renderer) | registration `0x454040` → `0x4a11f0`; assert shared 4 | name upheld; **grade contested** |
| 10 | `0x499430` | `VP_InsertSpan` | unique invalid-span assert | upheld |
| 11 | `0x46fa80` | `RES_LoadResource` | three unique load/decompress strings | upheld |
| 12 | `0x454040` | `PC_Prim_dimmerSetIntensity` | own unique `"dimmerSetIntensity"` registration; body passes int index | upheld |
| 13 | `0x45bdb0` | `PC_Prim_crashGame` | 3 `PC_RegisterPrim("crashGame*")` refs in `FUN_0045b340` | upheld |
| 14 | `0x4852d0` | `VP_AmbientLight_f` | unique `"vp_ambientlight = %d\n"` | upheld |
| 15 | `0x440220` | `MM_Malloc` | unique literal `"MM_Malloc: ..."` (owners 1); body resets purge state and calls the allocator | upheld |

**Row 4 is the sharpest finding.** `SC_ExpectFloat` (`0x475310`) sits next to `SC_GetFloat` in
`console.csv`, references the *same* `0x517f9c` literal, and was **demoted `V`→`G` by
`verification/console-audit.md` because the anchor is shared**. `SC_GetFloat` stayed `V` on that same
literal with no documented exception. Either both are `G`, or the console audit's demotion of
`SC_ExpectFloat` was wrong. The current pair cannot both be right.

**Rows 5 and 9** have correct names but a `V` grade the review explicitly recommended against. Per §2.3,
that is a definition decision, not a name error; record the override or apply `G`.

---

## 6. Physics boundary

### 6.1 Names — upheld; arithmetic — corrected

`physics.csv` now has **82 data rows: 81 live + 1 `SUPERSEDED_Grid_CellRangeForSphere`**. The note's
repeated "82 functions" (`physics-collision.md:32,38`) conflates rows with live functions; it should say
**81 live functions / 82 rows**, exactly as the superseded row already implies.

The four new live rows are applied in `functions.csv`:

| addr | name | size | callers | callees |
|---|---|---:|---:|---:|
| `0x4615e0` | `PH_NearestEdgeOnFace` | 283 | 1 | 3 |
| `0x45f6c0` | `PH_PushOutCylinders` | 238 | 1 | 0 |
| `0x4652e0` | `PH_RayPlaneIntersect` | 191 | 1 | 0 |
| `0x467430` | `PH_PointInPolygon` | 539 | 1 | 0 |

The four boundary-hole rows (`0x45e3f0`, `0x45e420`, `0x464f80`, `0x464ff0`) are **not** in
`functions.csv` and have zero callers/static refs. Their row comments say so; that part is honest.
`0x45e3f0` `PH_SL_Alloc` has a real anchor: a fixup from inside the region (`0x45e3f8`) to the
`PH_SL_Alloc` string `0x516de0`, so its name is better than a guess. The other three are
semantic/adjacency guesses and correctly graded `G`, not `V`.

### 6.2 The census is stale and internally inconsistent

* `physics-collision.md:103` still says **"Owned: 74 functions, 43,823 bytes."** The table under it sums
  to **74 functions / 46,355 bytes** (verified by summing the group rows). The 43,823 figure is simply
  wrong and was already wrong before the additions.
* `physics-collision.md:32-33` correctly notes the 46,355 sum, but then leaves the wrong 43,823 heading
  in §2. Fix the §2 heading and add the additions. The correct sums are:
  * 82 rows (census 46,355 incl. Grid's 350 B) + 4 named (1,251 B) + 4 holes (~287 B) = **~47,893 B**.
  * 77 applied functions (census minus Grid, plus the 4 named) = **47,256 B** — Grid's 350 B belongs to
    the map-owned row now, and the 4 holes are unowned and not in `functions.csv`.
  * 81 live names (77 applied + 4 holes) = **~47,543 B**.
  The ~287 B hole total is itself unverified: the next ledger row after `0x45e3f0` is `0x45e420`, which
  bounds that region at 48 B, so the "~35 B" in its own row and the 287 B aggregate must be re-measured
  before either is asserted.
* The group census still counts `Grid_CellRangeForSphere` under `grid` (3 functions, 1,246 B) even
  though `physics.csv` supersedes it as a map-owned function. The census therefore double-counts a
  cross-reference. Either keep it and label it "cross-ref, owned by map", or drop it from the physics
  groups and state the boundary excludes it.

### 6.3 "Reconciled" is refuted by the same paragraph

`physics-collision.md:38` says the naming of the eight rows means "the boundary is actually reconciled
rather than merely acknowledged", and the next sentence says "The four table holes are still flagged for
re-analysis." Naming four unreferenced regions does not reconcile a boundary; it documents four unresolved
holes. Replace "actually reconciled" with "the ledger now records the holes; the boundary is closed only
after the four regions are re-analysed", and keep the re-analysis flag.

### 6.4 Caller-count error on the superseded row

`physics.csv:70` says "13 caller(s)" and then "14 callers." Fresh `calls.txt` gives **13** incoming
callers to `0x46dc00`, all in the actor/physics cluster. Keep 13; delete the trailing 14.

---

## 7. Cross-subsystem ownership

### 7.1 `Grid_CellRangeForSphere` (`0x46dc00`) → `map.csv` — upheld

The function operates on the map's spatial grid and is called 13 times from the actor/physics cluster;
map ownership is defensible and the address now has exactly one live row (`map.csv`) plus the
`SUPERSEDED_` cross-reference in `physics.csv`. The only defect is the physics census still counting it
(§6.2). No move recommended.

### 7.2 `VP_BuildScrollAtlas` (`0x4a0a20`) → `renderer.csv` — upheld, with a note-scope caveat

Its sole caller is `MungeTexture` (`0x4a05e0`), which `renderer.csv` owns as `V`; renderer ownership
therefore fits the ledger's partition rule (one address, one owning file). But `textures.md` also uses
`MungeTexture` as a texture-pipeline anchor, so the *analysis notes* disagree about which subsystem the
call belongs to even though the *ledger* is consistent. That is a note-scope overlap, not a ledger error:
add a one-line cross-reference in `textures.md` pointing at the renderer row, and leave the CSV as is.

---

## 8. Two live rows that are not function starts

`0x452160` (`PC_Prim_sysprint`, `scripting.csv:236`) and `0x4542d0` (`PC_Prim_particle`,
`scripting.csv:180`) are live `V` rows, but neither address is in `functions.csv`. They fall **inside**
`FUN_0045215c` and `FUN_004542c0` respectively:

* `0x452160` is a clean `sub esp,0x138` prologue; `FUN_0045215c` starts two bytes earlier.
* `0x4542d0` follows two alignment `nop`s; `FUN_004542c0` (189 B) over-runs the entry.

The review (§3, correction 5) asked that these be recorded as **missed function starts / wrong Ghidra
boundaries** and that `FUN_0045215c`/`FUN_004542c0` be flagged for re-analysis. The correction commit did
not do that: the rows read as ordinary `V` primitives, and `DEDUP.md:103` lists `0x452160` as a normal
Class D address. Their names are probably right (the registration fixups bind them), but the ledger is
silently claiming function entries that Ghidra has not created. Add "function entry; Ghidra boundary
wrong; parent `FUN_*` flagged for re-analysis" to both rows and to the DEDUP Class D entry.

This is the same class of gap as the four physics holes, except the physics rows disclose it and these
two do not. Together they mean **six live ledger rows have no Ghidra function** (four physics holes +
these two); the ledger's "805 addresses" is therefore 799 applied names + 6 ledger-only entries. State
that explicitly rather than letting a reader assume all 805 are applied.

---

## 9. Ranked corrections

1. **Resolve the `V`-bar split (§2.3, §5 row 4).** Highest consequence: it changes the meaning of 354
   grades and currently makes `SC_GetFloat`/`SC_ExpectFloat` a same-literal `V`/`G` contradiction.
   Choose Option A or B, write it once in `map-geometry.md`, and re-derive the affected rows.
2. **Fix the physics census (§6.2-6.3).** Replace the 74/43,823 heading with the measured 74/46,355,
   state **82 rows / 81 live / 77 applied**, add the 4 named (1,251 B) and the 4 holes (~287 B, to be
   re-measured), mark `Grid` as a map cross-ref, and delete "actually reconciled".
3. **Fix `map-geometry.md:365` (§2.4).** `0x4a1320` is a Get-assert owner, not a Set-assert owner. This
   is the exact "two asserts mixed" error the review tried to remove.
4. **Fix `DEDUP.md`'s refreshed table (§3.3).** Six files and both totals are stale; the header is right
   and the table contradicts it.
5. **Record the dimmer grade override (§2.3).** The names are right; the `V` grades exceed the review's
   `G` without the definition being amended. One sentence in each CSV row is enough if Option A is chosen.
6. **Fix the Class D comments (§3.4).** dprint/sysprint aliases are slot writes, not three
   `PC_RegisterPrim` calls; "needs address re-derivation" is false and should be deleted.
7. **Flag `0x452160`/`0x4542d0` (§8).** Add the missed-function-start note; this is the one review
   correction that was silently dropped.
8. **Fix `physics.csv:70` (§6.4).** 13 callers, not 14.
9. **Minor:** the `0x45e3f0` region is bounded at 48 B by the next row, so "~35 B" is unverified; the
   getter's exported C signature and body are decompiler artefacts and should not be cited as
   counter-evidence (§2.2).

---

## 10. Limits of this pass

* This is a 15-row sample of 354 `V` rows, not a full grade re-derivation. The sample was chosen by the
  dispatch, and it over-represents rows with unique strings (12 of 15), so it cannot estimate the
  population-wide `V` error rate.
* Anchor counts are static references from one export; inlined or indirect references are invisible.
* The four physics holes were not disassembled instruction-by-instruction; their sizes are hand-bounded.
* The pre-apply state is reconstructed from `b055dbc` and `tnp_snapshot_v2`, not from a rerun of the
  apply script.
* `litellm/glm-5.3-flash-nvidia` did not produce this review (timeout); the fallback model is named in
  the header so the evidence chain is not overstated.
