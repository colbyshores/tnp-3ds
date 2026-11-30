# Name-collision resolution (pre-apply deduplication)

**Status: complete - the ledger is a clean 1:1 bijection.** Refreshed 2026-11-30 after
`verification/coordinator-review.md`: **805 live rows, 805 distinct addresses, 805 distinct names, 80
`SUPERSEDED_*` rows**, all 13 CSVs parsing at exactly four columns. Three validator rules must all pass
before any apply: address→many-names, name→many-addresses, and duplicate `(addr,name)` pairs.

## Refreshed ledger (2026-11-30, post-`corrections-audit.md`)

**805 live rows, 805 distinct addresses, 805 distinct names, 80 `SUPERSEDED_*`, 0 malformed.** All three
validator rules pass (address→many-names, name→many-addresses, duplicate `(addr,name)`). Of the 805
addresses, **799 are applied Ghidra function names and 6 are ledger-only labels** — the four physics
boundary holes plus `0x452160`/`0x4542d0`. Do not describe 805 as "805 renamed functions".

| CSV | Live rows | `V` |
|---|---:|---:|
| `scripting.csv` | 221 | 215 |
| `netcode.csv` | 117 | 74 |
| `physics.csv` | 81 | 0 |
| `renderer.csv` | 73 | 7 |
| `console.csv` | 69 | 9 |
| `audio.csv` | 53 | 5 |
| `menu.csv` | 53 | 2 |
| `resource.csv` | 52 | 14 |
| `zone.csv` | 27 | 14 |
| `map.csv` | 21 | 4 |
| `animation.csv` | 18 | 1 |
| `textures.csv` | 13 | 3 |
| `actor.csv` | 7 | 5 |
| **total** | **805** | **353** |

These counts are generated from the CSVs, not hand-maintained; earlier versions of this table drifted by up
to 8 rows per file after each demotion round.

## The `V` bar, written down once

`corrections-audit.md` 2.3 caught a genuine defect: the ledger had been applying **two incompatible `V`
standards** at once — an embedded-string rule in some notes and a registration-binding rule in others — with
`SC_GetFloat` (`V`) and `SC_ExpectFloat` (`G`) sitting on the *same* literal as the proof. The bar is now
explicit, and a row's `V` must name which tier it rests on:

| Tier | Anchor class | Grade |
|---|---|---|
| 1 | Embedded string that names this function and is referenced **only** by it | `V` |
| 2 | A **binding site** attaching a script- or console-visible name to this exact address — `PC_RegisterPrim("name", fn)`, `CON_AddCommand("name", fn, …)`, or a pcode prim wrapper passing this function its arguments — **plus** a body consistent with that name | `V` |
| 3 | Embedded string shared inside a sibling family, **where the body independently pins the identity** | `V` |
| 4 | Shared string with nothing distinguishing this function from its siblings; body inference alone; adjacency | `G` |

Consequences: the dimmer setter/getter are `V` on **tier 2** — a registration edge is a unique call edge,
stronger than a copy-pasteable assert string — not on the family assert. The seven shared-anchor demotions
stay `G` because they are **tier 4**: any of the seven `MSG_W*` writers could be the one named `MSG_WB` and
the body does not say which. `SC_GetFloat` is demoted to `G` to match its sibling, which was the rule the
console audit had already applied.

### The class the original pass could not see: one name, two addresses

The original pass checked **address → many names** and nothing else, so a name proposed for two *different*
functions passed silently. It only surfaced when Ghidra applied the set: `ApplyNames.java` suffixes a name
already used elsewhere with `_<addr>`, and two rows came back as `SC_GetString_00480970` and
`VP_DimmerSetIntensity_004a11f0`. **Both were family-shared assert strings** — the anchor class this project
has demoted in every single audit.

| Name | Addresses | Ruling |
|---|---|---|
| `SC_GetString` | `0x475050` (console) vs `0x480970` (menu) | Console keeps it: `0x475050` is the zero-argument script-token getter (clears the keep-quotes flag, calls `SC_GetToken`), which is what `SC_GetString` means in the Quake/Vampire script lineage and what the `SC_` prefix denotes. Menu's takes `(table, id)` and returns a string-table entry — a different operation wearing the same name. Renamed **`SC_GetTableString`**. |
| `VP_DimmerSetIntensity` | `0x4a11f0` (renderer) vs `0x4a1260` (map) | **First ruling was backwards and has been reversed.** The assert `"VP_DimmerSetIntensity:  Invalid dimmer #%d"` is referenced by six functions, so it names the family and cannot decide the collision. The tiebreak is the **pcode registration table**: `PC_RegisterCorePrims` registers `PC_Prim_dimmerSetIntensity` (`0x454040`), whose body passes an **int index** to **`0x4a11f0`** — so `0x4a11f0` is the live setter and keeps the clean name. `0x4a1260` takes a `byte *` name but has **zero callers and zero references**: dead code, renamed `VP_DimmerSetIntensityByName`. Same story on the getter side — `PC_Prim_dimmerGetIntensity` (`0x454090`) calls **`0x4a1320`**, which is now `VP_DimmerGetIntensity`, while `0x4a1360` is dead (`VP_DimmerGetIntensityByName`). **Lesson: a signature that looks like a native is not evidence that it is reachable; check the registration site and the caller count.** |

