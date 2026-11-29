# Sibling-build analysis — TNP demo `tnp.exe` vs retail

**Date:** 2026-11-29
**Analyst:** sibling-build agent (PROJECT-SPEC §1.3 sibling-build rule, §1.5 workflow, §0.4 evidence standard)
**Targets:**

| build | path | sha256 | size |
|---|---|---|--:|
| retail (canonical) | `research/bin/tnp_z_extract/tnp.exe` | `1b67aba5…af92b` | 1,310,208 |
| demo (sibling) | `research/bin/tnp_demo_extract/tnp.exe` | `c8f95768…21014d` | 1,196,032 |

Both hashes re-verified with `sha256sum` before analysis. Demo extracted from `research/artifacts/TNP_DEMO_I.ISO`; `DEMO-README.txt` = "Windows 95 Version 1.0 July 21, 1997", Red Orb / Raven, IPX-only multiplayer, one territory, Kill At Will frag-fest, no quicksave/quickload.

**Workspaces (separate per §1.3/§1.5):**
- demo → `~/tools/ws/tnp_demo_analysis` (this agent, fresh `retrokit analyze`).
- retail → `~/tools/ws/tnp_retail_scratch` (this agent, fresh `retrokit analyze`).

> **Method note (important).** The pre-existing retail workspace `~/tools/ws/tnp_analysis` was **not** used for the function-count delta: its `decomp/functions.csv` (1182 rows) is stale — it predates the workspace-triage agent's later `entries` passes and disagrees with that workspace's own `memory_blocks.txt` (.text = 3912). To get an apples-to-apples count I re-ran a clean `retrokit analyze` of the retail binary into a **separate** scratch workspace (retail ws left read-only). The fresh retail `strings.txt` is byte-identical to the existing ws `strings.txt` (verified by `diff`), so the string/import/fixup deltas below are valid against either. A clean `retrokit analyze` yields **3720** retail functions — matching PROJECT-SPEC §Status "3720 functions" — confirming the fresh scratch is the correct comparable artifact.

All claims below are `confirmed` against the two binaries unless marked otherwise.

---

## 1. PE header comparison

Measured with `pefile` (read-only) on both binaries.

