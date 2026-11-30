# Post-apply coordinator review — collisions, labels, ledger arithmetic, physics boundary

**Reviewer:** independent verification pass. **Date:** 2026-11-30.
**Scope:** the coordinator's post-apply rulings in `names/DEDUP.md`, commit `b055dbc`, and the changes it
made to `analysis/renderer.md`, `analysis/map-geometry.md`, `analysis/menu-ui.md`, `verification/physics-audit.md`.
**Ground truth:** **post-apply** `~/tools/ws/tnp_analysis/decomp/` (`functions.csv`, `tnp_decompiled.c`,
`calls.txt`, `fixups.txt`, `strings.txt`, `data_symbols.txt`), **pre-apply** `~/tools/ws/tnp_snapshot_v2/decomp/`,
PE `research/bin/tnp_z_extract/tnp.exe` (ImageBase `0x400000`), and upstream `sources/hexen/SC_MAN.C`.
No Ghidra workspace was mutated; no CSV or analysis note was edited by this review.

**Verdict key:** `U` upheld · `P` partially upheld · `R` refuted.

| # | Coordinator decision | Verdict | One-line reason |
|---|---|---|---|
| 1 | `SC_GetString` collision → console `0x475050`, menu `0x480970` → `SC_GetTableString` | **U** (outcome) / **R** (rationale) | Correct assignment; the "both collisions were family-shared assert strings" explanation is false for this pair. |
| 2 | Dimmer: `0x4a11f0` = `...ByIndex`, `0x4a1260` keeps `VP_DimmerSetIntensity` as "pcode native" | **R** | `0x4a1260` has **0 callers and 0 references**; the registered prim calls `0x4a11f0` with an **int index**, not a name. Names are on dead code. |
| 3 | Apply accounting: 812 rows → 794 renames + 2 labels, 0 clashes; "clean bijection" | **P** | 794/2 is right, but the validator is blind to duplicate `(addr,name)` rows (16 of them), and the 2 labels are missed **function starts**, not data labels. |
| 4 | Physics: audit accepted, boundary "reconciled" | **P** | The audit's over-narrow finding is right; no ledger change was made. `physics.csv` is still 74 rows / 0 V and none of the 8 addresses were added. |
| 5 | DEDUP counts: 811 live rows, 52 menu rows, V totals, class counts | **P** | `menu.csv` has **53** rows → **812** live, 16 duplicate pairs. Per-file V columns are stale after the commit's own demotions. |
| 6 | Class D aliases left as a "known open defect" | **R** (as framed) | The aliasing is intentional and provable: `stuffCmd/2/3` all register `PC_Prim_stuffCmd`. Not an open defect. |
| 7 | Remaining `V` grades after the three demotions | **P** | At least 7 more `V` rows rest on family-shared anchors and should be demoted under the audit's own bar. |

---

## 1. `SC_GetString` collision — outcome right, rationale wrong

**Upheld.** `0x475050` is a zero-arg script-token getter; `0x480970` is a `(table, id)` string-table lookup.
The rename `SC_GetTableString` and the console ownership of `SC_GetString` are correct.

Evidence (post-apply `tnp_decompiled.c`):

```c
void SC_GetString(void)            /* 0x475050, 12 B */
{
  DAT_006c9cd4 = 0;                /* clear keep-quotes flag */
  SC_GetToken();
  return;
}
```

`SC_GetToken` (`0x474e90`, 433 B) is the real tokenizer; `SC_GetString` is the "strip quotes" wrapper.
Upstream `sources/hexen/SC_MAN.C:192` defines `boolean SC_GetString(void)` as the token scanner
(`CheckOpen` / `AlreadyGot` / `sc_Crossed` / `ScriptPtr` loop), which is the same role in this lineage.
`0x480970` has 23 callers, all menu/statbar label drawers, and indexes the `text\menu.txt` tables loaded
by `SC_LoadStringTables 0x480300`; `SC_GetTableString(table, id)` is the accurate name.

