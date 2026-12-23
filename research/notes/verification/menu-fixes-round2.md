# Adversarial verification round 2: menu/input/save/second-screen/clock fixes

- **Model that reviewed this:** litellm/deepseek-v4.1-flash, variant **high**.
- **Mode:** adversarial verification. No source file was edited. This is the only file created.
- **Status:** final.
- **Method:** static review of the Resolution changes against the current tree: `src/pal/n3ds/padkeys.h`, `src/pal/n3ds/pal_n3ds.c`, `src/pal/pal.h`, `src/pal/desktop/pal_fs.c`, `src/pal/desktop/pal_input.c`, `src/engine/config/userdef.c`, `src/engine/config/config.c`, `src/engine/save/save.c`, `src/engine/engine_subsystems.c`, `src/engine/engine_demo.c`, `src/engine/engine_frame.c`, `src/engine/engine_script.c`, `src/engine/engine_main.c`, `src/engine/input/{input.c,bind.c}`, `src/engine/hud/hud_pdd.c`, `src/engine/scene/scene.c`, `src/engine/engine_level.c`, `src/engine/world/world*.c`, and the two cited verification notes in `scratchpad/ck20/research/notes/verification/` (the audit tree's own `verification/` folder was empty). No test binary was built or run (building or running tests would create files outside the one allowed note).

## Verdict

**FAIL / not clean.** Several claims in the two Resolution tables do not hold on concrete input sequences:

- 3DS save recovery from an interrupted rename is broken by `Save_Read`'s `PAL_FS_Exists` guard (finding 1).
- The F-02 claim that a `--demo-follow` run "neither reads nor writes `userdef.cfg`" is false: `writeconfig` bypasses `user_settings`/`g_userdef` (finding 2).
- `--keys-only` accepts non-key options such as `--demo-state`, `--dump-frame` and `--dump-actors`, and accepted key events still trigger `quicksave`/`quickload` and menu save/load (findings 3 and 4).
- A finger that went down on a tab during a movie is not marked as touch-owned until after the first post-movie frame has already run mouse-look (finding 5).
- The 3DS pad logic emits `Enter` after a suspend/HOME release (finding 6) and can re-arm `Enter` while a chord button remains held (finding 7).

What did **not** fail under static review:

- The ordinary chord rules in `padkeys_step` (SELECT released before or after the other button, two chord buttons at once, a chord key left held, SELECT alone once, chord keys not leaking their map action) work for the sequences tested in `padkeys_selftest.c`; the circle-pad-does-not-double-as-axes change holds, and D-pad axes are the only stick source.
- Settings round-trip for `vid_screensize`/`vid_blitoverlays`, `#`/`;` quoting, too-long-file rejection, and the `# end of settings` fill of missing defaults all look correct for the sequences I traced.
- `PAL_FS_Flush` is asked before both renames; desktop `PAL_FS_Rename` fsyncs before POSIX `rename`; 3DS `fopen` buffering is flushed before the rename.
- Clock split for the in-tree consumers is consistent: PDD reads `Engine_TotalTime()` (real), the view/scripts/actors/saves read `World_Time()` (game). The already-declared opens (liquids at an exit, movies not advancing game time) remain open, not new findings.
- Touch selection across page changes, menus and level changes is latched correctly and does not retrigger while held.

---

## Findings

### 1. 3DS interrupted-rename backup is invisible to `Save_Read`, and the rename has a window with no file at `to`

- **File:line:** `src/pal/n3ds/pal_n3ds.c:736-760` (`PAL_FS_Rename`), `src/pal/n3ds/pal_n3ds.c:761-767` (`PAL_FS_Exists`); `src/engine/save/save.c:804-822` (`Save_Read`), `src/engine/save/save.c:824-840` (`Save_Describe`).
- **Failing sequence:** Slot 0 (`TNPSAVE0.SAV`) exists. Power is lost after line 751 (`rename(dst, old)`) and before line 754 (`rename(src, dst)`), or the process is killed in that window. On the card only `TNPSAVE0.SAV~` exists; `TNPSAVE0.SAV` is absent.
  1. The Load menu calls `Save_Describe(0)`, which uses `PAL_FS_Open` → `PAL_FS_OpenMode`; the 3DS reader's `"~"` fallback (pal_n3ds.c:608-613) opens `TNPSAVE0.SAV~`, so the slot is shown as occupied with the old save's description.
  2. Selecting that slot calls `Save_Read(0)`, whose first test is `if (!PAL_FS_Exists(path)) return SAVE_NOT_FOUND;` (save.c:815). `PAL_FS_Exists` stats only `TNPSAVE0.SAV`, with no `"~"` fallback, so `Save_Read` returns "not found" for the very file `Save_Describe` just read.
  3. The old save remains stuck as `TNPSAVE0.SAV~` until a new save to that slot overwrites/deletes it by `remove(old)` at pal_n3ds.c:750.
- **Why it matters:** This falsifies the `PAL_FS_Rename` contract added at pal.h:616-619 ("After a crash or power loss `to` is either the old file or the complete new one") and leaves the saved game loadable by `Save_Describe` but not by `Save_Read`. Also, even without a crash, the live window between lines 751 and 754 has neither the old nor the new file at `to`; only the `~` fallback paper covers it for open/load, not for `PAL_FS_Exists`.
- **Fix direction:** Make `PAL_FS_Exists` try the `"~"` fallback too (or remove the `PAL_FS_Exists` guard and rely on `PAL_FS_LoadFile`'s fallback), and make the rename contract accurate or restore `dst` on failure checking the return of the restore `rename(old,dst)`.

### 2. `--demo-follow` (and any scripted run) can still write `userdef.cfg` through `writeconfig`

- **File:line:** `src/engine/engine_main.c:1132-1161` (+command execution), `src/engine/engine_main.c:598-604` (`--script` load), `src/engine/engine_subsystems.c:2016-2034` (`settings_save`/`con_cmd_writeconfig`), `src/engine/engine_subsystems.c:2266-2276,2344-2358` (`g_userdef`), `src/engine/engine_demo.c:629-633` (`follow_origin` sets `rule_skill` 0).
- **Failing sequence:** `tnp_engine --vpk TNP.VPK --map COMPANY --demo-follow DEMO1.DEM +writeconfig`.
  - `Config_Load` sees `--demo-follow`, sets `scripted=1` and `user_settings=0` (config.c:244,268), so `Engine_InitSubsystems` does not call `Userdef_Load` and does not set `g_userdef`. `Input_Init` has installed only `k_default` bindings.
  - `EngineDemo_Begin` → `follow_origin` sets `RULE_SKILL` to `0` (the recorded skill).
  - The `+writeconfig` group runs after `EngineLevel_Init`/`EnginePlayers_Init` (engine_main.c:1132-1156) and calls `con_cmd_writeconfig` → `settings_save()` → `Userdef_Save()`. `Userdef_Save` never checks `g_userdef` or `user_settings`. It composes the current state (default key bindings and `RULE_SKILL 0`) and replaces the player's real `userdef.cfg`.
  - Same result from a normal `--script file` whose file contains `5 cmd writeconfig` (a scripted run is documented as neither reading nor writing saved settings; `EngineScript_KeysOnly` would reject `cmd`, but ordinary `--script` does not).
- **Why it matters:** It reproduces exactly the user-data loss F-02 was meant to stop, via the documented `writeconfig` command rather than normal shutdown. `Engine_ShutdownSubsystems`'s `g_userdef` guard does not protect `settings_save`'s other caller.
- **Fix direction:** Gate `settings_save`/`Userdef_Save` (and preferably `writeconfig` itself) on `Config_Get()->user_settings && g_userdef`, or make every scripted/demo path set a hard read-only settings flag.

### 3. `--keys-only` accepts options that write files or exit without pressing a key

- **File:line:** `src/engine/engine_main.c:805-813` (check), `src/engine/engine_demo.c:552-570` (`--demo-state` opens/writes immediately), `src/engine/engine_main.c:855-880` (`--dump-actors`), `src/engine/engine_main.c:893-1110` (`--dump-frame`).
- **Failing sequences:**
  - `tnp_engine --keys-only --script keys.txt --vpk TNP.VPK --map COMPANY --dump-frame out.ppm` where `keys.txt` is `10 down up` / `12 up up`: the script check passes (only key lines), then the `--dump-frame` branch runs and writes `out.ppm` and exits 0 without running or pressing any script key.
  - `... --keys-only --script keys.txt --demo-state out.bin`: `EngineDemo_Option` opens `out.bin` for write and writes `"TNPSTAT1"` plus the record size during argv parsing (engine_demo.c:563-570), before the keys-only check at line 805. With a valid keys script the run continues and writes a state record per frame. Even with an invalid script, the output file has already been created/truncated before `--keys-only` rejects the run.
  - `... --keys-only --script keys.txt --dump-actors` prints actors and exits before the frame loop.
- **Why it matters:** The check claims "no +command and no recording" (engine_main.c:808; engine_script.h) and is relied on to prove the run only pressed keys. The guard only tests for argv strings `+*`, `--demo-follow`, `--playdemo`; every other output/side-effect option is accepted. `--demo-state` is a normal `EngineDemo_Option` sibling but was left out of the check.
- **Fix direction:** Reject `--demo-state`, `--dump-frame`, `--dump-actors`, `--trace-player`, `--profile`, `--netudp` (and any other file-writing option) under `--keys-only`, or move the keys-only decision ahead of all argument side effects.

### 4. `--keys-only` passes scripts whose keys trigger `quicksave`/`quickload` (and menu save/load)

- **File:line:** `src/engine/engine_script.c:27-46` (`key_named` includes `f6`, `f8`), `src/engine/input/bind.c:51-53` (`TNP_CFG`: `F6=quicksave`, `F8=quickload`), `src/engine/engine_subsystems.c:1872-1875` (`Engine_HandleKey` runs non-`+` bindings), `src/engine/input/input.c:350-356` (`Input_RunBinding`).
- **Failing sequence:** a keys-only file containing only:
  ```
  1 down f6
  3 up f6
  60 down f8
  62 up f8
  ```
  `EngineScript_KeysOnly` accepts it (every line is `down`/`up` with a known key; `g_count` = 4, `g_other` = 0). The scripted run does skip `userdef.cfg`/`tnp.cfg`, but `Bind_Defaults(0)` in `Input_Init` still installs the hard-coded `TNP_CFG` table, so `F6` is `quicksave` and `F8` is `quickload`. Frame 1 presses F6 → `Input_RunBinding(PAL_KEY_F6)` → `Console_StuffCmd("quicksave")` writes `TNPSAVE9.SAV`; frame 60 presses F8 → `quickload` loads that save and restores player/world state. Digits `1`..`0` are likewise bound to `impulse 1..10`; with `--menu`, the same arrow/enter keys can navigate to Save Game / Load Game and write or load any slot.
- **Why it matters:** The log line "the script holds N key events and nothing else" and the keys-only promise do not prevent saving/loading, and the prompt's specific check "saved games loaded" is falsified: a save is created and loaded by a script that passes `--keys-only`.
- **Fix direction:** If `--keys-only` is meant to certify a run with no save/state side effects, either disable `TNP_CFG` command bindings during keys-only runs, reject `f6`/`f8` and menu-opening keys in `key_named`/`EngineScript_KeysOnly`, or state explicitly that key-triggered `quicksave`/`quickload` are allowed (and stop calling the run "nothing else").

### 5. A finger already down on a tab at movie end can turn the view on the first post-movie frame

- **File:line:** `src/engine/engine_subsystems.c:1680-1685` (`engine_mouse`/`g_touch_taken`), `src/engine/engine_subsystems.c:1713-1749` (`Engine_SecondScreen` sets `g_touch_taken` only here), `src/engine/engine_frame.c:1339-1344` (movie early return that skips `phase_input`/`phase_present`), `src/engine/engine_frame.c:1345-1348` (`phase_input` pumps input before `phase_present`), `src/engine/engine_flic.c:409-413, 212` (movie pump and `Input_ResetMouse` on close).
- **Failing sequence:** During a movie (`Engine_FlicFrame` returning 1, so `Engine_SecondScreen` is never called) the player touches a tab column of the bottom screen and keeps dragging.
  1. `PAL_Input_Pump` in `Engine_FlicFrame` (`engine_flic.c:410`) marks `touching = 1` but never sets `g_touch_taken` (only `Engine_SecondScreen` does). `Input_HandleMouse` accumulates deltas during the movie; `movie_close` clears them at `engine_flic.c:212`.
  2. On the frame the movie ends, `Engine_FlicFrame` pumps input, closes the movie (clearing the accumulated mouse), then `Engine_Frame` continues into `phase_input` and pumps input a second time (`engine_frame.c:554`). Any cursor movement since the movie's pump is sent through `engine_mouse` (g_touch_taken still 0) → `Input_HandleMouse` → `Input_Frame` rotates the player/camera.
  3. Only afterwards does `phase_present` call `Engine_SecondScreen`, which sees `frame - last > 1` and finally sets `touched = g_touch_taken = 1` (engine_subsystems.c:1738-1739) — too late for that frame.
- **Why it matters:** The A3 resolution says "A finger already down when the game gets the screen back … turns nobody until it is lifted." The identical one-frame window exists after any `Engine_FlicBusy()` early return at engine_frame.c:1349 or 1388, where `phase_input` has already run and `phase_present` (therefore `Engine_SecondScreen`) is skipped.
- **Fix direction:** Maintain the touch-owned flag from the pump side (e.g. record in `PAL_Input_Pump` whether the touch began in a tab region or mark the touch consumed whenever the last `Engine_SecondScreen` is more than one frame old), so `engine_mouse` suppresses deltas on the first resumed frame, not after it.

### 6. 3DS suspend/HOME resume emits `Enter` from a SELECT released while suspended

- **File:line:** `src/pal/n3ds/padkeys.h:57-72` (static `before`, `used` and the `PAL_KEY_ENTER` release test), `src/pal/n3ds/pal_n3ds.c:520-550` (`PAL_Input_Pump` has no reset on APT suspend), `src/pal/n3ds/pal_n3ds.c:475-480` (`PAL_Video_Update`/`aptMainLoop`).
- **Failing sequence:** On 3DS, hold SELECT alone while playing (pump N: `before=SELECT`, `used=0`; SELECT does not emit anything until release). Press HOME (the app is suspended; `PAL_Input_Pump` is not called while the HOME menu is up). Release SELECT in the HOME menu. Resume the game. On the first pump after resume, `held=0`, `before=SELECT`, `used=0`, so `(before & ~held & KEY_SELECT) != 0 && !used` is true and `pad_key(PAL_KEY_ENTER, 1, fn)` fires `Enter` down for one pump, followed by `Enter` up next pump. In game `PAL_KEY_ENTER` is `+use` (or in a menu it activates the selected row), so the player uses an item or confirms a menu entry without touching a button after resume. The same stale edge fires if the release happens during a blocking level load or any other interval with no input pump.
- **Caveat:** This is derived from the state machine and libctru HOME-suspend semantics; I could not run a 3DS or Citra here. If the firmware always reports a held SELECT across suspend (some libctru versions report stale hid state), the release still arrives on first pump after resume and triggers the same edge.
- **Fix direction:** Reset or reconcile `before`/`g_down`/`g_chord` on APT suspend/resume (or after any gap in pumping), so a key released without an observed pump produces releases only, not new presses.

### 7. Chord `used` flag is reset while the chord button is still held, so a later SELECT release sends `Enter`

- **File:line:** `src/pal/n3ds/padkeys.h:64-71`.
- **Failing pump sequence:**
  1. `held = KEY_SELECT | KEY_DUP`: pressed has SELECT+DUP; `used=1`, `g_chord=DUP`, `PAL_KEY_Q` down.
  2. `held = KEY_DUP` (SELECT released): no Enter (`used=1`), `g_chord` still DUP, Q stays down.
  3. `held = KEY_SELECT | KEY_DUP` (SELECT pressed again while still holding D-pad up): `pressed & KEY_SELECT` resets `used=0`; the second `if` does nothing because the chorded button was not newly pressed; `g_chord` stays DUP, Q stays down.
  4. `held = KEY_SELECT` (D-up released): Q up; `used` is still 0.
  5. `held = 0` (SELECT released): `before & ~held & KEY_SELECT` is true and `used==0`, so `PAL_KEY_ENTER` goes down for one pump.
- **Why it matters:** The second SELECT press was made with the chord button still held from the first chord; pressing and releasing SELECT around that chord produces an `Enter` (`+use`/menu activate) even though the user never made a SELECT-alone gesture after the chord. It also means a chord key held from earlier can be re-used without re-arming `used`.
- **Fix direction:** Track whether any chord button is (or was, during this SELECT hold) in `g_chord` when SELECT is released, e.g. set `used = 1` whenever `g_chord != 0` under SELECT, or suppress Enter when SELECT was ever held together with any chorded button in its press interval.

### 8. Failed/interrupted saves leave temporary files behind

- **File:line:** `src/engine/config/userdef.c:15-16, 95-110` (`userdef.tmp`), `src/engine/save/save.c:401-414` (`TNPSAVE?.TMP`).
- **Failing sequences:**
  - On a full SD card, change a setting and quit: `Userdef_Save` opens `userdef.tmp`, `PAL_FS_Flush` fails, `PAL_FS_Close` runs, and `ok && PAL_FS_Rename(...)` short-circuits. `userdef.tmp` (possibly holding partial/full buffered content) is left on the card; nothing on boot removes it.
  - Same for a save slot: `Save_Write` closes the temp after a failed flush/rename and then reopens/truncates `TNPSAVE0.TMP` to zero bytes (`save.c:412-413`); the zero-byte temp file is left on the card. A power loss between `PAL_FS_OpenMode(TEMP, WRITE)` and `PAL_FS_Rename` leaves a full/partial temp file.
  - Related: after a power loss between `rename(dst, old)` and `rename(src, dst)` for `userdef.cfg`, only `userdef.cfg~` exists. `Userdef_Load` loads it via the fallback; if the player changes nothing and exits, `Userdef_Save`'s identical-content test (`PAL_FS_LoadFile` also follows the `"~"` fallback) returns success without renaming `~` back to `userdef.cfg`; the canonical file name stays missing indefinitely.
- **Why it matters:** The prompt's "leftover temporary file" check fails. The stale temp is harmless to reads today (loaders only read `.cfg`/`.SAV`), but it consumes card space/directory entries after a failed save and the missing `userdef.cfg` name is a concrete inconsistency with the stated rename contract. There is no `PAL_FS_Delete`/remove step in either save path.
- **Fix direction:** Remove the temp on failure and at startup; in `Userdef_Save`, if the equal-content file was found only through the `"~"` fallback (or if `PAL_FS_Exists(USERDEF_FILE)` is false), complete the rename rather than returning early.

---

## What I did NOT verify

- I did not compile or run any selftest (`padkeys_selftest`, `n3ds_files_selftest`, `settings_selftest`, `engine_second_selftest`, `engine_frame_selftest`, `save_selftest`) or the engine; building/running would create files contrary to the "exactly ONE file" instruction. All findings are static source/state-machine analysis.
- I did not run on 3DS hardware or Citra: the HOME-suspend ENTER finding (6), the FAT/fsync behavior of `PAL_FS_Flush`/`PAL_FS_Rename`, and the actual `hidKeysHeld` state across suspend are based on libctru/port semantics, not observation.
- There is no Windows PAL backend in this tree (only `src/pal/desktop/pal_fs.c` POSIX and `src/pal/n3ds/pal_n3ds.c`); I could not verify the "rename over an existing file on Windows" case. The POSIX desktop backend uses `rename(2)`, which does replace an existing file; `src/pal/README.md` describes the desktop target as non-Windows.
- I did not verify real SD-card full conditions, directory-entry persistence, power-loss ordering on the 3DS filesystem devoptab, or a real `/dev/full` run (reading the selftest only).
- I did not verify that `aptMainLoop`/HOME actually suspends without pumping input in the shipped build, nor whether libctru discards or reports held keys across suspend; finding 6 is conditional on the state machine reached on resume.
- I did not re-audit the retail binary for B1/B2/B3/B4 or the PDD draw details; I relied on the cited notes and code. I did not run real maps, demos, scripts, saves, or config files, and I did not exercise a live movie/touch path on hardware.
- I did not verify the still-declared gaps in `menu-options-bindings.md` (default bindings not retail's, `MIDI_ACTIVE` default, camera height/drop item/weapon-number actions and console/text entry still unreachable on 3DS) beyond confirming they remain as stated.

---

## Resolution

By a Claude agent (Opus 5.6), 23 December 2026. Each finding was first turned into a test case; "fails before"
means that case fails on the tree this audit looked at (aa567c1). Not yet verified by a second model.

| Finding | Verdict | Change | Evidence |
|---|---|---|---|
| 1 | Real | On the 3DS, opening a file or asking whether it exists gives an interrupted rename its old name back (`settled`); on a card that cannot be written the `~` copy is used as it is | `n3ds_files_selftest.c`, fails before. Emulator: a quicksave that existed only as `TNPSAVE9.SAV~` was listed, loaded and had its name again |
| 2 | Real | `writeconfig` does nothing and says so unless this run has read the player's settings. That also covers a `writeconfig` in TNP.CFG, which runs before they are read | `settings_selftest.c`, fails before; `--demo-follow DEMO1.DEM +writeconfig` left the file alone |
| 3 | Real | `--keys-only` has a list of what it allows (--vpk, --map, --zone-mb, --media, --no-intro, --flics, --menu, --window, --frames, --script) and refuses anything else before any option acts | `engine_frame_selftest.c`; on the command line, `--demo-state o.bin` creates no file |
| 4 | Agreed, stays allowed: a player can press F6 and F8 | `engine_script.h` says that such a script can write and load saved games. The log line counts the presses of quicksave and quickload keys. Saves made through the menu are not counted | The recorded route: 13194 events, 0 and 0. A script with F6 and F8: 1 and 1 |
| 5 | Real | The mouse look asks whether the second screen was served in the frame before; after a movie it was not | `engine_second_selftest.c`, fails before |
| 6 | Real in the logic; whether HOME does this on a console is not shown | When the system suspends the game (HOME, lid), a SELECT that is down is no Enter any more; keys let go meanwhile are let go. A SELECT let go during a long level load still counts | `padkeys_selftest.c`, fails before. The emulator does not pass HOME on to the game, so the call from the system is untested |
| 7 | Real | SELECT is no Enter while a button pressed with it is still down | `padkeys_selftest.c`, fails before |
| 8 | Real | A failed write removes its temporary file (`PAL_FS_Remove`), settings and saves. The cut-off rename is completed, see 1. A temporary file left by a power cut stays until the next save of that slot writes over it | `save_selftest.c`, `engine_second_selftest.c`, fail before |
