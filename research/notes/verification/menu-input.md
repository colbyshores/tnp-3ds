# Adversarial verification — menu input wiring (LEFT/RIGHT → Menu_Adjust)

- Verifier: `litellm/deepseek-v4.1-flash` (variant: high)
- Date: 2026-12-05
- Scope: uncommitted menu-input slice
  - `src/engine/input/input.h` (`INPUT_MENU_LEFT/RIGHT`)
  - `src/engine/input/input.c` (arrow → menu action queue)
  - `src/engine/input/tests/input_selftest.c`
  - `src/engine/input/tests/Makefile`
  - `src/engine/engine_frame.c` (menu branch routing + apply)
- Mode: read-only. Repo not edited except this file; Ghidra untouched;
  `/mnt/nas/Vaults` untouched.
- Verdict: **PASS WITH FINDINGS** — the wiring is functionally correct and every
  stated retail-meaning claim holds, but the slice removes the test runner's
  failure exit code (F1, must fix) and the engine routing is only covered by a
  hand-maintained copy, not the real code (F2).

## Command results (exact)

- `make -C src/engine/input/tests test` → `51 checks, 0 failures` (exit 0).
  Baseline at `HEAD` is 25 (26 `check(` occurrences incl. the helper definition).
- `make -C src/engine/menu/tests test` → `96 checks, 0 failures` (exit 0).
- `make -C src/engine/console/tests test` → `62 checks, 0 failures` (exit 0).
- `make -C src/engine -B` → links `tnp_engine`; no `warning:`/`error:` lines.
- `make -C src/engine boundary` → `PAL boundary OK` (exit 0).
- `./src/engine/tnp_engine --frames 2 --menu` → exit 0; frames 1–2 logged
  (`t_ms=0/15`, `faces 0/0`); menu opens via `Config.start_menu` →
  `MNU_Init` → `Menu_Open()` (`engine_subsystems.c:1280`).

## Claims

| # | Claim | Result | Evidence |
|---|-------|--------|----------|
| C1 | Retail 172/174 = value adjust, 173/175 = selection | **PASS (stronger than stated)** | Binary keyname struct table `{char*name; int code}` at `tnp.exe` VA `0x4f0778..0x4f0798` pins `0xAC=LEFTARROW, 0xAD=UPARROW, 0xAE=RIGHTARROW, 0xAF=DOWNARROW` (with `TAB=9, ENTER=13, SPACE=32, BACKSPACE=127` as sanity anchors). `menu-values.md:34-35,112-116` pins 172 decrement / 174 increment / 173-175 selection. Left/right are therefore decrement/increment, not a guess. |
| C2 | `PAL_KEY_LEFT/RIGHT` analogues exist and turn only in gameplay | **PASS** | `src/pal/pal.h:522-528`; `input.c:287-288` turn, `input.c:184-187` menu push; menu-open branch blocks `Input_Frame`. |
| C3 | Enum append is ABI-safe | **PASS** | `INPUT_MENU_NONE..BACK` = 0..4 unchanged; LEFT/RIGHT = 5/6. Only consumers are `input.c` and `engine_frame.c`; queue is `unsigned char`. No lookup tables / persisted values. |
| C4 | LEFT/RIGHT route to `Menu_Adjust(-1/+1)`, one step per edge | **PASS** | `engine_frame.c:253-254`; queue drained one action per loop. |
| C5 | Adjust runs the pending-command apply path; no double-apply | **PASS** | `engine_frame.c:256` calls `apply_menu_command()` after each edge; `Menu_TakePendingCommand()` consumes it (`menu.c:513-521`). `Menu_Adjust` composes `"<cvar> <value>"` as type 2 (`menu.c:468-472`); console set path reaches `Console_SetFloat` (`console.c:500`, `:267`). |
| C6 | No gameplay turn leak while menu open; console wins | **PASS** | Menu branch returns before `Input_Frame` (`engine_frame.c:263-269`); console branch returns and `Input_ClearMenuActions()` first (`:222-231`). |
| C7 | No command on BACK, and slider ACTIVATE is inert | **PASS** | `Menu_Back`/`Menu_Adjust` call `set_pending(NULL,0)` first; `activate_value_item` handles only types 0/1, so type 2/4 ACTIVATE records nothing (`menu.c:365-372`). Type 0/1 ACTIVATE commands are intended. |
| C8 | Tests/build/boundary/headless green | **PASS on numbers** | See command results; caveat F1 on exit status. |

