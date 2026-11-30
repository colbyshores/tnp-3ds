# Menu, overlay and HUD shell — `tnp.exe` (Vampire engine)

**Date:** 2026-11-30
**Target:** `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`, ImageBase `0x400000`).
**Workspace:** `~/tools/ws/tnp_snapshot_v2` (read-only snapshot, Ghidra 12.1.4). Inspection only —
`decomp/{tnp_decompiled.c,functions.csv,calls.txt,strings.txt,data_symbols.txt}` plus a byte-level read
of the `.rdata`/`.data` sections of the PE for the static menu records. No `retrokit analyze` / `names` /
`reexport` was run; nothing was applied to the live workspace.
**Evidence standard:** PROJECT-SPEC §0.4. `V` = anchored by an embedded log/assert string that names the
function, or by a name-registration site that binds a literal to that exact address; `G` = derived from
call graph, control flow and arithmetic. `confirmed` / `probable` / `hypothesis` are used for prose claims.
**Companion:** `analysis/renderer.md` + `verification/renderer-audit.md` (frame loop, x87 bracket,
`DR_DrawFont`, `DR_PtrFromAnimIndex`), `analysis/console-config.md` (cvar/command plumbing,
`CON_FindVariable` `0x42fb60`, `CON_SetVariableValue` `0x42fbb0`, `CON_StuffCmd` `0x42ed10`,
`CON_KeyboardInput` `0x42db80`, `CON_Draw` `0x42f320`), `analysis/map-geometry.md`.
**Names are proposals only** — see `names/menu.csv`.

---

## 0. Headline findings

1. **There is no menu *structure* file — but there IS a menu *text* file.** Corrected by
   `verification/menu-audit.md`: the draft's headline overreached. Menu **structure** is compiled in (17 static
   `menu_t` records at `0x4F1C30 … 0x5119B0`, each `0x1FD8` bytes. No `.MNU` file ships in the game tree
   and no code path in `tnp.exe` reads one (§3). This is the single most load-bearing negative result in
   the subsystem: a port needs a menu *compiler/loader* only if it wants the shipped `.mtx` sources; to
   reproduce the shipped game it needs the 17 records, which are already in the binary.
2. **`mnu_man.c` and `ovl_man.c` are two different modules with a strict layering.** `ovl_man.c` is a
   generic positioned/clipped/animated overlay list; `mnu_man.c` is a menu model that owns exactly one
   overlay each and registers itself as that overlay's draw callback. The menu module never touches the
   overlay list directly — it goes through 14 one-line setters (§6).
3. **The x87 rounding bracket is *not* opened or closed by any overlay or menu code.** It is opened at
   `0x486a85` and closed at `0x486aaf` inside `R_RenderFrame` (`0x486670`), immediately before that
   function's single `ret`. Overlay drawing runs in `VP_Frame`'s "Before Blit" section, entirely outside
   the bracket (§7).
4. **`console-config.md`'s `sb_speed` description is wrong.** `0x44d480` is an overlay field setter and
   `0x41cae0` applies the cvar to the nine **statbar overlays**, not "nine sound-buffer structures".
   `sb_` = statbar. Ruling and evidence in §11.
5. **Menus capture input ahead of the player-input handler but behind the console**, via a
   first-consumer-wins chain in `0x43aea0` (§5).

---

## 1. Module split, clustering method, and its failure mode

### 1.1 Method

Two functions carry a `__FILE__` literal: `mnu_man.c` (`0x4423a0`, `0x442cb0`) and `ovl_man.c`
(`0x44cba0`, `0x44d030`, `0x44d540`). Those five are the only hard anchors. Everything else was assigned
by expanding outward from them along four independent axes and requiring **at least two** to agree:

| Axis | What it gives | Example |
|---|---|---|
| call graph (in/out) | who installs and who is installed | `0x441100` → `0x44cba0` + `0x44d4f0(…, 0x4423a0)` |
| data reachability | the globals a function touches | `DAT_0052b418` (overlay list head) is touched by exactly 7 functions, all in `0x44cb..0x44d5` |
| arithmetic/layout | field offsets that only make sense for one record type | `+0x4c` next-pointer, `+0x44` callback, `*0xE8` item stride |
| caller population | who is allowed to call it | the 14 one-line overlay setters have 1–18 callers, all init/teardown code |

The overlay cluster is `0x44cba0 … 0x44d540` (contiguous, 21 functions). The menu cluster is
`0x440ba0 … 0x4457cd`, plus the `0x4457e0–0x445ca0` bind-conflict callback block, plus the 17 static
records in `.data`. **Corrected by the audit:** the draft cut the cluster at `0x4450ff`, but `0x445510`
(Host Options item logic, already named in `menu.csv`) and the `0x4457e0–0x445ca0` callbacks that call
`0x443aa0`/`0x43b0d0` are plainly `mnu_man.c`. `0x445150` belongs to the console, not here.

### 1.2 The error mode this method has, and where it bit

**Module-level and family-shared strings do not identify a function.** Two concrete instances:

- `mnu_man.c` and `Null menu in overlay` appear in **both** `0x4423a0` and `0x442cb0`. Naming both `V`
  from that string would be the exact mistake that got `V` names demoted in four earlier notes. Only
  `0x4423a0` is `V`, and it is `V` because of a **call-graph** fact — `0x441100` installs it as the draw
  callback for 16 of the 17 menus — not because of the string. `0x442cb0` is `G`, pinned only by being
  installed on the single overlay `0x5285F0`, which is the Remap Controls menu's overlay.
- The reverse mistake also exists in the tree already: a cvar name appearing inside a function is not
  evidence that the function owns the cvar's subsystem. That is how `0x44d480` came to be described as a
  sound-buffer helper (§11).

