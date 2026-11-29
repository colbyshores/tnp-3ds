# Module map — tnp.exe (Vampire engine module inventory)

**Target:** canonical retail `tnp.exe` (`1b67aba5…af92b`). **Date:** 2026-11-29.
**Method:** `retrokit modules --rules notes/rules.tsv` over `decomp/tnp_decompiled.c` + `strings.txt`; source-file set cross-checked against the raw binary and Ghidra's `SourceFileManager`.

## 0. Critical finding: there are NO COFF line-number records

The PE header sets `IMAGE_FILE_LINE_NUMS` (Characteristics `0x10A`), **but the COFF symbol table is empty**: `PointerToSymbolTable = 0x0`, `NumberOfSymbols = 0` (pefile). COFF file-records and line records live in the symbol table, so there is nothing to import — Ghidra's `SourceFileManager.getAllSourceFiles()` returns **0**. The debug directory entries (types 2/3/4) all have `AddressOfRawData = 0` and the CODEVIEW record carries no usable line data.

**Confidence: confirmed** (pefile header read + Ghidra SourceFileManager = 0).

Consequence: the "line-number debug records" the brief anticipated are **not** COFF records. The only source-file + line information actually present is **assert/error/log string pairs embedded in code**, e.g.:
- `FUN_00439c00("cl_event.c", 0x244, …)` — assert helper `(file, line, …)`
- `FUN_0047f190("DR_PtrFromAnimIndex:  anim == NULL from %s(%i)\n", "dr_draw.c", 0xda6)`

`retrokit modules` is built exactly for this (assert-path strings), so the module map below is the best achievable attribution and is **sparse by nature**: only functions that call an assert/error helper with a file literal get a *direct* module; the rest inherit only when bracketed by two same-module neighbours.

## 1. Full set of source file names present in the binary

From `strings -a tnp.exe | grep -oE '[A-Za-z0-9_./\\-]+\.(c|cpp|h)'` (raw binary, authoritative):

| Source file | Kind | Notes |
|---|---|---|
| `Vampire.c` | engine | engine init/shutdown |
| `Vp_main.c` | engine | Vampire main loop |
| `Vp_rend.c` | engine | Vampire renderer |
| `dr_draw.c` | engine | draw / animation (`DR_` prefix) |
| `mnu_man.c` | engine | menu manager |
| `ovl_man.c` | engine | overlay manager |
| `seq_man.c` | engine | sequence / cutscene state machine |
| `Con_man.c` | engine | console manager (`CON_`) |
| `cl_event.c` | engine | client events |
| `cl_stat.c` | engine | client stats / status |
| `Res_man.c` | engine | resource manager (`RES_MAN` tag) |
| `tnp.c` | game | title-specific module |
| `s\userdef.c` | tool | path fragment — RT/rtsource `userdef.c` (pcode user functions) |
| `j.h` | header | fragment (low value) |

11 engine `.c` files + `tnp.c` + `userdef.c`. **Confidence: confirmed** (raw string scan).

## 2. Module inventory (retrokit modules, 3981-function state)

`retrokit modules` mapped **80 / 3981** functions (23 direct + 57 inherited); 3901 unknown (CRT/STL + engine functions with no assert). Code ranges below are the linker-contiguous region each module occupies.

| source file | direct / inherited fns | code range | source lines seen | notable functions (addr) |
|---|---|---|---|---|
| `cl_stat.c` | 6 / 27 | `0x41ce50..0x420480` | 936–2785 | client status/stat block |
| `dr_draw.c` | 5 / 9 | `0x438ca0..0x439ac0` | 3494–4022 | `DR_PtrFromAnimIndex` (0x438ca0/0x438d20/0x439c00), `DR_DrawFont` |
| `mnu_man.c` | 2 / 2 | `0x4423a0..0x442cb0` | 2162–2422 | menu manager block |
| `ovl_man.c` | 3 / 19 | `0x44cba0..0x44d540` | 57–704 | overlay manager; `P_SpawnPlayer` (0x44d790) adjacent |
| `cl_event.c` | 1 / 0 | `0x415e00` | 580 | client event handler |
| `Con_man.c` | 1 / 0 | `0x42f320` | 2110–2183 | console; `CON_*` cluster nearby (0x42c360–0x4302e0) |
| `seq_man.c` | 1 / 0 | `0x475850` | 177 | `SEQ_SetState`/`SEQ_SetNextState`/`SEQ_SetStateAtEquivFrame`/`SEQ_PlaySounds` (0x475910–0x475b60) |
| `Vampire.c` | 2 / 0 | `0x4809ea..0x480a10` | 185 | engine init |
| `Vp_main.c` | 1 / 0 | `0x487050` | 2262–2292 | main-loop block |
| `Vp_rend.c` | 1 / 0 | `0x493560` | 3774 | renderer; `ParseVBMFile` (0x493f00) adjacent |

