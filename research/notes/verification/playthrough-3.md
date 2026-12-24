# Verification: playthrough-3 (adversarial audit)

Model: `litellm/deepseek-v4.1-flash` (deepseek-v4.1-flash)
Mode: read-only audit of an isolated copy. I created only this file; I did not build the game, run the engine, or edit any other file.

## Knowledge-base lookup (per project policy)
- Obsidian MCP was exposed: `obsidian_search_notes` for `playthrough Nav_BrushGap keys-only verification` returned `[]`.
- Cognee MCP was exposed: `cognee_recall` timed out (`-32001`), so graph search was not available.
- Disk fallback `/mnt/nas/Vaults/port-docs` was searched read-only for `playthrough`, `keys-only`, `Nav_BrushGap`; only unrelated pattern notes hit. This is a degraded lookup (Cognee unavailable), not a claim that Cognee was checked.

## Evidence actually read
- `evidence/change.diff` (all 424 lines), `evidence/playthrough-2.md` (all 130), `evidence/playthrough-2-resolution.md` (all 22).
- `tools/playthrough/nav.c` (all 605), `nav.h` (all 69), `bot.c` (all 1222), `play.py` (all 101), `README.md` (all 203), `tools/playthrough/Makefile`, `tools/run_tests.sh`.
- `tools/playthrough/tests/nav_gap_test.c` (all 126), `tools/playthrough/tests/play_refuses_test.sh` (all 18).
- All three `tools/playthrough/routes/hard/*.keys` (headers, regex/line scan, distinct key scan, max frame, down/up balance).
- `src/engine/map/map.h` (`MapFace`, `MapVertex`, `MapPlane`, `MapPolyobj`, `MAP_FF_*`), `src/engine/map/map.c:1525-1565`, `src/engine/world/world_collide.c:70-115,388-412,1195-1225`, `src/engine/pcode/vm.h:80-110,167`, `src/engine/world/world.h:192-198,296-312`, `src/engine/engine_subsystems.c:880-965`, `src/asset/vpk.h:86-185`, `src/engine/zone/zone.h:212-237`, `research/notes/analysis/map-geometry.md` (grep for polyobj/DISAGREE).
- `evidence/tnp_decompiled.c` located `FUN_0045fec0` (line 87702); I did not re-derive the flag tests inside the decompiled RIVER field functions.

---

## Judgement of the resolution answers F1-F9