| Field | retail | demo | note |
|---|---|---|---|
| size | 1,310,208 | 1,196,032 | demo −114,176 B |
| Machine | 0x14C i386 | 0x14C i386 | same |
| Magic / subsystem | PE32 / 2 GUI | PE32 / 2 GUI | same |
| Image base | 0x00400000 | 0x00400000 | same |
| **Entry point RVA** | **0x000B0920** (VA 0x4B0920) | **0x0009AD70** (VA 0x49AD70) | shifts; retail `main()`=0x4B0920 (recomp-confirmed) |
| SizeOfImage | 0x300000 | 0x225000 | demo image −0xDB000 |
| Linker version | 5.0 | 5.0 | same toolchain (VC5.0, no Rich header) |
| **TimeDateStamp** | 0x34298982 = **1997-09-24 21:43:30 UTC** | 0x33D27F2C = **1997-07-20 21:12:12 UTC** | **demo is ~2 months older** (matches README "July 21 1997"); retail = release build |
| Characteristics | 0x10A (EXEC\|LINE\|DEBUG) | 0x10A | same; both keep line/FPO debug, COFF syms stripped |
| DllCharacteristics | 0x0 | 0x0 | no ASLR/DEP, no packer |
| BaseOfCode / BaseOfData | 0x1000 / 0xE4000 | 0x1000 / 0xCD000 | |
| Debug dir | 3 (COFF/CODEVIEW/FPO), no PDB path | 3, no PDB path | retail PDB `G:\tnp\outrage\ORelease\tnp.pdb`; demo build tree `C:\source\outrage\` |
| Base relocs | 268 blocks | 240 blocks | |

Sections (VA incl. image base):

| | retail VA / VSize | demo VA / VSize |
|---|---|---|
| .text | 0x401000 / 0xE2862 (927,842) | 0x401000 / 0xCBF62 (835,426) |
| .rdata | 0x4E4000 / 0x6E68 | 0x4CD000 / 0x6938 |
| .data | 0x4EB000 / 0x1FF90C | 0x4D4000 / 0x13DA4C |
| .idata | 0x6EB000 / 0x150C | 0x612000 / 0x11AA |
| .rsrc | 0x6ED000 / 0x734 | 0x614000 / 0x738 |
| .reloc | 0x6EE000 / 0x11CB6 | 0x615000 / 0xFB0C |

**Takeaway:** same compiler/linker (MSVC 5.0), same layout, but the demo is an **earlier build** (July vs September 1997) with a smaller `.text` (−92 KB) and much smaller `.data` (−0xC1EC0 B ≈ −794 KB of static data). The timestamp gap means some "retail-only" content is feature work landed in the final two months, not only deliberate demo cuts — the README's explicit cut list is used to separate the two below.

---

## 2. Function count and code-size delta

From the two fresh `functions.csv` (identical retrokit 0.2.1 pipeline, `entry_passes=3`):

| metric | retail | demo | delta (retail − demo) |
|---|--:|--:|--:|
| functions (`functions.csv`) | 3720 | 3489 | **+231** |
| functions (Ghidra `.text`, `memory_blocks.txt`) | 3720 | 3489 | +231 |
| total function body bytes | 817,299 | 731,473 | **+85,826 B** |

Retail carries ~231 more functions and ~86 KB more code than the demo. The retail-only functions are localized to the subsystems named by the retail-only strings (§3) and imports (§5): networking/lobby, online services, extra game modes, save/load, CD/movie handling.

---

## 3. Retail-only strings (present in retail, absent in demo)

Set difference over `strings.txt` string columns: **458 retail-only** unique strings, 158 demo-only. Grouped by apparent subsystem (heuristic classifier; counts from `/tmp/kilo/strdelta.out`).

> **Two caveats before reading these as "features":**
> 1. **Path-prefix artifact, not a feature.** Retail stores engine source names bare (`Vp_main.c`, `Vampire.c`, `Con_man.c`, `dr_draw.c`, `cl_event.c`, `cl_stat.c`, `seq_man.c`, `mnu_man.c`); the demo stores the **same** files as full paths (`C:\source\outrage\Vp_main.c`, …). These pairs are the *same* module, not retail-only features — the retail release build stripped the `C:\source\outrage\` prefix.
> 2. **Cosmetic edits.** Some diffs are wording/spacing/case only: retail `Red Orb Zone` vs demo `Redorb Zone`; retail `Modem` vs demo `modem`; retail `Play on Red Orb Zone` vs demo `Play on Redorb Zone`. Not new features.

### 3.1 Multiplayer / networking (61) — the dominant retail-only group
Corroborates the README ("retail will support direct connect, modem-to-modem, TCP/IP, Red Orb Zone and Mplayer"; demo is IPX-only):
- **Protocols:** `TCP`, `Modem`, `Direct Connect`, `Current protocol is unavailable`, `ERROR: couldn't read/write protocol`, `%s/%d/protocol`.
- **Online services:** `Red Orb Zone`, `RedOrbZn`, `ROZ Shared Data`, `Play on Red Orb Zone`, `Play on Mplayer`, `Play over MPath`, `mplaynow.exe`, `Unable to start Red Orb Zone`, `control returned from ROZ client`, registry keys `SOFTWARE\Red Orb Entertainment\Red Orb Zone\…` and `SOFTWARE\Microsoft\DirectPlay\Applications\Take No Prisoners`.
- **Game modes (README: Assassin/Stockpile/Arsenal/Capture the Crystal/Coop):** `COOP`, `NOCOOP`, `netgame_NoAllowCoop`, `scoreArsenalPoints`, `scoreArsenalMegaPoints`, `rule_crystal_respawn`, `getTeamScore`.
- **Session/host/join:** `Hosting a session`, `Joining a session`, `CREATESESSION`, `JOINSESSION`, `User initiated a HOST GAME`/`JOIN GAME`, `Max players already in game (%d/%d)`, `Player limit reached`, `Kicking %s : %s`, `Disallowing rejoin`, `edict_disconnect`, `client rejected - …`.
- **Dedicated server:** `Dedicated Server Running`, `Unable to start server`, `Unable to start client`.
- **Player/scoring API:** `countPlayers`, `findPlayers`, `findNearestVisiblePlayer`, `getPlayerScore`, `getPlayersScores`, `setPlayerScore`, `getRandomPlayer`, `testPlayerFlags`, `netgame_isMultiplayer`, `netgame_maxPlayers`.

