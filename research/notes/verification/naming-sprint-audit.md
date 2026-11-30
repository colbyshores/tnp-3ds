# Naming sprint — adversarial verification

**Auditor:** `litellm/deepseek-v4.1-flash`
**Provenance:** fallback model. `litellm/glm-5.3-flash-nvidia` timed out, and the prior fallback
exhausted context before producing a report. This audit is by a different model from the `qwen` drafter;
independence buys a second reading, **not** superiority. No claim here is "validated by a stronger model".

**Inputs:** `/tmp/kilo/verify_naming_context.md` (29 blocks); `research/notes/names/{hotpath,unreachable}.csv`;
`DEDUP.md`; live `functions.csv` at `~/tools/ws/tnp_analysis/decomp/functions.csv` (read only; no workspace
mutation). The 6 MB `tnp_decompiled.c` was **not** opened.
**Knowledge base:** Obsidian MCP (`obsidian_search_notes`) was available and queried; it returned no
Take-No-Prisoners naming note (only generic verification patterns). No disk-vault fallback was needed.
**Output:** this one file. Nothing else was edited.

---

## 1. The 29 bodies

Verdict key: `upheld` = body supports the name; `misleading` = body contradicts or does not show the
claimed semantics; `underdetermined` = body cannot distinguish, acceptable only as `G` and only if the name
is generic.

