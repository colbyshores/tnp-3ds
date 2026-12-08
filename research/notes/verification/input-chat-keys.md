# Verification — PE key-name table, chat-scroll key mapping, hud_effects enum relabel

- **Subject:** uncommitted `src/engine/input/input.{c,h}`, `src/engine/hud/hud_effects.{c,h}`,
  `hud_text.h`, `hud_icons.h`, and the three test files
  (`input_selftest.c`, `hud_effects_test.c`, `hud_text_test.c`).
- **Verifier model:** `litellm/deepseek-v4.1-flash`, variant **high** — independent, adversarial,
  read-only pass. No Ghidra run (coordinator constraint).
- **Date:** 2026-12-08
- **Method:** parsed the PE headers directly in Python (DOS→PE, image base, section table,
  VA→file offset) against `research/bin/tnp_z_extract/tnp.exe` (.data VA 0xeb000);
  cross-read the decomp snapshot
  `/home/coleshores/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`
  (`PTR_s_ALT_004f0760`, `OVL_KeyResponder @0041dad0`, `VP_KeyResponder @0043aea0`,
  `SB_LoadGraphics @0041bfb0`). Mutation probes run from copies in `/tmp/kilo/mut_*`.
  No repo file other than this note was written; build artifacts were produced by the
  requested builds/tests only.
- **Verdict: PASS WITH FINDINGS.** The key table → code mapping is correct (verified from the
  binary, not just the decomp), `Input_ChatScrollCode` matches it, the enum relabel is a pure
  rename with numeric behaviour unchanged, and the scroll/ALT seams are honestly disclosed. The
  findings are one missing prototype, one inaccurate weaplist blocker, one wrong table-base VA,
  and stale README prose.

---

## Check 1 — PE key-name table → codes: PASS (mapping), finding F3 (base VA)

Reproduced the table straight from `tnp.exe`. `.data` maps VA 0x4f0760 to file offset 0xef560.
Each entry is `{char *name; int code}` (8 bytes); the array runs `0x4f0760 .. 0x4f0878` and is
null-terminated at `0x4f0880`:

```
0x4f0760 ALT(184)  0x4f0768 SPACE(32)  0x4f0770 BACKSPACE(127)  0x4f0778 ENTER(13)
0x4f0780 UPARROW(173)  0x4f0788 DOWNARROW(175)  0x4f0790 RIGHTARROW(174)  0x4f0798 LEFTARROW(172)
0x4f07b0 TAB(9)
0x4f0818 PGUP(201)  0x4f0820 PGDN(209)  0x4f0828 HOME(199)  0x4f0830 END(207)
...  0x4f0878 ESCAPE(27)   0x4f0880 null terminator
```

This independently confirms every claimed code:

| claim | table row | code | match |
|---|---|---|---|
| 0xad UPARROW | 0x4f0780 | 173 = 0xad | yes |
| 0xaf DOWNARROW | 0x4f0788 | 175 = 0xaf | yes |
| 0xc7 HOME | 0x4f0828 | 199 = 0xc7 | yes |
| 0xc9 PGUP | 0x4f0818 | 201 = 0xc9 | yes |
| 0xcf END | 0x4f0830 | 207 = 0xcf | yes |
| 0xd1 PGDN | 0x4f0820 | 209 = 0xd1 | yes |

Sanity anchors in the header also hold: TAB=9, ENTER=13, SPACE=32, BACKSPACE=127,
LEFTARROW=0xac, RIGHTARROW=0xae. So the earlier draft's `0xcf`/`0xd1` labels were indeed swapped
relative to the retail names — `0xcf` is END, `0xd1` is PGDN — and the new enum is correct.

**F3 (low):** the cited table address is wrong. The decomp symbol is `PTR_s_ALT_004f0760`; the
array base is **0x4f0760** (the ALT row). `0x4f0778` — cited in `hud_effects.h:317`,
`hud_text.h:78`, `input.h:59`, `input_selftest.c:95` as "the key-name table" — is the **ENTER
row**, 0x18 bytes into the table. The mapping conclusion is unaffected, but a reader checking
VA 0x4f0778 as the base will not find it. Cite 0x4f0760 (or the exact row range). Note
`research/notes/verification/menu-input.md:34` already uses the `0x4f0778..0x4f0798` *range*
convention; preferring the base 0x4f0760 avoids the ambiguity.

