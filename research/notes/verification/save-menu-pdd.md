# Adversarial verification: save / reload / menu / PDD

Reviewer model: **litellm/deepseek-v4.1-flash**, variant **high**
Review date: 2026-12-22
Status: FINAL (skeleton written first, findings updated as verified)

## Scope reviewed
- `src/engine/save/save.c`, `src/engine/save/save.h`, `src/engine/save/tests/save_selftest.c`
- freeze/restore, reload, disk-save in `src/engine/engine_level.c`
- `World_DestroyActor` / `WORLD_SPAWN_NO_ACTORS` in `src/engine/world/world_level.c`
- `src/engine/menu/menu.c`
- `src/engine/hud/hud_pdd.c`
- menu/PDD key handling in `src/engine/engine_subsystems.c` (`Engine_HandleKey`) and `src/engine/engine_frame.c`, plus `src/engine/input/input.c` and `src/pal/desktop/pal_input.c`
- Evidence used: `evidence/tnp_decompiled.c` (FUN_00472c30, FUN_00473a80, FUN_00473db0, FUN_00479460, FUN_0047c400), `research/notes/analysis/menu-ui.md`, `research/notes/analysis/menu-values.md`, `evidence/SCRIPTS.RPC` and `evidence/rpc_dis`.

Severity scale: Critical = memory corruption/exploitable; High = data loss / crash / security boundary; Medium = wrong game state or reproducible malfunction; Low = hardening / documented-claim gap.

---

## Findings

### F1 — reload zeroes the player score (state machine regression)
- **Severity:** High (data loss on death/reload)
- **File:line:** `src/engine/engine_level.c:851-869` (`do_reload`), `src/engine/engine_level.c:727-731` (`swap_map` → `EnginePlayers_OnLevelReset`), `src/engine/world/world_players.c:53-66` (`World_PlayersLevelReset` zeroes `p[i].score` and `team[i].score`)
- **Evidence:** Retail `reload` FUN_00473db0 (`evidence/tnp_decompiled.c:102078-102160`) reads the saved level name and calls the saved-map loader, spawns records whose entity is 0, and restores respinfo — it does **not** call FUN_00479460 (the level-reset routine). The port routes `do_reload` through `enter_level` → `swap_map` → `EnginePlayers_OnLevelReset()` → `World_PlayersLevelReset()`, which sets `score = 0` for all players/teams. `SaveRespawn` (`save.h`) has no score/team/powers/flags fields, and `do_reload` restores only level, globals and PDD. `do_load` does restore `p->score` from `SaveGame`, so only the reload path loses it.
- **Concrete failing scenario:** Play to score 500, trigger the scripted death/reload (`NetReloadOnDeath` / `reload` console command). The map reloads and the score reads 0; the HUD/score prim now reports 0, and any script test on score (e.g. exit gating) behaves differently than before death.
- **Fix:** In `do_reload`, capture `p[0].score`, `p[0].enterTime`, `p[0].powers`, `p[0].flags`, `p[0].team`, and team scores before `enter_level`, or add those fields to `SaveRespawn` and restore them after `enter_level` (matching `do_load`). Also stop routing `do_reload` through `EnginePlayers_OnLevelReset` if its score zeroing is not intended for reload.

### F2 — engine naturals / script-visible rule cvars are not saved or restored
- **Severity:** High (completeness: gameplay state survives load incorrectly)
- **File:line:** `src/engine/save/save.h:65-79` (`SaveGame` has only `rule[5]`, globals, PDD, player fields), `src/engine/save/save.c:702-742` (`in_game` only reads those), `save.c:343-369` (`out_game`), `src/engine/engine_level.c:975-990` (`do_load` restores only `Save_RuleName` list), `src/engine/engine_subsystems.c:1088-1142` (rule cvars registered and naturals synced lazily via `g_nat_shadow`, not persisted)
- **Evidence:** `Save_Game` contains `PcodeValue globals[]`, `EnginePdd`, `rule[5]`; it contains no `w->vm.nats[]` and no console cvar snapshot beyond the 5 rules (`RULE_SKILL`, `RULE_HANDICAP`, `rule_netgame`, `rule_respawn`, `rule_monsters`). `evidence/rpc_dis evidence/SCRIPTS.RPC -all` shows the scripts read naturals/cvars that affect play: `rule_auto_handicap`, `rule_gameflags`, `rule_scorelimit`, `rule_transitions`, `rule_vehicles`, `gData3`, `gData4`, `gString2`, `gString3`, `cameraCode`, plus `a_Acceleration`, `a_momentummax`, `CameraTilt`. `engine_sync_naturals()` only pushes a console value into the VM when the console value changed since its shadow, and skips string cvars; nothing re-seeds unchanged values from a save. Only the 5 rules are written/restored on load.
- **Concrete failing scenario A:** Start a game, change `rule_vehicles` (e.g. a script or console sets it to 0), quicksave, change it to 1, quickload. The save does not contain `rule_vehicles`, so it stays 1 after load; scripts reading that natural behave differently from the saved game. Same for `rule_transitions`, `rule_scorelimit`, `rule_gameflags`, `rule_auto_handicap`, and `rule_timelimit`.
- **Concrete failing scenario B:** A script stores state in `w->vm.nats[gData3]`/`gData4` or `cameraCode`. Save, play on, load. `do_load` never writes `w->vm.nats[]`; the VM natural keeps the pre-load live value rather than the saved value.
- **Fix:** Serialize the non-derived `PcodeNat` values (or all `w->vm.nats[]` plus their names via the object natural table) and restore them on load; alternatively widen `SaveGame` to persist all rule/cvar naturals read by scripts and explicitly re-seed `w->vm.nats` on load instead of relying on `g_nat_shadow` differential sync.