Corollary adopted for this note: a `V` in `names/menu.csv` requires either a string whose *text* names the
behaviour (`Over max overlays`), or a registration site that binds a literal to that exact address
(`CON_AddCommand("startmenu", 0x443110)`), or a call-graph installation fact. Never a bare `__FILE__`.

---

## 2. The menu database

### 2.1 Container geometry — `confirmed`

`0x440ba0` (`MNU_Init`) calls `0x441100` (`MNU_InitMenu`) exactly 17 times, on
`0x4F1C30, 0x4F3C08, 0x4F5BE0, 0x4F7BB8, 0x4F9B90, 0x4FBB68, 0x4FDB40, 0x4FFB18, 0x501AF0, 0x503AC8,
0x505AA0, 0x507A78, 0x509A50, 0x50BA28, 0x50DA00, 0x50F9D8, 0x5119B0`.

Those addresses are uniformly spaced by **`0x1FD8` = 8152 bytes**. Solving `0x20 + N·stride = 0x1FD8`
against the observed item stride `0xE8` gives `N = 35` exactly, with no remainder. So:

```
menu_t   : 0x20 header + 35 items × 0xE8 = 0x1FD8   (MAXITEMS = 35)
total    : 17 × 0x1FD8 = 138,584 bytes, contiguous, 0x4F1C30 .. 0x513988
           (audit correction: the draft's end was 0x513C08, which overshoots by 0x280)
```

The earlier hypothesis in this pass — that the `0x1FD8` spacing was an alignment artifact and the real
record was smaller — was **wrong** and is retracted. The spacing *is* the record size; the apparent
"alternating `0x6C`/`0x7C` item stride" that motivated it was the `+0x7C` submenu pointer and `+0x80`
command field of successive `0xE8`-strided items being read as if they were record starts.

### 2.2 `menu_t` header — `confirmed`

| Off | Field | Evidence |
|---|---|---|
| `+0x00` | `u32 title_string_id` | `0x4F1C30` = 5 = `"Take No Prisoners"` in `TEXT/MENU.TXT` |
| `+0x04` | `u32 item_count` | bounded by `MNU_Responder` (`if (menu[4] < 1)` special-cases the empty menus) |
| `+0x08` | `u32 selected_index` | `MNU_Responder`: `iVar10 = menu[8] * 0xE8` |
| `+0x0C` | `ovl_t *overlay` | every dereference goes through an `ovl_man` setter |
| `+0x10` | `menu_t *parent` | written by `MNU_Push`, read by the Escape path (§4) |
| `+0x14` | `void (*)(menu_t *)` open callback | called unconditionally at the top of `MNU_Push` |
| `+0x18` | `u32 flags` | `0x24`/`0x44`/`0x4c`/`0x98` observed |
| `+0x1C` | `u32 first_visible` | scroll offset, read by the drawer |
| `+0x20` | `item_t items[35]` | — |

### 2.3 `item_t` — `confirmed`

`0xE8` = 232 bytes, and the layout closes exactly: two 100-byte character arrays plus a callback.

| Off | Field | Evidence |
|---|---|---|
| `+0x00` | `u32 label_string_id` | all values resolve in `TEXT/MENU.TXT`; `0` = no label |
| `+0x04` | `u32 type` | switch in `MNU_Responder` on `menu + sel*0xE8 + 0x24` |
| `+0x08` | `u32 flags` | bit 0 = greyed ("Not available"), bit 6 = "Available in full product", bit 5 = editable text, bit 4 = has value bar |
| `+0x0C` | `s32 value` | — |
| `+0x10` | `float min` | float bit patterns (`0x3F800000` = 1.0) |
| `+0x14` | `float max` | `0x3F800000`, `0x3F000000` = 0.5, `0x40400000` = 3.0 |
| `+0x18` | `char label[100]` | runtime-filled; `String too long` is the >99 check |
| `+0x7C` | `menu_t *submenu` | read as `menu + sel*0xE8 + 0x9C` |
| `+0x80` | `char command[100]` | `CON_StuffCmd(item+0x80)` for actions, `CON_FindVariable(item+0x80)` for value items |
| `+0xE4` | `void (*)(menu_t *)` item callback | called as `cb(menu)` |

`0x18 + 100 = 0x7C` and `0x80 + 100 = 0xE4` — the two buffers and the callback tile the record with no
gap. That closure is what makes the layout `confirmed` rather than probable.

### 2.4 Item types — `confirmed` from the activation switch

| Type | Meaning | Activation behaviour |
|---|---|---|
| 0 | action / submenu | play `MenSelct`; `CON_StuffCmd(command)` if non-empty; call item callback; `MNU_Push(submenu)` if non-null |
| 1 | toggle | play `MenSlidr`; `CON_FindVariable(command)` then `CON_SetVariableValue(var, (now != 0))` — i.e. flip the cvar |
| 2 | float slider | min/max are floats; `command` names the cvar written |
| 3 | text entry | sets text-entry mode `DAT_00528830`, seeds the edit buffer, printable keys append, `127` (backspace) truncates, `13` (Enter) commits via the item callback |
| 4 | choice cycle | cycles a value through a `|`-separated choice list (`|Full Screen|`, `|Windowed|`, `Emulated|`, `Filtered|`) |
| 5 | key bind | sets bind-capture mode `DAT_00528820`; next key is compared against the bind-name table at `0x6D94A0` (`"+forward" + i*0x50`), conflict prompts `Key already in use. Still wish to proceed? (y/n)`, then the bind is written and the Remap menu refreshed |
| 6 | integer spin | float-typed min/max (`RULE_SCORELIMIT`, `RULE_TIMELIMIT`) |

### 2.5 The full tree — `confirmed` (dumped from the binary, labels resolved via `TEXT/MENU.TXT`)

