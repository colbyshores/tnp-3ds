# Verification: catapult throw (PD-WM4)

Model: litellm/deepseek-v4.1-flash

Subject: `evidence/catapult_throw.patch` as applied to
`src/engine/world/world_motion.c`, `src/engine/world/tests/world_collide_selftest.c`,
`tools/playthrough/README.md`.

Verdict: the rule is narrow about which brush can fire it (only MISSION's `catarm`),
and it cannot fire twice in consecutive frames for the same actor. Its arithmetic is
not as narrow as claimed, however: the carry extrapolation is an empirical 2x
compensation that leaves a collider-radius-dependent error (reaches/exceeds the
selftest tolerances at ordinary radii), it silently drops the arm carry below
|turn delta| ~ 3.16e-4 rad while still using the 0.05 s step, and it has no player
guard or minimum-speed guard. I found no wall tunneling in the sweep code. Details
and counterexamples below.

## What I looked at / how I tested

- Read `evidence/catapult_throw.patch`, `src/engine/world/world_motion.c`,
  `world_collide.c`, `world_collide.h`, `world_effects.c`, `world.c`, `entity.h`,
  `world_collide_selftest.c`, `tools/playthrough/README.md`.
- Disassembled `evidence/SCRIPTS.RPC` with `evidence/rpc_dis`:
  `Mission_Catapult`, `Mission_CatAim`, `Mission_CatInstruct`, `Mission_CatFire`,
  `Mission_CatFindActors`, `Mission_CatThrowActors`, plus `-all` and a scan of every
  write to `+0x120` (script word offset 0x48) and every write to `+0x11c` (0x47).
- Built `world_collide_selftest.c` in the current tree (in `/tmp/kilo`, supplying
  stubs only for the absent `libasset.a`/`libpal.a` symbols): `PASS (0 failures)`.
- Built instrumented copies in `/tmp/kilo` that include the selftest source, to run
  `shot()` at extra frame times, with both axes, with brush radius 1 vs 200, and
  with actor radii 5/10/16/20/30. Also built the same selftest against a `/tmp` copy
  of `world_motion.c` with `throw_step` forced to return `dt` (rule disabled) to see
  exactly which assertions the rule is responsible for. No repository file other
  than this note was created or edited.
- Original engine: read `FUN_00462920` at `evidence/tnp_decompiled.c:89310-89570`;
  confirmed it uses the global frame time `DAT_006bc684` (the intentional deviation
  is not reported as a finding).

## Findings

### F1 — MEDIUM — the `ride` extrapolation is not dimensionally/kinematically exact; it depends on actor radius, and the error approaches the selftest limits

Where: `src/engine/world/world_motion.c:207-215`, especially `209` (`by/step`) and
`212-215` (`before = now - turned*(step-dt)/dt`, `extra += 2.0f * by / step`).

Evidence / failing input: in the selftest geometry, roll at pi rad/s, brush radius
200, actor radius 10, `dt = 1/144` (0.006944 s), the patch gives
`at = (-67.4869, 0, 91.4879)` vs the 0.05 s reference `(-64.7717, 0, 92.3734)`:
error `-2.72` in x (tolerance 3) and `-0.89` in z (tolerance 1.5). At
`dt = 1/1000`: `(-67.6514, 0, 90.9566)`, error `-2.88` / `-1.42`, almost exactly at
the test tolerances. At `dt = 1e-4`: `(-70.3000, 0, 60.0000)` (see F2).
Changing only the actor radius (which `WorldCollide_PushTurn` uses via
`(radius + l)/l`, `world_collide.c:2193`, while the ride term uses the actor origin
`p`, `world_motion.c:206-213`) gives:
- radius 10: `dt=1/144` error `(-2.72, -0.89)`;
- radius 16: `dt=1/144` error `(-2.90, -1.67)` — z already violates the 1.5
  tolerance; `dt=1/1000` error `(-3.11, -2.33)`;
- radius 30: `dt=1/144` error `(-3.34, -3.50)` — both tolerances fail.
The selftest hard-codes `actor()` radius 10 (`world_collide_selftest.c:249`);
nothing makes the production player that radius.

Why: `turned` is before-minus-after (`world_effects.c:834`), so line 212's
`before = now - turned*(step-dt)/dt` is actually the angle **future** by `(step-dt)`
(for roll in the test: after `-pi*dt`, computed angle `-pi*0.05`), and
`WorldCollide_TurnOffset(now, before)` is a forward displacement in the same sign as
`by`. Dimensionally both terms are length/time (displacement divided by step) and
added to velocity, then multiplied by `total[i] * dt` at
`world_motion.c:324-325`; sign is consistent. But for uniform turning the extra
displacement needed for the rest of the step is one `by'`, not `2*by'`: the code
adds `by_dt + 2*by_rest` (and `TurnOffset` is nonlinear because of the A^T B form
documented at `world_collide.c:1932-1938`). The factor 2 empirically compensates
for `PushTurn` only having been called with the short real `dt` by
`world_effects.c:817`; it cannot compensate exactly because the push scales with
`actor radius + pivot distance` while the ride term scales with the actor origin.
The isolated ride-only case (brush radius 1, so PushTurn does nothing) is much
worse: at 0.05 s `z=75.63`, at 1/144 s `z=89.13`, at 1/1000 s `z=90.96` — a 15-unit
frame-time dependence.

### F2 — MEDIUM — hard discontinuity: `ride` drops the arm carry when `sq3(turned) <= 1e-7`, but `throw_step` still uses 0.05 s

Where: `src/engine/world/world_motion.c:199` (`if (sq3(turned) > 1e-7f)`) vs
`throw_step` at `world_motion.c:173-178` and `step = throw_step` / `dt = step` at
`world_motion.c:311-314`.

Failing input: same selftest `shot` as above (roll pi rad/s, actor radius 10, brush
radius 200, velocity 600/0/1300) at `dt = 1e-4` s. `turned = pi*1e-4`, squared
`9.87e-8 < 1e-7`, so the whole turn-carry block is skipped; `throw_step` still
returns 0.05. Result `(-70.3000, 0, 60.0000)`, i.e. exactly the 0.05 s gravity/linear
step with **no arm carry**, versus 0.05 s reference `(-64.7717, 0, 92.3734)`
(32 units lower). At `dt = 1e-30` the same result occurs. At `dt = 1/1000`
(`turned = 3.14e-3`, just above threshold) the result is close but already at
`2.88/1.42` of the `3.0/1.5` tolerances. For a slower arm the threshold is crossed
at a larger dt (for rate r, |r*dt| = 3.16e-4). So "the arm throws him as in a step
of 1/20 s, however short the step is" is false for very short steps.

`dt = 0` itself is safe through `motion_step`: `world_motion.c:287` rejects
`!(dt > 0.0f)` before `throw_step`/`ride`; the probe returned the unchanged actor
`(-100,0,1)`, `v=(600,0,1300)`. But `throw_step`/`ride` individually are unsafe at
dt=0 if called directly: `throw_step` would return 0.05 for dt=0 and
`(step-dt)/dt` would divide by zero. The only guard is the caller.

At `dt` just below 0.05 the formula is smooth: dt=0.049999 gave
`(-64.7718, 0, 92.3734)` vs dt=0.05 `(-64.7717, 0, 92.3734)`; no practical issue
there.

### F3 — MEDIUM/LOW — `throw_step` has no player guard and accepts any `v[2] > 0`; the NO_RIDERS window is the whole arm swing

Where: `world_motion.c:173-178` (no `WC_F_PLAYER` test, `v[2] > 0.0f`, not `>= 1.0f`
and not a script-set flag); `world_motion.c:168-179`. Scripts: `Mission_CatFire`
sets bit 0x20 on `catarm` at `0x3bd9c-0x3bda5` and clears it only after
`WaitForActor(catarm)` at `0x3bdef-0x3bdf8`; `Mission_CatThrowActors` writes
`vx,vy,vz` (vz = 1300*scale, word 0x1f) with no player-type test in its body
(`0x3bf01-0x3bf7e`); `Mission_CatFindActors` builds the `thrown_actor` list.

Concretely: any actor with `WC_O_RIDING == catarm`, the bit set, a nonzero
pitch/roll `TURN_DELTA`, and `v[2] = 0.0001` gets the full 0.05 s step. That includes
the selftest's own actor (it has `MOVER`, not `WC_F_PLAYER`, and triggers). A
monster, dropped weapon or corpse **resting** on the arm with `v[2] <= 0` does not
meet it; but one that already has `WC_O_RIDING` before the script sets the bit (only
actors already riding can, because `land()` refuses to set riding while NO_RIDERS is
set, `world_collide.c:1639-1641`) and then receives any positive upward speed
(a script set, bounce, jump, `CatThrowActors` if it is in the list, or a tiny
numeric drift) will be moved by 0.05 s. Since the bit stays set for the whole swing
until `WaitForActor`, the triggering moment is not limited to the shot frame for
those actors. I could not fully decode `Mission_CatFindActors`' filter (whether
weapons/corpses enter its list); that part is unverified. The absence of a player
check and the `> 0.0f` threshold are verified.

