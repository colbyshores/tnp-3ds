# Actor Physics Verification

**Reviewer model:** `litellm/deepseek-v4.1-flash`
**Variant:** `high`
**Scope:** `src/engine/world/world_collide.c/.h`, `world_motion.c`, the polyobj mover in `world_effects.c`, the motion pass in `world.c`.
**Retail evidence:** `evidence/tnp_decompiled.c` (addresses `0x461700`, `0x462920`, `0x467c20`, `0x46f1b0`, `0x46d470`, plus callees named below).

## Verdict

**The port is substantially faithful on the main mover loop, messages and brush-push structure, but it is not equivalent as written.** I found five concrete code/robustness discrepancies (one high, two medium, two low) and documented-contract mismatches:

- actor turning misses retail's pre-step near-target snap, and can turn *away* from a target forever when the speed sign opposes the destination;
- ledge-angle selection expands edge planes by hull reach, which retail's `0x4615e0` does not do;
- `PushLinear` projects the shoved actor's progress onto the post-move `m.delta` instead of the saved intended displacement, so vertical and steep-slope pushes compute the wrong blocked fraction;
- the `preMotion` callback is invoked without a liveness/slot check afterwards, so a callback that destroys or destroys+respawns the slot leaves the motion pass operating on a dead or newly allocated actor;
- `WorldCollide_Finish` is public and divides by `dt` without a guard.

The fixed-size event/touch lists are memory-safe (they truncate), NaN velocity is caught by the `MAX_SPEED` test, and I found no out-of-bounds index in the collision-grid walks. The remaining mismatches I checked are either faithful or documented port decisions.

## Findings

### AP-01 — HIGH — actor turn misses retail's pre-step near-target snap and can diverge indefinitely

- **File:** `src/engine/world/world_motion.c:103-118` (`turn`, citing `0x46f1b0`).
- **Retail evidence:** `evidence/tnp_decompiled.c:97686-97713` computes `abs(speed) > 0.001`, then **before moving any axis** snaps an axis whose `abs(dest - now) < 0.01` to `dest`, clears its speed to zero, clears the active flag, and posts `0x39`/`0x3a`/`0x38` when bit `0x10` is set. Only after those three pre-snap tests does it integrate the still-active axes (`97714-97755`).
- **Concrete failing scenario:** Actor pitch `now=0.0`, target `dest=0.005`, turn speed `-1.0 rad/s` (size `>0.001`), turn-message bit set. Retail enters the `abs(dest-now)<0.01` branch at `97690-97696`, sets pitch to `0.005`, speed to `0`, and queues `0x39`. The port skips that branch because its `if (!(fabsf(dest-now) < 0.01))` is false; it then integrates `dir=+1` times `speed=-1`, storing a negative angle. The post-step sign test still says `now <= dest`, so it considers the step valid, leaves the turn speed negative and queues no message. Every later tick moves the angle further negative.
- **Secondary ordering defect:** retail pre-snaps all axes in pitch/roll/yaw order and then integrates active axes in pitch/roll/yaw order. When pitch crosses its target while roll is already within `0.01`, retail queues `0x3a` before `0x39`; the port's single loop queues `0x39` before `0x3a`.
- **Fix:** mirror `0x46f1b0` exactly: first loop over pitch/roll/yaw doing the `<0.01` snap and message (clear per-axis active flags), then a second loop integrating only still-active axes with the sign-crossing test.

### AP-02 — MEDIUM — ledge angle expands edge planes by hull reach; retail uses unexpanded edge planes

- **File:** `src/engine/world/world_collide.c:950-959` (`ledge_angle`, citing `0x4615e0`).
- **Retail evidence:** `0x4615e0` (`evidence/tnp_decompiled.c:88689-88699`) iterates the floor face's prebuilt edge-plane list and computes
  `t = -(m.x*from.x + m.y*from.y + m.z*from.z + m[3]) / (m·d/|d|)`.
  Those edge planes are built by `0x46d6a0` as the normalized face-plane/edge cross product with `w = -(n·vertex)` (`evidence/tnp_decompiled.c:96500-96517`); there is **no** hull-radius expansion. The port instead computes
  `t = -((m·from - m·a - reach(&k,m)) / (m·u))` (`world_collide.c:958`), subtracting a radius/height-dependent reach from every edge plane.