```
Take No Prisoners            0x4F1C30  7 items  cb 0x443420  ovl 0x528738
├─ Single Player             0x4F3C08  4        cb 0x4432E0   items: RULE_SKILL 0..3 (Recruit/Mercenary/Commando/Legionnaire)
├─ Multiplayer               0x4FBB68  3        cb 0x4432F0
│  ├─ Host Game              → Choose Game      0x4FDB40  6   RULE_NETGAME 1..6 (Kill at will/Strike Force/Assassin/Arsenal/Capture Crystal/Stockpile)
│  │  └─ Host Options        0x4FFB18  12       cb 0x443950  Start; Level; Play Until (score) RULE_SCORELIMIT;
│  │                                              Play Until (minutes) RULE_TIMELIMIT; Zoners RULE_MONSTERS; Skill;
│  │                                              Handicap; Team Play RULE_TEAMMODE; Team; Respawning RULE_RESPAWN;
│  │                                              Host Name `hostname`; Player Name `name`
│  └─ Join Game              → Choose Session   0x503AC8  0   cb 0x443840 (runtime-populated)
│     └─ Join Options        0x501AF0  4        Start; Player Name `name`; Team; Handicap
├─ Save Game                 0x4F5BE0  0        cb 0x443440 (runtime-populated)
├─ Load Game                 0x4F7BB8  0        cb 0x443740 (runtime-populated)
├─ Options                   0x505AA0  3
│  ├─ Controls               0x507A78  7        Joystick JOYSTICK; X/Y Sensitivity JoySensitivityX/Y (sliders);
│  │                                              Mouse MOUSE; X/Y Sensitivity MouseSensitivityX/Y
│  │  └─ Remap Controls      0x509A50  30       cb 0x443AA0, drawer 0x442CB0, flags 0x98
│  │                            Reset to Defaults + 29 type-5 bind rows (Forward … Scores)
│  ├─ Audio                  0x50BA28  6        MIDI MIDI_ACTIVE; MIDI Volume MIDI_VOLUME; CD CD_ACTIVE;
│  │                                              CD Volume CD_VOLUME; SFX SND_ACTIVE; SFX Volume SND_VOLUME
│  └─ Video                  0x50DA00  6        cb 0x444820
│     └─ Choose Mode         0x50F9D8  0        cb 0x443FC0 (= VID_EnumModes, renderer.csv)
└─ Credits                   0x5119B0  0        flags 0x4, page-scroll only
   (Choose Protocol          0x4F9B90  0        cb 0x443DA0)
```

> **Corrected by `verification/menu-audit.md` — the tree above is wrong in two places.** Main menu item 1
> (Multiplayer) has `submenu = 0x4F9B90`, i.e. **Choose Protocol is the first hop of the static chain**
> (Main → Choose Protocol → Multiplayer), not a side path outside the main tree. And `0x4FBB68` has **3**
> items, not 2: item 2 is **Dedicated Server** (`id 26`, submenu `0x4FDB40`, cb `0x4442d0`), which the draft
> omitted entirely. `0x443DA0` writes `item+0x7c = &DAT_004FBB68` for the runtime protocol rows.

Video Options items bind `GAMMA`, `BRIGHTNESS`, `CONTRAST` as sliders and `Blit Overlays` as a choice.

### 2.6 Label resolution — `confirmed`

`0x480300` (`SC_LoadStringTables`, called from `VP_Init`) opens `text\menu.txt`, `text\credits.txt`,
`text\pdd.txt`, `text\pddarmor.txt`, `text\pddenemy.txt`, `text\pdditem.txt`, `text\pddlink.txt`,
`text\pddweap.txt`. `0x480970` (`SC_GetTableString(table, id)`) returns the label and errors
`bad string id requested: file:%d id:%d`. `unpacked/TNP/TEXT/MENU.TXT` contains **138** entries (audit correction), max id 138;
every `label_string_id` and `title_string_id` in the 17 records resolves against it. The PDD tables are
the statbar's dossier text, which is why they are loaded by the same call.

Menus with `item_count == 0` (`Save Game`, `Load Game`, `Choose Session`, `Choose Protocol`, `Choose
Mode`, `Credits`) build their items at runtime inside their open callback — the static record reserves
all 35 slots regardless.

---

## 3. The `.MNU` verdict — a scoped negative result

Each part is stated with its own evidence, because the parts are not equally strong.

| Claim | Confidence | Evidence |
|---|---|---|
| `MnuGen` compiles `.mtx` → a binary `.mnu` | **confirmed** | `research/notes/mtools-TOOLS.DOC.extract.txt`: `MnuGen` "compiles `.mtx` to `.mnu`", "used by MageSlayer". `research/sources/mtools/MNUGEN.EXE` strings carry version `1.2` and parser diagnostics `Excessive menu count`, `Excessive choice count`, `Unexpected parameter type`, `Unexpected end of file` — a compiler for a structured menu source, not a text passthrough. |
| Zero `.MNU` files ship with TNP | **confirmed** | Recursive search of the extracted game tree (`unpacked/`) finds no `.MNU`. The only `.ME` is `unpacked/TNP/TEXT/STATUS.ME`. |
| `STATUS.ME` is not menu data | **confirmed** | Its first line is `@MULTI-EDIT VERSION 7.0` followed by editor settings. Multi-Edit was a contemporary Windows text editor; the file is the tool's own configuration that happened to ship in `TEXT/`. No game code reads it. |
| `tnp.exe` contains no `.MNU` loader | **confirmed (as far as string evidence reaches)** | No `.mnu` / `.MNU` literal appears in `strings.txt` for the TNP binary, and no `RES_FindResource` / `VPK_LookupFile` / `DISK_Open` call site takes a menu-file name. The menu-asset loads in `0x440ba0` are exclusively `.sfd` fonts/sprites plus the five menu sounds. |
| The shipped menus are the 17 static records | **confirmed** | §2.1: `0x440ba0` initialises exactly those 17 addresses; nothing in the menu module opens a file. |
| Therefore TNP does not use the `.MNU` format | **probable, not confirmed** | The gap is that a loader with no distinctive string could in principle exist. What makes it improbable rather than merely unproven: the static records are *fully populated* — titles, string ids, types, cvar names, submenu pointers and per-item callbacks all filled — and `0x441100` consumes them as-is at `VP_Init`. There is no slot in the init path where a file would be read into them, and no code writes those fields at runtime. |