Also `Entity_ConstAt(w->pool, riding)` at line 170 does not check
`ENTITY_FLAG_IN_USE`; a stale riding slot pointing at a dead polyobj whose old
bytes still show POLYOBJ|NO_RIDERS/turn delta would be accepted. `ride()` has the
same pre-existing pattern (`world_motion.c:187`), and `WorldEffects_OnDestroy`
clears riders' `+0x1b4` on destroy (`world_effects.c:1502-1505`), so this needs a
destroy/exit path that bypasses that hook; unverified, not a demonstrated failure.

### F4 — LOW — after `dt = step`, not every later consumer is 0.05-consistent

Where: `world_motion.c:307` (`turn(..., dt)` still uses the real dt, before
`step` is computed/assigned at 314); `world_motion.c:316-318` (`fly_through` uses
step); `world_motion.c:321-337`; `world_collide.c:1712-1715` (gravity), `1418`
(`surface_contact` `every = nearest(0.2/dt)`), `1884` (`0x12` message carries
`total[2]`), `land`/`landing` at `1612-1660`.

- Gravity/friction/sweep/landing geometry: `WorldCollide_Move` is called with
  dt=0.05, so `pull = 0.05*g`, `m.delta[2] -= pull*0.05`, velocity z reduced by
  `0.05*g`, and the sweep/`slide` length is `total*0.05`. That matches the reference
  0.05 s run the selftest compares to, and the probe's v[2] matches
  `1300 - g*0.05` at every tested rate. Friction runs only if `WC_F_GROUNDED` after
  the move, so on a normal upward throw it is usually skipped.
