# Weapon-list toggle + HUD origin — adversarial verification

Verifier: **litellm/deepseek-v4.1-flash** (`variant: high`)
Date: 2026-12-08
Scope: the uncommitted HUD/input/console/engine changes (weaplist toggle, `HUD_WEAPLIST_Y`,
chat scroll-key relabel) in `src/engine/`.

Method: read-only source/disassembly review. No Ghidra session was opened; retail facts come
from the canonical PE (`objdump -d` plus direct `.data` reads), the checked-in decompilation
(`~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`), `sfd_probe`, and a gdb runtime probe on a
spawned map. No audited source was modified; this note is the only write.

Canonical binary: `research/bin/tnp_z_extract/tnp.exe`
sha256 `1b67aba5c321bef66dbc28b0d52025da2951c55dd727c70a5f029a83b04af92b` (recomputed).
`TC/TNP.VPK` sha256 `ade1931e509c8080ba046af6d4450e28e45279bff665d5d7fc034191ce53183a`.

## Verdict

**FAIL.** The toggle command, visibility flag, and draw seam are wired, and the chat-key
relabel is correct, but the feature the diff exposes is **inert in the running engine**:
`Hud_Icons_Connect` latches `Engine_StatState()` during `PC_Init`, when it is NULL, and never
refreshes it, so on every frame in which the toggle is visible the production drawer calls
`Hud_DrawWeaponList(..., stat = NULL, ...)` and that function returns without drawing. Separately, `HUD_WEAPLIST_Y` is 36 but the
retail origin is 38 (the `weapcur` frame height), a 2-px placement error. The suite is green
because neither defect is tested.

## Confirmed correct (evidence)

**C1 — command / flag / seam wiring.**

- `sb_toggle1` is registered in `CON_Init` (`src/engine/engine_subsystems.c:1468-1469`) to
  `con_cmd_sb_toggle1` (`:1446-1450`), which calls `Hud_ToggleWeaplist`; the flag lives in
  `hud.c:101-109` and `Hud_Draw` invokes the installed weaplist drawer only when it is set
  (`hud.c:357-358`).
- Runtime proof: with `+sb_toggle1` the gdb breakpoint on `Hud_DrawWeaponList` is hit; without
  the command it is never hit. The visibility gate itself works (the failure is F1, below).
- `Hud_Icons_Connect` installs `weaplist_drawer` (`hud_frames.c:350-359`), and the drawer forwards
  the shared scroll state to `Hud_DrawWeaponList` (`:205-212`).
- The draw body is correct in the non-NULL case: it pins the scroll window, paints the current-row
  highlight as the pinned 60×17 box at palette 0xe9, and draws the row icons/ammo with the
  recovered tables; the guard tests show no framebuffer overrun.

**C2 — chat scroll relabel and PAL mapping.**

- The retail PE key-name table at `.data` VA `0x4f0760` reads (name, code) pairs:
  `0xad UPARROW`, `0xaf DOWNARROW`, `0xc7 HOME`, `0xc9 PGUP`, `0xcf END`, `0xd1 PGDN`.
- `Input_ChatScrollCode` (`src/engine/input/input.c`) maps PAL `UP→0xad`, `DOWN→0xaf`,
  `HOME→0xc7`, `PAGEUP→0xc9`, `END→0xcf`, `PAGEDOWN→0xd1`, matching that table; the
  `HUD_CHAT_SCROLL_*` rename is numeric-preserving (`END` keeps `0xcf`), and
  `Hud_Effects_ChatScroll` keeps `END→slot 31` (auto-park) and `PGDN→+19`. This fixes the prior
  `input-chat-keys.md` F1 (the old name inversion).
- The mapping still has no production caller because the chat panel-mode owner is unported; that
  is disclosed in `input.h` and `hud_text.h`, whose new text is consistent with the PE table.

**C3 — suites / build.**

- `make -C src/engine/hud/tests check`: all green (frames 56/0, effects 144/0, text 79/0,
  `hud_selftest` PASSED; the other HUD suites 0 failures).
