# Menu / console wiring — second adversarial verification

| | |
|---|---|
| Date | 2026-12-05 |
| Verifier model | `litellm/deepseek-v4.1-flash` (high) |
| Scope | Options screen and menu pending-command seam; engine START/QUIT routing; console `exec` loader; engine reader seam; tests and comment accuracy |
| Authority | `research/notes/analysis/menu-ui.md` §2.5, §4.2; `research/notes/analysis/console-config.md` §6.1, §6.2, §7.1, §7.4 |
| Files read | `src/engine/menu/{menu.c,menu.h,tests/menu_selftest.c}`, `src/engine/console/{console.c,console.h,tests/console_selftest.c,tests/Makefile.ui}`, `src/engine/engine_frame.{c,h}`, `src/engine/engine_subsystems.c`, `src/pal/desktop/pal_fs.c`, `src/engine/Makefile`, cited authority sections |
| Output | this file only |

**Verdict: PASS WITH FINDINGS.** The audited slice does what it claims: Options is the
retail three-item order plus the lane's Back, the parked submenus invent no command, the
menu exposes exactly `"RULE_SKILL n"` and `"QUIT"`, and the engine routes both through
`Console_StuffCmd(..., 0)`. The `exec` loader matches the §7.4 comment rule and all
builds/tests are green. No blocking defect. Two Medium parity gaps (config search path;
silent whole-file truncation above 4095 bytes), four Low items, and three informational
notes follow.

## Findings