- Inconsistent: actor self-turn (`turn`, line 307) and `preMotion` use real dt
  while position/gravity use 0.05; a thrown player's own yaw/pitch/roll advances
  only dt while it moves 0.05. `surface_contact` at step=0.05 computes `every = 4`
  instead of 12 at 60 fps, so the special-surface message probability per *tick*
  triples on that frame (only one tick is affected). `WorldCollide_SendMessages`
  passes `total[2]` to message `0x12` (`world_collide.c:1884`), and `total` includes
  the inflated ride carry; on a steep-face hit in the thrown frame the message
  reports a velocity larger than the actor actually retains. (Retail also passes
  the carry-inclusive total, but the patch makes that extra much larger at high
  frame rates.)
- Landing/damage: the mover itself applies no damage; `land()` uses dt only in
  `surface_contact`/`surface_change`, and its `0x13` message uses `m.velocity[2]`
  (`m.velocity` is copied before the carry is added, so it is not inflated).
- Time/clock drift: `world->time` and `world->stats.ticks` advance by real dt
  (`world.c:397-399`); only the entity's position/velocity advance by 0.05 on the
  throw frame. That is a one-frame lead of ~0.033 s at 60 fps (0.043 s at 144 fps)
  for that actor, not a persistent clock drift, provided the rule fires once.
  Script timers/animation/camera/net interpolation see the actor jump ahead by that
  amount relative to the world. If the rule were hit on multiple actors on the arm,
  each gets the same one-frame lead independently.
