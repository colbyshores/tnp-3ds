# HUD icons / text / stat-shorts parity — adversarial verification

**Reviewer model:** `deepseek-v4.1-flash` (variant `high`).
**Date:** 2026-12-06.
**Scope (uncommitted):** new `src/engine/hud/hud_icons.{c,h}`,
`src/engine/hud/hud_text.{c,h}`, `src/engine/hud/tests/hud_icons_test.c`,
`src/engine/hud/tests/hud_text_test.c`; modified `hud.c`, `hud.h`, `hud_player.c`,
`hud/README.md`, `hud/tests/Makefile`, `hud/tests/hud_selftest.c`,
`hud/tests/hud_player_test.c`. The `engine_frame.c` diff in this worktree is the
camera slice, not HUD; its HUD wiring (`:789-802`) is already committed and was
read only as context.
**Pinned source:** `/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`
(read-only). Ghidra workspaces and `/mnt/nas/Vaults` were not touched.
**Method:** source/decompile comparison, repository-wide `DAT_005258c0` / armor-table
/ `Hud_State` searches, full rebuild + re-run of the shipped tests, engine boundary,
and a headless run with the shipped VPKs. Only this report was written.

---

## Verdict summary

| # | Question | Verdict |
|---|---|---|
| 1 | Weapon icon = `weaponList[currentWeaponIndex]` + ammo (`FUN_0041ce50`)? | **PASS** — matches; ordered list + current index are the retail rebuild. |
| 2 | Weapon window = six rows over the list (`FUN_0041d090`, `<0x29` step 8)? | **PASS WITH FINDING** — six rows/step correct; the retail scroll-pin is not reproduced (F2). |
| 3 | Item icon = `itemList[currentItemIndex]` + count (`FUN_0041d290`)? | **PASS** — matches. |
| 4 | Armor = sticky six-slot rotation, advance only when the owned bit is lost, none → "No Armor Information" (`FUN_0041ff20`)? | **PASS** — logic matches; entry masks disclosed (F5). |
| 5 | Armor entry-mask values unpinned (bits 0..5 disclosed)? | **PASS** — no `DAT_004ee908` initializer in any available export; model is disclosed. |
| 6 | Stat shorts: offsets/clamp vs decomp? | **PASS** — `+0xf4/f8/fc/0x100`, 0..2000, four shorts. |
| 7 | Is the claim "no native callback reads `DAT_005258c0[1..4]`" true? | **FAIL (evidence claim)** — `FUN_0041d290` reads all four as icon-presence flags (F1). |
| 8 | Text caps/routing: 5×23 centerprint, 50×30 chat? | **PASS** — matches `FUN_00421150`; channel routing matches. |
| 9 | Draw positions/layout invented or disclosed? | **PASS** — port coordinates are marked PORT DECISION/placeholder; no retail-layout claim. |
| 10 | No static SFD atlas assumed; icon frames via pcode/SEQ? | **PASS** — names → pcode → SEQ handle → sprite blit; no frame index pinned. |
| 11 | Do the tests discriminate? | **PASS WITH FINDING** — armor rotation tests do not constrain the core semantics (F3). |
| 12 | Is `Hud_Draw` supposed to draw these? | **FINDING** — draws are unreachable in-engine; folding numbers into `Hud_Draw` would be wrong anyway (F4). |

**Overall: PASS WITH FINDINGS.** The selection logic and text routing match the decomp.
One evidence statement is factually wrong (F1), the weapon window omits the retail
scroll-pin (F2), the armor tests are weaker than their comments imply (F3), and the new
draw methods are test-only (F4). None of these produces a wrong value today; the code is
correct for the behaviour it implements.

---

## Findings

### F1 — Moderate: the "no native reader" justification for the stat shorts is false

`hud.h:136-143` says the four shorts are "written only in `CL_StatInfo` … **NO** native
statbar draw callback reads them … never drawn … retail surfaces them through the
pcode/PDD module path". `hud/README.md:205-207` repeats it.

