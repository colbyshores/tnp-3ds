# Console UI overlay (subsystem 11) — adversarial audit

- **Date:** 2026-12-04
- **Verifier model:** `litellm/deepseek-v4.1-flash` (`variant: high`) — the standard adversarial
  verifier. This is an independent model from the drafter, not a superior one.
- **Scope:** `src/engine/console/ui.{c,h}`, `console/tests/*`, console branches in
  `src/engine/input/input.{c,h}`, `src/engine/engine_subsystems.c` (CON_Init/Shutdown/print bridge),
  `src/engine/engine_frame.c` (phase_input/phase_render), and `research/notes/analysis/console-config.md`
  §3 as the authority. Read-only; one file written.
- **Method:** line-by-line inspection plus the required build/test/run commands. The live Xvfb
  backquote screenshot is coordinator evidence and was not reproduced here.

## Verdict

**PASS WITH FINDINGS (conditional) — final check.** No High-severity or blocking defect: 23 console
checks and 25 input checks pass, the engine builds, and the boundary check is clean. CU-04 and CU-08
are now behaviorally fixed (submit echo is `> `; NULL font draws backdrop only and returns 0), CU-09
is fixed (prompt clamped inside the panel), CU-13 is fixed for per-frame cancellation (the zeroing is
opening-frame-only and the flag resets on close), and CU-14 is fixed (close clears mouse motion).
Residual doc nits remain: `ui.h:65` still says `"] input"` and `ui.h:66` still says "Returns pixels
written" although backdrop pixels are not counted. CU-13's one-time horizontal zero on the opening
frame still changes a mid-air jump arc; vertical momentum is preserved. No new defect found in the
velocity flag lifecycle, prompt-y clamp, `max_lines` zero case, or caller-font handling.

## Findings