Only the `SC_GetString` half is a signature collision — **the commit message that called both collisions
"family-shared assert strings" was wrong about that pair**, which had no assert string involved at all.
The dimmer pair was the shared-string case, and its first ruling was also wrong (above).

A third defect the original pass could not see: **16 identical `(addr,name)` rows were written into two CSVs
each** (12 `PH_*` in map+physics, `Grid_CellRangeForSphere`, `MM_ChangeTag` in map+zone,
`PC_EntityMsgQueueHead` in actor+scripting, `VP_BuildScrollAtlas` in renderer+textures). A duplicated
identical pair fails both bidirectional checks, so the validator was blind to it and the apply pass renamed
the same function twice while reporting 812 rows where 796 distinct names existed. Each duplicate now keeps
one live row in the owning subsystem and a `SUPERSEDED_*` cross-reference in the other, so the second file
still records why it claimed the function.

### Conflicts resolved since the original pass

| Address | Winner | Loser | Rule |
|---|---|---|---|
| `0x460eb0` | `PH_SlideMove` (physics) | `map.csv` name | C - owner-subsystem |
| `0x4612c0` | `PH_SlopeSlide` (physics) | `map.csv` name | C - owner-subsystem |
| `0x44d030` | `OVL_DrawList` (menu) | `OVL_ConsoleBegin` (renderer) | **E** - behaviour, not strings |

`0x44d030` is the instructive one and it cuts both ways. The renderer row's `V` rested on the module-level
string `ovl_man.c`, which names a module and not a function - the anchor class demoted in five separate
notes - so the behavioural reading (it walks the whole overlay list and invokes every callback) won the
*name*. But `menu-audit.md` then found that the winning menu row rested on **the same bare `ovl_man.c`
assert**, and that `renderer-audit.md` had already demoted this exact address to `G` on that string. The
name is right and the grade was wrong on both sides; it is now `G`. **A CSV-vs-CSV grade divergence on a
shared address survived the original pass unnoticed**, which is why the apply step must read grades as well
as names.

This pass is a **prerequisite** for writing names into the Ghidra DTM: the apply step is serial and single-writer, and a duplicate address with two live names would silently overwrite. Nothing here mutates Ghidra.

## Ruling classes

| Class | Count | Rule |
|---|---|---|
| A | 3 | Row already marked `SUPERSEDED_*` by an earlier audit (textures-audit 5.1). |
| B | 2 | A `V` (verified) name beats a `G` (guessed) name for the same address. |
| C | 23 | **Owner-subsystem rule**: the subsystem that owns a prefix names the function (`MM_` to zone, `PC_`/`PC_Prim_` to scripting, `RES_`/`DISK_`/`VPK_` to resource, `MSG_`/`NET_`/`CL_`/`SV_` to netcode, `DS_`/`MID_`/`CD_` to audio). |
| D | 11 | Same CSV proposed **several names for one address** (pcode prims). Base name applied, aliases recorded in the losing rows for re-derivation. |
| E | 6 | Resolved by **direct disassembly evidence** (below). |

## Class E - resolved from the decompiled bodies