The decomp shows otherwise. `FUN_0041d290` (itemcur draw callback, registered by
`FUN_0044d4f0(&DAT_00525760, FUN_0041d290)` and `(&DAT_00525868, …)` at
`tnp_decompiled.c:25091,25095`) reads all four:

- `:25632` `if (0 < *(int *)(DAT_005258c0 + 4))` → blit `cl_stat.c:0x43e` sprite
- `:25640` `+ 8` → `0x445`;  `:25648` `+ 0xc` → `0x44c`;  `:25656` `+ 0x10` → `0x453`

So they *are* consumed by a native statbar draw callback — as **icon-presence flags**
(one icon per stat when the value is positive) drawn from static resources via
`FUN_00439c00`/`FUN_00434a10`, not through pcode. The port's decision not to draw a
numeric field is fine (retail has no numeric stat draw), but the stated reason is wrong
and the "surfaced through pcode/PDD" claim is wrong for these four.

**Fix:** rewrite the rationale to e.g. "no native callback draws their *numeric* value;
`FUN_0041d290:25632-25662` blits a presence icon per positive stat, which this lane does
not reproduce; the numeric layout is therefore a disclosed placeholder."

### F2 — Minor: six-row window reproduced, retail scroll-pin omitted

`Hud_VisibleWeaponWindow` (`hud_icons.c:32-53`) fills `HUD_WEAPON_VISIBLE` rows from a
caller-supplied `scrollTop`, which matches the row loop in `FUN_0041d090`
(`:25521-25555`, `iVar7 = 0` … `+ 8` … `while (iVar7 < 0x29)` → six rows). But retail also **pins** the window
to keep the current weapon visible (`:25506-25519`: it clamps/recenters the scroll from
the current index before drawing). The port leaves that to the caller and does not
clamp `scrollTop` to `weaponCount - 6`. `hud_icons.h:101-107` is literally correct
("starting at list index `scrollTop`"), but the README/hud.h phrase "scrolling list"
can read as the anchored behaviour. **Recommend** stating that window anchoring is a
caller responsibility, or compute `scrollTop` from `currentWeaponIndex` (the retail
clamp) so a future caller cannot show a window that hides the current weapon.

### F3 — Minor: armor tests do not discriminate the sticky/rotation semantics

`hud_icons_test.c:173-220` believes it tests stickiness and "next owned". It does not:
with the cursor already on an owned bit (`rot=1`, bits {1,4}) or with a single owned bit,
"stay on the current bit" and "pick the lowest set bit" give identical results. The
"advance" case (`:199-204`) has only bit 4 owned, so lowest-bit also returns 4. A
regression to a stateless "lowest owned bit" implementation (no cursor, wrong direction)
would pass all five armour checks. **Add** a case with two owned bits and the cursor on
the last-owned or an unowned slot, e.g. `stat7=(1<<1)|(1<<4)` with `rot=4` → expect
slot 4 (sticky), and `rot=3` → expect slot 4 (next-after, not lowest = 1). The
implementation itself is correct (`hud_icons.c:99-107`); this is a coverage gap.

### F4 — Functional/disclosure: the new draw methods are test-only

`Hud_Draw` (`hud.c`) still draws only the placeholder status bar; no engine object
calls `Hud_DrawIcon`, `Hud_DrawCenterprint`, `Hud_DrawChat`, or `Hud_DrawStatShorts`
(`nm -u src/engine/hud/hud_{icons,text}.o` shows only outbound deps; nothing links
to them). The slice adds *state* (`Hud_State.stats`, filled by `Hud_FromPlayer`) but
renders nothing new in the running engine. The task brief and README disclose the
wiring gap, but §6 framing ("close the visible HUD gaps") should state plainly that the
draws are not live.

If they are wired later, note the traps:

- `Hud_State st` at `engine_frame.c:789` (NetStatState branch) and at
  `engine_main.c:926` (`--hud` dump) leave `.stats[4]` **uninitialised**. Harmless while
  `Hud_Draw` ignores it, but any `Hud_DrawStatShorts(st.stats, …)` call would read
  uninitialised stack. Zero-init or copy `ss->stats`.
