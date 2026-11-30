# Menu / overlay / HUD draft — independent adversarial audit

**Auditor:** independent verifier (refutation pass). **Date:** 2026-11-30.
**Draft under audit:** `research/notes/analysis/menu-ui.md` (573 lines); `research/notes/names/menu.csv` (52 rows, 6 V / 46 G).
**Ground truth:** `~/tools/ws/tnp_snapshot_v2/decomp/` (`tnp_decompiled.c`, `functions.csv`, `calls.txt`, `strings.txt`, `data_symbols.txt`), `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`, verified), `TNP.VPK` / `MAPS.VPK`, `research/artifacts/mtools.zip` (`MNUGEN.EXE`), `research/artifacts/TNP_DEMO_I.ISO`, `research/bin/tnp_demo_extract/tnp.exe`.
**Prior audits consulted:** `verification/renderer-audit.md` (§B x87, §C name demotions), `console-audit.md`, `resource-zone-audit.md`, `netcode-audit.md`, `audio-audit.md`, `map-geometry-audit.md`.
**Verdict key:** `U` upheld · `P` partially upheld / material caveat · `R` refuted.

**Method / limits.** No live-workspace or vault writes. Function bodies and addresses were read from the snapshot; the FPU bracket, the overlay list, and the menu-record bytes were re-checked independently with `objdump` and a small read-only PE/VPK parser (scratch under `/tmp/kilo`). Line numbers in the draft are relative to a comment header and are shifted by ~9 lines from the decompiled function header; I cite VAs and byte offsets instead. "Zero `.MNU`" was checked by *name* across all 2,192 extracted files, both VPK directories (2,169 + 23 entries), the loose `TC/` tree and the 1,301-file demo ISO; no `.mnu`/`.mtx` exists anywhere in the repository or shipped tree.

---

## 0. One-line result

The draft's two biggest structural results survive — **the 17 static `menu_t` records and the x87 "overlays are outside the 24-bit/chop bracket" answer are correct**, and the `.MNU` negative result plus the `sb_speed` ruling hold. But the *descriptive* layer is materially wrong in five places: the menu's **input capture is a near-total keyboard grab, not selective**; `OVL_Service` is a **speed-scaled/eased slide, not a 1-px step**; the two text helpers **`0x439ac0` and `0x43e4c0` have their roles swapped**; the "full menu tree" **omits Dedicated Server and misplaces Choose Protocol**; and the six-`V` claim is **false for `OVL_Create` and `OVL_DrawList`, which rest on the bare `ovl_man.c` module assert** — exactly the anchor class this project has demoted, including for `0x44d030` itself in `renderer-audit.md`.

**Claim tallies:** 45 `U` / 26 `P` / 8 `R` (79 checkable claims). **Name CSV:** 34 `U` / 13 `P` / 5 `R`; of the six `V`, **2 are earned, 2 partial, 2 not earned** (both not-earned rows rest on the bare `ovl_man.c` module string). Under the settled project bar the honest tally is **2 V / 50 G**.

---

## 1. Claim audit (headline + sub-claims)

| ID | Claim | Verdict | Decisive evidence |
|---|---|---|---|
| H1 | No menu data file; menu system compiled into 17 static records; no `.MNU` read | **P** | Structure is compiled in (`MNU_Init` `0x440ba0` → 17 × `MNU_InitMenu` `0x441100`), but **labels are an external data file**: `SC_LoadStringTables` `0x480300` opens `text\menu.txt` (8 tables). "No menu *structure* file" is right; "no menu data file" is not. |
| H2 | `mnu_man.c` and `ovl_man.c` are two modules with strict layering; menu never touches overlay list; 14 one-line setters | **U** | `DAT_0052b418` is touched by exactly 7 functions, all `0x44cc…0x44d5` (decompiled scan). Menu functions call the setters, never the list head. "14" is an imprecise count (13 distinct overlay callees from the menu range, plus `OVL_Create`). |
| H3 | x87 bracket is not opened/closed by overlay/menu code; overlay drawing runs outside it | **U** | `0x486a85 call 0x47e360`; `0x486aaf call 0x47e380`; single `ret 0x486ab9`; only BSP/entity/sprite/translucent/player-overlay between (objdump). `OVL_DrawList` is called from `VP_Frame` `0x480a10` after `R_RenderFrame` returns. |
| H4 | `console-config.md` wrong on `sb_speed`; `0x44d480` is an overlay field setter; `0x41cae0` applies it to nine **statbar** overlays; `sb_` = statbar | **U** | `0x41cae0` passes exactly the nine addresses `SB_Init` `0x41c1e0` created with `statbar\*.sfd`; `0x44d480` writes `+0x20/+0x24`; `0x41bfb0` registers `sb_speed` (default `100.0`, clamp `1.0…500.0`) and `0x41cae0` is its `CON_SetVariableCallback`. Ruling upheld and now mechanistically stronger (§7). |
| H5 | Menus capture input ahead of the player handler but behind the console, via a first-consumer-wins chain | **P** | Call order correct (below). But the console **explicitly returns 0 when a menu is up** (`0x42dc30` → `0x42e213 xor al,al`), and the menu consumes **every key except `0x7e` (`~`)**. "Behind the console" is true only lexically; functionally the console yields. |

### §1 module split, clustering, and failure mode

| ID | Claim | Verdict | Evidence |
|---|---|---|---|
| C1 | Exactly five `__FILE__` anchors: `0x4423a0`, `0x442cb0` (`mnu_man.c`), `0x44cba0`, `0x44d030`, `0x44d540` (`ovl_man.c`) | **U** | `strings.txt`: `mnu_man.c` @ `0x513b38`, `ovl_man.c` @ `0x5150ac`; grep of `tnp_decompiled.c` shows those five functions only. |
| C2 | The 2-of-4-axis clustering is used, with examples for each axis | **P** | Method is described honestly, but it produced a demonstrably wrong menu boundary (C4) and missed `+0x20/+0x24` consumers inside the overlay cluster (C71). A heuristic, as the draft says. |
| C3 | Overlay cluster `0x44cba0–0x44d540` is "21 functions" | **P** | `functions.csv` has **22** functions in the inclusive range; `menu.csv` has 21 OVL rows because `0x44d540` is unnamed. The count is "21 named", not 21 functions. |
| C4 | Menu cluster is `0x440ba0–0x4450ff` | **R** | The block continues: `0x445510` (Host Options item logic, certainly `mnu_man.c`) and `0x4457e0–0x445ca0` (bind-conflict callbacks calling `0x443aa0`/`0x43b0d0`); `0x445200` is the help handler (shell, not a pre-filter). `menu.csv` itself names `0x445510`; the draft's §5 calls `0x445200` menu-adjacent. The range should be at least `0x440ba0–0x4457cd` plus the `0x4457e0–0x445ca0` callback block (with `0x445150` belonging to console). |
| C5 | `DAT_0052b418` touched by exactly 7 functions, all in the overlay range | **U** | Decompiled scan finds exactly `0x44cca0`, `0x44cd10`, `0x44d030`, `0x44d190`, `0x44d250`, `0x44d310`, `0x44cba0`. |
| C6 | "14 one-line setters, 1–18 callers" | **P** | Broadly right; `OVL_MoveTo` has 18 callers. The exact set depends on whether `OVL_Create`/`Destroy` count. No port consequence. |
| C7 | `0x441100` installs `0x4423a0` for 16 of 17 menus | **P** | `0x441100` installs it on **all 17** (`FUN_0044d4f0(puVar2,FUN_004423a0)` inside the 17-call loop). `MNU_Init` `0x440ba0` later overrides the Remap overlay `0x5285f0` with `0x442cb0`. The *final* 16/1 split is right; the installer attribution is one call site off. |
| C8 | `0x442cb0` is pinned only by the single overlay `0x5285f0`, the Remap menu's overlay | **U** | Record 12 (`0x509a50`) has `+0x0c = 0x5285f0`; `MNU_Init` `FUN_0044d4f0(&DAT_005285f0,FUN_00442cb0)`. |
| C9 | Withholding `V` from `0x442cb0` on the shared-string argument is sound / non-circular | **U** | The shared `mnu_man.c` + `Null menu in overlay` facts are true of both (`0x513b38`/`0x513b44`), and the installation fact is independent. The argument is not circular. (The `V` granted to `0x4423a0` is another matter — see §9.) |
| C10 | "Four earlier notes" demoted `V` names resting on module strings | **P** | At least five: console, renderer, audio, netcode, resource-zone (plus map-geometry/animation discuss the same class). The draft undercounts its own precedent. |