- **Concrete failing scenario:** A player hull (`radius/height` non-zero) walks toward a ledge whose floor face has two edges crossed by the path with different edge-normal z components (e.g. one vertical edge and one sloping edge). Retail's edge packet chooses the first plane crossed at the unexpanded face boundary. The port adds `reach/vd` to each candidate `t`, which differs per plane because `vd` and `reach` differ, so it can select a different "first" edge and emit a different direction in message `0x10`. `reach` is also nonzero for the probe's `radius=1` non-player case.
- **Fix:** omit `reach(&k,m)` and use the raw edge-plane constant (`m·at - m·a`), matching `pfVar1[3]`. Keep the winding-independent orientation (orientation does not change `t` because it flips numerator and denominator together).

### AP-03 — MEDIUM — `PushLinear` blocked fraction projects onto post-move `other.delta`, not the saved intended displacement

- **File:** `src/engine/world/world_collide.c:1419-1424` (`WorldCollide_PushLinear`); the same block is fed by `shove` at `1352-1364`.
- **Retail evidence:** `0x467c20` (`evidence/tnp_decompiled.c:92551-92555`) computes and saves the intended pushed vector in locals
  `local_324/local_328/local_32c` (z/y/x), length `fVar17`. After running the actor move it computes the blocked room at
  `92588-92590` as
  `((h.dist - 1.5) + (went · (local_32c/local_328/local_324)) / fVar17) * 0.95`.
  Those locals are separate from the move block's delta. The port computes the dot with `other.delta[0..2]`, which is the move block after `WorldCollide_Move` has run.
- **Why it differs systematically:** `WorldCollide_Move` zeroes `m->delta[2]` at entry (`world_collide.c:1090-1094`) after copying `dz` into up/down, so on the normal move path `other.delta` has **lost its z component**. In the steep-floor branch `slope_slide` overwrites `m->delta[0..2]` with the fall-line vector (`world_collide.c:921-923`). The comment at `1420` ("other.delta has lost its z in the move, as retail's block has") is therefore wrong about retail: retail's projection uses the saved locals, not the block delta.
- **Concrete failing scenario:** A lifting brush pushes a resting actor upward (`d.z > 0`) while the actor can only move partway vertically (e.g. low ceiling) and is therefore "held". Retail credits `went.z` in the projection along `d`; the port's dot product sees `other.delta.z == 0`, so the projection is smaller or negative, producing an unnecessarily small `take`/fraction, and consequently can change whether the brush is slowed and whether `0x14` is posted. A steep-slope shove also projects onto the slope-slide delta rather than the intended push vector.
- **Fix:** compute and save `d[3]` before `shove`, and use `went · d / len3(d)` in the room expression (not `other.delta`). This is also the vector already available at `1412-1414`.

### AP-04 — MEDIUM — `preMotion` can destroy or recycle the slot, after which the motion pass continues on stale/new actor data

- **File:** `src/engine/world/world_motion.c:248-250` (callback call), then use of `e` through `world_motion.c:250-283` and `WorldCollide_Finish` (`world_collide.c:1207-1224`).
- **Retail evidence / port contract:** `WorldPreMotionFn` is a public hook (`world.h:299-303`) documented as an intent override, not as allowed to destroy its actor. Retail has no such hook; the retail actor pass never calls arbitrary callbacks between reading and writing an entity.
- **Concrete failing scenario:** A `preMotion` callback calls `Entity_Destroy(pool, slot)` (or `WorldEffects_OnDestroy`-driven destruction). Because `Entity_At` returns the fixed slot storage even when `ENTITY_FLAG_IN_USE` is clear, no NULL dereference occurs, but the motion pass continues with the dead slot: `Entity_GetVelocity` reads stale bytes, `turn` writes stale fields, `wants_to_move` may move the dead slot, and `WorldCollide_Finish` writes origin/velocity/flags back into a non-live slot. If the callback instead destroys and immediately respawns a new actor in the same slot, the outer tick applies the dead actor's state and `m.self` to the new actor in the same frame. This is slot-reuse corruption rather than an OOB write.
- **Fix:** after `preMotion`, recheck `Entity_IsLive(world->pool, slot)` and reacquire the entity pointer; return if the slot is no longer the same live actor. Also document that `preMotion` must not destroy or recycle the slot, or snapshot a generation/stamp and verify it before `WorldCollide_Finish` writes.

