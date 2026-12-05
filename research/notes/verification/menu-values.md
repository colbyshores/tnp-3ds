# menu-values.md — adversarial verification

- **Verifier:** `litellm/deepseek-v4.1-flash` (`variant: high`) — independent adversarial pass, not the drafter.
- **Date:** 2026-12-05
- **Draft under audit:** `research/notes/analysis/menu-values.md` (324 lines).
- **Scope:** the `src/engine/menu/` value model (`menu.c`, `menu.h`), the routing seam in
  `src/engine/engine_frame.c` (`apply_menu_command`, `phase_input`), and every decompilation citation the
  draft uses for value semantics.
- **Ground truth:** `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c` (read-only) plus an independent
  PE dump of `research/bin/tnp_z_extract/tnp.exe` using a throwaway `/tmp/kilo/dump_menu.py`
  (`item_t` stride `0xE8`, `menu_t` stride `0x1FD8`). Nothing under `/mnt/nas/Vaults` or the live Ghidra
  workspace was touched; no net files or net tests were touched; this file is the only write.

### Evidence notation

- `decomp:N` = line N of `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`.
- `menu.c:N` / `engine_frame.c:N` = current working-tree lines.
- VA `0xADDR` = virtual address in `tnp.exe` (ImageBase `0x400000`).

## Verdict

**PASS WITH FINDINGS.** The implementation and the pinned value data are correct, and the lane's own
tests/limits are honest. But one `confirmed` headline (§0.5 item 5, repeated in §3.4) is factually wrong
about retail, and several line citations in `confirmed` tables drift by 1–2 lines. F1 must be corrected
before this note is cited as authority; no code change follows from it.

## Findings

| id | severity | location | claim under test | evidence | fix |
|----|----------|----------|------------------|----------|-----|
| F1 | **MAJOR** (note) | draft §0.5 item 5, §3.4 | "`JOYSTICK` and `MOUSE` are not cvars … resolve to no-ops … the port does more than retail." | False. Retail registers both: `decomp:109351` `FUN_0042f910(&DAT_006c0fa0,"Joystick",DAT_00691448,1)` and `decomp:109352` `FUN_0042f910(&DAT_006c0e40,"Mouse",1,1)`. `FUN_0042f910` inserts new names into `DAT_006da364`, the list `FUN_0042fb60`/`CON_FindVariable` (`decomp:40348`) and `FUN_0042fbb0`/`CON_SetVariableValue` (`decomp:40376`) scan with `__strcmpi` (case-insensitive). So the item commands `JOYSTICK`/`MOUSE` resolve to those cvars and the toggle writes them — there is no unknown-name silent return. The cited item-command VAs are also wrong: the record's command buffers are `0x507C00` (`"JOYSTICK"`) and `0x507EB8` (`"MOUSE"`); `0x507AA0`/`0x507AD0` are empty bytes in the Controls record (item 0 flags/value region). The strings *do* exist, and that is exactly why they resolve. | Rewrite §0.5 item 5 / §3.4. Correct statement: both binaries register the names; no reads of `DAT_006c0fa0`/`DAT_006c0e40` were found beyond registration (and the port registers `JOYSTICK`/`MOUSE` with no readers either), so both toggles are probably functionally inert — but not because the names are unknown. Implementation needs no change. |
| F2 | MINOR | draft §3.1, §3.3, §6.1 | "`confirmed`" line citations. | Values are right; numbers drift. Sensitivity registrations are `decomp:49857` MouseX, `:49858` MouseY, `:49859` JoyX, `:49860` JoyY; the clamps are `:49862`–`:49865` (draft assigns `:49860`–`:49863`, i.e. it labels the *next registration* line as a clamp). GAMMA default is `:113262` (draft `:113261`); BRIGHTNESS default/clamp `:113274`/`:113275` (draft `:113275`/`:113276`); CONTRAST `:113276`/`:113277` (draft `:113278`/`:113279`). `rule_timelimit` is `:109035`, `rule_scorelimit` `:109036` (draft `:109034`/`:109035`); `rule_teammode` is `:109032`, outside the draft's `:109022`–`:109024`. Choice clamp stores are `:55494`/`:55600` (draft/port comment `:55492`/`:55598`); the sound label is `:55621`. `Console_StuffCmd` is `engine_frame.c:169` (draft §6.1 says `:166`). | Re-pin against snapshot_v2. Data itself verified correct. |
| F3 | MINOR | draft §5.6 (line 236) vs §6.4 (line 280) | Current port state. | §5.6 says "The port's Controls screen puts Remap last"; §6.4 says it "previously put Remap last" and is now first; `menu.c:89` parks `Remap Controls` first. §5.6 is a stale pre-change sentence. | Delete/reword §5.6's present-tense clause. |
| F4 | MINOR | `menu.c:479-487`, `menu.c:308-322` | §6.1 "implements the retail 172/174 rules exactly … choices step by 1 and clamp." | Retail stores the bound when the shadow is already past it: `decomp:55494` (`idx <= lo → idx = lo`) and `:55600` (`idx >= hi → idx = hi`); only the in-range case steps. The port returns without change (`if (idx <= lo) return;` / `if (idx >= hi) return;`). Identical for the shipped in-range seeds and for `idx == lo/hi`; differs for an out-of-range shadow. `Menu_SetItemValue` stores any float with no clamp, and `Menu_ItemValueText` prints it, so `Screen Size = 9` (bound 6) is reachable through the new API. No caller exists today (F5), so this is latent. | Clamp in `Menu_SetItemValue` (or on read) to retail's rule; then "exactly" holds. |
| F5 | MINOR (disclosed) | `engine_frame.c:244-247`, `:152-156` | Reachability of `INPUT_MENU_LEFT/RIGHT` and `Menu_Adjust`. | Only `INPUT_MENU_UP/DOWN/ACTIVATE/BACK` are wired; `INPUT_MENU_LEFT/RIGHT` do not exist, and `Menu_Adjust`, `Menu_SetItemValue`, `Menu_PendingValue` have **no** callers outside `src/engine/menu/` (`grep -rn` over `src`). So the slider `"<cvar> <value>"` route is exercised only by the §7 console run, not gameplay. §6.5.1 discloses this and does **not** imply left/right are live — credit the disclosure. Tension: §6.1's "the engine's existing non-type-1 branch routes it" reads live; add a cross-reference to §6.5.1. The `engine_frame.c:152-156` comment is now stale ("slider/choice/spin values are unpinned … shown via a console query") — `Menu_Activate` records nothing for types 2/4/6 and `Menu_Adjust` records `cvar value`. That file is outside this lane's diff. | One cross-reference in §6.1; stale comment left for the owning lane. |
| F6 | OBSERVATION | draft §7 | "`make -C src/engine` builds clean, no warnings." | `make -C src/engine` returned "Nothing to be done for 'all'" (`menu.o`/`tnp_engine` newer than `menu.c`), so a from-scratch warning-free build was not independently reproduced. The menu test target did compile `menu.c` (94/0), and the run binary is current. | Optional: force a clean rebuild before quoting the warning-free claim. |