| ID | Sev | Finding | Evidence | Authority / impact |
|---|---|---|---|---|
| MC2-1 | **Medium** | `exec` resolves only literal filesystem paths. The engine reader calls raw `PAL_FS_Open`, which is POSIX `open()` with no search path, VPK, pak-dir, or `-game` resolution. Retail `exec`/`tnp.cfg` goes through `PushScript` → `DISK_AllocLoad` and the mount chain. Runtime: from the repo root `+exec tnp.cfg` prints `Unable to EXEC` although `TC/TNP.CFG` exists; `+exec TC/TNP.CFG` loads it. | `src/engine/engine_subsystems.c:902`; `src/pal/desktop/pal_fs.c:27-60` (raw `open`, comment says VPK logic is absent from PAL); run below. | §6.7. Canonical retail config names and configs inside packs are unreachable unless the caller supplies the on-disk path. Downgrade to Low only if the config lane explicitly owns search-path integration later. |
| MC2-2 | **Medium** | The whole-script buffer is 4096 bytes and larger files are truncated **silently**. The reader reads at most `cap-1` and no diagnostic is emitted for unread bytes. Runtime: a 5301-byte config whose `echo tail_after_4096` sits at offset 5280 produced no output and no error. | `src/engine/console/console.c:699-708`; `src/engine/console/console.h:124-130`; run below. | Retail loads the whole file (§6.7). A config over 4 KiB loses trailing commands without notice. The cap itself is a disclosed bounded policy; the silence is not. |
| MC2-3 | Low | Recursive `exec` past the 32-level cap is non-fatal: it prints the retail `PushScript:  ScriptStackIndex >= SCRIPTSTACKSIZE` string and returns, leaving the outer levels running. Retail `PushScript` is fatal. | `src/engine/console/console.c:686-689`; note §7.1 (line 553, `fatal`). | A runaway script continues instead of terminating. Safer than retail, but a divergence; the header does not say the guard is non-fatal. |
| MC2-4 | Low | `engine_exec_reader` performs one `PAL_FS_Read(cap-1)` and accepts a short read as a complete file. It ignores the `size` it obtained from `PAL_FS_Open`, never warns on `size >= cap`, and embedded NUL bytes truncate the parsed text at `exec_run_buffer`'s `*line != '\0'` loop. No descriptor leak: every successful open is closed. | `src/engine/engine_subsystems.c:892-910`; `src/engine/console/console.c:641-648`. | Ordinary local files are read fully in one call, so this is latent, not observed. It becomes visible on short/partial reads and binary-ish configs. |
| MC2-5 | Low | Comment accuracy: `console.h:23-25` still says `no "exec"/config-file loader` in the OPEN block, contradicted by `Console_Exec`; `console.h:113-116` says the loader hands lines to `Console_StuffCmd` "so `;`/`wait` semantics stay consistent", but in an exec script `;` is a **comment** and never reaches the separator logic; `console.c:638-640` says StuffCmd "owns the ';'/'wait' handling for the surviving text", while every unquoted `;` has already been stripped. The immediately following paragraph states the correct rule. | lines cited. | Misleading to the next reader; the code is correct. |
| MC2-6 | Low | No automated test covers the engine's menu → console wiring (`MENU_ACT_START` / `MENU_ACT_QUIT` → `Menu_PendingCommand` → `Console_StuffCmd(cmd, 0)`), `g_menu_skill`, or the empty-command fallback. Menu tests assert the pending strings; console tests assert the loader; the composition is code-read only. `+quit` verifies the command target, not the menu path. | `src/engine/engine_frame.c:149-164`; `src/engine/menu/tests/menu_selftest.c:46-100`; `src/engine/console/tests/console_selftest.c:236-322`; no engine-frame test exists. | A future change to either side can break START/QUIT without a red test. |
| MC2-7 | Low | START has no empty-command fallback, unlike QUIT. If `MENU_ACT_START` ever arrives with `Menu_PendingCommand() == ""`, the engine logs success and sets `g_menu_skill` but never sets `RULE_SKILL`. Current `Menu_Activate` always formats the command, so this is unreachable today. | `src/engine/engine_frame.c:152-162`; `src/engine/menu/menu.c:144-148`. | Latent coupling; asymmetric with the QUIT fallback. |
| MC2-8 | Info | The console selftests use a canned in-memory reader, so the real `PAL_FS_Open`/`PAL_FS_Read` path is not in the suite. The only real-file coverage is the manual `+exec` runs in this audit. No test drives a >cap file, an embedded NUL, a short read, or an open error other than `exec_fail`. | `src/engine/console/tests/console_selftest.c:45-62, 236-322`. | Coverage gap for exactly the reader behavior the engine adds. |
| MC2-9 | Info | `make -C src/engine boundary` passes, but only because the worktree `Makefile` allowlist now includes `strchr` (the new call at `console.c:647`). `strchr` is standard C, so the allowlist widening is defensible; note that the gate was satisfied by editing the allowlist, not by removing the symbol. | `src/engine/Makefile:66-67`; `src/engine/console/console.c:647`. | Transparency only; no behavior issue. |
| MC2-10 | Info | The main menu is a four-item subset (`Single Player`, `Multiplayer`, `Options`, `Quit`); retail has seven items and puts Options at index 4. The header discloses the subset but not the index shift or the omitted Save/Load/Credits rows. Options itself is correct: Controls, Audio, Video in retail order, plus Back. | `src/engine/menu/menu.c:17-22`; `src/engine/menu/menu.h:5-15`; menu-ui.md §2.5. | Port scope choice, not a fabricated item. |

## Verified (exact results)

| Command / check | Result |
|---|---|
| `make -C src/engine` | exit 0, `Nothing to be done for 'all'.`; binary contains `Console_Exec`, `engine_exec_reader`, `Menu_PendingCommand`; object newer than source. |
| `make -C src/engine boundary` | exit 0, `engine-object undefined symbols:` / `PAL boundary OK`. |
| `make -C src/engine/menu/tests test` | exit 0, `29 checks, 0 failures`. |
| `make -C src/engine/console/tests test` | exit 0, `62 checks, 0 failures` (includes all exec-loader checks). |
| `make -C src/engine/console/tests -f Makefile.ui test` | exit 0, `23 checks, 0 failures`. |
| Engine `--frames 1 '+exec /tmp/kilo/test.cfg'` | exit 0; `INFO: fromexec`, `INFO: two`, `INFO: frame 1 ... faces 0/5266 spans 0 munge 0`. |
| Engine `--frames 0 '+RULE_SKILL 2' '+RULE_SKILL'` | exit 0; `INFO: RULE_SKILL = 2 [0.00, 3.00]`. |
| Engine `--frames 2 '+quit'` | exit 0; zero `frame` lines, confirming `quit` → `Engine_RequestQuit`. |
| Engine `--frames 0 '+exec /tmp/kilo/no_such_file.cfg'` | exit 0; `INFO: Unable to EXEC /tmp/kilo/no_such_file.cfg`. |
| Engine `--frames 0 '+exec /tmp/kilo/exec_edge.cfg'` | exit 0; `a;b`, `x#y`, `plain`, `semi;colon;inside`; quoted `;`/`#` survive, trailing comments stripped. |
| Engine `--frames 0 '+exec /tmp/kilo/exec_nested.cfg'` | exit 0; `start`, nested `a;b`/`x#y`/`plain`/`semi;colon;inside`, then `after` — real-file nesting returns correctly. |
| Engine `--frames 0 '+exec /tmp/kilo/exec_big.cfg'` (5301 B) | exit 0; `tail_after_4096` at offset 5280 never printed, no diagnostic — confirms MC2-2. |
| Engine `--frames 0 '+exec tnp.cfg'` / `'+exec TC/TNP.CFG'` | first prints `Unable to EXEC`; second loads and reports `Unknown command:  bind` (bind is out of this slice) — confirms MC2-1 and CRLF line handling. |
| `cc -std=c11 -Wall -Wextra ... -c menu.c / console.c` | exit 0 for both, no warnings. |