### F3 — `scripts_crc` does not cover service/routine/nat tables or the string-offset index
- **Severity:** Medium-High (PD-SV2 guarantee falsified; wrong strings/code bindings accepted)
- **File:line:** `src/engine/save/save.c:85-103` (`scripts_crc` hashes only `o->code[0..codeSize)` and `o->stringHeap[0..stringHeapSize)`); `src/engine/pcode/object.c:450-560` (string offsets, service/routine/nat tables live outside those two regions)
- **Evidence:** `PcodeObject` stores `stringOffsets` (allocated array of base-relative offsets), `services[]`, `routines[]`, `prims[]`, `nats[]` separately. `Object_String(o, i)` for `i >= stringCount` returns `o->services[i - stringCount].name`, and for strings returns `o->blob + o->stringOffsets[i]`. `scripts_crc` hashes only the code bytes and the raw string heap bytes; it does not hash `stringOffsets`, service names, routine/nat names, `nat` types, `globalCount`, or the header. Therefore two objects with identical code and heap text but different string-offset ordering or renamed services/routines/nats have the same `scripts_crc`.
- **Concrete failing scenario:** Patch a build's `SCRIPTS.RPC` (or replace it with a modified pack) such that the same save's `PCV_STRING` ids resolve to different service names (ids ≥ `stringCount`), or reorder `stringOffsets` so id 12 is a different piece of text while the heap bytes and code are unchanged. `Save_Read` accepts the save (`get32(b+16) == scripts_crc(scripts)`) and loads it with the wrong strings/service names, violating save.h PD-SV2 ("code addresses and string ids have no meaning elsewhere").
- **Fix:** Hash the parsed object identity over all id-bearing regions: `stringOffsets[stringCount]`, each service/routine/nat table record (names, codeAddr, field2/aux), `globalCount`, and `entitySize`, or hash the whole canonical blob (`blob[0..consumed)` / all bytes) excluding only non-semantic padding. Also fix the static cache key below.

### F4 — `scripts_crc` static cache disregards `stringHeap`/`stringHeapSize`
- **Severity:** Low-Medium
- **File:line:** `src/engine/save/save.c:85-101`
- **Evidence:** Cache test is `if (o != seen || o->code != seenCode || o->codeSize != seenSize)`, then computes over `o->stringHeap`/`o->stringHeapSize`. The key omits both the string heap pointer and its size.
- **Concrete failing scenario:** A reloaded/edited script object is allocated at the same address and reuses the same code buffer/size with a different string heap (e.g., strings changed in place or a reloaded object whose blob address is reused by the allocator); `scripts_crc` returns the stale CRC and either accepts a save against a different script string table or rejects a valid save.
- **Fix:** Include `o->stringHeap`, `o->stringHeapSize` (and preferably the new table fields from F3) in the cache key, or remove the unsafe cache.

