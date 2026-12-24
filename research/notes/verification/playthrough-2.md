# Verification: playthrough-2 (adversarial audit)

Model: `litellm/deepseek-v4.1-flash` (deepseek-v4.1-flash)
Mode: read-only audit of an isolated copy. I created only this file; I did not build the game, run the engine, or edit any other file.

## Knowledge-base lookup (per project policy)
- Obsidian MCP was exposed: `obsidian_search_notes` for `playthrough bot nav keys-only replay` returned 0 notes.
- Cognee MCP was exposed: `cognee_recall` failed with `ECONNRESET`, so graph search was not available.
- Disk fallback `/mnt/nas/Vaults/port-docs` was searched read-only for `playthrough`, `keys-only`, `Nav_BrushGap`, `0x461700`, `0x45eee0`, `32.5`. No note for this playthrough/verification subject exists there; the only hits are unrelated projects/patterns. This was a degraded lookup (Cognee unavailable), not a claim that Cognee was checked.

## Scope and evidence actually read
- `evidence/change.diff` (all 375 lines), `evidence/replays.txt` (3 lines).
- `tools/playthrough/README.md` (all 190 lines), `play.py` (all 103), `nav.h` (all 67), `nav.c`, `bot.c` (relevant functions and all changed hunks; all statics scanned), all 4 `routes/*.keys` (header + regex scan + distinct key scan).
- `src/engine/engine_script.c`, `engine_script.h`, `engine_main.c` option parsing/order, `config/config.c` (`user_settings`), `engine_subsystems.c` (`Engine_HandleKey`, SCRIPTS summary, userdef load), `input/bind.c`, `engine_frame.c` clock comments, `world/world.c`, `pcode/vm.h`, `map/map.h`, `world/world_collide.[ch]`.
- Decompiled original `evidence/tnp_decompiled.c`: `FUN_00461700` (0x461700), `FUN_0045eee0`, `FUN_0045ec80`, `FUN_0045f130`, `FUN_00460430` (0x460430), `FUN_00460820` (0x460820), block/step setup at `0x46d4xx` (line 96271).
- `research/notes/names/physics.csv`, `map.csv`, `research/notes/analysis/physics-collision.md`, `map-geometry.md`.

---

## Findings

### F1 — MEDIUM — `Nav_BrushGap` returns distance-to-boundary, not 0, for a point deep inside a closed brush; `by_brush` and the new `brush_log` filter then miss it
- Where: `tools/playthrough/nav.c:563-576` (especially 563-574); callers `tools/playthrough/bot.c:667-668` (`brush_log`) and `tools/playthrough/bot.c:1040-1045` (`by_brush`).
- The function comment says “0 when the middle is in the brush”, and `by_brush` claims “Does a brush touch us?”. But for an axis-aligned closed polyobj, a point strictly inside has:
  - floors/ceilings skipped by the z bracket (`f->maxs[2] <= p[2]` / `f->mins[2] >= p[2]+height`), and
  - vertical side faces measured by `slab_distance`, which returns the planar distance to the side wall (a positive number), not an interior/signed distance.
- Concrete failing input: a 200x200x400 polyobj (mins -100,-100,0; maxs 100,100,400) containing the player at (0,0,100), feet z=100, height=64, radius=16. Floor at z=0 is skipped (`0 <= 100`), ceiling at z=400 is skipped (`400 >= 164`), all four side faces give `slab_distance = 100`. `Nav_BrushGap` returns 100. Then:
  - `by_brush`: `100 < 16 + 4` is false → returns 0 (“no brush”), so the new damage step-back in `driver` (`bot.c:1159`) does not trigger exactly when the player is deepest inside the brush.
  - `brush_log`: prior AABB depth `d` is about 100, but `d = fminf(100, r - 100)` with `r = 0.7*radius = 11.2` becomes -88.8; the `d > 6.0f` test fails and the `INSIDE` report is suppressed. Before this change the old code (diff lines 120-128) would have reported deep 100 in this case.