### A. Options screen — PASS

- Items are `Controls`, `Audio`, `Video`, `Back` (`menu.c:31-40`); the first three match
  menu-ui.md §2.5 order exactly. Tests assert the names, order, and title
  (`menu_selftest.c:82-90`).
- Navigation wraps via modulo with negative correction (`menu.c:113-121`); same code path
  as the other screens.
- Activating Controls/Audio/Video is a no-op and leaves the screen open; it sets no
  action and no pending command (`menu.c:155-159`; test `parked submenu invents no
  command`).
- Back from Options returns to Main with selection on the Options item (`menu.c:155-160`;
  test `options back returns to the Options item`); Back from Main closes the menu.
- Parked submenus are disclosed in `menu.h:12-22` and the code invents no command, so
  nothing is fabricated.

### B. Pending command / engine routing — PASS (code-read + units; not end-to-end)

- Quit records exactly `"QUIT"` (`menu.c:135-137`); skill records exactly
  `"RULE_SKILL %d"` (`menu.c:144-148`). Both are cleared by `Menu_Init` and `Menu_Open`
  (`menu.c:59,77`).
- `phase_input` reads `Menu_PendingCommand()` and calls `Console_StuffCmd(cmd, 0)` for
  both actions (`engine_frame.c:149-163`). `from_user` is 0, matching the retail
  `CON_StuffCmd(item+0x80, 0)` seam (menu-ui.md §4.2).
- `g_menu_skill` is initialized to `-1`, set only on START, and exposed via
  `Engine_MenuSkill()` (`engine_frame.c:55,153,469`). It is not reset when the menu is
  reopened; it behaves as "last selected skill", which is consistent with the header's
  "-1 before a selection" for the first selection only.
- No double quit: the QUIT branch stuffs `"QUIT"`; `Engine_RequestQuit()` runs only in
  the `cmd[0] == '\0'` fallback (`engine_frame.c:160-162`). `+quit` reaches the same
  handler and stops the loop.
- `RULE_SKILL` is registered as a clamped cvar `[0,3]` (`engine_subsystems.c:956-959`);
  `+RULE_SKILL 2` then query returns `2 [0.00, 3.00]`. The menu→cvar composition is
  static but direct: `Console_StuffCmd("RULE_SKILL 2", 0)` → `Console_Execute` → cvar write.
- The world tick is gated by `Menu_IsOpen()` (`engine_frame.c:195-199`); START closes the
  menu, so the same frame's later `phase_server_update` ticks. The comment's "un-gates
  the world tick" is true, though any menu close also un-gates it.

### C. Exec loader — PASS on the §7.4 rules

- Comment rule: `;` and `#` outside double quotes strip to end of line **before**
  `Console_StuffCmd`; quoted `;` survives and is not a separator. Unit tests:
  `exec strips # and ; comments`, `exec treats ';' as a comment, not a StuffCmd
  separator`, `quoted ';' survives exec` (`console_selftest.c:267-295`). The real-file
  edge run confirms `#` inside quotes and a quoted `;` as well.