### F5 — hostile save can force `PcodeVm` to use a stale natural/process state with no scripts object; NULL deref in resume path
- **Severity:** Medium (crash / DoS on hostile input in object-missing configuration)
- **File:line:** `src/engine/save/save.c:605-634` (`in_process` uses `scripts == NULL ? codeEnd 0` and still creates live coroutines), `src/engine/world/world_msg.c:264-294` (`run_process`: when `c != NULL`, skips `World_ResolveCode` and calls `PcodeVm_Resume(&w->vm, w->object->code, w->object->codeSize, c->pc)` at line 287), `src/engine/engine_subsystems.c:738-745` (missing `SCRIPTS.RPC` is non-fatal; `w->object` can be NULL)
- **Evidence:** `PC_Init` logs missing `SCRIPTS.RPC` and continues with `g_scripts_rpc == NULL` (non-fatal). `Save_Read`/`Save_Parse` accept a save whose `scripts_crc` is 0 when `scripts == NULL` (`scripts_crc(NULL)` returns 0). A crafted save can mark an actor with nonzero `+0x60` routine and set `O_PCSAV` to a coroutine (owner matching slot+1). On load `save_apply` installs the coroutine; `World_Tick` → `pump_entity` sees `O_ROUTINE > 0`; `run_process` gets `c != NULL` and skips the `World_ResolveCode` guard, then dereferences `w->object->code` with `w->object == NULL`.
- **Concrete failing scenario:** Run the engine without `SCRIPTS.RPC` in the pack (or with a pack where PC_Init failed), then load a hand-crafted save with a suspended process. Engine crashes on the next tick instead of reporting a corrupt/unsupported save.
- **Fix:** Reject saves with any nonempty `procs[]` when `scripts == NULL` (or when `w->object == NULL`), and harden `run_process` to NULL-check `w->object` before `PcodeVm_Resume`.

### F6 — hostile save message pool not structurally validated (duplicates, `next == 0`, unreachable chains)
- **Severity:** Low (wrong message delivery; no memory unsafety or unbounded loop confirmed)
- **File:line:** `src/engine/save/save.c:659-669` (`in_level` messages), `src/engine/world/world_msg.c:125-160` (pool allocator + `msg_pop`), `src/engine/world/world_msg.c:145-156` (`msg_pop` zeroes `pool[h].next` after reading it, which bounds any cycle)
- **Evidence:** The parser validates each `next` only with `in_range(..., -1, WORLD_MSG_MAX - 1)`: it accepts `next == 0`, accepts duplicate entry indices (the later entry silently overwrites the earlier one after the count was checked), and does not validate that each `next` names an emitted entry or that the emitted count equals the number of distinct slots. Actor `O_MSGS` head/tail are arbitrary raw entity bytes and are not validated against the pool at all. **Re-read correction:** I initially suspected a cycle could spin to `WORLD_PUMP_GUARD`; `msg_pop` sets `pool[h].next = 0` on each pop, so a 2→3→2 loop terminates after at most a second delivery of 2. No unbounded loop was confirmed.
- **Concrete failing scenario:** Reseal a save with an actor head pointing at an entry whose `next == 0` and `type != 0`: the entry is delivered once even though the writer would never have serialized a `next == 0` entry. Or write two entries with the same index; the second overwrites the first, the serialized count still includes both, and a chain referencing the first now sees the second's type/params. Messages that pointed at the overwritten entry are silently redirected. Also a hostile actor head of `-5` or `600` is silently ignored (`msg_pop` returns empty) rather than rejected.
- **Fix:** Reject duplicate indices, reject `next == 0` (or normalize to -1 before counting), require each `next` to be `-1` or an emitted/used index, require exactly the emitted set to be populated, and validate every actor's head/tail against `0` or `1..WORLD_MSG_MAX-1` (and that head entries exist) during `in_level`/`in_game`.

### F7 — `keep_text` static inline-string pool is never reset and silently drops text when full
- **Severity:** Medium (persistent cross-load state corruption / DoS)
- **File:line:** `src/engine/save/save.c:502-521` (`static char pool[4096]; static size_t used;`), `save.c:545-556` (inline string path)
- **Evidence:** `pool` and `used` are file-static and never cleared by `Save_GameFree`, `Save_Parse`, or level/game shutdown. `in_value` checks only for NUL bytes in the inline text; it does not enforce uniqueness against `pool` or set `in->bad` when `keep_text` returns `""` on overflow.
- **Concrete failing scenario:** Load a crafted save containing ~16 distinct inline strings of 255 bytes (or simply load many saves over a session); `used` reaches 4096. Subsequent saves with any new inline string (e.g. a player name not in the script string table) silently deserialize that `PCV_STRING` as `""` instead of its text, with `SAVE_OK` reported. This persists across subsequent `loadgame` calls in the same process, including legitimate saves.
- **Fix:** Make the string pool per-`SaveGame` (owned and freed with the game) or reset/hard-fail on overflow; return an explicit parse error when the pool is full rather than `""`.

