# Physics resting-contact / ground-trace audit

**Verifier:** `litellm/deepseek-v4.1-flash` (`variant: high`) — independent adversarial
**Date:** 2026-12-04
**Verdict:** **FAIL** <!-- placeholder: coordinator may confirm/override -->

**Scope read:** `src/engine/world/world_motion.c` (whole), the three new hit-selection
sites in `physics.c` plus `Phys_SlideMove`/`Phys_SweepActorsAndPolyobjs`, `physics.h`
`PHYS_REST_T`/`PHYS_MIN_DELTA_SQ`/`PHYS_SHRINK_*`/docs, `physics-collision.md` §5.2–5.3,
and the verification/physics audits (grep only). No Ghidra, no vault writes, no git mutation.

## Findings

| id | sev | file:line | claim | evidence | fix |
|----|-----|-----------|-------|----------|-----|
| R1 | **Critical** | `world_motion.c:101-130`; `physics.c:785-789,884-889,1022-1027` | Fix "keeps the resting contact at t>0 so the horizontal contour survives" and unblocks grounded horizontal movement. | **False.** Gravity is folded into `delta.z` *before* the sweep. For a mover on a floor (`g=2400`, `dt=1/60`) `delta.z=-0.667`, so the lifted origin is still entered at `t≈0.047` — far above `PHYS_REST_T=1e-4`, so the skip does not fire; and even at `t<=1e-4`, `dot(delta,n)=delta.z<0` means the floor is "moving into" and is never skipped. The horizontal-plane branch (`physics.c:1164-1187`, `dirlen≈0`) then sets `slideDelta=(0,0,0)` and `delta.z=0`; slide stops. **Measured** (ad-hoc harness, same synthetic room): 60 ticks at `vx=60` on a z=0 floor advanced **x=0.0469** (healthy ≈59.4); velocity still `(60,0,0)`; position frozen. The closed form of the geometric sink gives exactly `0.95/0.6667·(1/32)/0.95 ≈ 0.047`. | Detect grounded state *before* building delta (downward trace to a walkable floor) and zero `vel.z`/`delta.z` for that tick, or skip gravity while grounded. The resting skip must key on the horizontal approach, not raw `dot(delta,n)`. Do not ship this as fixed. |
| R2 | **High** | `world_motion.c:124,161` | "+1/32 trace, −1/32 write-back" avoids drift and preserves resting height. | Free flight is drift-free (net `origin=org+delta*0.99`), but contacts shift by the epsilon: tracing from `org+1/32` puts the hull bottom 1/32 above the entity origin, and the write-back only cancels the lift *before* the slide advance, not the contact solution. Resting fixed point solves `A=-1/32`. **Measured:** `world_motiontest` gravity case settles at `z=-0.0312` (exactly `-WORLD_TRACE_EPS`), not 0; the test only asserts `|z|<1.0` so it passes. Ceilings get the same 1/32 penetration; floor/ceiling clearance is biased. `Phys_CellBoxFromBlock` uses `block->origin`, so the swept AABB is the lifted origin (internally consistent, geometrically shifted). | Remove the origin lift and the write-back subtraction; if a skin is required, shrink the hull or apply epsilon only to the `t<=PHYS_REST_T` decision. Write back `block.origin[2]` unchanged. |
| R3 | **High** | `world_motion.c:188-196` | Clamp stops unbounded gravity accumulation ("observed vz −22000") and leaves stairs/ledges unaffected. | It runs **after** the slide; the next tick re-applies `g·dt` before delta, so it cannot prevent the floor hit that causes R1. In the measured rest `dz≈-0.03`, so the clamp never fires — `vz` is zeroed by the existing blocked-normal path instead, i.e. the clamp is redundant there. It also zeroes *any* `|dz|<1e-4`, including a small positive `vz` (slow jump start, platform/elevator carry, ceiling), and the `if/else if` is just `vel[2]=0`. | Remove the clamp, or gate it on grounded + floor-normal and do the zeroing **before** delta construction; drive from velocity state, not post-slide displacement. |
| R4 | Medium | `world_motion.c:49,86` | Platform surface is `<string.h>` + `<math.h>`. | `fabsf` is used at :86 but `<math.h>` is not included; the build prints `implicit declaration of function 'fabsf'` / `incompatible implicit declaration of built-in`. Works only via the GCC builtin; fails under `-Werror` or a strict C11 compiler. `sqrtf` is no longer used. | Add `#include <math.h>` and correct the header comment. |
| R5 | Low | `physics.c:785-789,884-889,1022-1027` | Resting test is scale-safe. | The `-1e-6` dot threshold is absolute, not relative to `|delta|`; a genuine slow approach with `dot∈[-1e-6,0)` is silently skipped. This absolute test is also why the floor's gravitational component (`dot=-0.667`) can never be treated as "resting". | Compare a normalized/relative quantity, e.g. `dot(delta,n) > -k·|delta_horizontal|`, or test the horizontal delta against the normal. |
| R6 | Medium | `src/engine/world/tests/Makefile.world:84`; `world_motiontest.c:258` | The prescribed test command covers the changed lane. | `make -f Makefile.world check` builds/runs only `world_selftest` (268) — **not** `world_motiontest`, where `world_motion.c` is exercised. The motion harness is separate (`motioncheck`/`motionreal`); test 4 asserts only `|z|<1.0`, so R2's `-0.0312` passes, and no test asserts grounded horizontal displacement. | Wire the motion lane into `check` and add: grounded horizontal walk (synthetic + COMPANY), jump start, one stair/step, ceiling hit, and a resting-height assertion (`|z|<=1e-3`). |