- One command per line: newline split, trim of spaces/tabs/`\r`, skip empty. CRLF files
  work (`TC/TNP.CFG` loaded; each `bind` line reached the console as an unknown command
  rather than failing the loader).
- Bare `wait` line is a no-op and later lines still run (unit test `a bare wait line in
  exec is a no-op`). This matches the note's one-command-per-line model, but see
  "Not verified" for the unresolved script-level `wait` question.
- Overlong line: 600-char line prints `string too LONG!` and is skipped; the following
  `echo ok` runs (unit test). This is per-line, not whole-file.
- Depth cap: 32 reciprocal `exec loop.cfg` levels stop at the cap with the retail
  `SCRIPTSTACKSIZE` string, and a fresh top-level exec succeeds afterward (`recursive
  exec is bounded...`, `exec unwinds...`). Non-fatal behavior is MC2-3.
- Missing reader and read failure both print `Unable to EXEC <name>` and return; `exec`
  with no argument prints the retail usage line.
- No file I/O in the console lane: `console.c` uses no `fopen`; the only file path is the
  injected reader.

### D. Engine reader — PASS for open/read/close discipline

- `PAL_FS_Open` → one `PAL_FS_Read(cap-1)` → `PAL_FS_Close` on every success; `-1` on a
  failed open or a bad argument; NUL written at `n` (`engine_subsystems.c:892-910`).
- `Console_Exec` also force-terminates `buf[CON_EXEC_BUF_MAX-1]` and brackets execution
  with `g_exec_depth++/--` (`console.c:699-710`).
- Registration/clear: `exec` command and reader installed in `CON_Init`
  (`engine_subsystems.c:943-944`), reader cleared in `CON_Shutdown` (`:973`), so the
  console cannot call into a torn-down engine.
- No descriptor leak observed on the missing-file and successful runs.

### E. Tests — not tautological

- Menu tests compare exact strings (`"QUIT"`, `"RULE_SKILL 2"`, item names/order,
  titles), exact selections, and the no-command invariant for parked rows
  (`menu_selftest.c:46-100`).
- Console tests assert exact captured output for comments, quoted `;`, nesting, overlong
  lines, and missing files; they exercise production `../console.c`, not a copy. The
  recursion test is bounded because the guard increments depth and the unwind test would
  fail if depth leaked to 32.

## Not verified / limitations

- **End-to-end menu START/QUIT.** No engine-level test injects menu actions; the binary
  has no key-script/input-injection option. The pending strings and the console targets
  are each tested, but the composition (`Menu_TakeAction` → `Menu_PendingCommand` →
  `StuffCmd`) is code-read only (MC2-6).
- **`g_menu_skill` lifetime across reopen/`Menu_Init`.** Only the first-selection path is
  specified; no test covers stale-skill state after a second menu open.
- **Script-level `wait` barrier.** §7.4 establishes `;` comment semantics for `exec` and
  §2.4 defines `wait` inside one `CON_StuffCmd` string. The cited sections do not say
  whether a `wait` line pauses the rest of an exec script; the port queues an empty
  remainder and continues. Do not treat this as retail-confirmed.
- **Real read edge cases.** Short/partial reads, files exactly at `cap`, embedded NULs,
  and permission errors are not unit-tested and were not forced in the manual runs
  (MC2-2, MC2-4, MC2-8).
- **Search path / VPK config resolution.** Only literal on-disk paths were exercised
  (MC2-1); `tnp.cfg` is not inside the supplied VPK, so pack-relative exec was not
  demonstrated either way.
- **ASan/UBSan** were not run for this slice.
- **`bind` and the rest of `TC/TNP.CFG`** are outside this lane; the 100+ `Unknown
  command:  bind` lines are expected and do not indicate a loader failure.

## Overstated / inaccurate claims

- `console.h:113-116`: "hands each command line to `Console_StuffCmd`, so `;`/`wait`
  semantics stay consistent with the rest of the console." The next paragraph corrects
  it: an exec `;` is a comment and never reaches separator handling. The sentence should
  say only that the loader uses the console's line-execution path for the surviving text.
- `console.h:23-25`: the OPEN block still lists `no "exec"/config-file loader`; the lane
  now has one. Stale.
- `menu_selftest.c:89-90`: the check label "options items match the retail order" covers
  four items including the non-retail `Back`. The first three match retail; the label
  should say "retail order plus Back".
