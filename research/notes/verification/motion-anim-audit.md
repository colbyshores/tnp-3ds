# Motion & runtime-animation adversarial audit

**Verifier model:** `litellm/deepseek-v4.1-flash` (variant: high). This is a different model from
the drafter; independence, not superiority.

**Scope (as constrained):** `src/engine/world/world_motion.c`, the animation-resolve path in
`src/engine/scene/scene.c`, `src/engine/world/world.h`, and the named physics/animation/entity
notes. To pin the physics semantics the audit also read the called bodies in
`src/engine/physics/physics.c` and `src/engine/anim/anim.c`, and the two call sites that decide
whether the motion hook and the animation clock are reachable (`world.c:426-458`,
`engine_frame.c:75-80,158-160`, `engine_main.c:754`). No decompile, no tests, no git.

**Verdict key:** **U** = correct/unobjectionable as specified; **P** = partial or port-decision
gap that is internally consistent but not faithful/complete; **R** = bug / incorrect as written.

---

## Summary

| # | Item | Verdict | Headline |
|---|------|---------|----------|
| 1 | Velocity source `+0x74/78/7c` | U | Correct accessor, no `+0x80` use |
| 2 | `delta = velocity * dt` | U | Correct, one integration per tick |
| 3 | Gravity `v.z -= g*dt`, then `delta.z = v.z*dt` | U | Yields the pinned `-g*dt^2`; not double-applied |
| 4 | Friction law timestep | **R** | Uses `params.frametime`, not the tick `dt` |
| 5 | Gate (live + non-zero velocity) | U | As specified; at-rest props never start falling (disclosed) |
| 6 | Collision response / wall stop | U | Normal projection, `vn<0` only, first-hit only |
| 7 | Static entity stays put | U | Zero velocity is gated out; no origin write |
| 8 | Non-finite velocity / `dt` guards | **R** | No guard; `Inf` passes the gate and reaches float→long casts |
| 9 | Motion dispatch reachable in the runtime | **R** | `World_SetMotion` is never called outside tests |
| 10 | Polyobj entities in the motion path | P | No `ENTITY_FLAG_POLYOBJ` exclusion / mode-2 pipeline |
| 11 | Grid lifecycle on map change | P | Grids built once; re-init with a new map is stale |
| 12 | Entity move pipeline completeness | P | No vertical sweep / step-up / slope slide; `mode`, `extraZ` unset |
| 13 | Anim fields `+0x04` state, `+0x08` union | U | Correct offsets and accessors |
| 14 | Anim resolve is read-only on the entity | U | No entity writes in the resolve path |
| 15 | Frame walk boundary / loops | U | Advance at `eff >= acc`, matches retail `>=` |
| 16 | Static frame with no clock / state 0 / polyobj | U | Falls through to FRAME/STATE/KV as documented |
| 17 | Anim clock reachable in the runtime | **R** | `Scene_SetAnimTime` is never advanced by the frame loop |
| 18 | Mutable global `scene_anim_elapsed` | P | Process-global clock; shared, not reentrant |
| 19 | Per-entity speed `+0x174` / jitter | P | Ignored; all entities animate in lockstep |
| 20 | Resolve cost | P | `Anim_StartFrameForState` scans all frames per entity per pass |
| 21 | Motion + animation coexistence | U | Disjoint fields; no clobber |

---

## 1. Motion implementation

### 1.1 Dispatch and gate — U
`world_motion_apply` (`world_motion.c:62`) is invoked only from `World_Tick`, which re-checks
`Entity_IsLive` after the script step (`world.c:454-456`). The hook itself re-checks
`motionOn/map/grids` (`world_motion.c:69-71`). The velocity gate is
`!(vx^2+vy^2+vz^2 > WORLD_MOTION_MIN_SPEED_SQ)` (`world_motion.c:82`), i.e. a true zero returns
before gravity and before any origin write. This matches the requested gate. Caveat (not a bug
against the spec): a spawned, at-rest mover in mid-air never begins to fall, because gravity runs
after the gate. This is disclosed as PD-W7 and is exactly "static stays put".

### 1.2 Field offsets — U
`WORLD_MEMBER_RADIUS/HEIGHT/SPAWNER/FLAGS1` are `ENTITY_O_* / 4` (`world_motion.c:50-53`), and
`Entity_GetRaw/SetRaw` scale by `memberIndex*4` (`entity.c:249-273`), so the byte offsets really
are `+0xdc`, `+0xe0`, `+0x24`, `+0x120`. `block.flags0 = Entity_Flags(e)` is `+0x11c`
(`entity.h:235`). Velocity comes from `Entity_GetVelocity` (`+0x74`, `entity.h`), never `+0x80`.
Origin write-back is `+0x68/6c/70` (`world_motion.c:141`). No offset error found.