### 3.2 Console / cvars (32)
`Con_man.c`, `cl_event.c`, `cl_stat.c`, `dr_draw.c` (source names — see caveat 1); client-prediction/camera cvars `cl_DeadReckonMax`, `cl_DeadReckonMaxTime`, `cl_SmoothCorrectionMax`, `cl_TimeStampVel`, `cl_clientphysics`, `cl_ClientSideCamera`, `cl_DegenerateCamera`, `cl_RemoteCameraTarget`, `cl_ShortCurcuit`; server cvars `sv_activepulse`, `sv_allowremote`, `netgame_canCheat`, `rule_never_discard`; D3D/video `d3d_blit2d`, `d3d_blit2dauto`, `vid_setmodebydesc`; console cmds `con_toggle`, `con_off`, `conbox`, `binddef`, `joypovbind`, `-sysconsole`, `exec tnp.cfg`.

### 3.3 Menu / UI (5)
`'Quicksave' Not Found`, `Game 'Quicksave' Saved`, `Couldn't load game info`, `queuecommand startmenu`, `usage: vid_setmodebydesc …`. **Quick Save/Load is explicitly absent from the demo** (README) — confirmed here.

### 3.4 Engine / asset (24)
Flic/cutscene playback `playFlicSequence`, `endingflics`, `invalid flic sequence`, `SEQ_PlaySounds`, `SEQ_SetStateAtEquivFrame`; sprite precache `sfdPrecache`; AI line-of-sight `clearLineOfSightNoActors`, `clearLineOfSightNoActorsNoPolys`, `findActorsInCone`, `countActorsInRangenoOwner`, `findVisibleNoActorActorsInRange`, `alignActorSpriteToFloor`; `No pcode object file loaded.`; source names `Vampire.c`, `Vp_rend.c`.

### 3.5 Paths / assets (20)
`ADVAPI32.dll`, `WSOCK32.dll` (the retail-only DLLs — see §5); `maps.vpk`, `maps\company.vbm` (the COMPANY territory, one of the 20 retail territories — demo ships only `demo.vbm`/`dm1.vbm`); `avis\raven.avi`, `default.avi`, `queueflic AVIS\redorb` (intro/ending movies); `lobby.ini`, `mplaynow.exe`; `tables\grblood.tbl`.

### 3.6 Other (316)
Largely debug/dump format strings compiled into retail but stripped from the demo: actor-dump formats (`FLAGS = %x`, `AF_*` flag-name table, `POS-0: <%.2f…>`, `movefunc = …`), `Dedicated Server Running`, `TNPClass`, `Take No Prisoners Application`, CD checks (`You must insert the Take No Prisoners CD to play.`, `The movies were not found…`), territory/faction names (`Brotherhood`, `Punks`, `company`, `Hard Cases`), build stamp `16:22:21 Sep 17 1997`, debug cheats (`goldblum`, `crashGame1..3`). A subset are genuine retail features (dedicated server, CD copy-protection, extra territories); the rest are debug verbosity differences.

---

## 4. Demo-only strings (158)

Grouped: OTHER 111, ENGINE/ASSET 15, MULTIPLAYER/NET 14, PATH/ASSET 9, CONSOLE/CVAR 9.