### F8 — `Save_Write` leaves a stale `.TMP` file on any failure and does not fsync the directory
- **Severity:** Low-Medium (write-path robustness; privacy/leftover file)
- **File:line:** `src/engine/save/save.c:417-436` (temp open/write/rename), `src/pal/desktop/pal_fs.c:145-157` (`PAL_FS_Rename` fsyncs file, then `rename`, no directory fsync)
- **Evidence:** On open/write/measure mismatch/rename failure, `ok` becomes false, `PAL_FS_Close(f)` runs, and `PAL_FS_Rename` is skipped, but `TNPSAVE<N>.TMP` is never removed. `PAL_FS_OpenMode(temp,...,PAL_FS_WRITE)` truncates the previous temp next time, so the old save itself survives (good), but a full disk leaves a partially written `.TMP`; a rename failure after a successful write leaves a complete `.TMP` beside the old save. After `rename()` there is no directory `fsync`, so on power loss the rename may be lost while the old file remains or disappears.
- **Concrete failing scenario:** Fill the disk (or make `TNPSAVE3.TMP` a directory, as the selftest does) and save to slot 3. The old `TNPSAVE3.SAV` survives, but `TNPSAVE3.TMP` is left behind (or the directory stays and future saves fail until removed). Power loss just after `rename()` may lose the new name on filesystems that need directory fsync.
- **Fix:** `unlink(temp)` on every failure path after open; after `PAL_FS_Rename`, fsync the parent directory (and surface an error if that fails); on write error also truncate/close and confirm the previous target is untouched.

### F9 — partially applied `loadgame` after `enter_level` failure loses the running game and the old saves
- **Severity:** Medium (state loss / inconsistent failure path)
- **File:line:** `src/engine/engine_level.c:975-998` (`do_load`: `saves_forget()`, `memcpy(L.saves, g->levels)`, `L.respawn = g->respawn`, move ownership, then `enter_level`); `engine_level.c:727-739` (`swap_map` calls `WorldEffects_Uninstall`, `grids_release`, `Engine_SwapMap`; failure calls `stop_playing`)
- **Evidence:** `do_load` checks `EnginePlayers_LevelAvailable(g->current->name)` before mutating, but the map can still fail to load in `Engine_SwapMap` (missing/corrupt `.VBM`, resource failure). `saves_forget()` and ownership transfer happen before `enter_level`; `enter_level` calls `swap_map`, which on failure calls `stop_playing()` (sets `disconnected = 1`, opens menu) and returns 0. `do_load` then skips globals/PDD/player/seed restoration and frees `g`, leaving the old visited levels gone, `L.saves` holding the failed save's levels, and `L.respawn` overwritten with the failed save's respawn while the old game is stopped. Rules were already changed before `enter_level` too.
- **Concrete failing scenario:** Player is in a long game with visited-level snapshots. The loaded slot references a map whose `.VBM` has been removed/corrupted but is still in the level-name table. `loadgame` appears to fail (map load log) but the menu opens and the prior game's visited levels/respawn are already destroyed; returning to gameplay is impossible without starting over.
- **Fix:** Do not mutate `L.saves`/`L.respawn`/rules until `enter_level`/`swap_map` succeeds. Stage the loaded game in locals (or load the map first, verify, then swap ownership and apply state); on failure restore the previous `L.saves`/`L.respawn` and rules.

### F10 — one-slot `L.request` lets the F6/F8 keys / console save/load overwrite a pending exit or map change
- **Severity:** Medium (actions during a level change)
- **File:line:** `src/engine/engine_level.c:104,1011,1019,1025-1056` (single `L.request`; `EngineLevel_Save`/`Load` assign unconditionally; `EngineLevel_Frame` has one `req`), `src/engine/engine_subsystems.c:1667-1671` (F6/F8 key events handled regardless of state/menu), `engine_level.c:1109-1112` (`EngineLevel_Accept` sets `REQ_WARP`)
- **Evidence:** `EngineLevel_Accept` sets `L.request = REQ_WARP`, but `EngineLevel_Save`/`Load` overwrite `L.request` with no check for an existing `REQ_WARP`/`REQ_MAP`/`REQ_RELOAD`. The F6/F8 key events are handled before the state check in `Engine_HandleKey` (only excluded while `Menu_Typing`), so pressing F6 or F8 in the same/next input batch as an exit choice or `warpto` silently replaces the pending warp. `EngineLevel_Frame`'s REQ_SAVE comment "does not answer a pending exit" is false in this case: the pending exit request no longer exists.
- **Concrete failing scenario:** At an exit choice, press Enter (accept) and F6 in the same frame/batch. The queue has ACTIVATE + quicksave; `EngineLevel_Accept` sets REQ_WARP, then the console executes `quicksave` and `EngineLevel_Save` overwrites `L.request = REQ_SAVE`. Next frame the game saves instead of warping; if the user pressed F8 instead, the save is abandoned and quickload runs. Similar for `WARPTO`/`map`/`reload` console command overwritten by a later F6/F8.
- **Fix:** Reject `EngineLevel_Save`/`Load` while `at_exit()` or `L.request != REQ_NONE` (or queue requests), and gate F6/F8 on `EngineLevel_State() == ENGINE_LEVEL_RUNNING` / `!EngineLevel_IsFrozen()` (or document deliberate override and handle it explicitly).

