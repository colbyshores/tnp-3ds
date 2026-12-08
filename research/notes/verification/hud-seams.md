# Verification — HUD chat-scroll seam + per-player team wire evidence

- **Subject:** uncommitted `src/engine/hud/hud_effects.{c,h}`, `hud_text.h`,
  `src/engine/hud/tests/hud_effects_test.c`, `src/engine/hud/README.md` (plus the
  bundled `src/pal/tests/selftest.c` UDP smoke).
- **Verifier model:** `litellm/deepseek-v4.1-flash`, variant **high** — independent,
  adversarial, read-only pass. No Ghidra run.
- **Date:** 2026-12-08
- **Method:** retail evidence read from the decomp snapshot
  `/home/coleshores/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`
  (`OVL_KeyResponder @0041dad0`, `VP_KeyResponder`, `SB_DrawChat @00420c30`,
  `CL_Score @0041b0f0`, WELCOME `0x22` / PLAYERINFO `0x31`). Mutation probes run
  from copies in `/tmp/kilo/mut_seams`; no repo file other than this note was
  written.
- **Verdict: PASS WITH FINDINGS.** The cursor math, the `[0,49]` bounds, the
  WELCOME/PLAYERINFO/`CL_Score` team-wire evidence, and the ALT caret seam are
  correct and honestly disclosed. Findings are one API-semantics mismatch (return
  value vs the retail responder contract) and wording/scope items; no behaviour
  defect was found.

---

## Check 1 — key codes, transitions, bounds: PASS (pinned)

Retail `OVL_KeyResponder` case 6 is `decomp 26816–26852` (outer `switch` on
`DAT_00525658`; inner `switch(param_1)`). `Hud_Effects_ChatScroll`
(`hud_effects.c:211–246`) reproduces every transition on the same cursor variable
`DAT_005258bc`:

| VK (enum) | Retail (decomp) | Port (`hud_effects.c`) | Match |
|---|---|---|---|
| `0xad` UP | `if (bc != 0) bc--` (26817–26820) | `if (read != 0) read--` (215–217) | yes |
| `0xaf` DOWN | `if (bc < 0x31) bc++` (26823–26826) | `if (read < 49) read++` (218–221) | yes |
| `0xc7` HOME (`199`) | `bc = 0` (26828–26830) | `read = 0` (222–224) | yes |
| `0xc9` PAGEUP | `if (bc!=0){ bc<0x14 ? 0 : bc-0x13 }` (26831–26841) | same (225–231) | yes |
| `0xcf` PAGEDOWN | `bc = 0x1f` (26842–26845) | `read = 0x1f` (233–235) | yes |
| `0xd1` END | `if (bc<0x31){ bc+=0x13; if (0x30<bc) bc=0x31 }` (26846–26850) | same (236–241) | yes |

Bounds `[0,49]` hold for every path (UP/HOME/PAGEUP floor 0; DOWN/END/PAGEDOWN
≤ 31/49). `HUD_CHAT_SLOTS=50`, `HUD_CHAT_WINDOW=18`, `HUD_CHAT_DISPLAY_SLOTS=19`
(`hud_effects.h:203/212/213`) feed the linear window accessor correctly. The
sound tail on PageUp/PageDown is disclosed as unported. **No transition bug.**

The two survivors under mutation (END clamp `>48`→`>49`, and dropping the END
`read<49` guard) are mathematically equivalent over `[0,49]` — both reduce to
`read = min(read+19, 49)` — so they are not coverage holes.

## Check 2 — scroll API behaviour: see F1 (return sense)

`Hud_Effects_ChatScroll` returns **1 for every recognized key**, 0 otherwise
(`hud_effects.h:324–337`; test locks it at `hud_effects_test.c:273`). Retail case 6
returns **0 on every arm** (`26817–26852`; shared tails `26762`, `26813`, and
`switchD_0041df82_default` at `26961`), and its sole caller `VP_KeyResponder`
treats nonzero as *consumed*:
`iVar2 = OVL_KeyResponder(param_1); if (iVar2 != 0) return;` (`~50258`). So in
retail these keys are **not** consumed and fall through to the bind dispatch,
while the port's return value reads like "consumed". This is F1.