**Correction to the commit message.** `b055dbc` says "Both collisions were family-shared assert strings."
That is false for this pair. The `SC_GetString` collision is a **same-name/different-signature** collision
between a console token getter and a menu string-table accessor; it has nothing to do with an assert string.
The console audit also established that `0x475050` has **no self-naming anchor**, so its old `V` was already
unearned on the audit's own bar (the same bar that produced the `V→G` demotion). The right statement is:
"`SC_GetString` was mis-assigned to the table lookup; the console row keeps the name at `G`, not `V`."
The second collision (dimmer) is also not an assert-string collision in the sense claimed — see §2.

---

## 2. Dimmer collision — the name split is backwards

**Refuted.** The live pcode path never touches `0x4a1260` or `0x4a1360`.

| addr | size | callers | current applied name | what the body does |
|---|---:|---:|---|---|
| `0x4a11f0` | 98 | 2 | `VP_DimmerSetIntensityByIndex` | takes `(int index, float value)`; writes `rec[10]` and dirties mips |
| `0x4a1260` | 181 | **0** | `VP_DimmerSetIntensity` | takes `(byte *name, int value)`; string-compares the name |
| `0x4a1320` | 49 | 1 | **`FUN_004a1320`** (unnamed) | takes `(int index)`; returns intensity |
| `0x4a1360` | 133 | **0** | `VP_DimmerGetIntensity` | takes `(byte *name)`; string-compares the name |

The registered primitives prove the live direction:

```c
PC_RegisterPrim("dimmerSetIntensity", PC_Prim_dimmerSetIntensity);   /* 0x454040 */
PC_RegisterPrim("dimmerGetIntensity", PC_Prim_dimmerGetIntensity);   /* 0x454090 */
...
void PC_Prim_dimmerSetIntensity(...)   /* 0x454040 */
{
  ... iVar2 = *param_2;                /* script arg is an integer index */
  if (iVar2 != -1) VP_DimmerSetIntensityByIndex(iVar2, fVar1);  /* -> 0x4a11f0 */
}
void PC_Prim_dimmerGetIntensity(...)   /* 0x454090 */
{
  ... iVar1 = *param_2;
  if (iVar1 != -1) FUN_004a1320(iVar1);   /* live getter, still unnamed */
}
```

`calls.txt` confirms `0x4a1260` and `0x4a1360` have **zero** callers; `fixups.txt` and `data_symbols.txt`
contain no pointer to either address. The "pcode native" label in `map.csv` is therefore wrong: the pcode
native is the `PC_Prim_*` wrapper, and it calls the index function. The primitive takes an **index**, not a name.

**The assert count is also wrong.** There are two distinct assert strings, not one shared by six functions:

| assert | addr | referenced by |
|---|---|---|
| `"VP_DimmerSetIntensity:  Invalid dimmer #%d\n"` | `0x51b568` | `0x4a1170`, `0x4a11b0`, `0x4a11f0`, `0x4a1260` (**4**) |
| `"VP_DimmerGetIntensity:  Invalid dimmer #%d\n"` | `0x51b594` | `0x4a1320`, `0x4a1360` (**2**) |

The six-address list quoted in `map.csv:25-26` and `renderer.csv:41` mixes the two asserts; `0x4a1320` and
`0x4a1360` do not reference the Set assert at all. The `V→G` demotion is still defensible (each assert is
shared by 4 and 2 functions respectively), but the stated rationale does not support it.

**Correct assignment.** Put the canonical name on the reachable implementation and mark the dead
name-taking twins:

* `0x4a11f0` → `VP_DimmerSetIntensity` (or keep `...ByIndex` but document it as the *primary* implementation
  of `dimmerSetIntensity`, not a variant), `G`;
* `0x4a1260` → `VP_DimmerSetIntensityByName` (dead, 0 refs), `G`;
* `0x4a1320` → `VP_DimmerGetIntensity` (live getter; currently `FUN_`), `G`;
* `0x4a1360` → `VP_DimmerGetIntensityByName` (dead, 0 refs), `G`.

