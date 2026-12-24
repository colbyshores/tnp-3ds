# Verification: turn_rows / WorldCollide_TurnOffset / push_offset / push_turn

Model: deepseek-v4.1-flash (litellm/deepseek-v4.1-flash)

Scope: `turn_rows`, `WorldCollide_TurnOffset` (0x4627e0 with 0x43f3c0), `push_offset` /
`push_turn` (0x467c20 lines 92770-92830, 0x43edb0). Read-only audit; no workspace files edited
other than this note. I simulated the decompiled routines in Python (literal transcription of
the loops and byte offsets) and compared them with the new port code; the simulation scripts
live outside the workspace.

## Verdict (short)

The matrix product and order, the construction of M for ordinary single/two-axis turns, the
scale k and the 1-unit threshold all match the decompiled original. The swinging-arm test
numbers do follow from the original formulas (not merely from the port). One narrow edge case
in how M is formed differs from retail (exact-zero turn component with non-zero angular
speed), plus the retail 1e-6 dead-band is not reproduced. Details below.

## Findings

### F1 (MEDIUM, narrow reachability) — M (the non-turning angles) is keyed on the step, retail on the angular speed

- Port: `src/engine/world/world_collide.c:2161-2166` keeps an axis's angle in `still[]`
  whenever `turn[i] == 0.0f`, and zeroes it only when the *step* component is non-zero.
- Original: `evidence/tnp_decompiled.c:92640-92718` decides per axis with
  `local_438 = (0.001 < ABS(param_1[0x5c]))` (and `local_434` / `bVar5` for 0x5d/0x5e),
  i.e. on the angular *velocity* copied into the move block by 0x46d150
  (`evidence/tnp_decompiled.c:96195-96203`, entity +0xc4/0xc8/0xcc). Whenever that velocity
  exceeds 0.001 the corresponding `local_410`/`local_40c`/`local_408` (rest angle) is set to 0
  *even if the clamped step is exactly 0*.
- Concrete failing input: brush with `pitch=0.3`, `roll=0`, `yaw=0.5`, non-zero pitch turn
  speed (e.g. 1.0 rad/s) whose destination equals the current pitch (0.3). `poly_move`
  (`src/engine/world/world_effects.c:809-817`) clamps the pitch step to
  `dest - before = 0`, so `PushTurn` receives `turn = (0, -0.2, 0)`.
  - Port `push_turn`: `still = (0.3, 0, 0.5)`, `rest = Ry(-roll0) Rx(0.3) Rz(-yaw)`, so the
    displacement is `M D x - M x` with M containing `Rx(0.3)`.
  - Retail 0x467c20: pitch velocity > 0.001 ⇒ `local_410 = 0`, so retail's `rest` has pitch 0
    and `turn[0] = 0`. The two displacements differ substantially (a 0.3 rad extra rotation
    in M), not a rounding difference.
- Note this is exactly the "component is exactly 0" case in question 2. For a turn about two
  axes with both steps non-zero, or a turn about one axis with the other angle held, port and
  original agree (both zero the turning axes and keep the others). Even with the
  `poly_move` caller's own `fabsf(turn[i]) > 0.001` gate (`world_effects.c:812`) this
  mismatch happens only when the speed gate is true and the clamped step becomes exactly 0
  (at/overshooting the destination). I did not find another caller that passes such a step.
- Evidence looked at: decomp lines 92640-92718, 92719-92720, 96195-96203; port lines
  2161-2166, 2171-2176, 2224; `world_effects.c:809-817`.
- Verified by reading/simulating the decompiled logic; the one-frame reachability claim is a
  reading of `poly_move` (not run in the engine).

### F2 (LOW) — retail's 1e-6 dead-band for an axis rotation is not reproduced

- Original `0x43f3c0` (`evidence/tnp_decompiled.c:53344-53367`, `53404-53427`) and
  `0x43edb0` (`53111-53134`, `53180-53203`) only rotate a block when
  `1e-06 < ABS(angle)`; otherwise that block stays exactly identity.
- Port `turn_rows` (`src/engine/world/world_collide.c:1914-1929`) calls `sinf`/`cosf`
  unconditionally.
- Concrete input: a still (non-turning) yaw of `5e-7` rad. Retail's M uses identity for yaw;
  port's M rotates by 5e-7. With the test's ~110-unit arm the displacement differs by
  ~1e-4 units, which could only matter right at the strict `> 1.0` push threshold
  (`world_collide.c:2199`, original `92826-92827`). Also any turn component in
  `(0, 1e-6]` is a real rotation in the port and identity in retail's D.
- Severity LOW; numeric impact estimate is mine (mark impact unverified in engine), the
  threshold difference itself is directly in the decompiled code.

### F3 (LOW, documented divergence, not a regression) — actor exactly at the brush pivot