- `make -C src/engine/input/tests test`: 76 checks, 0 failures.
- `make -C src/engine/console/tests test`: 66 checks, 0 failures.
- `make -C src/engine boundary`: `PAL boundary OK`.
- `make -C src/engine -B`: success (audit run).
- Headless engine with a map spawns the player and draws the scene (`collected=6285`,
  `drawn=5266`) and exits 0.

## Findings

### F1 (High) — the production weaplist drawer gets `stat == NULL` on every visible frame; the toggle draws nothing

Evidence chain:

1. `PC_Init` calls `Hud_Icons_Connect(g_scripts_rpc, ..., Engine_StatState())`
   (`src/engine/engine_subsystems.c:764-765`). `PC_Init` is the `"scripting"` subsystem
   (`:1588`), run by `Engine_InitSubsystems` (`:1602`) from `Engine_Main`
   (`src/engine/engine_main.c:774`), **before** the map loads (`:828`) and before any frame.
2. `Engine_StatState()` returns `g_stat_populated ? &g_stat_state : NULL`
   (`engine_subsystems.c:1084-1087`), and `g_stat_populated` is set only by
   `Engine_UpdateStatState` (`:1073/1076/1080`), which the frame loop calls before `phase_render`
   (`src/engine/engine_frame.c:1192`) — i.e. after spawn.
3. `Hud_Icons_Connect` stores the pointer once in `g_icon_stat` and never refreshes it
   (`hud_frames.c:353-359`); `weaplist_drawer` forwards `g_icon_stat` (`:205-212`); and
   `Hud_DrawWeaponList` returns 0 immediately when `stat == NULL` (`:295-296`).
4. Runtime gdb on `MAPS\COMPANY.VBM` with the player spawned and `--frames 3 +sb_toggle1`:
   the `Hud_DrawWeaponList` breakpoint is hit on each frame with `stat=(nil)` and
   `overlay=(0,36)`. At the same hit, `g_icon_stat=(nil)` while `g_stat_populated=1`. The
   engine's own `phase_render` fetch of `Engine_StatState()` at `engine_frame.c:1007` is non-NULL
   in that frame (it is the source of the `Hud_State` above the `Hud_Draw` call), so the live
   snapshot **is** available; the drawer's copy is the only stale one. Without `+sb_toggle1` the
   breakpoint is never hit.

Impact: `sb_toggle1` flips the flag and `Hud_Draw` calls the drawer, but the list never appears.
This is a total production failure of the feature the diff adds, not a cosmetic seam.

Fix: do not latch the stat pointer at init.

- Preferred: give the seam a provider (`const NetStatState *(*stat_provider)(void)`) and call it
  inside `weaplist_drawer`; pass `Engine_StatState` from `PC_Init`. This keeps the HUD lane free of
  the engine and naturally returns NULL before a player exists.
- Or: add `Hud_Icons_SetStat(const NetStatState *)` and call it in `phase_render` with the
  already-fetched `ss` before `Hud_Draw`; keep the connect call only for the scripts/provider.
- Add a regression test that exercises the real drawer with a populated stat (see F3).

### F2 (High) — `HUD_WEAPLIST_Y` is 36; the retail origin is 38

- Retail `SB_LayoutOverlays` sets the list (`DAT_00525608`) to `(0, DAT_005257c4)`
  (decomp `:25554-25559`); `DAT_005257c4` is the `weapcur` overlay `DAT_005257b8` at `+0x0c`,
  the frame-height field.
- `OVL_Create` fills `+0x08/+0x0c` from the resource header's `psVar3[0]/psVar3[1]` (decomp
  `:69905-69925`), and `OVL_SetContentSize` writes only `+0x10/+0x14` (decomp `:70631-70643`).
  `OVL_SetHeight` writes `+0x0c`, but it is not called for `DAT_005257b8`; `SB_LoadGraphics`
  (`:25283-25318`) contains no OVL calls (the overlays are created in `SB_Init`).