Also fix `renderer.md` §2 ("six functions" list) and `map-geometry.md` row `0x4a1260` ("0 (pcode nat)").

---

## 3. Apply accounting — 812/794/2 verified; the "clean bijection" is row-blind

**Verified independently.** Recomputing from the 13 CSVs and post-apply `functions.csv`:

* 876 total rows = **812 live** + 64 `SUPERSEDED_*`.
* 812 live rows → **796 distinct addresses**, **796 distinct names**, 0 addresses with two distinct live
  names, 0 names on two addresses.
* **794** of the 796 addresses are present in `functions.csv` with exactly the CSV name (0 mismatches).
* **2** addresses are absent from `functions.csv` — the two labels.
* 0 Ghidra `_<addr>` suffixes survive, so there is no residual collision artifact.
* `functions.csv` now has 4,104 entries, matching the commit message.

**Two defects in the claim.** "The ledger is a clean bijection: 796 addresses, 796 names" is true only as a
set statement. As a row statement it hides **16 duplicate `(addr,name)` pairs** — the same row written in two
CSV files. The bidirectional validator checks *address→many names* and *name→many addresses*; a duplicated
identical pair fails neither test, so the validator cannot see these rows. The apply pass consequently
renamed the same function twice (harmless no-ops) and counted 812 where 796 distinct names exist.

The 16 duplicates (verified, not the "14 map/physics rows" in DEDUP):

* 13 map/physics pairs: `PH_CollideFace 0x45f130`, `PH_SweepWorldFaces 0x460430`,
  `PH_SweepVertical 0x460820`, `PH_TraceHull 0x461700`, `PH_PhysicsStep 0x462920`,
  `PH_InitActorPoolFace 0x463b50`, `PH_FaceTraceSetup 0x465080`, `PH_TracePointHull 0x4656d0`,
  `PH_ClipToConvexFace 0x465f40`, `PH_TraceMovedHull 0x466cd0`, `PH_PushFace 0x46dab0`,
  `PH_PopFace 0x46db10`, `Grid_CellRangeForSphere 0x46dc00`;
* `MM_ChangeTag 0x440b50` (map + zone) — the 14th duplicated **map** row is this zone pair, not physics;
* `PC_EntityMsgQueueHead 0x459b30` (actor + scripting);
* `VP_BuildScrollAtlas 0x4a0a20` (renderer + textures).

Fix: either dedupe the CSVs by `(addr,name)` and recompute the headline (812 → 796 rows if the duplicates are
collapsed), or keep them and state "812 live rows, 16 intentional cross-subsystem repeats, 796 distinct names,"
and add a third validator rule that rejects repeated `(addr,name)` rows. DEDUP should not be described as a
1:1 row bijection until one of these is done.

**The two labels are missed function starts, not data labels.** Both `fixups.txt` records are tagged `INFUNC`:

```
0045134c  00452160  3  INFUNC  PC_RegisterCorePrims  FUN_0045215c
00451bf1  004542d0  3  INFUNC  PC_RegisterCorePrims  FUN_004542c0
```

* `0x452160` is a clean `sub esp,0x138` prologue. `FUN_0045215c` starts two bytes earlier (at `0x45215c`,
  over what looks like a pointer/table tail `98 20 45 00`), i.e. Ghidra's start is wrong.
* `0x4542d0` follows two alignment `nop`s at `0x4542ce-0x4542cf`; `FUN_004542c0` (189 B) over-runs the
  boundary and swallows the real entry.

So `PC_Prim_particle` and `PC_Prim_sysprint` are correct **code entry points** the table missed, not data
labels. The honest ledger entry is "function entry, Ghidra boundary wrong; `FUN_0045215c`/`FUN_004542c0`
need re-analysis", and the containing `FUN_*` names remain unresolved. Labeling was the only option retrokit
had, but it should be tracked as a boundary defect, not quietly counted as "2 labels" implying data.