| ID | Sev | Area | Finding | Evidence |
|---|---|---|---|---|
| CU-01 | **Medium** | Engine/input routing | While the console is open, `phase_input` returns before `Input_Frame`, so `g_mouse_dx/g_mouse_dy` are never reset. Mouse motion accumulated during console use is applied as one large yaw/velocity step on the first frame after close. The same bypass leaves the last non-zero entity velocity in place while `World_Tick` keeps running, so the player can keep gliding until the console closes (decay depends on the motion hook, not inspected). | `engine_frame.c:110-113`, `input.c:232-236` (reset only in `Input_Frame`), `input.c:172-177`; world tick still runs at `engine_frame.c:171-174`. |
| CU-02 | **Medium** | Engine/input routing | In the gameplay branch the console overlay is drawn only after `map == NULL` and framebuffer-size early returns. With no map (default `start_menu=0`), or a failed map load, or a surface below 320x200, an open console is invisible. The menu branch draws it correctly. | `engine_frame.c:239-252` early returns vs overlay at `engine_frame.c:302-303`; `config.c:188` defaults `start_menu=0`. |
| CU-03 | Low | Input/authority | Escape does not close the console. Retail `CON_KeyboardInput` closes on Escape (`console-config.md` §3.2); here Escape only queues `INPUT_MENU_BACK`, and the open-console loop discards menu actions. | `input.c:162-163`; `engine_frame.c:93-113`. |
| CU-04 | Low | Draw/authority | The prompt is `"] "` and the submit echo is `"] "`, but the retail prompt is `'>'` forced into column 0 (`console-config.md` §3.2). This is an undocumented visual divergence. | `ui.c:173`, `ui.c:249-250`; authority §3.2 line 268. |
| CU-05 | Low | Ring scrollback | Wrap is eager: writing the 63rd column immediately advances to a new row, so a 63-character line followed by `\n` advances twice and inserts a spurious blank scrollback row (`LineCount` becomes 3 for what should be one line). A full 63-char row also always leaves an empty current row counted in `g_count`. | `ui.c:104-107` then `ui.c:35-45`; init/clear count at `ui.c:55`, `ui.c:87`. |
| CU-06 | Low | Engine/input routing | Menu edges are queued by `Input_HandleKey` even in console mode. `phase_input` clears them only while the console is open (and on the open transition), not on the close transition, so an Enter/Space/Esc/Up/Down/W/S edge queued before a same-batch backquote close can reach an open menu behind the console. | `input.c:160-167`; `engine_frame.c:84-92` clears on open, `engine_frame.c:110-113` clears only while open; no clear on close. |
| CU-07 | Low | Input queue | `Input_SetConsoleMode` zeroes the console ring. The engine calls it on the toggle transition, so a second backquote already queued in the same input batch (or any other already-queued console event) is silently dropped. | `input.c:92-96`; called at `engine_frame.c:87,90`. |
| CU-08 | Low | Draw contract | Header says a `NULL` font draws the backdrop only, but `ConsoleUI_Draw` falls back to `ConsoleUI_Font()`, so with a font loaded a `NULL` argument draws text. Header also says it returns "pixels written", but backdrop pixels are not counted (a backdrop-only draw returns 0). | `ui.h:61-63` vs `ui.c:220`, `ui.c:232-238`, `ui.c:254`. |
| CU-09 | Low | Draw clipping | The prompt's y is not clamped to `panel_h`; the layout can put the input line partially or wholly below the backdrop. At the self-test's 80x60 with its 2px synthetic line height, `panel_h=40`, `max_lines=19`, prompt starts at y=40 and writes rows 40-41 below the panel. Tiny heights clip the input entirely. The test only samples the last row, so it misses this. | `ui.c:240-253`; test `console_ui_selftest.c:97` checks only `fb[59*80]`. |
| CU-10 | Low | Authority/fidelity | The overlay draws a flat backdrop and loads `fonts\console.sfd` as the text font. Authority §3.4 says retail `CON_Draw` uses `fonts\scifnt.sfd` for text with `console.sfd` as the background art; the port neither uses `scifnt.sfd` nor draws the `console.sfd` background. If this is a deliberate port decision it is undocumented. | `ui.c:67`, `ui.c:232-236`; authority §3.4 lines 303-304. |
| CU-11 | Low | Overstated header | The header claims "`CON_Init` allocates a 16384-byte output ring = 256 rows x 64 columns". The implementation allocates no ring: it is a static `char[256][65]` row store (16640 B) with a NUL per row and no `& 0xff` masking. Functionally close for ASCII scrollback, but not the claimed retail layout. | `ui.h:5-6` vs `ui.c:10`, `ui.c:27-33`; authority §3.1 lines 243-247. |
| CU-12 | Info | Tests | All 21 console checks are real predicates and can fail, but coverage misses the risky boundaries: >256-row rollover, >32-entry history rollover, exact-63-char + `\n`, empty Enter, input length cap, empty history, `Line()` out-of-range, `NULL`-font contract, tiny-height/320x200 draw, and whether `fonts\console.sfd` actually loads. Draw assertions only prove "some pixels" and one backdrop pixel. | `console_ui_selftest.c:44-98`; no production-font assertion (`ConsoleUI_Font()` is never checked non-NULL). |

## Verified

**Ring (`ui.c`)**
- `g_rows` is 256 rows; 63-char wrap, `\n`, `<= 0x1f` drop (including `\r`), empty-line handling,
  `Clear`, and init state are implemented as described.
- Oldest-row tracking (`g_first`/`g_count`) is correct by inspection across the 256-row boundary:
  rows 0..255 retained, then `g_first` advances with `g_row`; `Line(i)` = `(g_first+i)%256`.
- Long input is char-by-char; no write beyond the 65-byte row. `Line()` bounds-check returns `""`.
- The `console_ui_selftest` run: **21 checks, 0 failures** (wrap, control drop, history, submit-once,
  backdrop, NULL fb).

**Input/history**
- Char range 0x20..0x7e; max 255 chars, NUL-terminated; backspace; Enter echo/history/submit;
  `TakeLine` consumes once; history ring 32 with oldest-drop shift; up/down positions and empty
  history return handled; input cleared after submit. Unshifted letters and the implemented unshifted
  punctuation map correctly.
- The input selftest run: **24 checks, 0 failures**, including backquote toggle while closed,
  text ignored while closed, and char/enter/backspace/history events in console mode.