- `sfd_probe TC/TNP.VPK 'STATBAR\WEAPCUR.SFD'` → `1 frames 67x38@(0,0)`. So `+0x0c = 38`.
  `OVL_SetContentSize(&DAT_005257b8, 0x40, 0x24)` sets the **content** to 64×36; that value is not
  the layout height.
- The macro comment (`src/engine/hud/hud.h:153-165`) is self-contradictory: it says the Y is the
  `+0x0c` frame height, then derives 36 from the `0x40 × 0x24` content. The runtime overlay origin
  is `(0,36)`.
- For completeness, `sfd_probe 'STATBAR\WEAPLIST.SFD'` → `1 frames 67x120@(0,2)`; its content is
  66×113 (`OVL_SetContentSize(&DAT_00525608, 0x42, 0x71)`, decomp `:25420`), so the list is a
  66×113 panel whose top edge is the `weapcur` frame height 38.

Impact: the list is drawn 2 px too high. With the 38-px `weapcur` frame at y=0, retail starts the
list below the whole frame; 36 overlaps the frame's bottom 2 rows (or closes the retail 2-px gap,
depending on how the icon content is clipped). This is a visible placement error.

Fix: `#define HUD_WEAPLIST_Y 38`, and correct the comment to state that `+0x0c` is the
`weapcur.sfd` frame-0 height 38, not the `0x40 × 0x24` content. Pin the literal independently in a
test (see F3).

### F3 (Medium) — the tests cannot catch F1 or F2

- The origin test compares the draw coordinate to the macro itself:
  `check(g_wl_ox == HUD_WEAPLIST_X && g_wl_oy == HUD_WEAPLIST_Y, ...)`
  (`src/engine/hud/tests/hud_selftest.c:608-609`). It would pass with 36 or 38; it pins neither.
  The synthetic drawer stores the origin (`:536-543`), so the test only proves `Hud_Draw` forwards
  the macro.
- No test installs the real `weaplist_drawer` with a non-NULL stat. `hud_frames_test.c:302` calls
  `Hud_Icons_Connect(obj, provide_glyph, NULL, NULL)` and then checks `Hud_DrawIcons`, not the
  weaplist. `console_selftest.c:38-49,105-112` registers a local `sb_toggle1` callback and tests
  generic dispatch, not the engine's `Hud_ToggleWeaplist` binding.
- Consequence: the suite is green while the production path is inert and the origin is wrong.
  Add: (a) a HUD test that connects the real drawer with a populated `NetStatState` and asserts the
  highlight/row pixels; (b) a provider test (NULL → populated across calls) for the F1 fix; (c) an
  origin assertion against an independent literal 38 (or a parsed SFD height), not the macro; and
  ideally (d) a console test that links the engine binding or a small harness.

### F4 (Medium) — stale / contradictory documentation

- `src/engine/hud/README.md:220` still says the weapon-list draw "has no engine caller (visibility
  owner unpinned)", and `:328` says "weaplist visibility has no pinned engine caller yet." Both are
  now false: `Hud_Icons_Connect` installs the drawer and `sb_toggle1` owns visibility. Update them
  (and disclose the inert-stat bug until F1 is fixed).
- `src/engine/hud/README.md:261`: the Pinned column still says "PAGEDOWN→31". The PE table and the
  new code say **END→31** (`0xcf`) and **PGDN→+19** (`0xd1`). The Seam column was updated, so the
  row is internally inconsistent. Change it to END→31.
- `src/engine/hud/hud_effects.h:51-64` (file header) still says "STATE PINNED, BINDING SEAM", "the
  physical-key binding ... stays a seam", "the numpad 0xad/0xae/0xaf have no distinct PAL_KEY",
  and "maps ... to these VKs". This contradicts the updated `Hud_Effects_ChatScroll` section and
  `input.h`: the binding is pinned via `Input_ChatScrollCode`, the codes are responder codes (not
  VKs), and PAL exposes all six. Rewrite the header to match.
- `src/engine/hud/hud.h:134-140` and `hud_icons.h:144-147`: "the drawer is only live once a
  consumer installs it." A consumer now is installed, but it is inert (F1). Reword to "installed at
  `PC_Init`; the stat must be supplied per frame", or, after the fix, "installed and driven by the
  engine."
