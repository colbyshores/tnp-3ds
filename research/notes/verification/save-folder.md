# Adversarial verification — Save folder (settings.json, saved games)

Reviewed by: `litellm/deepseek-v4.1-flash`
Date: 2026-12-25
Scope: `evidence/change.diff` as applied in `src/` (read-only audit; no network or knowledge-base tools used).
Methods: source inspection; targeted parser harness compiled with `-fsanitize=address,undefined` (300,000 random inputs plus targeted cases); integration harness linked against the real desktop `src/pal/desktop/pal_fs.c`; ARM cross-compile with `-fstack-usage` for 3DS frame sizes.

## Findings

### 1. HIGH — Any read error on `settings.json` is treated as "absent" and defaults are immediately written over it

- `src/engine/config/userdef.c:335-344` (`Userdef_Load` only distinguishes `PAL_FS_LoadFile(...) == PAL_OK`; every error code, including `PAL_ERROR` and `PAL_TRUNCATED`, falls into the "no file" path and does not take the `settings.bad` backup branch).
- `src/engine/engine_subsystems.c:2429-2431` calls `Userdef_Load()` followed immediately by `settings_save()`.
- `src/engine/config/userdef.c:123-130` then sees that the comparison load fails (`ok = 0`), writes `Save/settings.tmp`, and renames it over `Save/settings.json`.
- Desktop `PAL_FS_LoadFile` returns `PAL_NOTFOUND` for *any* `fopen` failure (including `EACCES`/`EIO`), `PAL_ERROR` for `ftell`/malloc failure, and `PAL_TRUNCATED` for a short read (`src/pal/desktop/pal_fs.c:120-144`). 3DS does the same: open failure → `PAL_NOTFOUND`, read short/out of memory → `PAL_TRUNCATED` (`src/pal/n3ds/pal_n3ds.c:1010-1019,1129-1133`).

Concrete sequence (reproduced with the real desktop PAL):
1. `Save/settings.json` contains valid `{"settings":{"GAMMA":0.25},"keys":{}}`.
2. `chmod 000 Save/settings.json` (or a transient I/O error/short read on the SD card).
3. Start normally (`--window` or `--menu`).

Result: `Userdef_Load` applies defaults (`GAMMA` becomes 0.8), `settings_save` overwrites `Save/settings.json` with the default 74-byte JSON. The 0.25 value is gone and no `Save/settings.bad` copy is made. If a legacy `userdef.cfg` also exists, it is loaded into memory, used to overwrite `settings.json`, and then moved, also losing the unreadable `settings.json`. This is silent irreversible loss of the player's settings from a read error, not a content mistake.

### 2. MEDIUM — JSON numbers finite as `double` but outside `float` range become `±inf`; unclamped settings get non-finite values and are dropped on save

- `src/engine/config/userdef.c:241-244` checks only `isfinite(double)`.
- `src/engine/config/userdef.c:294-295` casts that `double` to `float` unconditionally: `Console_SetFloat(v, (float)x)`.
- `src/engine/config/userdef.c:87-88` skips non-finite values in `compose()`, so the entry disappears from the next `settings.json`.

Concrete inputs:
- `{"settings":{"in_TurnSpeed":1e39}}`: `strtod` gives finite `1e39`, the cast yields `+inf`. `in_TurnSpeed` has only `CON_FLAG_ARCHIVE`, no clamp (`src/engine/engine_subsystems.c:2291`), so the cvar and `Input_SetTuning` receive `+inf`; `settings_save` at startup then omits `in_TurnSpeed` from the file, so next launch returns to default 160. (`1e999` is handled correctly because the double itself is infinite.)
- `{"settings":{"GAMMA":1e300}}`: cast gives `+inf`, and the clamp in `Console_SetFloat` turns it into `1.0` (`engine_subsystems.c:2312`), whereas `1e999` is ignored and leaves the default. Double-to-float overflow is also undefined by C (no sanitizer diagnostic on this host compiler, but `inf` is observable).

### 3. MEDIUM — If `Save` exists as a file, or cannot be created, legacy saved games become invisible to the game

- `src/engine/save/save.c:110-117`: `Save_MoveOld` refuses to move when `Userdef_MakeFolder()` fails, so old `TNPSAVE*.SAV` remain beside the folder.
- `src/engine/save/save.c:831-834,851-852,415-418`: `Save_Read`, `Save_Describe`, and `Save_Write` only look under `Save/`.

Concrete sequence: create a regular file named `Save` in the game directory, place a valid legacy `TNPSAVE1.SAV` beside it, start the game. Settings still load from the legacy `userdef.cfg` (so settings are not lost), but `loadgame 1` reports "Saved game not found" and `savegame 1` fails with I/O error. The old save bytes are still on disk but unreachable until the player removes/renames the `Save` file. Same for a read-only/card-full directory where `mkdir` fails. No files are deleted, so this is availability, not destruction, but a player experiences their saves as gone.