## Independently confirmed (positive)

- **Record dump reproduces §3 exactly.** 17 records, stride `0xE8`; all 10 sliders `[0,1]` with GAMMA
  `lo=0.3`; Screen Size `0..6` (`flags 0x12`); Blit Overlays `0..2`; type-6 spins `0..1000`; type-3
  text `hi=12`; the 8 type-4 items have empty `command`; the 8 toggles carry
  `JOYSTICK`/`MOUSE`/`MIDI_ACTIVE`/`CD_ACTIVE`/`SND_ACTIVE`/`RULE_MONSTERS`/`RULE_TEAMMODE`/
  `RULE_RESPAWN`; every MENU.TXT label id matches (and `MENU.TXT` 1/2 are `ON`/`OFF`).
- **Enter routing** (`decomp:55356-55390`) handles only types 0/1/3/5; 2/4/6 fall through — matches §0.2
  and `activate_value_item` (`menu.c`, records only types 1 and 0).
- **Type-2 step/guards** `0.05`, `lo < v` / `v < hi`, clamp to bound (`decomp:55600-55610`, `:55620+`)
  match `Menu_Adjust` for in-range values.
- **Type-4 clamp/no-wrap** confirmed at `decomp:55492-55497` / `:55598-55603` (see F4 for the
  out-of-range nuance). **Type-6** step `1` and guards confirmed (`:55518`, `:55625`).
- **Toggle sink** `set(cvar, value == 0)` at `decomp:55367`/`:55467`/`:55565` matches
  `apply_menu_command` (`engine_frame.c:167`).
- **`CON_SetVariableValue`** (`decomp:40376`) skips string cvars (`+0x08 != 0`), clamps only when flag
  bit 0 is set, then fires the change callback — matches §0.3 and the port's `CON_FLAG_CLAMP` usage.
- **Callbacks:** Video open `0x444820` (`:58312`) reseeds the index from `0x6991CC`/`0x69920C`; Blit
  `0x4449a0` (`:58488`) writes the force pair and label; Skill `0x444d70` sink `_DAT_006c12ac`; Team
  `0x444ff0` sink `_DAT_006d734c`; Handicap `0x444e60`; Screen Size `0x444f20` (0.5→1.0, idx 5 →
  `0x41d8c0(1)`, idx 6 → `0x41d8c0(0)`, sink `DAT_006bc5d4`). All match §3.2/§3.3.
- **Tests:** `make -C src/engine/menu/tests test` → **94 checks, 0 failures**.
- **Boundary:** `make -C src/engine boundary` → `PAL boundary OK`, no undefined symbols.
- **Runtime:** `./tnp_engine --frames 1 '+GAMMA 0.75' '+GAMMA'` → `GAMMA = 0.75 [0.00, 100.00]`, exit 0;
  `./tnp_engine --frames 2 --menu` → frames 1–2, exit 0.

## Reproduction for F1

```
grep -n '"Joystick"\|"Mouse"' ~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c   # 109351, 109352
python3 /tmp/kilo/dump_menu.py                                                    # Controls item 1/4 cmd
```
The dump prints `[ 1] … cmd='JOYSTICK'` and `[ 4] … cmd='MOUSE'`; reading the VAs directly gives
`0x507C00 -> "JOYSTICK"`, `0x507EB8 -> "MOUSE"`, while `0x507AA0`/`0x507AD0` are empty. `FUN_0042fb60`
searches `DAT_006da364` with `__strcmpi`; `FUN_0042f910` inserts into that same list.

## Verdict rationale

F1 is a factual error in a `confirmed` headline that changes the toggle-parity story, so the note is not
yet safe to cite as authority even though the code is right. F2–F3 are citation/consistency hygiene;
F4 is a latent edge mismatch reachable only through the currently-uncalled `Menu_SetItemValue`; F5–F6
are disclosed limits. Fix F1–F4 text and the note is a clean authority for the menu values.