## Verified

- All three new hit sites are byte-identical logic and use the effective face normal (`phys_face_plane`, PD-P6/`PHYS_FF_DISAGREE`); the polyobj **and actor** paths both go through `phys_sweep_face_range`. `phys_clip_face` has exactly these three callers — no fourth site missed the skip.
- Sign convention is correct: solid is `n·x<=dist`, so `dot(delta,n)<0` = into the solid. The skip fires only for parallel/away (`>= -1e-6`), so a real t≈0 blocker the mover is moving into still blocks; the skip adds **no tunneling path** by itself.
- Free-flight epsilon cancellation is correct (`origin=org+delta*0.99`; no 1/32 climb), and `dz` uses the pre-slide `org` (captured before the block is built) in all paths.
- Slide arithmetic unchanged and matches §5.3: 0.99 free, 0.95 advance, `(1-f)` retention, `delta.z=0`, 2-iteration cap, hit-distance conversion (`distance/|delta|`).
- Commands: physics `check` **PASS, 65/65**; world `check` **world_selftest 268 checks, 0 failures**; `make -C src/engine` **exit 0, "Nothing to be done"**. Supplementary: `motioncheck` **12/12**, `motionreal` **17/17** (both PASS; neither covers R1).

## Not verified

- Retail/Ghidra semantics of the skip, the 1/32 scale, and the clamp (not consulted; no binary grounding for "retail trace epsilon scale").
- Real COMPANY grounded-walk, jump, stair, ledge, and ceiling behaviour — the probe used the synthetic room. Real-map test only asserts finite/in-bounds/nonzero movement.
- Actor/polyobj resting contacts on real data (COMPANY reported 0 polyobj/actor hits).
- Interaction of the lifted origin with `Phys_StepUp` (not called by `world_motion.c`) and with `PHYS_FACE_EPS` (still unimplemented per `physics-trace-audit.md`).
- Whether the pre-sweep's captured normal can differ from the slide's eventual hit when multiple surfaces are nearer after sliding.

## Overstated comments

- `world_motion.c:120-123` — "keeps the resting contact at t>0 so the horizontal contour survives": with gravity the hit is at `t≈0.047`, still blocks, and the contour does not survive (R1).
- `world_motion.c:159` — "Remove the trace epsilon so free flight does not climb 1/32 per tick": true for free flight, but the subtraction does not undo the lift at a contact; rest sits at `-1/32` (R2).
- `world_motion.c:180-186` — "gravity ... accumulate unbounded (observed vz −22000)"; "stairs and ledges are unaffected"; the clamp is post-slide, does not fire in the measured rest, and no step-up exists in this lane (R3).
- `physics.h:219` — "parametric t below which a hit is resting": a hit below the threshold that is moving into the plane still blocks; the skip is the conjunction, not the threshold alone.
- `world_motion.c:43,120` — "the retail trace epsilon scale": no citation/pin; authority §5.3 has no origin epsilon (the only registered epsilon is `PHYS_FACE_EPS=0.001`).
- `world_motion.c:38` — claims `<math.h>` is part of the platform surface; it is not included (R4).

