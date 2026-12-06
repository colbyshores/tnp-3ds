# HUD text-window audit — chat / ALT read side

- **Verifier:** `litellm/deepseek-v4.1-flash`, variant **high**
- **Date:** 2026-12-06
- **Scope:** uncommitted `hud_effects.{c,h}`, `hud_text.{c,h}`, `hud/tests/hud_text_test.c`, `hud/README.md`
- **Method:** read-only. Decomp export `/home/coleshores/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`; **no Ghidra run**. No repo file other than this note was written.
- **Verdict: PASS WITH FINDINGS** — the pinned ring/cursor/window math and offsets are correct; findings are documentation/naming defects and one undisclosed display branch.

## Correct (verified against decomp)

**Chat (`FUN_0041f340` push 27296–27317; display `FUN_00420b50` 28611–28656)**
- 50 × 32-byte slots; flags at +0, text at +1, 30-char cap (`0x1e`), NUL after (`27306–27310`).
- Write cursor advances mod 50, then read updates iff `(read+0x12)%50 < write`, to `(write+0x20)%50` (`27311–27316`).
- Display: 19 iterations from read, **linear**, slots ≥ 50 skipped (`uVar4<0x640`, `28634`); y advances 6 **only per drawn slot** (`28645`); origin `param+0xc` both axes (`28628/28641`).
- Consequence `read` sticks at **31** after the ring wraps — verified by simulation (`n=49..60` → read 31). Port matches.
- Port's post-push write `(head+count)%50` equals retail's post-increment cursor in both the filling and full-ring cases; window accessor draws exactly `read..min(read+18,49)`.

**ALT (`FUN_0041f400` push 27353–27389; display `SB_DrawChat` 28668–28746)**
- 50 × 31-byte ring. Chunk = 31 iff remaining > 30 (`27356–27357`). Per chunk: **shift old slot s → s+1 first, then write the chunk into s** (`27359–27381`). This propagates exactly one zero/hole slot, which is always the post-push write slot.
- Free-running write cursor; read updates once per message iff `read+0x12 < write`, to `(write+0x20)%50` (`27385–27389`). Port matches.
- Display: 19 iterations, slot `(read+i)%50` (`28715`), 31 bytes copied + NUL (`28717–28724`), y += 6 (`28738`), origin `+5/+10` (`28706/28726`). Port matches; 70-byte message = 31+31+8 verified.

**Wiring / runs**
- `Hud_Draw` does **not** call `Hud_DrawText`; `Hud_DrawText` is the disclosed reachable API. Claim true.
- HUD suites: `hud_text` 52/0, `hud_effects` 89/0, `hud_icons` 34/0, `hud_player` 16/0, `hud_selftest` 0 failures — all PASS.
- `make boundary` → `PAL boundary OK` (exit 0).
- `./tnp_engine --frames 3` → exit 0.
- Map run (`--vpk ../../TC/MAPS.VPK --vpk ../../TC/TNP.VPK --map 'MAPS\COMPANY.VBM' --frames 3`) → exit 0; `collected=6282 opaque=6059 drawn=5266`, zone + 2 packs released.
- Mutation probes in `/tmp/kilo/mut` (not the repo) fail on: chat window 18→17, cursor always-update, ALT chunk 31→30, ALT no-shift, ALT read never-advance, chat DX 0. Tests do discriminate the stated core.

## Findings

**F1 — Wrong name cited (medium; new in this diff).** `README.md` §6.3 adds
`FUN_00421150 = CL_PlayNamedSound`. The body (`29034–29072`) is the **centerprint pusher**: 5-slot × 9-dword ring at `DAT_005254d0`, `strncpy ... 0x17`, `SND_Play` tail; `004211f0` is the centerprint display reading `DAT_005254d4` (`29126`) and is itself misnamed `NET_SuffixName`. The `[G]` label's anchor is only “caller set + SND_Play edge” (`29030–29032`) — exactly the weak-name case the pre-apply gate warns about. The same table already uses `FUN_00421150` as centerprint, so the parenthetical contradicts the row. Drop the `CL_PlayNamedSound` citation.

**F2 — “Separate overlay panels” is false (medium; new in this diff).** `hud_text.h` adds “Retail draws chat and ALT on separate overlay panels with separate origins.” Both `FUN_00420b50` and `SB_DrawChat` are installed on the **same** overlay `&DAT_005256d8` (`26604`, `26613`) as modes 6/7; its position is set once at `25588`. They are mutually exclusive modes of one statbar panel. The single-origin composition seam is still real (origin unpinned), but the rationale must be corrected, and a coordinator must not wire both as simultaneous panels.

**F3 — Undisclosed single-player ALT branch (medium; display divergence).** `SB_DrawChat` has `if (netgame_isMultiplayer == 0)` at `28693–28704`: it draws **“Chat Not Available”** centered (`panel_size/2`, color `0x8c000023`) and **never draws the 50×31 ring**. The port’s `Hud_DrawAlt` always draws the ring; neither the header’s seam list nor the README mentions this branch. The README’s “display draws 19 slots” is conditional on multiplayer. Disclose the branch (and/or gate the draw); it is not the console-edit seam already listed.

