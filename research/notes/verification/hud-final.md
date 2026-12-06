# HUD final audit — stat wiring, text-window claims, runs

- **Verifier:** `litellm/deepseek-v4.1-flash`, variant **high** (adversarial; independent of the drafter)
- **Date:** 2026-12-06
- **Scope:** read-only audit of the final post-audit HUD/camera claims at HEAD `2fd05d5`.
- **Method:** source read + HUD/engine/boundary/headless runs. **No Ghidra.** Only this file was written.
- **Working tree before/after:** pre-existing `M research/notes/verification/pal-present-gate.md` and untracked `research/notes/verification/camera-final.md`; left untouched.
- **Verdict: PASS WITH FINDINGS** — all HUD stat/text claims check out; findings are two out-of-lane documentation defects plus one advisory wiring sentence.

## Claim checks (all PASS unless listed as a finding)

| Claim | Evidence | Result |
|---|---|---|
| `engine_frame` copies `NetStatState` stats 1–4 into `Hud_State.stats` | `engine_frame.c:839-840` (`st.stats[0..3] = ss->stats[0..3]`), then `Hud_Draw` at `:844`. `net/stat.h` pins `stats[4]` as the four client stat shorts (0x2); `hud.h:135` names them client stat[1..4]. `ss==NULL` falls back to `Hud_FromPlayer`, which zero-inits all four (`hud_player.c:47-50`) before reading entity `+0xf4/f8/fc/0x100` (`:64-67`). | Correct |
| `engine_main --hud` zeros all four | `engine_main.c:926-930` (`st.stats[0]=...=st.stats[3]=0`). | Correct |
| `FUN_0041d290` reads all four for presence icons, numeric layout unpinned | `README.md:205-206`, `hud.h:137-143`, `hud.h:237-247`. `Hud_DrawStatShorts` draws at a disclosed placeholder; `Hud_Draw` (`hud.c:253-276`) reads only health/ammo/armor, not `stats[]`. | Correct |
| `FUN_00421150` is the centerprint pusher, not `CL_PlayNamedSound` | `README.md:217` (“`FUN_00421150` is the centerprint pusher”), ring row `:220`; no `CL_PlayNamedSound` remains under `src/engine/hud/`. Body identity matches `hud-text-window.md` F1 (`29034-29072`). See **F1** for the stale ledger row. | Correct in HUD docs |
| Chat and ALT are modes 6/7 of one panel | `hud_text.h:44-46`: “mutually exclusive modes (6/7) of the SAME overlay panel; the single caller-supplied origin is the disclosed seam.” | Correct |
| ALT single-player suppression defaults via `Hud_Text_SetMultiplayer` | `hud_text.c:66-67` (`g_alt_multiplayer = 0` static default), `:77-78` (`Hud_DrawAlt` returns 0 when off); documented `hud_text.h:49-50,109-111`. | Correct |
| Chat flags reset to `0xff` | `hud_effects.c:448` (`g_chat[i].flags = 0xff`), matching retail `25356`. | Correct |
| Per-line color is uniform | `hud_text.h:51-52` discloses retail flags-derived color vs one uniform port `ink`; `hud_text.c` passes a single `ink` to every `Text_Draw`. | Correct |
| Camera entity origin comment present | `engine_frame.c:403-405` writes the camera entity origin each frame, but no adjacent/header comment documents it (header `:18-56` and `camera_actor_step` cover angles/CLACTORS only). See **F2**. | Not met |

## Findings

**F1 — Stale name-ledger row (low; out of HUD lane).** Tracked `research/notes/names/hotpath.csv:169` still reads `00421150,CL_PlayNamedSound,G,... (Tier 4)`, contradicting `README.md:217` / `hud-text-window.md` F1, which establish `00421150` as the centerprint pusher. The HUD lane is clean; the ledger correction is a coordinator serial apply, not this read-only audit.

**F2 — Camera-origin documentation gap (low; camera lane).** The per-frame write at `engine_frame.c:403-405` has no comment, and tracked `research/notes/verification/camera-actor-record.md:256` is stale: “Camera entity origin is set once at spawn. It is not updated as the player moves.” That is contradicted by `cd58467` / HEAD and by `camera-final.md` F-1/F-3. No behavioral defect; the claimed “origin comment is present” is false as written.

**F3 — Advisory wiring sentence (low; pre-existing R2).** `README.md` still says the coordinator “wires `Hud_DrawText` once the overlay layout is pinned”; `Hud_DrawText` draws chat and ALT together, while `hud_text.h:44-46` pins them as exclusive modes 6/7. No engine caller uses `Hud_DrawText`, so nothing is miswired today; mode wiring should call `Hud_DrawChat` *or* `Hud_DrawAlt`. (R2's count/wording items are otherwise fixed: README says 53 checks and qualifies the cursor as steady state.)

## Test-order independence

Self-contained: `test_centerprint_draw`/`test_chat_draw` each call `Hud_Effects_Reset`; `test_alt_draw` sets `SetMultiplayer(1)` at entry and restores 0 at exit (`hud_text_test.c:200-209,281`); `test_draw_text` sets 1 and restores 0 (`:291,314`). No suite relies on a predecessor's global state.

## Runs (2026-12-06)

| Check | Result |
|---|---|
| `make -C src/engine/hud/tests check` | `hud_selftest` PASSED (0 failures); `hud_player` 16/0; `hud_effects` 89/0; `hud_icons` 34/0; `hud_text` **53/0** — all PASS |
| `make -C src/engine` | nothing to be done, exit 0 |
| `make -C src/engine boundary` | `PAL boundary OK`, exit 0 |
| `./tnp_engine --frames 3` | 3 frames, exit 0 |
| Map run (`--vpk ../../TC/MAPS.VPK --vpk ../../TC/TNP.VPK --map 'MAPS\COMPANY.VBM' --frames 3`) | exit 0; `collected=6282 opaque=6059 drawn=5266 sprites=3`; zone + 2 packs released |

No source or test file was modified during this audit; only this note was written.