- MAX_SPEED is checked at `world_motion.c:302-306` before `ride()` adds the carry;
  the carry is not rechecked. At the tested catapult rate/times the carry stayed
  below 10000, but with a large `TURN_DELTA` or unusual dt/rate the post-ride total
  could exceed the limit for one sweep.

### F5 — LOW — `tools/playthrough/README.md` says more than the code guarantees

Where: `tools/playthrough/README.md:160-164`.

- "the arm throws him as in a step of 1/20 s, however short the step is ... and he
  lands on the mattress unhurt at 10 to 144 steps a second": for 10-20 steps/s
  dt >= 0.05, so `throw_step` returns `dt` (`world_motion.c:173`); the rule does
  nothing there (at exactly 20 the native step is already 1/20 s). At `dt <= 1e-4`
  the `sq3(turned) > 1e-7` threshold drops the carry (F2), so "however short" is
  not true either. The phrase "10 to 144" may be true from separate playthrough
  measurements, but it is not something this code path ensures for 10-19.9 steps/s;
  I could not run the playthroughs here, so that empirical claim is unverified.
- The selftest only checks one-frame displacement/velocity for 25-144 steps/s; it
  does not check landing on the mattress, health, or uneven frame times. Those
  README claims are not exercised by the code in this copy (unverified).
- The original-vs-port table (15/20/30/45/50/60/72), "player_ai 0x924b", "x -1450",
  and "same, to the digit" are measurements/script claims I did not reproduce;
  marked unverified.

## Answers to the six questions

1. **throw_step conditions / other actors / two frames.**
   - Brush flag: across all 52 functions that write `+0x120` (word 0x48), only
     `Mission_CatFire` ORs bit 0x20 (`0x3bd9c-0x3bda5`). No other shipped script
     sets it, and the primitives/engine only clear or set other `+0x120` bits
     (`moveActor` clears bit 17, `world_effects.c:781` clears 0x20000/0x2000000);
     entity init is 0. I found no second no-riders brush.
   - Moments: `Mission_CatFire` keeps the bit set from before `TriggerPolyobj` until
     after `WaitForActor(catarm)` clears it at `0x3bdef`; `poly_move` clears
     `TURN_DELTA` every tick (`world_effects.c:777`), so a stationary arm does not
     leave a stale tipping signal. A rider that only starts standing on the brush
     during that window cannot acquire `WC_O_RIDING` because `land()` refuses while
     NO_RIDERS is set (`world_collide.c:1639-1641`).
   - Two frames in a row: no for a moving throw. `ride()` sets `WC_O_RIDING = -1`
     unconditionally (`world_motion.c:191`), and `land()` will not put it back on the
     NO_RIDERS brush. Probe: frame 0 ends `riding=-1`; frame 1 is a normal short step
     (vz 1180 -> 1140, z rises 19 not 0.05 s worth). The only no-move corner is
     `wants_to_move` returning at `235-238` (resting, still, v[2]<1) before `ride`:
     then `riding` stays set and `Entity_SetVelocity(...,0,0,0)` zeroes v[2], so
     `throw_step` cannot fire again next frame.
   - Monster/weapon/corpse: no player guard and `v[2] > 0.0f`; a merely resting one
     (v[2] <= 0) does not trigger, a bumped/jumping/script-launched one does (F3).
     `Mission_CatThrowActors` has no player filter. Whether `CatFindActors` includes
     those classes is unverified.

2. **Later uses of dt after `dt = step`.** Gravity, friction, the sweep length,
   `Begin` delta (overwritten), `land` geometry, and reported speed are consistent
   with an emulated 0.05 s frame; `turn`/`preMotion` stay on real dt, `surface_contact`
   changes its per-tick random rate, and message `0x12` carries the carry-inflated
   `total[2]` (F4). World clock does not drift; one frame of ~0.033-0.043 s lead for
   the entity, not cumulative unless triggered again.

