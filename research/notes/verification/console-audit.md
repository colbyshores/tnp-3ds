# Console / config draft — independent adversarial audit

**Auditor:** independent verifier (adversarial pass). **Date:** 2026-11-30.
**Target:** `research/notes/analysis/console-config.md` (682 lines, 14 sections); `research/notes/names/console.csv` (69 rows, draft **63 V / 6 G**).
**Ground truth:** `~/tools/ws/tnp_snapshot_v2/decomp/` (`tnp_decompiled.c`, `functions.csv`, `calls.txt`, `strings.txt`, `fixups.txt`), PE `research/bin/tnp_z_extract/tnp.exe` (ImageBase `0x400000`), plus `research/bin/tnp_z_extract/tnp.cfg` and `TNP.VPK` (read-only). Capstone used for the few byte-level checks.
**Prior audits:** `verification/textures-audit.md` (C6b), `verification/scripting-entity-audit.md`, `names/DEDUP.md`.
**Verdict key:** `U` upheld · `P` partially upheld · `R` refuted · `I` insufficient evidence.
**Constraint note:** the draft cites `snapshot_v1` line numbers (`L<n>`). I audited against `snapshot_v2`; its line numbers differ, so I cite *function headers, VAs and decompiled-body quotes* instead. Where the draft's answer depends only on a `v1` line number that I cannot reproduce, that is stated.

**One-line result.** The `V` rate is the primary defect: **true `V` = 10, not 63** (53 demotions). Beyond that, five port-breaking errors: the deferred-command set is **25**, not 7; there is **no single cvar write funnel**; `DAT_00527fc8` has **three** writers (config `exec` included), so config writes are user-read-only-gated; config files are opened by **literal path, not through the VPK**; and the variable-substitution prefix is **`%%`, not `$`**.

---

## 1. `V`-rate audit (primary suspect)

### 1.1 The bar applied

A `V` is allowed only if the function body contains a **self-naming log/assert string that names that function/command and is unique to it**, or it is an **exact match to recovered source**. Module-level/file strings (`Con_man.c`), arena/tag strings (`concmds`, `varstring`), family-shared error templates, and "belongs to the console module" reasoning are **not** sufficient.

Decisive check: the binary contains **exactly four** `CON_*` self-naming strings, all in functions that are *already named* and therefore *excluded* from `console.csv`:

| string | addr | owning function | in console.csv? |
|---|---|---|---|
| `CON_Init:  Unable to open console echo file.\n` | `0x4eff18` | `CON_Init 0x42c360` | no (already applied) |
| `CON_StuffCmd:  NULL cmd\n` | `0x4f04cc` | `CON_StuffCmd 0x42ed10` | no (already applied) |
| `CON_ClampVariable: minValue > maxValue\n` | `0x4f04f4` | `CON_ClampVariable 0x42fdb0` | no (already applied) |
| `CON_RunFrameCommands:  NULL Frame command.\n` | `0x4f05d8` | `CON_RunFrameCommands 0x4302e0` | no (already applied) |

`Con_man.c` (`0x4f04e8`) is the module `__FILE__` and appears only in `CON_Draw`; it names no function. The snapshot's own `[V]` seed annotations (`names_seeds.csv`) confirm the same set: only `CON_Init`, `CON_StuffCmd`, `CON_ClampVariable`, `CON_RunFrameCommands`, `PushScript` are seeded in this region — **none of them is a `console.csv` row**. The `SC_` region seeds only `PushScript`; the rest of the `SC_` family is not seeded at all.

Therefore **50 of the 50 `CON_` V rows have zero literal `CON_*` self-name**, and 11 of 12 `SC_` V rows lack a self-naming anchor. The draft's V rate is inference dressed as verification.

### 1.2 True `V` count

**10 `V`** (53 demotions). Breakdown:
- **2 hard self-naming anchors**: `SC_GetNumber` (`"SC_GetNumber: …"`), `SC_GetFloat` (`"SC_GetFloat: Bad numeric constant\n"`).
- **8 command-identity usage/log anchors**: the handler body itself prints a usage/identity string containing the command name (`EXEC`, `ALIAS`, `ALIAS LIST`, `IF`, `LOOP`, `createvar`, `destroyvar`, `endingflics`).
- If the project insists on a **literal C-symbol** self-name only (no command-name usage strings), the defensible floor is **2**. Either number refutes 63; I report **10** under the stated bar and flag the 8 as the weaker class.

### 1.3 Per-row audit of all 63 `V` rows

Legend: **U** = keep `V`; **D** = demote to `G`. "Anchor" quotes the only candidate string in the body.