- `engine_frame.h:24-27` / `engine_frame.c:195-199`: "START ... un-gates the world tick"
  is true but not START-specific; any menu close (Back from Main, `menu` command) also
  un-gates. No behavioral claim is wrong, only the causal phrasing.
- No overstated `V`-style naming or authority claims were found in the audited code.

## Out-of-lane working-tree changes

At audit start, `git status --short` / `git diff --stat` showed 15 modified paths, 507
insertions and 33 deletions. The audio lane was active concurrently: by the end of the
audit the tree also showed `src/engine/audio/audio.h`,
`research/notes/verification/audio-cap-refresh.md` modified and
`research/notes/verification/audio-sndpow.md` untracked (17 tracked modified paths, 519
insertions and 39 deletions). In-lane for this audit: `console/console.c`,
`console/console.h`, `console/tests/console_selftest.c`, `menu/menu.c`, `menu/menu.h`,
`menu/tests/menu_selftest.c`, `engine_frame.c`, `engine_subsystems.c`, and the
`Makefile` boundary allowlist (`strchr`). Out-of-lane and unrelated to menu/console:

- `src/engine/audio/audio.h`, `src/engine/audio/engine_audio.c`,
  `src/engine/audio/engine_audio.h`, `src/engine/audio/tests/engine_audio_realtest.c`,
  `research/notes/verification/audio-cap-refresh.md`, and the untracked
  `research/notes/verification/audio-sndpow.md` (concurrent audio `snd_pow` work);
- `src/engine/pcode/tests/values_selftest-asan`,
  `src/engine/scene/tests/scene_anim_realtest-asan`,
  `src/engine/scene/tests/scene_entity_realtest-asan` (tracked ASan build artifacts);
- `src/engine/engine_subsystems.c` mixes the audio `snd_pow` cvar additions with the
  exec/menu wiring, so its diff is not cleanly attributable to this slice.

No commit, vault, Ghidra, or other file write was performed. This report is the only
file created or modified.

## Exec search/truncation fixes

Re-verification date: 2026-12-05. Scope: only `exec_read_disk_exact`,
`exec_read_disk`, and `engine_exec_reader` in `src/engine/engine_subsystems.c` were
re-read, plus the console `CON_STRING_MAX` definition and resource API signatures needed
for the bounds checks.

### Status

| Finding | Status | Basis |
|---|---|---|
| MC2-1 (Medium, config search path) | **Fixed** | Reader now tries mounted `Resource_LoadFile` first, then the literal disk path, then its upper-cased form, then `TC/<path>` and its upper-cased form. `+exec tnp.cfg` from the repo root loads `TC/TNP.CFG`; `+exec /tmp/kilo/test.cfg` still loads the exact path. |
| MC2-2 (Medium, silent truncation) | **Fixed** | Both sources reject `size > cap - 1` before copying: the resource branch frees the buffer and returns `-1`; the disk branch closes the file and returns `-1`. A 5013-byte config prints `Unable to EXEC` and its offset-5280 command does not run. |
| MC2-4 (Low, short read / NUL) | **Partially fixed** | The `PAL_FS_Open` size is now used to reject oversized files, but `PAL_FS_Read` is still issued for `cap - 1` and a short read is accepted as a complete file (`n` returned, NUL at `n`). Embedded NULs still truncate the console parser's text. Ordinary regular files do not exercise this. |

### Probes and checks

Commands (all from the repository root unless noted):

- `timeout 30 ./src/engine/tnp_engine +exec tnp.cfg +quit` -> exit 0; no
  `Unable to EXEC`; 22 `bind`-bearing unknown-command outputs. Exact `tnp.cfg` and
  `TNP.CFG` are absent at the root, so this exercises the `TC/` plus upper-case
  fallback and loads `TC/TNP.CFG` (805 bytes).
- `timeout 30 ./src/engine/tnp_engine +exec /tmp/kilo/over.cfg +quit` -> exit 0;
  exactly one `INFO: Unable to EXEC /tmp/kilo/over.cfg`; `tail_after_4096` at offset
  5280 of the 5013-byte file is not executed.