### 1.3 Delta formula — U
`block.delta = vel * dt` (`world_motion.c:110-112`), and the same `dt` is passed to `World_Tick`
(`engine_frame.c:79`). One delta per tick; the slide loop does not re-integrate. Correct.

### 1.4 Gravity — U (not double application)
Gravity is `vel[2] -= g*dt` (`world_motion.c:92-95`) and the delta is then `vel[2]*dt`, so the
position delta carries `v0*dt - g*dt^2` — exactly the "gravity in velocity before delta" form the
note describes. Nothing else applies gravity on this path (`Phys_SlideMove` does not; `Phys_*
Gravity` at `physics.c:1259` is a separate mode-1 entry and is not called here). Not a double
application, and the sign is downward for positive `a_gravity`.

### 1.5 Friction timestep — R (bug)
`Phys_ApplyFriction(vel, &world->params)` (`world_motion.c:98`) uses
`p.frametime` internally (`physics.c:1274`), while gravity and delta use the tick `dt`
(`world_motion.c:92,110`). `World_SetMotion(NULL params)` installs the default
`frametime = 1/60` (`physics.c` `Phys_DefaultParams`), so the default engine pairing is
`dt = frame_time` but `friction_dt = 1/60`. With a 30 Hz or 144 Hz frame, friction is over- or
under-applied relative to the motion actually integrated, and the amount of velocity lost per
second is wrong by the ratio `frame_time / frametime`. The fix is to pass `dt` into the friction
step (or to force a fixed-step contract and assert it), not to read `params.frametime`.

### 1.6 Collision response — U
The pre-sweep over the full requested delta records the nearest blocking normal
(`world_motion.c:128-135`), then `Phys_SlideMove` advances the mover (`world_motion.c:138`), then
on `blocked` the normal component is removed only when `vn < 0` (`world_motion.c:151-156`). This
is the plane projection `v - (v·n)n`; it cannot add energy on a stray away-facing normal, and it
correctly leaves the tangential component for the slide. Using the pre-sweep normal is sound
because it is the same box/delta/mask the slide loop uses, and `Phys_SlideMove` clears
`traceA.hit` on a later free iteration (`world_motion.c:124-127` comment; `physics.c` slide body).
Limit: only the first hit is used, and the response is the Quake projection rather than the retail
horizontal-contour `ph_friction` model — the latter is disclosed (PD-W9).

### 1.7 Static entity — U
With zero velocity the function returns at `world_motion.c:82` before `Entity_SetOrigin`
(`:141`); a static prop cannot drift, and its `+0x08`/`+0x04` are untouched by motion. Confirmed.

### 1.8 Non-finite values — R (bug)
There is no finite clamp on `dt`, velocity, radius/height, or `params`. Behaviour:
- `NaN` velocity: `!(NaN > MIN)` is true, so the gate returns early and the `NaN` is left in the
  entity (it is not moved, but it is also not cleared).
- `Inf` velocity: `Inf > MIN` passes the gate. `Phys_ApplyFriction` computes
  `speed = Inf`, `newSpeed = Inf - Inf = NaN`, the `newSpeed > 0` test is false, and X/Y are
  zeroed while Z can remain `Inf` (`physics.c:1272-1286`). `delta.z = Inf`. The swept box then
  contains `Inf`, and `Phys_CellRangeForAABB` casts `Inf` to `long` (`physics.c:50,74`), which is
  undefined behaviour. In practice the clamp at `physics.c:93-108` turns the out-of-range span
  into "no cells", so the sweep finds nothing and the move is dropped rather than corrupting
  memory — but the velocity stays non-finite and the cast is still UB.
- `NaN`/`Inf` `dt` produces a `NaN`/`Inf` delta and the same non-finite sweep, and persists.
Recommendation: reject/clamp non-finite `dt` and clear or scale non-finite velocity before the
gate; do not let `Inf` reach the grid casts.

### 1.9 Pre-sweep semantics — U
`Phys_CellBoxFromBlock` is called before the pre-sweep (`world_motion.c:128`), the mask is
faces|actors|polyobjs (`world_motion.c:120`), and `Phys_SweepActorsAndPolyobjs` is the same
nearest-hit sweep the slide uses. The extra sweep costs one query and bumps the grid epoch, but
is deterministic and does not mutate entity state. Sound.