| # | addr | proposed | anchor string (verbatim) | unique to this fn? | verdict |
|---:|---|---|---|---|---|
| 1 | `0042e570` | `CON_ExecuteCommand` | `"Unknown command:  %s\n"`, `"%s is user read-only.\n"`, `"string too LONG!\n%s\n"` | no — action/error strings, none names the fn | **D** |
| 2 | `0042db80` | `CON_KeyboardInput` | `"%s\n"` | no | **D** |
| 3 | `0042ef50` | `CON_PrintRaw` | *(none)* | — | **D** |
| 4 | `0042f810` | `CON_AddCommand` | `"concmds"` | no — arena tag, shared allocation | **D** |
| 5 | `0042f910` | `CON_AddVariable` | *(none)* | — | **D** |
| 6 | `0042f9e0` | `CON_AddStringVariable` | `"varstring"` | no — shared allocation tag | **D** |
| 7 | `0042f9d0` | `CON_SetVariableCallback` | *(none)* | — | **D** |
| 8 | `0042fd70` | `CON_SetVariableFlags` | *(none)* | — | **D** |
| 9 | `0042fd80` | `CON_ClearVariableFlags` | *(none)* | — | **D** |
| 10 | `0042fae0` | `CON_DestroyVariable` | *(none)* | — | **D** |
| 11 | `0042fdf0` | `CON_FindCommandOrVariable` | *(none)* | — | **D** |
| 12 | `0042fb60` | `CON_FindVariable` | *(none)* | — | **D** |
| 13 | `0042fc30` | `CON_VariableString` | *(none)* | — | **D** |
| 14 | `0042fc70` | `CON_SetVariableString` | `"varstring"` | no — shared tag | **D** |
| 15 | `0042fbb0` | `CON_SetVariableValue` | *(none)* | — | **D** |
| 16 | `0042fe70` | `CON_WriteConfig` | `"Unable to save userdefs: %s\n"`, `"%s\\userdef.cfg"` | role-identifying but does not name the fn | **D** |
| 17 | `00430270` | `CON_ExecUserConfig` | `"%s\\userdef.cfg"`, `"exec %s"` | no — generic config tokens | **D** |
| 18 | `0042ca30` | `CON_ExecCommandLineCommands` | *(none)* | — | **D** |
| 19 | `00445150` | `CON_InstallDefaultBinds` | `"mouse1 +attack"`, `"mouse2 +forward"`, `"mouse3 +jump"`, `"+forward"` | no — bind data, no fn name | **D** |
| 20 | `0042c9b0` | `CON_CloseEchoFile` | *(none)* | — | **D** |
| 21 | `0042c9d0` | `CON_IsSlidingOpen` | *(none)* | — | **D** |
| 22 | `0042c9f0` | `CON_IsFullyOpen` | *(none)* | — | **D** |
| 23 | `0042ca10` | `CON_ComputeLineWidth` | *(none)* | — | **D** |
| 24 | `0042f2c0` | `CON_Open` | *(none)* | — | **D** |
| 25 | `0042db00` | `CON_OpenInGame` | *(none)* | — | **D** |
| 26 | `0042f2f0` | `CON_Close` | *(none)* | — | **D** |
| 27 | `0042db40` | `CON_CloseKeepScroll` | *(none)* | — | **D** |
| 28 | `0042f110` | `CON_Animate` | *(none)* | — | **D** |
| 29 | `0042f320` | `CON_Draw` | `"Con_man.c"` | no — module `__FILE__`, explicitly insufficient | **D** |
| 30 | `0042f720` | `CON_BlinkCursor` | *(none)* | — | **D** |
| 31 | `0042e320` | `CON_CompleteToken` | *(none)* | — | **D** |
| 32 | `0042e3b0` | `CON_InsertText` | *(none)* | — | **D** |
| 33 | `00430370` | `CON_OpenTextEntry` | *(none)* | — | **D** |
| 34 | `004303f0` | `CON_CancelTextEntry` | *(none)* | — | **D** |
| 35 | `00430420` | `CON_SetTextCallback` | *(none)* | — | **D** |
| 36 | `0042db60` | `CON_DispatchTextCallback` | *(none)* | — | **D** |
| 37 | `0042c350` | `CON_NoopCommand` | *(none)* | — | **D** |
| 38 | `0042cb30` | `CON_HelpCommand` | `"======== CONSOLE COMMANDS ========\n"`, `"======== CONSOLE VARIABLES ========\n"` | no — output header, does not contain `help` | **D** |
| 39 | `0042cda0` | `CON_ClearCommand` | *(none)* | — | **D** |
| 40 | `0042cdd0` | `CON_ExecCommand` | `"    usage:  EXEC <filename>\n"`, `"Unable to EXEC %s\n"` | yes — names the `exec` command, unique | **U** (command-name class) |
| 41 | `0042cf20` | `CON_EchoCommand` | *(none)* | — | **D** |
| 42 | `0042d8c0` | `CON_AliasCommand` | `"usage:  ALIAS name \"<console commands>\"\n"`, `"Max Number of ALIASES reached.\n"` | yes — names `alias` | **U** |
| 43 | `0042da20` | `CON_AliasListCommand` | `"\nALIAS LIST\n===========================\n"` | yes — names `aliaslist` (weakest of the 8) | **U** |
| 44 | `0042d060` | `CON_IfCommand` | `"Usage:  IF (expr) (rel) (exp) (commands)\n"` | yes — names `if` | **U** |
| 45 | `0042d450` | `CON_LoopCommand` | `"Usage:  LOOP (expr) (commands)\n"`, `"Executes the commands (expr) times.\n"` | yes — names `loop` | **U** |
| 46 | `0042d5a0` | `CON_CreateVarCommand` | `"usage: createvar (name) (initvalue)\n"` | yes — names `createvar` | **U** |
| 47 | `0042d740` | `CON_DestroyVarCommand` | `"usage: destroyvar (varname)\n"`, `"%s is not a dynamic convar\n"` | yes — names `destroyvar` | **U** |
| 48 | `0042da70` | `CON_ToggleCommand` | *(none)* | — | **D** |
| 49 | `0042dad0` | `CON_OffCommand` | *(none)* | — | **D** |
| 50 | `0042d850` | `CON_EndingFlicsCommand` | `"usage:  endingflics <magicword> <flicsequence>\n"`, `"invalid flic sequence\n"` | yes — names `endingflics` | **U** |
| 51 | `004812e0` | `VP_Init` | `"exec tnp.cfg"`, banner lines, `"16:22:21 Sep 17 1997\n"`, `"-msg"`, `"-nointro"` | no — boot data, no `VP_Init` anchor | **D** |
| 52 | `00480890` | `SC_LoadStringTable` | `"Unable to open %s\n"`, `"ID out of range [%i]: %s\n"`, `"ERR: expected string in %s\n"` | no — none names the fn | **D** |
| 53 | `00474d90` | `SC_ResetScriptFile` | *(none)* | — | **D** |
| 54 | `00474dd0` | `SC_CloseScriptFile` | *(none)* | — | **D** |
| 55 | `00474e90` | `SC_GetToken` | `"SC_ call before SC_Open()."` | no — names `SC_Open`, shared by 3 fns | **D** |
| 56 | `004753c0` | `SC_SkipNextToken` | *(none)* | — | **D** |
| 57 | `00475050` | `SC_GetString` | *(none)* | — | **D** |
| 58 | `00475060` | `SC_ExpectString` | `"Missing string."`, `"Script error, \"%s\" line %d: %s"` | no — template shared by 5 fns | **D** |
| 59 | `004750f0` | `SC_ExpectToken` | `"Missing '%s'"`, `"Script error, \"%s\" line %d: %s"` | no — shared template | **D** |
| 60 | `004751a0` | `SC_GetNumber` | `"SC_GetNumber: Bad numeric constant \"%s\".\nScript %s, Line %d"` | yes — names `SC_GetNumber` | **U** |
| 61 | `00475200` | `SC_ExpectInteger` | `"Missing integer."`, `"SC_GetNumber: …"` | no — shared; the `SC_GetNumber:` string names a *different* fn | **D** |
| 62 | `00475290` | `SC_GetFloat` | `"SC_GetFloat: Bad numeric constant\n"` | yes — names `SC_GetFloat` | **U** |
| 63 | `00475310` | `SC_ExpectFloat` | `"Missing float.\n"`, `"SC_GetFloat: …"` | no — `SC_GetFloat:` names `SC_GetFloat`, not `ExpectFloat` | **D** |

The six existing `G` rows (`0x42fd90`, `0x42fda0`, `0x42ecc0`, `0x42ef00`, `0x42c330`, `0x4750a0`) remain `G`; none gains an anchor. Note `0x42fd90`/`0x42fda0` are additionally **misnamed** (see §9.3).

**Tally:** 63 `V` → **10 `V` / 59 `G`** (or 15 `V` if registration literals were also accepted — they are not, per the bar). Demotions: 53.

---

## 2. Verdict tallies

Counts below are the exact per-claim rows in §3 (88 numbered claims). They are not the same granularity as the draft's sections, so a few draft bullets are split into two rows.

| group (row prefix) | U | P | R | I |
|---|---:|---:|---:|---:|
| Headlines (H1–H8) | 3 | 3 | 2 | 0 |
| Registries / flags (R1–R10) | 5 | 3 | 2 | 0 |
| Command execution (X1–X10) | 7 | 0 | 3 | 0 |
| UI model (U1–U9) | 7 | 1 | 1 | 0 |
| Built-in commands / cvar table (C1–C8) | 5 | 1 | 2 | 0 |
| Cvar side effects (K1–K6) | 3 | 1 | 2 | 0 |
| Config / load order (G1–G11) | 5 | 2 | 4 | 0 |
| `SC_` / `PC_` / `KV_` (S1–S11) | 7 | 2 | 2 | 0 |
| Corrections + open questions (Z1–Z15) | 7 | 1 | 5 | 2 |
| **total** | **49** | **14** | **23** | **2** |

---

## 3. Per-claim table

Claims are numbered; "§" is the draft section. Evidence is VA + verbatim decompiled construct (v2).

### Headlines