## Findings

| ID | Sev | Location | Finding |
|----|-----|----------|---------|
| F1 | **Medium (must fix)** | `input/tests/input_selftest.c` end of `main` (`git diff` last hunk) | The diff deletes `return failures ? 1 : 0;`, so `main` falls off and returns 0. `make test` now passes even when checks fail. Proven by building a mutant (`/tmp/kilo/input_mut.c`, LEFT/RIGHT pushes swapped): `51 checks, 12 failures`, yet process exit = **0**. HEAD had the correct return; menu/console selftests still do. The reported `51/0` is only valid if a human reads stdout; the gate is broken. |
| F2 | **Low–Medium** | `input/tests/input_selftest.c:33-54`; `input/tests/Makefile` | "Same routing as engine_frame" is a hand-maintained **copy** (`route_menu_action`), not shared code. The test binary does not compile `engine_frame.c`, never calls `phase_input`, and never calls `apply_menu_command` (it only does `Menu_TakePendingCommand`). A swap/removal of `engine_frame.c:253-254` or of the apply call would leave all 51 checks passing. The console-apply half is covered only indirectly by the console selftest. |
| F3 | **Low (fidelity gap, not a regression)** | `menu.c:475-491` vs `menu-values.md:112` (type 1 row) | Retail flips a type-1 toggle with **Enter and both arrows** (`menu-values.md:112`). The slice routes LEFT/RIGHT only to `Menu_Adjust`, which handles types 2 and 4 but not type 1. The shipped menus have five toggles (`Joystick, Mouse, MIDI, CD, SFX`), so arrows on those items do nothing where retail toggles. Claim is scoped to "slider/choice", so this is an undisclosed residual rather than a false claim. |
| F4 | **Info** | `input/input.h:39`, `input/input.c:179` | Comments say the physical arrow names are "not pinned"; the binary keyname table does pin `0xAC=LEFTARROW`/`0xAE=RIGHTARROW` (C1). The mapping is correct, but the evidence is stronger than the comment admits; this is V-grade, not a port convention. |

## Residuals confirmed

- GAMMA cvar is registered `0.0..100.0` (`engine_subsystems.c:1248`) while retail
  slider bounds are `[lo,hi]` (0.3–1.0 for GAMMA); the menu clamp is correct but
  the console cvar range is wider. Disclosed.
- Type-4 choices (`Screen Size`, `Blit Overlays`) record no command and no
  renderer global is written; `Menu_Adjust` only moves `vals[i]` and never invokes
  a callback. Disclosed as a renderer-sink gap.
- Headless `--menu` opens the menu but cannot inject key edges, so it does not
  exercise the new routing; no joystick axis is mapped (`input.h:41-42`). True.

## Reproduction notes

- Retail keyname table: read-only PE parse of `research/bin/tnp_z_extract/tnp.exe`,
  `.data` at file offset for VA `0x4f0778`; each entry is 8 bytes
  (`[ptr][code]`); strings resolve at `0x4f0910..0x4f0978`.
- Mutation harness: copy `input.c` to `/tmp/kilo/input_mut.c`, swap
  `INPUT_MENU_LEFT`/`INPUT_MENU_RIGHT` pushes, compile `input_selftest.c` against
  it with the Makefile's include set, run. Result: 12 failures, exit 0 (F1).

---

