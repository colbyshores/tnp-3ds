# Adversarial verification: menu options, bindings, saved settings, demo loop

Model that reviewed this: **litellm/deepseek-v4.1-flash**, variant **high**.

Status: final. Source was not modified; this is the only file created.
Method: static review of `src/engine/menu`, `src/engine/input`, `src/engine/console`, `src/engine/config/userdef.c`, option consumers, `src/pal/n3ds`, `src/engine/engine_demo.c`, `src/engine/engine_flic.c` and callers, cross-checked against `research/notes/analysis/{menu-ui,menu-values,console-config,demo-sibling}.md`. No binary or real-pack run was possible here.

## Verdict

**FAIL / not ready for a clean verification.** The desktop write path is mostly atomic and the menu has a hardcoded recovery route, but there are real defects in 3DS persistence, demo-follow settings leakage, partial/truncated config handling, two Video options not surviving restart, 3DS controls/menu navigation, focus-loss stuck keys, and retail-default parity. Several header comments also claim guarantees the code does not provide.

---

## Findings

### F-01 — 3DS Userdef save can replace a good file with a truncated one

- **Severity:** High
- **File:line:** `src/engine/config/userdef.c:97-100`; `src/pal/n3ds/pal_n3ds.c:670-673, 738-739`
- **Evidence:** `Userdef_Save` does
  `ok = PAL_FS_Write(f, text, n) == n; PAL_FS_Close(f); ok = ok && PAL_FS_Rename(TEMP, USERDEF_FILE) == PAL_OK;`.
  The 3DS backend implements `PAL_FS_Write` as `fwrite(...)` (buffered via `setvbuf(..., _IOFBF, ...)`), returns `fwrite`'s count before the buffer is flushed, and `PAL_FS_Close` discards the return value of `fclose`. `Userdef_Save` never checks `fflush`/`ferror`/`fclose`.
- **Concrete failing scenario:** On a full or failing SD card, `fwrite` accepts the complete config into the stdio buffer and returns `n`; `fclose` fails while flushing and returns `EOF`, but that is ignored; the zero/partial `userdef.tmp` is then renamed over `userdef.cfg`. The next boot loses the player's bindings/options (the 3DS reset path does keep the `~` copy only for power loss during rename, not for this already-truncated temp file).
- **Fix:** Make `PAL_FS_Close` return a result, check `fflush`/`ferror`/`fclose` and `fsync` (or equivalent) on 3DS, and only rename after a confirmed successful flush. Delete `userdef.tmp` on any failure.

### F-02 — `--demo-follow` overwrites the player's saved skill setting

- **Severity:** High
- **File:line:** `src/engine/engine_demo.c:608-612`; `src/engine/config/config.c:268`; `src/engine/engine_subsystems.c:2105-2108, 2271-2273`
- **Evidence:** `follow_origin()` unconditionally adds/finds `rule_skill` and calls `Console_SetFloat(..., 0.0f)`. The existing variable is the archived uppercase `RULE_SKILL` (lookup is case-insensitive), so this overwrites the player's saved skill. With `--window` or `--menu` (the normal way to watch a run, and always the case on the shipped 3DS command line), `Config_Get()->user_settings` is true, `Userdef_Load()` runs first and `Engine_ShutdownSubsystems()` saves again.
- **Concrete failing scenario:** Player plays at Legionnaire (saved `RULE_SKILL 3`), then runs `tnp_engine --vpk ... --map COMPANY --window --demo-follow DEMO1.DEM`. Startup loads 3; `follow_origin` forces 0; on exit shutdown writes `RULE_SKILL 0` into `userdef.cfg`. The next game defaults to Recruit.
- **Fix:** Do not mutate archived player state for demo tooling. Use a private, non-archived demo skill variable, or save/restore `RULE_SKILL` around playback, and set `user_settings = 0` for `--demo-follow`/`--playdemo` tooling runs (or at least suppress `Userdef_Save` for them).

### F-03 — Partially present or truncated `userdef.cfg` leaves bindings unbound; defaults are not filled