### 4. LOW — Over-long or unrepresentable string values are silently truncated/joined (not flagged as a mistake) for settings, and silently dropped for keys

- `src/engine/config/userdef.c:182-220`: `string()` sets `fits = 0` for over-cap (`n + 1 >= cap`), `c > 0xff`, or control `c < 0x20`, but still returns `fits` with `in->bad` left 0 and a partially filled `out`.
- `src/engine/config/userdef.c:289-293`: for `SETTINGS`, `string(...) && part == KEYS` is false, but the `else if (!in->bad && v ... IsString)` branch still calls `Console_SetString(v, text)` with the partial text.

Concrete: with a string cvar `NAME`, `{"settings":{"NAME":"<300 a's>"}}` parses as `whole=1, keys=0` with no `settings.bad`; `NAME` becomes 255 `a`s and the startup save writes that truncated value permanently. `"a\u0000b"` becomes `"ab"`; `"x\u0100y"` becomes `"xy"`. For a key value over 255 chars or containing `\u0100`, `string()` returns 0 so the binding is silently ignored while the file is still considered complete (no defaults fill). Currently no production archived string cvar exists (only `teamname`, unarchived; tests register `zz_long`), so production impact is limited to hand-edited key commands (which `Bind_Set` caps at 39 chars anyway) and future string settings.

### 5. LOW — `%g` loses float precision on save

- `src/engine/config/userdef.c:93` formats with `snprintf(number, sizeof number, "%g", (double)Console_CvarValue(v))` — 6 significant digits, while exact float round-trip needs up to 9.

Concrete: `in_ForwardSpeed 1234.567` stores `1234.56702`, saves as `"1234.57"`, and reloads as `1234.56995`; `9999.999` saves as `"10000"`; `GAMMA 0.333333343` saves as `"0.333333"`. Values set through console (any finite float in range; `in_*` are unclamped ±1e4) drift on the next launch; simple menu values such as 0.2/0.8/0.5 survive. `-0` prints `-0` and reloads as negative zero correctly.

### 6. LOW — Non-ASCII key-binding bytes do not round-trip consistently across x86 and 3DS

- `src/engine/config/userdef.c:197-199,209-212` decodes `\u00e9` to byte `0xe9` and passes it to `Bind_Set` (`userdef.c:290-291`).
- `src/engine/input/bind.c:128-129` sanitizes with `command[n] < ' '` on plain `char`. On x86 (signed `char`) `0xe9` is negative, so it becomes a space; on ARM/3DS (unsigned `char`, verified with devkitARM codegen `ldrb`/`cmp r0,#31`) it is kept.

Concrete: `{"keys":{"j":"a\u00e9b"}}` loads as `"a b"` on desktop (and the startup `settings_save` rewrites the file to `"a b"`), but as `a<0xe9>b` on 3DS. Ordinary console input is ASCII, so this needs a hand-edited file.

### 7. LOW — A malformed file is not backed up when renaming it to `settings.bad` fails; the later save overwrites it

- `src/engine/config/userdef.c:337-340` ignores the result of `PAL_FS_Rename(USERDEF_FILE, BAD)`.
- `src/engine/engine_subsystems.c:2431` immediately calls `settings_save`, which writes `TEMP` and renames it over `USERDEF_FILE` (`userdef.c:126-130`).

Concrete: `mkdir Save/settings.bad` (e.g. a stray directory) and put a malformed `settings.json` in place; `rename(settings.json, settings.bad)` fails (`EISDIR`), then `settings_save` replaces the malformed `settings.json` with defaults, so the promised `settings.bad` copy does not exist. Separately, each new bad file replaces an existing `settings.bad`, so only the most recent mistake is kept (single backup by design, but worth knowing).

### 8. LOW — Crash between writing `settings.json` and moving the legacy `userdef.cfg` leaves a resurrection trap

- `src/engine/config/userdef.c:130` writes/renames `settings.json`; only at `userdef.c:137-138` is `OLD` moved, guarded by in-memory `g_old`.
- On the next start `Userdef_Load` sees `settings.json` and never enters the legacy branch (`userdef.c:335-344`), so `g_old` is 0 and `userdef.cfg` remains in the working directory forever.

Concrete: first start after upgrading from `userdef.cfg`; power is lost after `settings.json` exists but before `PAL_FS_Rename(OLD, OLD_KEPT)` completes (or that rename fails once). Next start uses `settings.json` and leaves `userdef.cfg` beside it. If the player later deletes `settings.json`, the next start reads the stale `userdef.cfg` and resurrects the old settings instead of defaults. No active settings are lost at the moment of the crash.

## Tests that can pass without exercising the feature