## R1-R6 re-verification

Re-audited the rewrite on 2026-12-04: `world_motion.c` whole, `phys_resting_hit`
(`physics.c:40-47`) and its three call sites (:796, :895, :1033), `Phys_GroundIsWalkable`
(:1208), scenario 4/5 (`world_motiontest.c:240-285`), `Makefile.world:84`.
No other files edited.

| id | status | evidence |
|----|--------|----------|
| R1 | **Fixed** | Probe runs before gravity with all three masks (`world_motion.c:134-160`), `grounded` forces `vel[2]=0` and skips gravity (`:164`), so `delta.z=0` and the coplanar floor hit is skipped by `phys_resting_hit` (dot=0). No origin epsilon anywhere. Measured: grounded walk **x=9.90000 (expected 9.9), z=0.00000, vz=0**. |
| R2 | **Fixed** | `block.origin[2]=org[2]` (`:184`); write-back is `block.origin` unmodified (`:216`). Falling test: lands at **z=+0.0256**, positive (no penetration); grounded stays **z=0**. Residual 0.0256 is the 0.95 advance shrink, below the 1/32 skin. |
| R3 | **Fixed** | Post-slide `dz`/clamp block is gone; no `WORLD_TRACE_EPS` remains. |
| R4 | **Fixed** | `#include <math.h>` at `world_motion.c:52`; motion binary compiles with no `fabsf` warning. |
| R5 | **Fixed** | `phys_resting_hit = dot >= -1e-5f*(|d|+1)` (`physics.c:40-47`) — scales with move length. A real fast approach (`dot=-0.667`, `|d|=0.667`) still blocks; parallel floor (dot=0) skips. |
| R6 | **Fixed** | `check: $(SELF) $(MOTION)` runs both (`Makefile.world:84-86`). Scenario 5 asserts x=9.9, z<=1e-3; scenario 4 uses 70 ticks, `|z|<=0.05`. |

**New risks checked:**
- **N1 (Medium, open):** `selfIndex` is set but **never read** in `physics.c` (grep: zero uses). The downward probe can therefore sweep the mover's own actor brush; a walkable self-face would falsely ground it. Not exercised by the synthetic room (no actors) and real COMPANY reports `actor hits=0`, so unverified. Pre-existing gap, now load-bearing for grounding; filter the actor/polyobj by the mover's own identity.
- **N2 (Low):** Moving-platform carry is unmodelled — with `vel[2]<=0` grounding pins `vz=0`, so an ascending platform will not carry the mover (no platform velocity in this lane).
- **N3 (Low):** Probe cost is one full face/actor/polyobj sweep + CellBox **per moving mover per tick**. The velocity gate does skip static props, but `vel[2]<=0` is tested only after the sweep, so upward movers pay too; hoist that cheap check.
- **N4 (Info):** A mover is held while within the 1/32 skin, so rest height can be up to 1/32 above the floor (measured 0.0256). No penetration, but document the hover.
- **N5 (Info):** The scale-aware tolerance uses full `|delta|` (vertical included), so a fast fall slightly loosens the tangential wall threshold (only at `t<=1e-4`). Low risk.
- **Positive checks:** `Phys_GroundIsWalkable` rejects `normal.z<=0.707` and `NO_STEP`; upward `vel[2]>0` is not grounded (jump not suppressed); airborne/falling (scenario 4), wall slide (scenario 2), and static props (scenario 3) all pass.

**Tests (exact):**
- `make -f Makefile.world check`: `world_selftest: 268 checks, 0 failures`; `world_motiontest` **14 ok, 0 fail**; PASS (real map skipped — no pack arg).
- `make -C src/engine/physics/tests check VPK=...`: **65 ok, 0 fail**, PASS.
- `make -C src/engine`: `Nothing to be done for 'all'`, rc 0 (`world_motion.o` newer than source).

**Final verdict: PASS** for R1-R6; residual **N1 (Medium, self-hit filtering)** and Low items (N2-N5) remain. Real-map grounded walk/self-hit is still unverified because the world check skips the pack run.
