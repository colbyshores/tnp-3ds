# Console core (subsystem 11) — adversarial verification

| | |
|---|---|
| Date | 2026-12-04 |
| Verifier model | `litellm/deepseek-v4.1-flash` |
| Scope | `src/engine/console/*` plus the subsystem-11 and `+cmd` wiring in `engine_main.c`, `engine_subsystems.c`, `engine_frame.*`, `input/*` |
| Authority | `research/notes/analysis/console-config.md` §0–§2, §6; `research/notes/verification/console-audit.md` (H1, X2, X5, X9, X10) |
| Report file | `research/notes/verification/console-core.md` (only file written) |

## Verdict

**FAIL — not retail-parity-ready.** The core is structurally sound (separate registries, fixed-capacity, PAL-free, boundary-clean) and the selftests are green, but four user-visible semantics diverge from the stated authority: the substitution sigil is wrong (`%` instead of the audited `%%`), the frame ring is drained with `Console_Execute` instead of `CON_StuffCmd` so queued `;`/`wait` remainders break, the gated-command remainder behaviour matches the note's §2.4 but contradicts the audit's correction X10, and `+cmd` does not splice following argv terms. Several lower-severity omissions follow.

Counts: **1 High, 3 Medium, 8 Low.**

## Findings

| ID | Sev | Finding | Evidence | Authority |
|---|---|---|---|---|
| C1 | **High** | Substitution accepts single `%name`; retail/the audit require `%%name`. Retail-form `%%name` is rejected as `Unknown variable "%name"`, and the selftest encodes the wrong form. | `console.c:409` (`argv[ci][0] == '%'`, second char unchecked for `%`); `console.h:14`; `console_selftest.c:119-127`. Runtime: `+echo %%snd_active` → `Unknown variable "%snd_active"`. Retail decomp `CON_ExecuteCommand`: `(*pcVar5=='%') && (pcVar5[1]=='%')`, name at `pcVar5+2`. | audit X-row: "variable-substitution prefix is `%%`, not `$`"; note §2.3 step 3 (corrected) |
| C2 | **Medium** | The frame ring drains with `Console_Execute(line, 0)`, not `CON_StuffCmd(slot, 0)`. A queued remainder is therefore never re-split on `;` and a nested `wait` is treated as a command. | `console.c:334-340`. Runtime: `+echo a; wait; echo b; echo c` → `a`, then `b; echo c` (one echo); `+echo a; wait; wait; echo b` → `a`, `Unknown command:  wait;`. | note §2.1: drain "loops read→write, `CON_StuffCmd(slot,0)`"; audit X2 (`wait` requeues the remainder, so the remainder must itself be StuffCmd-parsed) |
| C3 | **Medium** | `Console_StuffCmd` stops and queues the remainder when a segment is frame-gated. Audit X10 explicitly refutes this: retail re-queues only the gated segment's own `param_1` and executes later `;` segments immediately. The selftest asserts the refuted behaviour. | `console.c:525-529` (`deferred == 1` → `con_queue_frame(p)` + return); `console_selftest.c:168-172` ("gated StuffCmd defers the remainder"). Retail decomp: `CON_ExecuteCommand` queues `param_1`; `CON_StuffCmd` continues its segment loop. | audit X10 (**R**), contradicting note §2.4 |
| C4 | **Medium** | `+cmd` does not splice the following non-`+` arguments, and the pre-parser treats those arguments as errors. The canonical form `+echo hello world` exits 2 with usage; only a single already-quoted argv (`'+echo hello'`) works. | `engine_main.c:668-680` (non-flag/non-`+` → `eng_usage`/exit 2); `engine_main.c:965-972` (`Console_StuffCmd(argv[ci]+1, 1)` only). Runtime: `+echo hello world` → help text, exit 2. | note §6.5: executes "`+cmd` and its following arguments" as one command string |
| C5 | Low | Cross-registry name collisions are permitted; the selftest asserts collision + command precedence. Audit H1 says both add paths reject duplicates in **either** list, so collisions cannot occur. | `console.c:152-154` (checks command list only); `console.c:170` (`Console_FindVariable` only); `console_selftest.c:138-142`; `console.h:70-71`. | audit H1; note §0.1 ("cannot collide") |
| C6 | Low | `help` ignores its argument and has no hidden-flag/value formatting. Retail filters by the argument as a prefix (`__strnicmp(argv[1])`) and skips command flag bit 1; the port prints every name in `"  %s\n"` form. | `console.c:554-572`; `(void)argc; (void)argv;`. Retail `FUN_0042cb30`: `if (param_1 < 2) … else __strnicmp(..., *(char **)(param_2+4), …)`, skips `flags & 2`. | note §2.2 / help row (`======== CONSOLE COMMANDS ========`, `"    %s (%g)\n"`), note line 156 (hidden bit) |
| C7 | Low | No 512-byte line guard. Tokens are silently capped at 255 and StuffCmd segments/queued remainders at 256; retail prints `"string too LONG!\n%s\n"` and truncates the whole line. | `console.c:367` (token cap); `console.c:496,515` (segment cap); no `"string too LONG!"` anywhere in `src/engine/console`. | note §2.3 step 1; decomp `39073` |
| C8 | Low | Relative numeric writes are not implemented. `+5` is parsed as absolute 5; retail's `+5` / `-5` / `+%%var` adjust the current value. | `console.c:82-84` (leading sign), `472-481` (plain parse). | note §2.3 step 6; audit X5 "minor omissions (relative `+` arithmetic)" |
| C9 | Low | String-cvar writes do not strip embedded `"` and do not apply retail's empty-value `"Default"` fallback. | `console.c:467-469` → `Console_SetString` `console.c:267-275` → `con_copy` `console.c:61-71`. Retail strips every `0x22` and, if empty, writes `Default` (decomp `39326-39369`). | audit X5 `"Default"` string fallback |
| C10 | Low | The tokenizer de-quotes command arguments; retail keeps the quote characters in the token and only the cvar string-write branch strips them. `echo "a b"` prints `a b` here; retail would print `"a b"`. | `console.c:360-371` (quote only honored at token start; opening/closing quote discarded); `console_selftest.c:149-150` expects `a;b` for `echo "a;b"`. Retail tokenizer toggles quote state but copies bytes verbatim. | note §2.3 step 2 (quote-aware), decomp tokenizer |
| C11 | Low | The `wait` token is whitespace-trimmed before comparison; retail compares the raw segment (`__strcmpi(pcVar7,"wait")`) with no trimming. The test uses the spaced form `; wait;`, which retail would treat as a normal token (internal scripts use `;WAIT` with no space). | `console.c:510-520`; `console_selftest.c:154`; runtime `+echo a; wait; echo b` succeeds. | audit X9 (claims spaced form works) vs retail body `39485/39507`; `hotpath.csv` uses `"WAIT;con_off"` |
| C12 | Low | `engine_main` calls `Console_RunFrameCommands()` immediately after the `+cmd` loop, so a `wait` in `+cmd` never defers to a frame; both halves run before frame 1. Retail drains the ring in the first frame's safe phase. | `engine_main.c:965-972`. Runtime: `+echo a; wait; echo b` → `a` and `b` both before `frame 1`. | note §2.4/§6.5 ordering; `CON_RunFrameCommands` is the frame-phase drain |