### AP-05 — LOW — public `WorldCollide_Finish` divides by `dt` with no `dt > 0` guard

- **File:** `src/engine/world/world_collide.c:1223` (`len3(moved) / dt`).
- **Evidence:** `world_motion_apply` checks `dt > 0` at `world_motion.c:242`, and `WorldCollide_Move` rejects nonpositive dt at `world_collide.c:1083`, so the normal frame path is safe. `WorldCollide_Finish` is declared public in `world_collide.h:109` with no documented precondition and does not check `dt`.
- **Concrete failing scenario:** A harness or alternate driver calls `WorldCollide_Begin(..., dt=0, &m)`, fills/moves the block, then calls `WorldCollide_Finish(w, &m, 0)`. If `moved.x/y` are nonzero, `WC_O_SPEED` becomes `inf`/`NaN` (and the corresponding header contract promises measured speed). This is not reachable through `World_Tick`, but is a division-by-zero in a public entry point.
- **Fix:** if `!(dt > 0.0f)`, set speed to `0.0f` (and heading to wrapped yaw) or reject the call. A similar unconditional divide exists in `ledge_angle` at `world_collide.c:958` before the `fabsf(vd) > 0.0001` test; move the `vd` guard before the division.

### AP-06 — LOW/MEDIUM — documentation claims that the delivered code does not implement

- **File:** `src/engine/world/world_motion.c:22-25` (`PD-WM1`) and `src/engine/world/world.h:500-535`.
- **Actual code:** `World_Tick` runs **all** scripts in the first loop (`world.c:398-423`) and only then runs the motion hook in a separate second loop (`world.c:427-430`). Thus a slot-500 script that writes another actor's velocity is seen by that actor's move in the same tick; the comment's claim that motion runs "right after each actor's own script" and that "an actor therefore moves before the scripts of later slots have run" is false. The separate retail-style ordering decision (actors before effects/brushes) is in `world.c:424-430` and `world_effects.h:21`, but the stated mechanism contradicts it.
- **Stale contract in `world.h`:** `world.h:500-535` describes a different motion engine: gravity then XY friction performed before building a `PhysMoveBlock`, a velocity-nonzero gate (`WORLD_MOTION_MIN_SPEED_SQ`), `Phys_SlideMove`, and removal of the velocity normal component. `world_motion.c` implements `0x462920`/`0x461700`/`0x46f1b0` directly: gravity is applied inside `WorldCollide_Move` to delta and at the end to velocity (`world_collide.c:1085-1089,1161-1162`), friction is 3-D-length based and applied after the move only when grounded (`world_motion.c:122-132,280-282`), and sliding/step/slope logic is `world_collide.c`.
- **Concrete consequence:** anyone implementing intent against `world.h` (for example expecting gravity/friction before sweep or a nonzero-velocity gate) will get different motion from the actual `World_Tick`. Fix both comments/contracts to describe the implemented behavior, or mark `world.h:500-535` as superseded.
- **Additional narrow doc mismatch:** `world_collide.h:104` says `WorldCollide_Move` returning 0 means "the entity must keep its old state", but `world_motion_apply:268-269` has already cleared `WC_F1_RESTING|WC_F1_ON_ACTOR` in the entity before the call and does not restore them when the move refuses (retail `0x462920` also clears those flags before `0x461700`; it skips only the write-back). The statement is only true for origin/velocity/flags0, not flags1.

## Checks that held up (not findings)