### 1.10 Polyobj entities — P
`world_motion_apply` never checks `ENTITY_FLAG_POLYOBJ` (contrast `scene.c:988,1003,1014`). A
polyobj slot that carries a non-zero velocity would be run through the *mover* pipeline
(`Phys_SlideMove`, store-back to `+0x68`), not the mode-2 polyobj mover. In the current data a
polyobj is likely velocity-zero and therefore gated out, so this is latent, but it is an
unchecked type confusion if any script writes velocity to a polyobj. Exclude polyobj slots or
route them to the polyobj pipeline.

### 1.11 Grid lifecycle — P
`World_SetMotion` assigns `world->map = map` but builds `embeddedGrids` only when
`!world->gridsBuilt` (`world_motion.c:168-182`). A second `World_SetMotion` with a different map
(level change, or enable → disable → enable after a map swap) reuses grids built for the old map
while `world->map` points at the new one: collision then queries the wrong cells. Either rebuild
when the map pointer changes, or invalidate `gridsBuilt` on `World_DisableMotion`/map change.

### 1.12 Pipeline completeness — P
The block is `memset` and only `origin/velocity/delta/radius/height/spawner/flags0/flags1/
selfIndex/sweepMask` are set (`world_motion.c:106-120`). `mode` stays 0 and `extraZ` stays 0.
Only `Phys_SlideMove` is called; there is no vertical/step sweep, no step-up, no
`Phys_SlopeSlide`, and no floor/ceiling trace. This is a deliberate slice (PD-W8/PD-W9) but it
means movers cannot climb steps or slide slopes and `+0x16c` (`extraZ`) is silently ignored even
though the pinned builder reads it. Fine for the scoped claim, not full retail physics.

---

## 2. Animation resolve

### 2.1 Fields and accessors — U
`SCENE_ENT_M_STATE = ENTITY_O_STATE/4` (`scene.c:877`) and `SCENE_ENT_M_UNION08 =
ENTITY_O_UNION_08/4` (`scene.c:878`); the accessors multiply by 4, so `state` reads `+0x04` and
`cursor` reads `+0x08`. `+0x08` is correctly treated as the class-keyed union (frame index vs
polyobj index, `entity.h:209`). Correct.

### 2.2 Read-only resolve — U
`scene_entity_resolve` only reads the entity (`scene.c:979-1058`); every `Entity_*` call there is
a getter and the result is written to `out`, not to the entity. The render loop filters live
slots (`scene.c:1168`) and the comment at `:986-1002` explicitly rejects writing `+0x08` during
the const pass. Confirmed: the entity pool is not mutated by the resolve. (The pass does call
`Seq_Init`/`Seq_Shutdown`, which is global state, see 2.6.)

### 2.3 Frame selection / loops — U
Path 0 calls `Anim_FrameAtFrame(state, scene_anim_elapsed, &fi, NULL)` and then
`Seq_FrameAt(fi, ...)` (`scene.c:1003-1010`). The walk in `Anim_FrameAtFrom` advances while
`eff >= acc` (`anim.c:105`), i.e. at the exact frame boundary it shows the next frame, matching
the retail `now >= deadline` chain rule. Ring chains wrap with `fmodf` (`anim.c:95-96`); terminal
chains hold the last frame (`anim.c:107-113`). No off-by-one found.

### 2.4 Static fallbacks — U
`state <= 0`, `scene_anim_elapsed < 0`, or a polyobj all skip path 0 and fall to the FRAME
cursor (`scene.c:1014`), the STATE start (`:1022`), or the map KV path (`:1030+`). The polyobj
static-frame intent is honoured for path 0/1; path 2 is not polyobj-guarded but deliberately
draws the state start frame, which is the documented "keep their static frame" behaviour.

### 2.5 Animation clock reachability — R (bug)
`scene_anim_elapsed` starts at `-1.0f` (static) and is written only by `Scene_SetAnimTime`
(`scene.c:397-402`). In the production tree that setter is called only from the `--dump-frame`
path with a CLI value (`engine_main.c:754`) and from tests; the interactive frame loop's
"Before Blit" animation ticker is an empty stub (`engine_frame.c:158-160`), and `Engine_Frame`
never accumulates `fr.frame_time` into the clock. So in the actual runtime loop the clock stays
`-1` and every entity draws its state start frame: **entities do not animate at runtime**. The
mechanism works when driven (dump/tests), but the claim "runtime entities now ANIMATE" is not
wired into the engine loop. (The caller is documented as responsible for accumulation; that
caller does not exist.)

