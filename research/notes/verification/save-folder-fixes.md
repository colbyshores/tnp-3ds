# Adversarial verification — Save folder fixes (follow-up)

Reviewed by: `litellm/deepseek-v4.1-flash`
Date: 2026-12-25
Scope: `evidence/change.diff` as applied in `src/`, read-only audit; no network or knowledge-base tools used.
Note: `research/notes/verification/save-folder.md` is absent from this scratchpad; I read the matching first-review copy under `../audit_save-folder/research/notes/verification/save-folder.md` and checked all eight findings against the current tree.
Methods: source inspection; three small harnesses under `/tmp/kilo/audit_save/`: (1) `num.c` (5,000,000 random finite floats through `put_number` and both `strtof`/`(float)strtod` paths, `-fsanitize=undefined`), (2) `fs.c` linked against the real desktop `pal_fs.c`, (3) `harness.c` linked against the real `userdef.c`, `bind.c` and desktop `pal_fs.c` (minimal console stubs), built and run under `-fsanitize=address,undefined`.

## The eight original findings

### 1. Read errors on `settings.json` / `g_handsOff` — CURED at startup, residual bug at save time (see F1)

- `src/engine/config/userdef.c:346-361` resets `g_handsOff` on every `Userdef_Load`, and sets it when `PAL_FS_LoadFile(USERDEF_FILE)` fails while `PAL_FS_Exists(USERDEF_FILE)` is true. `Userdef_Save` refuses to write while set (`userdef.c:123-126`).
- Verified with the real desktop PAL: with `Save/settings.json` mode 000 before start, `Userdef_Load` logs “cannot be read; this run leaves it alone”, `Userdef_Save()` returns 0, and the 0.25 value remains byte-for-byte in the file. This cures original finding 1 for startup.
- “Too long”: leaving `g_handsOff` set for the rest of the run is what the log/PD-UD5 say (“this run leaves it alone”); repairing the file mid-run does not unlock a save until restart. I do not count that as a bug.
- “Not long enough”: see **F1** below. `Userdef_Save`'s own comparison read (`userdef.c:135-136`) treats any read failure as “content differs” and then renames the temp file over the unreadable file.

### 2. Float overflow — CURED (residual parser edge in F3)

- `src/engine/config/userdef.c:256` now requires `fabs(*v) < 1e30`; every accepted double is therefore inside binary32 range before `Console_SetFloat(v, (float)x)` at `userdef.c:308-309`. A finite-double overflow such as `1e39` or `1e300` is now ignored without setting `in->bad`, so the rest of the file still parses. `1e999` remains ignored; `true`/`false` map to 1/0 and `null` to ignored/not bad. Duplicate keys keep the last value (the `1e999` duplicate leaves the earlier `0.5`).
- Valid-JSON numbers longer than 47 characters are still rejected as a file error; see **F3**.

### 3. Saved games when the folder cannot be made / `find()` — CURED for the stated case (residual in F4)

- `src/engine/save/save.c:106-111` falls back to the no-folder path only when `Save/TNPSAVE<n>.SAV` is absent and the root path exists. If the new file is there but unreadable (mode 000), `PAL_FS_Exists` uses `stat` and still returns true, so `Save_Read` returns `SAVE_IO`/`SAVE_NOT_FOUND` from the new path rather than reading the old file. Correct.
- On 3DS, `PAL_FS_Exists` calls `settled()` (`src/pal/n3ds/pal_n3ds.c:976-988,1179-1185`), which restores `<name>~` to `<name>` (or, if the card is read-only, `PAL_FS_OpenMode` reopens the `~` name at `pal_n3ds.c:1010-1014`). A `~` left by an interrupted rename is therefore resolved through the folder path, not silently bypassed to the legacy file. Correct.
- `Save_Write` (`save.c:426`) calls `Userdef_MakeFolder()` before opening the temp file. If `Save` is a regular file, the write fails with `SAVE_IO`, the temp/old files are untouched, and `find()` still reads the legacy root save (the new `test_folder` path). If the folder can be made while a legacy file remains beside it, the new save is written in the folder and the legacy file is left alone; the new file shadows it. Correct.
- `Save_MoveOld` (`save.c:113-125`) only moves when the destination does not exist; it does not overwrite a newer/garbage folder save. Correct.
- `memmove` overlap check: `out` is 32 bytes; source is `out+5`, destination `out`, length `32-5=27`; source range `[5,32)`, destination `[0,27)`, both inside the array and `memmove` handles the overlap. Only bytes after the NUL are copied, so the result is the intended `"TNPSAVE<n>.SAV"`. (It does copy already-uninitialised tail bytes 18..31 into tail bytes of the destination; harmless and not read as a string, but MSan-noisy.) `Save_Path` digit index is 12, exactly the `'0'` in `"Save/TNPSAVE0.SAV"`; temp `.TMP` replacement stays within 32 bytes.
- Stale-fallback edge remains; see **F4**.