**F4 — Latent flags/color fidelity (low).** (a) `Hud_Effects_Reset` sets chat `flags = 0` (`hud_effects.c:448`); retail init is `0xff` (`25356`). The draw ignores flags today, so unobservable, but the stored ring is not faithful. (b) Retail colors each chat line from its flags byte (`flags<<24 | 0x22`, `28638`); the port uses one uniform `ink` and never reads `Hud_ChatLine.flags`. “Draws exactly this window” is true for the window, not for per-line color. Note or implement.

**F5 — Test claims are narrower than they read (low).** Mutations distinguish linear-vs-wrap only for reachable auto-cursor values (max 31); the scroll keys (`26819–26850`) are unported, so the distinction is unreachable. Plain-vs-mod ALT read condition is empirically equivalent across randomized chunk sequences. Removing the unwritten-slot guard passes because empty slots draw nothing. Also “cursor = write−18” is only steady state (read stays 0 until write=19). Acceptable coverage, but phrase the README accordingly.

## Residual / out of scope
- Panel origin itself remains unpinned; the overlay position formula (`25572–25588`) uses runtime width/height fields, so the conservative seam is fair — only the **two-panel** explanation is wrong.
- Centerprint expiry and its display consumer remain untraced/disclosed; not part of this change.

---

## Re-audit — 2026-12-06 (post-fix)

- **Verifier:** `litellm/deepseek-v4.1-flash`, variant **high** (same reviewer; read-only).
- **Verdict: PASS WITH FINDINGS** — F1–F4 are resolved; two minor residuals below (test isolation, stale README count/wording).

### Fix confirmation

- **F1 RESOLVED.** `README.md` §6.3 now says “`FUN_00421150` is the centerprint pusher”; the centerprint row cites display `FUN_004211f0`; no `CL_PlayNamedSound` string remains under `src/engine/hud/`. Body identity matches `29034–29072`.
- **F2 RESOLVED.** `hud_text.h:44–46` now: “Chat and ALT are mutually exclusive modes (6/7) of the SAME overlay panel; the single caller-supplied origin is the disclosed seam.” Matches `26604`/`26613` both on `&DAT_005256d8` and the single position write at `25588`; no “separate panels” claim remains.
- **F3 RESOLVED (gate safe).** `Hud_Text_SetMultiplayer` defaults 0 (`hud_text.c:66`); `Hud_DrawAlt` returns 0 when 0 (`77–78`); the test asserts suppression then enables (`hud_text_test.c:202–207`); the port does **not** invent the “Chat Not Available” text. Gate affects ALT only (`Hud_DrawText` still draws centerprint/chat, `101–105`). Static process-global, not cleared by `Hud_Effects_Reset`; no engine caller, so the current single-player engine correctly leaves ALT suppressed. The coordinator must call `SetMultiplayer(1)` when multiplayer is wired.
- **F4 RESOLVED.** Chat reset `flags = 0xff` (`hud_effects.c:448`), matching retail `25356`; per-line color is now disclosed as not applied (uniform ink, `hud_text.h:51–52`). `0xff` fits the int field; the draw ignores it.
- **F5 PARTIAL.** README test bullet still says **52 checks** (now 53) and still phrases “cursor = write−18” without the initial-ramp caveat; no explicit linear-vs-wrap/plain-vs-mod test-scope note in the README. Wording-only.

### Residuals

**R1 — Test-order coupling (low).** `test_alt_draw` sets `SetMultiplayer(1)` and never restores 0; `test_draw_text` runs after it and expects the ALT draw (`written == 6`, ALT pixel at +5/+10). Run `test_draw_text` first/alone and ALT is suppressed → 4 px and the ALT pixel check fails. Production default is safe; make the composition test self-contained (`SetMultiplayer(1)` at its start) or restore 0 at the end of `test_alt_draw`.

**R2 — README count/wording (low).** Update 52→53 and qualify “cursor = write−18” as steady state (read is 0 until write=19). `Hud_DrawText` remains a composition convenience that draws chat and ALT together when enabled; since retail modes 6/7 are exclusive, mode wiring should call `Hud_DrawChat` or `Hud_DrawAlt` rather than both.

### Re-run evidence (2026-12-06)

- `make -C src/engine/hud/tests check` → **`hud_text: 53 checks, 0 failures — PASS`**.
- `hud_effects` 89/0, `hud_icons` 34/0, `hud_player` 16/0, `hud_selftest` 0 failures — PASS.
- `make -C src/engine boundary` → `PAL boundary OK` (exit 0); `make -j4` → nothing to be done (exit 0).
- `./tnp_engine --frames 3` → exit 0.
- Map run (`--vpk ../../TC/MAPS.VPK --vpk ../../TC/TNP.VPK --map 'MAPS\COMPANY.VBM' --frames 3`) → exit 0; `drawn=5266`, zone + 2 packs released.
- No source files were modified during this re-audit; only this note was appended.