| Address | Winner | Evidence |
|---|---|---|
| `0x42f020` | `CON_Printf` (renderer row, console-owned name) — **revisited 2026-11-30 per `verification/console-audit.md`: the name is `CON_Printf`, matching the console module's prefix convention. The Class E evidence stands; only the spelling changes.** | formats via `FUN_004af0c0` (vsprintf) into a 512 B buffer, then writes into the console ring with 63-column wrap and a line counter. No developer-level gate, so it is not `CON_DPrintf`. |
| `0x47f190` | `Sys_Error` (resource) | sets `DAT_006bc648=1`, defaults to "No description given", calls `FUN_00481be0`, then `MessageBoxA(..., "Fatal Error...Shutting down", 0x50030)`, then `FUN_004ad930(1)`. A fatal-exit handler with no file/line/assert expression - not an assert. |
| `0x47f210` | `Sys_Log` (resource) | formats into `DAT_0068ed30`, then fans out to `WriteConsoleA` (bit 2), `OutputDebugStringA` or a file write (bit 1), and a second log file (bit 4). A multi-sink logger. |
| `0x4aed40` | CRT `rand` - both rows dropped | `DAT_0051c150 = DAT_0051c150*0x343fd + 0x269ec3; return (DAT_0051c150>>0x10)&0x7fff` - the MSVC CRT `rand()` constants exactly. Quake qrand is a different LCG, and it is certainly not an int-to-float helper. |
| `0x49ea40` | `R_DrawSpans_FullLight` (renderer) | computes one uniform byte (`*DAT_006afc34`, or `(DAT_006b5ca8-DAT_006b5d5c)` divided by `0x88`) and dword-fills `[param_1,param_2)` of `DAT_00691560[param_3]`. A span fill with a single light value, not a map-loader lightmap rect. |
| `0x4a05c0` | `VP_FreeSurfaceCache` (zone) | one line: `FUN_004405c0(DAT_006920c8, 0xd, 0xd)` - frees tag 13 in the surface-cache zone. Names the effect rather than the mechanism. |

## Class D - pcode prims with several names for one address

These 11 addresses each carry 2-4 `PC_Prim_*` names inside `scripting.csv`. **This is no longer an open
defect.** `verification/coordinator-review.md` 6 resolved it from the registration table itself:
`PC_RegisterCorePrims` deliberately registers one implementation under several script-visible names —
`PC_RegisterPrim("stuffCmd", PC_Prim_stuffCmd)`, `("stuffCmd2", PC_Prim_stuffCmd)`,
`("stuffCmd3", PC_Prim_stuffCmd)`, and the same for `dprint`/`dprint2`/`dprint3`,
`sysprint`/`sysprint2`/`sysprint3`, `crashGame`/`crashGame2`/`crashGame3` (`0x45b340`). The address sharing
is intentional aliasing, provable from the binary, not a name-resolution bug. What remains open is only
whether the numbered variants differ in *script-compiler* argument handling; the runtime function does not.

- `00452040` - scripting: PC_Prim_pcprint, PC_Prim_pcprint2, PC_Prim_pcprint3
- `00452160` - scripting: PC_Prim_sysprint, PC_Prim_sysprint3, PC_Prim_sysprint2
- `00452280` - scripting: PC_Prim_dprint, PC_Prim_dprint3, PC_Prim_dprint2
- `004541a0` - scripting: PC_Prim_stuffCmd3, PC_Prim_stuffCmd2, PC_Prim_stuffCmd
- `0045bdb0` - scripting: PC_Prim_crashGame3, PC_Prim_crashGame2, PC_Prim_crashGame
- `0045d630` - scripting: PC_Prim_notePrint4, PC_Prim_notePrint, PC_Prim_notePrint3, PC_Prim_notePrint2
- `0045db60` - scripting: PC_Prim_getKeyValueTo, PC_Prim_getKeyValue
- `0045dd80` - scripting: PC_Prim_gamePrint, PC_Prim_gamePrint4, PC_Prim_gamePrint2, PC_Prim_gamePrint3
- `0045def0` - scripting: PC_Prim_gamePrintPlayer2, PC_Prim_gamePrintPlayer3, PC_Prim_gamePrintPlayer4, PC_Prim_gamePrintPlayer
- `0045e0c0` - scripting: PC_Prim_infoPrint3, PC_Prim_infoPrint, PC_Prim_infoPrint2, PC_Prim_infoPrint4
- `0045e230` - scripting: PC_Prim_infoPrintPlayer2, PC_Prim_infoPrintPlayer, PC_Prim_infoPrintPlayer3, PC_Prim_infoPrintPlayer4

## Note on `0x43e510` and `0x4aed40`

Both are **MSVC CRT** (`__ftol`, 399 callers; and `rand`). They were removed from the engine name CSVs and belong to the CRT/library classification, which also removes them from the ~2020-function engine denominator.

## Apply-pass contract

1. Read every `names/*.csv`, **skip** any row whose name starts with `SUPERSEDED_`.
2. Assert uniqueness by address (currently 0 live duplicates) before writing.
3. Apply serially in one single-writer session against the live workspace; never concurrently.
4. Re-export and diff against `~/tools/ws/tnp_snapshot_v2/decomp/` to confirm only intended renames landed.