# Re-verification — 2026-12-05 (post-fix)

- Verifier: `litellm/deepseek-v4.1-flash` (variant: high)
- Scope: re-check F1, F3, F4 fixes; confirm F2 unchanged and (c) routing intact.
- Mode: read-only; only this audit file appended.
- Verdict: **PASS WITH FINDINGS** — F1 and F3 are genuinely fixed and routing is
  intact; F4's new comment cites the wrong VA for LEFTARROW and `input.c` still
  carries the stale "not pinned" text.

## Command results (exact)

- `make -C src/engine/input/tests test` → `51 checks, 0 failures` (exit 0).
- `make -C src/engine/menu/tests test` → `98 checks, 0 failures` (exit 0).
- `rm -f src/engine/menu/menu.o && make -C src/engine` → rebuilds `menu.o` and
  links `tnp_engine`; no warnings/errors.
- `make -C src/engine boundary` → `PAL boundary OK` (exit 0).

## (a) Exit gate — F1 fixed: PASS

- Repo suite with a failing mutation (swap LEFT/RIGHT pushes in a `/tmp` copy of
  `input.c`): `51 checks, 12 failures`, **exit 1**. The target now fails.
- Same swap plus the `return failures != 0;` line deleted from a `/tmp` copy of
  `input_selftest.c`: `51 checks, 12 failures`, **exit 0**. This isolates the
  return as the gate and shows the old F1 behavior would recur only if it is
  re-deleted. Current source has `return failures != 0;`.

## (b) Type-1 toggle on both arrows — F3 fixed: PASS

- `menu_selftest.c:334-343`: `Menu_Adjust(1)` and `Menu_Adjust(-1)` on the
  `Joystick` item each yield `Menu_PendingCommand()=="JOYSTICK"` with
  `Menu_PendingType()==1`.
- `Menu_Adjust` toggles type 1 only when `cmd[0] != '\0'`, before the type-2/4
  branches (`menu.c:452-456`); it sets the cvar-name pending command and returns,
  leaving `vals[i]` untouched.
- Type-2 and type-4 behavior is unchanged and still asserted: `JoySensitivityX
  0.45`, `MIDI_VOLUME 0.95`, `CD_VOLUME 0.15`, and the type-4 "records nothing"
  checks all pass in the 98/0 run.

## (c) Engine routing intact: PASS

- `engine_frame.c:253-254` still routes `INPUT_MENU_LEFT → Menu_Adjust(-1)` and
  `INPUT_MENU_RIGHT → Menu_Adjust(1)`; `engine_frame.c:256` calls
  `apply_menu_command()` once per drained edge, then
  `Menu_TakePendingCommand()` clears it. Type 1 applies via the `type == 1`
  branch (`Console_SetFloat`, flip), type 2 via `Console_StuffCmd`. No
  double-apply path was introduced.

## (d) Comment accuracy — F4 PARTIAL / FAIL

| ID | Sev | Location | Finding |
|----|-----|----------|---------|
| F4a | **Low** | `src/engine/input/input.h:39` | Comment now correctly cites the key-name table, but the VA pair is wrong: it says `0xAC/0xAE ... (VA 0x4f0788/0x4f0790)`. In the binary table, `0x4f0788` is `DOWNARROW` (code `0xAF`); `LEFTARROW` is at `0x4f0798` (code `0xAC`) and `RIGHTARROW` at `0x4f0790` (code `0xAE`). Correct pair: `0x4f0798/0x4f0790` (or the string VAs `0x4f0930/0x4f093c`). |
| F4b | **Low** | `src/engine/input/input.c:178-180` | The comment still says "the physical names are not pinned", contradicting the fixed `input.h` comment and the binary evidence. |

The mapping claim itself is right (172/174 left/right); only the cited
address/documentation is inaccurate. F2 remains as previously documented: the
integration test mirrors `engine_frame` routing and no key-injection seam exists.