**Draw**
- Backdrop is written only inside `[0,w) x [0,panel_h)`; `Text_Draw` clips to `[0,w) x [0,h)`, so no
  out-of-bounds writes for `w/h <= 0`, tiny sizes, or lines past the bottom.
- `NULL` fb is a no-op; panel height is `h*2/3` (clamped to `h` when too small); output lines are
  selected from the newest `max_lines` and the prompt follows.

**Engine/input routing**
- Backquote is delivered on the key-down edge before console-mode gating; `SetConsoleMode` gates all
  other console events; console input returns before menu/player handling and clears queued menu
  actions while open; Enter commits via `ConsoleUI_KeyEnter` + `TakeLine` and
  `Console_StuffCmd(line, 1)` (human gate).
- `CON_Update` drains frame commands every frame; `World_Tick` still runs while the console is open
  unless the menu is open.
- Overlay is drawn after the menu (menu branch) and after world+HUD (gameplay branch when a map is
  loaded). `CON_Init` runs after `RES_Init`; shutdown is reverse order, so `ConsoleUI_Shutdown` frees
  the font before `RES_Shutdown` — font lifetime is correct.
- Required commands: console test **21/0**, input test **24/0**, `make -C src/engine` → **"Nothing to
  be done for 'all'"**, `make ... boundary` → **"engine-object undefined symbols:" (empty) then "PAL
  boundary OK"**. Runtime `--frames 2 '+echo hello'` → **exit 0**, `INFO: hello`, frames 1/2 reported,
  no crash.

## Not verified

- Runtime >256-row rollover and >32-entry history rollover; these are correct by inspection only.
- Exact-63-column + `\n` behavior, empty Enter, max-length input, and history-full shift were not
  exercised by the self-tests.
- The real backquote/open/type/Enter engine path was not re-run by this audit; the coordinator's
  Xvfb run and `/tmp/kilo/conui_cmd.png` are the only live-overlay evidence. The required headless
  run keeps the console closed, so it does not exercise `ConsoleUI_Draw` or the prompt.
- Draw at the real 320x200 surface with the real console font was not reproduced; CU-09's bleed was
  derived from the layout math and the synthetic-font self-test geometry.