- **Demo branding / build markers:** `Take No Prisoners Demo`, `Take No Prisoners Demo (Paused)`, `===== Take No Prisoners Demo =====`, `tnpdemo`, `Do NOT distribute!`, `Beta test`, `PrivateBuild`, `SpecialBuild`, `0.9`, build stamp `16:11:15 Jul 20 1997` (matches the PE timestamp).
- **Demo nag / teaser text** (the "buy the full game" messages wired to dead exits): `Bet you wanna go to another level, huh? Well, you'll just have to get the full version`, `this exit goes nowhere. Get the full version`, `what new levels and bizarre enemies and awesome weapons are waiting at the other end of this exit`, `Welcome to: … a lethal dose of excitement`.
- **Full source paths** (caveat 1 counterpart): `C:\source\outrage\Vp_main.c`, `…\Vp_rend.c`, `…\mnu_man.c`, `…\ovl_man.c`, `…\seq_man.c`, `…\Con_man.c`, `…\cl_event.c`, `…\cl_stat.c`, `…\dr_draw.c`, `MM_CT at C:\source\outrage\Res_man.c:%i`.
- **Demo debug cvars:** `net_debug`, `net_noack`, `net_nosend`, `net_temp`, `latency`, `zbuffer`, `keyrepeat`, `bigcheater`, `sv_reconcile`, `user1..user5`, `fly`; render debug `colorrendersnapshot`, `ColorRenderSnapshot2`, `?vp_rendertorches`.
- **Joystick default binds:** `joy1 +attack`, `joy2 +jump`, `joy3 nextweapon`, `joy4 nextitem`.
- **Multiplayer mode names present as literal menu strings in the demo** (`KILL AT WILL`, `ARSENAL`, `STOCKPILE`, `CAPTURE THE CRYSTAL`) — the demo ships the mode names (grayed out per README) while retail references them via scoring/rule functions instead. Not a demo-only feature.

---

## 5. Import-table delta

From `imports.txt` (name-level), retail **12 DLLs / 203 names**, demo **10 DLLs / 164 names**.

**Retail-only DLLs (absent from demo entirely):**
- **`WSOCK32.DLL`** — 13 ordinals (Winsock socket API). → **TCP/IP networking is retail-only**; demo is IPX-only (README).
- **`ADVAPI32.DLL`** — `RegOpenKeyExA`, `RegQueryValueExA`, `RegCloseKey`. → registry reads, used for Red Orb Zone / Mplayer config and settings persistence.

**Retail-only APIs in shared DLLs:**
- `KERNEL32` (+16): `CreateProcessA`, `WinExec`, `GetExitCodeProcess` (launch + monitor child processes — the ROZ/Mplayer client, `mplaynow.exe`); `OpenFileMappingA`/`MapViewOfFile`/`UnmapViewOfFile` (shared memory — "ROZ Shared Data"); `GetPrivateProfileStringA` (INI — `lobby.ini`); `GetLogicalDriveStringsA`/`GetDriveTypeA`/`GetVolumeInformationA` (drive/CD enumeration → CD copy-protection); `MoveFileA` (save-game file ops → quicksave); `GetCurrentDirectoryA`/`SetCurrentDirectoryA`/`GetFullPathNameA`; `GetLocalTime`/`GetSystemTime`.
- `USER32` (+8): `FindWindowA`, `SendMessageA`, `PostMessageA`, `ReplyMessage`, `SetForegroundWindow`, `SetTimer`, `KillTimer`, `WaitForInputIdle` (inter-process messaging + waiting on launched processes — the online-service integration). Demo-only: `UpdateWindow`.

**No demo-only DLLs.** The import delta independently confirms the string evidence: the retail-only surface is (a) Winsock/TCP-IP, (b) an external-process + shared-memory + registry online-services subsystem (Red Orb Zone / Mplayer), (c) CD/drive checks, (d) save-game file moves.

---

## 6. Retail-only functions (by string reference, not address)

Addresses shift between builds, so retail-only functions are identified by **referencing a string that exists only in retail** (parsed from the decompiled bodies), then characterized by call-graph degree. **166 retail functions reference ≥1 retail-only string.** Largest / most significant (size, callers/callees, naming string):