## Check 2 — `Input_ChatScrollCode` mapping: PASS

`input.c:150-165` maps all six PAL keys to the exact table codes above, `default: 0` otherwise.
`PAL_KEY_UP/DOWN/HOME/PAGEUP/END/PAGEDOWN` all exist in the PAL enum, so all six are reachable.
`input.h:78` declares the function; input deliberately does not include the HUD header (keeps
the PAL lane HUD-free) and the six literals are pinned to `HUD_CHAT_SCROLL_*` by two tests rather
than a compile-time link (see F6).

## Check 3 — enum relabel / numeric parity: PASS

- HEAD (`hud_effects.h` old): `HUD_CHAT_SCROLL_PAGEDOWN = 0xcf` → `read = 0x1f`;
  `HUD_CHAT_SCROLL_END = 0xd1` → `+0x13`.
- Working tree: `HUD_CHAT_SCROLL_END = 0xcf` → `read = 0x1f`; `HUD_CHAT_SCROLL_PGDN = 0xd1`
  → `+0x13`.

The case **bodies are unchanged** (diff touches only names/comments), so numeric behaviour is
identical; only the two names moved. Decomp `OVL_KeyResponder` case 6 confirms the numbers:
`case 0xcf: SND_Play(...); DAT_005258bc = 0x1f; return 0;` and
`case 0xd1: if (bc<0x31 && (bc+=0x13, 0x30<bc)) bc=0x31;` (decomp 26842-26850). So "0xcf END
parks at 31, 0xd1 PGDN pages by 19" is the correct reading of retail. The old `VK_SUBTRACT`/
`VK_DIVIDE`/`VK_HOME`/`VK_PRIOR`/`VK_NEXT`/`VK_END` comments were wrong (those VK values are
0x6d/0x6f/0x24/0x21/0x22/0x23; the switch is on game responder codes 0..0xff) and are now
corrected. Return value is 0 on every arm in both HEAD and the working tree — matching retail —
so the earlier "returns 1" concern does not reproduce here.

## Check 4 — blocker evidence: chat/ALT PASS, weaplist finding F2

- `VP_KeyResponder` (decomp 50217-50265) runs responders in this order and returns on the first
  nonzero: `CL_Responder → CL_KeyResponder → HUD_ShowHelpPage → CON_KeyboardInput →
  MNU_Responder → OVL_KeyResponder`. **OVL is last**, after console and menu decline — the
  header's gate advice matches.
- `DAT_00525658` (panel mode) is set by N (`0x4e/0x6e` → 6, chat), T (`0x54/0x74` → 7, ALT), W
  (`0x57/0x77` → 0, weapon) at decomp 26598-26621 (claim says 26600-26626; close). No production
  port code calls `Hud_Text_SetPanelMode` with a nonzero mode (only tests do), so chat scroll and
  the ALT caret are genuinely unreachable in the running engine — the blocker is real.
- ALT caret inputs (edit column `DAT_0052580c`, blink `FUN_004aeb1a`→`__cintrindisp2`, ALT owner)
  remain seams; `Hud_DrawAlt` draws no caret. Honest.

**F2 (medium):** the weaplist blocker in `hud_icons.h:136-143` is inaccurate. It says the
show/hide/toggle primitives "all three have callers=0 in the decomp, so the key/message that
triggers them is unpinned." In fact `FUN_0041d9b0` (toggle) **is** wired:
`SB_LoadGraphics` registers `CON_AddCommand("sb_toggle1", FUN_0041d9b0, 0)` (decomp 25288), and
`SB_LoadGraphics` is called once at startup (decomp 116931). So the toggle trigger is pinned (a
console command); only `FUN_0041d950` (show) and `FUN_0041d980` (hide) are truly callerless.
The port still cannot draw the overlay (no statbar OVL system, and `sb_toggle1` is not registered
in `engine_subsystems.c:1452-1456`), so "no engine caller for `Hud_DrawWeaponList`" stays true —
but the stated *reason* ("trigger unpinned / no pinned toggle owner") is false. Reword to: the
toggle is pinned to console `sb_toggle1`; what is missing is the statbar overlay it flips.

## Check 5 — no invented triggers: PASS

