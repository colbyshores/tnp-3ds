# Verification — HUD text origins, centreprint lifecycle, NEWLEVEL teamplay, team-score store

- **Subject:** uncommitted HUD / status-bar lane: pinned text-overlay origins and
  `Hud_Draw` composition; the retail centreprint pusher/tick rewrite; NEWLEVEL
  teamplay decode; the 4-team score store; and the lane's tests/README.
- **Verifier:** `litellm/deepseek-v4.1-flash` (`variant: high`) — adversarial pass.
  This is a different model from the drafter; independence, not superiority.
- **Date:** 2026-12-06
- **Scope (only files inspected for this change):** `src/engine/hud/` — `hud.c`,
  `hud.h`, `hud_effects.c`, `hud_effects.h`, `hud_text.c`, `hud_text.h`,
  `README.md`, and `tests/{Makefile,hud_effects_test.c,hud_selftest.c,
  hud_text_test.c,text_stubs.c}`; plus the net seam it consumes
  (`src/engine/net/dispatch.c`, `src/engine/net/net_effects.{c,h}`) and the two
  `Hud_Draw` call sites (`src/engine/engine_main.c`, `src/engine/engine_frame.c`).
  Diff: 11 HUD files, +904/−129; `git diff --check -- src/engine/hud` clean.
  No file other than this report was written.
- **Retail oracle (read-only):** `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`
  and the PE at `research/bin/tnp_z_extract/tnp.exe` (read with `objdump`/
  `python` only, to resolve overlay-relative reads that are not literals in the
  decomp). No Ghidra, no workspace mutation.
- **Verdict:** **PASS WITH FINDINGS.** Every pinned behaviour re-derived below
  matches retail. One low-severity residual (**F1**, the unknown-player first
  score under teamplay) is a disclosed seam limitation rather than a silent
  regression; F2–F5 are inert-seam/cross-lane/doc notes, not defects.

---

## What was verified