- Evidence looked at: `nav.c:120-170` (`slab_distance`/`in_plan`), `nav.c:563-576`, `bot.c:637-677`, `bot.c:1040-1046`; `evidence/change.diff:124-127,169-175`. This is a regression in the new filter, not a guess about a particular map asset.

### F2 — LOW/MEDIUM — `Nav_BrushGap` horizontal-face shortcut ignores the face's z at (x,y): slanted faces cause false “touching/inside”
- Where: `tools/playthrough/nav.c:572`.
- `fabsf(nz(f)) > 0.7f && in_plan(f, p[0], p[1]) ? 0.0f : slab_distance(...)` returns 0 whenever the point projects inside the face polygon, without checking whether the face plane at (x,y) lies in `[p[2], p[2]+height]`. The only z guard is the face's whole AABB (`f->mins[2]`, `f->maxs[2]`) overlapping the cylinder range.
- Concrete failing input: a slanted face with normal z = 0.9 whose vertices span z = 0..300 and whose xy projection contains the player at feet z=250, height=64. The AABB test passes (`mins[2]=0 < 314`, `maxs[2]=300 > 250`), `in_plan` is true, so the function returns 0 even if the face's plane z at that (x,y) is 50 (far below the feet). `slab_distance` (which clips to z0..z1) would have returned the correct nonzero distance.
- Consequences: `by_brush` can return true next to a ramp far below/above the body (spurious `steps back` at `bot.c:1159`), and `brush_log` can emit false `INSIDE` lines because `d = fminf(d, r - 0)` can be `r = 0.7*radius` (>6 for radius ≥ 9). Severity LOW-MEDIUM: behavior/diagnostic false positives, no memory error.

### F3 — MEDIUM — `play.py` does not reject an attempt with nonzero script faults; it only prints a warning and can select/copy the route
- Where: `tools/playthrough/play.py:53`, `61-67`, `90-95`.
- `faults = re.findall(r'faults=(\d+)', text)`; if `faults and faults[-1] != '0'` it prints `SCRIPT FAULTS N` but does not return failure. Acceptance at 63 is only `if rc != 0 or not end:`. With `rc == 0` and a `BOT f... step N (line M end) hp=...` line, it returns the score at 66-67, and the caller copies `stem.keys` to `route.keys` at 95.
- Concrete failing run: bot completes the plan (prints `PLAN DONE` and exits 0), but the engine’s shutdown summary line (`engine_subsystems.c:923-931`) reports `SCRIPTS: ... faults=7`. `attempt()` prints `SCRIPT FAULTS 7` at line 62, then falls through to `return (int(hp), -int(frame), level), stem, ''` at 67. That run is accepted as an attempt and, if best, installed as the proof route even though scripts faulted during it.
- Evidence: `play.py:53-67,83-95`; `engine_subsystems.c:914-931` (final `faults=` is `st->faults`, cumulative); README lines 19 and 40 say the log's last lines give script faults. No `faults` value is checked in the route acceptance test. Note also that `faults` absent (`[]`) is accepted because the `if` is skipped.

### F4 — LOW — `play.py` treats a timeout (`rc=-1`) as “died in the shutdown (signal 1)” and converts it to success if the log already has the right strings
- Where: `tools/playthrough/play.py:44-52`.
- `TimeoutExpired` sets `rc = -1` (line 47), which is not a signal. If the log already contains an `end` match, `PLAN DONE`, and `SCRIPTS: live=` before the bot hangs during shutdown, line 50 matches, prints `died in the shutdown (signal 1)`, and sets `rc = 0` (line 52). The attempt is then accepted as healthy. Even for real signals, the condition accepts any signal (SIGSEGV/SIGABRT/SIGKILL), not only a clean `Engine_RequestQuit` shutdown; the comment at 52 assumes the record is whole because it flushes every frame, but the tool cannot tell a post-`PLAN DONE` hang/crash from a normal quit.
- Concrete interleaving: bot prints `PLAN DONE` and `Engine_RequestQuit()` at `bot.c:1096-1097`; engine logs `SCRIPTS: live=...`; then shutdown hangs until `subprocess.run(timeout=...)` kills it → `rc=-1` → line 50 accepts it as `rc=0`, reporting signal 1. For a timeout, killing the process is not evidence of a clean engine shutdown.
- Severity LOW-MEDIUM; mainly an acceptance/misreporting hole, contingent on log ordering.