### §2 menu database

| ID | Claim | Verdict | Evidence |
|---|---|---|---|
| C11 | `0x440ba0` calls `0x441100` 17 times on the listed records | **U** | 17 consecutive call instructions in `FUN_00440ba0`; `calls.txt` collapses them to one edge, but the object code has 17. |
| C12 | Stride `0x1FD8 = 0x20 + 35 × 0xE8`, no remainder | **U** | `0x1FD8-0x20 = 0x1FB8 = 8120 = 35×232`; all 17 starts are exactly `0x4F1C30 + i·0x1FD8`. |
| C13 | 17 records = 138,584 bytes, contiguous `0x4F1C30..0x513C08` | **P** | Size/count right; **end is `0x513988`**, not `0x513C08` (`0x513C08-0x513988 = 0x280`, 0.078 of a stride). `0x513B38` is the `mnu_man.c` string, i.e. the draft's end is into the following string/data block. |
| C14 | Header: title/count/selected/overlay/parent/open-cb/flags/first-visible at `+0x00…+0x1C` | **U** | Byte dump: record 0 `+0x00=5` ("Take No Prisoners"), `+0x04=7`, `+0x08=0`, `+0x0c=0x528738`, `+0x10=0`, `+0x14=0x443420`, `+0x18=0x24`, `+0x1c=0`. `MNU_Responder` uses `menu[8]`, `+0x10`, `+0x18`, `+0x1c`; `MNU_Push` writes `+0x10`. Caveat: the open callback is called **if non-null**, not "unconditionally". |
| C15 | Item: `+0x00` id, `+0x04` type, `+0x08` flags, `+0x0C` value, `+0x10` min, `+0x14` max, `label[100] @ +0x18`, submenu `+0x7C`, `command[100] @ +0x80`, callback `+0xE4`; buffers tile | **U** | Byte dump of all 17; `MNU_InitMenu` copies into `item+0x18` (`piVar7+6` ints) with stride `0x3a` ints = `0xE8`; `MNU_Responder` reads type `+0x24`, flags `+0x28`, value `+0x2c`, min `+0x30`, max `+0x34`, label `+0x38`, submenu `+0x9c`, command `+0xa0`, callback `+0x104` (all menu-relative = item `+0x04…+0xE4`). `0x18+100=0x7C`, `0x80+100=0xE4`, `0xE4+4=0xE8`: exact. |
| C16 | Seven item types 0–6 with the stated examples | **U** | Real instances dumped: 0 (main/actions/submenus), 1 (Zoners/Team Play/Respawning, Audio toggles), 2 (sensitivity/volume/GAMMA sliders), 3 (Host Name/Player Name), 4 (Level/Skill/Handicap/Team/Screen Size/Blit Overlays), 5 (29 Remap bind rows), 6 (Play Until score/minutes). Switch in `MNU_Responder` matches. Caveat: the bind-name stride is **`0x32`**, not the draft's `0x50` (`"+forward" + sel*0x32`, confirmed in both the responder and `0x445150`). |
| C17 | "Full tree — confirmed", including Dedicated Server and Choose Protocol placement | **R** | Main menu item 1 (Multiplayer) has `submenu = 0x4F9B90` (**Choose Protocol**), not `0x4FBB68`; `0x443DA0` writes `item+0x7c = &DAT_004FBB68` for the runtime protocol rows. Multiplayer `0x4FBB68` has **3** items including item 2 **Dedicated Server** (`id 26`, submenu `0x4FDB40`, cb `0x4442d0`), which the tree omits. The static chain is Main → Choose Protocol → Multiplayer; the draft says Choose Protocol is "not the main tree". |
| C18 | Labels resolve via `TEXT/MENU.TXT`; file has 136 entries, max id 138 | **P** | Resolution **U**: every non-zero record id (1…138) exists in `MENU.TXT`. Count **wrong**: the file has **138** numeric entries, ids 1–138, no gaps/duplicates. |
| C19 | `0x480300` opens the 8 `text\*.txt` files; `0x480970` is the id→string getter; table 1 = `menu.txt` | **U** | `strings.txt` `0x519d88…0x519e4c`; `FUN_00480970` switch case 1 = `DAT_006bc6e0`; `bad string id requested` @ decomp line 112139. |
| C20 | Empty menus build items in their open callback, incl. Credits; "six" runtime menus | **P** | Save/Load/Choose Session/Choose Protocol/Choose Mode = **5**. Credits `0x5119b0` has `+0x14 = 0` and no items; it is the page-scroller drawn by `0x445050`. The draft contradicts itself (§2.5 "page-scroll only"). |

### §3 `.MNU` negative result