### 2.6 Shared mutable clock — P
`scene_anim_elapsed` is a file-static (`scene.c:397`) read by both the entity resolve
(`:1003`) and the census resolve (`:421`), and written by an out-of-band setter. The render pass
is therefore not const/reentrant with respect to this global; two concurrent or nested renders
share one clock. No entity clobber, but the "const render pass" is not pure. `Seq_Init`/
`Seq_Shutdown` per render (`scene.c:1146` and the matching teardown) similarly rebuild a global
table each pass.

### 2.7 Per-entity speed/jitter — P
The clock is a single elapsed value; `+0x174` animation speed and the state-start jitter are not
applied (documented at `scene.c:390-396`). At speed 1.0 the frame-vs-time mapping is right, but
all entities of the same state animate in lockstep instead of being desynchronised. Disclosed
port decision, not a regression of the frame math.

### 2.8 Resolve cost — P
`Anim_FrameAtFrame` calls `Anim_StartFrameForState`, which linearly scans every frame record and
runs `Anim_ClassifyChain` on candidate matches (`anim.c:155-180`). Called once per live entity
per rendered pass (`scene.c:1005`), this is O(entities × frames) with a nested chain walk — a
performance defect, not a correctness one. Cache state→start.

---

## 3. Cross-check

### 3.1 Field coexistence — U
Motion reads/writes `+0x68..+0x70` and `+0x74..+0x7c`; animation reads `+0x04` and `+0x08`.
`World_Tick` runs the script (which may set state) before the motion hook (`world.c:444-456`).
No overlap, no write-back clobber, and the resolve never writes. Coexistence is sound.

### 3.2 Runtime wiring — R (cross-cutting)
Independently of the two modules being internally correct, the runtime path instantiates neither:
- `World_Tick` only calls `world->motionFn` when it is non-NULL (`world.c:454`), and
  `World_SetMotion` — the only installer (`world_motion.c:187`) — is called solely from
  `world/tests/world_motiontest.c`. `Engine_Frame` calls `World_Tick` at `engine_frame.c:79`
  without setting it up, so `motionFn` stays NULL and no entity moves.
- The animation clock is never advanced (2.5), so no entity animates.
Thus the end-to-end claim "runtime entities now MOVE and ANIMATE" is **not delivered by the
engine loop**, only by unit/dump harnesses. This is the highest-impact finding; the module-level
math can still be correct.

---

## Numbered corrections

1. **Friction timestep (R, 1.5).** Replace `Phys_ApplyFriction(vel, &world->params)` with a
   `dt`-parameterised friction call, or compute friction in `world_motion_apply` using `dt`; do
   not let `params.frametime` diverge from the tick `dt`. If a fixed step is intended, assert
   `dt == params.frametime` in `World_Tick`.
2. **Runtime motion install (R, 3.2).** Call `World_SetMotion(w, map, params)` (and gravity/
   friction flags) during world/map setup before the first `Engine_Frame`, so `motionFn` is
   non-NULL; add a no-op-safe guard for headless/empty-map runs.
3. **Runtime anim clock (R, 2.5).** In the frame loop (the `phase_before_blit` ticker or just
   before render), accumulate `fr.frame_time` into a persistent elapsed value and call
   `Scene_SetAnimTime(elapsed)`. Without this, runtime animation is dead.
4. **Non-finite guards (R, 1.8).** Reject `!isfinite(dt)`; clamp or clear non-finite velocity
   before the gate; ensure `Inf` cannot reach `Phys_CellRangeForAABB` (whose float→long casts are
   UB at `physics.c:50,74`).
5. **Polyobj exclusion (P, 1.10).** Skip or re-route slots with `ENTITY_FLAG_POLYOBJ` in
   `world_motion_apply` before the mover pipeline.
6. **Grid invalidation (P, 1.11).** Rebuild `embeddedGrids` when `world->map` changes, or clear
   `gridsBuilt`/`grids` in `World_DisableMotion` and on map swaps.
7. **Pipeline scope (P, 1.12).** Either document and assert the horizontal-only mover contract
   (no step-up/slope/vertical sweep, `extraZ` unused) or wire `mode`/`extraZ` and the mode-1
   entries before claiming general "physics".
8. **Clock purity (P, 2.6).** Pass the animation time as a render parameter (or make the clock
   per-render/per-world) instead of a process-static; avoid `Seq_Init`/`Seq_Shutdown` per pass.
9. **Per-entity animation speed (P, 2.7).** If crowd desync matters, apply `+0x174` speed and the
   state-start jitter per entity rather than one global phase.
10. **Resolve cost (P, 2.8).** Memoise `state → startFrame` (and the classified chain) instead of
    scanning all frames per entity per frame.
