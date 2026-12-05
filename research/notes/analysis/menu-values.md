# Menu slider / choice value sets — `tnp.exe` (Vampire engine, `mnu_man.c`)

**Date:** 2026-12-05
**Target:** `research/bin/tnp_z_extract/tnp.exe` (SHA-256 `1b67aba5…af92b`, ImageBase `0x400000`).
**Evidence:** read-only decomp `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c` (line numbers below are
that file's lines) **plus a byte-level read of the `.data` section of the PE** for the 17 static menu
records and the string literals that follow them. No Ghidra workspace was opened, no `retrokit` run,
nothing applied. No file outside `src/engine/menu/`, `src/engine/menu/tests/` and this note was changed.
**Dumper:** `/tmp/kilo/dump_menu.py` (scratch, ephemeral) — parses the PE section table, maps
`VA → file offset` (`.data` = VA `0x4EB000`, raw `0xE9E00`), walks the 17 records at
`0x4F1C30 + n*0x1FD8`, and prints `item_t` fields per `menu-ui.md` §2.3 with `label_string_id` resolved
against `unpacked/TNP/TEXT/MENU.TXT`. Every record row quoted in §3 below is that dump's output.
**Companion:** `analysis/menu-ui.md` (record layout, tree, input chain) — this note **extends and corrects**
it; §5 lists the corrections. `verification/menu-cvar-routing.md` F5/F7 called "sliders display-only" a
fidelity reduction; this note pins the values that reduction was waiting on.
**Grading:** `V` = anchored by an embedded string / registration site / direct decomp read of the record
bytes. `G` = derived from control flow and arithmetic. Tier per `names/DEDUP.md`: every `V` row here is
either a **byte dump of the shipped record** (tier 1: the value is the data) or a **direct decomp read of
the handler that consumes it** (tier 1). Nothing here is inferred from signature shape.

---

## 0. Headline findings

1. **Every slider and choice value set in the shipped menus is pinned.** The value set is *in the item
   record*: `item_t+0x10` is the lower bound and `+0x14` the upper bound, and the handlers use them as
   clamps. All ten type-2 sliders in the Options screens are `[0.0, 1.0]` except `GAMMA`, which is
   `[0.3, 1.0]`; the step is the constant **`0.05`** in both directions (`0x3D4CCCCD` at
   `tnp_decompiled.c:55478` and `:55575`). All type-4 choices are integer indices `[0, N]` with a
   per-index label supplied by the item callback.
2. **Sliders and choices are not adjusted by Enter.** The Enter switch (`:55355`) has cases `0`, `1`, `3`,
   `5` only; types `2`, `4`, `6` fall through `default: goto switchD_00441817_caseD_e` and return `1`
   having done nothing. Value adjustment lives on the **other two arrow keys** — the pair decoded by
   Ghidra as `2.41023e-43` = **key 172** (decrement, `:55457`) and `2.43826e-43` = **key 174**
   (increment, `:55555`), while `173`/`175` move the selection (`:55530`, `:55637`). This is the real
   reason the port's Options sliders are inert: the port's input lane exposes only
   up/down/activate/back (`src/engine/input/input.h:35-39`), so there is no key that can reach the
   adjustment path. See §6.
3. **Choices clamp; they do not wrap.** `:55494` (`if (value <= min) value = ftol(ST0)`) and `:55600`
   (`if (max <= value) value = ftol(ST0)`) store the *boundary*, and the sound gate proves it: the
   `MenSlidr` sound is played only when `min < value` (decrement, `:55499`/`:55514`) or
   `value < max` (increment, `:55605`/`:55620`). A wrap would change the value while silencing the sound.
4. **Choices write no cvar in shipped content.** The type-4 cvar branch (`:55502`, `:55608`) is dead for
   every shipped item: all eight type-4 records have an empty `command[100]`. Their sink is the item
   callback — for `Blit Overlays` two renderer globals, for `Team` the `team` cvar's value field, for
   `Skill` a rule global. A port cannot route a choice through the console because retail does not.
5. **`JOYSTICK` and `MOUSE` are registered cvars, but their toggles are probably inert.** Retail
   registers both at `decomp:109351` (`"Joystick"` -> `&DAT_006c0fa0`) and `:109352`
   (`"Mouse"` -> `&DAT_006c0e40`); `CON_FindVariable`/`CON_SetVariableValue` scan that list
   case-insensitively (`:40348`, `:40376`). The item command strings are at
   `0x507C00`/`0x507EB8` (the earlier `0x507AA0`/`0x507AD0` citation was the empty
   flags/value region, not the command buffer). No readers of `DAT_006c0fa0`/`DAT_006c0e40`
   were found, and the port registers both names with no readers either, so the toggles are
   probably functionally inert — but **not** because the names are unknown, and the port does
   not do more than retail.
6. **Correction to `menu-ui.md` §2.4:** there is no `|`-separated choice-list mechanism in `mnu_man.c`.
   The strings `|Full Screen|` (`0x513AF8`), `|Windowed|` (`0x513B08`), `Emulated|` (`0x513AE0`),
   `Filtered|` (`0x513AD4`), plus `ModeX|` (`0x513ACC`) and `3D Mode|` (`0x513AEC`), are drawn by the
   **drawer** for the runtime-populated *Choose Mode* menu (`0x50F9D8`) at `:55951`–`:56095`. No item
   record points at them (a full-word scan of the image finds zero pointers to those addresses).

---

## 1. The record fields that carry the value set — `confirmed`

`menu-ui.md` §2.3 gives `item_t` as `+0x00 label_string_id, +0x04 type, +0x08 flags, +0x0C value,
+0x10 float min, +0x14 float max, +0x18 label[100], +0x7C submenu, +0x80 command[100], +0xE4 callback`.
The decompiler indexes items as `menu + selected*0xE8 + 0x20 + off`, i.e. it shows `+0x24` for `type`,
`+0x28` for `flags`, `+0x2c` for `value`, `+0x30` for `min`, `+0x34` for `max`, `+0x9c` for `submenu`,
`+0xa0` for `command`, `+0x104` for `callback`. Three independent consumers agree on which end is which:

| Consumer | Site | What it proves |
|---|---|---|
| slider decrement | `:55477` `if (item[+0x10] < cvar) new = max(cvar - 0.05, item[+0x10])` | `+0x10` is the **lower** clamp |
| slider increment | `:55572` `if (item[+0x14] <= cvar) return; new = min(cvar + 0.05, item[+0x14])` | `+0x14` is the **upper** clamp |
| value bar | `:55909` `FUN_00443050(x, y-10, colour, 4, item[+0x10], item[+0x14], value)` and the body at `:56645`, which prints `out of range` when `max < value` and `out of range low` when `value < min` | `+0x10`/`+0x14` are the bar's `[lo, hi]` |

`item_t+0x0C value` is **not** a slider field — it is `0` in all ten shipped slider records. It is the
choice index for type 4, the digit-entry accumulator target for type 6, and otherwise unused. The live
value of a slider always lives in the cvar: every handler pair starts with `CON_FindVariable(item+0x80)`
(`0x42fb60`, decomp `:40348`) and ends with `CON_SetVariableValue(item+0x80, new)` (`0x42fbb0`, `:40376`).

`CON_SetVariableValue` semantics that matter for a port (`:40376`): case-insensitive name lookup
(`__strcmpi`); **unknown name → silent return**; string cvars are skipped (`+0x08 != 0`); the value is
stored, then clamped to `[+0x10, +0x14]` **only if** flag bit `0` is set, which is exactly what
`CON_ClampVariable` (`0x42fdb0`, `:40587`) sets; then the change callback runs.

Item flag bits, from the drawer (`:55888`–`:55910`) and the handlers:

| Bit | Meaning | Evidence |
|---|---|---|
| `0x01` | greyed → `Not available` | `:55346`, `:55459` |
| `0x02` | bar reads `item+0x0C` instead of the cvar | `:55893` (`if (flags & 2) fVar19 = (float)item[+0x0C]`) — used by `Screen Size` |
| `0x04` / `0x08` | transient "value changed" markers, set before and cleared after the type-4 callback | `:55488`/`:55513` (`\|8`, `&~8`), `:55595`/`:55619` (`\|4`, `&~4`) |
| `0x10` | has a value bar | `:55888` |
| `0x20` | editable text (type 3 seeds the edit buffer) | `:55382`, `:55587` |
| `0x40` | `Available in full product` | `:55348`, `:55460` |

`MNU_InitMenu` (`0x441100`, `:54987`) fills `item_t+0x18 label[100]` from
`SC_GetTableString(1, label_string_id)` for every item with a non-zero id, erroring `String too long`
above 99 characters. So the label buffer is a *runtime copy* of the MENU.TXT string, and a type-4
callback rewrites it as `label + choice text`.

---

## 2. Per-type value rules — `confirmed`

| Type | Value set | Adjustment | Sink |
|---|---|---|---|
| 0 action | none | Enter: `CON_StuffCmd(command)` if non-empty, then item callback, then `MNU_Push(submenu)` (`:55356`) | command line |
| 1 toggle | `{0, 1}`; label suffix `ON` (MENU.TXT id 1) / `OFF` (id 2) | Enter **and** both arrows: `set(cvar, (cvar == 0))` (`:55367`, `:55467`, `:55565`) | cvar |
| 2 slider | `[item+0x10, item+0x14]`, step `0.05` | key 172 `v = max(v-0.05, lo)` if `lo < v`; key 174 `v = min(v+0.05, hi)` if `v < hi` | `CON_SetVariableValue(cvar, v)` |
| 3 text | max length = `item+0x14` | Enter opens text-entry mode `DAT_00528830`; printable keys append, `127` truncates, `13`/`0xAD` commit via the item callback (`:55379`, `:55220`) | string cvar (`CON_GetVariableString` `0x42fc30`) |
| 4 choice | integer index `[item+0x10, item+0x14]`, **clamped, no wrap** | key 172 `v = (v <= lo) ? lo : v-1`; key 174 `v = (hi <= v) ? hi : v+1`; then the item callback runs; the cvar branch (`:55502`, `:55608`) is dead in shipped data | item callback |
| 5 key bind | none | Enter sets bind-capture `DAT_00528820` if the item has a callback (`:55388`) | bind table |
| 6 spin | integer `[item+0x10, item+0x14]`, step `1` | key 172 `v-1` if `lo < v` (`:55518`); key 174 `v+1` if `v < hi` (`:55625`); digit keys `0x30..0x39` accumulate into the edit buffer and commit via the item callback (`:55400`) | `CON_SetVariableValue(cvar, v)` |

Label composition, from `MNU_FormatItemLabel` (`0x442ab0`, `:56320`):

```
type 1  ->  item.label + (cvar != 0 ? "ON" : "OFF")          # MENU.TXT ids 1 / 2
type 3  ->  item.label + (edit buffer if being edited, else CON_GetVariableString(cvar))
type 6  ->  sprintf("%s%d", item.label, (int)CON_FindVariable(cvar))
types 0,2,4,5  ->  item.label            # type 2 shows a bar, type 4's text is written by its callback
```

---

## 3. The pinned per-item value sets — `confirmed` (byte dump of the shipped records)

Only items whose type carries a value set are listed; the full 17-record dump is reproducible with the
script above. `lo`/`hi` are `item_t+0x10`/`+0x14` read as IEEE-754 floats.

### 3.1 Type 2 — float sliders (step `0.05` everywhere)

| Menu (record) | Item | MENU.TXT label | `command` (cvar) | lo | hi | flags | retail cvar default | retail cvar clamp |
|---|---|---|---|---|---|---|---|---|
| Controls `0x507A78[2]` | 2 | 50 `" X Sensitivity"` | `JoySensitivityX` | 0.0 | 1.0 | `0x10` | `0.5` (`:49859`) | `[0, 1]` (`:49862`) |
| Controls `[3]` | 3 | 51 `" Y Sensitivity"` | `JoySensitivityY` | 0.0 | 1.0 | `0x10` | `0.5` (`:49860`) | `[0, 1]` (`:49863`) |
| Controls `[5]` | 5 | 50 `" X Sensitivity"` | `MouseSensitivityX` | 0.0 | 1.0 | `0x10` | `0.5` (`:49857`) | `[0, 1]` (`:49860`) |
| Controls `[6]` | 6 | 51 `" Y Sensitivity"` | `MouseSensitivityY` | 0.0 | 1.0 | `0x10` | `0.5` (`:49858`) | `[0, 1]` (`:49861`) |
| Audio `0x50BA28[1]` | 1 | 56 `"MIDI Volume"` | `MIDI_VOLUME` | 0.0 | 1.0 | `0x10` | `midi_volume 1.0` (`:140692`) | `[0, 1]` (`:140693`) |
| Audio `[3]` | 3 | 58 `"CD Volume"` | `CD_VOLUME` | 0.0 | 1.0 | `0x10` | `cd_volume 0.2` (`:132935`) | `[0, 1]` (`:132936`) |
| Audio `[5]` | 5 | 60 `"SFX Volume"` | `SND_VOLUME` | 0.0 | 1.0 | `0x10` | `snd_volume 0.5` (`:135671`) | `[0, 1]` (`:135672`) |
| Video `0x50DA00[1]` | 1 | 62 `"Gamma Correction"` | `GAMMA` | **0.3** | 1.0 | `0x10` | `0.8` (`DAT_006bc5ec = 0x3f4ccccd`, `:113262`) | `[0, 1]` (`:113273`) |
| Video `[2]` | 2 | 130 `"Brightness"` | `BRIGHTNESS` | 0.0 | 1.0 | `0x10` | `0.5` (`:113275`) | `[0, 1]` (`:113276`) |
| Video `[3]` | 3 | 131 `"Contrast"` | `CONTRAST` | 0.0 | 1.0 | `0x10` | `0.5` (`:113278`) | `[0, 1]` (`:113279`) |

Notes. The menu's `lo` is **narrower than the cvar's own clamp** only for `GAMMA` (`0.3` vs `0`): the
console accepts `gamma 0` but the menu will not step below `0.3`. The audio cvar names are the item
`command` bytes themselves (`0x50BAC8`, `0x50BBB0`, `0x50BC98`, `0x50BD80`, `0x50BE68`, `0x50BF50`) and
are matched case-insensitively against the lowercase registrations (`midi_active`, `midi_volume`,
`cd_active`, `cd_volume`, `snd_active`, `snd_volume`); `midi_active`, `cd_active` and `snd_active` carry
**no** clamp.

### 3.2 Type 4 — choices (index `[lo, hi]`, clamped)

| Menu (record) | Item | MENU.TXT label | lo | hi | callback | value set (index → label / sink) |
|---|---|---|---|---|---|---|
| Host Options `0x4FFB18[1]` | 1 | 39 `"Level: "` | 0 | **49** | `0x444ad0` | 50 level slots; label rebuilt from the level list |
| Host Options `[5]` | 5 | 129 `"Skill: "` | 0 | 3 | `0x444d70` | 0 `"Recruit"`(17) 1 `"Mercenary"`(18) 2 `"Commando"`(19) 3 `"Legionnaire"`(20); sink `_DAT_006c12ac = (float)index` (the `rule_skill` value field) |
| Host Options `[6]` | 6 | 132 `"Handicap: "` | 0 | 3 | `0x444e60` | 0 `"Mate"`(133) 1 `"Survivalist"`(134) 2 `"Beret"`(135) 3 `"Mech Knight"`(136) |
| Host Options `[8]` | 8 | 127 `"Team: "` | 0 | 3 | `0x444ff0` | team colour name via `0x44df10(index)`; sink `_DAT_006d734c` = the `team` cvar's value field |
| Join Options `0x501AF0[2]` | 2 | 127 `"Team: "` | 0 | 3 | `0x444ff0` | as above |
| Join Options `[3]` | 3 | 132 `"Handicap: "` | 0 | 3 | `0x444e60` | as above |
| Video `0x50DA00[4]` | 4 | 63 `"Screen Size"` | 0 | **6** | `0x444f20` | index → scale `0.5, 0.6, 0.7, 0.8, 0.9, 1.0, 1.0`; indices 5 and 6 also call `0x41d8c0(1)` / `0x41d8c0(0)`; sink `DAT_006bc5d4` (+ `_DAT_006b8068` nudge). flags `0x12` → bar over the raw index, no text |
| Video `[5]` | 5 | 138 `"Blit Overlays: "` | 0 | **2** | `0x4449a0` | 0 `"AUTO"`(`0x513E44`) 1 `"ON"`(`0x513E4C`) 2 `"OFF"`(`0x513E50`); sink two renderer globals — see below |

`Blit Overlays` sink (`0x4449a0`, `:58493`): the callback writes `item.label = MENU.TXT[138] + text` and
then the pair `(force_on @ 0x69920C, force_off @ 0x6991CC)`:

| index | label | `0x69920C` | `0x6991CC` |
|---|---|---|---|
| 0 | `AUTO` | `0.0` | `1.0` |
| 1 | `ON` | `1.0` | `0.0` |
| 2 | `OFF` | `0.0` | `0.0` |

The Video menu's open callback (`0x444820`, `:58312`) **re-seeds the index from those globals on every
open**: `index = (0x6991CC != 0) ? 0 : ((0x69920C != 0) ? 1 : 2)` (`:58331`–`:58340`), then rebuilds the
label. That is retail's own "sync the menu's displayed value from the owning subsystem" pattern, and it
is the model for the port's sync hook (§6.3). The consumers are `:134383` / `:134560`:
`if (force_off <= 0.5) blit_overlays = (force_on > 0.5)` — i.e. `AUTO` leaves the decision to the
auto-detect, `ON`/`OFF` force it.

### 3.3 Type 6 — integer spins, and type 3 — text

| Menu (record) | Item | label | lo | hi | `command` | retail cvar |
|---|---|---|---|---|---|---|
| Host Options `0x4FFB18[2]` | 2 | 124 `"Play Until (score): "` | 0 | 1000 | `RULE_SCORELIMIT` | `rule_scorelimit` default `0`, **no clamp** (`:109035`) |
| Host Options `[3]` | 3 | 125 `"Play Until (minutes): "` | 0 | 1000 | `RULE_TIMELIMIT` | `rule_timelimit` default `0`, **no clamp** (`:109034`) |
| Host Options `[10]` | 10 | 36 `"Host Name: "` | 0 | **12** (max length) | `hostname` | string cvar, default `"UNNAMED"` (`:63090`) |
| Host Options `[11]` | 11 | 112 `"Player Name: "` | 0 | 12 | `name` | string cvar |
| Join Options `[1]` | 1 | 112 `"Player Name: "` | 0 | 12 | `name` | string cvar |

For type 3 the `+0x14` field is a **character count**, not a numeric bound: the text-entry path compares
the buffer length against it before accepting another character (`:55262`, `FUN_0043e510` on the field).

### 3.4 Type 1 — toggles (for completeness)

`RULE_MONSTERS`, `RULE_TEAMMODE`, `RULE_RESPAWN` (Host Options), `JOYSTICK`, `MOUSE` (Controls),
`MIDI_ACTIVE`, `CD_ACTIVE`, `SND_ACTIVE` (Audio). Value set `{0,1}`, label suffix `ON`/`OFF`
(MENU.TXT 1/2). `RULE_MONSTERS`/`RULE_TEAMMODE`/`RULE_RESPAWN` are registered (`rule_monsters`,
`rule_teammode`, `rule_respawn`, `:109032`); `JOYSTICK` and `MOUSE` are registered cvars (§0.5).

---

## 4. What the port can and cannot route

| Item class | Retail sink | Port route | Status |
|---|---|---|---|
| type 2 slider | `CON_SetVariableValue(cvar, v)` | cvar write | **pinned and implemented** in the lane (§6.1) |
| type 4 choice with cvar | dead code in shipped data | — | nothing to route |
| type 4 `Blit Overlays` | two renderer globals | no console sink exists | lane tracks the index and exposes the label; the globals are the renderer lane's |
| type 4 `Screen Size` | renderer scale global `DAT_006bc5d4` | no console sink | documented; lane tracks the index only |
| type 4 `Skill`/`Team`/`Handicap`/`Level` | rule globals / `team` cvar | Host/Join Options are not implemented in the port | documented only |
| type 6 spin | `CON_SetVariableValue(cvar, v)` | Host Options not implemented | documented only |
| type 3 text | string cvar | Host/Join Options not implemented | documented only |

---

## 5. Corrections to `analysis/menu-ui.md`

1. **§2.4 type 4** — "cycles a value through a `|`-separated choice list (`|Full Screen|`, `|Windowed|`,
   `Emulated|`, `Filtered|`)" is wrong. There is no `|`-list parser in `mnu_man.c`; the choice index is an
   `int` at `item_t+0x0C` clamped to `[+0x10, +0x14]`, and the text comes from the item callback. Those
   four strings (plus `ModeX|`, `3D Mode|`) are *Choose Mode* drawer decoration (`:55951`–`:56095`).