**Practical consequence.** The `.mtx`→`.mnu` toolchain is a *content-pipeline* artifact of the engine
family, not a runtime dependency of this game. A port that wants to reproduce the shipped game does not
need it. A port that wants to accept the original designers' `.mtx` sources does.

---

## 4. Menu stack, push/pop, and how a selection becomes a command

### 4.1 Stack — `confirmed`

`DAT_006d8DF8` is the current (top) menu. The stack is a **singly-linked parent chain through
`menu_t+0x10`**, not an array.

`0x442F70` (`MNU_Push(menu)`):
1. return if `menu == 0`;
2. call `menu->open_cb` (`+0x14`) if non-null — this is where the runtime-populated menus fill their items;
3. if a menu is already up, `OVL_MoveTo(current->overlay, -width, 100 - height/2)` — the parent is slid
   off the left edge rather than hidden or popped;
4. `menu->parent = DAT_006d8DF8`; `DAT_006d8DF8 = menu`;
5. centre the new overlay (`OVL_SetPos` / `OVL_MoveTo` at `160 - width/2`, `100 - height/2`).

Pop is in `MNU_Responder` on key `27` (Escape): if `menu->parent == 0` the menu is dismissed outright
(overlay moved off-screen, `DAT_006d8DF8 = 0`, `blackandwhite 1` re-issued if `DAT_00528828`); otherwise
the parent's open callback runs, the parent is slid back on-screen, and `DAT_006d8DF8 = menu->parent`.

`0x443130` (`killmenu`) is **not** a pop — it clears `DAT_006d8DF8` outright, abandoning the whole chain.
`0x443110` (`startmenu`) is a guarded push of the main menu, only when no menu is up.

### 4.2 Selection → command/cvar — `confirmed`

Three independent mechanisms, all keyed off the selected item:

| Mechanism | Site | Example |
|---|---|---|
| **command string** | `CON_StuffCmd(item+0x80, 0)` | main-menu `Quit` → `"QUIT"`; skill items → `"RULE_SKILL 2"`; game-type items → `"RULE_NETGAME 4"` |
| **cvar write** | `CON_FindVariable(item+0x80)` + `CON_SetVariableValue` | toggles/sliders: `MOUSE`, `GAMMA`, `MIDI_VOLUME`, `MouseSensitivityX`, `RULE_TEAMMODE`, `hostname`, `name` |
| **item callback** | `(*(item+0xE4))(menu)` | per-item C logic, e.g. the `Start` items in Host/Join Options |

So the `command[100]` field is overloaded: for type 0 it is a **console command line**, for types 1/2/4/6
it is a **cvar name**. That overloading is why the same offset is passed to both `CON_StuffCmd` and
`CON_FindVariable` in different branches.

Menu sounds are resolved once at init: `MenSelct`→`DAT_006d8DF4` (type-0 activation),
`MenSlidr`→`DAT_006d8E00` (type-1 toggle), `MenToggl`→`DAT_006d8DFC` (Escape/push),
`Click`→`DAT_006d8E0C` (text-entry keystroke), `MenUpDwn`→`DAT_006d9460`.

---

## 5. Input path and capture boundary — `confirmed`

`0x43AEA0(key, down)` is the key dispatcher (called from `WinMain` and six window/input callbacks). It
drops `key < 0 || key > 0xFF`, handles `0xB6` as an AltGr latch (`DAT_006DA170`), remaps through
`DAT_006DA040`, and looks up the bound action name in the per-key table at `DAT_006D94A0`.

On **key-down** it runs a first-consumer-wins chain and returns on the first non-zero:

```
0x41EDD0   chat / say capture
0x415C10   scripted-camera / cutscene dispatcher over DAT_00525214/0x525218 — returns 0 when a menu is up
0x445200   help-screen handler (sprites\help%d.sfd, DAT_00528824, OVL_*Flags on 0x528640)
0x42DB80   CON_KeyboardInput      ← console owns the keyboard while open
0x441220   MNU_Responder          ← menu
0x41DAD0   CL/player input (3831 B)
```

On **key-up** it takes the bound name, rewrites the leading `+` to `-`, and `CON_StuffCmd`s it — the
standard Quake-lineage `+forward` / `-forward` press/release pair.

**Capture semantics — corrected by the audit: the menu is a near-total keyboard grab.** The draft said
unrecognised keys fall through to the player. They do not. In `MNU_Responder`, **every path returns 1**
(`default` tail `switchD_00441817_caseD_e: return 1;`) except two: `menu == 0`, and key `0x7e` (`~`,
decoded `1.76564e-43`), which alone returns 0. So while a menu is up the player sees **only the tilde**.
Relatedly, "behind the console" is only lexical: `0x42dc30` **explicitly returns 0 when a menu is up**
(`0x42e213 xor al,al`), so the console yields to the menu rather than losing a race with it. Two modal sub-modes widen that: text-entry mode
(`DAT_00528830`) swallows all printable keys plus backspace/Enter, and bind-capture mode
(`DAT_00528820`) swallows the next key unconditionally so a bind can be rebound to anything. Escape is
consumed by the menu whenever a menu is up, so the console cannot be opened over a menu.

Note the decompiler artifact: key codes are integers passed in a float slot, so they decompile as
denormals — `27` → `3.78351e-44`, `13` → `1.82169e-44`, `127` → `1.77965e-43`. Read the bit pattern, not
the float.

---

## 6. Overlay manager (`ovl_man.c`) — `confirmed`

One global: `DAT_0052b418` = head of a singly-linked list, linked at `+0x4C`. Exactly seven functions
touch it.