`Input_ChatScrollCode` and `Hud_Effects_ChatScroll` have no production callers (only
definitions/tests); `Hud_DrawWeaponList` is called only from `hud_frames_test.c`. The headers say
so explicitly ("no caller invokes this in the running engine"). Nothing fabricates a key
handler or panel-mode transition. (The weaplist prose overstates the blocker — F2 — but does not
invent a trigger.)

## Check 6 — tests discriminate: PASS

Mutation probes on copies (compiled against the real headers/sources):

| Mutation | Suite | Result |
|---|---|---|
| Reintroduce old label swap (`0xcf` named PGDN, `0xd1` named END) | hud_effects | **FAIL** — "scroll enum values are the retail responder key codes" |
| `END` park slot `0x1f`→`0x1e` | hud_effects | **FAIL** — "END sets the cursor to 31" |
| Swap `PAL_KEY_END`↔`PAL_KEY_PAGEDOWN` returns (0xcf/0xd1) | input | **FAIL** — both "PAL END -> 0xcf" and "PAL PAGEDOWN -> 0xd1" |

The new tests fail on the exact regressions they claim to lock. The caret test is a forward guard
(no caret code exists to regress) — acceptable as a seam lock.

**F1 (medium, surfaced by the rebuild):** `Hud_Effects_ChatScroll` has **no prototype** anywhere
(`hud_effects.h` declares only `ChatReadCursor`/`WindowCount`/`WindowLine` at 309-311; the enum
ends at 358 with no declaration after it. HEAD was also missing it). Recompiling
`hud_effects_test.c` emits `warning: implicit declaration of function 'Hud_Effects_ChatScroll'`.
The suite still passes, but this is a C11 constraint violation (a stricter compiler or `-Werror`
breaks the build) and the test loses prototype type-checking. Add
`int Hud_Effects_ChatScroll(int vk);` after the enum.

**F4 (low):** the lane `README.md` was not updated and still carries the old, now-wrong reading:
line 261 says "retail keys are **VK_SUBTRACT 0xad / VK_DIVIDE 0xaf / VK_HOME 0xc7 / VK_PRIOR
0xc9 / VK_NEXT 0xcf / VK_END 0xd1; PAL has no numpad VK, no input-owner state" and calls the
physical-key binding a seam; line 373 says "each retail VK transition". That contradicts the new
header/source and the claim "VK comments wrong (fixed)". The fix is incomplete until the README is
relabelled (responder codes; binding now pinned via `Input_ChatScrollCode`).

**F5 (low, test quality):** `hud_text_test.c:436-462` `test_caret_edit_seam` calls
`Hud_Text_SetPanelMode(0)` *then* asserts `Hud_Text_PanelMode() == HUD_PANEL_MODE_WEAPON` and
`!= CHAT/ALT`. That tests the setter round-trip, not the "default panel mode" the comment claims
(the real default is zero-init). The underlying claim still holds (grep shows no production
setter caller), but the test as written does not prove it. Check the default before setting.

**F6 (low, by design):** `Input_ChatScrollCode` duplicates the six HUD enum literals (input.c
cannot include the HUD header). Two runtime tests pin both sides, but nothing prevents silent
drift at compile time; a `_Static_assert`-shared constant would be stronger. Not a defect.

---

## Runs (all from the repo, this tree)

| Check | Command | Result |
|---|---|---|
| Input | `make -C src/engine/input/tests test` | **76 checks, 0 failures** |
| hud_effects | `./src/engine/hud/tests/hud_effects_test` | **144 checks, 0 failures** |
| hud_text | `./src/engine/hud/tests/hud_text_test` | **79 checks, 0 failures** |
| hud_icons | `./src/engine/hud/tests/hud_icons_test` | 52 / 0 |
| hud_player | `./src/engine/hud/tests/hud_player_test` | 16 / 0 |
| hud_frames | `./src/engine/hud/tests/hud_frames_test` | 37 / 0 |
| hud_glyphs | `./src/engine/hud/tests/hud_glyphs_test` | 13 / 0 |
| hud_selftest | `./src/engine/hud/tests/hud_selftest` | PASSED (0 failures) |
| HUD all | `make -C src/engine/hud/tests check` | all green |
| Console | `make -C src/engine/console/tests test` | 62 / 0 |
| Console UI | `make -C src/engine/console/tests -f Makefile.ui test` | 23 / 0 |
| Engine | `make -C src/engine` (+ `-B` force-rebuild of input/hud_effects/hud_text/hud_icons) | compiles/relinks clean, exit 0 (F1 warning only in the test TU) |
| Boundary | `make -C src/engine boundary` | `PAL boundary OK`, exit 0 |
| Headless (no data) | `./src/engine/tnp_engine --frames 3` | exit 0 |
| Headless (VPK+map) | `--vpk ../../TC/TNP.VPK --vpk ../../TC/MAPS.VPK --map 'MAPS\COMPANY.VBM' --frames 3` | exit 0, `drawn=5266`, 2 packs released |