2. **§2.4 type 2** — "min/max are floats; `command` names the cvar written" is right but incomplete: the
   step is the constant `0.05`, the write is read-modify-write against the live cvar, and adjustment is
   the 172/174 key pair, not Enter.
3. **§2.5 Video Options** — "the record has 6 items but only 4 names are pinned; 2 unnamed items" is now
   closed. The six items in record order are: `Video Modes...`(64, submenu `0x50F9D8`),
   `Gamma Correction`(62), `Brightness`(130), `Contrast`(131), `Screen Size`(63, type 4, 0..6),
   `Blit Overlays:`(138, type 4, 0..2).
4. **§2.3 `+0x0C value`** — should be annotated: unused for type 2 (always `0` in shipped records),
   index for type 4, accumulator target for type 6.
5. **§2.4 type 4 "cycles"** — it clamps at both ends; it does not wrap (§0.3).
6. **§2.5 Controls** — the record's item 0 is `Remap Controls...`(48) and items 1..6 are
   `Joystick:`(49), ` X Sensitivity`(50), ` Y Sensitivity`(51), `Mouse:`(52), ` X Sensitivity`(50),
   ` Y Sensitivity`(51). The port now also puts Remap first (menu.c); retail puts it first.

---

## 6. What was implemented (`src/engine/menu/`)