- **Severity:** Medium
- **File:line:** `src/engine/config/userdef.c:68-73`; `src/engine/input/bind.c:136-148`; `research/notes/analysis/console-config.md:483-484`
- **Evidence:** `Userdef_Load` calls `Bind_Clear()`, runs `exec tnp.cfg`, then only calls `Bind_Defaults(1)` when `PAL_FS_LoadFile(USERDEF_FILE, ...)` fails. If the file exists at all, no default fill follows it. The evidence note for retail says the default table is also walked against the current bind array so a partially present `userdef.cfg` does not leave a hole.
- **Concrete failing scenario:** A crash, hand edit, or truncated save leaves `userdef.cfg` containing only `bind a +strafeleft` (or an old-version file missing newer actions). On boot every other key — forward/backward/turn/use/fire — is empty. The player can recover only by knowing that hardcoded menu keys still work and reaching Remap → Reset to Defaults; any non-menu action is dead until then.
- **Fix:** Always apply `Bind_Defaults(1)` after running `tnp.cfg` (and after running `userdef.cfg`), or at least on a parse error / short read. This matches the documented retail hole-filling behavior and preserves explicit bindings.

### F-04 — Binding commands containing `#` or `;` without spaces do not round-trip through `userdef.cfg`

- **Severity:** Medium
- **File:line:** `src/engine/config/userdef.c:36-44`; `src/engine/console/console.c:624-639`; `src/engine/input/bind.c:127-130`
- **Evidence:** `compose()` adds double quotes only when `strchr(c, ' ')` is true. `Bind_Set` rejects `"` and control characters but not `;` or `#`. On reload, `exec_strip_comment()` treats `;` and `#` outside quotes as end-of-line comments.
- **Concrete failing scenario:** `bind x "echo#1"` stores `echo#1`; save writes `bind x echo#1` unquoted; reload parses `bind x echo` and silently discards `#1`. `bind x "echo;echo"` similarly loses everything after `;`. The next save then persists the corrupted command.
- **Fix:** Always quote the binding value and escape embedded quotes/backslashes (or reject `#`/`;` in `Bind_Set`), or have the config scanner preserve the whole post-key argument for `bind` lines. Also quote values containing `#` or `;` even without spaces.

### F-05 — `exec userdef.cfg` refuses valid configs larger than 4095 bytes

- **Severity:** Medium
- **File:line:** `src/engine/engine_subsystems.c:1522-1538, 1561-1589`; `src/engine/config/userdef.h:16`; `src/engine/console/console.h:132`
- **Evidence:** `exec_read_disk_exact` and `engine_exec_reader` return `-1` if file size exceeds `cap - 1`, where `cap = CON_EXEC_BUF_MAX = 4096`. `Userdef_Save` itself can generate a larger file: there are 100 bind slots plus archived cvars, and long commands are 39 characters plus quoting.
- **Concrete failing scenario:** A player fills most bind slots (especially with longer commands such as `sb_togglepdd`, `dropweapon`, `impulse 76`, etc.) and `writeconfig` produces a 5–6 KB `userdef.cfg`. Normal boot loads it directly and works, but the documented PD-UD3 path `exec userdef.cfg` (e.g., from console or a wrapper config) logs `Unable to EXEC userdef.cfg` and applies none of it.
- **Fix:** Raise the exec buffer to cover the maximum `userdef.cfg` size (`FILE_MAX + 1`) or stream the file line-by-line instead of rejecting it. If rejection is intended, do not claim `exec userdef.cfg` works in any run.

### F-06 — `Userdef_Load` never NUL-terminates the script buffer; embedded NUL truncates loading

- **Severity:** Low–Medium
- **File:line:** `src/engine/config/userdef.c:74-78`; `src/engine/console/console.c:650-677`
- **Evidence:** `text = PAL_Mem_Alloc(size + 1u); memcpy(text, file, size); Console_RunScript(text);` leaves `text[size]` unset. The current PAL contract makes `PAL_Mem_Alloc` call `calloc`, so it happens to be zero today, but the code relies on that non-local contract. More concretely, an embedded NUL byte stops `exec_run_buffer` at `while (*line != '\0')`, silently discarding the rest of the file.
- **Concrete failing scenario:** A hostile or damaged `userdef.cfg` begins with `\0` (or contains a NUL early). Loading stops immediately, no defaults are installed (see F-03), and shutdown writes only the partially loaded state back over the file. If the PAL allocator ever stops zero-filling, `Console_RunScript` reads out of bounds.
- **Fix:** Set `text[size] = '\0'`; treat embedded NULs as corrupt/truncated and fall back to defaults; cap/handle allocation failure explicitly.

