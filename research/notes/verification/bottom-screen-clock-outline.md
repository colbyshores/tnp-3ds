# Verification: bottom-screen PDD, frame clock, collision outlines, pcode rounding

- **Reviewed by model:** litellm/deepseek-v4.1-flash, variant high
- **Mode:** adversarial verification (no source edits)
- **Status:** complete
- **Files inspected:** `src/pal/n3ds/pal_n3ds.c`, `src/pal/pal.h`, `src/engine/engine_subsystems.c`, `src/engine/engine_frame.c`, `src/engine/hud/hud_pdd.c`, `src/engine/hud/hud_pdd.h`, `src/engine/world/world_collide.c`, `src/engine/world/world_collide.h`, `src/engine/map/map.c`, `src/engine/map/map.h`, `src/engine/pcode/{values.c,vm.c,prims.c,prims_internal.h}`, `src/engine/world/{world.c,world_msg.c}`, `src/engine/save/save.c`, `src/engine/console/console.c`, `evidence/tnp_decompiled.c`, `evidence/SCRIPTS.RPC`, `evidence/rpc_dis`, `research/notes/analysis/{animation.md,renderer.md,scripting.md,map-geometry.md,physics-collision.md}`.
- **Knowledge base:** Obsidian MCP `search_notes` returned Project Midas notes (Vault path used); Cognee recall failed. No bucket-specific reusable note was found; binary evidence was used for the conclusions below.

## Findings

### A1 — Touch tab selection and mouse-look share the same bottom-screen touch stream
- **Severity:** medium
- **File:line:** `src/pal/n3ds/pal_n3ds.c:551-556`, `src/engine/engine_subsystems.c:1698-1706` (also comment at `src/pal/n3ds/pal_n3ds.c:508`)
- **Evidence:** `PAL_Input_Pump` calls `g_mousefn` for any moved touch while `touching`, with no check that the touch is outside the PDD tab hit boxes. `Engine_SecondScreen` later interprets the same touch coordinates as tab buttons. The comment explicitly says "Touch drag on the bottom screen = mouse look".
- **Concrete failing scenario:** While playing, the player touches an outer tab column and slides their finger a few pixels (normal for a resistive 3DS touchscreen) to make sure the tab registers. `PAL_Input_Pump` emits mouse deltas and `Input_Frame` rotates the camera/player look while the tab is also selected. A tab press can therefore turn the camera; a drag across the screen can spin it.
- **Fix:** Consume/suppress touch mouse-look while the touch lies in the PDD tab strips (or while the second-screen PDD owns the bottom screen), and expose one "touch consumed by UI" result from `Engine_SecondScreen`/PAL so the mouse handler is not also fed the same motion.