## Verified (exact command results)

- `make -C src/engine/console/tests test` → **`45 checks, 0 failures`**; the test binary compiles production `../console.c`.
- `make -C src/engine` → **`make: Nothing to be done for 'all'.`** Objects/binary are newer than sources; `nm tnp_engine` contains `Console_Execute`, `Console_StuffCmd`, `Console_RunFrameCommands`, `Console_AddCommand`.
- `make -C src/engine boundary` → `engine-object undefined symbols:` / **`PAL boundary OK`**. `nm -u console/console.o` is only `memcpy`, `memset`, `snprintf`, `__stack_chk_fail`, `strlen`; the change widened the allowlist with `Console_*` and `snprintf`. `console.c` has no PAL include; its print sink is the `PAL_Log` bridge in `engine_subsystems.c:779`.
- `+echo hello` → `INFO: hello` after world spawn and before `INFO: frame 1`; exit 0.
- `+quit` → no `frame` lines at all; teardown logs only; exit 0 (loop gate is `!Engine_QuitRequested()` at `engine_main.c:975`).
- `+snd_active` → `INFO: snd_active = 1 [0.00, 1.00]`, then frame 1; exit 0 (clamped query format matches note §2.3 step 6).
- `+echo a; wait; echo b` → `a` then `b`, both before frame 1; exit 0. This is the C12 pre-loop drain, not a frame deferral.
- Registries/lookup: case-insensitive command and cvar lookup, command-first dispatch, clamp+callback (`speed 500` → 200), `on/off/tog`, human user-read-only rejection, non-human bypass — all pass the selftest and code read.
- Safe-phase placement: `Engine_Frame` calls `Engine_UpdateSubsystems()` after `phase_server_update()` (world tick) and before render (`engine_frame.c:320-329`); the console row installs `CON_Update` → `Console_RunFrameCommands` (`engine_subsystems.c:856-888`).
- Ring capacity is 128 (`CON_MAX_FRAME_CMDS`), matching audit X2; frame-phase flag is set/cleared around the drain.