### F11 — key repeat is not suppressed for PDD/menu; synthetic key-up makes repeats look like new presses
- **Severity:** Medium (menu navigation / save commit / PDD toggling misbehaves on held keys)
- **File:line:** `src/engine/engine_subsystems.c:1651-1686` (`Engine_HandleKey`: PDD key table at 1674 is handled on every `down` without a `g_key` edge check; final `Input_HandleKey(key, 0)` at 1685-1686 clears `g_key` after a down), `src/engine/input/input.c:230-258` (`if (down && !g_key[key])` is the only edge filter), `src/pal/desktop/pal_input.c:134-142` (SDL_KEYDOWN including repeats forwarded as down)
- **Evidence:** `Input_HandleKey` suppresses repeat only while `g_key[key] != 0`, but `Engine_HandleKey` injects a synthetic release (`Input_HandleKey(key, 0)`) after every menu/frozen keydown, so the next SDL repeat KEYDOWN passes the `!g_key[key]` test and pushes another menu action. PDD keys never even go through `Input_HandleKey` while open — they are dispatched directly from `Engine_HandleKey` for every `down` event, so SDL auto-repeat repeats PDD actions. Menu navigation and slider `Menu_Adjust` therefore repeat at OS repeat rate.
- **Concrete failing scenario:** Hold Enter on Save Game: first down enters `Menu_Typing`; before the user types, an auto-repeat Enter arrives as a fresh edge, `Menu_Activate` commits the default/empty title and closes the menu, saving a slot the user only meant to open for editing. Hold Tab over the game: PDD opens and immediately closes on the next repeat. Hold Escape with PDD open: first repeat closes PDD, next repeat opens the main menu, further repeats push BACK and close it. Holding right arrow on a slider moves it multiple steps rather than once.
- **Fix:** Do not synthesize `Input_HandleKey(key, 0)` for edge state (track a separate "key was used by UI" flag/latch that clears on real key-up), or add explicit repeat filtering for UI/PDD actions; filter SDL repeat events (`e.key.repeat`) at the PAL layer if retail ignores key repeat.

### F12 — (withdrawn) menu glyph scaling divides by zero
- **Severity:** none (falsified on re-read)
- **Note:** `glyph_blit` at `src/engine/menu/menu.c:298-316` computes `dw`/`dh` and guards neither, but both division expressions are inside `for (k = 0; k < dh; k++) for (i = 0; i < dw; i++)`, so a zero `dw`/`dh` skips the loop and never divides. No crash from narrow glyphs. Only potential remaining issue would be a non-NULL `g->pixels` with mismatched width/height (font parser contract).

### F13 — PDD scaling multiplies in `int` and degenerates for tiny buffers
- **Severity:** Low (robustness / cosmetic, no out-of-bounds write)
- **File:line:** `src/engine/hud/hud_pdd.c:160-170` (`put` correctly checks `x < w && y < h && y < rows`; `px = x * p->w / HUD_PDD_W`, `py = y * p->rows / HUD_PDD_H`), `hud_pdd.c:172-186` (`blit` doubles), `hud_pdd.c:423-430` (entry validates `panelRows > 0` only)
- **Re-verified:** `put` does check `y < p->h`, so `panelRows > h` is clipped rather than an OOB write. The real weaknesses are (a) `x * p->w` and `y * p->rows` use `int` multiplication (overflow for extreme caller dimensions), and (b) for small buffers (`1x1`, `160x100`) the integer mapping collapses `px(x+u)` and `px(x+u+1)` to the same value, so `blit`/`fill` loops draw nothing; the selftest only asserts `>= 0`, not that a 1x1 draw produces output.
- **Concrete failing scenario:** Caller uses the header's "fills a screen of its own" contract with `w=1,h=1,rows=1`: `Hud_PddDraw` returns 0 written (no PDD pixels at all) though the API accepts the size; a caller passing very large `w`/`rows` risks `int` overflow in `px`/`py`, producing wrong scaled coordinates (still clipped by `put`).
- **Fix:** Use `(long)x * p->w / HUD_PDD_W` / `(long)y * p->rows / HUD_PDD_H` (as other HUD modules do), or accumulate fractional scale; decide/document the tiny-buffer minimum.