- **Gravity/friction order and speed limit:** gravity is applied to `m->delta[2]` before the move (`world_collide.c:1085-1089`) and `m->velocity[2] -= pull` at the end (`1161-1162`), matching `0x461700:88740-88747,89299-89301`; friction after the move only when `WC_F_FRICTION` and `WC_F_GROUNDED` (`world_motion.c:280-282`) matches `0x462920:89490-89495`. Friction uses full 3-D speed and scales only x/y (`world_motion.c:127-131`), matching `0x46f0b0:97619-97634`. `MAX_SPEED=10000` is checked per axis before turn/move and zeroes all three components on failure/NaN (`world_motion.c:250-254`, retail `0x402b80:1411-1422`).
- **Landing/messages:** `0x13`/`0x11` ground-event arguments, `0x15` on-actor event, `0x0f` face flags-as-bits, `0x12` vertical velocity/flags/angle/nz, `0x10` ledge at/angle, `0x17` and `0x43` surface-change polarity all match `0x461700:88978-89130` and `0x45e790` (`86626-86696`). The `0x16` periodic-surface payload encoding matches the retail bit-group mapping at `0x460d80` (it is equivalent to `(flags>>25)&7` on the nonzero `0xe000000` domain; I initially suspected a mismatch and falsified it).
- **Steep-slope and slide constants:** `0.95`, `0.99`, `0.707`, `0.25`, `1.0` step margins, the `(1-f)*ph_friction` residual tangent, and the x/y velocity-duplication quirk in `slope_slide` (`world_collide.c:921-923`) match `0x460eb0` and `0x4612c0`.
- **Brush push geometry/order:** per-axis destination clamp and `free > 0.99` snap/velocity clear (`world_effects.c:699-719`), contact distance `k=(len+1-dist)/len`, threshold `len(d)<=0.5`, `NO_PUSH` vs `CRUSH` precedence, and `0x11` vs `0x14` argument order match `0x467c20:92400-92910`. Open-face/ghost-brush sweep selection in `sweep_brush` also matches retail's post-best-face test at `0x45fec0:87773-87834` (both choose the nearest face first, then classify open/ghost as touch; I considered this a bug and falsified it).
- **Fixed-list safety:** `WC_MAX_TOUCH=64` and `WC_MAX_EVENT=32` are bounds-checked (`add_event:786-788`, `sweep_brush:654-658`), unlike retail's overflowing fixed stack. `brush_meets` bounds-checks actor/brush extents and the `l<1e-6` pivot case is an explicit PD-WC4 decision; `WorldCollide_TurnOffset` matches the `Rz(yaw) Rx(pitch) Ry(-roll)` rigid-displacement convention for the axis cases I checked.

## What I did NOT verify

- **x87 hidden arithmetic / exact floating-point bit match.** The decompilation drops x87 intermediates, fast-sqrt LUT usage (`0x46d090` / `0x43e6e0`), and the exact `0x460d80` RNG conversion/rounding. I did not verify exact last-bit equality, NaN payload behavior, or the `0x43f3c0`/`0x43edb0` matrix composition for **brush tilts on a second axis**; PD-WC4 is a genuine acknowledged divergence there, not something I proved equivalent.
- **Exact hull clip geometry** (`clip_face`, `nearest_plane`, `clip_plane`, `0x465080`, `0x4656d0`, `0x466cd0`): I spot-checked orientation/sign conventions and the strict/round split, but did not exhaustively test every face-edge/ellipsoid configuration.
- **Runtime execution:** I did not build or run `world_collide_selftest`, `world_motiontest`, or the game. Findings are from source vs. retail decompilation and static concrete scenarios. In particular I did not test a live mixed no-clip/solid brush, a tilted rotating brush, or a real preMotion slot recycle.
- **Caller/engine integration outside the named files:** how `WorldEffects_Tick` is scheduled relative to `World_Tick` (documented in `world_effects.h:21`), script message delivery, entity pool teardown, renderer/netcode, and console cvar updates. I also did not audit the full `0x467c20` tick/initialization paths beyond the linear/turn push and destination sections.

## Resolution

Added by the drafter (Claude Opus 5.6), not by the reviewer above. Each finding was checked
against the retail listing and, where the listing hides stack layout, the machine code of
`tnp.exe`. Tests are in `src/engine/world/tests/world_collide_selftest.c`; "fails without"
means the test was run against the old or the proposed code and failed there.