### F5 — MEDIUM (evidence gap) — The fourth recording, `ending_recruit_flics.keys`, has no replay proof in `evidence/replays.txt`
- Where: `evidence/replays.txt:1-3`; `tools/playthrough/README.md:92-94`; `tools/playthrough/routes/ending_recruit_flics.keys:1`.
- `replays.txt` contains only `mission_sewer`, `river_mall`, and `ending_recruit`. The README claims `ending_recruit_flics.keys` is a second ending run with `--flics --frames 80000`, 37 min of game time, and requires packs with `TNP/AVIS`. There is no coordinator replay line for it (no `frames=80000 levels=... runtime_errors=...` / md5), so this recording and its claims are unverified by the supplied evidence. The task statement says four new recordings and replays of the recordings; one replay is absent.

### F6 — LOW — `bounce` does not actually check/travel to TX/TY before declaring success; airborne steering reverses below Z+2
- Where: `tools/playthrough/bot.c:759-766`; README `tools/playthrough/README.md:65` (“jump on the trampoline at X Y until he is over the floor at height Z, then across to TX TY”).
- Line 762: `if (stands && fabsf(g_me[2] - s->v[4]) < 24.0f) { say("is up"); next(); return; }` declares success on height alone, with no distance check to `s->v[2], s->v[3]`.
- Concrete input: a landing on any floor whose z is in `(Z-24, Z+24)` at distance >8 from TX/TY advances the plan immediately; it never moves “across to TX TY”. Also, while airborne, line 764 only steers toward TX/TY when `g_me[2] > Z + 2.0f`; once descending to `Z+2` or below, control falls through to line 765 and `if (d2 > 8.0f) go(atan2f(dy,dx), ...)` steers back toward the *trampoline* (X,Y), not the target. Whether the actual MALL landing floor has any conflicting z≈480 spot and whether this reversal matters is unverified without map data; the mismatch with the README wording is definite. Evidence that the route still works: `replays.txt:2` `river_mall` reaches TRANSIT (`levels=11`), so the implementation succeeded for the recorded run despite the wording/logic gap.

### F7 — LOW — `fetch` radius change can stall at 28 units and contradicts its own comment (35)
- Where: `tools/playthrough/bot.c:828`; comment changed in `evidence/change.diff:150-151`.
- The new ternary passes `28.0f` when `g_still > 40 || (g_since > 60 && g_wayn == 0)`, while the comment says `close to a wall: 35 is near enough`. `walk` returns 1 as soon as `d <= r && |dz| <= zr` (`bot.c:251`), and `fetch` ignores that return value; it never advances `next()` on arrival, it relies on the item becoming picked up. If an item can be collected only at <28 units (pickup radius unverified), the bot will stop moving at 28 and sit until `g_since > 900` → `fail("cannot get this")` (`bot.c:825-828`). The old radius was 6, which would keep walking closer. Marking pickup-radius premise as unverified; the code/comment mismatch (28 vs 35) is certain.

### F8 — LOW — `global` step ignores the value tag and can perform UB float-to-int conversion on plan input
- Where: `tools/playthrough/bot.c:966-968`; README `tools/playthrough/README.md:71`.
- The expression reads `globals[(int)s->v[0] & 255].v.i` without checking `PcodeValue.tag` (`pcode/vm.h:98-107`: union has int/float/pointer/code). Concrete input: if global N holds float `1.0f`, the step prints `1065353216` (the int view of the float bits), not `1`; if it holds a string, it prints the low 32 bits of a pointer. Also `(int)s->v[0]` is a C float→int conversion with UB for NaN/inf/out-of-range values (e.g. plan line `global 1e30`, only if someone edits a plan), before masking to 0..255. Bounds are otherwise safe because `PC_GLOBALS_MAX == 256` (`vm.h:35,167`) and the mask is `&255`; no plan in the tree uses `global`, and none of the four recordings contains a `global` line (so this does not affect the evidence routes).

