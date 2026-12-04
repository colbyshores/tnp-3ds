# Menu Core Verification

Verifier: litellm/deepseek-v4.1-flash (variant: high)
Date: 2026-12-04
Scope: menu state machine, draw path, engine wiring, input queue, tests, comment
accuracy. Files read (and no others): `menu/menu.c`, `menu/menu.h`,
`menu/tests/menu_selftest.c`, `input/input.c` (queue + HandleKey edges),
`engine_frame.c` (phase_input/phase_render/live_blit), `engine_subsystems.c`
(MNU_Init/Shutdown, con_cmd_menu, row 12), `engine_main.c` (--menu parse/usage),
`config/config.c/.h` (start_menu), `text/text.h` (Font API). Budget kept well
under 700 lines; no Xvfb, no git, no vault/Ghidra.

Verdict: PASS WITH FINDINGS. No blocking defects. State machine, drawing,
wiring, and queue semantics are correct. One MEDIUM accuracy gap: a selected
skill and `MENU_ACT_START` have no engine consumer, so "starts the game" is
overstated. Remaining items are LOW/INFO.

## Command results (exact)

| Command | Result |
|---|---|
| `make -C src/engine/menu/tests test` | `20 checks, 0 failures` |
| `make -C src/engine/input/tests test` | `15 checks, 0 failures` |
| `make -C src/engine` | `Nothing to be done for 'all'.` |
| `make -C src/engine boundary` | `engine-object undefined symbols:` / `PAL boundary OK` |
| engine `--menu --frames 2` | exit 0; mounts 2 packs (2169+23 entries, 2192 index); MAP loaded; PLAYER spawned slot 258; frames 1-2 `faces 0/0 spans 0 munge 0`; clean zone/res release. Menu branch drew backdrop+text (faces 0), so no world render. |

## A. State machine — PASS

- Item counts/order match header and retail-slice intent: Main 4
  (`Single Player`, `Multiplayer`, `Options`, `Quit`), Skill 5
  (`Recruit`,`Mercenary`,`Commando`,`Legionnaire`,`Back`), Multi 3
  (`Host Game`,`Join Game`,`Back`), Options 1 (`Back`) — `menu.c:17-22,31-40`.
- Wrap: `Menu_Move` uses modulo with negative correction — `menu.c:103-111`.
- Activate transitions: Main 0->Skill, 1->Multi, 2->Options, else Quit+close
  (`menu.c:116-120`); Skill <4 stores `g_skill`, raises START, closes; index 4
  returns Main sel 0 (`122-131`); Multi only `Back` (sel 2) returns Main sel 1,
  Host/Join parked (`132-134`); Options -> Main sel 2 (`135-138`).
- `Menu_Back` parent selection is symmetric: Skill->Main sel0, Multi->Main sel1,
  Options->Main sel2, Main->closed (`144-152`).
- Action consumption: `Menu_TakeAction` pops once and clears (`154-159`);
  `Menu_Open` resets selection and clears stale action (`60-65`); `Menu_Close`
  just closes, re-entry re-initializes via `Menu_Open`. Quit sets action then
  closes, so the action survives the close until phase_input reads it.

## B. Draw — PASS

- Backdrop cleared with `memset(fb,0,w*h)` before any early return
  (`menu.c:167-171`), so NULL font still blanks the frame; NULL `fb`/non-positive
  dims return 0 without dereferencing (`167`).
- Font: `font` argument wins, else `Menu_Font()`; NULL/`count==0` yields
  backdrop-only (`163,170`). `Menu_Font` returns NULL when load failed (`71-74`).
- `strncat` bounds correct: prefix bounded by `sizeof-1`, name bounded by
  `sizeof(line)-strlen(line)-1`, so `96`-byte line cannot overflow (`176-179`).
- Footer y `h - lineHeight - 8` may go negative on tiny h, but `Text_Draw`
  clips to `[0,w)x[0,h)` (text.h contract), so it is safe (`menu.c:183-184`).
- Clipping is delegated to `Text_Draw` for all draws; correct for 320x200.
- Font lifetime: `g_font` is static/zero-init, loaded in MNU_Init (slot 12,
  after RES slot 1) and freed in MNU_Shutdown, which runs before RES_Shutdown
  in the reverse-order shutdown — blob owner outlives the font (`text.h:43-62`,
  `engine_subsystems.c:874-884,897-910`).

## C. Engine wiring — PASS