### 4. Strings that do not fit — CURED

- `src/engine/config/userdef.c:195-233` still fills `out` but returns `fits = 0` on over-cap/control/`>0xff`; both consumers require `fits`: `userdef.c:304-307` (`if (fits && ...)`). The partial text is never passed to `Bind_Set` or `Console_SetString`.
- Verified in the harness: a 300-byte `"NAME"` value leaves `NAME` at its default (`Default`, length 7) and does **not** mark the file bad. Overlong keys/values and `\u0000`/`\u0100` are skipped without truncation; the file remains complete (keys defaults fill only free slots). Correct.
- No new test covers an over-long string on load (`test_file` tests an over-long file on save, not load).

### 5. Number round trip (`put_number`) — CURED

- `src/engine/config/userdef.c:78-85` tries 6..9 significant digits until `strtof(s, NULL) == v`. Harness over 5,000,000 random finite floats: zero bitwise mismatches on the `strtof` check and zero on the reader's `strtod`+cast path; also checked `-0`, `FLT_MAX`, `FLT_TRUE_MIN`, `1/3`, `9999.999`. `digits <= 9` is sufficient for binary32, and the 32-byte buffer is ample.
- Locale: `strtof`/strtod/`snprintf` all run in the C locale because nothing in `src/` calls `setlocale` (grep found none; SDL initialisation in `pal_desktop.c` does not call it either). If an embedding process changed `LC_NUMERIC` itself, writer and reader would both use the changed locale, emitting a non-JSON decimal comma and making `strspn` reject it on read; not reachable from the current program startup. Not counted as a finding.
- `test_all` would fail without this fix (see tests below).

### 6. Signed `char` in `bind.c` — CURED

- `src/engine/input/bind.c:129` now tests `(unsigned char)command[n] < ' '`, so bytes `>= 0x80` are kept on both signed-char x86 and unsigned-char 3DS instead of becoming spaces; `\u00e9` round-trips as byte `0xe9` and re-serialises as `\u00e9`. No other signed-char comparison in the new parser is unsafe (`string()`/`put_string()` use `unsigned char`; `hex4` rejects negative/unknown chars).
- No new test uses a binding byte `>= 0x80`; `test_all`'s commands are ASCII, so it would still pass with this fix reverted.

### 7. Failed put-aside — CURED on desktop (3DS directory edge in F5)

- `src/engine/config/userdef.c:352-355` sets `g_handsOff = PAL_FS_Rename(USERDEF_FILE, BAD) != PAL_OK`, so a failed rename blocks every save in that run. With `Save/settings.bad` as a directory, the harness/test path leaves the malformed `settings.json` untouched and `Userdef_Save()` returns 0; verified `test_unreadable` would fail without this guard.
- On 3DS, `PAL_FS_Rename` first moves an existing `dst` to `dst~` (`src/pal/n3ds/pal_n3ds.c:1166-1177`); if `settings.bad` is a directory, the directory is what gets moved aside, the rename returns `PAL_OK`, and `g_handsOff` stays 0. The bad settings are still preserved as `Save/settings.bad`; the unrelated directory is relocated. See **F5** (low).

### 8. `userdef.cfg` left behind / `g_old` — CURED for the resurrection trap; new over-broad move in F2