### 6.1 Value sets in the lane

`menu_item` gained `lo`, `hi`, `step`, `choices` and `vdef`, filled from §3 for every item the lane
implements. The lane now owns a per-item value shadow, seeded from the retail defaults of §3.1 (and the
retail initial index `0` for choices).

`Menu_Adjust(int delta)` implements the retail 172/174 rules exactly: sliders step by `0.05` and clamp
at `lo`/`hi` (and do nothing when already at the bound, matching retail's silent no-op); choices step by
`1` and clamp. On a slider the lane records the pending command as `"<cvar> <value>"` with the value
printed to two decimals, which the engine's existing non-type-1 branch
(`engine_frame.c:169` `Console_StuffCmd(cmd, 0)`) routes to `Console_SetFloat` — the same sink retail
uses. `Menu_PendingValue(float *)` exposes the same value as a `float` for an engine that prefers
`Console_SetFloat(Console_FindVariable(name), v)` directly over a composed command line.

`Menu_Activate()` on a type-2/4/6 item now records **nothing**, because retail's Enter does nothing for
those types (§0.2). The previous behaviour — a bare-name console query — was a port stopgap for
"unpinned value" and is removed; that also retires the brittle `argc == 1` query path flagged as F2 in
`verification/menu-cvar-routing.md`.

### 6.2 Display

`Menu_ItemValueText(index, out, outsz)` returns the text retail would show: the choice label for type 4
(`AUTO`/`ON`/`OFF`), or the index for a choice that has no label text (`Screen Size`). Retail draws type
2 as a proportional bar (`FUN_00443050`); the lane has no bar renderer, so it prints the value with
`%.2f` — a disclosed port substitution, not retail output. `Menu_Draw` appends the text to the item row.

### 6.3 Sync hook

Retail re-reads the cvar (or, for `Blit Overlays`, the renderer globals) on every adjustment/open, so its
menu can never drift from the owning subsystem. The lane cannot read cvars — it never calls the console —
so `Menu_SetItemValue(index, value)` lets the engine push the authoritative value in (after a config
load, or on menu open, mirroring `0x444820`). Until something calls it, the shadow starts at the retail
default, which reproduces retail exactly for a fresh start with no config override.

### 6.4 Item-list corrections the record dump forced

- **Controls** is now in record order: `Remap Controls` first (record item 0), then `Joystick`,
  ` X Sensitivity`, ` Y Sensitivity`, `Mouse`, ` X Sensitivity`, ` Y Sensitivity` (items 1..6), then this
  lane's `Back`. It previously put Remap last.
- **Video** gained the two items the old note called "unnamed": `Video Modes` (record item 0, submenu
  `0x50F9D8`, parked like `Remap Controls`) and `Screen Size` (item 4, type 4, index 0..6). The three
  slider labels are now the pinned MENU.TXT strings `Gamma Correction`(62), `Brightness`(130),
  `Contrast`(131) instead of the cvar names the lane used as placeholders.

### 6.5 Residual — not pinned, or pinned but not reachable

1. **Input seam (blocks the write path).** The port exposes no key for `Menu_Adjust`. Retail uses keys
   `172`/`174`; the input lane (`src/engine/input/input.h:35-39`) has only
   `INPUT_MENU_UP/DOWN/ACTIVATE/BACK`. Adding `INPUT_MENU_LEFT`/`INPUT_MENU_RIGHT` and wiring them to
   `Menu_Adjust(-1)`/`Menu_Adjust(+1)` is an input-lane and `engine_frame.c` change, outside this lane.
   Until then the sliders are adjustable only by a caller of `Menu_Adjust`, and remain inert in the
   shipped key set — which is *retail parity for Enter*, not a regression.
2. **`Blit Overlays` / `Screen Size` sinks.** The value sets are pinned, but retail writes renderer
   globals (`0x69920C`/`0x6991CC`; `DAT_006bc5d4`), not cvars. Routing them is the renderer lane's call.
3. **Host/Join Options items** (`Level` 0..49, `Skill`, `Handicap`, `Team`, `RULE_SCORELIMIT`,
   `RULE_TIMELIMIT`, `hostname`, `name`) are pinned here but the port does not implement those screens.
   `Level`'s 50 labels come from the level list built by `0x444ad0` and were **not** enumerated.
4. **`Choose Mode` (0x50F9D8)** is runtime-populated by `VID_EnumModes`; its item list and the
   `ModeX|`/`3D Mode|`/`Emulated|`/`Filtered|` decoration strings are renderer-side and unpinned.
5. **Port cvar ranges.** The port registers the ten sliders with range `0..100`
   (`engine_subsystems.c`, another lane). Retail clamps `[0, 1]` (§3.1). The lane clamps to the retail
   menu bounds before composing a value, so menu-driven writes land in the retail range regardless; the
   registration itself is still wrong and is not this lane's to fix.

---

## 7. Verification

| Check | Result |
|---|---|
| `make -C src/engine/menu/tests test` | **94 checks, 0 failures** (was 50 before this change) |
| `make -C src/engine boundary` | `PAL boundary OK`, no undefined symbols |
| `make -C src/engine` | builds clean, no warnings (the `-Wcomment` hit from a `/*` inside a doc comment was fixed) |
| `./tnp_engine --frames 2 --menu` | frames 1–2 emitted, exit 0 |
| `./tnp_engine --frames 1 '+GAMMA 0.75' '+GAMMA'` | `GAMMA = 0.75 [0.00, 100.00]` — confirms the `"<cvar> <value>"` line that `Menu_Adjust` records reaches `Console_SetFloat` through the engine's existing non-toggle branch (`engine_frame.c:169` → `Console_Execute` `argc == 2` set path). The `[0.00, 100.00]` is the port's own registration, not retail's `[0, 1]` (residual §6.5.5). |
| mutation: `GAMMA` lo `0.3 → 0.0` and `Blit Overlays` hi `2 → 1` | **7 checks fail** (the `[0.3, 1.0]` bound, the `[0, 2]` index set, the low-clamp checks and the three `AUTO`/`ON`/`OFF` checks), so the value checks are load-bearing rather than tautological |

The new checks encode: every pinned `[lo, hi]` and step of §3.1/§3.2, every retail default of §3.1, the
`0.05` step and both clamps, the silent no-op at a bound, the choice clamp with no wrap and its
`AUTO`/`ON`/`OFF` labels, the `Screen Size` 0..6 index range, that a type-1 toggle and a type-0 entry
report no value set, that Enter records nothing for types 2/4 (retail parity, §0.2), that the composed
command is exactly `"<cvar> <value>"`, that `Menu_PendingValue` is consumed with the command, and that
values survive leaving and re-entering a screen.