- `--menu` default 0 (`config.c:188`), parsed to 1 (`config.c:239-240`);
  `engine_main` accepts it as value-less without consuming the next token
  (`engine_main.c:675-678`); usage documented (`engine_main.c:451`) and config.h
  documents it (`config.h:111-113,129`).
- MNU is table row 12 with `MNU_Init/MNU_Shutdown` (`engine_subsystems.c:909`);
  MNU_Init runs `Menu_Init` then conditionally `Menu_Open` (`874-880`).
- phase_input: menu branch runs after `PAL_Input_Pump`, drains the queue,
  applies Up/Down/Activate/Back, checks `Menu_TakeAction()==MENU_ACT_QUIT` ->
  `Engine_RequestQuit`, and returns before `Input_Frame`, so player input is
  skipped while open (`engine_frame.c:69-88`). Closed path calls
  `Input_ClearMenuActions` to drop gameplay edges (`84`).
- phase_render: menu branch is placed after framebuffer/stride validity but
  before the `map==NULL` check, draws into `live_fb`, zeroes `faces_drawn`, and
  calls `live_blit` (`engine_frame.c:166-185`). HUD is skipped because the
  branch returns before `Hud_Draw` (`232`).
- Console `menu` toggles `Menu_Close`/`Menu_Open` (`engine_subsystems.c:824-831`,
  registered `846`). Shutdown order is correct (menu before resource).

## D. Input queue — PASS

- Edge detection: pushes only on `down && !g_key[key]`, so key repeat cannot
  flood the queue (`input.c:94-104`).
- Mapping: Enter/Space -> ACTIVATE, Escape -> BACK, Up/W -> UP, Down/S -> DOWN
  (`input.c:95-102`); `InputMenuAction` enum has `NONE=0` as sentinel, matching
  `TakeMenuAction` (`input.h:35-39`, `input.c:72-81`).
- Capacity 8, overflow silently drops (`input.c:30,63-70`); safe because the
  open-menu drain runs every frame. Closed-menu path clears all each frame
  (`input.c:83-86`, `engine_frame.c:84`); open-menu path drains to empty; so
  stale gameplay actions cannot leak into a menu, and Init also clears
  (`input.c:137`).

## E. Tests — PASS, with gaps

- The 20 menu checks assert concrete values (selection, counts, titles, action
  enums, skill index, draw return, backdrop bytes), so each can fail if the
  behavior regresses; they are not no-op/crash-only checks.
- Gaps (LOW): (1) after `MENU_ACT_QUIT` the suite never re-checks
  `Menu_TakeAction()==MENU_ACT_NONE`; only START consumption-once is checked
  (`menu_selftest.c:55,66`). (2) Host parked is checked; Join parked is not.
  (3) No draw test for edge clipping or the small-h footer negative-y path.
  (4) Escape-at-main is covered at unit level via the `Menu_Back` main-closes
  check (`82-83`), not via the input mapping. (5) Queue overflow/stale-action
  integration is untested here (input suite covers clear/drop). No engine-start
  assertion exists because there is no engine-start implementation (see F1).

## F. Findings

### F1 — MEDIUM — Skill selection / `MENU_ACT_START` is not consumed by the engine
`grep` over `src/engine` shows `MENU_ACT_START` and `Menu_Skill()` referenced
only in `menu/tests/menu_selftest.c`. `phase_input` reads the action and checks
only `MENU_ACT_QUIT` (`engine_frame.c:80`); a START action is silently
discarded, and `g_skill` is never read. Selecting Commando therefore only
closes the menu and reveals the already-booted world (coordinator observed
`collected=6285, faces=5266` because the map was loaded at startup, not because
selection started it). The test label "skill selection starts the game" and the
"Return started the world" narrative overstate behavior. This matches the known
"skill has no gameplay effect yet" gap, but the test name/comment should not
claim a start. Severity MEDIUM for accuracy; not a crash/regression.

### F2 — LOW — "instead of the loaded world" is inaccurate
`config.h:111` and `engine_main.c:451` say `--menu` boots "instead of the loaded
world", but RES/MAP/PLAYER spawn still occur at boot (engine log shows MAP loaded
and player slot 258); the menu only overrides input and render. Wording should be
"instead of the world view".