| # | Claim | Verdict | Decisive evidence |
|---|---|---|---|
| H1 | Two singly-linked registries, one namespace; commands `0x14` at `DAT_00527fc0`, cvars `0x24` at `DAT_006da364`; looked up together; commands shadow cvars | **U** | `CON_AddCommand 0x42f810` allocates `0x14` (`MM_Malloc(2000,"concmds")`, fields `+0,+4,+8,+c,+10`); `CON_AddVariable 0x42f910`/`AddStringVariable 0x42f9e0` use caller record with next at `+0x20`; `CON_FindCommandOrVariable 0x42fdf0` scans `DAT_00527fc0` then `DAT_006da364`; `CON_ExecuteCommand 0x42e570` scans commands before cvars. Both add paths reject duplicates in either list, so collisions cannot occur. |
| H2 | Cvar writes go through **exactly one** funnel (`SetVariableValue`/`SetVariableString`); **17** callbacks; **12** audio/video | **R** | 17 is correct (§4). But `CON_ExecuteCommand` writes `+0x0c`/`+0x08` **directly** and calls `+0x1c` itself (see S7); `sv_cameraLerp` callback writes `param_1+0xc`; audio/video count is **10**, not 12 (§4.2). |
| H3 | `wait` is a frame barrier **and the deferral mechanism for level-change commands**; `CON_StuffCmd` splits on `;`; **128**-slot ring; `CON_RunFrameCommands` sets `DAT_00527bb8`; bit-0 commands (`map`, `serve`, `listen`, `join`, `restart`, `forcedisconnect`, `screenshot`) only in that phase | **P** | Split/ring/flag/gating all confirmed (`0x42ed10`, `0x4302e0`). **But** the 7 listed commands are deferred by **bit 0**, not by `wait`; bit-0 commands re-queue themselves in `CON_ExecuteCommand` (`code_r0x0042e82a`). The full bit-0 set is **25**, not 7 (§5.2). |
| H4 | 256×64 char ring `MM_Malloc(0x4000,"conoutput")`; 32×256 input history; wrap 63; control bytes `<=0x1f` dropped; line width from screen width | **U** | `CON_Init 0x42c360`: `MM_Malloc(0x4000,"conoutput")`, clears `0x800` dwords (`0x2000`) at `DAT_00525bb8`. `CON_PrintRaw 0x42ef50`: row `(DAT_00525b20 & 0xff)*0x40 + DAT_00527fc4`; wrap when `0x3f < col`; writes only `'\x1f' < byte`. History: `& 0x1f` mask × `0x100` stride. `CON_ComputeLineWidth 0x42ca10`: `DAT_004eff14 = screenWidth/8 - 1`. |
| H5 | `SC_` is a **Quake-derived** `script.c`; four strings are **verbatim Quake**, making the family `V` | **R** | id-Software/Quake has **no `script.c`** (657-file tree; `QW/client`, `WinQuake` contain `cmd.c`, `cvar.c`, no script parser). Raven's GPL Hexen II tree (736 files) also has no `script.c`. Exact strings are not in public Quake sources. Only 2 `SC_` fns have self-naming strings (§1). |
| H6 | `SC_` and `PC_` unrelated; `SC_` tokenises `*.cfg/*.txt/*.vbm` | **P** | Independence **U** (no `SC_↔PC_` call edges; `SC_` callees are only `SC_*`, `DISK_AllocLoad`, `MM_*`, `Sys_Error`, CRT). `*.cfg/*.txt` **U** (`PushScript` callers). `*.vbm` **R** — no `SC_`/`PushScript` caller parses `.vbm`; `ParseVBMFile` uses its own reader. |
| H7 | Config order: `CON_Init` → 19 inits → banner → `exec tnp.cfg` → `userdef.cfg` if present else default binds → `+cmd` | **P** | Order is right (`0x4812e0`). The "19 subsystem inits" is **18 inits + 1 font load**, and the font load (`0x470090`) is **mid-sequence**, not after all inits (**R** on the count/ordering). |
| H8 | `vp_ambientlight` is a command, not a cvar; confirms textures-audit C6b | **U** | `0x483c10`: `FUN_0042f810("vp_ambientlight",FUN_004852d0,1)`; handler `0x4852d0` prints `"vp_ambientlight = %d\n"`, `atoi`, clamps `0..0xff`, `DAT_006b61d0` is a plain global. Agrees with `textures-audit.md` C6b. |

### Registries, records, flags (§1)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| R1 | Command record `0x14`; cvar record `0x24`; offsets as tabled | **U** | `0x42f810` allocates `0x14`; `0x42f910`/`0x42f9e0` write `+0x00,04,08,0c,10,14,18,1c,20` (next at `+0x20`). |
| R2 | `+0x08 == NULL` is the numeric/string discriminator | **U** | `CON_SetVariableValue 0x42fbb0`: only writes `+0x0c` `if (puVar3[2] == 0)`; `CON_SetVariableString 0x42fc70` only writes `+0x08` when `puVar6[2] != 0`. |
| R3 | `CON_AddCommand` returns the record so callers can OR flags; `CON_Init` uses it for 4 hidden; `FUN_004812e0` uses arg 3 for 7 deferred | **P** | Return value used for `if/loop/createvar/destroyvar` (OR 2) ✓; boot passes arg 1 for 7 ✓. But the third argument sets **bit 0 only** (`if ((char)param_3) puVar5[3] = 1`), and there are **25** bit-0 commands, and **9** hidden (5 more via `0x42fd90` — see R6). |
| R4 | Command flag bit 0 = deferred; bit 1 = hidden from completion | **U** | `CON_ExecuteCommand`: `if ((flags&1)==0 OR DAT_00527bb8)`. Completion skips `+3 & 2`. |
| R5 | Cvar flags: bit 0 clamp, bit 1 archive, bit 2 user-read-only, bit 3 never tested | **P** | bit0 ✓ (`0x42fbb0`), bit1 `&2` in `0x42fe70` ✓, bit2 `&4` gate ✓, bit3 untested ✓. **But** bit4 (`0x10`) is tested (`help 0x42cb30`, completion), bit5 (`0x20`) is tested (`destroyvar`); both are omitted from the table. |
| R6 | "Bit 3 is set together with bit 2 only on `CurrentTime`/`FrameTime`" | **R** | `CON_SetVariableFlags(...,0xc)` is called for **6** cvars: `actorsInUse 0x6e9780`, `cl_DegenerateCamera 0x6e8d00`, `cl_RemoteCameraTarget 0x6e8dc0`, `teamcolor 0x6d4bc0`, `CurrentTime 0x6bc660`, `FrameTime 0x6bc620`. |
| R7 | `DAT_00527fc8` set **only** by console Enter and `+cmd` | **R** | Three writers: `0x42db80` (Enter), `0x42ca30` (`+cmd`), **`0x42cdd0` (the `exec` handler)** — see §6.3. |
| R8 | Every lookup checks `nameLen` before `__strcmpi` | **P** | Add/Find/SetString do; `CON_SetVariableValue 0x42fbb0`, `CON_FindVariable 0x42fb60`, `CON_VariableString 0x42fc30` call `__strcmpi` with **no** length precheck. |
| R9 | Commands shadow cvars | **U** | Dispatch scans `DAT_00527fc0` first; duplicates are rejected at registration, so the shadow case is unreachable but the order is commands-first. |
| R10 | `CON_FindCommandOrVariable` has 1 caller | **U** | `calls.txt`: only `CON_Init`. |