| Off | Field | Writer |
|---|---|---|
| `+0x00` / `+0x04` | current x / y | `0x44D2F0` SetPos, `0x44CD10` Service |
| `+0x20` / `+0x24` | **signed slide-rate x / y, consumed as `±ftol(rate)` — not timestamps** (audit correction; this is what `sb_speed` writes) | `0x44D460` MoveTo, `0x44CD10` Service |
| `+0x08` / `+0x0C` | width / height (graphic frame size) | `0x44CBA0` Create, `0x44D4A0`, `0x44D4B0` |
| `+0x10` / `+0x14` | content size (clip extent) | `0x44CBA0`, `0x44D520` SetContentSize (also sets flag `0x40`) |
| `+0x18` / `+0x1C` | base (target) x / y | Create, **MoveTo writes these, not current x/y**, SetPos |
| `+0x20` / `+0x24` | two floats — scale/rate | `0x44D480` SetScale (§11) |
| `+0x28` / `+0x2C` | time x / y last changed | `0x44D280`; read by `0x44D460` HasMoved |
| `+0x30` | **sort key (z-order)** | `0x44D510` SetSortKey → re-sort |
| `+0x34` | **flags** | `0x44D4C0` SetFlags, `0x44D4D0` ClearFlags, `0x44D4E0` GetFlags |
| `+0x38` / `+0x3C` | last x / y delta | `0x44D280` |
| `+0x40` | **context pointer** (the `menu_t` for menu overlays) | `0x44D500` SetContext |
| `+0x44` | **draw callback** `(x, y, overlay)` | `0x44D4F0` SetDrawFunc |
| `+0x48` | graphic resource handle (`-1` = none) | `0x44CBA0`, `0x44CCF0` SetGraphic |
| `+0x4C` | next | `0x44CBA0` / `0x44CCA0` |

Flag bits observed: `0x02`/`0x04` select the blitter variant in `OVL_DrawList`; `0x08` = virtual
320×200 coordinate space; `0x10` = animation gated by `0x4AF5C0`; `0x20` = no graphic; `0x40` = has clip
rect; `0x80` = disabled/not drawn.

**Sort and cap.** `0x44D190` (`OVL_SortList`) counts the list, prints `Over max overlays` above **50**
entries, then insertion-sorts ascending by `+0x30`. It is called from Create, Destroy and SetSortKey, so
the list is always sorted and draw order equals z-order.

> **Audit ruling on the cap:** the unchecked `local_c8[50]` copy is real, but the cap is **unreachable with
> shipped content** — only **34 distinct overlays** exist across all menus, statbar and help. It is a latent
> defect to fix in a port, not a live crash.

**Draw.** `0x44D030` (`OVL_DrawList`) walks the list, skips `0x80`, culls against the screen (or the
fixed 320×200 space under flag `0x08`), blits the frame through the flag-selected blitter, then calls
`+0x44`. **This is the function renderer.csv calls `OVL_ConsoleBegin`** — see §11.

**Animation — corrected by the audit: this is not a 1 px step.** `0x44CD10` (`OVL_Service`) moves at
**speed × dt**: `0x44cd3f` does `fildl +0x28; fmuls DAT_006bc684 (frame dt); call __ftol`, clamped to ±1.
With bit `0x10` clear — which is every menu overlay, they use flags `0x08` — `0x44ce12` applies a **power
curve ease-out**: `fldl 0.4/0.5; fildl elapsed; fdivs +0x38; call pow; fildl +0x28; fmulp; fmuls dt`,
i.e. `pow(elapsed/duration, 0.4) × speed × dt`. At rest with flag bit 1 set it also **jitters via CRT
`rand` (`0x4aed40`)**, which the draft omitted. A port that reimplements this as a linear step will not
reproduce the feel.

**Clip.** `0x44D310` (`OVL_SetClipRects`) installs a clip rect per overlay with flag `0x40`, mapping
through `1/320` and `1/200` under flag `0x08`. Called once, from `R_RenderFrame`.

**Consumers.** 9 `OVL_Create` sites: `0x440BA0` (17 menu overlays), `0x41C1E0` (9 statbar overlays + 1
flag-only), `0x416FA0` (1×1 disabled overlay `0x5252F8`, draw cb `0x418B40`), `0x417E60`, `0x417F90`,
`0x418500`, `0x47D4E0`, `0x47DE60`, `0x441100`.

---

## 7. Draw order within the frame — `confirmed`

`VP_Frame` (`0x480A10`, named in renderer.csv). Profile markers are `NET_FrameMark` (`0x4493D0`) with a
name string and `0x47ECA0(id, begin/end)` with a numeric id.

```
VP_Frame
 ├─ "DemoCmds" / "Input"
 ├─ CL_Update / SV_Update
 ├─ [marker 1] OVL_Service (0x44CD10)              ← overlay animation, early
 ├─ "Before Render"
 │   └─ (in-level, not recording) [marker 6] 0x476390 ; HUD_ComposeFrame (0x48BD30)
 ├─ [marker 0] R_RenderFrame (0x486670)            ← the x87 bracket lives here
 ├─ 0x449D00, fps / actor-count readouts
 ├─ "Before Blit"
 │   ├─ [marker 1] ANIM_TickFrames (0x415C70), thunk 0x4A47A0
 │   ├─ if no menu up  → OVL_DrawList (0x44D030) ; CON_Draw (0x42F320)
 │   ├─ if menu up     → CON_Draw (0x42F320)    ; OVL_DrawList (0x44D030)
 │   ├─ CON_BlinkCursor (0x42F720)
 │   └─ CON_RunFrameCommands (0x4302E0)
 └─ "AfterBlit"
```

`R_RenderFrame` is called exactly once per frame, under marker 0, and `OVL_DrawList` runs after it has
returned. `OVL_Service` runs well before it. Neither overlay entry point is inside the world render.