| ID | Claim | Verdict | Evidence |
|---|---|---|---|
| C21 | `MnuGen` compiles `.mtx` → binary `.mnu` | **U** | `TOOLS.DOC`: "MnuGen .mtx .mnu Compiles menus. (used by MageSlayer)". `MNUGEN.EXE`: "Generates a binary .mnu file from the menu script file given. Version 1.2", plus `Excessive menu count`, `Excessive choice count`, `Unexpected parameter type`, `Unexpected end of file` (and `Excessive menu value`/`choice value`). |
| C22 | Zero `.MNU` ship; only `.ME` is `unpacked/TNP/TEXT/STATUS.ME` | **U** | VPK directory parse: `TNP.VPK` 2,169 entries, `MAPS.VPK` 23, only `.me` = `TEXT\STATUS.ME`; `unpacked/` 2,192 files, zero `.mnu`/`.mtx`; demo ISO 1,301 files, zero `.mnu`/`.mtx`/`.me` (it has `text/menu.txt` only). True count: **0** `.MNU`. |
| C23 | `STATUS.ME` is `@MULTI-EDIT VERSION 7.0` editor config, not menu data | **U** | Bytes: `40 4d 55 4c 54 49 2d 45 44 49 54 20 56 45 52 53 49 4f 4e 20 37 2e 30` + `O:\TEST\TNP\TEXT\` + `/MISC=…/FN=…PDDITEM.TXT…`; Multi-Edit settings. No `STATUS.ME` literal in `tnp.exe`. |
| C24 | No `.mnu` literal and no file-taking call site in the menu module | **U** | `strings.txt` has no `.mnu`/`.mtx` (only `mnu_man.c`). Menu-range callees include no `DISK_*`, `VPK_*`, `fopen`; `RES_FindResource` calls are font/sprite/statbar literals. Save/Load enumerate slots via `0x473c80`, not a menu file. |
| C25 | The shipped menus are the 17 static records | **U** | `MNU_Init` initialises exactly those 17; no runtime writer to `menu_t` title/type/cvar/submenu/callback fields outside the callbacks' own scratch fields. |
| C26 | Therefore TNP does not use `.MNU` — probable, not confirmed | **U** | The caution is warranted: a loader with no distinctive string is not formally excluded, but the records are fully populated and there is no init-path slot for a file read. I found no counterexample in the retail, demo, VPK or ISO trees. |

### §4 stack / push / pop / command

| ID | Claim | Verdict | Evidence |
|---|---|---|---|
| C27 | `DAT_006d8df8` is the top menu; stack is a parent chain through `+0x10` | **U** | `MNU_Push` `0x442f70` writes `menu+0x10 = current`; Escape reads it. |
| C28 | `MNU_Push`: open cb, slide incumbent left, set parent/current, centre new | **U** | `0x442f70`; exact parking omits one detail: the new menu is first `SetPos(0x141, 100-h/2)` (off right) or `(160-w/2, -h)` (above, first menu), then `MoveTo` centres. The slide direction/animation is therefore right-to-left (or top-down), not stated. |
| C29 | Escape pops; root dismisses; `killmenu` clears whole chain; `startmenu` guarded push | **U** | `0x441220` key 27 path; `0x443130`; `0x443110`. `blackandwhite 1/0` re-issues verified. |
| C30 | Command string / cvar / item callback are the three selection mechanisms; `command[100]` is overloaded | **U** | Type 0 `CON_StuffCmd(item+0x80)`, types 1/2/4/6 `CON_FindVariable(item+0x80)`, `(*(item+0xE4))(menu)`. |
| C31 | Menu sound handles: MenSelct/MenSlidr/MenToggl/Click/MenUpDwn | **U** | `MNU_Init` assigns `DAT_006d8df4/…e00/…dfc/…e0c/…9460`; responder uses them on the stated events. |

### §5 input path

| ID | Claim | Verdict | Evidence |
|---|---|---|---|
| C32 | `0x43aea0` drops out-of-range keys, handles `0xB6`, remaps via `0x6da040`, looks up `0x6d94a0` | **U** | `FUN_0043aea0` body. |
| C33 | Chain order: chat → `0x415c10` → `0x445200` → console → menu → player | **U** | `0x49133+`: calls in exactly that order; `CON_KeyboardInput` `0x42db80`, `MNU_Responder` `0x441220`, player `0x41dad0`. |
| C34 | `0x415c10` and `0x445200` are "menu-adjacent pre-filters" touching `DAT_006d8df8` | **R** | `0x415c10` is a scripted-camera/cutscene dispatcher over `DAT_00525214/0x525218`; it **returns 0 if a menu is up** (`if (DAT_006d8df8 != 0) return 0`) — it is not menu-owned. `0x445200` is the **help-screen handler** (`sprites\help%d.sfd`, `DAT_00528824`, `OVL_*Flags` on `0x528640`); it never reads `DAT_006d8df8`. The draft's open question is answered: neither is menu-owned; the claim does not shift, but the descriptions are wrong. |
| C35 | Key-up rewrites `+`→`-` and `CON_StuffCmd`s | **U** | `FUN_0043aea0` key-up branch. |
| C36 | Menu returns 1 for every **recognised** key; unrecognised keys fall through to the player | **R** | `MNU_Responder` default tail `switchD_00441817_caseD_e: return 1;`; all paths except `menu==0` and key `0x7e` (`1.76564e-43` → `caseD_7e: return 0`) return 1. The menu is a **near-total grab**, not a selective consumer. Only `~` falls through. |
| C37 | Text-entry/bind modes widen capture; Escape consumed; console cannot be opened over a menu | **P** | Text/bind modes confirmed. Escape consumed confirmed. But the console is blocked because `CON_KeyboardInput` returns 0 when `DAT_006d8df8 != 0 && DAT_005253c8 == 0` (`0x42dc30`→`0x42e213 xor al,al`), **not** because Escape is consumed — Escape is not the console-open key. In-game (`DAT_005253c8 != 0`) the console does *not* bail, and the menu passes `~` through, so "cannot be opened over a menu" is too absolute. |
| C38 | Key codes are ints in a float slot; `27`→`3.78351e-44`, `13`→`1.82169e-44`, `127`→`1.77965e-43` | **U** | Bit patterns `0x1b`, `0x0d`, `0x7f`; arithmetic `n·2^-149`. |

### §6 overlay manager

| ID | Claim | Verdict | Evidence |
|---|---|---|---|
| C39 | One global list head `DAT_0052b418`, linked at `+0x4C`; 7 functions touch it | **U** | `FUN_0044d030`/`0x44d190`/`0x44cba0` etc.; decompiled scan = 7. |
| C40 | Overlay field table (`+0x00…+0x4C`) with the listed writers | **P** | Several errors: `+0x00/+0x04` **`OVL_MoveTo` does not write current x/y** (disasm `0x44d292` writes only `+0x18/+0x1C`); `+0x28/+0x2C` are **signed step rates**, not "time last changed" (`OVL_MoveTo`: `flds +0x20; fchs; call __ftol; mov +0x28`); `+0x38/+0x3C` are **float target−current distances**; `+0x20/+0x24` are also initialised to `100.0` by `OVL_Create` and **read by `OVL_MoveTo`** (C71); `+0x08/+0x0C` and `+0x10/+0x14` also written by `0x44d540` (C74). |
| C41 | Flag bits `0x02/0x04` blitter, `0x08` virtual, `0x10` animation gated by `0x4af5c0`, `0x20` no graphic, `0x40` clip, `0x80` disabled | **P** | All but `0x10` are right. `0x10` does **not** disable animation: `test $0x10; je 0x44ce0e` selects **constant-speed** (`0x44cd3f`) vs **pow-eased** (`0x44ce12`) motion. `0x4af5c0` is CRT `pow` (`fyl2x`/`f2xm1`), not a gate. |
| C42 | `OVL_SortList` counts, logs `Over max overlays` above 50, sorts ascending by `+0x30`; called from Create/Destroy/SetSortKey | **U** | `FUN_0044d190`; `int local_c8[50]`; `0x32 < count`; selection-max + head insert yields ascending. Three callers. |
| C43 | `OVL_DrawList` walks the list, skips `0x80`, culls, blits via flag-selected blitter, calls `+0x44` | **U** | `FUN_0044d030` body; `ovl_man.c:0x18e`; six blitters; callback `piVar2[0x11]`. |
| C44 | `OVL_Service` eases one pixel per tick; "no easing curve, linear 1-px step" | **R** | Disasm `0x44cd3f`: `fildl +0x28; fmuls DAT_006bc684 (frame dt); call __ftol`, min ±1 → **speed × dt**, not 1 px. With bit `0x10` clear (all menu overlays use flags `0x08`), `0x44ce12`: `fldl 0.4/0.5; fildl elapsed; fdivs +0x38; call pow; fildl +0x28; fmulp; fmuls dt` → **pow ease-out**, x=0.4, y=0.5. At rest with flag bit 1 it also jitters via CRT `rand` `0x4aed40`. |
| C45 | `OVL_SetClipRects` builds per-overlay clip rect from current x/y + content size, 1/320 & 1/200 under flag 8 | **U** | `FUN_0044d310`; `*0.003125`, `*0.005`; `FUN_004994d0`. |
| C46 | 9 `OVL_Create` sites; `0x440BA0` creates the 17 menu overlays | **P** | Nine **caller functions** is right. But `0x440BA0` creates **2** shell overlays (`0x528640` help, `0x528690` clear); the **17** menu overlays are created in `0x441100`. |

### §7 draw order and x87

| ID | Claim | Verdict | Evidence |
|---|---|---|---|
| C47 | `OVL_Service` marker 1 early → `R_RenderFrame` marker 0 → "Before Blit" | **U** | `VP_Frame` `0x480a10`: `FUN_0047eca0(1,1); FUN_0044cd10(); (1,0)`, later `(0,1); FUN_00486670(); (0,0)`, then `FUN_004493d0("Before Blit")`. |
| C48 | When a menu is up, console draws first and overlay list on top; otherwise reversed | **P** | The actual condition also includes `DAT_00528824` (help) and in-game: `((menu==0 && help==0) || in-game) ? OVL;CON : CON;OVL`. The menu case is right; the swap is not menu-only. |
| C49 | Bracket opens `0x486a85` (`0x47e360`), closes `0x486aaf` (`0x47e380`), only the five passes between, single `ret 0x486ab9` | **U** | objdump: `call 0x47e360`, then `0x483230`, `0x486ac0`, `0x48ca50`, `0x493970`, `0x487050`, `call 0x47e380`, pops, `ret` at `0x486ab9`. `OVL_SetClipRects` at `0x4867fd`, strictly before. |
| C50 | `OVL_DrawList` runs after the CW is reset; overlay drawing is 64-bit/round-nearest | **U** | `0x47e380` forces abstract `0` (PC=64, RC=near) unconditionally; `OVL_DrawList` is called from `VP_Frame` after `R_RenderFrame` returns. Caveat: a second `OVL_DrawList` call site `0x421520` ("Traveling…" map-load screen) is *also* outside the bracket, so the conclusion holds, but the draft's "runs in a different function" is incomplete. The bracket *open* is also software-gated by `DAT_00692720==0`. |
| C51 | Menus/overlays use ordinary IEEE; rasterisers are 24-bit/chop | **U** | Consistent with `renderer-audit.md` §B (which decoded `0x4b0320`/`0x4b03c0`), and with the call-site evidence. This is the meaningful port result and it survives. |

### §8 font/text layer

| ID | Claim | Verdict | Evidence |
|---|---|---|---|
| C52 | `0x43E4C0` is `DR_StringWidth`, returns pixel extent, used for centring/right-alignment | **R** | `FUN_0043e4c0(a, period, count)` returns `clamp(int(math(a)/period), 0, count-1)`; `MNU_Draw` uses it to pick the `gunspin.sfd` frame (`0x10` frames) and the text-cursor blink, `MNU_DrawRemap`/`MNU_FormatItemLabel` use it for the cursor blink, and `0x421520` uses it for the loading-screen blip. It never reads a string. |
| C53 | `0x439AC0` is `DR_DrawStringClipped`, draws/clips text, carries diagnostics | **R** | `FUN_00439ac0` **measures** a string: loops chars, looks up glyph advances, returns accumulated width. It does no blit. Callers are exactly the three text-width users: `CON_BlinkCursor`, `MNU_Draw`, `MNU_DrawRemap`. The diagnostics are in its body but also in `0x438ee0`, so not unique. This is the real string-width function. |
| C54 | `0x480970 SC_GetString` returns label and errors on bad id | **U** | `FUN_00480970`; table 1 = menu; id range 1..500; error at decomp line 112139. |
| C55 | `0x437F70` is draw-colour/palette select, 9 callers all statbar/menu | **P** | Role plausible; caller set includes the loading screen `0x421520`, not only statbar/menu. |
| C56 | `0x4368B0` is a run-level glyph emitter | **P** | It is a clipped sprite/pixel blit (`FUN_004368b0` reads a `short*` sprite and per-pixel source); used by `DR_DrawFont` **and** by `MNU_Draw` for the selection **underline** sprite. "Glyph run" is too narrow. |
| C57 | Menu font assets (`menufont`/`menugray`/`undrline`/`tnplogo`/`help`) | **U** | `MNU_Init` literals; `DAT_006d8e08`/`…df0` reads in both drawers. |
| C58 | Layout pipeline: title → `SC_GetString` → `DR_StringWidth` → centre at `width/2` | **R** | Title centring uses the **overlay width** (`local_194 = (param_3[8]>>1)+param_1`), not the measured string width. The width function (`0x439ac0`) is used later for value/cursor placement (`MNU_Draw` line 130, remap blink cursor). The two helpers are swapped (C52/C53), so the pipeline is inverted. |

### §9 statbar inventory

| ID | Claim | Verdict | Evidence |
|---|---|---|---|
| C59 | `SB_Init` `0x41c1e0` is 1691 B, 2 callers | **P** | `functions.csv`: **1621 B, 1 caller** (`0x416fa0`). 1691 would overlap the next function at `0x41c840`. |
| C60 | Nine statbar overlays z `0x65–0x6C`, plus flag-only overlay at z `0x41` | **P** | Actual sort keys: `pddmid 0x64`, pddleft `0x65` … itemcur `0x6C` → **0x64–0x6C**. Flag-only `0x525810` is `(x=0x41,y=0,z=0x63)`; `0x41` is the **x coordinate**, not z. |
| C61 | Content sizes per panel (pddmid `0xCC×0x87`, etc.) | **U** | `FUN_0041c1e0` calls `OVL_SetContentSize` with those exact pairs. |
| C62 | Draw callbacks `0x41FB60`, `0x41FC70`, `0x41CE50`, `0x41D090`, … | **P** | List is incomplete: also `0x41D290`, `0x41D610`, `0x4211F0`, and `0x41FD80` overriding pddmid. |
| C63 | `0x41BFB0` loads `pieces.sfd` + green/red statbar fonts | **P** | Also **registers `sb_speed`** (`CON_AddVariable` 100.0, `CON_SetVariableCallback 0x41cae0`, clamp 1..500) and loads six more font/sprite sets. "SB_LoadGraphics" is only half the function. |
| C64 | `0x41DAD0` player input / largest statbar consumer; `0x416FA0` creates 1×1 disabled overlay and calls SB_Init | **U** | `functions.csv` 3831 B/1 caller; `0x416fa0` `FUN_0044cba0(&DAT_005252f8,1,1,0,0x352)` + `SB_Init`. |
| C65 | Statbar text from PDD tables loaded with `menu.txt` | **U** | `SC_LoadStringTables` file list. |

### §10 portability

| ID | Claim | Verdict | Evidence |
|---|---|---|---|
| C66 | Portability list: static maxima, overloaded command, compiled-in callbacks, parent parking, float key slot, modal globals; "six" runtime callbacks | **P** | Substance good. "Six" is wrong (five); `DR_StringWidth` dependency is actually `0x439ac0`; the 50-overlay cap is unreachable (§6). |
| C67 | Port order (dumper → strings → ovl_man → callbacks → drawers) | **U** | Sensible and consistent with the record/tree evidence. |

### §11 cross-note ruling

| ID | Claim | Verdict | Evidence |
|---|---|---|---|
| C68 | `0x44D480` is an overlay setter; `0x41CAE0` is the `sb_speed` statbar callback; `sb_` = statbar | **U** | Nine identical addresses in `SB_Init` and `0x41cae0`; `+0x20/+0x24` writes; `sb_speed` registration at `0x41bfb0`. |
| C69 | Object identity: the nine addresses `0x525430, 0x525680, …` are the nine statbar overlays | **U** | Verified byte-for-byte against `FUN_0041c1e0`'s `OVL_Create` list. |
| C70 | Third caller of `0x44D480` is `0x440BA0` (`MNU_Init`) | **P** | `calls.txt`: the third caller is **`0x441100`** (`MNU_InitMenu`). `MNU_Init` only calls `0x441100`. |
| C71 | `+0x20/+0x24` are "two floats — scale/rate"; consumer not pinned; statbar callbacks don't read them | **P** | They **are** a rate, and the consumer **is** pinned: `OVL_MoveTo` `0x44d29c` `flds +0x20` / `0x44d2b7` `flds +0x24`, storing `±ftol` into `+0x28/+0x2C`. `OVL_Service` then moves at `speed × dt`. So `sb_speed` = statbar panel **slide speed** (px/s), not a mystery scale. The open question is closed, not merely "hypothesis". |
| C72 | `renderer.csv`'s `OVL_ConsoleBegin` is wrong; `0x44D030` is `OVL_DrawList` | **U** | Behavioural argument holds and `renderer.csv` already marks the old row `SUPERSEDED`. Note: `renderer-audit.md` had already demoted `0x44d030` to `G` on the bare module string; menu.csv re-grades it `V` (§9). |

### §12/13 confidence and open questions

| ID | Claim | Verdict | Evidence |
|---|---|---|---|
| C73 | Confidence summary | **P** | Layout/tree/input/overlay record are over-confident; see C17, C36, C40, C44, C52/C53. |
| C74 | Open questions 1–8 | **P** | 1 resolved (`OVL_MoveTo`); 5 resolved (`0x10` selects constant vs pow; `0x4af5c0` = pow); 6 wrong (`0x44d540` is a **RecalcSize/FitToGraphic**, not shutdown); 8 resolved (neither `0x415c10` nor `0x445200` is menu-owned). Q2 is answerable: arrow keys write `+0x08`/`+0x1C`; Q4 count is five. |

---

## 2. Clustering / boundary verdict (Task 2)

**The module split is right; the range arithmetic is not.** The overlay cluster `0x44cba0–0x44d540` is contiguous and correctly separated from `0x44cb00` (net) before and `0x44d5d0` (console cvars) after. But:

* the inclusive range contains **22 functions**, not 21 (`0x44d540` included);
* `0x44d540` is **not** a shutdown/clear-all. It reads the graphic's frame table (`ovl_man.c:699`, `:0x2c0`) and recomputes `+0x08/+0x0c` (frame bounds) and `+0x10/+0x14` (content size) from the max frame extents. It is `OVL_RecalcSize` / `OVL_FitToGraphic`.
* the menu range `0x440ba0–0x4450ff` is too tight. Independently reassigned to `mnu_man.c`:
  * `0x445200` — help-screen handler (`sprites\help%d.sfd`, `DAT_00528824`, `OVL_*Flags`), not a pre-filter and not touched by `DAT_006d8df8`; whether it is `mnu_man.c` or a separate help file is not provable from the five anchors, but it is outside the draft's range;
  * `0x445510` — Host Options item-availability/level-list updater (clears bit 0 of Host Options item flags, calls `0x444ad0`, writes `DAT_004ffb20`), called by `MNU_Draw` and `MNU_RefreshHostOptions`; **not** a value formatter;
  * `0x4457e0–0x445ca0` — bind-conflict y/n callbacks (`FUN_00445880`, `0x4459b0`, etc.) calling `0x443aa0`/`0x43b0d0`;
  * `0x445150` **stays console-owned** (`CON_InstallDefaultBinds`), so the region is mixed, not a clean module boundary.
* Reassigned away from the draft: none of the overlay functions. `0x44cb00` is correctly excluded (network: `ResetEvent`, `DAT_006c1a6c`).

**Is the `0x4423a0` / `0x442cb0` call-graph argument circular?** No. Both functions share the `mnu_man.c` and `Null menu in overlay` strings (`0x513b38`/`0x513b44`), and the draft discounts the string for both; the distinguishing fact is external (installation on 16 final menus vs one). That is a valid non-circular test. The factual error is only that `0x441100` installs `0x4423a0` on **17** overlays and `0x440ba0` overrides one — the final 16/1 split is correct.

**Method failure mode found:** the 2-of-4 heuristic stopped at the first address gap (`0x445100`) instead of following data reachability. `0x445510` operates directly on the Host Options menu record (`0x4FFB18`), so "data reachability" and "layout arithmetic" both put it in `mnu_man.c`; the range cut is an artifact. The same heuristic also missed that `+0x20/+0x24` are consumed *inside* the overlay cluster by `OVL_MoveTo`.

---

## 3. `.MNU` negative-result ruling (Task 3)

**Upheld, and the caution is warranted.** The four supporting pieces are true:

1. `MnuGen` is a `.mtx` → binary `.mnu` compiler (`TOOLS.DOC`; `MNUGEN.EXE` v1.2 banner and parser diagnostics).
2. **True `.MNU` count = 0.** `TNP.VPK` 2,169 entries, `MAPS.VPK` 23, `unpacked/` 2,192 files, demo ISO 1,301 files; no `.mnu`/`.mtx` by name anywhere. The only `.ME` is `TEXT\STATUS.ME` (retail); the demo tree has no `.ME` at all.
3. `STATUS.ME` is Multi-Edit 7.0 editor state (verified from the first bytes: `@MULTI-EDIT VERSION 7.0`, `O:\TEST\TNP\TEXT\`, `G_STR`/`G_INT` settings, `PDDITEM.TXT` in the filename field).
4. No `.mnu`/`.mtx` literal in `strings.txt`; no `DISK_*`/`VPK_*`/`fopen` call in the menu module. The menu's only resource loads are fonts/sprites/sounds and the string tables.

I tried the counterexample paths: a loader with an obfuscated name, a resource-name template, a `.MNU` inside a `.rpc`/`.seq`, and the demo build. The demo `tnp.exe` has `C:\source\outrage\mnu_man.c` / `ovl_man.c` strings but still no `.mnu` loader. **Ruling: "TNP does not use `.MNU` at runtime" is probable, not confirmed — correct as written.** The only quibble is H1's "no menu data file": `TEXT/MENU.TXT` is a real data file for labels.

---

## 4. Record-layout verdict (Task 4)

**Layout upheld.** Byte-dumping the 17 records at `0x4F1C30 + i·0x1FD8` confirms:

* stride `0x1FD8`; `0x1FD8 − 0x20 = 0x1FB8 = 35 × 0xE8` exactly, no remainder. Retracting the alignment-artifact hypothesis was correct.
* header `+0x00` title id, `+0x04` count, `+0x08` selected, `+0x0C` overlay, `+0x10` parent, `+0x14` open cb, `+0x18` flags (`0x04/0x24/0x44/0x4C/0x98`), `+0x1C` first-visible.
* item `+0x00` id, `+0x04` type, `+0x08` flags, `+0x0C` value, `+0x10` min, `+0x14` max, `label[100] @ +0x18`, submenu `+0x7C`, `command[100] @ +0x80`, cb `+0xE4`; `0x18+0x64=0x7C`, `0x80+0x64=0xE4`, `0xE4+4=0xE8`, no gap.
* all seven item types have shipped instances (listed in C16).
* every title/label id resolves in `MENU.TXT` (ids 1–138).

**Corrections to this section:**

* The record array ends at **`0x513988`**, not `0x513C08`.
* `MENU.TXT` has **138** entries, not 136.
* The tree is **not** fully correct: main-menu Multiplayer → **Choose Protocol `0x4F9B90`** → (runtime rows) → `0x4FBB68`; and Multiplayer's third item is **Dedicated Server** (`0x4FDB40`, cb `0x4442d0`), which the tree omits.
* "Six" runtime menus is **five**; Credits has no open callback.

---

## 5. Input / draw-order / x87 rulings (Task 5)

### 5.1 Input order

The chain in `0x43aea0` is exactly:

```
0x41edd0 (in-game chat/say) → 0x415c10 (scripted camera) → 0x445200 (help)
→ 0x42db80 (console) → 0x441220 (menu) → 0x41dad0 (player)
```

`0x415c10` is **not** menu-owned: it bails when `DAT_006d8df8 != 0` and otherwise dispatches through the `0x525214/0x525218` callback table. `0x445200` is the **help overlay**, not a menu pre-filter; it uses `DAT_00528824`, never `DAT_006d8df8`. The draft's open question §13.8 is therefore answered: neither is menu-owned, so the menu/console/player ordering does not shift.

The capture description **does** shift: `MNU_Responder` returns `1` on its default tail, so it consumes every key except `0x7e` (`~`). The console's "menu up" branch returns `0` (`0x42dc30` → `0x42e213 xor al,al`), i.e. it yields to the menu; Escape is not the reason the console cannot open. The port must model a **modal keyboard grab by the menu**, with the console deferred, not a chain of selective handlers.

### 5.2 Draw order

`VP_Frame` `0x480a10`:

```
Input → … → [marker 1] OVL_Service 0x44cd10
→ "Before Render" → [marker 6] 0x476390 + HUD_ComposeFrame 0x48bd30
→ [marker 0] R_RenderFrame 0x486670
→ … → "Before Blit" → 0x415c70 → thunk 0x4a47a0
→ if ((menu==0 && help==0) || in-game) { OVL_DrawList; CON_Draw }
  else                                 { CON_Draw; OVL_DrawList }