## Check 3 — per-player team wire evidence / blocker: PASS

Evidence anchors are exact:

- WELCOME `0x22` (`decomp 23973`): record = `{RL id, RL score, RL team, RL +0xa4,
  RSTR name}`; team is the **3rd RL**, stored at `(&DAT_006d4c34)[slot]` —
  `decomp 24013`.
- PLAYERINFO `0x31` (`decomp 24187`): same 3rd-RL team store at
  `(&DAT_006d4c34)[slot]` — `decomp 24206`; count is an RC byte.
- `CL_Score @0041b0f0` (`decomp 24567`): reads team at
  `uVar1 = (&DAT_006d4c34)[slot]` — `decomp 24598` — and adds the score delta.
- Record field order maps to the stated `+0x34` team / `+0x3c` score when the slot
  base is `DAT_006d4c00` (`006d4c34-006d4c00 = 0x34`), consistent with the claim.

Port side: `handle_welcome` reads `welcomeId/A/B/C` where `welcomeB` is the 3rd RL
(`dispatch.c:109–112`); `handle_playerinfo` likewise for `playerInfoB`
(`dispatch.c:317–322`). The provider seam passes only `(header,count)` for WELCOME
and `(count,n2)` for PLAYERINFO (`net_effects.h:188–189`, `net_effects.c:116–122`),
not the arrays. The drain that owns `NetDispatch` is `engine_subsystems.c:977`
(out of the HUD lane). `Hud_Effects_SetPlayerTeam` (`hud_effects.c:493`) has **no
caller** outside tests. **Blocker and evidence are reported accurately; nothing
invented.**

## Check 4 — seams honest: PASS, wording caveat (F2)