### F9 — LOW — `wait N 0` behaves like `wait N 1` despite README saying “with 1, without fighting”
- Where: `tools/playthrough/bot.c:750-752` (`if (s->nv < 2 && busy()) return;`), README `tools/playthrough/README.md:66`.
- Any second numeric argument (including `0`) sets `nv >= 2` and skips `busy()`, so `wait 40 0` disables fighting even though the documented meaning of the second argument is `1`. No plan in `plans/` uses `wait N 0` (checked), so this is a documentation/parser edge case rather than a route failure.

---

## Checked and found right

### (1) Keys-only / what the bot may do / recording contents
- `EngineScript_KeysOnly` (`src/engine/engine_script.c:152-179`) refuses `g_other != 0` and `g_count == 0`, and `parse_line` (`:95-128`) tracks `g_other` for any first non-key directive (comments/blank excepted); key lines require `down|up` plus a known key (`is_key_line`, `key_named`, `:41-58,81-84`). `EngineScript_Load` marks lines >255 chars not starting with `#` as `g_other` (`:197-209`), and `Engine_Main` calls `EngineScript_KeysOnly` before `PAL_Init` (`engine_main.c:817-818`). So `warp`, `cmd`, `shot`, `state`, `list`, `eye`, `tap` cannot execute in a keys-only script.
- `EngineScript_KeysOptions` (`engine_script.c:130-150`) restricts command-line options to the allowlist; `--keys-only` rejects unknown args, `+command` args, etc. (values of allowed options are skipped; option parser later rejects invalid values). `Config_Load` sets `user_settings = 0` for `--script` (`config/config.c:263,287`), so default bindings and no user settings are used, matching README lines 21-26.
- Keys-only does **not** refuse `f6`/`f8` (quicksave/quickload); it counts them and logs `KEYS: ... quicksave pressed N quickload M` (`engine_script.c:169-177`). This is deliberate per `engine_script.h:25-31` (“A player can do that, so it is allowed”). All four `.keys` files contain **zero** `f6`/`f8`, zero `esc`, zero backquote/tilde, and zero non-`down`/`up`/comment lines. Distinct key tokens across all four: `w s a d left right shift ctrl space e enter ] 0 1 2 3 4 5 6 7 8 9 a c d f x` (no `f6`, `f8`, `esc`, `tab`, `[` etc. beyond those listed; `f` = useitem, `c` = +down, `x` = +up, numbers = impulse 1..10 per default bind `bind.c:49-84`). My regex scan over all lines found 0 bad lines, and all four files end with a newline.
- Bot key table (`bot.c:60-71`) has no F6/F8/Escape/backquote; `keys_send` writes only `down`/`up` lines with those names (`bot.c:76-88`); `prefix_load` ignores any non-down/up line and unknown keys (`bot.c:1018-1034`). The only other record writer is `shot` (`bot.c:929`, `bot.c:1176`), which `play.py:91-94` rejects (and `play.py` route regex rejects any non-`\d+ (down|up) \S+\n`). No bot code writes entities/variables/console commands/saves: grep of `bot.c` shows reads via `Entity_Get*`, `Engine_*` queries, `Engine_HandleKey`, `Engine_RequestQuit` (documented quit), `raise(SIGTRAP)` only with `--trap`; `nav.c` has no mutation calls. The `global` step only prints; no save/load calls.
- `Engine_HandleKey` (`engine_subsystems.c:1959-2025`) sends keys to Input only (plus menu/PDD/escape handling); `Input_RunBinding` (`input.c:350-356`) runs default binds; no console key is in `key_named`, and `Bind_Default` has quicksave/quickload only on F6/F8. So a recording cannot reach console/quicksave/quickload except by containing F6/F8, which it does not; even then keys-only logs the counts. No unseen cheat channel found.