The swap is the interesting part: **when a menu is up, the console text is drawn first and the overlay
list — which contains the menu — on top of it.** When no menu is up, the order is reversed so console
text sits above the statbar overlays. That ordering behaviour is only coherent if `0x44D030` draws the
whole overlay list, which is the direct evidence behind the §11 ruling.

### 7.1 The x87 bracket — explicit answer

`verification/renderer-audit.md` settled that the FPU control-word bracket is `0x486A85 → 0x486AAF`
inside `R_RenderFrame` (`0x486670`), which has a single `ret` at `0x486AB9`, and that the end wrapper
`0x47E380` forces the CRT default (`PC` = 64-bit, `RC` = round-nearest) rather than restoring the
previous control word.

**The overlay does not terminate that bracket, and never touches it.** In the decompiled body of
`0x486670` the call order is:

```
line 36   R_SetupView        (0x484640)   ← outside, before
line 77   OVL_SetClipRects   (0x44D310)   ← outside, BEFORE the bracket opens
line 94   R_BuildVisibleSet  (0x486B90)   ← outside, before
line 155  FUN_0047E360                    ← bracket OPEN  (0x486A85)
line 156  R_RenderWorld      (0x483230)
line 158  R_DrawEntities     (0x486AC0)
line 159  R_DrawSprites      (0x48CA50)
line 160  translucent        (0x493970)
line 161  VP_DrawPlayerOverlay (0x487050)
line 162  FUN_0047E380                    ← bracket CLOSE (0x486AAF)
line 163  return                          ← 0x486AB9
```

The bracket is opened and closed by two adjacent calls with nothing between them but the five world/entity
passes. `OVL_SetClipRects` runs at line 77, strictly before the open. `OVL_DrawList` — the function that
actually draws overlays and menus — runs in a *different function* (`VP_Frame`), after `R_RenderFrame`
has returned and therefore after the control word has already been reset.

**Consequence for the port:** all menu and overlay drawing executes under the restored default control
word (64-bit mantissa, round-to-nearest), *not* under 24-bit/chop. The audit's warning that the error
budget must be set against 24-bit/chop applies to the rasterisers only. Menu text layout, slider
geometry and the `1/320` / `1/200` clip scaling in `OVL_SetClipRects` are all round-to-nearest and can be
ported with ordinary IEEE arithmetic. This note is consistent with the settled audit fact and does not
reopen it.

---

## 8. Font and text layout above `DR_DrawFont` — `probable`

`DR_DrawFont` (`0x438F10`, renderer.csv) is the leaf. The menu/statbar layer above it adds four things:

| Addr | Role | Evidence |
|---|---|---|
| `0x480970` | string-id → `char *` (`SC_GetTableString`) — **renamed from `SC_GetString`**, which belongs to the zero-arg script-token getter at `0x475050` (console) | 23 callers, overwhelmingly menu and statbar drawers |
| `0x439AC0` | **the real string-width measurer** (`DR_StringWidth`) | **Roles were swapped in the draft.** `FUN_00439ac0` loops the characters, looks up glyph advances and returns the accumulated width; it does **no blit**. Callers are exactly the three text-width users: `CON_BlinkCursor`, `MNU_Draw`, `MNU_DrawRemap`. Its diagnostics also appear in `0x438ee0`, so they were never a unique anchor. |
| `0x43E4C0` | **frame / blink selector — NOT a width function** | `FUN_0043e4c0(a, period, count)` returns `clamp(int(math(a)/period), 0, count-1)`. `MNU_Draw` uses it to pick the `gunspin.sfd` frame (`0x10` frames) and the text-cursor blink; `MNU_DrawRemap`/`MNU_FormatItemLabel` use it for the cursor blink; `0x421520` uses it for the loading-screen blip. **It never reads a string.** |
| `0x437F70` | draw-colour / palette select | 9 callers, all statbar and menu drawers |
| `0x4368B0` | run-level glyph emitter | called by `DR_DrawFont` and directly by `MNU_Draw` |

Menu fonts are resolved once in `MNU_Init`: `fonts\menufont.sfd` → `DAT_006D8E08` (normal text) and
`fonts\menugray.sfd` → `DAT_006D8DF0` (greyed items). Both drawers read `DAT_006D8E08` for the label and
switch to `DAT_006D8DF0` when item flag bit 0 is set. `fonts\undrline.sfd` supplies the selection
underline, `fonts\tnplogo.sfd` the title art, `sprites\help.sfd` the help strip.

Layout pipeline per drawer call: resolve title id → `SC_GetTableString` → centre at **the overlay's own
width** (`local_194 = (param_3[8]>>1)+param_1`) — **not** a measured string width, corrected by the audit;
for each visible item `MNU_FormatItemLabel` (id → label buffer, append live cvar value) →
`0x439ac0` (width) → draw at the item row; value/choice/slider decoration via `0x443050` (validates min/max and sets colour — it does **not** render
a bar, per the audit); `0x445510` is **Host Options item logic, not a value formatter** (audit: refuted as
`MNU_FormatValue`) and does not belong in this pipeline;
selection bar via `menu+0x08` and `menu+0x1C`.

The statbar uses a different font set entirely (`fonts\pdfntgrn.sfd`, `fonts\pdfntred.sfd`, loaded by
`0x41BFB0`), which is why the same helpers appear in both subsystems with different font handles.

---

## 9. HUD / statbar inventory — `probable`

The in-level HUD is **not** part of `mnu_man.c`. It is a set of overlays plus a dedicated render pass.