### Command execution (§2)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| X1 | `CON_StuffCmd` splits on `;` outside quotes | **U** | `0x42ed10` toggles on `"` and splits on `;` outside quotes. |
| X2 | `wait` requeues the remainder into a 128-slot ring | **U** | `&DAT_00527bc0 + DAT_00525bb4*4`, write index wraps `& 0x7f`. |
| X3 | `CON_RunFrameCommands` sets `DAT_00527bb8=1`, drains, frees | **U** | `0x4302e0` sets `1`, loops, then sets `0`. |
| X4 | Bit-0 command **full list** = the 7 named | **R** | All `FUN_0042f810(...,1)` sites: 25 commands (§5.2). |
| X5 | `CON_ExecuteCommand` order: length guard, argv, var subst, deferred gate, handler, cvar, miss | **U** | Matches body; minor omissions (relative `+` arithmetic, `"Default"` string fallback). |
| X6 | `$variable` substitution (token begins `$`) | **R** | Disassembly `0x42e6e8 cmp byte [eax],0x25` / `0x42e6ed cmp byte [eax+1],0x25` → prefix is **`%%`**, e.g. `%%name`; `+%%name`, `+%%name-` arithmetic. |
| X7 | Bare-cvar query strings `%s = %s`, `%s = %g [%.2f, %.2f]`, `%s = %g` | **U** | `0x42e570` body. |
| X8 | Read-only gate `DAT_00527fc8 && (flags&4)` → `"%s is user read-only.\n"` | **U** | `0x42e570:39238`. |
| X9 | `CON_StuffCmd("echo a; wait; echo b")` prints `a`, queues `b` | **U** | Trace of `0x42ed10`. |
| X10 | `CON_StuffCmd("map e1; echo loaded")` defers **both** tokens | **R** | `CON_ExecuteCommand` re-queues only its own `param_1` (`"map e1"`); `"echo loaded"` is executed immediately by the `CON_StuffCmd` tail call. |

### UI model (§3)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| U1 | `CON_Printf` formats into 512 B then **calls `CON_PrintRaw`** | **R** | `0x42f020` callees are `FUN_004af0c0`, `FUN_004aead0`, `FUN_004aef70`; it **inlines** the ring-write loop. |
| U2 | Both `Printf`/`PrintRaw` drop bytes `<=0x1f` except `\n`; mirror to echo file | **U** | Identical loops in both. |
| U3 | `CON_Printf` 197 callers, `CON_PrintRaw` 16 | **U** | `functions.csv`. |
| U4 | `verbose` registered, never read | **U** | `DAT_006da3c0` appears exactly once (`0x42c360` registration); `"verbose"` string referenced only there. |
| U5 | Completion skips command bit 1 or cvar mask `0x10` | **U** | `0x42db80` tests `+3 & 2` and `+6 & 0x10`. |
| U6 | History 32×256; write `DAT_00525afc`, read `DAT_00525b0c` | **U** | Mask `&0x1f`, stride `0x100`; CON_Init clears `0x2000`. |
| U7 | `CON_Animate` uses `con_speed`×frametime, target clamped `[8,200]`, 1.75 s row timer | **U** | `0x42f110`. |
| U8 | `CON_OpenTextEntry` forces `_DAT_005259f4 = 0` unconditionally | **P** | `0x430370` sets `0x40000000` first; only the active branch (`param_2 && param_3`) sets `0`. |
| U9 | `CON_BlinkCursor` glyphs `0xb/0x8b/0x4b` on 0.04 s boundaries | **U** | `0x42f720`. |

### Built-in commands / cvar table (§4)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| C1 | Command table (clear/help/exec/echo/alias/aliaslist/if/loop/createvar/destroyvar/con_toggle/con_off/endingflics + boot set) | **U** | `0x42c360` inlined registrations; `0x4812e0` boot registrations; `0x42c330` registers `sendsound`. |
| C2 | `sendsound` handler is a 1-byte `ret` | **U** | `0x42c350: c3 90 90 …`. |
| C3 | `CON_Init` cvar defaults `con_texture = 1.5` | **R** | `FUN_0042f910(&DAT_006da380,"con_texture",0x3f800000,0)`; `0x3f800000 = 1.0`. |
| C4 | `con_toplines` default 4 | **P** | Registered with `0x40800000` (=4.0) but `CON_Init` then executes `_DAT_006da30c = 0`; effective initial value is **0**. |
| C5 | `con_bottomy` 200, `con_color` 255, `con_promptcolor` 28, `con_promptrate` 0.2, `con_speed` 300, `system1/2` 1/2 | **U** | `0x42c360` immediates. |
| C6 | `alias` table 64×8 at `DAT_00527dc0` | **U** | `if (0x3f < iVar7)` cap; stride `iVar7*2` dwords. |
| C7 | `if` equality margin 0.0001 | **U** | Literal `"Relations have a 0.0001 margin of equality\n"`. |
| C8 | 160 cvar-registration sites | **R** | 167 distinct `(address,name)` registrations (162 numeric + 9 string calls minus definitions); the 160 is not reproducible. |

### Cvar side effects (§5)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| K1 | **17** callback registrations | **U** | 10 callers of `0x42f9d0`, 17 records: `bandwidth`, `sb_speed`, `name`, `hostname`, `team`, `teamcolor`, `teamname`, `snd_active`, `sv_cameraLerp`, `GAMMA`, `BRIGHTNESS`, `CONTRAST`, `cd_volume`, `cd_active`, `snd_volume`, `midi_volume`, `midi_active` (§4.1). |
| K2 | **12** of them audio/video | **R** | Audio = 7 (`sb_speed`, `snd_active`, `cd_volume`, `cd_active`, `snd_volume`, `midi_volume`, `midi_active`); video = 3 (`GAMMA`,`BRIGHTNESS`,`CONTRAST`); total **10**. `sv_cameraLerp`/`teamcolor` only reach 12 by a stretch. |
| K3 | `sv_cameraLerp` callback vetoes its value | **U** | `0x478310`: not-server → `"Not Available\n"`, then forces `+0x0c` to `0` or `0x3f800000`. |
| K4 | Callbacks run synchronously in caller context | **U** | `0x418bd0`/`0x44dff0` build and send `MSG_*` inside the callback. |
| K5 | Callback table defaults listed (`teamcolor` etc.) | **P** | Registrations give `teamcolor` default `255.0` (not "—"), `bandwidth` `56500.0`, `sb_speed` `100.0`, `cd_volume` `0.2`, `snd_volume` `0.5`; the table's "—" is the registration's archive flag, not the default. |
| K6 | `teamcolor` colour constants 250/238/143/254 | **R** | `0x44e100`: `0x43780000`=**248.0**, `0x436e0000`=238.0, `0x430f0000`=143.0, `0x437e0000`=254.0. |

### Config load order (§6)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| G1 | Boot order `CON_Init → inits → banner → exec tnp.cfg → userdef → +cmd → intro` | **U** | `0x4812e0` order exactly as shown. |
| G2 | **19** subsystem `*_Init` calls | **P** | 19 calls between `FUN_00470c00` and the banner, but one is the font load `FUN_00470090("fonts\\scifnt.sfd","&DAT_006da264")`; **18 inits + 1 loader**. |
| G3 | Font/console-background load after all inits | **R** | Font load is **mid-sequence**: `… 0x483c10, 0x470090(font), 0x43b880, 0x480300, …` (8 more inits follow). |
| G4 | No separate config search path; configs resolved through the VPK mount chain | **R** | `exec` → `PushScript(file,0)` → `DISK_AllocLoad(...,0)`, which **skips `VPK_LookupFile`** and does `fopen(literal,"rb")`. `userdef.cfg` probe `0x433520` is a direct `fopen`. Only `text\*.txt`/`clamp.txt` callers pass mode **1** (VPK). Configs are **literal-path, on-disk**, not VPK. |
| G5 | `userdef.cfg` overrides `tnp.cfg`; absent → default binds | **U** | Order + sole `CON_InstallDefaultBinds` caller `0x430270`. |
| G6 | Default binds include `mouse1 +attack` / `mouse2 +forward` / `mouse3 +jump`, table `0x4f1660`, stride `0x32` | **U** | `0x445150`. |
| G7 | `tnp.cfg` is `;`-separable and `#`/`;`-commented by the scanner | **R** | `SC_GetToken` treats **only `;`** as a comment to EOL; `#` is an ordinary token char. In `exec`, `;` is a **comment**, not a separator, so config lines cannot use it as a separator. The shipped `tnp.cfg` uses `// …` inline comments, which are **not** comments to `SC_GetToken`. |
| G8 | `exec` failure is non-fatal | **U** | `0x42cdd0` prints `"Unable to EXEC %s\n"` and returns. |
| G9 | `CON_WriteConfig` order: cvars, binds, mouse/joy/pov, vid, hostname | **P** | Actual write order: **binds → mouse → joy → pov → `vid_setmodebydesc` → archived cvars → hostname** (`0x42fe70`). |
| G10 | `hostname` written as `%s %s`; `name` is the one **unquoted** string cvar | **R** | `0x42fe70`: names equal to `"name"` **or** `"hostname"` use the **quoted** `"%s \"%s\"\n"`; every other string cvar uses unquoted `"%s %s\n"`. The draft has this inverted. |
| G11 | `LAN.CFG` read by the network-menu code | **R/I** | No `lan.cfg`/`LAN.CFG` literal anywhere in `tnp.exe` (only `%s\\userdef.cfg` and `exec tnp.cfg` exist as cfg strings). File is in `TNP.VPK` but no code path references it by name in this build. |
| G12 | `SC_LoadStringTable` ids 1..0x1f4, tag `"string"`, menu/pdd tables | **U** | `0x480890`: `0 < id < 0x1f5`, `MM_Malloc(~len,"string")`; callers `"text\\menu.txt"`/`"text\\pdd.txt"`. |