- `src/engine/config/userdef.c:347` sets `g_old = PAL_FS_Exists(OLD)` on every load, and `userdef.c:149-150` moves it after a successful save (including the “settings.json already identical” success path). Thus a crash between writing `settings.json` and moving `userdef.cfg` leaves a root `userdef.cfg` that is moved on the next successful save, even with `settings.json` present; `test_old_version`'s second boot covers this (`settings_selftest.c:128-131`). The old resurrection trap is closed.
- `g_old` is keyed only on existence, not on whether `OLD` was read or is ours; see **F2**.

## New / residual findings

### F1 — MEDIUM — A read error at save time still overwrites the unreadable `settings.json`

- File: `src/engine/config/userdef.c:135-145` (`Userdef_Save` comparison read), with `userdef.c:123-126` only guarding startup read errors.
- Concrete sequence (reproduced in the sanitizer harness): start with readable `Save/settings.json` containing `{"settings":{"GAMMA":0.25},"keys":{}}`; `Userdef_Load` succeeds and `g_handsOff` is 0. Now `chmod 000 Save/settings.json` (or the SD card returns a read error / short read). Change `GAMMA` to 0.5 and call `Userdef_Save()` (menu close, `writeconfig`, or shutdown).
- Result: `PAL_FS_LoadFile(USERDEF_FILE)` fails, `ok` becomes 0, `PAL_FS_OpenMode(TEMP)` succeeds, and `PAL_FS_Rename(TEMP, USERDEF_FILE)` succeeds (POSIX rename needs directory permission, not read permission on the target). `Userdef_Save()` returns 1 and replaces the unreadable file with defaults/current values; the original 0.25 is gone. This contradicts PD-UD5 “A file that is there but cannot be read … is not written over in that run.”
- Also related: a dangling symlink named `Save/settings.json` is reported absent by `PAL_FS_Exists` (`stat` follows links), so `g_handsOff` is not set and the save replaces the symlink. Same root cause: read/stat failure is conflated with absence. (LOW sub-case.)
- Fix direction: in `Userdef_Save`, if the comparison `PAL_FS_LoadFile` fails while `PAL_FS_Exists(USERDEF_FILE)` is true, set/refuse as `g_handsOff` rather than treating it as “different content”.

### F2 — MEDIUM — `g_old` moves or overwrites anything named `userdef.cfg`, even when it was never read or is not ours

- File: `src/engine/config/userdef.c:347` (`g_old = PAL_FS_Exists(OLD)`) and `userdef.c:149-150` (`PAL_FS_Rename(OLD, OLD_KEPT)`); `OLD_KEPT` is `Save/userdef.cfg`.
- Concrete sequences (all reproduced in the harness against real `userdef.c`/desktop `pal_fs.c`, with a valid `Save/settings.json` present so `userdef.cfg` was never read):
  1. `userdef.cfg` is a directory containing `inside`: the first `Userdef_Save()` returns 1 and moves the entire directory to `Save/userdef.cfg` (the contained file moves too; `userdef.cfg` disappears from the working directory).
  2. `Save/userdef.cfg` exists holding the previously kept old-version settings (`OLD-KEPT`), and a different `userdef.cfg` is present at the root (`UNRELATED`). `Userdef_Load()` ignores the root file because `settings.json` wins, but `Userdef_Save()` returns 1 and desktop `rename()` replaces `Save/userdef.cfg` with `UNRELATED`. The kept old settings are silently destroyed.
  3. `userdef.cfg` is unreadable (mode 000): desktop `PAL_FS_Rename` fails at its `open(from, O_RDONLY)` (`pal_fs.c:172-174`), so it stays at the root and `g_old` remains set, retrying every save; on 3DS `PAL_FS_Rename` only checks existence and moves it into `Save/userdef.cfg` without it ever being read. In both cases the unreadable old settings are never applied and defaults are saved into `settings.json` (raw bytes are not deleted, but active settings are effectively lost and, on desktop, the stale root file keeps being treated as legacy).
- Fix direction: only set `g_old` when `OLD` was actually loaded or verified as a regular complete legacy file (and do not replace an existing `OLD_KEPT` without a deliberate policy).