| retail fn | size | c/e | naming string → subsystem |
|---|--:|--:|---|
| FUN_0041dad0 | 3831 | 1/10 | `netgame_isMultiplayer` — multiplayer game-state |
| FUN_00441220 | 3460 | 1/18 | `Key already in use. Still wish to proceed? (y/n)` — key-bind UI |
| FUN_00419f80 | 3295 | 1/51 | `CL: %d bytes left in buffer with message type of %d` — client net message pump |
| FUN_0047c510 | 2366 | 1/46 | `client rejected -Player limit reached` — server join/limit |
| FUN_00483c10 | 2156 | 1/18 | `tables\grblood.tbl` — retail-only asset loader path |
| FUN_00474090 | 2675 | 0/31 | `ERROR: couldn't read info.` — protocol/session info read |
| FUN_004730a0 | 1479 | 5/22 | `ERROR: couldn't write protocol` — protocol write |
| FUN_0045b340 | 1533 | 1/3 | `scoreArsenalMegaPoints` — Arsenal game mode |
| FUN_0042c360 | 1604 | 1/8 | `endingflics` — ending cutscene/flic playback |
| FUN_0047f7a0 | 1589 | 1/35 | `Could not initialize sound system…` — sound init dialog |
| FUN_004174b0 | 1005 | 1/13 | `cl_SmoothCorrectionMax` — client prediction |
| FUN_00449870 | 1159 | 1/20 | `INFO: message from invalid player, sending disconnect` — server |
| FUN_00450e20 | 3784 | 1/11 | `findVisibleNoActorActorsInRange` — AI sight test |

Symmetrically, **88 demo functions reference a demo-only string** — dominated by the demo nag/teaser text (FUN_0041c570 `level, huh? Well, you'll just…`), demo branding (FUN_0046d6f0 `Take No Prisoners Demo`), demo debug render cmds (FUN_004711c0 `colorrendersnapshot2`), and the full-path assert strings. These are demo-only artifacts, not engine features.

*(A handful of entries in the raw 166/88 lists are decompiler string-literal parsing artifacts — multi-line char-array fragments — not real feature strings; the table above is the manually verified subset.)*

---

## 7. Cross-build anchoring — method and match rate (§1.3 validation)

Per §1.3, cross-build symbol matching is a **hypothesis until validated**. Two independent address-independent methods were run over the two fresh decompilations (`/tmp/kilo/anchor.py`, `anchor2.py`):

**Method A — string-xref signature (primary).** For each function, the set of string literals referenced in its decompiled body is an address-independent fingerprint. Two functions match iff their string sets are equal and each set is unique within its build.
- 376 retail functions have a unique non-empty string-set; **224** of those map to exactly one demo function → **coverage 224/376 = 59.6%**.
- Of the 224 matched pairs, **208 (92.9%)** agree on function size within ±15%, and **162 (72.3%)** agree on size **and** exact caller/callee degree. → **precision ≈ 93%** when a match is found.
- Coverage < 100% is expected and partly *correct*: unmatched retail string-sets are the retail-only features (no demo counterpart exists) plus functions that mix shared and retail-only strings (exact-set equality fails).

**Method B — structural hash (secondary).** SHA-256 of the decompiled body with hex addresses, `FUN_`/`DAT_` names and numeric immediates normalized away. Exact-hash match rate **1030/2404 = 42.8%** of uniquely-hashed retail functions. Lower than A because the July demo and September retail builds differ in codegen (inlining/peephole), so identical source does not always yield identical normalized bytes. Useful as a corroboration signal, not a primary matcher.

**Hand-picked shared anchors (10 functions that exist in both builds), matched by string-xref and verified by size + call-degree:**