- `src/engine/input/tests/settings_selftest.c:114` pre-creates `Save` (`mkdir(USERDEF_FOLDER, 0755)`) before the first boot, and never removes it. Thus the settings suite never tests folder creation by `Userdef_MakeFolder`/`Userdef_Save` on first start, nor the "Save exists as a file"/"cannot make the folder" paths. (`save_selftest` does exercise creation indirectly through `Save_Write`, and `engine_second_selftest` through `Userdef_Save` in a fresh directory, so removing the call entirely would eventually fail elsewhere; the settings suite alone would not catch it.)
- `settings_selftest.c:124,131`: the check only requires `Save/TNPSAVE1.SAV` to exist (via `remove(path)==0`), not that it contains the old byte `'1'`; and the removal of `Save/userdef.cfg` is `(void)remove(...)` with no check that the legacy file was actually *moved* rather than deleted. An implementation that deleted `userdef.cfg` and created an empty `TNPSAVE1.SAV` would pass `test_old_version`.
- `settings_selftest.c:152-175` round-trips only 10 of the ~35 archived cvars and 4 key slots (j, u, joy7, mouse2); `test_file` at lines 366-374 writes every `BIND_SLOTS` entry but reloads and checks only `PAL_KEY_Z` and `PAL_KEY_1` non-empty. A save/load bug affecting e.g. `MouseSensitivityX`, `in_*`, `CD_*`, `stereo_*`, `gpu_light`, or most key slots would pass the tests.
- No test covers an unreadable/short-read `settings.json` (finding 1), a finite-double/float-overflow number (finding 2), `Save` as a file (finding 3), over-long/unrepresentable string values (finding 4), or a failed rename to `settings.bad` (finding 7). The hostile-JSON test at `settings_selftest.c:200-206` covers duplicate keys, `1e999`, clamp, wrong type, `null`, array/nested object, bool, unknown key, `\u0065`, and `\\`, but not those cases.
- `Save_MoveOld` is only tested in `settings_selftest.test_old_version` for slots 1 and 2 (slot 2 only as "newer one stays"); slots 3..9, content preservation, and the 3DS `~` recovery during migration are untested.

## Checked and found correct