- `timeout 30 ./src/engine/tnp_engine +exec /tmp/kilo/test.cfg +quit` -> exit 0;
  `INFO: fromexec` and `INFO: two`, confirming the exact-path branch still works.

| Check | Result |
|---|---|
| Exact / upper-case / `TC/` fallback order | **Pass.** Code order is resource, exact disk, upper-cased disk, exact `TC/<path>`, upper-cased `TC/<path>`. The `tnp.cfg` probe proves the trailing fallbacks; the absolute probe proves exact. |
| Size checks | **Pass.** Disk checks the `PAL_FS_Open` size before `PAL_FS_Read`; resource checks the `Resource_LoadFile` length before `memcpy`. Both refuse instead of truncating. A resource that is found but too large returns `-1` without falling through to disk. |
| Buffer / NUL | **Pass.** `cap < 2` is rejected first. Disk writes `out[n] = '\0'` (with `n` clamped to `cap - 1`); resource writes `out[size] = '\0'` after copying exactly `size` bytes. `size <= cap - 1` holds on both paths, so the terminator is in bounds. |
| PAL FS close | **Pass.** Every successful `PAL_FS_Open` is closed: the oversized branch closes before returning and the read branch closes after reading. No close is attempted when open fails. |
| No double read | **Pass.** A successful resource load returns immediately; a successful exact disk load returns before the upper-case probe. Only failed lookups advance to the next candidate. |
| Resource free | **Pass.** `Resource_Free(buf)` runs on both the oversized and successful resource paths. The fall-through branch is taken only when `buf == NULL`, so there is no buffer to free there. |
| Path length | **Pass for console-sized paths; no explicit rejection.** `upper` and `gamepath` are `CON_STRING_MAX + 8` = 264 bytes. Under the console's `CON_STRING_MAX` (256) a path is expected to be at most 255 characters, making `TC/` + path at most 259 bytes including NUL; the upper-case loop preserves a terminating NUL. The reader itself does not reject a longer `path`: the upper-case copy and `snprintf` would silently truncate past 263 bytes. |

### Residual Low items / new defects

- **Disk oversize is treated as a miss.** `exec_read_disk` cannot distinguish "not
  found" from "found but too large" because both return `-1`. If `foo.cfg` exists but
  is oversized, a later case variant or `TC/foo.cfg` can still be loaded. On a
  case-insensitive retail filesystem these would be the same file; on Linux they can be
  different files. The absolute `/tmp/kilo/over.cfg` probe has no such variant and is
  correctly rejected, so this is an unexercised edge, not a regression.
- **Upper-case emulation is disk-only and ASCII-only.** Pack lookup is whatever
  `Resource_LoadFile` does (not inspected here), and the fallback maps only `a-z`.
  Mixed-case directories or mixed-case file names that are neither the literal path nor
  the all-upper path remain unreachable. This is narrower than full retail
  case-insensitivity but matches the stated fix.
- **No explicit path-length rejection.** A caller-supplied `path` longer than the
  263-byte fallback buffers is silently truncated for the upper-case and `TC/` probes
  and could resolve to a different file. The console path is expected to stay under
  `CON_STRING_MAX`, so this is latent rather than observed.
- **Empty mounted resource edge.** If `Resource_LoadFile` ever returns
  `RESOURCE_OK` with `buf == NULL` for an empty file, the reader falls through to disk
  and may report `Unable to EXEC` for a legitimate empty script. Resource semantics
  were not re-read; unverified.
- **Short reads and embedded NULs remain** as described in MC2-4.

### Test results

- `make -C src/engine/menu/tests test`: 29 checks, 0 failures.
- `make -C src/engine/console/tests test`: 62 checks, 0 failures.
- `make -C src/engine/console/tests -f Makefile.ui test`: 23 checks, 0 failures.
- `make -C src/engine boundary`: `PAL boundary OK`.

### Verdict

**PASS WITH RESIDUAL LOW FINDINGS.** Both Medium findings are fixed and verified by
runtime probes: the config search path now reaches `TC/TNP.CFG`, and oversized scripts
are refused with `Unable to EXEC` rather than silently truncated. No blocking defect was
found. The remaining items are the previously disclosed short-read/NUL limitation and
new low-severity edge cases around disk oversize fallback, partial case emulation, and
empty resources.