### F14 — save description / slot text can inject console syntax into `SAVEGAME`
- **Severity:** Low-Medium (hostile save or title can execute extra console commands)
- **File:line:** `src/engine/menu/menu.c:513-523` (`Menu_TypeChar` rejects `"` and `;` only for typed characters), `menu.c:663-677` (commit uses `g_entry` directly in `snprintf(buf, "SAVEGAME %d \"%s\"", ...)` at line 673), `menu.c:354-372` (`slots_fill` takes `slotText` from `Save_Describe` verbatim), `save.c:743-770` (`check_header` sanitizes only bytes < ' ' and > '~', not `"`/`;`), `engine_subsystems.c:1638-1645` (`menu_level_title` can return map/level strings)
- **Evidence:** A save header description is stored in `SaveInfo.description` after replacing only non-printable bytes; `"` and `;` pass through. In the Save menu, a used slot's text is copied verbatim into `g_entry` when activated (`Menu_Activate`: `snprintf(g_entry, ..., g_slotText[g_sel])`), bypassing `Menu_TypeChar`'s filtering. Committing builds `SAVEGAME <n> "<g_entry>"` and `apply_menu_command` passes it to `Console_StuffCmd`. `;` is a console command separator (see `save_selftest`: `"savegame 0 x;savegame 12 x"`), so an embedded `;` executes additional commands; a `"` terminates the quoted description early. `g_entry` also accepts `'"'`/`';'` if filled from `host.levelTitle()` (no filter).
- **Concrete failing scenario:** Craft a save file (or edit one) whose description is `x";quit` (or `x";savegame 1 "y` / `x;loadgame 9`). Open Load/Save slot, edit/commit or press Enter in Save: the menu generates `SAVEGAME 1 "x";quit"` and Console_StuffCmd runs `QUIT` (or `loadgame 9`) as a side effect. Similar with a map title containing a quote/semicolon.
- **Fix:** Sanitize descriptions in `SaveInfo` to the same allowed set as `Menu_TypeChar` (or reject `"`/`;` and control chars), and escape/encode the description when building the command (or bypass the text command path and call the save API with an explicit buffer). Validate `g_entry` on commit regardless of source.

### F15 — `Menu_ItemGreyed` / `Menu_SetItemValue` / slider sync gaps leave stale UI values
- **Severity:** Low (documented sync claim not implemented for most sliders)
- **File:line:** `src/engine/menu/menu.c:181-184` (comment: values "corrected by Menu_SetItemValue"), `src/engine/engine_frame.c:646-649` (only Video items 4/5 are synced from renderer sinks), `src/engine/engine_frame.c:661-663`, `src/engine/menu/menu.c:416-433` (`Menu_Init` seeds Controls/Audio/Video from fixed retail defaults, never reads current cvars)
- **Evidence:** Engine only calls `Menu_SetItemValue` for `Screen Size` (index 4) and `Blit Overlays` (5) when entering Video. Controls sliders (Joy/Mouse sensitivity), Audio sliders (MIDI/CD/SFX volume), and Video Gamma/Brightness/Contrast are seeded once in `Menu_Init` to hardcoded defaults. If `TNP.CFG` or a console command changed `MIDI_VOLUME`, `GAMMA`, `JoySensitivityX`, etc. before opening the menu, the menu displays and steps from the default, not the live cvar; a single arrow press writes `default ± 0.05` to the cvar, overwriting the user's configured value.
- **Concrete failing scenario:** Set `MIDI_VOLUME 0.10` via the console/config, then open Options → Audio. The slider shows `1.00`; pressing left once writes `0.95` to `MIDI_VOLUME`, jumping the volume from 0.10 to 0.95.
- **Fix:** On opening each Options screen, query the owning subsystem/cvar and call `Menu_SetItemValue` for every slider/choice (or expose a host callback), matching the header's "retail re-reads the cvar" claim.

### F16 — `links()` signed overflow on hostile PDD page values (`s->page[i] + 100`)
- **Severity:** Low (UB on resealed hostile save; no write)
- **File:line:** `src/engine/hud/hud_pdd.c:404-407` (`Hud_PddText(6, s->page[i] + 100)`), `src/engine/save/save.c:566-577` (`in_section` accepts arbitrary int32 `page[]`)
- **Evidence:** `in_section` validates only `count` and `current`, not the values of `page[i]`. `links()` computes `s->page[i] + 100` in `int`; a page value near `INT_MAX` overflows (UB), and a value like `INT_MIN` etc. is passed to `Hud_PddText`, which bounds-checks `id` but the add already overflowed.
- **Concrete failing scenario:** Reseal a save with `notes.page[0] = 2147483647`; open the PDD Link section (or any draw that calls `links()`); UBSan reports signed-integer-overflow and on some compilers the resulting id wraps negative and displays an empty row instead of a rejected page.
- **Fix:** Validate `page[i]` against the valid table range in `in_section` (or clamp in `links()` using a checked add before calling `Hud_PddText`).