---

## 4. Physics boundary — audit upheld, reconciliation not done

The audit's verdict stands: the 74-row / 43,823-byte census is internally consistent but **over-narrow**.
Nothing in the ledger changed after the audit, so "accepted and reconciled" is not accurate.

Verified against post-apply `functions.csv`:

* **4 live collision functions present in the table, absent from `physics.csv` and unnamed** —
  `0x4615e0` (283 B, face edge-plane distance), `0x45f6c0` (238 B, cylinder push-out),
  `0x4652e0` (191 B, ray/plane), `0x467430` (539 B, point-in-polygon). Total **1,251 B**.
  `0x4652e0`/`0x467430` appear only as call targets in the `PH_ClipToConvexFace` rationale.
* **4 functions absent from `functions.csv` entirely** — `0x45e3f0` (~35 B), `0x45e420` (12 B),
  `0x464f80` (~108 B), `0x464ff0` (~132 B), ~287 B. They cannot be found by summing the table and must be
  manually disassembled and/or added as Ghidra functions before a closed boundary is claimed.

Adding the first four to `physics.csv` would require names (`PH_EdgePlaneImpact`,
`PH_ActorPushOut`, `PH_RayPlane`, `PH_PointInPoly`) and would break the "74 rows" headline; the second four
require Ghidra work first. Until then the draft must keep the "not a closed boundary" caveat. Also carry the
audit's other corrections (`0x46e0f0` is collision response; `0x43e510`/`0x4ad270` are CRT) into the note.

---

## 5. DEDUP ledger arithmetic — specific errors

| claim in DEDUP | actual | source |
|---|---|---|
| 811 live name rows | **812** | 876 total − 64 superseded |
| `menu.csv` 52 rows | **53** | row count |
| 15 addresses carry a second row | **16** | distinct `(addr,name)` repeats |
| renderer: 82 rows / **9 V** | 82 total, **73 live**, 8 V total, **7 live V** | the commit's own `V→G` demotion |
| map: 43 rows / **7 V** | 43 total, **33 live**, **5 V** | two dimmer demotions |
| total **364 V** | 361 total, **360 live** | per-file recount |
| "14 map/physics rows" | 13 map/physics + `MM_ChangeTag` (map/zone) | pair listing above |
| class counts `A=3 B=2 C=23 D=11 E=6` = 45 | 64 superseded rows today | historical, not a breakdown |

The "Rows" column is a **total-row** count, not a live-name count: renderer 82 includes 9 superseded,
map 43 includes 10, actor 25 includes 17, scripting 249 includes 28. The header should say so, or the column
should be relabeled and the live column added. The class counts should be labeled "conflict classes from the
initial dedup pass; 45 of today's 64 superseded rows" so they are not read as an exhaustive accounting.

---

## 6. Class D aliases — resolved, not an open defect

`names/DEDUP.md` still carries "address-sharing aliases remain flagged as the known open defect." The
registration table resolves most of it. The decompiled `PC_RegisterCorePrims` registers one implementation
under several primitive names:

```c
PC_RegisterPrim("stuffCmd",  PC_Prim_stuffCmd);
PC_RegisterPrim("stuffCmd2", PC_Prim_stuffCmd);
PC_RegisterPrim("stuffCmd3", PC_Prim_stuffCmd);
```

The same pattern appears for `dprint`/`dprint2`/`dprint3`, `sysprint`/`sysprint2`/`sysprint3`, and
`crashGame`/`crashGame2`/`crashGame3` (`0x45b340`). These are intentional script-visible aliases of one
implementation, not a name-resolution bug. The ledger should keep one row per primitive name with the shared
target cited, or a base row plus an "aliases: stuffCmd2, stuffCmd3" note — and drop the "open defect"
wording. What remains genuinely open is only whether the numbered variants differ in argument handling in
the script compiler; the runtime function does not.