3. **ride sum.** Dimensionally correct (length/time) and sign-consistent (the
   computed `before` is the future angle; `TurnOffset(now, before)` is forward in the
   same direction). But the factor 2 is empirical, not the one `by'` a uniform
   continuation needs; the total `by_dt + 2*by'` overshoots in the isolated case and
   approximates the combined `PushTurn + ride` at 20 fps only for the selftest's
   radius. At dt just below 0.05 it is continuous. At 1/1000 it is within 0.12/0.08
   of the selftest tolerances, and at ~1e-4 the `sq3(turned)` gate drops the carry
   entirely while step stays 0.05. At dt=0 `motion_step` returns at line 287 before
   any division; `ride` itself would divide by zero if called with dt=0.

4. **Longer sweep through wall/into arm.** No tunneling found: `sweep` is a
   continuous swept-box trace over the full `m.delta` (`world_collide.c:985-993,
   1267-1317`), `slide` advances 95% to the nearest hit, and brushes/world/actors
   are all tested; there is no fixed sub-step or displacement clamp that a 3x longer
   delta would jump. A longer sweep can of course reach a wall the short sweep would
   not, which is intended; it does not pass through. It resolves collisions against
   the arm's *current* pose (only dt-advanced) while the actor uses a 0.05 s arc, so
   the geometry/arc pair is inconsistent by up to (step-dt)*rate; I found no
   penetration/collision failure in the probe, but this pose mismatch is unverified
   in the real map.

5. **Selftest checks without the rule.** Not each check fails. With `throw_step`
   forced to return `dt`, `throwing()` reports exactly 21 failures: all 3 checks at
   each of 25/30/45/50/60/72/144 (x, z, v[2]) fail. The other 10 assertions still
   pass: 15 fps v[2], 20 fps v[2], "the arm adds to his height" (its `ref` is taken
   at dt=0.05, where `throw_step` returns dt anyway), all four `other[]` cases, and
   "nor one who does not go up". So 21 assertions demonstrate the rule; 10 are
   negative/regression checks (and the 0.05 reference is a rule-off run).

6. **README text vs code.** See F5: the rule does nothing for 10-19.9 steps/s, is
   disabled by the turn-delta gate for very short steps, and the selftest does not
   test landing/health/uneven frames; several quantitative claims are unverified
   measurements. The README does correctly identify PD-WM4 in `world_motion.c` and
   the original's frame-time dependence.

## Checked and found right

- `throw_step` guards `on == NULL`, POLYOBJ, NO_RIDERS and uses the constants from
  `world_collide.h` correctly (`world_motion.c:170-178`).
- `poly_move` clears `TURN_DELTA` on every call, including early returns
  (`world_effects.c:777-783`); no stale tip across a stationary tick.
- `ride()` clears the riding slot before returning on NULL and on every normal call
  (`world_motion.c:191-193`), and `land()` clears/sets riding consistently with
  NO_RIDERS (`world_collide.c:1639-1641`).
- The new selftest passes as shipped (`PASS (0 failures)`) and the current patch's
  chosen tolerances pass for the hard-coded radius 10 and tested 25-144 rates.
- Gravity/friction/sweep/landing with 0.05 are coherent with the 20 fps reference
  used by `throwing()`; v[2] at 60/72/144 equals the 20 fps reference exactly
  (`1180.00000`), as the patch intends.
- At dt=0 `motion_step` returns before the rule; at dt just below 0.05 the output is
  continuous with the dt=0.05 reference.
- No wall-tunneling mechanism found in the longer sweep for a 0.05 s step.

## Resolution (author, after the audit)

| Finding | Result |
|---|---|
| F1 the push reckons with the rider's radius | No change, said in the code: met to a few units. In the game itself the player landed unhurt in every one of 73 shots at 13 rates from 10 to 144 and with uneven steps, from four places. |
| F2 no carry under about 1/10000 s | Not reachable: the main loop holds the game to about 60 steps a second (`ENGINE_TARGET_FRAME_SEC`), and a step is never under 1/1000 s (`FRAME_SHORTEST`). |
| F3 no test for the player | No change: whoever the script throws off the arm flies as at 20 frames a second, the player or not. |
| F4 the actor's own turn, the odds of a surface message | No change: one frame. |
| F5 README | **Fixed**: when the step is shorter; what was run; the game makes about 60 at most. |