| Claim | Result | Evidence |
|---|---|---|
| Centreprint ring is 5 fixed slots, no head/count; pusher picks the **first slot with `time == 0.0` EXACTLY** | PASS | retail `FUN_00421150` free scan `:29045-29051` (stride `0x24`, first `== 0.0`); port `Hud_Effects_CenterprintFreeSlot` `hud_effects.c:46-54` |
| Full ring shifts slots 1..4 down one and writes the last slot; push writes `time` into **both** `+0x04` and `+0x08` (total), flags at `+0x00`, 23-char name + NUL at `+0x0c` | PASS | retail `:29052-29075`; port `fx_cp_shift_down`/`Hud_Effects_PushCenterprint` `hud_effects.c:56-80`; caps `hud_effects.h:171-172` |
| Tick subtracts `dt` from **every** slot, then a single-pass `<= 0` compaction copies `i` over `i-1` and zeroes the vacated slot's `time`+`total` (not flags/text) | PASS | retail `FUN_004211f0` `:29126-29146`; port `Hud_Effects_TickCenterprint` `hud_effects.c:82-100` |
| Only `time > 0` slots draw, oldest→newest, stacked with an 8 px advance; the expired-head removal preserves order | PASS | retail display `:29148-29170` (`param_2 = param_2 + 8`); port `Hud_Effects_CenterprintCount/Line` `hud_effects.c:102-128`; `Hud_DrawCenterprint` `hud_text.c:50-64` |
| Negative-slot quirk is reproduced, not "fixed": a slot decremented below 0 behind live slots is neither drawn nor reusable (`== 0` free test), and an idle ring leaves its reusable slot at the end | PASS | `hud_effects_test.c` "negative migration"/"ticked idle ring" cases; retail `:29126-29146` |
| Centreprint text origin `(70,0)` | PASS | `OVL_Create(&DAT_00525810,0x41,0,…)` literal `:25397`; callback `param_1+5`, unchanged y, +8 advance `:29168-29170` |
| pddmid panel origin is `x = 64` for **every** mode 0..7 and `y = 0` in the visible state | PASS | `SB_LayoutOverlays` `:25566-25588`; arithmetic below |
| Chat text origin `(76,12)` and ALT `(69,10)` | PASS | chat `FUN_00420b50` `param_1+0xc`, `param_2+0xc` (`:28628,28641`); ALT `SB_DrawChat` `param_1+5`, `param_2+10` (`:28706,28726`); port `hud_text.h:94-119` |
| Chat and ALT are mutually exclusive PDD modes | PASS | one overlay `&DAT_005256d8`; mode 6 → `FUN_00420b50` (`:26604`), mode 7 → `SB_DrawChat` (`:26613`); port draws chat **xor** ALT by `g_panel_mode` `hud_text.c:142-151` |
| `Hud_Draw` composes the text layers after the panels and is a no-op with no installed font | PASS | `hud.c:283-291`; selftest "no font installed" + origin px checks; engine output unchanged by construction (early return on `font == NULL`) |
| NEWLEVEL is three longs + RSTR; the **third** long is the teamplay flag | PASS | retail `:24162-24168` (`DAT_006c1760 = MSG_RL`); `dispatch.c:513-531`; `net_effects.c:95-105`; `hud_effects.c:667-670` |
| Team store: 4×60-byte records, colour `+0x00` init `0xff`, name `+0x04`, score `+0x38`; names Punks/Muties/Brotherhood/Hard Cases | PASS | retail init `:70912-70921`; port `hud_effects.c:356-365`, `Hud_Effects_Team*` `:437-490` |
| Team credit is the **delta** `newScore − oldScore`, added to the team total | PASS | retail `CL_Score` `:24596-24603` (`P_AddTeamScore(team, (new−old)+P_TeamScoreForSlot)`); port `fx_team_add` `hud_effects.c:361-366`, update branch `:373-378` |
| `Hud_Effects_SetTeamplay` is reached from the seam (not dead) | PASS | provider `newlevel` callback `hud_effects.c:669`; test drives `Hud_NetEffectsProvider.newlevel` directly |

### pddmid `x = 64` arithmetic

`SB_LayoutOverlays` selects `x` from `DAT_00525438` (pddleft `+0x08`) for modes
0–3 and from `(0x140 − DAT_005256e0) − DAT_00525688` (pddmid `+0x08`, pddright
`+0x08`) for modes 4–7. `OVL_SetWidth` writes `+0x08` (`:70512-70518`), and
`SB_Init` sets: pddleft `0x40` (`:25451`), pddmid `0xc6` (`:25450`), pddright
`0x3a` (`:25449`). So modes 0–3 → `64`; modes 4–7 → `320 − 198 − 58 = 64`.
`y = 0` when `DAT_0052566c != 0` (`:25566-25571`); `FUN_0041f4e0`/`HUD_ClosePanels`
show `!=0` is the **open/visible** state (move to `y=0`), `==0` the slid-up state.

---

## Findings

### F1 — unknown player's first SCORE credits no team (LOW, disclosed residual)

`Hud_Effects_SetScore` creates an unseen player with `team = -1` and applies no
team delta (`hud_effects.c:381-390`). Retail `CL_Score` instead creates the player
with `P_SetPlayerNameSlot` and then credits the player's team field `+0x34`
(`:24583-24603`); `P_SetPlayerNameSlot` does not initialise `+0x34` (`:71128-71149`),
so a fresh BSS slot yields **team 0** and retail credits the full first delta to
team 0. The port drops that delta if `SetScore` precedes `SetPlayerTeam`.

- **Reachability:** only when a score arrives before a team is assigned for that
  id and teamplay is on. No seam message carries retail `player+0x34`
  (`hud_effects.h:365-370`; README §3 item 9), so `SetPlayerTeam` has **no
  caller** and the divergent branch is currently unreachable in the engine.