- Whether the world motion hook damps the stale velocity in CU-01 was not inspected (out of this
  file's narrow scope); the mouse-delta carryover is code-certain.
- No cursor left/right movement, Tab completion, PageUp scrollback, paste, slide animation,
  `con_*` cvars, or the `> ` prompt are implemented. Shifted punctuation/uppercase are not reachable
  (unshifted by design).
- The boundary target explicitly whitelists `ConsoleUI_*` and `strncpy`, so its "OK" does not prove
  those symbols resolve; the successful engine link does.

## Overstated

- `ui.h:5-7` presents a 16384-byte allocated 256x64 retail ring as the pinned model; the code is a
  static 256x65 C-string row store (CU-11).
- `ui.h:62` promises "A NULL font draws the backdrop only"; the implementation falls back to the
  loaded font (CU-08).
- `ui.h:63` promises "Returns pixels written"; backdrop pixels are excluded (CU-08).
- The module header cites `console-config.md` §3 for the font, but §3.4 names `fonts\scifnt.sfd` as
  the draw font and `console.sfd` as background; the port uses neither in that role (CU-10).
- There is **no** false claim of cursor movement or Tab completion in `ui.h`/`ui.c`; those retail
  features are simply absent (correctly listed as scope limitations, not overstated as present).

## Console UI fixes re-verification

- **Date:** 2026-12-04
- **Scope:** changed regions only. Verdict updated above; this section supersedes the old status of
  the findings below.
- **Commands (all run):**
  - `make -C src/engine/console/tests -f Makefile.ui test` → **23 checks, 0 failures** (adds
    `63 chars + newline does not add a blank row` and `ring rollover keeps the newest 256 rows`).
  - `make -C src/engine/input/tests test` → **25 checks, 0 failures** (adds
    `Escape closes the console (toggle event)`).
  - `make -C src/engine` → **"Nothing to be done for 'all'."**
  - `make -C src/engine boundary` → **"engine-object undefined symbols:"** (empty) then
    **"PAL boundary OK"**.

### Status

| ID | Status | Re-verification |
|---|---|---|
| CU-01 | **Fixed** | `engine_frame.c:111-127` now calls `Input_ResetMouse()` every open frame and zeroes the live player's horizontal velocity while the console owns input; `Input_Frame` remains skipped. The mouse-delta snap and repeated-frame drift are gone. New side effect is CU-13. |
| CU-02 | **Fixed (map-null)** | `engine_frame.c:266-271` draws the overlay and calls `live_blit` before the map-NULL return. The earlier `stride/height < LIVE_W/LIVE_H` guard at `engine_frame.c:256` is still before the overlay, but that is an engine-wide surface guard, not console-specific. |
| CU-03 | **Fixed (frame-boundary)** | `input.c:158-160` queues `INPUT_CONSOLE_TOGGLE` on Escape while console mode is on. The same-pump case where Escape follows backquote before `Input_SetConsoleMode(1)` has run still queues menu-back instead (mode is read at key time), but this resolves on the next frame; no persistent failure. |
| CU-04 | **Partial** | The drawn live prompt is `> ` (`ui.c:259-260`), but `ConsoleUI_KeyEnter` still echoes `"] "` (`ui.c:183`), and `ui.h:65` still documents `"] input"`. Scrollback after submit therefore shows `] <line>`, not `> <line>`. |
| CU-05 | **Fixed** | `g_just_wrapped` is set after a 63-column wrap (`ui.c:113-116`) and swallowed on the immediately following newline (`ui.c:100-106`); any ordinary character clears it first (`ui.c:110-112`), so a later newline is not swallowed. The added test (`console_ui_selftest.c:65-75`) checks `LineCount()==2`, 63 chars, then an empty current row. Logic checked for wrap→text→newline and wrap→newline→text; both behave correctly. |
| CU-06 | **Fixed** | The close branch now calls `Input_ClearMenuActions()` (`engine_frame.c:85-88`), so menu edges queued before/during the closing toggle are dropped. |
| CU-07 | **Accepted** | `Input_SetConsoleMode` still zeroes the console queue (`input.c:98-101`); the toggle + same-frame text case remains a documented limitation. |
| CU-08 | **Not fixed** | `ui.c:230` still does `font != NULL ? font : ConsoleUI_Font()`, so a NULL argument draws the loaded font, and `ui.c:247-248`/`264` still return before counting backdrop pixels. `ui.h:65-66` still promises "A NULL font draws the backdrop only" and "Returns pixels written". The self-test only checks NULL `fb` (`console_ui_selftest.c:126`), never NULL font. |
| CU-09 | **Not fixed** | `ui.c:250-263` still uses `max_lines = panel_h/lh - 1` and starts text at `y=2`; nothing clamps the prompt bottom to `panel_h`. At the test's 80x60 surface and 2px synthetic line height: `panel_h=40`, `max_lines=19`, prompt y=40, glyph rows 40-41 — below the backdrop. The test still samples only row 59 (`console_ui_selftest.c:125`), so it passes while the bleed remains. |
| CU-10 | **Fixed (documented)** | `ui.h:12-14` now explicitly states the backdrop is a solid palette index and the retail console background art is not reproduced. The font deviation (`fonts\console.sfd` used as the text font rather than `fonts\scifnt.sfd`) is now explicit; retained as a documented port choice. |
| CU-11 | **Fixed** | `ui.h:6-9` now says the 256x64 output model is stored as 256 NUL-terminated 64-column rows rather than the literal 16384-byte buffer. Matches `ui.c:10`, `ui.c:27-33`. |
| CU-12 | **Fixed/Improved** | Console tests are 23 (exact-63 and 300→256 rollover added); input tests are 25. The live backquote path was coordinator-verified. Residual gaps: no NULL-font assertion, no prompt-boundary assertion, and history rollover >32 is still untested. |

### New/re-checked defects

| ID | Sev | Finding | Evidence |
|---|---|---|---|
| CU-13 | **Low** | Opening the console now zeroes the player's horizontal velocity **every frame** while open, preserving only `v[2]`. This stops drift but also cancels horizontal momentum during a jump/fall (jump arc becomes vertical), and cancels knockback/conveyor-style horizontal motion for as long as the console is open. On close, `Input_Frame` only restores velocity from currently held keys, not the pre-open impulse. | `engine_frame.c:117-125`; vertical preserved explicitly. |
| CU-14 | Info | Mouse reset runs only inside the `ConsoleUI_IsOpen()` branch at the end of `phase_input` (`engine_frame.c:111-113`). On the frame the closing toggle is processed, the branch is skipped, so mouse motion delivered in that same pump is applied by `Input_Frame`. This is one frame of delta, not a backlog, because the prior open frames reset each time. | `engine_frame.c:111-113`, `engine_frame.c:161`; `input.c:92-96`. |

### Residual notes

- The map-NULL console path redraws only the console panel; `live_fb` is static (`engine_frame.c:232`)
  and is not cleared, so the uncovered top third could show stale pixels if `map` ever becomes NULL
  after a map was rendered. No map-unload path was found; Info only.
- CU-05's `g_just_wrapped` is not cleared by a dropped control byte; for CRLF after a full row this
  is desirable (the following `\n` is swallowed), but a lone `\r` followed later by a newline could
  also swallow it. Edge case, not currently reachable from the console input path.
- The engine boundary target still whitelists `ConsoleUI_*` and `strncpy`, so its "OK" does not prove
  those symbols resolve; the successful engine link does.

## Final console UI checks

- **Commands:** console **23 checks, 0 failures**; input **25 checks, 0 failures**;
  `make -C src/engine` → **"Nothing to be done for 'all'."**; boundary →
  **"engine-object undefined symbols:"** (empty) then **"PAL boundary OK"**.
- **Scope:** `ui.c` Draw/KeyEnter, `ui.h`, `engine_frame.c` console branch only.

| ID | Status | Final check |
|---|---|---|
| CU-04 | **Fixed (behavior)** | `ConsoleUI_KeyEnter` echoes `"> "` (`ui.c:183`) and `ConsoleUI_Draw` uses `'>'` (`ui.c:264-265`). `ui.h:65` still says `"] input"` — stale doc only. |
| CU-08 | **Fixed (behavior)** | `ui.c:230` uses the caller font as-is; NULL reaches the backdrop and returns 0 (`ui.c:247-248`). The engine passes `ConsoleUI_Font()`. `ui.h:66` "Returns pixels written" is still imprecise (backdrop excluded), doc nit only. |
| CU-09 | **Fixed** | `prompt_y = panel_h - lh` with a `>=0` clamp; `max_lines = (prompt_y-2)/lh` with a `>=0` clamp (`ui.c:250-257`). Glyph height <= `lh`, so the prompt cannot extend past `panel_h`; tiny-surface cases either set `panel_h=h` or clamp to 0. |
| CU-13 | **Fixed (as designed)** | Zeroing is gated by `g_console_was_open` (`engine_frame.c:120-132`): once on the opening frame, not every frame. Close resets the flag (`engine_frame.c:91`), so reopen re-triggers once. Residual: the opening-frame zero still removes horizontal jump momentum once; vertical is preserved. |
| CU-14 | **Fixed** | Close calls `Input_ResetMouse()` (`engine_frame.c:90`) before `Input_Frame`, dropping the close-frame delta; the open branch also resets (`engine_frame.c:116`). |

New-defect checks: velocity flag resets on close and re-arms on reopen (verified by inspection);
`prompt_y` negative is clamped; `max_lines` zero draws no output lines and cannot divide by zero
(`lh` falls back to 8); caller font is used as-is with no hidden fallback. The console self-test still
does not exercise NULL-font, prompt-boundary, or the engine velocity flag, so those fixes are
code-inspected rather than test-covered. `ConsoleUI_Close()` called directly (outside the engine
toggle) would leave `g_console_was_open` stale; no engine caller does this today.