### F17 — `Hud_PddInputKey` static `last` section and `V` selection state not reset on new game/load
- **Severity:** Low (wrong PDD landing section after new game/reset)
- **File:line:** `src/engine/hud/hud_pdd.c:139-148` (`Hud_PddReset` only zeroes `V`, `Hud_PddFree` calls it), `hud_pdd.c:544-548` (`static int last = PDD_MAP;`), `engine_level.c:833-846` (`do_map` calls `EnginePlayers_PddReset`, not `Hud_PddReset`), `engine_level.c:992-995` (`do_load` restores PDD, not HUD V)
- **Evidence:** `last` is function-static and survives `Hud_PddFree`/`Hud_PddReset`; `V.noteOpen`/`V.noteTop`/`V.weapon`/`V.item` are reset only by `Hud_PddFree` (called at subsystem shutdown), not by `EnginePlayers_PddReset` on `map` or `do_load`. Loading a save from a session where the PDD Link note was open leaves `V.noteOpen == 1` for the loaded game's notes list (if it has notes), showing the first note instead of the list.
- **Concrete failing scenario:** Open PDD → Link → read a note (`V.noteOpen = 1`), then `loadgame` into a save with downloaded notes. On next PDD open, the Link section draws the note text instead of the list until Back is pressed; `noteTop` also carries over.
- **Fix:** Reset `Hud_Pdd` view state (including `last`) when a game/level loads or resets; expose a `Hud_PddNewGame()` and call it alongside `EnginePlayers_PddReset`/`do_load`.

### F18 — `do_load` accepts a save with `player == -1` and silently skips player restore while restoring player stats
- **Severity:** Low
- **File:line:** `src/engine/save/save.c:694-700` (`in_actor_slot` allows `-1`), `src/engine/engine_level.c:983-994` (`if (live(pool, g->player) != NULL) player_restore(...)`, then still sets `p->powers`, `flags`, `enterTime`, `score` and `EnginePlayers_Resume`)
- **Evidence:** A resealed save with `player = -1` (or a save created after the player actor died between request and frame) passes `in_actor_slot`; `do_load` loads the level, does not create a player (`player_restore` skipped), but still overwrites the player table and calls `EnginePlayers_Resume`/closes the menu. Worse, `Engine_FindPlayerSlot()` returns the cached `g_player_slot` from the previous game if that slot happens to be live in the loaded level (it is never cleared when `player_restore` is skipped), so gameplay can treat an arbitrary loaded actor at the old slot index as the player.
- **Fix:** Require a live player actor for a current-level save (or explicitly spawn one at a start spot when `player < 0` before restoring stats) and reject `SAVE_OK` for a map with no player if a game requires one.

---