### (2) README claims vs code/plans
- `--frames`: README line 14 `64500` = header of `ending_recruit.keys:1`; `mission_sewer.keys:1` `23300` = README line 96 and `replays.txt:1`; `river_mall.keys:1` `65400` = README line 125 and `replays.txt:2`; `ending_recruit_flics.keys:1` `--flics --frames 80000` = README line 93 (but no replay line, F5).
- Commit: all four route headers say `Recorded on commit bb848aa`; README lines 83, 92, 96, 125 rely on that. I cannot verify the commit ID itself because this isolated copy is not a git repo (environment says not a git repo); I verified the four headers agree with README. Marked unverified, not a finding.
- Plan lists in README lines 86-90 and 129-130 all exist in `tools/playthrough/plans/` (checked every name; `plans/hard/MCC.plan` exists, matching line 83-84); `MCC_MAJOR`, `ILABS_PROVING`, `MISSION_CATHEDRA`, `COMPANY_END`, etc. present. `SEWER_NUCLEAR.plan` exists and exits NUCLEAR (README line 98-99).
- Frame/minute arithmetic at 30 steps/s: 64500 frames = 35m50s of script frames; 63784 (last key) = 35m26s; README’s 35m35s is plausible as game time because `World_Time` excludes paused/menu frames (`engine_frame.c:26-35` says game time excludes menu/exit/help; fixed step 1/30; loading/first frames have special step), and the `end` step waits at the menu. 65400 frames = 36m20s; README 36 min fits game clock ≤ frame time. 23300 frames = 12m57s (no minute claim). 80000 frames = 44m27s wall; README 37 min game time is plausible only if movies/ending pause game time; no replay proof (F5). No arithmetic contradiction found once game-time semantics are accounted for.
- Replay level counts: `replays.txt` `mission_sewer levels=12`, `river_mall levels=11`, `ending_recruit levels=18`. Counting distinct level names reached by the README plan sequences gives 12 (COMPANY, PRISON, MDEPOT, MCC, BAMC, ZOO, NUCLEAR, CAMPUS, TRANSIT, DOWNTOWN, MISSION, SEWER), 11 (COMPANY, PRISON, MDEPOT, MCC, BAMC, ZOO, NUCLEAR, CAMPUS, RIVER, MALL, TRANSIT), and 17 named levels plus the ending (`co_End`/menu) = 18. Consistent.
- Step-name/argument checks: `bounce` code args `s->v[0..4]` = X,Y,TX,TY,Z and plan `bounce -100 -1473 130 -1473 480` matches README line 65; `global N` prints global `s->v[0] & 255`; `wait N [1]` behavior matches docs for `1` (except `0`, F9); `enter NAME G [N]` maps `s->v[0]` to G and `s->v[1]` to N (`bot.c:713-720`); `straight/leap`, `glide`, `drive`, `shoot`, `hold` signatures match the table. Plans changed in the diff are consistent with README (RIVER_MALL out/in, MALL_TRANSIT bounce, NUCLEAR_PUMP med station, COMPANY_END selector, MISSION_CATHEDRA use, ILABS_PROVING wait 40 1).
- README line 18 `LEVEL: started COMPANY` / `LEVEL: entered NAME`: `engine_level.c:162-167,846,875` emits `note("entered ",...)` and `note("started ",...)`; verified. README line 20 “no warp, no cmd”: verified by keys-only parser.