### `SC_` / `PC_` / `KV_` (§7–9)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| S1 | `SC_` tokenizes `;` as a comment to EOL | **U** | `0x474e90`: `if (*pcVar6 == ';') { skip to '\n'; line++ }`. |
| S2 | `CON_StuffCmd` treats `;` as a command separator | **U** | `0x42ed10`. |
| S3 | `SC_` separate from console splitter | **U** | Distinct code; `exec` reconstructs lines and calls `CON_StuffCmd`. |
| S4 | `SC_` unrelated to `PC_` VM | **U** | No call edge between `0x45xxxx` PC_ and `0x474b–4754` SC_; `SC_` callees limited to `SC_*`, `DISK_AllocLoad`, `MM_*`, `Sys_Error`, CRT. |
| S5 | `KV_StringIdForKey` returns a pcode string id via `PC_Strings` | **U** | `0x4972b0` returns `FUN_00459d70(DAT_006b5d70 + …*0x40 + 0x20)`, which searches `DAT_0052e5e4[0..DAT_0052e608]` (the pcode string table) and returns the index. |
| S6 | Four strings are **verbatim Quake** | **R** | id Quake has no `script.c`; exact strings absent from public Quake/Hexen II GPL sources. Mixed formatting (`Script %s, Line %d` vs `line %d`) indicates bespoke code. |
| S7 | Four strings justify a family-wide `V` | **R** | Three of the four are family-shared: `"Script error, …"` used by `SC_ExpectString/ExpectToken/ExpectInteger/ExpectFloat`; `"SC_ call before SC_Open()."` by `SC_GetToken/SC_GetFloat/SC_ExpectFloat`; `"SC_GetFloat: …"` by both `SC_GetFloat` and `SC_ExpectFloat`. Shared strings name at most one function. |
| S8 | `SC_` state globals as tabled | **P** | Roles of `DAT_0068e36c` and `DAT_0068e374` are **swapped**: `DISK_AllocLoad` **returns the size** (`0x433720` returns `DVar4`) and stores the **buffer pointer** into `*param_2`; so `DAT_0068e36c` = size, `DAT_0068e374` = buffer base (`MM_Free(DAT_0068e374)` in `0x474dd0` confirms). |
| S9 | `SC_` block = 13 functions, boundaries `0x474bf0–0x4753c0` | **P** | 13 entries in that exact range, but the real family continues: `0x4753d0` (`SC_CompareToken`-like), `0x475420` (`SC_CheckToken`-like, `"Bad syntax."`), `0x475480` (`SC_CompareToken`), `0x4754a0` (`SC_ScriptError`, the shared `"Script error…"` emitter) → **17** SC_ functions. |
| S10 | `SC_GetToken` token cap 0x1ff in 512 B buffer | **U** | `0x474e90` compares `pcVar7 == DAT_006c9cc4 + 0x1ff`. |
| S11 | `PC_Interpret 0x455a40`, `PC_LoadObject 0x4546c0` | **U** | `functions.csv`. |
| S12 | `SC_` parses `.vbm` text sections | **R/I** | No `.vbm` caller of `SC_GetToken`/`PushScript`; `.vbm` is parsed by `ParseVBMFile`. |

### Corrections and open questions (§12–13)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| Z1 | (C1) `vp_ambientlight` is a command, not a cvar | **U** | `0x42f810` registration; agrees with `textures-audit.md` C6b. |
| Z2 | (C2) inline integer clamp, not `CON_ClampVariable` | **U** | `0x4852d0` clamps `0..0xff` inline. |
| Z3 | (C3) `0x42f020` = `Con_Printf`, live; recommend `CON_Printf` | **P** | It is the console print (see §8), but the prefix should be `CON_Printf` (§8). |
| Z4 | (C4) `NET_DebugLog 0x447d60` is a 1-byte `ret` | **U** | Bytes `c3 90 90 …`. |
| Z5 | (C5) `0x47f190`/`0x47f210` = `Sys_Error`/`Sys_Log` | **U** | Consistent with DEDUP class E; no regression. |
| Z6 | (C6) `concmds` is a malloc tag, not a command | **U** | `"concmds"` at `0x4f0034`; the command at `0x4f002c` is `help`. |
| Z7 | `CON_DestroyVariable 0x42fae0` sole caller is `destroyvar` | **R** | `calls.txt`: sole caller is `PC_LoadObject 0x4546c0`. `destroyvar 0x42d740` does its own inline unlink/free. |
| Z8 | `verbose` dead | **U** | Only the registration references `DAT_006da3c0`/`"verbose"`. |
| Z9 | bit 3 never tested | **U** | No test of `& 8` on a cvar record; only set via `0xc`. (Table still misses bits 4/5 — R5.) |
| Z10 | `CON_OrVariableValueBits`/`AndNot` create an aliasing bug | **R** | Both callers (`0x447d70`, `0x477b60`) pass **command records** (`FUN_0042f810` return); `+0xc` is the **command flags** field, and they OR `2` (hidden). No cvar/float aliasing. Rename to `CON_OrCommandFlags`/`CON_AndNotCommandFlags`. |
| Z11 | Four zero-caller functions are function-pointer reachable | **R** | `0x4753c0`, `0x4750f0`, `0x42fd80`, `0x42fda0`: 0 callers and **no 4-byte VA anywhere in the image** (whole-file scan; `.rdata`/`.data` included). Dead code. |
| Z12 | `FUN_00448100` is an "intro-seen predicate" | **R** | `0x448100` calls `FUN_00447120`, sets `DAT_0052b340/48`, `CreateEventA(...,"ClientEvent")`, prints `"Joining a session\n"` — a **session/launch probe**, not intro state. |
| Z13 | `con_texture` maps to `console.sfd` frames; not traced | **I** | Not traced in this pass either; the note correctly leaves it open. |
| Z14 | `endingflics` magic word not decoded | **I** | Not decoded; game content. |
| Z15 | `LAN.CFG` parser not located | **R** | No `LAN.CFG` reference in the exe (G11). |

---

## 4. Callback enumeration (verified from every `0x42f9d0` site)

`CON_SetVariableCallback 0x42f9d0` has **10 callers**; each call resolves to one record. **17 registrations**, and the list is exactly the draft's set (names and callbacks confirmed by the paired `FUN_0042f910`/`FUN_0042f9e0` registration in the same function):