- `0x41C1E0` (`SB_Init`, **1621 B, 1 caller** — audit correction) — allocates `notebuffer` (0x640) and `talkbuffer` (0x60E)
  via `MM_Malloc`, then creates **nine** statbar overlays via `OVL_Create`, each with a `.sfd` graphic and
  z-order **0x64–0x6C** plus one flag-only overlay at **x `0x41`, z `0x63`** (audit corrections):
  `pddmid.sfd`, `pddleft.sfd`, `pddright.sfd`, `weapcur.sfd` (×2), `weaplist.sfd`, `itemcur.sfd` (×2),
  `itemlist.sfd`. All get flag `0x08` (virtual coordinates) and a per-panel content size via
  `OVL_SetContentSize` (e.g. `pddmid` 0xCC×0x87, `pddleft` 0x40×0x84, `pddright` 0x3C×0x7B,
  `weaplist` 0x42×0x71, `weapcur` 0x40×0x24/0x40×0x26, `itemlist` 0x3C×0x7B, `itemcur` 0x3A×0x23/0x3A×0x26).
  Draw callbacks include `0x41FB60`, `0x41FC70`, `0x41CE50`, `0x41D090` (the latter two emit
  `TranslateWeaponToInvAnim` and `%03d`).
- `0x41BFB0` (549 B, 1 caller) — loads `statbar\pieces.sfd` and the green/red statbar fonts.
- `0x41DAD0` (3831 B, 1 caller) — the largest statbar consumer; also the player-input handler in the
  `0x43AEA0` chain, and the owner of the `say %s` chat path.
- `0x416FA0` (`CL_LoadMap`, netcode.csv) — creates the 1×1 disabled overlay `0x5252F8` (flag `0x80`,
  draw cb `0x418B40`) and calls `SB_Init`. Owned by netcode; not renamed here.
- `0x486670` (`R_RenderFrame`) calls `OVL_SetClipRects` at line 77 and `VP_DrawPlayerOverlay`
  (`0x487050`) inside the bracket; `HUD_ComposeFrame` (`0x48BD30`, renderer.csv) is the other HUD entry.

The statbar's *text* comes from the PDD string tables (`pdd.txt`, `pddarmor.txt`, `pddenemy.txt`,
`pdditem.txt`, `pddlink.txt`, `pddweap.txt`) loaded by the same `SC_LoadStringTables` call as `menu.txt`.

---

## 10. Portability assessment

**What is portable cheaply.** The whole menu model is data plus a small interpreter. `menu_t` / `item_t`
are POD; the 17 records can be dumped verbatim from the binary into a generated header or a new data file.
Item types 0–6 are a closed switch. Command/cvar binding already goes through the console layer, so the
menu module has no dependency on the renderer beyond `DR_DrawFont`, `DR_StringWidth` and the blitters.
Overlay drawing runs under the default FPU control word (§7.1), so no rounding emulation is needed here.

**What is not portable as-is.**

1. **Static allocation with fixed maxima.** 17 menus × 35 items, and a hard 50-overlay cap that only
   *prints* `Over max overlays` and then keeps going (the sort routine copies into a fixed 50-entry
   stack array `local_c8[50]` — that is a **stack overflow** if the cap is ever exceeded, not a graceful
   failure). **The audit found it unreachable in practice: 34 distinct overlays ship.** A port should still
   make both dynamic and treat the cap as an assertion.
2. **Overloaded `command[100]`.** Command-line vs cvar-name depending on item type. Any reimplementation
   must keep the type tag to disambiguate; a schema that separates the two will not round-trip the shipped
   records without a type-aware conversion.
3. **Compiled-in C callbacks.** `menu_t+0x14`, `item_t+0xE4` and the overlay `+0x44` are raw function
   pointers into the binary. The runtime-populated menus (`Save Game`, `Load Game`, `Choose Session`,
   `Choose Protocol`, `Choose Mode`) are *only* their callbacks — the data alone does not reproduce them.
   A port needs to reimplement those six callbacks by behaviour, not translate them.
4. **The parent-chain stack with off-screen parking.** Push hides the parent by moving it to `x = -width`.
   That is observable behaviour (the slide animation) and interacts with `OVL_Service`'s
   speed×dt pow-curve easing (§7); a port that "hides" menus properly will change the feel and will also break the `HasMoved`
   change-stamps that `OVL_HasMoved` gates on.
5. **Key codes passed through a float slot.** Harmless on x86, a real hazard on any port that touches the
   calling convention. Fix the signature early.
6. **Modal globals.** `DAT_006D8DF8` (current menu), `DAT_00528820` (bind capture), `DAT_00528830` (text
   entry), `DAT_00528828` (black-and-white restore flag) are process-global modal state consulted from
   `VP_Frame`, `CON_KeyboardInput` and the drawers. They need to become one explicit state object.

**What the port needs first, in order.** (a) A dumper that emits the 17 records with the §2.3 layout —
that is a day of work and gives a golden reference for everything after. (b) The `SC_GetTableString` table and
`MENU.TXT`. (c) `ovl_man` as a standalone module with the §6 record, since both the menu and the statbar
sit on it. (d) The six runtime-populated menu callbacks, reverse-engineered by behaviour. (e) Only then
the drawers, which are pure presentation.

---

## 11. Cross-note ruling — `0x44D480` vs `0x41CAE0`

**Ruling: `console-config.md` is wrong. `0x44D480` is an overlay field setter and `0x41CAE0` is the
`sb_speed` callback for the statbar, not for sound buffers. `sb_` = statbar.**

Evidence, in order of strength:

1. **Object identity.** `0x41CAE0` passes nine addresses to `0x44D480`:
   `0x525430, 0x525680, 0x5256D8, 0x5257B8, 0x525608, 0x525760, 0x525480, 0x5255B8, 0x525868`.
   `0x41C1E0` (`SB_Init`) passes **exactly the same nine addresses** to `0x44CBA0` (`OVL_Create`), each
   with a `statbar\*.sfd` graphic name and a z-order of 0x65–0x6C, then to `OVL_SetFlags`,
   `OVL_SetContentSize` and `OVL_SetDrawFunc`. They are overlays. There is no sound-buffer structure
   anywhere in that address set.