- **Status:** disclosed gap, not a silent failure. It is not stated that retail
  would credit team 0, so the note should carry that when the team source is
  wired. Suggested closure: assert `SetPlayerTeam` before scores, or have the
  creation path credit the default team, when the team payload is added.
- **Not blocking:** the delta rule itself is correct once a team is assigned
  (`hud_effects_test.c` "delta from a fresh record is the whole score").

### F2 — text composition is inert until a font is installed (INFO)

`Hud_Text_SetFont` has no engine caller; `Hud_DrawTextAtPinnedOrigins` returns 0
with `font == NULL` (`hud_text.c`), so the lane's output is unchanged by default.
Documented as open item 6 in `src/engine/hud/README.md`. Not a defect.

### F3 — tick / panel-mode / ALT-gate seams have no engine caller (INFO)

`Hud_Effects_TickCenterprint`, `Hud_Text_SetPanelMode`,
`Hud_Text_SetMultiplayer`, and the team setters have no non-test caller
(`engine_frame.c` is outside this lane). `g_alt_multiplayer` defaults 0, so even
a mode-7 panel cannot draw ALT until a caller enables it. Retail's single-player
branch draws a centred `Chat Not Available` (`SB_DrawChat :28681-28688`); the
port suppresses the ring and does not draw that string, which is a small UI seam
not listed in the README's ALT seam column (it is noted in `hud_text.h:68`).
Documented as README §3 items 7–8. The pinned behaviour is exercised by tests
only. Not a defect.

### F4 — origins are 320×200 virtual; sub-rect callers inherit render F1 (INFO, cross-lane)

`hud_text_sx/sy` scale the pinned origins with the buffer (`hud_text.c:20-21`).
Both live call sites pass the full 320×200 surface (`engine_main.c:756,930`;
`engine_frame.c:743-744,918`), so the origins land at exactly `(70,0)`, `(76,12)`,
`(69,10)` today. If a future caller passes a reduced sub-rect, the text scales
with the panels but the separate reduced-sub-rect HUD/console mismatch in
`research/notes/verification/render-present.md` **F1** would apply. Not a defect
in this lane; recorded so the note is not read as a guarantee under sub-rect
present.

### F5 — README §5's selftest count is stale (INFO, docs)

`src/engine/hud/README.md:193` still says `Result: 39 checks` for the
`hud_selftest` sections, but the current binary prints **55** `ok` lines (39 plus
the 16 draw/stat/composition checks this lane added; `make check` passes). §6.4
describes the additions without a count, so the two sections disagree. Update §5
to 55 (or scope the 39 to the pre-slice subset). No behavioural impact.

---

## Validation executed

Fresh run on the current working tree:

- `make -C src/engine/hud/tests clean && make -C src/engine/hud/tests check` →
  selftest 55 checks `PASSED (0 failures)`; `hud_player` 16; `hud_effects` 124;
  `hud_icons` 34; `hud_text` 75 checks; **0 failures**, exit 0.
- `make -C src/engine boundary` → `PAL boundary OK`, exit 0.
- `make -C src/engine -j2` → up to date, exit 0.
- Linked binary `src/engine/tnp_engine` contains
  `Hud_DrawTextAtPinnedOrigins` and `Hud_Effects_TickCenterprint` (2 symbol hits).
- `SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./src/engine/tnp_engine --frames 3`
  → exit 0 (frames 1–3 logged, main zone released).
- `git diff --check -- src/engine/hud` → exit 0.

## Scope limits

Inspected the HUD lane and only the net seam / `Hud_Draw` call sites it touches.
The concurrent `engine_frame.c`, PAL and `render/` changes (and
`research/notes/verification/render-present.md`) were read only for the call-site
and cross-lane note above; they are not re-audited here. No interactive playthrough
or Ghidra session was performed; retail claims rest on the decomp plus read-only PE
reads for the overlay-relative fields.