| Finding | Outcome | Test |
|---|---|---|
| AP-01 main claim (axis within 0.01 is not snapped, diverges with a negative speed) | **Does not hold.** The old loop guarded only the *turning* with `!(abs(dest-now) < 0.01)`; an axis within 0.01 fell through to the snap below it. | "within 0.01 it snaps even with a negative speed": passes on the old code too |
| AP-01 secondary claim (order of arrival messages) | **Holds, fixed.** `turn()` now has retail's two passes (`0x46f253`-`0x46f377`, then `0x46f37b` on). Severity is low: only the order of `0x38`/`0x39`/`0x3a` within one frame changes. | "axes already on target report first": fails without |
| AP-02 | **Does not hold, code kept.** The unexpanded `w` that `0x46d6a0` stores is plane `+0x10` (`fstp [eax+0x10]` at `0x46da19`). `0x4615e0` adds plane `+0x0c` (`fadd [ecx+0xc]` at `0x46168b`), which only `0x465080` writes (`fstp [esi+0xc]` at `0x4652c1`): the plane pushed out by the hull. The ledge probe has just set it for this face, and the loader gives world faces a non-zero `+0x7d` (line 124301), so `0x46db10` does not drop the cached planes in between. | "0x10 picks the edge the hull crosses first": fails with the proposed change |
| AP-03 | **Does not hold, code kept.** `local_32c/328/324` are not separate locals. The pushed actor's block starts at `esp+0x120` (`0x467f77`, passed to `0x46d150`), so `esp+0x13c..0x144` is its `+0x1c..+0x24`, the delta. It is read again at `0x468133`-`0x46814c`, after `0x4627a0` ran at `0x46804a` and cleared its z. | "a rider under a ceiling stops the lift outright": retail 0, proposed change 0.178 |
| AP-04 | **Accepted, fixed** (port hook, no retail counterpart). After `preMotion` the slot is dropped if it is no longer live, or now holds a polyobj or subactor. A new ordinary actor in the slot is moved from its own fields, all of which are read after the hook. Nothing in the engine installs this hook today. | "whose slot is then not moved": fails without |
| AP-05 | **Accepted, fixed.** `WorldCollide_Finish` reports speed 0 when `dt <= 0`; `ledge_angle` tests `vd` before dividing (no change in result). | "no time, no speed (not inf)": fails without |
| AP-06 | **Holds, fixed.** `PD-WM1`, the motion section and hook comment in `world.h`, and the `WorldCollide_Move` contract describe the code as it is. | comments only |

**Found while checking AP-02, since fixed: the collision outline.** Retail's loader
(`0x494aec`-`0x494c74`, lines 124218-124290) drops reflex corners (turn below -0.01, starting
over after each one, never below three corners) from the list the hull tests clip against
(face `+0x7d` / `+0x80`, read by `0x46d6a0`). The port clipped against every corner. The
loader now stores the reduced list (`Map_ConvexOutline`), only for faces that lose a corner:
1.3-3.3 KB per map. `vertices[]`, which the renderer uses, is untouched. A player's rounding
(`0x465f40`, `0x467430`) keeps using every corner, as in retail, and now handles non-convex
faces: crossing-number inside test and retail's edge walk.

Measured on COMPANY, ZOO, RIVER, BAMC, MALL and PRISON:

- *Walks.* The same 950-frame scripted walk, old and new code run on every trace: 581266
  traces, 48480 hits, 3190 of them on reduced faces. **0** gained or lost a hit or moved it by
  more than 0.01; 3 hit a different face at the same distance. Final states are identical.
  Control: an old hull one unit fatter shows up at once (168 of 171 player sweep hits in 300
  frames of COMPANY).
- *Direct probes.* 64 random probes at every reduced solid world face, as a player and as
  another actor: 47 of 307072 differ by more than 0.25 (one gained hit, none lost), worst
  31.7 units, on 15 face/hull combinations.

Tests: "face outlines" in `world_collide_selftest.c`; "the loader stores the reduced collision
outlines" in `world_motiontest.c` (needs a pack).