- A live icon draw can only supply the placeholder (no SEQ frame available), so it would
  draw boxes.
- **Recommendation on question 5:** do **not** fold the stat *numbers* into `Hud_Draw` —
  retail has no numeric stat draw (F1), so it would invent HUD content. Text draws are
  positioned by each retail callback's own arguments, so they belong in the compositor
  (`engine_frame`) with disclosed coordinates, not inside `Hud_Draw`. If the slice is
  meant to be visible, add one disclosed compositor call; otherwise say it is
  test-only.

### F5 — Info: stat draw relies on caller pre-clamp

`Hud_DrawStatShorts` clamps only negative values; the 0..2000 upper clamp is done in
`Hud_FromPlayer`/`CL_StatInfo`. A direct caller passing >2000 would draw it. Defensive
clamp (or assert) would close the gap; not a divergence for the current caller.

### F6 — Info: disclosed text seams

`Hud_DrawCenterprint`/`Hud_DrawChat` ignore message expiry, the 18-line chat read
window, and ALT chunking, as `hud_text.h` states. Ordering (oldest → newest, drop-oldest)
matches the retail packed-slot shift in `FUN_00421150`. No action.

---

## Why the rest passes

| Fact | Decompile | Port |
|---|---|---|
| Weapon list rebuild is ascending-bit, current index matches the current bit | `:24462-24497` (`+0x1e8` list, `+0x79` index) | `net/stat.c:40-48` (`weaponList`, `currentWeaponIndex`) |
| Weapon icon = `weaponList[0x79]` + ammo | `FUN_0041ce50 :25431-25451` | `hud_icons.c:22-28` |
| Weapon rows `iVar7 < 0x29` step 8 (six) | `FUN_0041d090 :25521-25555` | `hud_icons.c:32-53`, `HUD_WEAPON_VISIBLE 6` |
| Item icon = `itemList[0xdc]` + count `%02d` | `FUN_0041d290 :25589-25610` | `hud_icons.c:65-72` |
| Armor: sticky cursor, advance only when owned bit lost, none → no info | `FUN_0041ff20 :27688-27737` | `hud_icons.c:93-116` |
| Stat shorts `+0xf4/…/0x100`, clamp 0..2000 | `:107793-107800`, `:24362` | `hud_player.c:37-64` (clamp), `hud.h:145` |
| Centerprint 5 × 23 | `FUN_00421150 :28602-28626` | `hud_effects` rings, `hud_text.c` caps |
| Chat 50 × 30, channel routing 1/2/4 | `FUN_0041f340 :26897-26931` (ring 0x32, cap 0x1e, read cursor +0x12), `FUN_0041f400 :26937+`, dispatch `:23838-23851` | `hud_effects.c` route, `hud_text.c` caps |
| Icon frames via pcode (`TranslateWeaponToInvAnim`) → `SEQ_ModelFromHandle` → sprite blit; no static atlas | `:25435-25450`, `:25615` | `hud_icons.h:15-45`, draw seam |

### Build / test evidence

- `make -C src/engine/hud/tests check` → `hud_selftest` 51, `hud_player` 16,
  `hud_effects` 89, `hud_icons` 34, `hud_text` 17 checks, **0 failures**.
- `make -C src/engine boundary` → `PAL boundary OK` (both new `.o` are in `$(OBJS)`;
  their only externals are `Hud_*`/`Text_*`, allow-listed).
- `make -C src/engine` → up to date; `hud_icons.o`/`hud_text.o` present and newer than
  sources, so the wildcard build already includes them.
- `./src/engine/tnp_engine --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\COMPANY.VBM'
  --frames 3` → frame 3, 5266 textured faces, exit 0.

**Note:** the two test binaries (`hud_icons_test`, `hud_text_test`) and the four new
sources are untracked; `make -C src/engine/hud/tests clean` leaves no binaries. Nothing
was committed.