| # | cvar | registered at | default | callback | side effect |
|---:|---|---|---|---|---|
| 1 | `bandwidth` | `0x4174b0` (`&DAT_006e8d80`) | 56500.0 | `0x418bd0` | `MSG_WF` send; `"No effect without client\n"` |
| 2 | `sb_speed` | `0x41bfb0` (`&DAT_00525730`) | 100.0 | `0x41cae0` | rescale sound buffers |
| 3 | `name` | `0x447d70` (`&DAT_006d73c0`) | `"Slade"` | `0x448c90` | reset/broadcast name |
| 4 | `hostname` | `0x447d70` (`&DAT_006d85e0`) | `"UNNAMED"` | `0x448d70` | broadcast server name |
| 5 | `team` | `0x44d5d0` (`&DAT_006d7340`) | 0 | `0x44dff0` | clamp, re-derive `teamname`/`teamcolor` |
| 6 | `teamcolor` | `0x44d5d0` (`&DAT_006d4bc0`) | 255.0 | `0x44e100` | colour map `248/238/143/254`, broadcast |
| 7 | `teamname` | `0x44d5d0` (`&DAT_006d4a80`) | `"Muties"` | `0x44e100` | same callback |
| 8 | `snd_active` | `0x475fb0` (`&DAT_0068e5c0`) | 1.0 | `0x476120` | audio enable/disable |
| 9 | `sv_cameraLerp` | `0x477b60` (`&DAT_006c1a40`) | 1.0 | `0x478310` | veto to 0/1, else per-client flag |
| 10 | `GAMMA` | `0x481c80` (`&DAT_00691528`) | `DAT_006bc5ec` | `0x4822f0` | palette rebuild |
| 11 | `BRIGHTNESS` | `0x481c80` (`&DAT_00691500`) | 0.5 | `0x482310` | palette rebuild |
| 12 | `CONTRAST` | `0x481c80` (`&DAT_006914d8`) | 0.5 | `0x482330` | palette rebuild |
| 13 | `cd_volume` | `CD_Init 0x4a19a0` (`&DAT_00699240`) | 0.2 | `0x4a2e90` | `auxSetVolume` |
| 14 | `cd_active` | `CD_Init 0x4a19a0` (`&DAT_00699280`) | 1.0 | `0x4a2c90` | MCI open/stop |
| 15 | `snd_volume` | `DS_Init 0x4a5700` (`&DAT_006990e0`) | 0.5 | `0x4a7040` | `IDirectSoundBuffer_SetVolume` |
| 16 | `midi_volume` | `0x4a7b30` (`&DAT_00699060`) | 1.0 | `0x4a85f0` | `midiOutShortMsg` CC#123 |
| 17 | `midi_active` | `0x4a7b30` (`&DAT_006990a0`) | 0 | `MID_PlayCurrent` | restart MIDI |

**Draft errors here:** (a) "12 audio/video" → **10** (7 audio + 3 video); (b) several "—" defaults are wrong; (c) `teamcolor`'s first colour constant is **248.0**, not 250.0.

---

## 5. Structural numbers (Task 3)

### 5.1 Two registries / shadowing — **U**
Verified as H1/R1/R9. Command `0x14` at `DAT_00527fc0`; cvar `0x24` with next at `+0x20` at `DAT_006da364`; `CON_FindCommandOrVariable 0x42fdf0` scans commands then cvars; `CON_ExecuteCommand` dispatches commands first.

### 5.2 Scrollback & history — **U**
`CON_Init 0x42c360`: `MM_Malloc(0x4000,"conoutput")`; row `(DAT_00525b20 & 0xff) * 0x40`; 64 columns; drops `<=0x1f` except newline. History `DAT_00525bb8`, index `&0x1f`, stride `0x100`, `0x2000` bytes = **32 × 256 B**. Both confirmed.

### 5.3 `wait` barrier / bit-0 gate — **P (mechanism U, list R)**
- `CON_StuffCmd 0x42ed10` splits on `;`, and a `wait` token copies the remainder into `&DAT_00527bc0 + DAT_00525bb4*4` (write index wraps `&0x7f` = **128** slots).
- `CON_RunFrameCommands 0x4302e0` sets `DAT_00527bb8 = 1`, drains `read→write` with `CON_StuffCmd(slot,0)` + `MM_Free`, then sets `0`.
- The gate is `CON_ExecuteCommand`: `if ((flags & 1) == 0 || DAT_00527bb8) execute; else re-queue param_1`.
- The draft's §2.2 claim that `DAT_00527bb8` is "written in exactly three functions (`CON_Init`, `CON_ExecuteCommand`, `CON_RunFrameCommands`)" is **R**: `CON_ExecuteCommand` only *reads* it. Writers are `CON_Init` (`=0`) and `CON_RunFrameCommands` (`=1`, then `=0`).
- **Full bit-0 list = 25**, every `FUN_0042f810(...,1)` site:
  1. `edict_disconnect` (`0x447d70`)
  2. `WARPTO` (`0x4717c0`)
  3. `reload` (`0x4717c0`)
  4. `quicksave` (`0x4717c0`)
  5. `quickload` (`0x4717c0`)
  6. `snd_clist` (`0x475fb0`)
  7. `snd_play` (`0x475fb0`)
  8. `snd_stop` (`0x475fb0`)
  9. `snd_list` (`0x475fb0`)
  10. `restart` (`0x4812e0`)
  11. `map` (`0x4812e0`)
  12. `serve` (`0x4812e0`)
  13. `listen` (`0x4812e0`)
  14. `join` (`0x4812e0`)
  15. `forcedisconnect` (`0x4812e0`)
  16. `screenshot` (`0x4812e0`)
  17. `blackandwhite` (`0x481c80`)
  18. `flushcache` (`0x483c10`)
  19. `vp_enginecmd` (`0x483c10`)
  20. `sizedown` (`0x483c10`)
  21. `sizeup` (`0x483c10`)
  22. `vp_ambientlight` (`0x483c10`)
  23. `vp_fadedist` (`0x483c10`)
  24. `vp_renderdist` (`0x483c10`)
  25. `vp_fov` (`0x483c10`)
  The draft's 7 are only the boot-registered subset. (`edict_disconnect` additionally gets `|2` via `0x42fd90`, so flags = 3.)

### 5.4 Callback surface — **17 U / "12 audio-video" R**
See §4.

### 5.5 Flags — **P**
- bit0 clamp (`0x42fbb0:40397`), bit1 archive (`0x42fe70` filter `&2`; set by arg 4 of `0x42f910`/`0x42f9e0` → `+0x18 = 2`), bit2 read-only (`0x42e570:39238` `&4`).
- **bit3 (`0x8`) never tested** ✓, but set on **6** cvars via `0x42fd70(...,0xc)`, not 2 (R6).
- **Missing from the table:** bit4 (`0x10`) = hidden from `help` (`0x42cb30`) and tab completion (`0x42db80`); bit5 (`0x20`) = dynamic convar marker required by `destroyvar` (`0x42d740`) and set by `createvar` (`0x42d5a0:37845 puVar4[6]=0x20`).
- `DAT_00527fc8` writers = **3** (`0x42db80`, `0x42ca30`, `0x42cdd0`), not 2.

### 5.6 Write funnel — **R**
`CON_SetVariableValue 0x42fbb0` and `CON_SetVariableString 0x42fc70` are *a* funnel, but **not the only**:
- `CON_ExecuteCommand 0x42e570` writes `puVar4[3]` (`+0xc`) for `on`/`off`/`tog`, direct parse, and `+%%var` arithmetic, applies clamp inline, then calls `puVar4[7]()` directly. It writes `puVar4[2]` (`+0x08`) directly for string cvars (free/alloc/copy, plus the empty→`"Default"` fallback).
- `sv_cameraLerp` callback `0x478310` writes `param_1+0xc`.
- `CON_AddVariable`/`CON_AddStringVariable` write default `+0xc`/`+0x08`.
So a port must implement the console write path separately, including clamp/callback ordering and the read-only gate.