→ CON_BlinkCursor → CON_RunFrameCommands
```

The swap is right for the menu case but is **not menu-only**: the help flag `DAT_00528824` and the in-game flag `DAT_005253c8` also select it.

### 5.3 x87 bracket — the port-critical answer

Independently confirmed against `renderer-audit.md` §B and objdump:

* `0x47e360` pushes `0x30300` / `0x20300` and calls `0x4b0290` → abstract `_PC_24 | _RC_CHOP` = **24-bit/chop**.
* `0x47e380` pushes `0x30300` / `0` → abstract `0` = **64-bit/round-nearest**; it does **not** restore the previous CW.
* In `0x486670`, `OVL_SetClipRects` is at `0x4867fd`, `R_BuildVisibleSet` at `0x48686f`, both **before** the open at `0x486a85`; between open and close at `0x486aaf` are only `0x483230`, `0x486ac0`, `0x48ca50`, `0x493970`, `0x487050`; then pops and a single `ret` at `0x486ab9`.
* `OVL_DrawList` is called from `VP_Frame` **after** `R_RenderFrame` returns. The second call site `0x421520` (map-load "Traveling…" screen) is also outside the bracket.

**Ruling: the draft's x87 refinement is correct and does not reopen the settled scope.** Menu/overlay drawing is under **64-bit/round-nearest**; the 24-bit/chop error budget applies to the rasterisers only. Caveats: the bracket's *open* is software-gated by `DAT_00692720==0`, and the draft's line numbers are shifted ~9 lines; the addresses are decisive.

---

## 6. Overlay-cap bug (Task 6)

**Mechanism upheld.** `FUN_0044d190` has `int local_c8[50]`; it counts the list, logs `Over max overlays` when `0x32 < count`, then copies the **entire** list into `local_c8` with no bound check, then selection-sorts by `+0x30` with head insertion. At 51 overlays it writes `local_c8[50]` — a stack overflow; the check only logs and does not prevent it.

**Reachability: not reachable with shipped content.** Every `OVL_Create` call passes a static address; `OVL_Create` rejects duplicates. The distinct overlay objects total **34**:

* 17 menu overlays (`0x528738`, `0x5281a8`, `0x528448`, `0x528200`, `0x5283a0`, `0x5284e8`, `0x5282a8`, `0x528498`, `0x528788`, `0x528350`, `0x5283f8`, `0x528590`, `0x5285f0`, `0x528538`, `0x5282f8`, `0x5286e0`, `0x528258`);
* 2 shell overlays (`0x528640` help, `0x528690` clear);
* 10 statbar (`0x525810` + nine panels);
* 5 others (`0x5252f8`, `0x5252a8`, `0x525250`, `0x6c13a0`, `0x6c0f40`).

So the cap has 16 slots of headroom. The draft's "if the cap is ever exceeded" is counterfactually true but should say **latent/unreachable**; a port can assert at 50 without changing shipped behaviour.

---

## 7. Regression check (Task 7)

| Settled finding | Draft relationship | Result |
|---|---|---|
| Frame loop `VP_Frame 0x480a10` | uses it | **consistent** |
| x87 24-bit/chop bracket BSP-through-overlay, restores 64-bit/nearest | refines it | **consistent** (no silent reopening) |
| Lightmap size per-face `face+0x3a/+0x3c`, not texture/16 | silent | no contradiction |
| Texture scroll deterministic, not `qrand` | silent | no contradiction |
| Sprite tint `actor+0x2d`; slots 3/4/8/9 | silent | no contradiction |
| `DAT_006b7e50` = `transtbl.lmp`; ramp `DAT_006b8460` | silent | no contradiction |
| `0x43e510` = CRT `__ftol` | not named; `OVL_Service`/`OVL_SetClipRects` use it | **not misclassified**, but the draft's "1-px linear" reading ignores that the `__ftol` input is `speed×dt` (C44) |
| `0x4aed40` = CRT `rand` | **not mentioned at all** | premise in the task is false; `0x4aed40` is the MSVC LCG (`*0x343fd+0x269ec3`), 74 callers; `OVL_Service` uses it for flag-bit-1 jitter, which the draft omits |
| `.TEX` mips raw after VPK | silent | no contradiction |
| Huffman bits MSB-first / LSB-packed | silent | no contradiction |
| Entity `+0x08` union gated by `0x8000` | silent | no contradiction |
| `SEQ_Set*` guards log-only | silent | no contradiction |
| Console: 25 deferred, no funnel, literal paths, `%%` substitution | §11 aligns (`CON_AddCommand`, `CON_SetVariableCallback`) | **consistent** |

No regression against the settled findings. The new errors are internal to menu/overlay description, not a reopening of renderer/console/netcode facts.

---

## 8. Name CSV audit (Task 8)

### 8.1 Per-row verdicts (52 rows)

Legend: `U` name/behaviour/numbers all stand; `P` behaviour stands but a number/comment/grade needs repair; `R` the described behaviour or role is wrong.

| # | addr | name | size / callers (functions.csv) | verdict | note |
|---:|---|---|---:|---|---|
| 1 | `00440ba0` | `MNU_Init` | 1341 / 1 | U |  |
| 2 | `00441100` | `MNU_InitMenu` | 280 / 1 | P | 17 call sites, 1 caller |
| 3 | `00441220` | `MNU_Responder` | 3460 / 1 | U |  |
| 4 | `004423a0` | `MNU_Draw` | 1783 / 0 | P | V; final 16/17 via override |
| 5 | `00442ab0` | `MNU_FormatItemLabel` | 497 / 1 | P | does not emit String too long; reads label field |
| 6 | `00442cb0` | `MNU_DrawRemap` | 697 / 0 | U |  |
| 7 | `00442f70` | `MNU_Push` | 224 / 2 | U |  |
| 8 | `00442360` | `MNU_ClearBackdrop` | 59 / 0 | U |  |
| 9 | `00443110` | `MNU_StartMenuCmd` | 23 / 0 | U |  |
| 10 | `00443130` | `MNU_KillMenuCmd` | 108 / 0 | U |  |
| 11 | `00443050` | `MNU_DrawSlider` | 185 / 1 | P | range check + colour, no bar |
| 12 | `00445510` | `MNU_FormatValue` | 701 / 2 | R | Host Options logic, not formatter |
| 13 | `004432e0` | `MNU_OpenSelectSkill` | 16 / 0 | U |  |
| 14 | `004432f0` | `MNU_OpenMultiplayer` | 298 / 0 | U |  |
| 15 | `00443420` | `MNU_OpenMainMenu` | 21 / 0 | U |  |
| 16 | `00443440` | `MNU_RefreshSaveGame` | 263 / 1 | U |  |
| 17 | `00443740` | `MNU_RefreshLoadGame` | 250 / 0 | U |  |
| 18 | `00443840` | `MNU_RefreshChooseSession` | 263 / 0 | U |  |
| 19 | `00443950` | `MNU_RefreshHostOptions` | 300 / 0 | U |  |
| 20 | `00443aa0` | `MNU_RefreshRemapControls` | 758 / 8 | U |  |
| 21 | `00443da0` | `MNU_RefreshChooseProtocol` | 368 / 0 | U |  |
| 22 | `00444820` | `MNU_RefreshVideoOptions` | 369 / 0 | U |  |
| 23 | `0044cba0` | `OVL_Create` | 246 / 9 | P | V on bare ovl_man.c assert |
| 24 | `0044cca0` | `OVL_Destroy` | 76 / 9 | U |  |
| 25 | `0044ccf0` | `OVL_SetGraphic` | 25 / 1 | U |  |
| 26 | `0044cd10` | `OVL_Service` | 787 / 1 | R | speed*dt + pow, not 1 px |
| 27 | `0044d030` | `OVL_DrawList` | 343 / 2 | P | V on bare ovl_man.c assert |
| 28 | `0044d190` | `OVL_SortList` | 178 / 3 | P | V; literal not a self-name |
| 29 | `0044d250` | `OVL_IsRegistered` | 34 / 5 | U |  |
| 30 | `0044d280` | `OVL_MoveTo` | 108 / 18 | R | writes base/speed/distance, not current/time |
| 31 | `0044d2f0` | `OVL_SetPos` | 32 / 9 | U |  |
| 32 | `0044d310` | `OVL_SetClipRects` | 326 / 1 | U |  |
| 33 | `0044d460` | `OVL_HasMoved` | 27 / 2 | P | fields are step rates |
| 34 | `0044d480` | `OVL_SetScale` | 19 / 3 | P | caller 0x441100; +0x20 speed |
| 35 | `0044d4a0` | `OVL_SetWidth` | 12 / 8 | U |  |
| 36 | `0044d4b0` | `OVL_SetHeight` | 12 / 8 | U |  |
| 37 | `0044d4c0` | `OVL_SetFlags` | 12 / 9 | U |  |
| 38 | `0044d4d0` | `OVL_ClearFlags` | 14 / 5 | U |  |
| 39 | `0044d4e0` | `OVL_GetFlags` | 8 / 0 | U |  |
| 40 | `0044d4f0` | `OVL_SetDrawFunc` | 12 / 12 | U |  |
| 41 | `0044d500` | `OVL_SetContext` | 12 / 1 | U |  |
| 42 | `0044d510` | `OVL_SetSortKey` | 16 / 0 | U |  |
| 43 | `0044d520` | `OVL_SetContentSize` | 28 / 2 | U |  |
| 44 | `00480970` | `SC_GetString` | 121 / 23 | U |  |
| 45 | `00480300` | `SC_LoadStringTables` | 1409 / 1 | U |  |
| 46 | `00439ac0` | `DR_DrawStringClipped` | 312 / 3 | R | string-width measurer, not draw |
| 47 | `0043e4c0` | `DR_StringWidth` | 58 / 4 | R | animation-frame index, not width |
| 48 | `004368b0` | `DR_DrawGlyphRun` | 600 / 2 | P | generic clipped blit |
| 49 | `00437f70` | `DR_SetDrawColor` | 308 / 9 | P | includes loading-screen caller |
| 50 | `0041c1e0` | `SB_Init` | 1621 / 1 | P | 1621 B/1 caller; z 0x64-0x6C |
| 51 | `0041bfb0` | `SB_LoadGraphics` | 549 / 1 | P | also registers sb_speed |
| 52 | `0041cae0` | `SB_SetScrollSpeed` | 217 / 0 | U |  |


**U (34):** `00440ba0`, `00441220`, `00442cb0`, `00442f70`, `00442360`, `00443110`, `00443130`, `004432e0`, `004432f0`, `00443420`, `00443440`, `00443740`, `00443840`, `00443950`, `00443aa0`, `00443da0`, `00444820`, `0044cca0`, `0044ccf0`, `0044d250`, `0044d2f0`, `0044d310`, `0044d4a0`, `0044d4b0`, `0044d4c0`, `0044d4d0`, `0044d4e0`, `0044d4f0`, `0044d500`, `0044d510`, `0044d520`, `00480970`, `00480300`, `0041cae0`.

**P (13):** `00441100` (17 call *sites*, 1 caller), `004423a0` (V grade, final-16 attribution), `00442ab0` (does not emit `String too long`; it reads item`+0x18` into a caller buffer), `00443050` (validates min/max and sets colour; does **not** render a bar), `0044cba0` (V grade), `0044d030` (V grade; behaviour right), `0044d190` (V grade), `0044d460` (fields are step rates, not timestamps), `0044d480` (caller is `0x441100`; `+0x20/+0x24` are speed and `OVL_Create` also writes `100.0`), `004368b0` (generic clipped blit; underline use), `00437f70` (caller set includes loading screen), `0041c1e0` (1621 B/1 caller; z `0x64–0x6C`; flag-only z `0x63` x `0x41`; hard-coded scales not `sb_speed`), `0041bfb0` (also registers `sb_speed`).

**R (5):** `0043e4c0` (not string width — clamped animation-frame index, e.g. `gunspin.sfd` 0..15), `00439ac0` (not a draw — string-width measurer), `00445510` (not a value formatter — Host Options item-availability/level-list updater; second caller `0x443950`, not `MNU_DrawRemap`), `0044cd10` (speed×dt + pow easing + rand jitter, not 1 px), `0044d280` (writes base x/y and ±speed/distance fields, not current x/y or "time last changed").

### 8.2 The six `V` rows

| Row | Anchor actually in the row | Verdict |
|---|---|---|
| `004423a0 MNU_Draw` | call-graph installation (installed on all 17, final 16 after override) | **P** — no bare `__FILE__`, but §0.4 does not list installation as a `V` anchor; the note broadens the bar in §1.2 without amending §0.4 |
| `00443110 MNU_StartMenuCmd` | `CON_AddCommand("startmenu", 0x443110, 0)` | **U** — name-registration binding |
| `00443130 MNU_KillMenuCmd` | `CON_AddCommand("killmenu", 0x443130, 0)` | **U** |
| `0044cba0 OVL_Create` | `ovl_man.c` assert at `0x39` | **R** — bare module string; no behaviour-naming literal, no registration, no name-bearing installation |
| `0044d030 OVL_DrawList` | `ovl_man.c` assert at `0x18e` | **R** — same; `renderer-audit.md` already demoted this exact function to `G` on the same string |
| `0044d190 OVL_SortList` | `Over max overlays` + sort body | **P** — the literal names the overlay cap, not the function; under the strict bar it is `G` |

**Precise finding on the draft's claim:** "each rests on a behaviour-naming literal, a `CON_AddCommand` binding, or a call-graph installation — never a bare `__FILE__`" is **false for 2 of 6** (`OVL_Create`, `OVL_DrawList`). `OVL_SortList` has a literal but not a self-name; `MNU_Draw` has a call-graph installation but not a §0.4-valid anchor. Under the project's settled bar (console-audit/renderer-audit/resource-zone-audit) the honest tally is **2 V / 50 G**; at most 3 if call-graph installation is formally accepted.

### 8.3 Scope claims

* `0x416fa0` is **not** a menu.csv row; it appears only in the SB_Init comment as a deliberate exclusion (netcode.csv owns it). **Confirmed.**
* `0x443fc0` is **not** a menu.csv row; the draft only cites renderer.csv's `VID_EnumModes` for the Choose Mode callback. **Confirmed.**
* No `CON_*` rows in menu.csv (only `SC_*`). **Confirmed.**
* Cross-CSV address overlap: only `0044d030`, and it is explicitly flagged (`renderer.csv` now says `SUPERSEDED_OVL_ConsoleBegin`). No silent divergence. But the **grade** still diverges: renderer-audit says `G`, menu.csv says `V`.

---

## 9. Requested corrections, ranked by port impact

1. **Fix the input model (high).** `MNU_Responder` returns `1` on its default path: it consumes every key except `0x7e` (`~`), not just recognised keys. The console `CON_KeyboardInput` returns `0` when a menu is up (`0x42dc30` → `0x42e213 xor al,al`), so it yields; Escape is not the block. Replace §5's "returns 1 for every key it recognises; unrecognisable keys fall through" and the "Escape consumed ⇒ console cannot open" causality. In-game, the console does not bail and `~` passes through — qualify the absolute claim.
2. **Swap the two text-helper identities (high).** `0x439ac0` is the **string-width measurer** (`FUN_00439ac0` returns accumulated glyph advances; callers `CON_BlinkCursor`, `MNU_Draw`, `MNU_DrawRemap`). `0x43e4c0` is a **clamped blink/animation frame index** (`clamp(int(math(t)/period),0,count-1)`). Rewrite §8 and the `DR_StringWidth` / `DR_DrawStringClipped` rows. Title centring uses the **overlay width**, not the measured string; the width function is used for value/cursor placement.
3. **Fix `OVL_Service` (high).** It is not "1 px/tick, no easing curve". Step = `±max(1, ftol((signed +0x28) × frame_dt))`; with flag `0x10` clear (all menu overlays, flags `0x08`) it uses `pow(0.4 or 0.5, elapsed/distance)` (disasm `0x44ce12`); flag `0x10` set selects the constant-speed path (`0x44cd3f`). Flag-bit-1 overlays also jitter via CRT `rand` `0x4aed40`. This changes the slide feel and the port's animation model.
4. **Fix the overlay field semantics (high/medium).** `OVL_MoveTo` writes base `+0x18/+0x1C`, signed step rates `+0x28/+0x2C = ±ftol(+0x20/+0x24)`, and float distances `+0x38/+0x3C = target−current`; it does **not** write current `+0x00/+0x04` or any timestamp. `OVL_Create` also initialises `+0x20/+0x24` to `100.0`. `0x44d540` is `OVL_RecalcSize` / `FitToGraphic` (max frame extents into `+0x08/+0x0C/+0x10/+0x14`), not a shutdown.
5. **Fix the menu tree (medium/high).** Main → **Choose Protocol `0x4F9B90`** → runtime protocol rows → `0x4FBB68`; add **Dedicated Server** (`0x4FDB40`, cb `0x4442d0`) as Multiplayer item 2. Delete "Choose Protocol … not the main tree".
6. **Re-grade the six `V` rows (medium process, low runtime).** At minimum demote `0044cba0 OVL_Create` and `0044d030 OVL_DrawList` to `G`: both anchors are the bare `ovl_man.c` module assert, and `renderer-audit.md` had already demoted `0x44d030`. Either amend §0.4 to admit call-graph installation (then keep `MNU_Draw` with that stated rule) or demote it too. Reconcile `Over max overlays`/`OVL_SortList` with the strict "self-naming" bar. State the honest tally (2 V, or 3 with the broadened rule).
7. **Fix the three misnamed behaviours (medium).** `0x445510` = Host Options item/level updater, not `MNU_FormatValue`; `0x443050` = range check + draw-colour select, not `MNU_DrawSlider`; `0x442ab0` reads item`+0x18` into a caller buffer and does not emit `String too long` (that check is in `0x440ba0`/`0x441100`).
8. **Fix `SB_Init` inventory (medium).** `0x41c1e0` is **1621 B, 1 caller** (`0x416fa0`), not 1691 B/2. Sort keys are `0x64–0x6C`; the flag-only overlay is `(x=0x41, y=0, z=0x63)`, not "z 0x41". `OVL_SetScale` gets hard-coded `200/400/250`, not the cvar; `0x41bfb0` registers `sb_speed` and `0x41cae0` applies it.
9. **Close §11's open question.** `+0x20/+0x24` are the per-axis **slide speed** consumed by `OVL_MoveTo` (`flds +0x20/+0x24`), with `OVL_Create` default `100.0`, `SB_Init` `200/400/250`, and `MNU_InitMenu` `900.0`. `sb_speed` therefore sets statbar panel slide speed; the `sb_ = statbar` ruling is not just object identity, it is mechanically confirmed. Fix the "third caller is `0x440ba0`" slip (`0x441100`).
10. **Narrow the record arithmetic (low).** Record array ends at `0x513988`, not `0x513C08`; `MENU.TXT` has 138 entries, not 136; runtime-populated menus are 5, not 6; Credits is not one of them; the overlay cluster has 22 functions, 21 named; the bind-name stride is `0x32`, not `0x50`.
11. **Scope the x87 statement (low).** Keep the correct 64-bit/nearest conclusion, but note the second `OVL_DrawList` site `0x421520` (map-load screen) and the `DAT_00692720` software gate on the bracket open. Correct "neither overlay entry point is inside the world render" if `OVL_SetClipRects` is counted as an entry point — it is inside `R_RenderFrame` but before the bracket.
12. **Fix the `0x44d030` renderer-row status (low).** It is already `SUPERSEDED` in renderer.csv; remove the future-tense "should be superseded" from §11 and note that `renderer-audit.md` had already demoted it to `G`, so the re-grade to `V` in menu.csv is the remaining conflict.

---

## 10. What survives (do not re-litigate)

* 17 static `menu_t` records at `0x4F1C30 + i·0x1FD8`; `MAXITEMS=35`; header/item offsets and the no-gap tiling.
* All seven item-type semantics, with real shipped examples for each.
* The `.MNU` negative result: 0 files ship; `MnuGen` is a content-pipeline compiler; `STATUS.ME` is Multi-Edit config; no runtime `.MNU` loader was found.
* The x87 bracket: `0x486a85`→`0x486aaf`, five world/entity passes only, `0x486ab9` single `ret`; `0x47e380` forces 64-bit/nearest; menu/overlay drawing is outside and therefore IEEE-64/near.
* The `sb_speed` correction: `0x44d480` is an overlay setter, `0x41cae0` drives the nine statbar overlays, `sb_` = statbar. The open consumer question is now answered (`OVL_MoveTo`).
* The 50-overlay cap is a log-only check followed by an unchecked copy into `int local_c8[50]`; it is a latent stack overflow but **not reachable** with the 34 shipped overlay objects.
* `OVL_DrawList` (not `OVL_ConsoleBegin`) is the whole-list drawer; the behavioural supersession of `renderer.csv`'s old name is correct.

---

## 11. Open questions answered

| §13 question | Answer |
|---|---|
| 1. What reads `+0x20/+0x24`? | `OVL_MoveTo 0x44d280` (`flds +0x20/+0x24` → `±ftol` into `+0x28/+0x2C`); `OVL_Service` consumes `+0x28/+0x2C × frame_dt`. |
| 2. Who writes `menu+0x18` flags / `+0x1C` first-visible? | `+0x1C` is written by the arrow-key paths in `MNU_Responder` (cases `2.42425e-43`/`2.45227e-43`), which also wrap/scroll `+0x08`. `+0x18` flags are static in the shipped records; no runtime writer found. |
| 3. `0x442cb0` vs `0x4423a0` | Remap drawer `0x442cb0` draws item label (`item+0x18`) + `command[100]` (`item+0x80`, the bind name) + blink cursor; generic `0x4423a0` draws title/rows/sliders and the `|Full Screen|`-style choice decoration. |
| 4. Six runtime menus | Five: Save, Load, Choose Session, Choose Protocol, Choose Mode. Credits is not one. |
| 5. Flag `0x10` gate `0x4af5c0` | `0x4af5c0` is CRT `pow`; flag `0x10` selects constant-speed vs pow-eased slide. |
| 6. `0x44d540` | `OVL_RecalcSize`/`FitToGraphic`: max frame extents → `+0x08/+0x0C` and `+0x10/+0x14`. |
| 7. `.mtx` sources | None in the repository or shipped tree; none in the demo ISO. |
| 8. `0x415c10` / `0x445200` | Not menu-owned: `0x415c10` = scripted-camera dispatcher (bails on menu); `0x445200` = help overlay handler (`DAT_00528824`). |

---

## 12. Verdict summary

* **Structural:** 17 records, layout, item types, `.MNU` negative, x87 scope, overlay cap mechanism — **hold**.
* **Descriptive:** input capture, slide animation, text-helper roles, menu tree, and several name rows — **do not hold**.
* **Name integrity:** the 6-V claim is overstated; 2 rows rest on the exact bare-`__FILE__` anchor class the project has demoted, including `0x44d030` which `renderer-audit.md` already demoted. Honest tally: **2 V / 50 G** (or 3 with an explicit call-graph rule).
* **Port-critical corrections:** (1) menu is a near-total key grab and the console yields; (2) `0x439ac0` = string width, `0x43e4c0` = blink frame; (3) `OVL_Service` = speed×dt + pow/rand, not 1 px; (4) `OVL_MoveTo` field semantics / `+0x20/+0x24` speed; (5) Choose Protocol/Dedicated Server tree.