### F3 — LOW — A valid JSON file with a number longer than 47 characters is treated as malformed and its remaining keys are lost

- File: `src/engine/config/userdef.c:239-247` (48-byte scan buffer stops mid-number), `userdef.c:268-275` (parser then fails syntax), `userdef.c:350-355` (renamed to `settings.bad`).
- Concrete input (harness case A): `{"settings":{"GAMMA":0.8000000000000000000000000000000000000000000000000},"keys":{"j":"x"}}` (a valid JSON number of 57 characters). The scanner consumes only the first 47 characters, leaves the remaining digits, and `object()` fails at the unexpected trailing characters. Result: `load_json` returns 0, `settings.json` is renamed to `settings.bad`, `GAMMA` takes the prefix value but `"j":"x"` after the number is never applied (j ends empty), and the startup save rewrites a new defaults-without-j `settings.json`. The bad file is retained as a backup, so this is recovery-able, but a legal hand-edited number turns into a spurious “mistake” and loses settings/keys after it.

### F4 — LOW — `find()` falls back to the legacy save on stat failure and resurrects a stale legacy save after the new one is removed

- File: `src/engine/save/save.c:106-111`. The condition is `!PAL_FS_Exists(new) && PAL_FS_Exists(old)`; it does not distinguish “new is absent” from “new cannot be stat’ed” and does not check whether the `Save` folder exists.
- Concrete sequences:
  1. `Save/` exists and contains `TNPSAVE2.SAV`; a legacy root `TNPSAVE2.SAV` also exists (exactly the `test_old_version` slot-2 setup). Delete the folder save (or have it removed by an external cleanup). `Save_Describe(2)`/`Save_Read(2)` silently returns the stale root save instead of “not found”.
  2. `Save/` exists with `TNPSAVE1.SAV` inside but the directory itself is mode 000 (or the new path is a dangling symlink): `stat("Save/TNPSAVE1.SAV")` fails, `PAL_FS_Exists(new)` is false, and `find()` reads the old root save even though a new save is present and unreadable. A read error is reported as a stale success rather than `SAVE_IO`.
- Direct unreadable-file mode 000 is handled correctly (stat succeeds → no fallback); this is the parent-directory/stat-failure edge. If fallback is intended only for “folder cannot be made”, condition it on `!PAL_FS_Exists(USERDEF_FOLDER)`/directory absence rather than only on the file's `stat`.

### F5 — LOW — On 3DS, a directory named `Save/settings.bad` makes the failed put-aside succeed by relocating the directory

- File: `src/pal/n3ds/pal_n3ds.c:1156-1177` (`PAL_FS_Rename` moves an existing `dst` to `dst~`), `src/engine/config/userdef.c:352-355`.
- Concrete sequence: create `Save/settings.bad` as a directory and put malformed `settings.json` in place; on 3DS `PAL_FS_Rename("Save/settings.json","Save/settings.bad")` moves the `settings.bad` directory to `settings.bad~`, moves the malformed file into `settings.bad`, ignores the failed `remove(BAD~)` for the directory, and returns `PAL_OK`. `g_handsOff` therefore stays 0 and the malformed settings are preserved as `settings.bad` (so settings bytes are not lost), but the unrelated directory is moved/attempted to be removed and the desktop `test_unreadable` expectation (`Userdef_Save() == 0`) would not hold on the 3DS backend. The `~` recovery itself is correct for saves/settings; this is the failure-detection difference.

## New tests — would each fail without its fix?