## Not verified / out of scope

- **No production `CON_CMD_FRAME` command exists.** The gate is exercised only by the synthetic `gated` command in the selftest; the audit's 25-command bit-0 set (§5.2) is not represented in the port.
- **Config boot path.** `exec tnp.cfg` and `userdef.cfg` from note §6.1–§6.4 are not implemented; `engine_main` goes from subsystem init straight to `+cmd`. The slice may intentionally exclude config, but the README/boot comment still describes the `exec → userdef → +cmd` order.
- **Capacity/overflow paths** (registry full, ring full) are code-read only; no test drives them.
- **Overlong input** (C7) and **numeric relative writes** (C8) have no selftest.
- **ASan/UBSan** for the console slice was not run.
- **Retail whitespace nuance (C11)** is unresolved against the authority: the decompiled raw `__strcmpi` contradicts the audit's spaced example; the port deliberately trims and is a superset.

## Overstated / stale claims

- `console.h:14` documents `%name`; authority (audit-corrected note §2.3) says `%%name`. The header and selftest must be fixed with the implementation (C1).
- `console.h:70-71` states "A command and a cvar may share a name; the dispatcher tries the command first." Audit H1 says both add paths reject duplicates in either list (C5).
- `engine_subsystems.c:917-919` says "Every update is NULL in this slice (honest stub)", but both audio and console now install non-NULL `update` functions (`engine_subsystems.c:887-888`).
- `engine_frame.h:7` still describes the frame loop as "empty phase stubs"; the phases now tick entities and render (`engine_frame.c:309-329`).
- `src/engine/README.md:78` and the `engine_main.c` boot-order comment describe `exec tnp.cfg` as part of the `VP_Init` analogue; the current boot path does not execute it.
- The authority documents themselves are inconsistent: note §2.4 says a gated command defers "both tokens", while audit X10 marks that exact claim **R** (refuted). The port and its test follow the refuted note text (C3); a single authority decision is required before "fixing" C3.

## Console fixes re-verification

Re-verified 2026-12-04 against the fixed tree. Read scope kept tight: `console.c`, `console.h`, `console_selftest.c`, the `engine_main.c` `+command` pre-parser/grouping and post-init runner, plus the `CON_Init` registration names needed to test the one-namespace change.

### Per-finding status