### 5.7 `sv_cameraLerp` veto — **U**
`0x478310`: non-server → `"Not Available\n"`; if value ≠ 0 set `+0xc = 0`, else `0x3f800000`. No re-notify.

---

## 6. Config load order (Task 4)

### 6.1 Order — **U**
`FUN_004812e0 0x4812e0`:
`FUN_0043e090("-msg")` → `FUN_0043e230` → zone → `VP_InitSurfaceCache` → `FUN_0043fe30` → **`CON_Init`** → `FUN_0042b5a0` (MSG) → `FUN_0042c330` (`sendsound`) → memory prints → boot command/cvar registrations → **`FUN_00470c00` (RES_Init)** → **19 calls** (18 inits + font) → `Sys_Log("16:22:21 Sep 17 1997\n")` → banner → **`CON_StuffCmd("exec tnp.cfg",0)`** → **`FUN_00430270` (`userdef.cfg`)** → **`FUN_0042ca30` (`+cmd`)** → intro probe.

### 6.2 The count "19" — **P**
Calls between `FUN_00470c00` and the banner (19): `0x450e20, 0x4631f0, 0x401170, 0x477b60, 0x4174b0, 0x415570, 0x44d5d0, 0x483c10, **0x470090 (font)**, 0x43b880, 0x480300, 0x43da50, 0x47de60, 0x475fb0, 0x4754d0, 0x440ba0, 0x41bfb0, 0x4717c0, 0x481c80`. The font load is **7th of 19**, and eight inits follow it. So "19 subsystem `*_Init`, then font" is false; it is **18 inits + 1 font load, interleaved**.

### 6.3 "No separate config search path" — **R**
- `exec` → `CON_ExecCommand 0x42cdd0` → `PushScript(file, 0)` → `DISK_AllocLoad(..., param_3=0)`.
- `DISK_AllocLoad 0x433720`: when `param_3 == 0` it **copies the name and skips `VPK_LookupFile`**, then `fopen(local_80,"rb")`. Only `param_3 != 0` calls `VPK_LookupFile`.
- `userdef.cfg` probe `0x433520` is a raw `fopen(path,"rb")`.
- `SC_LoadStringTable 0x480890` and the `text\*.txt` loaders pass mode **1** (VPK).
**Conclusion:** config files (`tnp.cfg`, `userdef.cfg`) are **literal-path disk files**; they are *not* resolved through the VPK mount. A port that looks for them in `TNP.VPK` will fail.

### 6.4 `DAT_00527fc8` and config gating — **R**
`CON_ExecCommand 0x42cdd0` sets `DAT_00527fc8 = 1`, `CON_StuffCmd(line,0)`, `DAT_00527fc8 = 0` for **every reconstructed config line** (line `37278`). So config writes *are* subject to the user-read-only gate. The draft's §2.3 ("config `exec` leaves it 0") and §6.5 (only `+cmd` is gated) are both wrong.

### 6.5 `userdef.cfg` vs defaults — **U**, and `CON_WriteConfig` order/quoting — **P/R**
- `userdef.cfg` runs after `tnp.cfg` → overrides it; absent → `CON_InstallDefaultBinds 0x445150` (sole caller `0x430270`).
- `CON_WriteConfig 0x42fe70` write order is **binds → mouse → joy → pov → `vid_setmodebydesc` → archived cvars → hostname** (draft has cvars first, vid before cvars).
- Only `name` and `hostname` are **quoted**; all other string cvars are unquoted. Draft inverted.
- Bind lines with spaces are re-quoted by `_strchr(...,0x20)` logic (not in draft).

---

## 7. `SC_` / `PC_` / `KV_` separation (Task 5)

| question | verdict | evidence |
|---|---|---|
| `SC_` is a Quake-derived `script.c` | **R** | id-Software/Quake (657 files) and GPL Hexen II (736 files) contain **no `script.c`**. No public match for `"SC_ call before SC_Open()"`. |
| the four strings are verbatim Quake | **R** | same; plus mixed `Line`/`line` formatting. They may be Raven-internal (Heretic II/Vampire), not Quake. |
| four strings justify family-wide `V` | **R** | 3 of 4 are shared across 2–5 functions; only `SC_GetNumber`/`SC_GetFloat` self-name. |
| `SC_` is unrelated to `PC_` VM | **U** | no `SC_↔PC_` call edges; different clusters (`0x474bf0+` vs `0x455a40+`). |
| `SC_` separate from console splitter | **U** | `SC_GetToken` vs `CON_StuffCmd`; `exec` composes them. |
| **`;` is a comment in `SC_`, a separator in `CON_StuffCmd`** | **U** | `0x474e90` skips `;`→EOL; `0x42ed10` splits on `;`. Consequence: config lines cannot use `;` as a separator; `#` is not a comment; `//` in `tnp.cfg` is **not** a comment. |
| `SC_` tokenises `.vbm` text sections | **R/I** | no `.vbm` caller; `ParseVBMFile` is separate. |
| `KV_StringIdForKey` → `PC_Strings` id | **U** | `0x4972b0` → `FUN_00459d70` over `DAT_0052e5e4[0..DAT_0052e608]`; returns index. |
| scanner block = 13 fns | **P** | 13 in `0x474bf0–0x4753c0`, but 4 more SC_ helpers above (`0x4753d0`, `0x475420`, `0x475480`, `0x4754a0`) → **17**. |

---

## 8. Rulings on corrections and `0x42f020` (Task 6)

- **`vp_ambientlight` is a command, not a cvar — Uphold.** `0x483c10` registers it via `FUN_0042f810("vp_ambientlight",FUN_004852d0,1)`; `0x4852d0` prints `"vp_ambientlight = %d\n"`, `atoi`, clamps `0..0xff`, invalidates surfaces; `DAT_006b61d0` is a plain global. This **agrees** with `textures-audit.md` C6b.
- **`concmds` is a malloc tag, not a command — Uphold.** `0x4f0034 = "concmds"`, used as `MM_Malloc(2000,"concmds")` in `0x42f810`; the command string at `0x4f002c` is `"help"`.
- **`NET_DebugLog 0x447d60` is a one-byte `ret` — Uphold.** Bytes `c3 90 90 …`.
- **`0x42f020` — rule `CON_Printf`, not `Con_Printf`.** The function is the console print (`0x42f020` formats via `FUN_004af0c0` into a 512 B buffer and writes the 64-column ring; it does **not** call `CON_PrintRaw`). The console module is `Con_man.c`, and the binary's own self-naming strings spell the prefix **`CON_`** (`CON_Init:`, `CON_StuffCmd:`, `CON_ClampVariable:`, `CON_RunFrameCommands:`). `renderer.csv`'s `Con_Printf` has no console-module evidence — DEDUP class E only established "not a debug-gated print", not the prefix. **Recommend revisiting `DEDUP.md` Class E** and correcting `renderer.csv` to `CON_Printf`; both rows are `G`, so no verified name is lost. The note's own C3 ("`Con_Printf` is correct and live") is in tension with its own recommendation to normalise to `CON_Printf`; the C3 text should be rewritten to state one consistent ruling.

---

## 9. Regression check (Task 7)