### F-07 — Video “Screen Size” and “Blit Overlays” are not saved across restarts

- **Severity:** Medium
- **File:line:** `src/engine/engine_frame.c:663-690`; `src/engine/scene/scene.c:3325-3350`; `src/engine/engine_subsystems.c:2089-2164`
- **Evidence:** Both options write only renderer globals (`Scene_SetScreenSize`, `Scene_SetBlitOverlays`); neither is a console cvar, so `Userdef_Save`'s archived-cvar loop and bind loop never record them. The scene globals are initialized to `AUTO` (`force_off = 1`) and screen index 6 (`scale 1.0`).
- **Concrete failing scenario:** Player sets Screen Size to 0.5 and Blit Overlays to OFF/ON, plays, quits, restarts. `Scene_ScreenSizeIndex()` is 6 and `Scene_BlitOverlayIndex()` is 0 (`AUTO`) again; opening Video seeds those values and the setting is gone. Only `GAMMA`, `BRIGHTNESS`, `CONTRAST` survive.
- **Fix:** Persist the two renderer globals (e.g., as archived synthetic cvars with callbacks, or a small renderer section written to `userdef.cfg` and loaded before `Menu_Init`/first present).

### F-08 — 3DS default key map cannot reach many actions; console and text entry are unreachable

- **Severity:** Medium
- **File:line:** `src/pal/n3ds/pal_n3ds.c:508-513, 525-534`; `src/engine/input/bind.c:62-88, 120-131`; `src/engine/engine_subsystems.c:1777-1842`
- **Evidence:** The only PAL keys the 3DS backend ever emits are UP/DOWN/LEFT/RIGHT/A/D/R/F/LBRACKET/RBRACKET/LCTRL/SPACE/E/LSHIFT/ESCAPE/ENTER (plus the merged A/ZR, X/ZL). The comment admits `There is no text entry (g_charfn never fires): the console is not reachable.` Default `k_default` leaves no reachable key for `prevweapon` (Q), `dropweapon` (G), `dropitem` (H), camera up/mid/down, `looktoggle` (TAB), aim up/center/down, `speedtoggle` (V), PDD (`sb_togglepdd`, P), or quick save/load.
- **Concrete failing scenario:** A player on 3DS cannot open the PDD, adjust camera height, aim up/down/center, switch to the previous weapon, drop the current item, toggle run lock/look, or open the console. The save-name screen is also unusable: after pressing SELECT on a Save slot, no character ever reaches `Menu_TypeChar`, so only the default title can be committed. Remap can rescue individual actions only one at a time and consumes scarce slots; it cannot restore console access or text entry.
- **Fix:** Add dedicated 3DS bindings/chords for PDD, camera, aim, prev weapon, drop, run/look, quick save/load; provide a console entry path or explicitly remove console-dependent features; and implement a native on-screen text-entry path for save names (or remove the typing step on 3DS).

### F-09 — One 3DS circle-pad press moves the menu two entries