| finding | verdict | why |
|---|---|---|
| F1 inside closed brush | **PARTLY** | The audit's closed box and all closed/planar convex brushes are fixed (`nav.c:561-586,602-604`; box now returns 0). But `in_brush` still returns "not inside" for a non-closed brush that lacks at least one face on *each* of the three axes, and the new test skips exactly those brushes (§N1). The claim "one axis of three is enough, because 187 ... are not closed" is not true as a universal statement. |
| F2 slanted faces | **FIXED** | Horizontal-face shortcut is gone; `slab_distance` is used for every face (`nav.c:595-601`). All four made slope cases compute correctly by hand (66.67, 0, 0, 1e9). Caveat: map-wide test only checks inside/outside boolean, not distance (§N3). |
| F3 script faults | **FIXED** | `play.py:62-63` returns failure unless the last `faults=` is exactly `0`; missing is also refused. `play_refuses_test.sh` cases are logically correct and old `play.py` would fail 5 of 6 bad ones, as claimed. |
| F4 timeout/signal | **FIXED** | `play.py:46-47,59-61`: timeout is the string `'timeout'`, signals/other codes stay nonzero; the old rc<0 coercion is removed. Test cases `timeout`, `crash`, `rc3` cover this. |
| F5 movie route replay | **UNVERIFIED / not a code change** | Resolution says settled by coordinator. `evidence/replays.txt` referenced by playthrough-2 is not present in this isolated copy; I cannot confirm the 66,097 frame lines/md5. No diff change claims to fix it. |
| F6 bounce | **FIXED** (code) | `bot.c:762-768`: done requires standing within 24 of Z and within 24 of TX,TY; when on that floor it steers to TX,TY; falling below Z-24 steers back to the trampoline. Residual map-dependent risks are in §N10 (only MALL uses `bounce`; author's TRANSIT run not in copy). |
| F7 fetch stall/comment | **FIXED** (code); LOW doc nit | Radius 28 is now followed by a straight approach when `walk` returns 1 and `r > 6` (`bot.c:830-833`); old 28-vs-35 comment is gone and README says 28. README's "where no way leads up to it" is imprecise; if truly no path to within 28/60 exists, this still fails rather than approaching from afar (§N6). |
| F8 global | **FIXED**; LOW residuals | `bot.c:972-980` bounds the index before casting (fixes 1e30 UB), prints floats/strings by tag, and is safe for NaN/negative/256. Minor: nonnumeric argument becomes 0, `[255,256)` truncates to 255, `PCV_STRING_INDEX` falls to integer branch (§N8). |
| F9 wait N 0 | **FIXED** | `bot.c:751` tests `s->v[1] == 0.0f`; since `plan_load` zeroes `Step` (`bot.c:589`), both `wait N` and `wait N 0` call `busy()` (fight/loot) while `wait N 1` skips it. Matches README line 68. |
| RIVER field traces | **UNVERIFIED** | Port `face_open` (`world_collide.c:396-402`) skips `MAP_FF_NOCLIP` (0x800) and `MAP_FF_SKIP_UNLESS` (0x10000) unless flag, and SWEEP skips open faces (`:1214`). I did not re-read 0x45eee0/0x45f130/0x45fec0 flag masks in the decompiled source; resolution itself relies on coordinator for 0x45fec0. |
| trampoline 2.5/1500 | **UNVERIFIED** | README/plan cite `player_ai` 0x9285-0x92a8 in SCRIPTS.RPC. `evidence/SCRIPTS.RPC` and `rpc_dis` exist, but I did not disassemble them in this read-only audit. |

---

## New findings and attempted breaks

### N1 — MEDIUM — `in_brush` is wrong for non-closed brushes missing a face on every axis; "one axis of three is enough" is false as stated
- Where: `tools/playthrough/nav.c:566-584` (especially condition `left[0] > 0 && left[1] > 0` at 583) and call at `nav.c:603-604`.
- Concrete failing input: a 200x200x400 box (x,y in [-100,100], z in [0,400]) with three "unseen" faces omitted: bottom z=0 (outward -z), left x=-100 (outward -x), front y=-100 (outward -y); keep top, right, back. Point p=(0,0,100), height=64. `Nav_BrushGap` computes `best = 100` from the right/back faces, then calls `in_brush` at mid (0,0,132). For c=z only the top face is present (contributes +1 to `left[0]`, `left[1]=0`); for c=x only the right face (+1 to `left[0]`, `left[1]=0`); for c=y only the back face (+1 to `left[0]`, `left[1]=0`). Every axis fails `left[0]>0 && left[1]>0`, so `in_brush` returns 0 and `Nav_BrushGap` returns 100 instead of 0 — the original F1 failure mode reappears for this brush.
- Why the claim fails: an axis proves inside only if it has faces on both sides. Omitting one face on each axis (all three same or mixed orientation) leaves each axis one-sided; any brush missing faces on all three axes is unclassifiable by this OR-of-axes rule. This is plausible for a brush embedded in a corner/floor (the stated reason for missing faces), but whether shipped maps contain such brushes is **unverified** in this copy (no VPKs). The new test cannot catch it (see N3).
- Evidence looked at: `nav.c:561-605`, `nav.h:61-63`, `map-geometry.md` (no convexity guarantee found; polyobj is a face set), `nav_gap_test.c:74-76,101-124`.
- Related diag note: even for a closed brush, when `gap` becomes 0, `brush_log` (`bot.c:662-670`) caps reported depth at `r = 0.7*radius` via `fminf(d, r-gap)`, so "deep" is under-reported; this is existing log design, not the original defect.

### N2 — MEDIUM (logic), map presence UNVERIFIED — returning inside on any axis can be a wrong hit outside for non-convex/multi-component or interior-face-missing brushes
- Where: `tools/playthrough/nav.c:583` (`if (left[0] > 0 && left[1] > 0) return 1;` inside the `for (c = 0; c < 3; c++)`).
- Concrete constructed input: two disjoint boxes treated as one polyobj, left x[-100,-50], right x[50,100], y,z interior, with the two inner faces (x=-50 outward +x, x=50 outward -x) omitted. Point p=(0,0,100) is in the gap, outside both solids. Along x the remaining outer faces are x=-100 (outward -x, below p → `left[1] += +1`) and x=100 (outward +x, above p → `left[0] += +1`), so `in_brush` says inside. A U-shaped/concave brush with missing inner walls behaves the same.
- Safe part: for any brush with outward-consistent faces that lies within its vertex AABB (in particular convex brushes), a point outside the AABB in any coordinate gives `left[0]=0` or `left[1]=0` (all face-plane crossings lie on one side), so false positives there are impossible; I found no closed-convex counterexample. The risk is non-convex/multi-component geometry, which the code does not reject or detect.
- Evidence: `nav.c:563-586`; `map-geometry.md` does not state polyobjs are convex; test only checks solid-angle oracle on samples and skips non-closed (`nav_gap_test.c:114`).

### N3 — LOW/MEDIUM — `nav_gap_test.c` does not test the non-closed/one-axis claim, does not check distances on maps, can succeed with zero maps, and is not wired into any build/test target
- Where: `tools/playthrough/tests/nav_gap_test.c:6` (`#include NAVC` with no build rule/macro documentation), `:8` (`vpk.h` depends on `-I src/asset`; there is also a different `tools/assets/src/vpk.h`), `:83` (`if (c < 3) return bad != 0;` skips map checks), `:112-114` (`edge` and `vague` skipped), `:93` (`strcasecmp` used without `<strings.h>`), `:122-125` (prints counts, returns only `bad || wrongin || wrongout`; no assertion `maps>0`, `brushes>0`, `samples>0`).
- What it does test: made cases at `:65-81`; these alone make old code fail (old would return 100 for "deep inside", 100 for "inside one without a bottom", 0 for "F2 over a slope" instead of 66.67, and 0 for "over the slope" instead of 1e9). So the test cannot pass with old `nav.c`.
- Gaps:
  1. Non-closed brushes are skipped precisely when `w` is not near an integer (`:114`); the comment at `:3,124` calls these "brush not closed". The `openb` number at `:118,122` is inferred from samples, not a real face-closure/edge-manifold check, and is not fed back into any test. Therefore the "187 not closed / one axis enough" claim (F1) is not verified by this test, and N1's brushes are not tested.
  2. Near-face samples (`near < 1 && !sure`) are skipped (`:112`), so exact edge/corner-on-ray behavior is effectively untested (random samples on an edge have probability ~0; made cases avoid edge alignment).
  3. For maps, only `g > 0` vs `g == 0` is compared (`:113-116`); exact distance from `slab_distance` (F2) is only checked by one slanted made case. If a map face has >40 vertices, `slab_distance` truncates at 40 (`nav.c:125`) while `in_brush` does not (`nav.c:571-576`); the test prints `most` corners but never bounds it.
  4. Oracle assumes planar faces with outward normals consistent per effective plane; the test itself counts 180 corners off-plane by >1 unit in the author's run (resolution line 9), which can perturb both solid-angle and plane-cut oracle near such faces; unverified whether any `wrongin/wrongout` could be oracle noise (author reports 0).
  5. No Makefile rule in `tools/playthrough/Makefile` and no entry in `tools/run_tests.sh:26-75` runs it; the header does not say how to define `NAVC`/link `libengine.a`/`libasset.a`. `strcasecmp` without `<strings.h>` is at least a C11 implicit-declaration warning.

### N4 — LOW — `play_refuses_test.sh` is not wired into the suite and leaves some new acceptance gates untested
- Where: `tools/playthrough/tests/play_refuses_test.sh:11-17`; no reference in `tools/run_tests.sh` or `tools/playthrough/Makefile`.
- What it does test: all table cases (`good`, `faults`, `noline`, `earlier0`, `timeout`, `crash`, `rc3`). Mechanically the stand-in bot is correct (`:6-9`). Replaying old `play.py` logic by inspection: old would take `faults`, `noline`, `earlier0`, `timeout`, `crash` (5 of 6 bad) and reject `rc3`; so the resolution's "5 of the 6" is accurate and the script fails against old code.
- Gaps: no case with `rc=0`, `faults=0`, end line present but `PLAN DONE` missing (new gate at `play.py:59`); no case checking a *good* record's key-line validation / route copy (`play.py:89-93`); `rc3` passes with old code too, so it is not discriminating. Timeout case relies on echo reaching the log file before kill (verified by inspection of bash `echo` to redirected file; in practice likely fine).

### N5 — LOW — `play.py`'s `end` regex also matches ordinary `say()` lines emitted while the current step is `end`
- Where: `tools/playthrough/play.py:49` pattern `BOT f(\d+) (\S+) step \d+ \(line \d+ end\) hp=(-?\d+)`; `bot.c:197-199` formats `(line %d %s)` with the step op. When `g_at < g_steps` and `s->op == "end"`, every `say()` (e.g., `bot.c:1124` "THE GAME HAS ENDED", or the `...` heartbeat at `bot.c:1178`) matches `line \d+ end)`, not only the plan-finished (g_at>=g_steps) line.
- Interleaving: if a plan's last step is `end`, the "THE GAME HAS ENDED, back at the menu" line matches `end` before `PLAN DONE` exists; the new `'PLAN DONE' not in text` check and rc/faults checks reject such an attempt, so no failed attempt is accepted. Effect is limited to loose score/`end[-1]` parsing; after a real finish the last match is `(line 0 end)` from `say("PLAN DONE")`. No acceptance hole found.

### N6 — LOW — `fetch`: straight approach only runs after `walk` reports arrival (within 28 xy and 60 z); doc wording and degenerate direction
- Where: `tools/playthrough/bot.c:830-833`; `walk` arrival at `bot.c:251-252`; README `:60`.
- Concrete input: item at same (x,y) but 40 units above (or on an unreachable ledge within 60 z). `walk(o,r,60)` returns 1 immediately because `d=0 <= r` and `|dz|=40 <= 60`; when `r` becomes 28 (`g_since>60 && g_wayn==0`), the code calls `go(atan2f(0,0),0)`; `go(...,0)` with `atan2f(0,0)=0` on glibc presses W (forward, whichever way the bot faces), moving it off the spot rather than toward/up to the item. If the item is merely 40 above an unreachable spot, the step still fails after `g_since>900` (`bot.c:829`).
- Also, if `Nav_Path` cannot reach within 24 xy / 60 z at all, `walk` keeps returning 0 and `fetch` fails with "no way"/timeout; the README phrase "where no way leads up to it, from 28 units off straight at it" overstates what happens when there is truly no path to within 28/60. In the intended case (grid node within 24/60 reachable) the change does fix the old stall at 28.
- Stale state: `r` reads `g_still`, which `on_level` (`bot.c:1014-1023`) does not reset (only `next()` does, `bot.c:574`); minor, can only make the 28 tolerance active earlier.

### N7 — LOW — teleporter "drop the item" clears the target but not `g_left`; a nearby teleport can immediately re-acquire it; explicit `fetch` step is unaffected
- Where: `tools/playthrough/bot.c:1135-1139` (`g_loot = -1; way_drop();`); `loot()` reacquire loop `bot.c:536-554`; `g_range` default 200 (`bot.c:526`).
- Concrete interleaving: teleport move is detected only at >150 xy or >200 z; suppose Δx=160, so detection fires, but the old item is still ~160 horizontally from the new position (within default `g_range=200`). `loot()` runs every 5th frame (`bot.c:539`), still sees the live grid-linked item, and if `Nav_Path` returns 1..40 points it sets `g_loot` to the same item again. Setting `g_left[old] = 1` before clearing would guarantee the drop. This is an edge case (most level teleports are far), unverified in the actual PRISON Commando attempt 12. Also `fetch NAME` (explicit) does not consult `g_loot`, so a teleport during a fetch step does not drop that item by design.

### N8 — LOW — `global` residuals: nonnumeric argument silently reads global 0; fractional out-of-range truncates; string-index tag prints as integer
- Where: `tools/playthrough/bot.c:972-978`; `plan_load` `bot.c:592-596` stores a nonnumeric token in `s->s`, leaves `v[0]=0`.
- Concrete input: plan line `global abc` → prints global 0 instead of failing; `global 255.9` passes the `< 256` test and casts to 255; a global with `PCV_STRING_INDEX` (tag 6, `vm.h:94-96`) hits the else branch and prints `v.i` + tag. The audit's concrete inputs (`1e30` UB, float/string type confusion) are fixed.

### N9 — LOW — `slab_distance` caps face vertices at 40 while new `in_brush` uses full `vertexCount`
- Where: `tools/playthrough/nav.c:125` (`if (n > 40) n = 40;`) vs `nav.c:571-576` (`n = f->vertexCount`). This is pre-existing in `slab_distance`, but the new test reports `most` corners without asserting a bound (`nav_gap_test.c:99,122`). If any shipped face has >40 vertices, `best` (distance/crossing) is computed from a truncated polygon while inside/outside uses the full polygon; consistency and F2 exact distances would be wrong for that face. Presence of such faces is unverified (no VPKs in copy).

### N10 — LOW / UNVERIFIED — `bounce` still has map-dependent residual behavior
- Where: `tools/playthrough/bot.c:759-768`.
- Observations: while airborne and rising below `Z+2` (or falling below `Z-24`) the steering falls through to the trampoline line `:767`, so a launch from up to 24 units off X,Y steers back toward the trampoline until above Z+2; only MALL uses `bounce` (`plans/MALL_TRANSIT.plan:8`), so this may be harmless there. `up` is true on any grounded floor with |z-Z|<24; if the trampoline/court floor itself were within 24 of Z near the target, `up` would skip jumping and walk toward target; unverified map geometry. Author's MALL_TRANSIT run is not present in this copy.

---

## Checked and found right

### (1) `nav.c` specifics
- **Plane orientation / MAP_FF_DISAGREE**: `world_collide.c:86-98` defines effective outward normal as `normals * (DISAGREE ? -1 : +1)` with the same geometric plane (`v·x=dist`). `nav.c:579-580` computes `down` from the same plane (invariant under negating both normal/dist) and `out = (v[c]>0) != DISAGREE`, i.e. effective outward normal along +c. The made prism (`nav_gap_test.c:29-30`) flips normal and sets DISAGREE on alternating faces, so both storage conventions are exercised; made cases align with hand calculation.
- **Under/over brush**: made cases "under it"/"on it"/"under one without a bottom"/"over the slope" return 1e9 as expected; first loop skips all faces outside the z band, `in_brush` at mid is outside (top/bottom signs cancel; side projections exclude z), and returns `best=1e9`. Points with feet/head inside a face ("head in its bottom", "feet in its top") return 0 through `slab_distance` clipping.
- **Face crossing axis**: `best <= 0` early return (`nav.c:602`) preserves "0 when a face crosses the axis"; `slab_distance` returns 0 when the axis is inside the z-clipped face polygon or exactly on its edge.
- **NULL plane / vertices / short faces**: `open_face` (`nav.c:25-29`) checks `plane == NULL || vertices == NULL || vertexCount < 3 || flags`; both `Nav_BrushGap`'s distance loop (`:598`) and `in_brush` (`:572`) check `open_face` before dereferencing `f->plane`; in `in_brush` the `||` short-circuits before `f->plane->normal[c]`. No NULL deref found. (It still does not check each `f->vertices[i] != NULL` or cap `vertexCount`; pre-existing API assumption.)
- **Edge/corner exactly on the ray**: the projection test at `nav.c:573-576` uses the standard half-open rule (`>` on both endpoints, `<` on the intersection); for coplanar faces tiling a polygon, exactly one of adjacent faces counts a shared edge/corner (checked examples), and boundary points also give `slab_distance` 0. I found no concrete failing input for a closed planar brush; behavior for the 180 off-plane-by->1-unit corners and overlapping non-coplanar projections is not proven and is untested (near-face samples skipped).
- **One-axis claim against outside points**: for any outward-consistent brush and a point outside its vertex AABB in coordinate k, every face plane at that (u,w) lies below or above p along k, so one of `left[0]`/`left[1]` is zero; and for a closed convex brush, any exterior point is separated from the solid on every line through it, so both counts cannot be positive. Hence the OR-of-axes does **not** create wrong hits outside for convex brushes; it does for the non-convex/missing-inner-face construction in N2 (map presence unverified).

### (2) Tests
- `nav_gap_test.c` made cases compute correctly by hand: `gap(130,0,100,64)=30`, `gap(130,140,100,64)=50`, `gap(0,0,100,64)=0` for the 200x200x400 box, the nobottom prism `0`/`1e9`, the slope at x=0 distance `66.67 = 200*25/75`, the slope-through-body `0`, under-slope-in-solid `0`, over-slope `1e9`. Old `nav.c` would fail at least the closed-box inside, nobottom inside, and both sloped cases, so the test cannot pass with the old code.
- The solid-angle oracle (`turn_of`, `nav_gap_test.c:39-58`) is the Van Oosterom-Strackee formula with sign aligned to effective plane normal (verified Newell sign and DISAGREE flip), so inside gives +4π (w=+1) and outside 0 for a closed outward surface; the `cut` check uses the plane height and `in_plan` between feet and head. The map loop filters open faces and computes `near`/`sure` consistently.
- `play_refuses_test.sh`: stand-in bot mechanics (`:6`), argument parsing (`--record` path absolute from play.py stem), timeout=2, and exit-code assertions are correct; runs with old play.py would fail five of six bad cases as the resolution states.

### (3) `play.py` failed attempts
- No failed attempt is taken: timeout → string `'timeout'` (`:47`), signal → negative int, non-zero code → rejected by `rc != 0` (`:59`); successful exit still requires `end` regex nonempty and `'PLAN DONE' in text` (`:59`); then last `faults=` must be exactly `0` (`:62-63`); route keys are copied only after `odd` regex check (`:89-93`). No path found where a rejected attempt sets `best` or writes `route.keys`.
- Engine's real log always appends `" faults="` + cumulative faults in `ent_log_script_summary` (`engine_subsystems.c:923-932`) during normal shutdown, so requiring the line is consistent with a clean exit and rejects crashes/timeouts that die before it.

### (4) `bot.c` changed steps
- `wait` (`bot.c:750-752`): verified above; `s->v[1]` is zero-initialized for a one-argument `wait` (`plan_load` memset `bot.c:589`), so `wait N`, `wait N 0` fight/loot; `wait N 1` does not call `busy()`.
- `global` (`bot.c:972-980`): bounds check before `(int)` cast avoids float-to-int UB for `1e30`/NaN; tag dispatch prints float via `%g`, string with quotes and NULL guard, else int + tag. `PC_GLOBALS_MAX=256` matches 0..255.
- `bounce` (`bot.c:762-768`): target-distance requirement implemented and README line 67 matches the done condition (standing + height within 24 + XY within 24); the new `up` branch steers to target instead of continuing to the trampoline. Trampoline fallback below Z-24 matches "coming down short".
- `fetch` (`bot.c:830-833`): the old 28-radius stall (arriving within 28 and never moving further) is addressed by the straight `go` when `walk` returns 1 with `r=28`; `r > 6` avoids changing the normal r=6 arrival path. The old comment/code mismatch (35 vs 28) is gone; README says 28.
- Teleporter (`bot.c:1135-1139`): resets `g_loot` and calls `way_drop()` on large displacement; `on_level` also resets `g_loot` (`bot.c:1019`), so cross-level teleports clear the target. Remaining edge in N7.
- Confirmed `ENTITY_O_VELOCITY_Z` exists (`entity.h:227`) and `PcodeValue`/`PCV_*`/`Engine_World()->vm.globals` access is available through `world/world.h:197,310` and `pcode/vm.h:89-107,167`; no compile-blocking include/field mismatch found in the changed hunks.

### (5) `routes/hard/*.keys` and README table
- Format: all lines are either `#` comment (exactly one comment line, line 1, per file) or `^[0-9]+ (down|up) [A-Za-z0-9_]+`; regex scan found 0 nonmatching/blank lines; each file ends with `\n`.
- Balance: `company_legionnaire.keys` 167 down/167 up (max frame 1770), `mercenary_bamc.keys` 2674/2674 (max 11342), `prison_commando.keys` 878/878 (max 4930). All key tokens (`s shift enter e ctrl right a left d w 1 2 3 4 5 9 f space`) are in the bot key table (`bot.c:63-71`); no `f6`/`f8`/`esc`/tab/backquote.
- Headers say `Recorded on commit bb848aa; replay with --frames 1900` / `11500` / `5100`, exactly matching README table rows `:155-157` and the plan-list claim `:159` (`plans/hard/` has `BAMC_ZOO.plan`, `MCC.plan`, `NUCLEAR_CAMPUS.plan`, `PRISON.plan`).
- Max key frames are 130/158/170 below the stated `--frames`, consistent with README line 21 ("last frame ... plus a few hundred").
- **Unverified**: README table's "levels played through", attempt counts (10/40/32), health 488, stopped-at levels, and "every attempt ... ended with the player dead but for two of PRISON on Commando" have no replay logs or evidence files in this isolated copy; I could not check them.

---

## Guesses / unverified (not counted as confirmed findings)
- Whether any shipped brush is both non-closed and missing a face on all three axes (N1) or is non-convex/multi-component with missing inner faces (N2); no VPK/MAPS data in this copy.
- Whether any face has >40 vertices (N9) or >1-unit off-plane corners significantly affect `in_brush`/oracle (N3); author's test output numbers are not present as a log here.
- Whether `Nav_BrushGap`'s new inside detection was actually exercised at every moving brush in the four routes (resolution's 1174/1184 candidate and 0 INSIDE claims) — no run logs in copy.
- Whether MALL_TRANSIT's first-attempt TRANSIT/health 998, COLOSSUS_TRANSIT's second-attempt result, or the `global` run outputs were produced as claimed; no logs in copy.
- RIVER field flag masks 0x45eee0/0x45f130/0x45fec0 and SCRIPTS.RPC trampoline 0x9285-0x92a8 disassembly; not re-derived here.
- `ending_recruit_flics.keys` replay evidence (F5); `evidence/replays.txt` absent from this copy.

---

## Resolution (coordinator, 2026-12-23)

| Finding | Answer |
|---|---|
| N1, N2 | Right as limits of a diagnostic. The comment in `nav.c` now names both cases. 187 of the 1460 brushes are not closed; the bot only uses the answer to step back and to log |
| N3, N4 | Both tests now run in `tools/run_tests.sh` (`bot-gap`, `bot-accepts`). Places at brushes that are not closed stay untested, and the test says how many |
| N5 | No attempt is wrongly accepted; left |
| N6, N7, N8, N10 | Left: they can make an attempt of the bot fail, not a failed one pass |
| N9 | No face of the shipped maps has more than 23 corners (output of `bot-gap`); left |
| Harder skills, unverified there | The coordinator replayed the three recordings on `8650fa3` with address and undefined-behaviour checks: 11,500, 5,100 and 1,900 frame lines, md5 as handed over, `faults=0`. The numbers of attempts are the bot agent's word |