| ID | Status | Re-verification |
|---|---|---|
| C1 | **FIXED** | `console.c:416` requires `argv[ci][0]=='%' && argv[ci][1]=='%'`; lookup uses `+2`; a single `%` falls through literal. Selftest `%%speed`, `%%name`, `%%nope`, and `%speed` all pass. Engine probe `+echo %%snd_active %snd_active` → `INFO: 1.000 %snd_active`. |
| C2 | **FIXED** | `Console_RunFrameCommands` now copies the slot and calls `Console_StuffCmd(line, 0)` with a `CON_MAX_FRAME_CMDS * 4` (512) guard (`console.c:332-345`). Selftest `echo a; wait; echo b` leaves only `a` before the drain and runs `b` in the phase. Queued `;`/`wait` are re-parsed rather than executed as a command. |
| C3 | **FIXED** | `Console_Execute` queues only its own segment and returns 1; `Console_StuffCmd` ignores the return and continues the tail (`console.c:532-534`). Selftest `gated; echo after` → `after` immediately, `gated` only in the phase. Matches audit X10. |
| C4 | **FIXED** | Pre-parse skips a `+cmd` group up to the next `+` or `--` (`engine_main.c:678-687`); post-init builds one 512-byte string per group (`engine_main.c:975-1001`). Probe `+echo hello world` → `INFO: hello world`; `+cl_forwardspeed 300 +cl_forwardspeed` → `INFO: cl_forwardspeed = 300 [0.00, 2000.00]`; `+echo hello --frames 2` → `INFO: hello`, then frames 1 and 2 (flag not swallowed). |
| C5 | **FIXED (functional; one test gap)** | Both add paths now reject the other registry's name (`console.c:152-156`, `172-174`). The engine's six builtins (`echo`, `help`, `quit`, `snd_active`, `cl_forwardspeed`, `cl_sidespeed`) are unique, so `CON_Init` registration is not broken; the `cl_forwardspeed` probe proves the cvar registered. Selftest covers command-over-cvar rejection; cvar-over-command rejection is implemented but not directly tested. Header docs are stale (N1). |
| C6 | **FIXED (prefix scope)** | `Console_Help` takes `argv[1]` as a case-insensitive prefix over both lists (`console.c:558-589`); selftest `help ga` lists `gated` and not `speed`. Retail's hidden-bit and value formatting remain unimplemented, as they were outside this fix's stated scope. |
| C7 | **PARTIAL** | Guard added at `console.c:406-409` and the direct-`Console_Execute` test passes. But the guard is unreachable from the only production entry: `Console_StuffCmd` caps every segment to `CON_STRING_MAX-1` before calling Execute (`console.c:519-524`), and `+cmd` caps groups at 511 (`engine_main.c:979-995`), so a >511-byte line is silently truncated/segmented instead of printing `string too LONG!`. All `Console_Execute` callers outside the test are `Console_StuffCmd` (`grep` shows none in engine code). |
| C8 | **OPEN (accepted)** | `con_parse_float` still treats a leading `+` as an absolute sign (`console.c:82-84`); `+5` is not current+5. Documented in `console.h:23-24`. |
| C9 | **PARTIAL** | Dispatcher path fixed: `name ""` writes `"Default"` (`console.c:475`), test passes. The public setter still stores empty: `Console_SetString(v, "")` calls `con_copy` with `""` and has no fallback (`console.c:270-278`), diverging from retail's setter. No production caller invokes the setter directly today. |
| C10 | **OPEN (accepted)** | Tokenizer still discards quote characters (`console.c:363-367`); `echo "a;b"` prints `a;b`, not retail's quoted token. Documented in `console.h:24`. |
| C11 | **OPEN (accepted)** | `wait` still trims surrounding whitespace before `con_ci_eq` (`console.c:517-520`); retail compares the raw segment. Documented in `console.h:24-25`. |
| C12 | **FIXED** | The pre-loop `Console_RunFrameCommands()` call is gone; the only drain call is `CON_Update` (`engine_subsystems.c:859`; `grep` finds no other). `Engine_Frame` runs `Engine_UpdateSubsystems()` at `engine_frame.c:325` and `report_frame_stats()` at `:331`, so the probe order `a`, `b`, `frame 1` means `b` ran in the first frame's update, not before the loop. |