- `src/engine/engine_subsystems.c:763-764` comment "Harmless before a player exists": true for the
  NULL guard, but misleading as a justification for latching; it becomes fatal (the list never
  draws) once a player exists. Reword as part of the F1 fix.

### F5 (Low) — `hud_icons.h:134-135` comment indentation

The block uses `   *` (three leading spaces) where the surrounding comments use ` *`; cosmetic.

### Residual (disclosed, not a regression)

- The `weaplist.sfd` panel background (`67x120@(0,2)`, content 66×113) is not drawn; the drawer
  paints only the highlight/icons/ammo. The `hud.h` comment discloses the absent statbar OVL system
  (overlay move/clip). After F1/F2 the list will render rows over the framebuffer background rather
  than the retail panel; porting the OVL graphic/clip is follow-up, outside this seam.
- The retail content clip (66×113) is not modelled; the last row's icon at y=98 with a 16-px glyph
  can reach row 113, one pixel past the 0..112 content. The framebuffer guard still holds; this is
  a 1-px residual, not measured against the actual icon height.

## Checks run (this audit)

| command | result |
|---|---|
| `sfd_probe TC/TNP.VPK 'STATBAR\WEAPCUR.SFD'` | 1 frame, `67x38@(0,0)` |
| `sfd_probe TC/TNP.VPK 'STATBAR\WEAPLIST.SFD'` | 1 frame, `67x120@(0,2)` |
| PE `.data` key table at `0x4f0760` | `0xad UPARROW`, `0xaf DOWNARROW`, `0xc7 HOME`, `0xc9 PGUP`, `0xcf END`, `0xd1 PGDN` |
| gdb `Hud_DrawWeaponList`, `--frames 3 +sb_toggle1` | 3 hits; `stat=(nil)`, `overlay=(0,36)` |
| gdb same hit, latched vs live stat | `g_icon_stat=(nil)`, `g_stat_populated=1` |
| gdb no `+sb_toggle1` | breakpoint never hit |
| `make -C src/engine/hud/tests check` | green (frames 56/0, effects 144/0, text 79/0, selftest PASSED) |
| `make -C src/engine/input/tests test` | 76/0 |
| `make -C src/engine/console/tests test` | 66/0 |
| `make -C src/engine boundary` | `PAL boundary OK` |
| `make -C src/engine -B` | success |
| headless map run | player spawned; `collected 6285 / drawn 5266`; exit 0 |

Repro sketch for the F1 probe (`stat` is the 6th argument, `r9` on SysV x86-64):

```gdb
set pagination off
set confirm off
break Hud_DrawWeaponList
run --vpk ../../TC/TNP.VPK --vpk ../../TC/MAPS.VPK --map MAPS\\COMPANY.VBM --frames 1 +sb_toggle1
printf "stat=%p g_icon_stat=%p g_stat_populated=%d\n", \
       $r9, *(void**)&g_icon_stat, *(int*)&g_stat_populated
```

## Prior-note cross-check

- `verification/input-chat-keys.md`: F1 (PAGEDOWN/UPARROW inversion) is fixed; F3 (base VA) and
  F5 (default check) are fixed; F4 is only partly fixed — `README.md:261` still says
  PAGEDOWN→31, and the `hud_effects.h` file header still describes a VK/binding seam. F2 (no
  production registration) is superseded by the new `sb_toggle1` binding, but the drawer it
  enables is inert (F1 above).
- `verification/hud-weapon-list.md`: its F1 (scroll-pin off by one) is fixed in the current tree
  (`hud_icons.c:101-105`: `current-1` / `current-4`, negative top allowed); its F2 (highlight
  omitted) is fixed (60×17, palette 0xe9, painted in `Hud_DrawWeaponList`). Its "no engine caller"
  statement is now outdated: a caller is installed, but inert (F1).

## Bottom line