### A2 — PDD redraw throttle freezes / aliases the blinking map marker and delays state changes
- **Severity:** medium-low
- **File:line:** `src/engine/engine_subsystems.c:1707-1715`, `src/engine/hud/hud_pdd.c:341-345`, `src/engine/hud/hud_pdd.c:386`, `src/engine/hud/hud_pdd.c:376`
- **Evidence:** The early return at line 1707 skips even the signature check while `now < next` (up to 2 s in play, 0.25 s while choosing). The redraw timer is reset to `now + 2.0`; `Hud_PddDraw` blinks the area-map marker with period 1.0 s (`blink(p, 1.0f, 0.25f)`) and the exit choice marker with period 1.0 s. `Engine_DrawPdd` passes `Engine_TotalTime()` as `in.time` (`engine_subsystems.c:1640`).
- **Concrete failing scenario:** The default section is `PDD_MAP` (`g_second_section = PDD_MAP`). In normal play the area-map dot should blink at 1 Hz. Redraws occur at about `t0`, `t0+2.0`, `t0+4.0`, ...; because 2.0 s is an integer multiple of the 1.0 s blink period, the sampled phase is nearly identical at every redraw and the dot can appear permanently on or permanently off. Even with scheduler jitter it can update only at 2 Hz, not the authored 1 Hz. Similarly, a script download/stat update can be up to 2 s stale because the signature is not evaluated during the throttle window.
- **Fix:** Keep a small animation deadline independent of the data-change poll (e.g. redraw at 0.1-0.25 s while a blinking page is shown, or run the pages' blink on a separate flip/redraw path), and check the signature (or invalidate explicitly on script/level changes) even when the polling timer has not expired. For the map choice marker use a phase chosen not to alias the redraw interval.

### A3 — Touch state is not updated during movie/cutscene frames, so a press can be lost or stick
- **Severity:** medium-low
- **File:line:** `src/engine/engine_subsystems.c:1676,1698-1705`; early returns at `src/engine/engine_frame.c:1371-1375`, `1381-1384`, `1420-1423`, and early demo return at `1363-1365`
- **Evidence:** `touched` is a function-static edge latch, cleared only by an `Engine_SecondScreen` call that sees `PAL_Input_Touch` false. When `Engine_FlicFrame` plays a movie (or when `Engine_FlicBusy` returns), `Engine_Frame` returns before `phase_input` and `phase_present`, so `Engine_SecondScreen` is never called for the duration of the cutscene.
- **Concrete failing scenario:** (1) The player holds a tab while a cutscene starts; during the cutscene they release and tap the tab again. Since no frame saw the release, `touched` is still 1 when the cutscene ends, so the tap is ignored until the player releases and presses a third time. (2) A touch held through a level load/menu is never re-latched; the next post-cutscene frame sees it as still held, so no new tab activation occurs even though the player's finger is down on a different tab. (3) If `Engine_Frame` takes one of the early-return movie paths, the bottom screen is not presented for the whole cutscene; it remains whatever was last flushed.
- **Fix:** Reset/refresh the touch latch in a path that runs every frame (including movie frames), or derive `touched` from the current `PAL_Input_Touch` sample and a persistent previous-sample state outside `Engine_SecondScreen`. Ensure the bottom screen is at least cleared/kept consistent while a movie owns the top screen.

### A4 — First frame can still draw the PDD over the game despite `g_second`
- **Severity:** low
- **File:line:** `src/engine/engine_subsystems.c:1729`, `src/engine/engine_subsystems.c:1674-1689`, `src/engine/engine_frame.c:1238`
- **Evidence:** `g_second` is allocated lazily inside `Engine_SecondScreen`, which is called only from `phase_present` at the end of `Engine_Frame`. `engine_statbar` tests `g_second != NULL` to decide whether to draw the PDD into the main framebuffer. `phase_render` (and therefore `Hud_Draw` → `engine_statbar`) runs earlier in the frame.
- **Concrete failing scenario:** On the first frame on a 3DS, `g_second` is NULL while the HUD renders. If the level's spawn/post service (or a script on the first tick) opens a PDD section, `engine_statbar` draws the PDD over the game on that frame; the same frame's `Engine_SecondScreen` then allocates `g_second` and draws it on the bottom screen. The player sees a one-frame PDD overlay on the top screen, contradicting the port's "never over the game" rule.
- **Fix:** Allocate/query second-screen availability during subsystem init (or make the top-screen PDD decision call `PAL_Video_SecondScreen` directly before HUD drawing), so `g_second`/availability is known before the first `phase_render`.

### A5 — No out-of-range touch crash on the shipped 3DS path, but the hit-test is not robust to a bad PAL size
- **Severity:** low (hardening; not an observed 3DS bug)
- **File:line:** `src/engine/engine_subsystems.c:1685-1689,1699-1701`; `src/pal/n3ds/pal_n3ds.c:441-459`
- **Evidence:** On 3DS `PAL_Video_SecondScreen` reports 320x240 and `hidTouchRead` reports 0..319/0..239, so the arithmetic `y * HUD_PDD_H / h` and `x * HUD_PDD_W / w` is bounded and the `row` is non-negative once `y * HUD_PDD_H / h >= 44`. The code does not check `w/h > 0` before dividing; a different PAL that returns 1 without setting valid dimensions (or a future 0-height display) divides by zero. `PAL_Video_PresentSecond` also rejects any size other than 320x240, so a non-3DS second screen would allocate `g_second` to `w*h` and then silently never present it (return value ignored at line 1721).
- **Concrete failing scenario:** A test or alternate PAL returns `1` from `PAL_Video_SecondScreen` with an unset/zero height; `Engine_SecondScreen` divides by `h` on the first frame. Or it returns 400x240; `g_second` is 400x240, `Hud_PddDraw` draws into it, and `PAL_Video_PresentSecond` rejects it because it is not 320x240.
- **Fix:** Validate `w > 0 && h > 0` and check the return of `PAL_Video_PresentSecond`; either use the reported dimensions in the 3DS presenter or reject unsupported second-screen geometry at allocation.

### B1 — `total_time` is wall-clock time, not retail's accumulated clamped frame time; menu/pause advances it
- **Severity:** high
- **File:line:** `src/engine/engine_frame.c:1349-1359`, `774`; `src/engine/world/world.c:395`; `src/engine/world/world_msg.c:201-204`; `src/engine/engine_frame.c:140,753-755`; evidence `evidence/tnp_decompiled.c:112181-112188,112378-112382`, `research/notes/analysis/animation.md:72`
- **Evidence:** Retail `VP_Frame` does `DAT_006bc64c = DAT_006bc64c + DAT_006bc684` before the phase work, and guards that block on `DAT_006c1978 == 0 && DAT_006c1748 != 2 && DAT_006c1748 != 3` (not paused/menu state). The port instead does `fr.total_time = ... : now` at `engine_frame.c:1359`, where `now` is `PAL_Time_Seconds()` (wall clock since PAL init). Separately, `World_Tick` accumulates `world->time += dt` from the clamped `fr.frame_time`; `Engine_Frame` skips `World_Tick` while the menu/frozen choice is active but still updates `fr.total_time`. `Scene_SetAnimTime` uses the wall clock, while script `CurrentTime` uses `world->time`.
- **Concrete failing scenario:** (1) The player opens the menu and leaves it open for 30 s. `Engine_TotalTime()` advances by 30 s, so when play resumes `Scene_SetAnimTime` jumps 30 s and entity/animation deadlines keyed to it skip ahead; scripts' `CurrentTime` do not advance because `World_Tick` did not run, leaving two disagreeing clocks. (2) A long level load (or a 1 s hitch) exceeds the 0.1 s clamp. Retail's `DAT_006bc64c` advances only 0.1 s for that frame, whereas the port's total time advances by the full wall duration, permanently leading retail by the excess. (3) Boot initialization before the first `Engine_Frame` is included in `now` on the first frame, so the port's total clock can start at a nonzero value that retail starts at 0 for.
- **Fix:** Make the game clock a single accumulated value: `if (active) total_time += frame_time;`, with `active` matching retail's not-paused/not-menu condition, and have `Scene_SetAnimTime`, PDD `in.time`, scripts' `CurrentTime`, and save time all read that same clock (or explicitly add pause semantics to the world clock instead of leaving two clocks). Do not derive total time from absolute `PAL_Time_Seconds()`.

### B2 — The two forced 0.1 s start frames are a port invention and can diverge from retail on fast loads
- **Severity:** medium
- **File:line:** `src/engine/engine_frame.c:453-464,756-761`; evidence `evidence/tnp_decompiled.c:111304-111310`
- **Evidence:** Retail's only frame-time rule in WinMain is the per-frame clamp `if (0.1 < fVar2) DAT_006bc684 = 0.1; if (DAT_006bc684 < 0.001) DAT_006bc684 = 0.001;`. There is no start-frame counter. The port's `Engine_LevelStarted()` sets `g_start_frames = 2`, and `phase_server_update` forces `fr.frame_time = 0.1` twice (and adjusts `total_time` only in fixed-step mode). The source comment itself admits "The count of two is a PORT DECISION: retail has no such counter, only slow loading." The cited recordings are evidence about those specific recordings, not a rule that every level's first two frames are 0.1 s.
- **Concrete failing scenario:** On a level/map that loads in under 0.1 s, retail's next `Engine_Frame` would measure e.g. 0.0167 s; the port replaces the first two simulated frames with 0.1 s. Props that start a few units above the floor fall much farther and can land/damage differently; scripts using `FrameTime` see 0.1 instead of 0.0167 twice. On a level whose load actually takes two frames in retail, the port can still force an extra 0.1 s (or drop the real timing of the second frame) because it uses a counter rather than actual elapsed time.
- **Fix:** Do not force a fixed two-frame count. Either let the actual clamped elapsed time drive the loading frame and the first presented frame (the existing 0.1 s clamp already produces 0.1 when loading took longer), or gate any workaround on measured load duration and make it an explicit, documented compatibility option.

### B3 — Logged millisecond values use truncation, not rounding
- **Severity:** low
- **File:line:** `src/engine/engine_frame.c:1171-1173`, `src/pal/n3ds/pal_n3ds.c:321`, `src/pal/desktop/pal_desktop.c:100-105`
- **Evidence:** `report_frame_stats` casts `fr.total_time * 1000.0` and `fr.frame_time * 1000.0` directly to `unsigned long`; `PAL_Time_Milliseconds` does the same cast. C truncates toward zero.
- **Concrete failing scenario:** A frame time of 0.01699 s prints `ft_ms=16` (not 17); a minimum clamped frame of 0.000999999... prints `ft_ms=0`; a total time of 1.9999 s prints `t_ms=1999`. Any test/diagnostic comparing the logged integer clock against expected rounded milliseconds will see off-by-one values.
- **Fix:** Use a defined rounding conversion (`(unsigned long)floor(x + 0.5)` or integer tick arithmetic / `lround`) for the log fields and `PAL_Time_Milliseconds`, or document that the values are truncated milliseconds.

### B4 — `rule_skill` and `rule_handicap` are in the save rule list but not registered in the normal rule-cvar table
- **Severity:** medium
- **File:line:** `src/engine/engine_subsystems.c:1097-1120`, `src/engine/save/save.c:38-43`, `src/engine/engine_demo.c:610-612`, `src/engine/engine_level.c:899-906`
- **Evidence:** `engine_register_rule_cvars` registers `rule_netgame`, `rule_monsters`, `rule_friendlyfire`, `rule_respawn`, `rule_crystal_respawn`, `rule_inv_limit`, `rule_auto_handicap`, `rule_extra_shiny`, `rule_vehicles`, `rule_transitions`, `rule_never_discard`, `rule_teammode`, `rule_timelimit`, `rule_scorelimit`, `rule_gameflags`, `rule_maxplayers` — it omits `rule_skill` and `rule_handicap`. `SCRIPTS.RPC` contains a `rule_skill` natural (strings for `rule_skill` at RPC strings 3946/5893; `rule_skill` is also read by `world_level.c:188`). `EngineDemo_Begin` adds `rule_skill` only for the demo/follow path; the normal game does not. `set_rule` on save load can create a missing cvar, but a new game never does.
- **Concrete failing scenario:** In a new single-player game, the user types `rule_skill 2` in the console: `Console_FindVariable("rule_skill")` is NULL, so `CON_Execute` reports "Unknown command" and the script's `rule_skill` natural stays at its VM zero. If a script writes the `rule_skill` natural, `engine_sync_naturals` finds no console cvar and drops the write; save capture records `rule_skill=0` from `Console_GetFloat(..., 0.0f)` rather than the script's value. `rule_handicap` has the same missing-registration problem for saves.
- **Fix:** Register `rule_skill` (with retail's default/range, 0..3) and `rule_handicap` in `engine_register_rule_cvars` (or a shared table used by both startup and save load), and remove the demo-only duplicate registration or make the normal table the single source.

### B5 — Script/console natural ordering: no defect found in the normal input/tick order
- **Severity:** informational (verified negative)
- **File:line:** `src/engine/engine_frame.c:718-768`, `src/engine/engine_subsystems.c:1122-1159`, `2192`
- **Evidence / scenario checked:** A console command in `phase_input` (including menu/console input) is followed by `Engine_RunPlayerThink` → `engine_sync_naturals` before `World_Tick`, so the console value is loaded into the VM before the script runs; a script write then differs from the shadow and `Engine_ShareNaturals` copies it back to the console. A `wait`-deferred command runs later in `CON_Update` (`engine_subsystems.c:2192`), after the world tick, and therefore naturally wins next frame. With the current ordering I did not find a same-frame case where an earlier console write incorrectly beats a later script write. Caveat: `engine_sync_naturals` compares floats with `!=`, so a NaN written by either side would re-sync every frame; no NaN source was found in the checked paths.

### C1 — `Pcode_FloatToInt` itself matches x87 `fistp qword` low-dword behavior, but the documentation contradicts it
- **Severity:** medium (D: documentation/claim, plus test expectation mismatch)
- **File:line:** `src/engine/pcode/values.c:64-88,241-273`; `src/engine/pcode/values.md:108-124`; `src/engine/pcode/tests/values_selftest.c:458-484`
- **Evidence:** The helper at retail `0x43e510` is `fistp qword` under the ambient control word (nearest-even outside the render bracket); the x87 integer indefinite is `0x8000000000000000`, whose low dword is `0`. `Pcode_FloatToInt` returns `0` for NaN and for values outside int64, and for values in [2^31,2^63) returns the low dword of the 64-bit integer, matching that instruction. The tests expect `0` for `NaN`, `±1e20`, and `+inf`. However `values.md` PD1 says the port returns `INT32_MIN` for out-of-range/NaN, describes it as an intentional "cannot be mistaken" sentinel, and its divergence list says the same; that is not what `values.c` or the tests do.
- **Concrete failing scenario (documentation/test review):** A maintainer follows `values.md` PD1 and changes `Pcode_FloatToInt` to return `INT32_MIN` on overflow/NaN to "match the documented port decision", breaking `values_selftest` and inventing a value that retail never stores (retail stores 0 from the low dword). Conversely, a reviewer of the code citing PD1 will believe out-of-range conversions are deliberate sentinels when they are actually retail-compatible zeroes.
- **Fix:** Correct `values.md` PD1 and the divergence item to say out-of-range/NaN return the low dword of the x87 integer indefinite, i.e. 0, and keep `values_selftest` assertions as they are. Also reconcile `values.c:87-88` wording if desired.

### C2 — Prim index helpers replace retail's low-dword wraparound/NaN behavior with `-1`
- **Severity:** medium
- **File:line:** `src/engine/pcode/prims.c:643-671` (`arg_as_index`), `src/engine/pcode/prims_internal.h:24-36` (`primi_int`)
- **Evidence:** Retail prims that take an entity/index argument use `if (tag == 2) { lVar = FUN_0043e510(); i = (int)lVar; } else i = raw;` (e.g. `FUN_0044e320` at decompile 69515-69528, `FUN_0044e410` 69557-69570, `FUN_0044ed10` 69980-69990, `FUN_00453330` 74359-74372). `FUN_0043e510` is `fistp qword`; the subsequent `(int)` is the low 32 bits. The port helpers explicitly reject `NaN` and values outside `[-2^31, 2^31)` and return `-1`. `primi_int` is used by the motion/player/query prim families; `arg_as_index` is used by the core prims.
- **Concrete failing scenario:** Script calls a prim with argument `4294967296.0f` (2^32), intended as entity index 0 by a retail script that relies on 32-bit wraparound. Retail `fistp qword` returns `0x0000000100000000`; `(int)` gives 0, so the prim acts on entity 0. The port's guard sees `f >= 2147483648.0f` and returns `-1`, so the prim either rejects the call or uses the "no entity" path. For `NaN`, retail stores the low dword `0` and acts on entity 0; the port returns `-1`. The comment at `prims.c:643-645` says the guard is to avoid undefined C casts, but it changes observable script semantics rather than merely avoiding UB.
- **Fix:** Route all float-to-int prim conversions through `Pcode_FloatToInt` (which already reproduces the low dword and NaN behavior), then apply explicit range/bounds checks where the prim must reject an index. If the -1 guard is intentionally retained as a documented port decision, label it as a divergence at each call site and test it; do not describe these arguments as "truncated to int" (see D2).

### C3 — `copyIntToFloat` uses the wrong invalid sentinel and rejects the non-INT32 range
- **Severity:** medium
- **File:line:** `src/engine/pcode/prims.c:2290-2320`; evidence `evidence/tnp_decompiled.c:80870-80888` (`FUN_0045a370`), `52565-52576` (`FUN_0043e510`)
- **Evidence:** Retail `copyIntToFloat` (`FUN_0045a370`) does: if tag == 2, `lVar1 = FUN_0043e510(); FUN_00455900((int)lVar1);` — i.e. round to a 64-bit integer and take the low 32 bits as the float bit pattern. The port returns `0x80000000` (negative zero) for NaN/out-of-`[INT32_MIN, INT32_MAX)` and uses `lrintf` otherwise. The comment claims MSVC `fistpll` "yields INT_MIN" for NaN/out-of-range; x87 `fistp qword` stores the 64-bit integer indefinite `0x8000000000000000`, whose low dword is 0.
- **Concrete failing scenario:** Script calls `copyIntToFloat(4294967296.0f)`. Retail: `lVar1 = 4294967296`, `(int)lVar1 = 0`, pushes int bits 0 → float `0.0f`. Port: guard `f >= 2147483648.0f` triggers, pushes bits `0x80000000` → `-0.0f`. For `NaN`, retail pushes bits 0 (`+0.0f`), port pushes `-0.0f`. Any script branch on the sign bit of the resulting float, or on `1.0f / value`, sees different behavior (`-inf` vs `+inf` or NaN).
- **Fix:** Implement the float arm as `ret->v.i = Pcode_FloatToInt(args[0].v.f);` (the low dword of `fistp qword`), not a guarded `lrintf` with `0x80000000`; update the comment.

### C4 — VM `I_RAND` bypasses `Pcode_FloatToInt` and is unsafe on 3DS's 32-bit `long`
- **Severity:** medium
- **File:line:** `src/engine/pcode/vm.c:2411-2432` (line 2426); evidence `evidence/tnp_decompiled.c:78667-78684`
- **Evidence:** Retail `case 0x87` tests the raw dword of `n`, and for a float operand calls `FUN_0043e510()` (`fistp qword`) then performs integer `%` with the low dword (through `(int)`). The port uses `(int32_t)lrintf(n.v.f)` with no NaN/range guard. On 3DS, `long` is 32 bits, so `lrintf` cannot represent the 64-bit `fistp qword` result; on a host where `long` is 64 bits it still differs for values >= 2^31 because there is no low-dword cast from a 64-bit result (the cast of `lrintf`'s long does produce the low bits there, but 3DS does not). The branch `if (n.v.i != 0)` tests the raw union bits before conversion, correctly matching retail's raw-zero test, but the conversion itself does not.
- **Concrete failing scenario:** A script executes `rand(4294967296.0f)`. Retail computes `m = 0` (low dword of 2^32), `r % m` would divide by zero and crash (or retail's code path behaves as designed for m=0; the port's `m == 0 || m == -1` guard yields 0). More practically, `rand(2147483648.0f)`: retail low dword is `INT32_MIN`; on 3DS the port's 32-bit `lrintf` overflows and its result is implementation-defined/clamped rather than `INT32_MIN`. For `NaN`, retail's `fistp` gives low dword 0; the port calls `lrintf(NaN)` and converts an unspecified `long` result, which can raise `FE_INVALID` and produce an unpredictable modulus.
- **Fix:** Use `m = (n.tag == PCV_FLOAT) ? Pcode_FloatToInt(n.v.f) : n.v.i;` and keep the explicit zero/-1 guard as the documented port guard. This makes the rounding independent of `long` width and matches retail's low-dword behavior for all finite values.

### C5 — Face-outline translation: no correctness defect found in the loader removal loop, but corner orientation is a structural approximation
- **Severity:** informational/low
- **File:line:** `src/engine/map/map.c:1537-1572`, `1718-1732`; `src/engine/world/world_collide.c:104-151,318-356`; evidence `evidence/tnp_decompiled.c:124245-124310` (loader), `96396-96530` (`FUN_0046d6a0`), `91380-...` (`FUN_00465f40`)
- **Evidence:** The loader's retail loop matches `Map_ConvexOutline`: it starts with the reverse file order, computes the signed triple product with the face plane normal (negated for flag 0x20), removes a corner when `turn < -0.01`, decrements the count, shifts the remaining list, and restarts; it stops when the count is <= 3. The port's `n > 3u`, `-0.01`, reverse initial order and `expandedCount = kept + 2` match this. The cap logic (`return (n <= 253u) ? n : 0u`) reproduces retail's byte wrap for 254/255 kept corners as "expandedCount == 0 → use all vertices". The tests cover a single and a cascaded inward corner (`world_collide_selftest.c:771-794`) and a floor falling through a player-only notch. Collinear corners are kept by both; zero-length edges are skipped by `edge_plane`, and retail repeats the front plane for an edge shorter than 0.001 (`world_collide.c:129-146`).
- **Residual risk / concrete scenario:** `edge_plane` orients edges away from the **average of the kept corners** (`mid`), whereas retail orients by winding / face flag 0x20. This is equivalent for a truly convex kept outline (a face with several inward corners, or collinear points on a non-degenerate face). It can differ for (a) a face whose outline still has a slight inward corner within the `-0.01` tolerance, (b) a degenerate/collinear face where the average lies on an edge, and (c) a 254/255-corner face where the port falls back to all corners and retains reflex edges. In those cases an edge plane can be oriented inward or differ from retail, causing a hull to pass through or be blocked by the wrong side of that face. Moving brushes do not invalidate the stored indices because the outline is rigidly transformed with the face; I found no code path that changes topology after load. I did not run the selftests (no prebuilt binaries; building would create files outside the one allowed note).
- **Fix (if strict parity is required):** Orient edge planes by the same winding/flag rule as retail rather than by the centroid (or restrict the centroid rule to outlines proven convex). Add regression cases for a 254-corner face and a near-collinear notch; keep the current test for a cascaded inward corner.

### D1 — `values.md` PD1 overclaims the out-of-range/NaN return
- **Severity:** medium (documentation correctness)
- **File:line:** `src/engine/pcode/values.md:111,124`; compare `src/engine/pcode/values.c:266-273` and `src/engine/pcode/tests/values_selftest.c:472-484`
- **Evidence:** PD1 says "Out-of-range or NaN → `INT32_MIN`" and the divergence list says "CVFI out-of-range/NaN gives `INT32_MIN`, retail gives 0". The implementation returns 0 for NaN, ±inf, ±1e20, and returns the low dword for 2^31..2^63; tests assert exactly that.
- **Concrete failing scenario:** A future change or review follows the table and treats the current correct behavior as a bug, or an external parity report repeats the claim and concludes the port diverges on overflow/NaN contrary to the code.
- **Fix:** Update PD1 and item 3 to state the actual behavior: `fistp qword` low dword; out-of-int64/NaN/∞ → 0 (retail-compatible), and values in [2^31,2^63) wrap to the low 32 bits. If a sentinel is still desired, change code+tests and label it as a deliberate divergence from retail; do not claim retail does it.

### D2 — Prim comments consistently say "float truncated to int" while the code rounds to nearest-even
- **Severity:** low-medium (documentation correctness)
- **File:line:** `src/engine/pcode/prims.c:1171,1225,1336,1389,1436,1472,1584,1628,1673,1736,2379,2529,2578`; compare `src/engine/pcode/prims.c:643-669` and `src/engine/pcode/prims_internal.h:24-35`; `src/engine/pcode/prims.h:382,406,466,575,602`; `src/engine/pcode/prims_query.c:11`
- **Evidence:** `arg_as_index` and `primi_int` call `lrintf` (round to nearest) and the helpers' comments correctly cite `fistp qword` / `FUN_0043e510`. Numerous prim doc blocks in the same file and in `prims.h` still describe the argument as "float truncated to int" and in some places "PINNED". Retail `FUN_0044e320`/`FUN_0044e410`/etc. call `FUN_0043e510` (rounding), so the code is closer to retail than the comments.
- **Concrete failing scenario:** A maintainer "fixes" a reported truncation discrepancy by replacing `lrintf` with `(int)` in `arg_as_index`/`primi_int` to match the comments, changing results for `2.7` (rail: 3, truncation: 2) across spawn, remove, setAnim, linkActor, and query prims. Or a test author writes a test expecting truncation from the comment and reports a false bug.
- **Fix:** Replace "float truncated to int" with "float rounded to nearest (retail `FUN_0043e510` / `fistp qword`)", and document the `-1` invalid/range guard as a port divergence (see C2). Align `prims.h` and `prims_query.c` wording.

### D3 — `prims.c` copyIntToFloat comment claims a retail `INT_MIN` sentinel that x87 does not produce
- **Severity:** low-medium (documentation correctness)
- **File:line:** `src/engine/pcode/prims.c:2298-2316`; evidence `evidence/tnp_decompiled.c:52565-52576,80870-80888`
- **Evidence:** The comment says "reproduces MSVC's fistpll, which yields INT_MIN for NaN / out-of-int-range inputs" and the code sets `0x80000000`. Retail uses `FUN_0043e510` (`fistp qword`, 64-bit) then casts the returned `longlong` to `int`; the x87 64-bit integer indefinite is `0x8000000000000000`, low dword 0, not `INT_MIN` in the low dword. The implementation's sentinel is therefore both undocumented as a divergence and inconsistent with `Pcode_FloatToInt`.
- **Concrete failing scenario:** A script calls `copyIntToFloat(3000000000.0f)` or `copyIntToFloat(NaN)`. Retail produces float bits 0 (0.0f; for 3e9 the low dword of 3000000000 is 0xB2D05E00, not 0 — see C3 for the 3e9 example); the port returns bits `0x80000000` (-0.0f) for both. The comment would lead a reviewer to believe retail also returned `INT_MIN`-related bits.
- **Fix:** Combine with C3: use `Pcode_FloatToInt` and correct the comment to describe `fistp qword` low-dword behavior.

### D4 — `engine_frame.c` start-frame comment states a recording observation as a general rule
- **Severity:** low (documentation correctness)
- **File:line:** `src/engine/engine_frame.c:453-464`; evidence `evidence/tnp_decompiled.c:111304-111310`
- **Evidence:** The comment says "the first frame the player sees does too [0.1]: all three shipped recordings open with 0.1, 0.1 and then 0.05 to 0.06. Actors rely on it." The only retail rule in WinMain is the per-frame clamp; the "two frames" are explicitly a port counter (`Engine_LevelStarted` sets 2), and recordings are evidence about those recordings' load timing, not proof that every live first frame is forced to 0.1. The same comment admits "retail has no such counter, only slow loading".
- **Concrete failing scenario:** A reader treats the comment as a retail invariant and relies on `FrameTime == 0.1` for the first two frames of every level; on a fast load this masks a divergence from retail and can hide a real timing bug (see B2).
- **Fix:** Separate the verified retail invariant (per-frame clamp 0.001..0.1) from the port compatibility decision (force two 0.1 s frames after `Engine_LevelStarted`, with the rationale and its limits), and mark the recording observation as evidence for that decision rather than a retail rule.

### D5 — `Engine_SecondScreen` cost/redraw comment overstates what the code guarantees
- **Severity:** low (documentation correctness)
- **File:line:** `src/engine/engine_subsystems.c:1644-1650,1707-1715`
- **Evidence:** The comment says "A redraw costs an Old 3DS a third of a frame, so it happens at once for a new page, four times a second at an exit ... and otherwise only when the page's data changed, looked at every two seconds." There is no measurement or target in the tree for the "third of a frame" figure. More importantly, "only when the page's data changed, looked at every two seconds" is implemented as an early return before the signature check, so a page change can be stale for up to two seconds and the blink animation is not driven at its authored rate (A2).
- **Concrete failing scenario:** A performance reviewer trusts the "third of a frame" claim without measuring on hardware, or a behavior reviewer expects the PDD page to update as soon as its data changes and sees a 2 s stale page (especially while the menu/cutscene path skips `Engine_SecondScreen`).
- **Fix:** Mark the cost as an estimate to be measured on hardware, and describe the actual guarantee: tab/page changes redraw immediately; data changes are detected at the poll boundary; blinking is quantized to the redraw schedule (or decouple animation from data polling).

## Verdict

**A (bottom-screen PDD):** Mostly functional and buffer-safe on the shipped 320x240 3DS path; the PDD content and section mapping remain intact, and the second-screen presenter dimensions match `TOP_H=240/BOTTOM_W=320`. Not clean: touch/mouse-look aliasing (A1), redraw/blink throttling (A2), cutscene touch-latch and stale-screen behavior (A3), and a possible first-frame top-screen PDD overlay (A4). The `PAL_Video_PresentSecond` write bounds are correct for the validated size; no out-of-range 3DS touch crash was found (A5 is hardening only).

**B (frame clock):** Not parity-clean. The largest defect is the wall-clock `total_time` and the split against `World_Tick`'s accumulated time, plus pause/menu and load excess (B1). The two-frame 0.1 s start rule is an acknowledged port decision but is not retail behavior (B2). Millisecond logging truncates rather than rounds (B3). The normal same-frame script/console natural ordering looks correct, but the rule-cvar table omits `rule_skill`/`rule_handicap` (B4), so the natural bridge is incomplete for those variables.

**C (collision outline and pcode rounding):** The loader's inward-corner removal and the exposed `Map_ConvexOutline` behavior are faithful to retail for the tested convexification cases (multiple inward corners, collinear points retained, stop at three, 254-corner byte-wrap fallback), and `Pcode_FloatToInt` is a good match to x87 `fistp qword` low-dword behavior. However, several callers bypass that helper: prim index guards turn retail low-dword/NaN results into `-1` (C2), `copyIntToFloat` uses the wrong invalid sentinel and range (C3), and VM `I_RAND` uses unguarded `lrintf` with 3DS 32-bit `long` concerns (C4). These are real behavioral differences for overflow/NaN inputs, though not for normal small script arguments.

**D (comments):** Several comments/docs claim more than the code does, most seriously `values.md` PD1 (D1) and the repeated "truncated to int" descriptions (D2), plus the `INT_MIN` claim in `copyIntToFloat` (D3) and the start-frame/recording generalization (D4). These should be corrected before they drive a "fix" that breaks parity.

## What I did NOT verify

- I did not run any test binary or build. `server`/workspace contains no prebuilt `*_selftest` executables, and building would create files contrary to the "exactly ONE file" instruction. The map-outline and rounding conclusions are static code/evidence review, not executed tests.
- I did not have the real 3DS hardware or Citra; the bottom-screen orientation/present layout was checked by source and dimension arithmetic, not by visual inspection. I did not verify actual PDD glyph rendering, palette colors, or the measured "third of a frame" cost.
- I did not fully decompile/execute the retail `FUN_00465f40`/`FUN_0046d6a0`/`FUN_00467430` functions instruction-by-instruction; I checked the port against the Ghidra pseudocode and the loader loop, and compared structure/order. The exact x87 extended-precision rounding of the edge/inside tests in retail was not re-simulated.
- I did not verify `FUN_0043e510`'s actual runtime FPU control word on Windows hardware; the nearest-even claim is taken from the existing image search/evidence (`values.md`/`values.c`) and the lack of `fldcw` inside non-render paths, not from running retail.
- I did not verify moving-polyobj runtime transforms in `world_effects.c` beyond confirming that `brush_of`/`MapFace` data are read in place; I did not test a rotating brush face with a reduced outline.
- I did not resolve every natural type/declaration in `SCRIPTS.RPC` (the `rpc_dis` tool did not expose a concise nat-type listing in the time available); the `rule_skill` omission finding rests on the visible RPC string references and the registration table, and I did not run a new-game script to observe the missing cvar directly.
- I did not check touch coordinates on hardware-reports outside 0..319/0..239, nor a touch held across an actual `Engine_FlicFrame` movie path in a live build.
- I did not audit unrelated files changed for the same pieces (e.g. all of `engine_camera.c`, `scene.c`, or other callers of `Pcode_FloatToInt`) beyond the review scope listed above.

## Resolution

By the drafter (Claude Opus 5.6), 2026-12-23, for B1 to B5 and D4 only. Checked against the
listing, the machine code of `tnp.exe` and the three recordings. Tests:
`src/engine/tests/engine_frame_selftest.c` ("old tree" = it fails there).

| Finding | Outcome |
|---|---|
| B1, what retail does | Retail has **three** clocks. Game time `0x6bc64c` adds the clamped frame time except while paused (`0x6c1978`: menu, help, lost focus) or choosing an exit (`0x6c1748` 2 or 3). Real time `0x6c0e6c` always runs. The liquids' `0x6b82a4` adds the frame time with every picture drawn, paused or not (`0x486a67`). Loading resets none of them; the frame after it counts 0.1 s |
| B1, the port | **Mostly refuted.** `total_time` was never the game's clock: scripts, thinks, animation cursors, saves and players read `World_Time()`, which stood still in the menu and at an exit and took at most 0.1 s from a hitch (these checks pass on the old tree). `total_time` had two readers in the game: the view (pulsing sprites, liquids) and the PDD |
| B1, what held | **Fixed:** the view used real time where retail uses game time. After the menu, an exit or a hitch the pulse of sprites and the liquids jumped to another phase; nothing else did. The view now gets `World_Time()`. On the old tree 4 of the 20 clock and rule checks fail |
| B1, the proposed fix | **Refuted for the PDD.** It blinks on real time in retail (`0x4204e0`, `0x42066f`, `0x420860`). On the game's clock its marker would stop at an exit, the one place where it matters. `Engine_TotalTime()` is that real clock and is now described as such |
| B1, liquids | Open, patch sent: they should run on while an exit is chosen. Touches `scene.c`, `scene.h`, `engine_demo.c` |
| B1, movies | Open: retail's game time runs on during a movie shown over a loaded level (the test at the top of `0x480a10` does not look at `0x68e6a0`), so everything due comes at once afterwards. The port holds it. Not changed |
| B2 | **Kept as a port decision.** The first intervals of the recordings are 0.100 0.100 0.065, 0.100 0.100 0.054, 0.100 0.100 0.064. That retail on a machine that loads faster would differ is true, and now said |
| B3 | Fixed for the frame line of the log (rounded). The example 0.001 s printing 0 is wrong: 0.001 * 1000.0 is 1. `PAL_Time_Milliseconds` stays, truncated like `timeGetTime` |
| B4 | **Refuted.** Both are registered as `RULE_SKILL` (2, 0 to 3) and `RULE_HANDICAP` (0) in `engine_subsystems.c`, and console names have no case. In a new game a console write reaches the scripts and a script's write reaches the console (passes on the old tree). The registration in `engine_demo.c` is redundant, not a defect |
| B5 | Agreed, no defect |
| D4 | Fixed: the comment separates the clamp (pinned), the two frames (port decision) and the recordings (its evidence) |

---

## Resolution (A1 to A5, D5)

By a Claude agent (Opus 5.6), 23 December 2026. The test for all of these is
`src/engine/tests/engine_second_selftest.c`: the engine on the desktop with a second screen and a finger
put in its place. Not yet verified by a second model.

| Finding | Verdict | Evidence | Change |
|---|---|---|---|
| A1 | Real | A drag that began on a tab turned the player | Such a drag no longer reaches the mouse look; one that began elsewhere still does, also across the tabs |
| A2 | Partly | The marker shows one of two pictures, so it never vanishes, but which one was chance. State up to 2 s late is the declared price of a redraw. Found besides: a new line in the message log never caused a redraw | The marker is always the lit one; it blinks only at an exit. The log is part of what is compared |
| A3 | Real, but not as described | A tap during a movie should press nothing. The fault was the reverse: a finger that ended the movie on a tab turned the page | A finger already down when the game gets the screen back presses nothing and turns nobody until it is lifted. The bottom screen keeps its last picture during a movie |
| A4 | Real | A page opened in the first frame was drawn over the game | The second screen is looked for before the first picture |
| A5 | Real as hardening | No such screen exists | A screen without a size counts as none |
| D5 | Real (comment) | As described | The comment gives the actual rule and calls the cost an estimate from the emulator |

---

## Resolution (C1 to C5, D1 to D3)

By the drafter of the mover and of `Map_ConvexOutline` (Claude Opus 5.6), 2026-12-23. Checked against
the listing. "Old tree" = the test fails on 7eda2cc's code. Not yet verified by a second model.

| Finding | Verdict | Evidence | Change | Test |
|---|---|---|---|---|
| C1, D1 | Real (document), the code is right | 0x43e510 stores 64 bits, callers take the low dword; the integer indefinite gives 0 | `values.md`: PD1 says what the code does, the claimed divergence is gone | Existing ones in `values_selftest.c` |
| C2 | Real | `keyValueFor` (0x453330) and its kin use the low dword: 2^32 and NaN are slot 0, a mask of 2^31 is one bit. The port made -1 of all of them | `arg_as_index` and `primi_int` use `Pcode_FloatToInt`. An index is as unsafe as an int argument always was, and is checked against the pool in the same places. No shipped script is known to do this | `keyValueFor` with 2^32, -2^32, 1e20, NaN (slot 0), 2^32 + 512 and 2^31 (no slot): 4 fail on the old tree. Clean under ASan/UBSan |
| C3, D3 | Real | 0x45a370 | `Pcode_FloatToInt`, comment corrected | 3e9, 2^32, NaN: 3 fail on the old tree |
| C4 | Real where `long` has 32 bits, as on the 3DS; invisible on a 64-bit desktop | Case 0x87 (78667) | `Pcode_FloatToInt`. `rand(2^32)` divides by zero in retail and stays 0 here | `test_rand_operand`; built with `-m32` the old code fails 2 of 6, the new one none |
| C5, orientation | Real, and more than an approximation: 355 of the 206990 faces in the 23 maps are wound against their plane | 0x46d6a0 goes by the winding. Such a face, nearly always a sliver, has its edge planes facing inwards. The port turned them round | The winding decides (PD-WC2), corners in retail's order; the face's centre is no longer computed | "a wall wound the wrong way is none" fails on the old tree. Two test fixtures were themselves wound the wrong way and were corrected. Walks on six maps end in the same places |
| C5, 254 corners | No case | No face of the 23 maps keeps more than 250 corners | None | |
| C5, found besides | `world_query.c` ignored the outline altogether | The sight test (0x4640b0), the sweep and `checkPosition` (0x466c00) get their edge planes from 0x46d6a0 as well | They use the outline now; what stands in a notch is measured against the face itself, as 0x465f40 does | `test_notch`: 3 checks fail on the old tree |
| D2 | Real (comments) | | "rounded" in `prims.c` and `prims.h`; `prims_query.c` said so already | |

`prims_motion_selftest`, `prims_query_selftest` and `prims_player_selftest` were in no makefile, so
`tools/run_tests.sh` never ran them. They are part of `pcode-prims` now.