- Physical-key → VK binding / input-owner gate: real seam (no bind table in the
  port; the retail switch is reached through `VP_KeyResponder`'s 0..0xff remap).
  Caveat F2 below on "panel-mode".
- ALT caret: display math is pinned — `SB_DrawChat` draws glyph `0x5f` at
  `x = param_1 + 5 + DAT_0052580c*6` when `0.5 < blink` and drawn slot == write
  cursor `DAT_00525864` (`28730–28737`) — matching `hud_text.h`. Its three inputs
  (edit column, blink rate from `FUN_004aeb1a` → `__cintrindisp2`, ALT panel
  owner) are correctly listed as seams and nothing is drawn. `FUN_004aeb1a` →
  `__cintrindisp2` confirmed (`decomp 155769–155776`).
- ALT console-edit typing (case 7): genuinely not ported and disclosed; see F4 on
  the line range.

## Check 5 — tests discriminate: PASS

Mutation probes against the 144-check suite (copies in `/tmp/kilo/mut_seams`):

| Mutation | Result |
|---|---|
| PAGEUP `<0x14` → `<=0x14` | FAIL (1) — caught |
| DOWN `<49` → `<=49` | FAIL (1) — caught |
| END `+=0x13` → `+=0x12` | FAIL (1) — caught |
| PAGEDOWN `0x1f` → `0x1e` | FAIL (1) — caught |
| HOME body removed | FAIL (8) — caught |
| END clamp `>48`→`>49` | PASS — equivalent rewrite, not a gap |
| END guard removed | PASS — equivalent rewrite, not a gap |

The scroll tests are discriminating; the two survivors implement the same
`min(read+19,49)` function. Window checks (`read 40→10`, `31→19`, `49→1`) catch a
linear-vs-wrap regression.

## Runs

| Check | Command | Result |
|---|---|---|
| HUD suites | `make -C src/engine/hud/tests check` | `hud_effects: 144/0 PASS`; `hud_text 75/0`, `hud_icons 34/0`, `hud_player 16/0`, `hud_frames 8/26`, `hud_selftest PASSED` |
| Console | `make -C src/engine/console/tests test` (+ `Makefile.ui`) | `62/0`, `23/0` |
| Input | `make -C src/engine/input/tests test` | `66/0` |
| PAL (selftest change) | `make -C src/pal check` | `udp seam open/bind/close OK`, `PAL link OK` |
| Changed file compile | `make -C src/engine -B hud/hud_effects.o` | clean, no warnings |
| Engine build | `make -C src/engine -j4` | relinked `tnp_engine`, exit 0 |
| Boundary | `make -C src/engine boundary` | `PAL boundary OK`, exit 0 |
| Headless (no data) | `./src/engine/tnp_engine --frames 3` | exit 0 |
| Headless (VPK+map) | `--vpk MAPS.VPK --vpk TNP.VPK --map 'MAPS\COMPANY.VBM' --frames 3` | exit 0, `drawn=5266`, 2 packs released |

## Findings

| ID | Severity | Finding |
|---|---|---|
| F1 | medium | Return sense differs from retail. `Hud_Effects_ChatScroll` returns 1 for recognized keys and the test locks it (`test:273`), but retail case 6 returns 0 and `VP_KeyResponder` treats nonzero as consumed, so retail lets these keys fall through to the bind dispatch. The header calls it a "recognized-key" predicate but does not warn that treating 1 as consumed diverges. A coordinator wiring `if (Hud_Effects_ChatScroll(vk)) return;` would swallow the keys. Recommend returning 0 (retail) or explicitly documenting "do not treat 1 as consumed; retail falls through". |
| F2 | low | Seam says "no input-owner / panel-mode gate", but the port **does** model retail's discriminant `DAT_00525658` as `Hud_Text_PanelMode`/`g_panel_mode` (`hud_text.c:25,36,142–147`, CHAT/ALT) — the retail `switch(DAT_00525658)` at `decomp 26629` selects cases 6/7. What is missing is the input responder/owner (retail `CL_SetInputOwner`), not the panel-mode variable. Reword so a coordinator gates `ChatScroll` on `Hud_Text_PanelMode()==HUD_PANEL_MODE_CHAT` instead of assuming no panel mode exists. |
| F3 | low | `VK_*` names are misleading. `0xad/0xaf/0xc7/0xc9/0xcf/0xd1` are the game's internal key codes (param 0..0xff through `VP_KeyResponder`), not Windows VK constants (`VK_HOME=0x24`, `VK_END=0x23`, `VK_PRIOR=0x21`, `VK_NEXT=0x22`, `VK_SUBTRACT=0x6D`, `VK_DIVIDE=0x6F`). The numeric switch is correct; relabel header `hud_effects.h:329–334` and the README as retail responder key codes. |
| F4 | low | `README` ALT row cites console-edit "case 7 26858–26928", but case 7 spans `26853–26960` (typing/Enter through caret-move keys). Citation polish only; the WELCOME/PLAYERINFO/`CL_Score` anchors (24013/24206/24598) are exact. |
| F5 | low (hygiene) | Working tree also carries `src/pal/tests/selftest.c` (UDP smoke) and untracked `net/tests/net_peer_test`, `net_recv_test` binaries, unrelated to this HUD lane (leftovers from the committed UDP transport). They pass but the binaries should not be committed. |

## Verdict

**PASS WITH FINDINGS.** The pinned half (six key transitions, `[0,49]` bounds,
linear window) matches the decomp verbatim; the per-player team parsing and the
"no reachable `SetPlayerTeam` caller" blocker are correctly evidenced; the seams
are disclosed without inventing state. Every requested suite, the changed-file
compile, the engine build, the boundary check, and both headless runs pass. F1 is
the only item that could mislead a future integration; the rest are wording,
scope, and hygiene.