- **Severity:** Medium
- **File:line:** `src/engine/input/input.c:89-141`; `src/pal/n3ds/pal_n3ds.c:525-528, 587-591`
- **Evidence:** `PAL_Input_Pump` maps `KEY_CPAD_UP`/`KEY_CPAD_DOWN` to `PAL_KEY_UP`/`PAL_KEY_DOWN`, which `Input_HandleKey` turns into `INPUT_MENU_UP`/`DOWN` queue entries. `PAL_Input_Gamepad` also exposes the same circle pad as axes 0/1, and `Input_TakeMenuAction` calls `input_poll_gamepad()` as soon as the queue drains. `Input_GamepadSample` has independent edge state (`g_pad_dir`, initially 0), so the same physical deflection generates a second edge.
- **Concrete failing scenario:** With the main menu open, flick the circle pad up. Frame input pushes one UP from the key handler and drains it. The next `Input_TakeMenuAction` in the same while-loop finds the queue empty, polls the pad, sees UP with `g_pad_dir == 0`, pushes another UP, and `Menu_Move(-1)` runs twice. One flick skips two menu rows; down behaves the same.
- **Fix:** Use one input source for menu navigation on 3DS (either do not map CPAD to UP/DOWN menu keys, or skip gamepad polling when the key path already produced menu edges), or seed/clear `g_pad_dir` from the key state and require release before a pad edge.

### F-10 — 3DS “Joystick” option double-applies input when on, and is ignored by menu navigation when off

- **Severity:** Medium
- **File:line:** `src/engine/input/input.c:119-125, 418-445, 462-468`; `src/pal/n3ds/pal_n3ds.c:531-532, 594-596`; `src/engine/engine_subsystems.c:2134-2138`
- **Evidence:** `JOYSTICK=0` disables `pad_poll` motion/buttons, but `Input_TakeMenuAction` still calls `input_poll_gamepad()` unconditionally, so the stick moves menus even when the option is off. With `JOYSTICK=1`, `PAL_Input_Gamepad` reports the 3DS buttons/stick as pad bits and axes while `PAL_Input_Pump` simultaneously reports the same physical controls as PAL keys.
- **Concrete failing scenario:** On 3DS, turning Joystick on makes pressing X fire both `LSHIFT` (`+speed`) and `JOY3` (`useitem`), and pressing L fires both `LEFT` (`+turnleft`) and `JOY5` (`prevweapon`). Moving the circle pad both strafes via the mapped A/D keys and turns via the analog pad. With Joystick off, the stick still navigates the menu, contrary to what an “off” option implies.
- **Fix:** On 3DS, do not expose the same pad twice: either keep JOYSTICK off and remove/disable the toggle, or stop translating pad axes/buttons to PAL keys and let the pad path own it. Gate or document menu-pad polling separately from the gameplay option.

### F-11 — Desktop focus loss leaves keys stuck

- **Severity:** Medium
- **File:line:** `src/pal/desktop/pal_input.c:130-174`; `src/engine/input/input.c:225-263, 337-348`; `src/engine/engine_subsystems.c:1784-1788`
- **Evidence:** `PAL_Input_Pump` handles `SDL_KEYDOWN`/`SDL_KEYUP` but no `SDL_WINDOWEVENT_FOCUS_LOST` or equivalent. `g_key[]` in `input.c` and the static `held[]` in `Engine_HandleKey` are cleared only by release events or a full `Input_Init`/shutdown. `actions_gather` reads `g_key` directly every frame.
- **Concrete failing scenario:** While holding W (or Ctrl/attack), alt-tab or click another window. SDL may not deliver the matching key-up. `g_key[W]` stays 1, so the player keeps moving (and firing) indefinitely after returning. The first later press of W is also treated as a repeat by `held[]` and ignored for non-arrow keys.
- **Fix:** Handle focus-loss events by synthesizing release for all held keys (clear `g_key`, `held[]`, mouse deltas and pad state), or poll `SDL_GetKeyboardState` to reconcile instead of relying solely on edge events.

### F-12 — Default bindings are explicitly not retail's