---

## 7. `V` grades that still rest on shared anchors

The post-apply ledger has **360 live `V`** rows. Scanning every live `V` row for anchor uniqueness found these
rows whose stated anchor is a string also referenced by other functions — the same defect class the audits
demote. Recommend `V→G` (or `V→G` with a replacement anchor) for:

| row | addr | anchor evidence |
|---|---|---|
| `DR_PtrFromAnimIndex` | `0x439c00` | both `"DR_PtrFromAnimIndex:  anim == NULL…"` and `"Invalid anim index…"` are referenced by **6** functions |
| `DR_DrawFont` | `0x438f10` | `dr_draw.c` shared by 5; `"DR_DrawFont:  NULL string\n"` shared by 3 (`DR_DrawFont`, `DR_DrawStringClipped`, `FUN_004394d0`) |
| `VP_GetPolyFromActor` | `0x484b60` | `"VP_GetPolyFromActor:  Invalid polyobj index\n"` shared by 3 |
| `MSG_WB` | `0x42b7f0` | `"MSG_WC: Buffer Overflow\n"` shared by 7 `MSG_W*` writers |
| `MSG_RC` | `0x42bd30` | `"MSG_RC: Read past buffer\n"` shared by 7 `MSG_R*` readers |
| `RES_GetData` | `0x46fd50` | `"RES_MAN: Id List Desynchronized.\n"` shared by 9 `RES_*` functions |
| `NETVCR_ResetPlayers` | `0x44ca70` | `"client"`/`"server"` shared by 4 `NETVCR_*` functions; rationale is call-graph/slot behaviour, not a self-naming string |

`CD_Init`, `CON_CreateVarCommand`, `SC_GetFloat`, `MNU_KillMenuCmd`, and `NETVCR_AddPlayer` also hit shared
strings but have additional body-specific evidence; they are not automatic demotions. The point is that the
three dimmer demotions were correct but not a complete sweep — the same bar applied globally would move
several more rows, and DEDUP should say whether that sweep was performed.

---

## 8. Ordered corrections

1. **Names (highest impact):** swap the dimmer assignment per §2; add `0x4a1320`; rename the two dead
   functions `...ByName`; fix both CSVs' "SIX functions" rationale to the 4/2 split.
2. **Commit/DEDUP prose:** replace "both collisions were family-shared assert strings" and the
   `SC_GetString` `V` implication with the signature-collision explanation; keep `SC_GetTableString`.
3. **Ledger arithmetic:** correct `menu.csv` 53, live 812, duplicates 16, per-file V (renderer 7 live,
   map 5), total 360 live V; add the `(addr,name)` duplicate rule; label the class counts historical.
4. **Physics:** add the 4 live functions with names, record the 4 table holes as Ghidra boundary defects,
   and keep the "not a closed boundary" caveat in the physics note.
5. **Labels:** record `0x452160`/`0x4542d0` as missed function starts / wrong Ghidra boundaries, not data
   labels, and flag `FUN_0045215c`/`FUN_004542c0` for re-analysis.
6. **Class D:** replace "open defect" with the `PC_RegisterPrim` alias evidence and the base-plus-aliases
   representation.
7. **V sweep:** demote the §7 rows or document why each survives the shared-anchor bar.

## 9. Method / limits

Counts come from direct CSV and `fixups.txt`/`calls.txt` parsing, not from the prose notes. Function bodies
and signatures come from post-apply `tnp_decompiled.c`; the pre-apply snapshot was used only to confirm the
commit's delta. The `0x475050` source-lineage claim is semantic (Hexen's `SC_GetString` is the tokenizer);
the TNP body is a thin quote-stripping wrapper over the TNP `SC_GetToken`, so the name is plausible but the
grade stays `G`. No byte-level disassembly beyond the two label entry points was needed; the PE is the
`z_extract` copy because `TC/TNP.EXE` is not present in this workspace.