**Confidence:** direct rows = confirmed (assert string in body); inherited rows = probable (linker contiguity).

## 3. Subsystem inventory from embedded function-name strings (higher coverage than asserts)

The binary embeds **~129** `Name:` log/assert strings that name engine routines. These localise subsystems far beyond the 11 assert files and drive the name seeds in `names_seeds.csv`. Grouped by prefix:

| prefix / group | subsystem | example functions (addr) |
|---|---|---|
| `CAM_` | camera | `CAM_Init` 0x414e90 |
| `CD_` | CD-audio | `CD_Init` 0x4a19a0, `CD_Play` 0x4a1ef0 |
| `CON_` | console | `CON_Init` 0x42c360, `CON_StuffCmd` 0x42ed10, `CON_ClampVariable` 0x42fdb0, `CON_RunFrameCommands` 0x4302e0 |
| `DISK_` | file/disk load | `DISK_Load` 0x433660, `DISK_AllocLoad` 0x433720 |
| `DR_` | draw/animation | `DR_PtrFromAnimIndex`, `DR_DrawFont` |
| `DS_` | DirectSound | `DS_Play` 0x4a5af0, `DS_LoadSound` |
| `KV_` | key-value parse | `KV_FindKey` 0x4971a0, `KV_FloatForKey` 0x497230, `KV_StringIdForKey` |
| `MM_` | zone memory manager | `MM_Reserve` 0x440010, `MM_Free` 0x440080, `MM_MallocFromZone` 0x440140, `MM_TagMallocFromZone` 0x4401b0, `MM_Shrink` 0x4404b0, `MM_DumpHeap` 0x440620, `MM_ChangeTag` 0x440b50, `MM_CheckHeap` |
| `MSG_R*/W*` | network msg (de)serialise | `MSG_RA` 0x42bc00, `MSG_RB` 0x42bee0, `MSG_RF` 0x42be10, `MSG_RL` 0x42bdc0, `MSG_WA` 0x42b6e0, `MSG_WS` 0x42b830, `MSG_WF` 0x42b8b0, `MSG_WL` 0x42b870, `MSG_WSTR` 0x42b8f0, `MSG_WBUF` 0x42b970, `MSG_RC/RS/WC` (multi) |
| `PC_` | pcode compiler | `PC_Parse` 0x455a40 |
| `P_` | player | `P_SpawnPlayer` 0x44d790, `P_RemovePlayer` |
| `SEQ_` | sequence state machine | `SEQ_SetState` 0x475910, `SEQ_SetNextState` 0x4759a0, `SEQ_SetStateAtEquivFrame` 0x475a30, `SEQ_PlaySounds` 0x475b60 |
| `SND_` | sound registry | `SND_Register` 0x476aa0 |
| `SC_` | script compiler | `SC_GetNumber`, `SC_GetFloat` |
| `VP_` | Vampire core | `VP_RenderActor` 0x4907a0, `SetupRenderSprite` 0x4909f0, `VP_PolyChangeTexture` 0x486570, `VP_InsertSpan` 0x499430, `VP_InitSurfaceCache` 0x4a0570, `VP_GetPolyFromActor`, `VP_DimmerGet/SetIntensity` |
| (no prefix) | geometry / BSP / render | `ParseVBMFile` 0x493f00 (11 KB map loader), `BuildFaceCellGrid` 0x496cd0, `InitializePolyobjData` 0x498200, `InitializeServerPolyobjData` 0x498e00, `InitClampTextures` 0x4862e0, `MungeTexture` 0x4a05e0, `SendCollisionMessages` 0x45e790, `SpawnParticleThinker`, `FinishFaces`, `AllocActorPoolFace` |

**Confidence:** each name = confirmed to appear as a log/assert string; the function↔name binding is confirmed when the string is unique to one function (see `names_seeds.csv`, V rows), probable when shared across a module's helpers (MSG_*, RES_MAN, MM_CheckHeap).

## 4. Caveats
- The map is **assert-limited**: 3901 functions (mostly CRT/STL + engine helpers without asserts) carry no source attribution. Raising coverage needs per-function decompilation (later work), not more strings.
- `ParseVBMFile` (0x493f00) is a single 11 172-byte function — the whole VBM/map parser inlined; it is the level-loading entry point and the top decompile target.