### (3) bot.c / nav.c memory/state review (specifics requested)
- **Out-of-bounds**: `Nav_BrushGap` itself does not bounds-check `poly` or `po->startFace+k`, but both callers do: `brush_log` skips `pi <0 || pi >= map->polyobjCount` before the call (`bot.c:651`, and `pi` is validated against `Engine_Map()` which is `g_nav.map` in the verbose/prefix paths), and `by_brush` loops `pi < polyobjCount && pi < 2048` with `polySlot[2048]` (`bot.c:1043-1044`, `nav.h:35`). `global` masks to 255 into `globals[256]` (`vm.h:35,167`), safe for ordinary values (float→int UB noted F8). No OOB found in changed code; the unchecked API boundary in `Nav_BrushGap` is a robustness note, not an exercised failing input.
- **Division by zero**: checked `Nav_BrushGap`→`slab_distance` (`nav.c:120-153`): `t = l > 0 ? .../l : 0` guards l; clipping `dp/(dp-dq)` only when sign differs; `in_plan` denominator `q->y-p->y` only when y straddles; `nz` no division. `bounce` uses `hypotf`/`atan2f` (safe at 0). No division by zero found. `height_at` divides by normal z but is not called by Nav_BrushGap; existing callers guard planes. 
- **Uninitialised**: `Nav_BrushGap` initializes `best = 1e9f`, computes `d` per accepted face; `by_brush` and `brush_log` initialize locals; `bounce` uses `s->v[0..4]` zeroed by `plan_load`'s `memset(s,0,...)` (`bot.c:587-589`), so even a short plan line is defined (though semantically bad). No uninitialised use in changed paths. `global`'s `.v.i` on a PCV_FLOAT/STRING/void is type-confusion/union misuse rather than uninitialised memory (globals zeroed by `World_Init`/`PcodeVm_Init`), noted F8.
- **Wrong static state after a level change**: new code adds no new `static` locals; `by_brush` and `Nav_BrushGap` are stateless. `g_nav.map`/`pool`/`world` are refreshed in `on_level`→`Nav_Load` (`bot.c:1002-1007`), and `Nav_Frame` clears all 2048 `polySlot` entries every frame (`nav.c:86`); `by_brush` is only called after `Nav_Frame` and after the `g_self<0 || Engine_Map()==NULL` early return (`bot.c:1111-1118,1159`). `brush_log`'s pre-existing statics (`was/since/deep`) can carry across levels, but its new `Nav_BrushGap` call only uses `g_nav.map`; in the `--prefix` verbose path `g_nav.map` is explicitly updated (`bot.c:1068-1069`). Existing `g_still` is not reset in `on_level` (only in `next()`), which matters slightly more now because the new fetch condition reads `g_still` (F7 context), but every normal exit/enter/teleport step calls `next()`; no new definite stale-state bug found. `g_nav.low` (existing) also persists across levels if a plan leaves crouch on; no plan does (PROVING_COLOSSUS resets `crouch 0`).
- **Nav_BrushGap / by_brush**: correctness problems F1/F2; bounds and math otherwise checked. `by_brush` compares gap to `radius+4` and only runs when the player has been stationary and lost ≥12 hp with a path active (`bot.c:1159`), so false positives/negatives only affect the step-back heuristic. `brush_log`'s new filter uses `r = 0.7*radius` and `r-gap`, which is only meaningful if `gap` is a surface distance from the centerline; for interior points it is not (F1).
- **New fight branch in `walk`** (`bot.c:311-316`): declared `arm_for` matches definition (`bot.c:243,394`); `b` is nonnegative and from `Nav_Blocked`, `hostile(b)` validates live/solid/health; `Entity_Health(ent(b))` safe. It fires only when `g_fight==0` and a hostile blocks a waypoint within 90 (`bot.c:290-316`), calls `face`, sets CTRL, resets `g_still`, returns 0. No OOB/div0/uninit found. Behavioral note (not proven bug): because it resets `g_still` every frame, an immortal/unshootable hostile in the way prevents the old jump/avoid/timeout path and can hold the step until the 5400-frame fail (`bot.c:1165`); also `arm_for` gets fixed distance 60.0 rather than actual distance. Not observed in routes.
- **`bounce`**: args index within `v[6]`, no div0/uninit; F6 records the success-condition/README mismatch and steering reversal. `g_me[2] > 0.0f` as a jump precondition assumes the trampoline floor z > 0; if a map had floor z <= 0 this would never tap Space, but `river_mall` replay reaching TRANSIT shows the target map satisfies it; other maps unverified.

### (4) play.py acceptance
- Verified the chosen-key regex (`play.py:91-94`) rejects any non-`down`/`up` line, including `shot` lines the bot can write with `--shots`/`shot` step; all four route files pass that regex (0 bad lines; trailing newline present). Verified `odd` check runs before `shutil.copy` (95).
- Verified `rc != 0 or not end` rejects ordinary failure (`bot.c` returns `g_failed` nonzero; `fail()` prints FAILED and quits), and `a.enough` default 500 chooses max health from `end[-1]`; score uses health, then earlier frame, then level. Problems found: nonzero `faults` not rejected (F3); timeout/signal coercion (F4). `--resume` only replays down/up lines accepted by `prefix_load`, so a non-key prefix line cannot enter the new record.