- **Severity:** Medium (declared port decision, but violates “defaults equal retail's”)
- **File:line:** `src/engine/input/bind.c:12-15, 77-96, 143-148`
- **Evidence:** `k_default` maps W/S/A/D to movement/strafe, Space to jump, E/Enter to use, X to up, R/F to weapons/useitem, and adds pad defaults; `k_retail` maps `D=+up`, `S=nextitem`, `A=nextweapon`, `W=previtem`, `Space=+use`, `Enter=useitem`. `Bind_Defaults()` installs `k_default`; `Bind_Retail()` is reachable only through the console command `bind LoadRetail`. PD-B1 states this intentionally.
- **Concrete failing scenario:** Fresh player with no `userdef.cfg` and no loose `TNP.CFG` gets WASD/Space-jump defaults, not a retail key layout. Challenge/support instructions and muscle memory from the original do not match, and “Reset to Defaults” restores the port set, not retail's.
- **Fix:** If default parity is required, make `Bind_Defaults()` install `k_retail` and expose the port layout as an explicit option; or explicitly waive this requirement and record the default-set divergence in the parity report.

### F-13 — `MIDI_ACTIVE` default differs from retail

- **Severity:** Low–Medium (declared port decision)
- **File:line:** `src/engine/engine_subsystems.c:2144-2147`
- **Evidence:** The code comments state “retail defaults midi_active 0 / cd_active 1” and then registers `MIDI_ACTIVE` with default `1.0f`, overriding it when CD tracks are found. Menu `k_audio` has no independent default source; it reads the cvar.
- **Concrete failing scenario:** Fresh profile with no CD and no saved settings shows `MIDI: ON` by default, whereas retail's registered default is off. A game with CD tracks present is later forced to 0 by `cd_find`, so the default also changes depending on media discovery.
- **Fix:** Register default `0` to match retail, or declare this as a deliberate non-parity default (and do not claim defaults equal retail's). Keep the CD-trigger behavior separate and documented.

### F-14 — Comment claims crash safety that the save path does not provide

- **Severity:** Low–Medium
- **File:line:** `src/engine/config/userdef.h:12-13`; `src/engine/engine_subsystems.c:2187-2195, 2267-2273`
- **Evidence:** PD-UD2 says “It is also written when the menu closes: a console that is switched off, or a crash, does not lose a setting.” `Userdef_Save` is called only from `CON_Update` on a menu open→closed transition, on `Engine_ShutdownSubsystems`, and explicitly by `writeconfig`. There is no atexit/signal/periodic save.
- **Concrete failing scenario:** Player changes `SND_VOLUME`, `GAMMA`, or a bind in the in-game console during play, with the menu never opened, then the process crashes or is killed. `CON_Update` never sees a menu transition and shutdown never runs, so the change is lost; the comment asserts the opposite.
- **Fix:** Either implement crash-safe/debounced saving on setting changes, or correct PD-UD2 to state that only menu close, normal shutdown, and `writeconfig` persist edits.

### F-15 — `EngineDemo_Play` header promises “leave nothing of it behind” while the map and world state remain

- **Severity:** Low
- **File:line:** `src/engine/engine_demo.h:38-41`; `src/engine/engine_demo.c:519-539`
- **Evidence:** The header says `EngineDemo_Stop` leaves nothing behind; the implementation comment immediately above `EngineDemo_Stop` says “The map stays; whoever starts a game replaces it….” `EngineDemo_Stop` resets pools/clactors/particles/HUD/audio but does not clear `Engine_Map()`, `Engine_World()` state, or the map loaded by `EngineLevel_LoadForDemo`.
- **Concrete failing scenario:** After the demo loop is stopped without starting a game (e.g., queue cancellation / menu-only state), the demo's last level remains loaded and `EngineLevel_InGame()` is false only because `L.disconnected` is set. Any future caller that trusts the header and assumes no demo map/world state remains can observe the demo level or its grids/globals.
- **Fix:** Either make `EngineDemo_Stop` restore/clear the prior map state, or narrow the header contract to “resets client entities/effects; the map is left for the next level swap.”

### F-16 — `Userdef_Save` can silently truncate at `FILE_MAX` and still return success

- **Severity:** Low (not reached with today's slot count, latent)
- **File:line:** `src/engine/config/userdef.c:15-25, 93-105`
- **Evidence:** `put()` returns the unchanged offset when `at + n >= FILE_MAX`, dropping the line. `compose` never returns an overflow flag, and `Userdef_Save` writes the shortened buffer and returns `ok == 1` when the write/rename succeeds.
- **Concrete failing scenario:** Adding more archived cvars or binding every slot with near-maximum commands brings the composed file near 16 KiB; the tail bindings/cvars are silently omitted and the player is told the save succeeded. (A rough count today is below 16 KiB, so this is a guard for the near future rather than a current routine failure.)
- **Fix:** Have `put`/`compose` report overflow and make `Userdef_Save` fail (or grow the buffer) rather than writing a partial file.

### F-17 — New game after the demo loop does not reset the level clock

- **Severity:** Low (possibly intentional, but it is exactly the “time left over” case)
- **File:line:** `src/engine/engine_subsystems.c:1274-1276`; `src/engine/engine_level.c:848-868`; `src/engine/tests/engine_demo_selftest.c:120-125`
- **Evidence:** `Engine_SwapMap` documents “clock kept.” `do_map` resets entity pool, VM globals, PDD, and saves, but not `w->time`/`CurrentTime`. The demo selftest's `new_game()` explicitly sets `Engine_World()->time = 0.0f` and `CurrentTime` before starting, with the comment “`map` lets the clock run on; the scripts see it.”
- **Concrete failing scenario:** Player finishes/kills a game at world time `T`, the demo loop runs, and the player starts a new game. The new game's `CurrentTime` and any script timers that use `World_Time` begin at `T`, not 0. Attract-only at boot happens to be 0 because `MODE_PLAY` does not advance the world clock, but the reset path itself does not clear it and the test masks it by manual zeroing.
- **Fix:** If a new game is meant to reset level time, set `w->time = 0` and `World_SetNatural(..., "CurrentTime", 0)` in `do_map` (or when leaving the demo loop); otherwise document the carry-over as retail behavior and stop relying on the test workaround.

---

## Checks that did pass (static)

- **Desktop userdef write atomicity:** `PAL_FS_Rename` fsyncs the temp file and renames only after full write; a short desktop `write` or failed rename leaves the old file in place (`pal_fs.c:101-107, 147-158`).
- **Bind conflict / remap limit:** `Menu_CaptureKey` prompts when a key is already assigned to another command, and `Bind_Remap` enforces at most two keys per action, replacing both when a third is chosen (`bind.c:223-236`, `menu.c:585-596`).
- **Recovery after unbinding everything:** Escape/Start opens the menu, arrows/W/S move, Enter/Space activates, and Escape/Back returns; these paths are hardcoded in `Engine_HandleKey`/`Input_HandleKey`, independent of bindings (`engine_subsystems.c:1777-1842`, `input.c:243-260`). A desktop player can also reopen the console with Backquote.
- **Most option wiring:** `GAMMA/BRIGHTNESS/CONTRAST` are archived and consumed by `Engine_ApplyPalette`; `MIDI_VOLUME/CD_VOLUME/SND_VOLUME` are archived and polled/applied; `SND_ACTIVE`, `MOUSE`, `JOYSTICK`, sensitivities and `in_*` have callbacks; Screen Size and Blit changes do affect the current session.
- **Attract loop basics:** `Engine_FlicAttract` runs the title/demos under the menu; missing `.DEM` files are skipped; a broken recording fails `NetDemo_Open` and is logged; Space dismisses a demo, Right seeks; starting a new game reaches `swap_map` → `Engine_FlicLeaveLoop` → `EngineDemo_Stop`, which stops music/sounds and resets pools/particles/HUD icons before the new map loads. The shipped `engine_demo_selftest` exercises the level change and fresh-game hash (with the manual clock reset noted in F-17).

---

## What I did NOT verify

- Did not compile or run `settings_selftest`, `engine_demo_selftest`, menu/input/console tests, or the engine against real `TNP.VPK`/`MAPS.VPK`/`.DEM`/music assets.
- Did not run on 3DS hardware, SD card, or Citra; 3DS findings are from the PAL source and engine input logic.
- Did not audit the retail binary independently; retail defaults/behavior beyond the cited notes and the decompiled evidence file were not re-derived.
- Did not verify actual audio output/mixing for SND/MIDI/CD volume, palette math for gamma/brightness/contrast, screen-size scaling pixels, or real blit-overlay presentation.
- Did not test real save-game/load-game files, arbitrary hostile files beyond reading the parsers, or fuzz `.DEM`/config inputs dynamically.
- Did not review the full console UI drawing/input history path or the complete pcode/script interaction with demo playback.

---

## Resolution

By a Claude agent (Opus 5.6), 23 December 2026, each finding first checked against the code, a run,
or `evidence/tnp_decompiled.c`. "Second" is `src/engine/tests/engine_second_selftest.c`, "settings" is
`src/engine/input/tests/settings_selftest.c`. Not yet verified by a second model.

| Finding | Verdict | Evidence | Change | Test |
|---|---|---|---|---|
| F-01 | Real on the 3DS | A write to a full device returns the full count; only the flush fails (`/dev/full` on the desktop, same code) | `PAL_FS_Flush` (pal.h); `Userdef_Save` asks it before the rename. `save.c` has the same hole (patch sent to the coordinator) | `pal/tests/n3ds_files_selftest.c`, second |
| F-02 | Real | `--demo-follow` sets `rule_skill` 0, an archived variable, in a run that kept settings | Such a run neither reads nor writes `userdef.cfg` | settings |
| F-03 | Half right | Retail does not fill holes: with a file present it only runs it (0x430270), and the first loop of 0x445150 clears keys. A cut file does leave keys dead | The file ends with a mark; without it the default bindings fill the free keys. A file from before this change has no mark, so a key freed in it comes back once | settings |
| F-04 | Real | `bind u "a#b"` and `mouse3 "x;y"` did not survive a restart | Commands with a space, `;` or `#` are quoted | settings |
| F-05 | Real, rare | A 5 KB file was refused by `exec` | Running scripts share one 128 KB buffer, the same memory as before, instead of 4 KB each | settings, `console_selftest.c` |
| F-06 | Refuted for the end of the text (`PAL_Mem_Alloc` returns zeroed memory by contract, pal.h); real for a zero byte inside | A zero byte hides the mark of F-03 | Falls under F-03 | settings |
| F-07 | Real | Both choices were gone after a restart. `sizeup`, `sizedown` and a loaded size also never moved the picture: only the menu started the easing | Archived `vid_screensize`, `vid_blitoverlays` (port decision: retail keeps neither); `engine_frame.c` must start the easing for any new size (patch sent; until then a loaded size shows only after a change in the menu) | settings |
| F-08 | Partly | The PDD is on the touch screen; quick load is in the menu; console and text entry are not needed (task) | SELECT held gives: previous weapon, medkit, crouch, stand up, aim down/up/level, drop weapon, camera mode, run lock, quick save. SELECT alone is Enter, now on release. No default binding changed. Still without a button: camera height, drop item, quick load, weapons by number | `pal/tests/padkeys_selftest.c` |
| F-09 | Real | The circle pad came as arrow keys and as axes | The 3DS reports only the D-pad as axes | padkeys; emulator |
| F-10 | Real | JOYSTICK 1 turned the player with a pad that also arrives as keys | `PAL_Input_Gamepad` returns 2 there: the game ignores it, the menu shows the three Joystick rows grey with a reason. On the desktop a pad still steers menus with Joystick off, on purpose | second |
| F-11 | Refuted for keys, real for mouse buttons | Two windows under Xvfb: SDL 2.30 sends the key-up when the focus goes; mouse button 1 stayed down, and that is the attack | Buttons held are let go on focus loss | `pal/tests/selftest.c` |
| F-12 | Declared decision | `bind.h` PD-B1; `bind LoadRetail` gives retail's set | None | - |
| F-13 | Declared decision | "PORT DECISION" at `MIDI_ACTIVE` in `engine_subsystems.c` | None | - |
| F-14 | Real (comment) | As described | PD-UD2 says when settings are kept | - |
| F-15 | Real (comment) | As described | `engine_demo.h` says that the level stays loaded | - |
| F-16 | Real, not reached today | 80 long variables: the file was cut and "saved" | Too long a file is not written and is reported | settings |
| F-17 | Refuted | Retail's level clock 0x6bc64c is only added to (0x4815e0, `map`, does not touch it) or loaded from a save. The time carries over there too | None | - |