| # | addr | proposed | grade | verdict | what the supplied body actually shows |
|---|---|---|---|---|---|
| 1 | `0041dad0` | `HUD_Responder` | G | **underdetermined** | Overlay key responder: `param_1 == 0x60` (`'`'`/console key) slides `OVL_*` panels via `OVL_MoveTo`; `0xd` (Enter); 76-byte text buffer via `FUN_004ae2d0(...,"%c")`. It is a **console/chat overlay** responder, not a HUD draw path. "HUD" is a loose umbrella; the visible body also does not show the claimed Tab/A/E/I/L/M/`say` branches. Acceptable only because `G` and generic. Tighten to `OVL_KeyResponder` / `SB_ChatResponder`. |
| 2 | `0043c8d0` | `CL_CreateMove` | G | **underdetermined** | **The pack shows the caller, not the function.** Body is `FUN_0043c8d0(&DAT_006d4c00 + iVar3*0x4c, ...)` followed by the usercmd serialiser (`MSG_WB/MSG_WL/MSG_WF`, `NET_SendToLocal`). That is `CL_SendMove` (the sole caller). The claimed forward/side/up + 6.6/1.1 clamp logic is not in the supplied body. A CreateMove-shaped out-param signature is consistent, nothing more. |
| 3 | `0043b880` | `VP_RegisterInputCommands` | V | **upheld** | Unambiguous registration block: ~60 `CON_AddCommand` bindings (`bind`, `+forward`, `+jump`, `+attack`, `+use`, `+aimup`, camera, `impulse`, `suicide`, …) plus `CON_AddVariable`/`CON_ClampVariable` for `in_*` and `*Sensitivity*`. Body pins identity. |
| 4 | `00483390` | `VP_BSPBoxFaceWalk` | G | **misleading** | Recursive BSP traversal: node array `DAT_006b5d94` (0x5c stride), node-bbox reject, plane array `DAT_006b5dbc` (0x18 stride), ray/plane distance at `FUN_0043e8a0`, recurse into both children. It is a **box/segment trace**, not a "face walk"; no face is produced in the body. Better `BSP_RecursiveBoxTrace` (or leave `FUN_`). |
| 5 | `00447120` | `NETDP_SessionDialog` | G | **misleading** | DirectPlay session-description **report/parse**: `Ordinal_4`, COM vtable `+0x20`, `MM_Malloc(...,"dplconnection")`, `Sys_Log` of `SName/LName/type: JOINSESSION|CREATESESSION/SessionDesc/flags/maxplayers/session name`, then `PushScript`. No dialog is created. "Dialog" is unsupported. Better `NETDP_ReportSessionDesc` / `NETDP_DumpSessionDesc`. |
| 6 | `0049b250` | `R_DrawSpans16` | G | **upheld** | Sets the span global block from `(start,end,surfidx)`, computes s/t steps and splits the run with `>>4` / `&0xf`. The 16-pixel block signature is present. |
| 7 | `0043edb0` | `PH_PolyobjSweepTransform` | G | **underdetermined** | Eight 3×3 identity matrices in `local_fc[63]`, trig on `param_1[2]`, composition from 8 `float *` args. Proves a matrix-composition helper in the polyobj path; "Sweep" is inference, not proof. Acceptable as `G` descriptive. |
| 8 | `0045b340` | `PC_RegisterGamePrims` | V | **underdetermined / evidence invalid** | Supplied "body" is 4 lines: `FUN_0045b340(); FUN_0045d7a0(); FUN_0046c4c0(); return;`. A function cannot call itself at entry and return; this is a call-site/self-reference artifact, not a 1533-byte registrar. **The claimed 74 `PC_RegisterPrim` bindings are not shown.** `V` is unsupported; demote to `G` until its own body is extracted. |
| 9 | `004394d0` | `DR_DrawAnimString` | G | **upheld** | Walks a string, maps chars to anim-table glyph indices, digits-only mode (`0x10`, `'0'..'9'`), `'|'`/space = 6 units, calls `DR_PtrFromAnimIndex` and the glyph blitters. Body pins an animated-font string routine. |
| 10 | `0043f3c0` | `PH_PolyobjLocalTransform` | G | **upheld** | Same 0x36-float identity block as #7, 5 `float *` args, local offset composition. "LocalTransform" is descriptive and matches the caller (`PH_PolyobjLocalOffset`). |
| 11 | `0047b850` | `SV_WritePlayersToClient` | G | **underdetermined** | **The pack shows the caller** (`FUN_0047b850();` then a 576-bit PVS/visibility bitmask: `NET_BitSet`, `CL_EntityNotVisible`, `MSG_WBUF(...,0x48)`, `NET_Broadcast`). The claimed 0x21-slot cached-baseline field diff is not in the supplied body. Name is plausible from the Quake lineage but unproven here. |
| 12 | `004a25d0` | `CD_MciCommand` | G | **underdetermined** | **The pack shows the caller** (`FUN_004a25d0(1); ... FUN_00404c40(local_64); ...`). The MCI strings in the rationale are not shown, and the function has 4 callers, so an early call site is the likely extraction target. Name plausible; body absent. |
| 13 | `00484c00` | `VP_BuildPolyobjFace` | G | **upheld** | Copies two 3-float points into the face record at `param_5[7..0xc]`, builds the plane with `FUN_0043eb10`, accumulates ±3.4e38 bounds, releases scratch. Face construction is explicit. |
| 14 | `0047de60` | `VP_InitDevices` | V | **upheld** | `QueryPerformance*`, `-windowed/-nomouse/-novideo/-nosound` gates, `D3D_InitVideo`, `DS_Init`, `CD_Init`, `MID_Init`, `FUN_004a4930`, `CON_AddCommand` mouse/joy/pov/time, `CON_AddVariable` joystick/mouse/sys_*. Device/system init is pinned. |
| 15 | `00479c20` | `SV_BuildVisibleEntities` | G | **upheld** | Walks the actor list, skips `0x40000000`, derives a cull radius from model bounds (0.5×extent floor, 128−1.5×height floor), tests frustum planes, `qsort`. Visible-entity build is explicit. |
| 16 | `00429340` | `SB_DrawSlot46` | G | **misleading** | Randomised particle/effect renderer: `FUN_004aed40()` (rand) × 3.051851e-05, rotation matrix `FUN_0043eb10`, many vec3 locals. Dispatched from `R_DrawSpriteModel`. `SB_…Slot46` is a **statbar table index**, not a name, and the `SB_` prefix is contradicted by the sprite-model dispatch. Same class as the `_sub_` placeholders. Leave `FUN_` / `R_EffectDraw_46`. |
| 17 | `00474090` | `SV_WriteSaveInfo` | V | **underdetermined / V unsupported** | **The pack shows the caller** (2 lines: `FUN_00474090(*(undefined4 *)(param_2+4)); } return;`). Worse, the rationale's cited strings (`%s/levname`, `ERROR: couldn't open save info.`) are exactly the strings visible in **#19 `0x4730a0`'s body**, raising cross-attribution. Demote to `G` and re-extract. |
| 18 | `00478390` | `SV_Dump` | V | **upheld** | Console handler prints `"SV_DUMP ?"` usage, `"Not Available"`, parses index/name, switches `all/radius/height/position/…`, walks actors. The usage string names the command. |
| 19 | `004730a0` | `SV_SaveGame_4730a0` | G | **upheld** (name right, rationale wrong) | Body shows `FUN_00459280(0,"saving_pre")`, a `%s/%d/*.*` save-tree walk, `DISK_AllocLoad`/`FUN_004335b0`/`FUN_00433640`, `%s/levname`, `"ERROR: couldn't open save info."`. It is unambiguously SaveGame. The rationale's "no unique anchor string" is false. Drop the `_4730a0` suffix → `SV_SaveGame`. |
| 20 | `004275d0` | `SB_DrawSlot38` | G | **misleading** | Random particle spawn (`FUN_004aed40`), normalise/scale, fixed 8-iteration loop. Effect renderer; `Slot38` is a table index, not semantics. |
| 21 | `004185e0` | `SV_DumpList` | V | **upheld** | Iterates the entity/name list (`FUN_0044df30/60/a0/10`), `qsort`, prints `%d  %s`, `%d(%d)  %s`, `%d(%d)  [%s]`. Indexed list dump is explicit. (The rationale's single "unique" `%d  [%s]` is actually a three-format family.) |
| 22 | `00419150` | `TR_Dump` | V | **upheld** | Console handler prints `"TR_DUMP ?"`, `"Must specify player number"`, parses `p#`/index/switches. Usage string names the command. |
| 23 | `00420480` | `SB_DrawMap` | V | **upheld** | `RES_FindResource("statbar\\maps\\samap.sfd"…)`, `DR_PtrFromAnimIndex("cl_stat.c",…)`, `"No Map Available"`, draws the resource. |
| 24 | `0042a860` | `SB_DrawSlot47` | G | **misleading** | Rand-driven points with `SCR_WarpScreen`, count `param_1[0xf]`: a screen-warp/effect renderer. `Slot47` is a table index, and `SB_` is contradicted by the dispatch path. |
| 25 | `00426060` | `SB_DrawSlot32` | G | **misleading** | Computes the angle/length between two points (`fpatan`, `SQRT`), scales `120/length`: a beam/tracer-style effect. Table index, not a name. |
| 26 | `00422620` | `SB_DrawSlot14` | G | **misleading** | Decodes packed 10-bit coords (`>>0x17`, `>>0xe & 0x1ff`, `>>5 & 0x1ff`) minus 512 and expands them into a working array. Packed-coord effect, table index. |
| 27 | `00473670` | `SV_LoadGame` | V | **upheld** | `FUN_00459280(0,"loading_pre")`, `%s/%d` save-tree walk, `DISK_AllocLoad`/`FUN_004335b0`/`FUN_00433640`, `%s/levname`. LoadGame is explicit. |
| 28 | `0047ed90` | `SV_DumpTotals` | V | **misleading** | **Body is the `sys_graph` overlay draw callback.** It copies a 7-lane timing ring (`*1000.0`, 0x32-entry ring at `DAT_0068e6c8`) and draws bars via `FUN_00438a50`/`FUN_00438470`. There is **no `TOTAL: %d/%d` string in the body**. `VP_InitDevices` (#14) literally does `OVL_SetDrawFunc(&DAT_006c0f40, FUN_0047ed90)` immediately after registering `sys_graph`/`sys_graphheight`/`sys_graphrange`. The `V` is false; rename `Sys_DrawGraph`. |
| 29 | `00477470` | `DEMO_Play` | V | **upheld** | Checks `Stop playing first` / `Stop game first`, prints `"Usage: DEMO_PLAY <demoname>"`, appends `.dem`, copies the name. Usage string names the command. |

**Tally:** 14 upheld, 8 misleading, 7 underdetermined.

---

## 2. Misleading-name list (concrete replacements)

| addr | current | what it is | replacement |
|---|---|---|---|
| `0047ed90` | `SV_DumpTotals` (**V**) | `sys_graph` overlay draw callback (frame-time bars) | `Sys_DrawGraph` |
| `0042a860` | `SB_DrawSlot47` | screen-warp / sprite-effect renderer, table slot 47 | `FUN_0042a860` or `R_EffectDraw_ScreenWarp` |
| `004275d0` | `SB_DrawSlot38` | particle-spawn effect, table slot 38 | `FUN_004275d0` or `R_EffectDraw_38` |
| `00426060` | `SB_DrawSlot32` | beam/tracer effect, table slot 32 | `FUN_00426060` or `R_EffectDraw_Beam` |
| `00422620` | `SB_DrawSlot14` | packed-coordinate effect, table slot 14 | `FUN_00422620` or `R_EffectDraw_Packed` |
| `00429340` | `SB_DrawSlot46` | randomised particle/effect renderer, table slot 46 | `FUN_00429340` or `R_EffectDraw_Cloud` |
| `00483390` | `VP_BSPBoxFaceWalk` | recursive BSP box/segment trace with plane split | `BSP_RecursiveBoxTrace` or `FUN_00483390` |
| `00447120` | `NETDP_SessionDialog` | DirectPlay session-description report + script push | `NETDP_ReportSessionDesc` or `FUN_00447120` |

Also flagged (not "misleading" but wrong grade/claim):
- `0045b340 PC_RegisterGamePrims` (**V**) — V unsupported; demote to `G`.
- `00474090 SV_WriteSaveInfo` (**V**) — V unsupported; demote to `G`, re-extract.
- `004730a0 SV_SaveGame_4730a0` (G) — name correct, drop the address suffix.

---

## 3. The 530 placeholders — ruling

**Discard them as names: do not apply them and do not count them toward the ≥50% criterion. Keep
`unreachable.csv` only as an unreached-coverage artifact.** A wrong prefix is worse than `FUN_`: a reader
and a symbol grep will trust `CON_`/`R_`/`SB_` and skip or mis-file the function, whereas `FUN_431870` is
honest, unique, and still searchable. A guessed subsystem prefix adds a false claim with no upside; the
address suffix already carries all the information the label has.

**Consistency correction (new finding):** the same file contains **61 `SB_DrawSlotNN` rows** (e.g.
`SB_DrawSlot46` = `0x429340`) that are the *same class* — a positional table index with a guessed `SB_`
prefix, contradicted by the `R_DrawSpriteModel` dispatch. The coordinator's "not names" decision covered the
530 but not these 61. Either both are discarded or both are applied; applying one and discarding the other
is inconsistent. Rule: **discard the 61 as names too.** The remaining 197 named rows in `unreachable.csv`
(`SV_Dump`, `TR_Dump`, `SB_DrawMap`, `SV_LoadGame`, …) are real names and may stay as coverage.

Counts in `unreachable.csv`: 788 rows = 530 `*_sub_<addr>` + 61 `SB_DrawSlotNN` + 197 other named rows.

---

## 4. Structural checks and grade counts

Checked with a script against the CSVs (headers excluded) and the live `functions.csv`.

- **Rows/columns:** `hotpath.csv` 314 rows, `unreachable.csv` 788 rows; every row has exactly **4** columns
  in both. No malformed rows.
- **Addresses:** every address matches `^[0-9a-f]{8}$` in both files; **0** addresses missing from
  `functions.csv` (`~/tools/ws/tnp_analysis/decomp/functions.csv`, 4104 functions). Same result against
  `tnp_snapshot_v2`.
- **Identifiers:** **0** invalid C identifiers in either file.
- **Duplicates:** **0** duplicate `(addr,name)` pairs; **0** addresses with more than one name in a file.
- **Cross-ledger collisions:** **0** names in `hotpath.csv` or `unreachable.csv` equal any of the **805** live
  names in the other 13 CSVs.
- **Grade counts — confirmed:**
  - `hotpath.csv` = **35 `V` / 279 `G`** (314).
  - `unreachable.csv` = **113 `V` / 675 `G`** (788).

**Schema note:** the 13 subsystem CSVs each carry a header row (`addr,name,confidence,comment`); `hotpath.csv`
and `unreachable.csv` do not. A naive parser therefore reports 818 live rows / 806 distinct names for the 13
files, not 805 — the extra 13 are header rows. `DEDUP.md`'s 805 is correct only after dropping headers; any
future validator must drop `addr == "addr"` rows explicitly. No actual defect, but the mixed schema is a
trap.

---

## 5. Corrections, ranked by consequence

1. **`0047ed90 SV_DumpTotals` (V) is false.** It is the `sys_graph` overlay draw callback (`OVL_SetDrawFunc`
   in `VP_InitDevices`), and the cited `TOTAL: %d/%d` string is absent from the body. Remove the name, the
   `V`, and the claim; rename `Sys_DrawGraph`. This is the only `V` row whose body directly contradicts the
   name.
2. **The evidence pack is defective for at least 5 of 29 blocks — it captured call sites, not definitions.**
   `0043c8d0`, `0045b340`, `00474090`, `0047b850`, `004a25d0` show the caller (or, for `0045b340`, a
   self-referential 4-line wrapper). The likely cause is first-text-occurrence extraction: a function whose
   caller has a lower address is printed at its call site. Two `V` rows (`0045b340`, `00474090`) rest on
   bodies that were never shown; they must be demoted to `G` and re-extracted before any apply.
3. **The 61 `SB_DrawSlotNN` rows are the same placeholder class as the 530 `_sub_` rows, but were outside the
   coordinator's ruling.** Apply the ruling consistently: discard both sets as names; do not count them.
4. **Apply the "wrong prefix > `FUN_`" rule to `SB_DrawSlotNN`.** `SB_` is contradicted by dispatch from
   `R_DrawSpriteModel`; a wrong prefix is worse than the honest `FUN_` address.
5. **`00483390 VP_BSPBoxFaceWalk` overclaims.** Body is a recursive box/segment trace, not a face walk;
   rename `BSP_RecursiveBoxTrace` or leave `FUN_`.
6. **`00447120 NETDP_SessionDialog` overclaims "Dialog".** Body logs/parses a DirectPlay session description
   and pushes a script; rename `NETDP_ReportSessionDesc`.
7. **`00474090 SV_WriteSaveInfo` cites strings visible in `004730a0`'s body** (`%s/levname`,
   `ERROR: couldn't open save info.`). Verify string ownership before keeping the name; possible
   cross-attribution from the same save path.
8. **`004730a0 SV_SaveGame_4730a0`:** the `_<addr>` suffix is unnecessary for a semantically correct name;
   use `SV_SaveGame`, and correct the rationale (it *does* have unique anchors: `saving_pre`,
   `ERROR: couldn't open save info.`).
9. **`0041dad0 HUD_Responder` is a chat/overlay key responder, not a HUD handler.** Tighten to
   `OVL_KeyResponder` / `SB_ChatResponder`; the visible body does not show the claimed Tab/panel/`say`
   branches.
10. **Uniqueness claims are stated, not proven.** `0044185e0` (sic: `004185e0`) cites one unique format but
    the body has three (`%d  %s`, `%d(%d)  %s`, `%d(%d)  [%s]`). Re-check each `V` "referenced only by this
    function" string with an xref count before applying.
11. **Validator trap:** drop the 13 header rows (`addr == "addr"`) or the live count is 818/806, not 805.
    Make the header-row exclusion explicit in the validator rather than relying on `SUPERSEDED_` filtering.
12. **No server/client prefix is proven for `004185e0 SV_DumpList`.** The body reads netgame state and
    prints an indexed list; `SV_` is a lineage guess. Keep `V` only if the binding edge is shown.