### (5) Original constants
- `32.5`: confirmed as an original constant: `evidence/tnp_decompiled.c:96271` sets block/actor field `+0x3c` (`param_2[0xf]`) to `0x42020000` = 32.5 when `uVar2 & 0x400` (the `WC_F_STEPS` flag, `src/engine/world/world_collide.h:40`), and `FUN_00461700` uses that step value (`param_1[0xf]`, `evidence/tnp_decompiled.c:88718ff`). `src/engine/world/world_collide.c:5` documents the mover lifting by step height. So README line 140’s `(32.5)` is consistent with the original and the port’s step model.
- `0x461700`: confirmed in research notes as `PH_TraceHull`, main move/clip resolver (`research/notes/names/physics.csv:30`, `map.csv:27`, `map-geometry.md:445`, `physics-collision.md:211`), and in `world_collide.c:5` as move mode 1; `FUN_00461700` in the decompile matches. Good.
- `0x45eee0`: confirmed address/name as `PH_ClipPointSweepToFace` (`physics.csv:16`, `physics-collision.md:341`), a hull/point-sweep face test; decompiled `FUN_0045eee0` at line 86989. The README line 140 citation for “falling or rising into a field is not noticed” is only partially supported: the decompiled vertical sweep `FUN_00460820` (0x460820, called from `FUN_00461700` at line 88835) **also** enumerates trigger actors (`piVar5[0x2f]`, `piVar5[0x32]`) and calls `FUN_0045f130` on their faces (`evidence/tnp_decompiled.c:88185-88200`). Whether trigger faces are skipped by their normals/map authoring is map-dependent and not shown in the tree; I therefore mark the “falling or rising … not noticed” explanation as **unverified**, not confirmed, and the citation to 0x45eee0 alone is incomplete/possibly misleading.
- `0x9285` (`player_ai`), “2.5 times the speed … at most 1500” (README line 141, MALL_TRANSIT.plan:3-4): **unverified** — not present in `research/notes` (searched all notes) or in `evidence/tnp_decompiled.c`; `SCRIPTS.RPC` is binary and no script disassembly is provided. Not reported as false, only unsubstantiated by available evidence.

---

## Guesses / unverified (not counted as confirmed findings)
- The exact map geometry at MALL_TRANSIT (whether another floor exists at z≈480 near the landing point, and whether `z>0` always holds at the trampoline): unverified; F6/F7 premises marked accordingly.
- Item pickup radius for F7 and whether any recorded run actually traversed the fetch 28-unit path: unverified (needs engine/run).
- Whether `ending_recruit_flics` replays cleanly and reaches the ending/menu with AVIS packs: unverified, no replay line (F5).
- Commit `bb848aa` identity: unverified (no git repo in this isolate).
- `FUN_00460820` trigger-face normal handling for the RIVER_MALL field: unverified without map face data; kept as a documentation caveat, not a code finding.

---

## Resolution (coordinator, 2026-12-23)

| Finding | Answer |
|---|---|
| F1, F2, F4, F6 to F9 | Valid as readings of the bot's tools. Under work; they cannot change a recording that is already made |
| F3 | Valid, under work. The four recordings were checked for `faults=0` by hand and by replay |
| F5 | Settled: `ending_recruit_flics.keys` replayed on a clean export of `8650fa3`, address and undefined-behaviour checks on: 66,097 frame lines, six end movies in full, `faults=0`, frame lines as recorded |
| "Falling or rising into a field is not noticed" | Confirmed. `0x45eee0` and `0x45f130` pass over every face with flag 0x800, and over those with 0x10000 unless the actor may see them; only the sweep `0x45fec0` records such a face. The port has the same test (`world_collide.c`, `face_open`) |

`ending_recruit.keys` was replayed with the same checks: 64,500 frame lines as recorded, no error. The other two on an `-O2` build, as recorded.