### F3 — LOW — Post-close actions are still drained
In phase_input the while-loop keeps applying queued actions after `Menu_Activate`
has closed the menu (Quit or Skill). The now-CLOSED screen makes Up/Down/Activate
no-ops (`menu.c:103-141`), and QUIT is still checked after the loop, so there is
no user-visible defect — but the drain does not stop at the state-changing action.

### F4 — INFO — `Menu_Draw` assumes `fb` spans exactly `w*h`
The backdrop `memset(fb,0,w*h)` (`menu.c:169`) is correct for every in-tree caller
(test buffer `64*64`, render `LIVE_W*LIVE_H`), but the API does not carry a buffer
length, so a caller passing a smaller buffer would overrun. Documented contract is
fine; note only.

### F5 — INFO — Repeated `Menu_Init` without `Menu_Shutdown` would leak
`Menu_Init` assigns `g_font_ok = Text_FontLoad(...,&g_font)` into a font that may
already own a blob (`menu.c:48`, text.h:57-61). Static zero-init makes the first
call correct and subsystems init once, so this is not triggered; a defensive
`Menu_Shutdown`-style guard would harden it.

## Positive confirmations
Counts/order/wrap; Quit closes and is consumed once by phase_input; Back symmetry;
draw clears backdrop, clips via Text_Draw, and survives NULL font; font loaded
after RES and freed before RES; `--menu` default/parse/usage; slot-12 init order;
menu-before-player-input and menu-before-map render ordering; HUD suppressed;
console toggle; edge-only queue with capacity 8 and closed-clear/open-drain.

## Menu fixes re-verification

Verifier: litellm/deepseek-v4.1-flash (variant: high). Date: 2026-12-04.
Re-read only: `menu.c` Menu_Init, `engine_frame.c/.h` phase_input +
Engine_MenuSkill, config/usage comments, renamed menu test. No other edits.

Commands (exact):
- `make -C src/engine/menu/tests test` -> `20 checks, 0 failures`
- `make -C src/engine/input/tests test` -> `15 checks, 0 failures`
- `make -C src/engine` -> `Nothing to be done for 'all'.` (up-to-date; no compile errors)
- `make -C src/engine boundary` -> `PAL boundary OK`

### Statuses

- **F1 — FIXED.** `g_menu_skill` (-1 init) is written on `MENU_ACT_START`
  (`engine_frame.c:52,87-90`), exposed by `Engine_MenuSkill()` (`380`) and
  declared in the header (`engine_frame.h:27`). Test renamed to
  "closes the menu and records the skill" and still asserts
  `MENU_ACT_START && Menu_Skill()==2` (`menu_selftest.c:65`). The pre-loaded
  world is now documented in the getter comment (`engine_frame.h:25-28`).
- **F2 — PARTIAL.** Usage (`engine_main.c:452`) and the `Config_Load` doc block
  now say "menu open over the loaded world; menu owns input/render until it
  closes". The field comment at `config.h:111` still reads "boot into the main
  menu instead of the world." Update that last comment for consistency (LOW).
- **F3 — FIXED.** The drain loop breaks as soon as `Menu_IsOpen()` goes false
  (`engine_frame.c:80-81`).
- **F5 — FIXED.** `Menu_Init` frees an already-owned font and clears
  `g_font_ok` before reloading (`menu.c:44-52`); `Menu_Shutdown` guards on the
  same flag (`55-60`). No double free.
- **F4 — remains INFO** (unchanged; all callers pass an exact `w*h` buffer).

### New-defect checks

- **break-before-TakeAction loses the action? NO.** The `break` exits only the
  input-drain loop; `Menu_TakeAction()` is unconditional after it
  (`engine_frame.c:83-91`), so a close produced by Activate still has its
  QUIT/START popped and handled.
- **Engine_MenuSkill persistence:** static `-1`, written only on START, never
  cleared on menu close; returns the last skill indefinitely. Correct for the
  difficulty slice. INFO: it is not reset if the engine/subsystem is
  re-initialised in one process; single-run engine makes this inert.
- **Menu_Skill after close:** valid; `g_skill` is reset only in `Menu_Init`, so
  it survives the close that triggers the START action.
- **Double free in Menu_Init/Shutdown:** none; both paths zero `g_font_ok`
  immediately after `Text_FontFree`.
- **Includes/warnings:** `Engine_MenuSkill` is declared and defined; build and
  boundary link clean, no new warnings surfaced (target already up to date).

Re-verification verdict: **PASS** for F1/F3/F5; **F2 PARTIAL** (one stale field
comment, no functional impact). No new defects.