The change is one stale pointer and one literal away from working: make the stat live (provider or
per-frame setter), set `HUD_WEAPLIST_Y` to 38, and add tests that discriminate both. Until then,
`sb_toggle1` is a no-op in the running engine and the configured origin is wrong. **FAIL.**

---

## Re-check — F1/F2 resolved (2026-12-08)

Verifier: **litellm/deepseek-v4.1-flash** (`variant: high`), read-only. No Ghidra. Append-only.

**Verdict: PASS WITH FINDINGS.** F1 and F2 are functionally fixed; residual doc/test gaps below.

### F1 (was High) — resolved in the production path
- `Hud_Icons_SetStat(const NetStatState *)` added (`hud_frames.c:347-350`, `hud_frames.h:182`), and `Engine_UpdateStatState` calls `Hud_Icons_SetStat(&g_stat_state)` after `g_stat_populated = 1` (`engine_subsystems.c:1074`).
- Ordering holds: `Engine_UpdateStatState()` (`engine_frame.c:1192`) runs before `phase_render()`/`Hud_Draw` (`:1198`). The default net path is `g_net_up == 1` (`ENT_Init` loopback, `engine_subsystems.c:624`) — i.e. the branch that calls SetStat — so the drawer's pointer is live on the draw frame.
- Late-attach test (`hud_frames_test.c:387-405`) connects with `stat == NULL`, then `Hud_Icons_SetStat`, then `Hud_Draw`; asserts placeholder ink at row1 `(30, HUD_WEAPLIST_Y+26)`.
- **Discriminating:** mutating `Hud_Icons_SetStat` to a no-op in a `/tmp` copy makes the suite fail — `FAIL weaplist uses the late-attached stat (row1 icon)` (38 checks, 1 failure). The assertion is the real drawer's output, not a mock.

### F2 (was High) — resolved
- `HUD_WEAPLIST_Y` is now `38` (`hud.h`), matching the `weapcur.sfd` `67x38` frame-0 height; the original F2 evidence is unchanged and still valid.

### Residual findings
- **R1 (low) — SetStat not on every branch.** The `g_net_up == 0` arm (`engine_subsystems.c:1076-1079`) sets `g_stat_populated = 1` but never calls `Hud_Icons_SetStat`, so the drawer would stay NULL there. The unpopulated arm (`g_stat_populated = 0`, `NetStat_Init`) also never resets `g_icon_stat` to NULL, so after a first populate the drawer holds a non-NULL pointer to a reset state. The default single-player path is unaffected (`g_net_up == 1`); set the pointer once after the `if/else` from `Engine_StatState()` to close both.
- **R2 (low) — `hud.h:144-164` still derives 36.** The block comment still says the Y comes from the `0x40 x 0x24` content and the list sits "directly under the 36-px weapon icon: (0, 0x24)", contradicting the `38` macro and the verified frame height. The prior F2 fix required correcting this comment; only the `#define` inline comment was updated.
- **R3 (medium, test gap) — origin not independently pinned.** Both the expected pixel (`hud_frames_test.c:401`) and the drawn origin (`hud.c`) use `HUD_WEAPLIST_Y`, so a 36↔38 regression still passes. The late-stat test is discriminating for the stat pointer, not for the origin literal.

### Checks (this re-check)
| command | result |
|---|---|
| `make -C src/engine/hud/tests check` | frames guard 38/0, frames real 57/0, effects 144/0, text 79/0, icons 52/0, player 16/0, glyphs 13/0, selftest PASSED |
| `make -C src/engine/hud/tests -B` | clean, no warnings |
| `make -C src/engine/input/tests test` | 76/0 |
| `make -C src/engine/console/tests test` | 66/0 |
| `make -C src/engine` | success, exit 0 |
| `make -C src/engine boundary` | `PAL boundary OK` |
| headless `--frames 3` | exit 0 |
| headless VPK+map `COMPANY.VBM --frames 3` | `collected=6282 drawn=5266`; exit 0 |

Toggle/command/visibility unchanged and still wired (`sb_toggle1` → `Hud_ToggleWeaplist`; `Hud_Draw` gate). **PASS WITH FINDINGS.**