- **Hostile JSON bounds/hangs/recursion**: 300,000 random inputs under ASAN+UBSAN, plus targeted cases (trailing backslash, short `\u`, NUL mid/between/at end, BOM, CRLF, huge whitespace/strings/numbers, deep arrays/objects): no out-of-bounds read/write, crash, UB report, or endless loop. `next`/`take`/`need`/`string`/`hex4`/`number` all stay within `[text,text+size]`; trailing backslash sets `bad`; `\u` reads at most 4 chars and rejects invalid hex; NUL inside strings/numbers/syntax marks `bad` and NUL at end-of-file makes `load_json` return 0 (safe, treated as malformed).
- **Recursion and 3DS stack**: nesting is bounded at `DEPTH_MAX = 16` in `value()` (`userdef.c:276-277`); arrays also advance depth. On ARM devkitARM 15.2.0 `-O2 -fomit-frame-pointer`, `value` frame is 312 bytes and `object` 88 bytes (`userdef.su`), so the worst chain (16 object + 16 value frames) is about 6.4 KiB plus parser locals, comfortably inside the 256 KiB main-thread stack (`src/pal/n3ds/pal_n3ds_heap.c:17`, `app.rsf StackSize 0x40000`). 14 nested arrays inside `settings` hit the cap (settings object uses depth 2) and safely mark `bad`; no stack risk.
- **Numbers and encodings**: `1e999`/`-1e999`/`null` are ignored without marking the file bad (rest of file still parsed); `-0` is preserved; `+5` is accepted leniently (`01`, `.5` likewise); `true`/`false` map to 1/0 for numeric settings and are ignored for strings/keys; `strtod` runs in the C locale and is followed by `strspn`/`*stop` validation. Numbers longer than 47 chars stop scanning and then generally fail syntax (`bad`), never scan out of bounds. BOM is skipped only at offset 0; CRLF is whitespace; raw UTF-8 bytes and `\u00xx` round-trip as single bytes for string cvars (except the truncation caveat in finding 4).
- **Unknown keys / wrong types / ordering**: unknown names, non-archived vars, wrong-type values, `other` objects, and nested arrays/objects are ignored; duplicate keys use the last value; `keys` is only recognized at top level and its presence (even empty) suppresses default filling, matching PD-UD5; absent/malformed `keys` fills only free keys (`Bind_Defaults(1)`), preserving keys parsed before a mistake. The NUL-truncated keys case in the tests works as designed (j applied, w defaulted).
- **Round-trip of normal settings/bindings**: numeric archived cvars are found case-insensitively and clamped on load; bindings with `"`/control characters are normalized to space in `Bind_Set` on both set and load, quotes/backslashes are JSON-escaped, `;`/`#` survive (test-covered), key names (`Bind_Name` ↔ `Bind_Slot`, including `+`, `-`, `[`, `]`, `\`, `mouse1..3`, `joy1..16`) map back, and command length is capped at 39 bytes (`BIND_CMD_MAX 40`) well under `CON_STRING_MAX 256`. `snd_active` etc. callbacks run with all values loaded in registration order; the last input callback (`MouseSensitivityY`) sees all input vars regardless of file order.
- **Power loss / full card ordering (settings)**: `Userdef_Save` writes `Save/settings.tmp`, checks short write, flushes (fsync on desktop, fflush+fsync on 3DS), closes, renames to `settings.json`, and only if that succeeds moves legacy `userdef.cfg`. On failure it removes the temp and leaves the old file untouched. `engine_second_selftest` covers flush failure leaving old file unchanged and temp removed. On 3DS, `PAL_FS_Rename` moves an existing target to `<name>~`, restores it if the second rename fails, and `settled()` (invoked by read opens and `PAL_FS_Exists`) restores `<name>~` after a power cut before the new name exists; a leftover `~` after success is harmless. Desktop `rename(2)` is atomic (directory fsync is not done, a pre-existing PAL durability limitation, not new here).
- **Saved-game write failure / FAT `~`**: `Save_Write` writes `Save/TNPSAVE<n>.TMP`, verifies size/CRC and flush before renaming; on failure it removes the temp and does not touch the old `.SAV`. Slots are validated 1..9. On 3DS the same `~`/`settled` mechanism protects the old save from interruption between the two renames.
- **Old saved-game migration**: `Save_MoveOld` iterates slots 1..9, skips any destination that `PAL_FS_Exists` reports (including a recovered `~` file), so an existing newer/garbage/corrupt save in `Save/` is never overwritten; the legacy file is left beside the folder. The `old = path + sizeof USERDEF_FOLDER` pointer (`save.c:111`) correctly yields `"TNPSAVE<n>.SAV"` after `Save_Path` writes `"Save/TNPSAVE<n>.SAV"` (offset 5).
- **`Save_Path` arithmetic / `.TMP`**: `base = "Save/TNPSAVE0.SAV"` is 17 chars + NUL = 18 ≤ 32; digit index `sizeof base - sizeof FILE_NAME + 7 = 18 - 13 + 7 = 12` is exactly the `'0'` position; slots outside 0..9 clamp to `'0'`, and callers reject out-of-range slots before using paths. `memcpy(strchr(temp, '.'), ".TMP", 5u)` finds the dot at index 13 and overwrites `".SAV\0"` with `".TMP\0"`, producing `"Save/TNPSAVE<n>.TMP"` inside the 32-byte buffer. (`Save_Write:416 memcpy(temp, path, sizeof temp)` also copies the 14 uninitialized tail bytes of `path`, which are never read as a string because NUL is at index 17; harmless but MemorySanitizer-noisy.)
- **`PAL_FS_MakeDir`**: desktop and 3DS both return OK when `mkdir` succeeds or the path is already a directory, error for an existing regular file/NULL/missing parent; 3DS maps relative paths through `fix_path` to `sdmc:/3ds/tnp/Save`; `n3ds_files_selftest` covers create/existing/file/NULL/missing-parent on the desktop-extracted implementation. `Save` as a file logs and degrades without crashing (see finding 3 for the saved-game consequence).
- **`--script` / `--demo-follow` isolation for settings**: `Config_Load` sets `user_settings = !scripted && (window || menu)` (`src/engine/config/config.c:266-290`), and `Userdef_Load`, `Save_MoveOld`, and startup `settings_save` all sit under that gate (`engine_subsystems.c:2428-2433`); `g_userdef` is only set there, so `writeconfig` does nothing in scripted/headless runs and the settings file, legacy `userdef.cfg`, and legacy save migration are untouched. (Scripted runs that explicitly execute `savegame`/`quicksave` still write `Save/TNPSAVE*.SAV` through `Save_Write`; that is the save command itself, not settings access, but it does create `Save/`.)
- **First-start write**: with a normal window/menu start and no files, `Bind_Defaults(1)` runs and `settings_save` creates `Save/settings.json` before the first frame; test_restart verifies the file exists with the default keys and without later changes.

## Resolution (2026-12-25, added by the author of the change)

All eight findings are changed: a settings.json that cannot be read or not be put aside is never written over; numbers of 1e30 and
more are passed over; saved games that cannot be moved are found where they are; strings that do not fit are passed over; numbers
are written with as many digits as they need; signed letters; a userdef.cfg left behind is moved later. Tests: `test_folder`,
`test_unreadable`, `test_all`. The second review is `save-folder-fixes.md`.