| settled finding | console note status |
|---|---|
| frame loop `VP_Frame 0x480a10` | no contradiction; `CON_Animate/Draw/BlinkCursor` all have sole caller `0x480a10`. |
| lightmap ≠ texture/16, per-face `+0x3a/+0x3c` | not discussed; no contradiction. |
| texture scroll deterministic, not `qrand` | not discussed; no contradiction. |
| sprite tint `actor+0x2d`, slots 3/4/8/9 | not discussed; no contradiction. |
| `DAT_006b7e50` = `transtbl.lmp`; colormap `DAT_006b8460` | not discussed; no contradiction. |
| `0x43e510` = CRT `__ftol`; `0x4aed40` = CRT `rand` | note §10 correctly classes both as CRT and says they are removed from engine CSVs; **no** engine/math naming. **U** |
| `.TEX` mips raw after VPK decode | not discussed; no contradiction. |
| netcode Huffman MSB-first / LSB-packed; only ceiling fatal | not discussed; no contradiction. |
| entity `+0x08` class-keyed union gated by `0x8000` | not discussed; no contradiction. |
| `SEQ_Set*` polyobj guards log-only, no return | not discussed; no contradiction. |

**Result: no regressions.** The only near-miss is the note's use of `FUN_0043e510` in console code, which is correct (`__ftol`).

---

## 10. Closed open questions (Task 8)

1. **`verbose` is dead — closed, confirmed.** `DAT_006da3c0` is referenced only at its registration (`0x42c360`) and the string `"verbose"` (`0x4eff64`) is referenced only there. It is still listed by `help` (no bit4 set) but never consulted.
2. **Cvar flag bit 3 never tested — closed, confirmed**, but the flag table is incomplete: bit4 (`0x10`) and bit5 (`0x20`) exist and are tested; bit3 is set on **6** cvars (`0xc`), not 2.
3. **`CON_OrVariableValueBits`/`AndNot` aliasing — closed, refuted.** Both callers pass **command records**; `+0xc` is the **command flags** field. They OR/AND-NOT `2` (hidden). Not a float bitmask, no aliasing bug. Rename.
4. **Four zero-caller functions pointer-reachable — closed, refuted.** `0x4753c0`, `0x4750f0`, `0x42fd80`, `0x42fda0` have 0 callers and **no 4-byte reference anywhere** in the image (whole-file scan). They are dead. Command handlers with 0 direct callers are *not* dead — their addresses appear once as the registration immediate (e.g., `0x42cb30`), which is why they are reachable.
5. **`FUN_00448100` — closed, recharacterised.** It is a **session/launch probe** (`FUN_00447120`, `"Joining a session\n"`, `CreateEventA(...,"ClientEvent")`), not an "intro-seen" flag; the boot uses it to skip the intro when joining.
6. **`con_texture` frame mapping — still open.** Not traced; the note's own caveat stands.
7. **`endingflics` magic word — still open.** Game content; not decoded.
8. **`LAN.CFG` — closed as unsupported.** No `LAN.CFG`/`lan.cfg` literal in `tnp.exe`; only `%s\userdef.cfg` and `exec tnp.cfg` exist. The file is in `TNP.VPK` but no code path references it by name in this build.
9. **`SC_` cluster completeness — closed, extended.** `0x4753d0`/`0x475420` are token-compare/check helpers; `0x475480` compares the current token to a string; `0x4754a0` is `SC_ScriptError` (the shared `"Script error, \"%s\" line %d: %s"` emitter). The family is **17** functions, not 13.

---

## 11. Requested corrections, ranked by port impact

1. **[Critical] Deferred-command set is 25, not 7.** A port that defers only the boot seven will execute `map`/`WARPTO`/`quicksave`/`vp_fov`/`snd_play`/… inside the renderer, causing reentrancy and state corruption. Full list in §5.3.
2. **[Critical] There is no single cvar write funnel.** The console path (`CON_ExecuteCommand`) writes `+0x0c`/`+0x08` directly, applies clamp inline, and calls the callback itself. A port that routes console writes through `CON_SetVariableValue` only will miss `on/off/tog`, `+`/`+%%var` arithmetic, the empty-string `"Default"` fallback, and the read-only gate ordering.
3. **[Critical] `DAT_00527fc8` has three writers (Enter, `+cmd`, and `exec`).** Config lines are re-stuffed with the flag set, so config writes are user-read-only-gated. The draft's §2.3/§6.5 say the opposite.
4. **[Critical] Config files are literal-path disk files, not VPK resources.** `exec` uses `DISK_AllocLoad(...,0)` (skips `VPK_LookupFile`, `fopen`s the literal name); `userdef.cfg` is probed with raw `fopen`. A VPK-only port cannot load `tnp.cfg`/`userdef.cfg`.
5. **[High] Variable substitution is `%%name`, not `$name`; relative ops are `+%%name` / `+%%name-`.** Disassembly `0x42e6e8/0x42e6ed` compares `0x25`.
6. **[High] Cvar flag table is incomplete.** Add bit4 `0x10` (hidden from `help` and completion) and bit5 `0x20` (dynamic convar for `destroyvar`); bit3 is set on 6 cvars, not 2.
7. **[High] `0x42fd90`/`0x42fda0` are command-flag OR/AND-NOT, not cvar-value bit ops.** Rename; do not model as float bitmasks.
8. **[High] `CON_WriteConfig` quoting is inverted.** `name` and `hostname` are the **quoted** strings; all other string cvars are unquoted. Write order is binds → mouse/joy/pov → vid → cvars → hostname.
9. **[Medium] `;` / `#` / `//` comment semantics.** `SC_` treats only `;` as a comment; `#` is a token char; `//` in `tnp.cfg` is not a comment. `exec` configs cannot use `;` as a separator; only `CON_StuffCmd` strings from C do.
10. **[Medium] `V` rate.** Demote 53 rows; true `V` = 10 (floor 2). Update `console.csv` and `DEDUP.md` counts.
11. **[Medium] `0x42f020` naming.** Use `CON_Printf`; revisit `DEDUP.md` Class E and `renderer.csv`; the note's C3 is internally inconsistent on which prefix is correct.
12. **[Medium] `CON_Printf` does not call `CON_PrintRaw`** — it duplicates the ring-write loop. Do not express one in terms of the other in a port.
13. **[Medium] `con_texture` default is 1.0, not 1.5; `con_toplines` effective initial value is 0**, not 4 (CON_Init zeroes `DAT_006da30c` after registering 4.0).
14. **[Medium] `teamcolor` colour constant is 248.0, not 250.0**; audio/video callback count is 10, not 12.
15. **[Low] Numeric counts.** 18 inits + 1 font (not 19); console block 59 code entries / 58 console + 1 dumper (not 58/52/68); scanner family 17 (not 13); cvar registrations ≈167 (not 160); `SC_` buffer roles swapped.
16. **[Low] `CON_DestroyVariable` sole caller is `PC_LoadObject`, not `destroyvar`.**
17. **[Low] Dead functions:** `CON_Close`, `CON_OpenInGame`, `CON_CancelTextEntry`, `CON_DispatchTextCallback` (plus the four already listed) have no caller and no static pointer; not function-pointer-reachable.
18. **[Low] `LAN.CFG` claim unsupported** — no reference in `tnp.exe`.
19. **[Low] `FUN_00448100` is a session-join probe**, not an intro predicate.
20. **[Low] `CON_ExecCommandLineCommands` splices only the next single argument** after `+cmd`, not "the following arguments" plural.

---

### Bottom line

The note is a good behavioural map but its verification claim is not defensible: **63 `V` → 10 `V`**, and the parts a port actually depends on (deferred set, write funnel, config search path, flag table, `%%` substitution, quoting) contain six material errors. The most damaging are the 7-of-25 deferred-command list and the "single write funnel" claim.