Counts match the handoff exactly: input 76, hud_text 79, hud_effects 144; HUD/console green;
boundary and both headless runs pass.

## Findings

| ID | Sev | Finding |
|---|---|---|
| F1 | medium | `Hud_Effects_ChatScroll` has no prototype in `hud_effects.h` (pre-existing; the diff edits the block where it belongs). Test compiles with an implicit-declaration warning; add `int Hud_Effects_ChatScroll(int vk);`. |
| F2 | medium | Weaplist blocker evidence is wrong: `FUN_0041d9b0` (toggle) is `CON_AddCommand("sb_toggle1", …)` in `SB_LoadGraphics` (decomp 25288, called at 116931). Only show/hide are callerless. The overlay still has no engine caller, but "trigger unpinned / no pinned toggle owner" is false. |
| F3 | low | Key-table VA is 0x4f0760 (decomp `PTR_s_ALT_004f0760`); 0x4f0778 is the ENTER row. The cited base is off by 0x18; the six-code mapping is unaffected. |
| F4 | low | `hud/README.md` still states the old VK names (`VK_SUBTRACT`/`VK_DIVIDE`/`VK_NEXT`/`VK_END`), calls the key binding a seam, and says "PAL has no numpad VK" (261, 373). Contradicts the corrected header; the "VK comments fixed" claim is only half-done. |
| F5 | low | `test_caret_edit_seam` sets panel mode 0 before asserting it equals WEAPON, so it tests the setter, not the default it claims to prove. |
| F6 | low | `Input_ChatScrollCode` duplicates the HUD enum literals with only runtime-pinned parity (no compile-time link). |

## Verdict

**PASS WITH FINDINGS.** Independent PE parse confirms the key table `0xad UPARROW / 0xaf
DOWNARROW / 0xc7 HOME / 0xc9 PGUP / 0xcf END / 0xd1 PGDN`; `Input_ChatScrollCode` maps all six
PAL keys exactly; the enum relabel is name-only with unchanged retail numeric transitions; the
scroll and ALT blockers are real and the mapping is not wired (no invented triggers). The
requested suites, boundary, and both headless runs pass, and mutations prove the new tests bite.
F1 and F2 are the items worth fixing before the lane is built on; the rest are documentation and
test-quality polish.

---

## Re-check — input nits resolved (2026-12-08)

Verifier: **litellm/deepseek-v4.1-flash** (`variant: high`), read-only. Append-only.

**Verdict: PASS WITH FINDINGS.**

- **F1 (prototype) — resolved.** `int Hud_Effects_ChatScroll(int vk);` added in `hud_effects.h`; the `-B` rebuild is warning-free (no implicit declaration).
- **F2 (weaplist blocker) — resolved.** `hud_icons.h` now pins `sb_toggle1` (FUN_0041d9b0, `CON_AddCommand` in `SB_LoadGraphics`) as the trigger and scopes the remaining seam to the missing statbar OVL; only show/hide stay callerless.
- **F3 (table base) — resolved.** `0x4f0760` is cited in `input.h`, `hud_effects.h`, `hud_text.h`, and `input_selftest.c`; no `src/` reference to `0x4f0778` remains.
- **F5 (caret default test) — resolved.** The default panel-mode check moved to `main()` before any setter (`hud_text_test.c`), and `test_caret_edit_seam` now asserts the ALT composition (ring-only, no caret) instead of re-testing the setter.
- **F4 (README VK wording) — partly resolved.** Seam column (`README.md:261`) and `:373` now say responder codes, not VKs. **Residual R1 (low):** the same row's Pinned column still says `PAGEDOWN→31`; the code renamed it `END→31` (0xcf). Correct that label.
- **F6** remains a by-design duplicate-literal seam (not a defect).

Checks: input 76/0, console 66/0, HUD suites green (frames 38/57, effects 144, text 79, selftest PASSED). **PASS WITH FINDINGS.**