2. **Field identity.** `0x44D480` writes `+0x20` and `+0x24`. Those offsets sit inside the overlay record
   derived independently in §6 — between the change stamps at `+0x28` and the content size at `+0x10`, in
   a record whose other fields are all written by the same family of one-line setters. The third caller of
   `0x44D480` is `0x440BA0` (`MNU_Init`), which passes menu overlays with `(900.0, 900.0)`.
3. **Where the misreading came from.** `0x41C1E0` allocates two buffers with `MM_Malloc(..., "notebuffer")`
   and `MM_Malloc(..., "talkbuffer")`. Those are the only sound-adjacent-looking strings in the area, and
   they belong to the statbar's note/ticker text buffers, not to a sound system. Combined with `sb_` being
   genuinely ambiguous, that is a plausible trap.
4. **Consilience.** `0x44D480`'s other two callers are `SB_Init` and `MNU_Init` — both overlay-creating
   init functions. No audio function calls it.

**What remains open about this pair:** the *semantics* of `+0x20`/`+0x24`. They are two floats set to the
same value by `sb_speed` and to `900.0` for menus. The statbar draw callbacks do not read them through a
literal `+0x20` offset in the decompiled output, so the consumer is not yet pinned. Working hypothesis:
a scroll/animation rate scalar for the weapon and item list panels (hence `sb_speed`), with `900.0` as a
"effectively static" value for menus. Marked as an open question, not asserted.

**Related disagreement, same shape.** `renderer.csv` names `0x44D030` `OVL_ConsoleBegin` (`V`), reasoning
that it "bracketed around the console overlay in the present path together with `FUN_0042f320` and
`FUN_0042f720`". It does not bracket anything: it is `OVL_DrawList`, the whole overlay list — it walks
`DAT_0052b418`, blits every visible overlay's graphic, and calls every overlay's `+0x44` callback. The
console is drawn by `CON_Draw` (`0x42F320`, `Con_man.c`), a separate function that `VP_Frame` calls
*alongside* it, and the two are ordered differently depending on whether a menu is up (§7). A function
that only began the console's drawing could not be the thing that draws the menu. `names/menu.csv`
proposes `OVL_DrawList` at `V` and flags the conflict in the row comment; the renderer row should be
superseded, but that is renderer.csv's owner's call, not mine to edit.

---

## 12. Confidence summary

| Area | Confidence | Basis |
|---|---|---|
| `menu_t` / `item_t` layout, `MAXITEMS = 35`, stride `0x1FD8` | **confirmed** | 17 init sites + exact arithmetic closure of the item record + runtime offset agreement across three independent functions |
| Full menu tree and label resolution | **confirmed** | byte dump of all 17 records, every id resolves in `MENU.TXT` |
| Item type semantics | **confirmed** | direct switch in `MNU_Responder` |
| Menu stack, push/pop, `startmenu`/`killmenu` | **confirmed** | bodies + literal command registration |
| Input chain and capture order | **confirmed** | linear first-consumer-wins chain in `0x43AEA0` |
| Overlay record and API | **confirmed** | every field has a named writer; list head touched by exactly 7 functions |
| 50-overlay cap and sort | **confirmed** | `Over max overlays` literal + sort body |
| Draw order and the x87 bracket answer | **confirmed** | call-site order in `VP_Frame` and `R_RenderFrame`; bracket endpoints already settled by `renderer-audit.md` |
| `.MNU` not used at runtime | **probable** | negative string/search evidence + fully-populated static records + no slot in the init path |
| `0x44D480` / `0x41CAE0` ruling | **confirmed** | object identity via `OVL_Create` call sites |
| Font/text layer above `DR_DrawFont` | **probable** | caller sets and diagnostics; individual helper roles not each independently pinned |
| Statbar inventory | **probable** | init function is solid; individual panel draw callbacks not traced to their panels |
| `+0x20`/`+0x24` semantics | **hypothesis** | see §11 |

## 13. Open questions

1. **What reads overlay `+0x20`/`+0x24`?** Pinning this settles `sb_speed`'s actual effect and the
   meaning of the `900.0` menu value. Look for a scaled delta in the statbar panel drawers.
2. **Who writes `menu_t+0x18` flags and `+0x1C` first-visible at runtime?** The drawer reads both; the
   scroll logic was not isolated. Needed to reproduce long-menu scrolling (Remap Controls has 30 items
   against a 35-slot record and a 200 px overlay).
3. **`0x442CB0` vs `0x4423A0` exact difference.** Only the registration is pinned. The remap drawer's
   bind-name column is inferred from its use of the same bind table as the responder's capture path.
4. **The six runtime-populated menus.** Their item construction is inside their open callbacks; only the
   `Save Game`/`Load Game` pair was traced far enough to know they enumerate save slots. `Choose Session`
   and `Choose Protocol` need netcode-side confirmation of where their item lists come from.
5. **Overlay flag `0x10`'s gate `0x4AF5C0`.** Determines whether an overlay's slide animation is
   suppressed; not identified.
6. **Resolved: `0x44D540` is `OVL_RecalcSize`, not a shutdown/clear-all.** Corrected by the audit. It is the
   third `ovl_man.c`-anchored function and now has a name.
7. **Does any `.mtx` source survive anywhere?** If the original sources exist, the `MnuGen` grammar becomes
   worth reconstructing; if not, the static records are the only menu truth and §3 closes.
8. **Resolved: neither `0x415C10` nor `0x445200` is menu-owned.** `0x415C10` is a scripted-camera/cutscene
   dispatcher over `DAT_00525214/0x525218` that merely *tests* `DAT_006d8df8 != 0` and returns 0; `0x445200`
   is the help-screen handler (`sprites\help%d.sfd`) and never reads `DAT_006D8DF8` at all. The capture-order
   claim stands, but for the reason in §6: the console yields and the menu grabs everything but `~`.