- **`test_old_version` (`settings_selftest.c:105-138`)**: yes, for the migration fixes. Without `Save_MoveOld`, lines 119/124 fail (root `TNPSAVE1.SAV` still there / folder copy missing); without the post-save move of `userdef.cfg`, line 119 fails; without setting `g_old` from `Exists(OLD)` on every load, the second boot at lines 128-130 leaves the crash-left root file and fails; without the startup `settings_save` at `engine_subsystems.c:2431`, line 118 fails before `quit()`. It checks the old save byte `'1'` in the moved file, but only checks existence (not content) of `Save/userdef.cfg`.
- **`test_folder` (`settings_selftest.c:141-164`)**: yes, for first-start folder/settings creation (line 149) and for `find()` fallback with `Save` as a regular file (line 161, `Save_Describe(3)`). It does **not** exercise `Save_Write`'s own `Userdef_MakeFolder` because the folder is created at boot before `savegame 3`; `save_selftest` does cover headless `Save_Write` creating `Save/`. It does not test a failed `Save_Write` with `Save` as a file.
- **`test_unreadable` (`settings_selftest.c:167-196`)**: yes for the chmod branch on a non-root user (lines 177/181 fail without `g_handsOff`: startup save overwrites the mode-000 file and returns 1; second boot then loses 0.25). The chmod branch is skipped when run as root (explicit comment). The `settings.bad`-directory branch (lines 185-192) fails without routing the failed rename into `g_handsOff` (startup save overwrites the malformed file and `Userdef_Save()` returns 1). Neither branch covers F1 (runtime read failure), overlong strings, or the 3DS directory case F5.
- **`test_all` (`settings_selftest.c:199-232`)**: yes without `put_number` (line 227 exact float equality fails for `1/3`, `1/6`, `1/7`, `1/9`), and it exercises full key/value round-trip. It does **not** fail if the signed-char cast in `bind.c` is reverted (all commands are ASCII); it does **not** fail if the finite-double overflow guard is reverted (`test_restart` line 300 only uses `1e999`, which old code already ignored as infinite double; there is no `1e39`/`1e300` input anywhere); it does **not** fail if the over-long-string `fits` gating is reverted (no overlong string load input); it does not cover F1-F5.

## Checked and found correct (summary)

- **Startup read errors**: unreadable file (including a directory named `settings.json`, which desktop `PAL_FS_LoadFile` rejects) sets `g_handsOff`; no startup overwrite; `g_handsOff` resets per `Userdef_Load`; setting it for the whole run matches the stated policy.
- **Parser safety/round-trip**: `next`/`take`/`need`/`string`/`hex4`/`number` keep pointers in `[text,text+size]`; depth capped at 16; overlong/unrepresentable strings are skipped fully; raw/escaped bytes round-trip; duplicate keys last-wins; unknown/wrong-type/non-archived names ignored; BOM/CRLF/trailing whitespace/NUL handling as intended; `1e999` ignored without bad; `true`/`false`/`null` handled.
- **Save round-trip**: `put_number` 9-digit bound verified on 5M random floats; no locale change in program startup.
- **Files/saves**: `Save_Path` index and 32-byte bounds; `.TMP` replacement; `Save_Write` creates folder and on any write/flush/rename failure removes temp and leaves the previous save; `Save_MoveOld` preserves newer destinations; `find()` direct-unreadable and 3DS `~` behavior; `memmove` overlap safe; `Save_Write` with legacy file beside folder does not destroy it; `Save_Read`/`Save_Describe` slot bounds.
- **Settings write ordering**: temp write, length check, flush/fsync, close, rename, temp removal on failure; `--script`/`--demo-follow` gate still protects all three startup settings steps (`engine_subsystems.c:2428-2432`); `save_selftest` runs headless and still gets its folder through `Save_Write`.
- **Sanitizers**: the userdef/PAL harness (startup unreadable, runtime unreadable, overlong string, long number, `g_old` directory/overwrite) ran clean under ASan+UBSan; `num.c` ran clean under UBSan.

## Resolution (2026-12-25, added by the author of the change; not reviewed again, tested only)

| | |
|---|---|
| F1 | Fixed: when the file is there and cannot be read while saving, it stays. Tested. |
| F2 | Fixed: a userdef.cfg is only moved when it was read as the settings, or when it ends with our mark and none is kept yet. Tested with one of another program. |
| F3 | Fixed: a number of more than 47 characters is passed over, the rest of the file counts. Tested, also 1e39 and a letter above 127. |
| F4 | Fixed: files beside the folder are only looked for when they could not be moved at the start. |
| F5 | Left: nothing is lost, a folder named settings.bad gets another name. |