## What I did NOT verify
- I did **not** run the binaries/tests, ASAN/UBSAN, or fuzz `Save_Parse` against a live pack; findings on hostile parsing are by source review and the selftest's own method (it reseals CRC). Runtime crash reproduction in F5 depends on a build/pack without `SCRIPTS.RPC`.
- I did **not** audit the full `evidence/tnp_decompiled.c` implementation of `FUN_0047db10`, `FUN_00454be0`, `FUN_00421790`, or the complete retail save format; only the save/load/reload entry points were read to check reload behavior (F1) and the port's save layout claims.
- I did **not** verify every claim in `research/notes/analysis/menu-ui.md` or `menu-values.md` against the binary (only spot-checked the save/load rows, item names/order, slider/choice rules, and the notes' own citations); the port's item tables/behaviors were checked against the analysis notes and selftest, not re-disassembled.
- I did **not** verify audio/music state beyond `EnginePlayers_Resume`/song id restoration, nor animation/sequence state, particle pools, world effects brush internals (PD-EL2), render/CLACTORS state, timer scheduling beyond entity `next-think`/`timer` and `World.time`, or network state; these are outside the listed files or only partially inspected.
- I did **not** exercise actual full-disk, power-loss, filesystem-rename semantics, or real SDL key-repeat timing; F8/F11 are code-path findings.
- I did **not** test `Menu_Draw` on the actual `fonts\\*.sfd` assets (not present in the workspace).
- I did **not** verify `World_PlayersLevelReset` semantics against the exact retail `FUN_00479460` body (only cited callers/notes) or whether retail score is expected to persist across every reload path; F1 rests on the decompiled reload flow not calling that reset while the port does.

## Verdict
The save parser is **substantially hardened** against ordinary truncation/corruption: header/payload CRC, bounded counts, bounded actor/string/PDD indices, bounds-checked script string resolution, code-size-bounded PCs, stack/local/frame limits, and an end-mark/trailing-byte check are all present, and the existing selftest's resealed-damage pass is meaningful. However:
- The **reload state machine has a concrete regression (F1: score/team score zeroed)** and **completeness gaps** (F2 naturals/rule cvars; F18 playerless load).
- The **script identity checksum does not cover the object tables (F3/F4)**, so the PD-SV2 guarantee is falsified.
- Hostile resealed saves still hit **robustness corners**: F5 missing-object resume NULL deref, F6 malformed message pools/duplicate entries, F7 global string pool depletion, F16 signed overflow in PDD link drawing.
- The **write path preserves the previous save** on a failed open/write/rename as intended, but leaves stale `.TMP` files and lacks directory fsync (F8); a failed map load in `loadgame` destroys the prior game's saved-level/respawn state (F9).
- **Menu/PDD** logic is generally careful about bounds and greyed rows, but has a real **key-repeat/synthetic-release interaction (F11)**, a **console-injection path through save descriptions (F14)**, and minor UI-state/scaling/reset gaps (F13, F15, F17).

No Critical (arbitrary memory write/read from a hostile save) finding was confirmed by source review; the highest-risk confirmed issues are F1/F2/F3/F9/F11.

## Resolution

Each finding was checked against the code and the retail binary before anything was changed. "Test" names the check that
fails when the fix is taken out (tried for each one marked *).

| Finding | Ruling | What was done | Test |
|---|---|---|---|
| F1 | **Wrong.** `reload` 0x473db0 calls 0x4727c0, which calls 0x479460 (`tnp_decompiled.c`, in 0x4727c0 after `_DAT_006c174c = 3`); that loop zeroes 0x6d4c3c, the score, for every player and team. `respinfo` holds the score as text, but its readers (0x454c70, 0x421790) take only globals and PDD pages. Powers, flags and team were never touched by the port's reset | Behaviour kept and written down (PD-EL3) | `test_reload_player_record` pins score 0, powers and team kept |
| F2 | **Mostly wrong.** No shipped routine writes `gData*`, `gString3/4` or `cameraCode`; `gString1/2` are set and read inside one routine; `burninhell` is set by `common_pre` on every entry. Retail does not save `rule_vehicles` or `rule_transitions` either. True part: the port kept five rules, retail eleven (0x47db10) | All eleven saved, version 2; `Engine_ShareNaturals` runs before the `_pre` services so the scripts see them at once | `test_rules` * |
| F3 | Holds | Checksum over the whole object | `test_unsound`, altered table * |
| F4 | Holds | Cache removed | `test_unsound`, changed in place |
| F5 | Holds | Saves need a script object; `run_process` records a fault without one | `test_unsound` * |
| F6 | Holds for duplicates and `next == 0`; both refused. Unreachable entries and odd heads stay accepted: the pump bounds them, as the finding says | Parser | `test_unsound` * |
| F7 | Holds | Full pool is an error; texts of a refused file are taken out again | `test_unsound` * |
| F8 | Half. The leftover copy holds; it is emptied. A lost directory entry leaves the old file or the new one, which is all `PAL_FS_Rename` promises, so no directory fsync | `Save_Write` | `test_unsound` * |
| F9 | Holds | The running game is captured before the load and put back when the map fails | `test_unusable_map` (a pack with a broken map) * |
| F10 | Holds | A save waits beside any request and is written first; a load is refused while a level change is pending; an unanswered exit offer survives a save | `test_with_exit` * |
| F11 | Holds | `Engine_HandleKey` tracks held keys; repeats act only for the arrows and backspace | `test_held_keys` * |
| F12 | Withdrawn by the auditor | - | - |
| F13 | Overflow holds, for sides over 6.7 million pixels; sides over 32767 are refused. A 1x1 panel has one sample per 320 columns, which is not a defect | `Hud_PddDraw` | `hud_pdd_test` |
| F14 | Holds | Every title passes the keyboard filter, whatever its source | `menu_selftest` |
| F15 | Holds | Sliders read the live variables when a screen opens (`MenuHost.value`) | `menu_selftest` |
| F16 | Holds | Checked before the addition | `hud_pdd_test` under UBSan |
| F17 | Holds | `Hud_PddReset` on a new game and on a load; it also forgets the last section | `hud_pdd_test` (the reset itself, not its two callers) |
| F18 | Holds for crafted files; the writer never makes one | A save without a live player is refused | `test_unsound` * |