### New defects / residual checks

| ID | Sev | Finding | Evidence |
|---|---|---|---|
| N1 | Low (doc) | Header/comments contradict the C1/C5 fixes. | `console.h:7-8` still says "separate registries and a command wins a name collision"; `console.h:75-76` still says "A command and a cvar may share a name"; `console.c:414` comment says "`%name` substitution" while the code requires `%%`. |
| N2 | Low | C7 guard is dead in production; long `StuffCmd` input is silently truncated (see C7 row). | `console.c:406-409` vs `:519-524`; `engine_main.c:979-995`. |
| N3 | Low | C9 fallback lives only in the dispatcher, not in `Console_SetString` (see C9 row). | `console.c:270-278` vs `:475`. |
| N4 | Info | A `wait` encountered while `RunFrameCommands` is draining re-queues its remainder and the same drain loop consumes it (up to the 512 guard), so it is a re-parse, not an extra-frame delay. This matches the chosen X10/drain model but should be stated if per-frame semantics are intended. | `console.c:337-343`, `:527-530`. |

Checks that found **no** new defect: `%%` name access is bounded by the 255-byte token cap and the 304-byte message buffer; the 512-byte group builder clamps `p` so `cmd[p]` is always in range (though it silently drops excess, N2/C7); `RunFrameCommands` has no recursion path and the 512-iteration guard is finite; `CON_Init`'s builtins do not collide in the one namespace; `con_ci_prefix` short-circuits safely on a shorter name; `name ""` (quoted-empty token) reaches the `"Default"` branch.

### Re-run evidence (exact outputs)

- `make -C /mnt/nas/Development/Take_No_Prisoners/src/engine/console/tests test` → **`50 checks, 0 failures`**.
- `make -C /mnt/nas/Development/Take_No_Prisoners/src/engine` → **`make: Nothing to be done for 'all'.`** (binary `tnp_engine` built `Dec  4 2026 14:00:58`; probes below exercise the fixed code).
- `make -C /mnt/nas/Development/Take_No_Prisoners/src/engine boundary` → `engine-object undefined symbols:` / **`PAL boundary OK`**.
- `./tnp_engine --frames 1 +echo hello world` → `INFO: hello world`; `INFO: frame 1 ...`; exit 0.
- `./tnp_engine --frames 1 +cl_forwardspeed 300 +cl_forwardspeed` → `INFO: cl_forwardspeed = 300 [0.00, 2000.00]`; `INFO: frame 1 ...`; exit 0.
- `./tnp_engine --frames 1 '+echo a; wait; echo b'` → `INFO: a`; `INFO: b`; `INFO: frame 1 ...`; exit 0.
- `./tnp_engine --frames 100 +quit` → no `frame` lines; teardown only; exit 0.
- Extra: `./tnp_engine --frames 1 '+echo %%snd_active %snd_active'` → `INFO: 1.000 %snd_active`; exit 0.
- Extra: `./tnp_engine +echo hello --frames 2` → `INFO: hello`; frames 1 and 2; exit 0.

### Final verdict

**PASS WITH RESIDUALS.** All High/Medium findings (C1–C4) are fixed and verified end-to-end; C5, C6, and C12 are fixed; C8/C10/C11 remain open exactly as documented in `console.h`. C7 and C9 are only partial Low-severity fixes (the guard is unreachable from `Console_StuffCmd`; the `"Default"` fallback is not in the public setter), and the header comments N1 still describe the old two-registry/`%name` behavior. None of these block the console-core slice, but N1 should be corrected and C7/C9 either completed or explicitly downgraded to OPEN before this note is called retail-parity-complete.