- Original `evidence/tnp_decompiled.c:92788-92813`: when `len(actor - brush) < 1e-6` the code
  sets a touch record, calls `FUN_0045e640`, then `goto joined_r0x0046882c` with the same
  `iVar4`; I read `FUN_0045e640` (`86518-86568`) and it does not advance `iVar4` or its grid
  next pointer (it only writes the mover's +0x154 list). So retail never gets past that actor.
- Port `src/engine/world/world_collide.c:2190-2191` does `continue;` (PD-WC4), skipping it.
  This is a deliberate port guard; no caller depends on the retail hang. Mentioned for
  completeness because the diff changed the PD-WC4 wording.

### F4 (LOW / style) — `push_offset` takes matrices by non-const pointer

- `src/engine/world/world_collide.c:2139` declares `float after[3][3], float rest[3][3]`
  although it only reads them. No functional effect; noted only because everything else in
  the new code uses const where possible.

## Question-by-question

### Q1. Matrix product / order / transposes / roll signs, and a hand example

Yes, the port matches the original: `turn_rows(angle)` is the brush pose matrix
`Rz(yaw) * Rx(pitch) * Ry(-roll)`, and `WorldCollide_TurnOffset(from, to)` computes
`A^T B = A^-1 B` applied to `d = point - pivot`, then subtracts `d`.

Evidence:
- `turn_rows` (`src/engine/world/world_collide.c:1914-1929`) was checked against a literal
  simulation of `FUN_0043eb10` (`evidence/tnp_decompiled.c:52920-53037`): both give
  `Rz(yaw) Rx(pitch) Ry(-roll)` for random triples (roll sign is `Ry(-roll)`, matching the
  decompiled `fsin(-param_1[1])` at 53019-53028 and the port's `m[0]={cr,0,-sr}`).
- A literal simulation of `FUN_0043f3c0` (`53276-53491`) gives
  `pose(param_1)^T * pose(param_2)`; matched the port's `r[k]` product to ~1e-16 (double) for
  random inputs. In `FUN_004627e0` (`89266-89305`) the arguments are `param_1 = old` and
  `param_2 = new` (see Q2/Q4 for why), so the original computes `A^-1 B` with
  `A = pose(from)`, `B = pose(to)`.
- Stack/output mapping in `0x43f3c0`: `param_3..param_5` write the rows of the final matrix
  (`53482-53490`), and `0x4627e0` lines `89297-89303` applies those rows as `R d - d`
  (`local_24/local_20/local_1c` = row 0, etc.); port `1945-1948` does the same.

Worked example by hand from the decompiled code, two non-zero angles:
`from = (pitch=0, roll=0, yaw=0.5)`, `to = (pitch=0, roll=-0.2, yaw=0.5)`, pivot 0,
`point = (-100, 10, 1)` (the selftest's `swinging_arm`).
- `0x43f3c0` with `param_1=from`, `param_2=to`:
  - `param_1` blocks: `Z_a = Rz(-0.5) = [[c,s,0],[-s,c,0],[0,0,1]]`, `X_a = I`, `Y_a = I`
    (lines `53344-53367`; note the +sin at [0,1] = `Rz(-yaw)`). `P_a = Y_a X_a Z_a = Rz(-0.5)`.
  - `param_2` blocks: `Z_b = Rz(+0.5)`, `X_b = I`, `Y_b = Ry(-(-0.2)) = Ry(0.2)`
    (`53404-53427` use `sin(-param_2[i])`; `Ry(-roll)` becomes `Ry(0.2)` for roll=-0.2).
    `P_b = Z_b X_b Y_b = Rz(0.5) Ry(0.2)`.
  - final product (`loops 1..5`): `R = P_a P_b = Rz(-0.5) Rz(0.5) Ry(0.2) = Ry(0.2)`
    = `[[cos.2,0,sin.2],[0,1,0],[-sin.2,0,cos.2]]`.
- `d = (-100,10,1)`; `R d = (-100 cos.2 + sin.2, 10, 100 sin.2 + cos.2)`
  `= (-97.808, 10, 20.847)`; `R d - d = (2.19201, 0, 19.84700)`.
- The port computes the same numbers (and the selftest expects exactly 2.19201, 0, 19.84700).
  Notice `R` is a rotation about the world y axis, which is the retail behaviour described in
  the new comment.

### Q2. Is M (angles of the axes that do not turn) formed as in the original, including two-axis turns and exact zeros?

- Ordinary case yes:
  - Original `0x467c20` lines `92640-92718` builds `param_1 = [local_410, local_40c,
    local_408]` (rest) and `param_2 = [local_41c, local_418, local_414]` (turn); per axis,
    rest = current angle if the axis is not turning, else 0, and turn = 0 if not turning,
    else the signed (clamped) step. Pointer adjacency is confirmed by the stack layout in the
    caller (`92391-92423`) and by how `0x43edb0` reads `param_1[0..2]` as three contiguous
    floats.
  - `0x43edb0` (`53039-53268`) computes `pose(param_1)` into `param_3..5` and
    `pose(param_1)*pose(param_2)` into `param_6..8`. I verified by literal simulation that
    `o3 = pose(rest)` and `o6 = pose(rest)*pose(turn)` for random three-axis inputs and for
    two-axis turns / zero components (`max diff ~2e-16`). The caller then uses `o6*d - o3*d`
    (`92819-92825`), i.e. `(M D - M)x`. Port `push_turn` lines `2171-2176` builds
    `rest = pose(still)`, `step = pose(turn)`, `after = rest*step`, and `push_offset`
    (`2139-2146`) computes `after*x - rest*x`. Matches, including when two axes turn (both
    components zeroed in M) and when an angle is exactly 0.
- Exception: see F1 for an axis whose angular *speed* is non-zero but whose clamped step is
  exactly 0 — retail zeroes that angle in M, the port keeps it. Also see F2 for the 1e-6
  dead-band.

### Q3. Is k = (radius + l)/l and the 1-unit threshold applied to the same quantity?

Yes:
- Original `0x467c20`:
  - `92786-92787`: `d = actor origin - brush move origin`; `fVar17 = |d|` (x87 sqrt, 52748-52755).
  - `92815`: `fVar20 = (*(float*)(actor_entity + 0xdc) + fVar17) / fVar17` (actor radius; entity
    +0xdc is `ENTITY_O_RADIUS`, see `entity.h:231`); `92816-92818` scales `d` by it.
  - `92819-92825`: builds `M D d_scaled` and `M d_scaled` and subtracts (`FUN_0043e820`,
    52733-52740).
  - `92826-92827`: `fVar17 = |delta|`; the gate is `1.0 < fVar17` before `FUN_00467860`
    (the brush sweep).
- Port `push_turn` (`2186-2199`): `d = actor_origin - m.origin`, `l = len3(d)`,
  `k = (getf(e, ENTITY_O_RADIUS) + l)/l`, `d *= k`, `push_offset(..., m.delta)`,
  `l = len3(m.delta)`, gate `l > 1.0f`. Same quantities, same strict comparison.
- Also `limit`: original accumulates `ABS(local_41c/418/414)` and multiplies by
  `(brush_radius + 64)` (`92736`); port `2157,2170` sums `|turn|` and multiplies by
  `m.radius + 64` (brush radius). Matches for the `poly_move` caller, which clamps the step
  before calling (see `world_effects.c:809-817`).
- Minor numeric-only difference: port uses float `len3`; retail uses 80-bit `FUN_0043e6e0`
  (x87). Not observable at the code's tolerances.

### Q4. Callers of WorldCollide_TurnOffset / push_turn that relied on the old meaning

Full grep of `src/`:
- `WorldCollide_TurnOffset`: only `src/engine/world/world_motion.c:179` (`ride()`) and the
  selftest `src/engine/world/tests/world_collide_selftest.c:1484`.
  - `ride()` computes `turned = WC_O_TURN_DELTA` (old-new, written at
    `world_effects.c:834`), then `before[i] = now[i] + turned[i]` = old angle and calls
    `TurnOffset(o, before, now, p, by)`. That matches retail `0x4627e0`, which builds
    `param_1 = old` from `entity+0x8c (old-new) + entity+0xa8/...+0xa4` and `param_2 = new`
    from the current entity angles (`89279-89298`; deltas written at `93007-93009`; entity
    angles written by `0x46d470` at `96315-96317`). `ride()` does not depend on the old
    `pose(to) pose(from)^-1` order; its yaw update (`world_motion.c:182`) uses `turned[2]`
    independently. No caller assumption broken.
- `push_turn` (`WorldCollide_PushTurn`): only `src/engine/world/world_effects.c:817`
  (`poly_move`) and selftests `1010`, `1497`, `1509`.
  - `poly_move` passes `step[0..2]` in pitch/roll/yaw order (`world_effects.c:754,809-817`),
    matching `push_turn`'s `still[0..2]` and `turn_rows` order; it only relays the returned
    fraction (`turned`). No caller code encodes the old rigid-displacement assumption.
- `world_collide.h:128-129` doc comment was updated to the new meaning; no stale callers.
- The removed helpers `turn_make`/`turn_point` have no remaining references.
- Caveat: the caller can pass a zero-clamped step with non-zero speed, which is F1; that is
  an M-formation edge case, not a caller relying on the old meaning.

### Q5. Do the swinging_arm numbers follow from the original's formula or only from the port?

They follow from the decompiled formulas; I reproduced them independently from the
decompiled code (not by running the port):
- `TurnOffset` case (before=(0,0,0.5), after=(0,-0.2,0.5), at=(-100,10,1)):
  `R = pose(before)^T pose(after) = Rz(-0.5) Rz(0.5) Ry(0.2) = Ry(0.2)`;
  `R d - d = (2.19201155, 0, 19.84699966)` → matches `2.19201, 0.0, 19.84700`.
- `push_turn` case (origin 0, actor at (-100,10,1), radius 10, still yaw 0.5, turn roll -0.2):
  `l = sqrt(10101) = 100.503731`, `k = (10 + l)/l = 1.09949879`,
  `x = k*d = (-109.94988, 10.99499, 1.09950)`.
  Original `M D x - M x` with `M = pose(0,0,0.5)`, `D = pose(0,-0.2,0)` gives
  `(2.115074, 1.155470, 21.821752)`.
  The expected final position `(-100+2.09334, 10+1.14360, 1+21.81571)` is this delta after
  (a) the shove's horizontal `0.99` in `slide()` for a horizontal step
  (`world_collide.c:1476-1477`, reached from shove's `WorldCollide_Move`), and (b) a uniform
  push fraction `f = 0.999723` (from the brush sweep `(len+1-dist)/len`; derivable from the
  z component: `21.81571/21.821752 = 0.999723`). Then
  `0.99 * 0.999723 * 2.115074 = 2.09334`, `0.99 * 0.999723 * 1.155470 = 1.14360`,
  `0.999723 * 21.821752 = 21.81571` — matches all three to 5 decimals. I did not
  independently recompute the sweep `dist` value from `brush_meets` (marked inferred), but
  the fit across x/y/z is exact to the printed precision.
- Small-step loop: delta lengths for turn=(0,-0.0085,0) and (0,-0.0095,0) are
  `0.0085*|(x,z)|` and `0.0095*|(x,z)|` with `|(x,z)| ~ 109.955`:
  0.9346 (< 1, no push) and 1.0446 (> 1, push), matching the two expectations in the test
  and the original's `1.0 < |delta|` gate at `92826-92827`.
- So the numbers are not port-derived only; they are consistent with the original formulas
  plus the port's (and original's) move/slide pipeline. The comment in the diff ("worked out
  apart from the port") is credible for these values.

## What I checked and found right (summary)

- `turn_rows` = `0x43eb10` pose = `Rz(yaw) Rx(pitch) Ry(-roll)` including signs/roll
  (`world_collide.c:1914-1929` vs `tnp_decompiled.c:52920-53037`, literal simulation).
- `WorldCollide_TurnOffset` = `A^T B = A^-1 B` displacement, rows applied to `d` then minus
  `d` (`1936-1950` vs `0x4627e0`/`0x43f3c0` `89266-89305`, `53276-53491`; random-input
  simulation match ~1e-16).
- `push_offset` = `(M D - M)x`, where `D=pose(turn-offset)`, `M=pose(non-turning angles)`;
  output-row mapping and subtraction order match `92819-92825` (`0x43edb0` simulation gives
  `o6 = M D`, `o3 = M`).
- `after = rest * step` multiplication order in `push_turn` (`2171-2176`) matches `0x43edb0`.
- `k = (actor_radius + |d|)/|d|` and the strict `> 1.0` gate on `|delta|` match `92815-92827`.
- `from`/`to` argument order: retail passes old (from) and new (to); `ride()` passes old and
  new consistent with that; `0x4627e0`'s delta sign (`+0x8c = old-new`) verified at
  `93007-93009` and `0x46d470` at `96315-96317`.
- Callers enumerated: `world_motion.c:179`, `world_effects.c:817`, selftests; no stale
  references to removed `turn_point`/`turn_make`.
- `swinging_arm` expected values reproduced from decompiled arithmetic (Q5).

## Unverified / not checked

- Exact `brush_meets`/grid sweep distance in the engine (only inferred the 0.999723 push
  fraction from the z component).
- Whether any gameplay data actually drives a polyobj to the clamped-zero-step state of F1;
  the divergence is established from code, its frequency is not.
- I did not compile or run the selftest (read-only workspace); the numeric hand-work above
  uses double-precision transcription of the decompiled arithmetic, not float32 execution.

## Resolution (author, after the audit)

| Finding | Result |
|---|---|
| F1 an axis turns by its speed, not by its step | **Fixed** in `push_turn`: an axis with a speed over 0.001 stays out of M, also when its step is 0. Only a brush that turns about two axes, one of them at its goal, can show it. Selftest `swinging_arm`: fails without the fix (0.07519 for 0.54630). |
| F2 no turn under 1e-6 rad | No change: at most 1e-4 units. |
| F3, F4 | No change: PD-WC4 as documented; style. |