## Resolution of the tool findings (bot agent; checked in playthrough-3.md)

By the author of the tool, not an audit. Files: `handover/tool/`, tests: `handover/evidence/`. Engine: commits bb848aa and 8650fa3.

| finding | answer | evidence |
|---|---|---|
| F1 `Nav_BrushGap` inside a closed brush | **Right, and worse than rated.** Fixed: when no face crosses the axis, the solid is found by counting the faces along an axis with their sign, both ways (`in_brush`); one axis of three is enough, because 187 of the 1460 brushes are not closed. Both comments (nav.c, nav.h) now say what the function returns. | `nav_gap_test.c`, all 23 maps, 292000 places, against the solid angle of the brush: inside but gap > 0 was 18177 of 18476, now 0. The audit's box: 100, now 0. |
| F1, consequence | My earlier statement that nobody was ever inside a moving brush rested on the wrong function. Checked again with the new one. | All four Recruit routes: 0 `INSIDE`. The test does get asked: 1174 candidates on the main route and 1184 on the movie route pass the box test; the nearest brush on the main route is 34 units from the axis, on the movie route 48. SEWER and RIVER/MALL: 0 `INSIDE`, candidates not counted. |
| F2 slanted faces | **Right.** The shortcut is gone; the polygon cut to the body's height gives the distance. | Same test: gap 0 although outside was 1506, now 0. Made case 0, now 66.67. 19384 places closer than 1 unit to a face are left out, since corners and plane of a face differ there (180 of 126702 corners by more than 1 unit); so are 21736 at brushes that are not closed. |
| F3 script faults accepted | **Right.** An attempt is refused unless its last `faults=` is there and 0. | `play_refuses_test.sh`: 7 stand-in bots, all as wanted; the old play.py took 5 of the 6 bad ones. The handed-over recordings all replay with faults=0. |
| F4 timeout taken for a signal | **Right.** Only exit code 0 counts now: timeout, signal and any other code are refused, also after `PLAN DONE`. | Same test (`timeout`, `crash`, `rc3`). |
| F5 no replay of the movie route | Settled by the coordinator. | 66097 frame lines, md5 72c1547defce3f3d3089cbc3980e1176; mine are the same on both commits. |
| F6 `bounce` | **Right.** Done only when he stands at height Z within 24 of TX TY; from there he walks across. Falling, he keeps to TX TY until 24 under Z, then goes back to the trampoline. README says so. | `MALL_TRANSIT` played again from the start of MALL: first attempt, TRANSIT, health 998. |
| F7 `fetch` | **Right about the comment, and he could have stopped short.** Where no way leads up to the item he now goes the last 28 units straight at it. | `COLOSSUS_TRANSIT` (fetches the Dome Device) played again: second attempt, TRANSIT, health 999; the first died in the fight before it. Not shown: that this run needed the straight stretch. |
| F8 `global` | **Right.** Prints by type; a number outside 0 to 255 fails the step. | `global 129` prints `0 (tag 1)`; `global 1e30`: `FAILED: no such global`. |
| F9 `wait N 0` | **Right.** 0 is now the same as no second number. | Read, and a plan with both forms runs. No plan uses it, so the difference in a fight is not tested. |
| field at RIVER's plank | README names 0x45f130 too, and the sweep 0x45fec0. | Flag tests (0x800, 0x10000) read in the decompiled 0x45eee0 and 0x45f130; for 0x45fec0 I rely on the coordinator. |
| trampoline, 2.5 and 1500 | Source given in README and plan. | `player_ai` in SCRIPTS.RPC: key `trampoline` 0x9285, times 2.5 at 0x9295, limit 1500 at 0x929f to 0x92a8. |

Found besides: after a teleporter the bot still went for an item on the other side and gave up with "no way" (PRISON on Commando, attempt 12). It now drops the item. COMPANY and PRISON on Recruit played with the final bot; that very case was not repeated.

Left as it is: the audit's side note that a hostile who cannot be shot, standing in the way with `fight 0`, holds the bot until the step's time limit. The attempt then fails; nothing wrong is accepted.