| retail | demo | size R/D | c/e R | c/e D | anchor string |
|---|---|---|---|---|---|
| FUN_00401640 | FUN_00401650 | 343/326 | 0/5 | 0/5 | `usage: %s actorNum x y z` |
| FUN_004017a0 | FUN_004017a0 | 370/349 | 0/5 | 0/5 | `you are %d / usage: %s x y z` |
| FUN_004069a0 | FUN_00406720 | 156/156 | 0/2 | 0/2 | `Palette ` |
| FUN_0040d080 | FUN_0040cc00 | 797/797 | 2/12 | 2/12 | `display` (D3D enum) |
| FUN_0040d600 | FUN_0040d180 | 1439/1439 | 5/0 | 5/0 | `Access to this surface is being refused…` (DDraw) |
| FUN_00414e90 | FUN_00414950 | 190/171 | 1/5 | 1/5 | `CAM_Init: Unable to spawn camera actor` |
| FUN_00414f50 | FUN_00414a00 | 153/152 | 2/2 | 2/2 | `P_RemovePlayer: bad index` |
| FUN_004156a0 | FUN_00414ed0 | 52/52 | 0/3 | 0/3 | `Usage: QueuePic <duration> <name>` |
| FUN_004156e0 | FUN_00414f10 | 42/42 | 0/2 | 0/2 | `Usage: QueueDemo <name>` |
| FUN_00415710 | FUN_00414f40 | 42/42 | 0/2 | 0/2 | `Usage: QueueFlic <name>` |

**Match rate: 10/10 hand-picked shared functions matched correctly (100%),** each with size within ±15% and identical call-degree. Across the whole corpus the same method yields 162 fully size+degree-agreeing shared anchors. Note the addresses shift as expected (e.g. retail `FUN_004156a0` ↔ demo `FUN_00414ed0`) — address equality is **not** used.

**Verdict (§1.3):** cross-build matching by **string-xref signature, verified by size + call-degree**, is reliable for functions that reference at least one shared string — high precision (~93% size agreement; 10/10 hand-picked). It is **not** a blanket symbol-transfer mechanism: it has ~60% coverage and must not be used to assume a retail symbol exists in the demo (or vice-versa) when no shared-string anchor is found. Structural-hash matching alone is too brittle (42.8%) across these two builds and should only corroborate, not drive, a match.

---

## 8. Confidence (§0.4)

| claim | confidence | basis |
|---|---|---|
| demo is an earlier build (1997-07-20) than retail (1997-09-24), same MSVC 5.0 toolchain | **confirmed** | PE TimeDateStamp + Linker version, both binaries |
| retail has +231 functions / +85.8 KB code vs demo | **confirmed** | fresh comparable `retrokit analyze` both binaries |
| retail-only DLLs = {WSOCK32, ADVAPI32}; +16 KERNEL32 / +8 USER32 APIs | **confirmed** | `imports.txt` name diff |
| retail-only features: TCP/IP, Red Orb Zone/Mplayer online, coop + Arsenal/Capture-the-Crystal modes, quicksave/quickload, dedicated server, CD check, extra territories/movies | **confirmed** (strings+imports) / **probable** (exact feature boundaries) | retail-only strings §3 + import delta §5 + README cut list; some strings are debug/path/cosmetic (caveats §3) |
| retail-only functions identified by retail-only string refs (166) | **probable** | string-xref from decompiled bodies; subset manually verified, some parser artifacts |
| cross-build match via string-xref + size/degree is reliable | **confirmed** for shared-string functions | 10/10 hand-picked, 162 corpus-wide size+degree agreements, 92.9% size precision |
| structural-hash alone is a reliable cross-build matcher | **contradicted** | only 42.8% exact match; codegen drift between builds |

## 9. Open questions
1. The +231 retail functions vs the README cut list: which are net-new engine code vs debug/assert strings pulled into `.text`? Resolve by mapping retail-only functions to source modules (`retrokit modules` with the bare source names) once retail symbols are named.
2. Retail `.data` is ~794 KB larger — likely more static tables (territories, weapon/enemy defs for the 22 enemies / 21 weapons the README says the demo only samples). Quantify by diffing `data_symbols.txt`.
3. Cosmetic string diffs (spacing/case) inflate the retail-only/demo-only counts; a normalized (case/whitespace-insensitive) diff would tighten the true feature delta.
4. The demo's full-path assert strings (`C:\source\outrage\…`) vs retail's bare names are a build-config difference worth recording so future module-mapping handles both.
