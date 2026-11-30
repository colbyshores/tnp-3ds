# Subsystem 13 — Physics / collision

Phase 2, subsystem 13. Evidence base: read-only snapshot `~/tools/ws/tnp_snapshot_v2/decomp/`
(`tnp_decompiled.c`, `calls.txt`, `functions.csv`, `strings.txt`, `memory_blocks.txt`). v1 was used only
to confirm that the two snapshots agree on the addresses cited here. All inspection was read-only
(`retrokit show` / direct reads of the decompiled listing); no `retrokit analyze` / `names` / `reexport`
was run and nothing was applied to the Ghidra program.

Names in `names/physics.csv` are **proposals only**.

Cross-references: `analysis/map-geometry.md` (the 256-unit face grid, the no-BSP finding, `Grid_InsertFace`,
`Grid_BisectByZ`), `analysis/actor-entity.md` (the 444-byte entity, `+0x68` origin, `+0x74` velocity,
`+0xdc/+0xe0` cylinder, `+0x11c/+0x120` flags), `analysis/netcode.md` §6.2 (the entity baseline delta that
carries physics output onto the wire), `analysis/scripting.md` (`FUN_00459ba0` = `PC_QueueEntityMessage`).

---

## 0. Headline results

1. **The module is a Quake-lineage swept-hull mover, not a rigid-body engine.** There is no inertia tensor,
   no impulse solver and no contact manifold. Every move is: build a move block → sweep a cylinder-ish hull
   against faces → on hit, project the remaining delta onto the hit plane and repeat. Everything else
   (gravity, friction, slope slide, step-up) is a hand-written velocity tweak around that loop.
2. **There are exactly three move modes**, dispatched by a 62-byte switch `PH_DispatchMoveMode` `0x4627a0`
   on `block+0x00`: `0` = single-slide (`PH_MoveSingleSlide` `0x464310`), `1` = iterating slide with
   gravity/steps/slope (`PH_TraceHull` `0x461700`), `2` = polyobj move that pushes actors
   (`PH_MovePolyobj` `0x467c20`). Mode 1 is the only one that touches gravity.
3. **Collision geometry is three parallel 2-D cell grids, not a BSP** — confirming and extending
   `map-geometry.md` §0.2. World faces use `DAT_006b5d84` (counts) / `DAT_006b5dac` (Z-sorted record arrays)
   over `DAT_006b5d54` × `DAT_006b5d98` cells of 256 world units with origin `DAT_006b5dc0/dc4`; actors use
   `DAT_005245d4`; polyobjs use `DAT_005245d8`. All three are walked with the same cell-range helpers.
4. **The subsystem is bounded by hand at 82 ledger rows — 81 live names, 77 of them applied functions —
   widened after the audit found it OVER-NARROW.** Rows, functions and applied names are three different
   counts and the earlier draft conflated them (`corrections-audit.md` 6.1). The census arithmetic was right
   (it sums to **46,355 B**; the old 43,823 heading was simply wrong),
   yet live collision code was left out: **`0x4615e0`, `0x45f6c0`, `0x4652e0`, `0x467430`** (1,251 B), and
   `functions.csv` itself is missing **`0x45e3f0`, `0x45e420`, `0x464f80`, `0x464ff0`** — not missing from
   the binary but from the export, i.e. **Ghidra function-boundary defects**: `0x452160`-style cases where
   Ghidra's start is wrong or a neighbouring body over-runs the boundary. All eight are now in
   `names/physics.csv` (74 → 82 rows). **The boundary is widened, not closed** — it is still a hand-drawn
   cut, and the four table holes are unowned, absent from `functions.csv`, and flagged for re-analysis. Of
   the 81 live names, 77 are Ghidra functions and 4 are ledger-only labels. A call-graph reachability cut from
   the physics roots over-converges (the tracker measured 569 functions / 170 KB, pulling in `PC_Interpret`
   and the renderer) because physics both *calls* shared math and *is called by* the pcode prims. §2 gives
   the inclusion rule and the explicit exclusions.
5. **Three fixed-capacity pools degrade badly under pressure, and one of them corrupts the heap.**
   `PH_FixedStackPush` logs `"fixedStack: Stack overflow"` and then **writes the record anyway at
   index == capacity** and increments the count regardless (§7.1). **Corrected by the audit: the bug is real
   but unreachable.** The stack is cleared on every `0x461700` iteration and on mode-2 moves, so the worst
   observed case is about **14 pushes against a 256 capacity**. The stray write also lands *at*
   `base + 0x3800`, not 0x3800 bytes past the end. It is a latent defect worth fixing in a port, not a live
   hazard. **The genuine hazard in this subsystem is the collision-record ring's silent 256-deep
   exhaustion**, which drops collisions with no diagnostic at all.
   The actor hull face pool wraps its cursor to 0 on overflow and recycles records that may still be live
   (§6.4). The collision-record ring silently returns 0 and the collision is dropped with no log at all
   (§7.2). These are the highest-value port hazards in the subsystem (§11).
6. **`ph_playerbreak` is a dead cvar.** It is registered and clamped in `PH_InitPhysics` but no function in
   the binary reads its value. `a_momentummax` is likewise registered and never read.
7. **The tracker's string anchor was right, and this note's two corrections were both wrong.** `PH_SL_Alloc`
   exists at **`0x516de0`** among the collision strings, and it **is referenced**: it is an **`MM_Malloc` tag
   in the allocator at `0x45e3f0`** — a function `functions.csv` itself missed, which is why a decompile-only
   search found no xref. So the anchor is fully real and does name a specific function. The lesson is about
   the evidence base, not the string: an absent xref in the export is not proof of absence in the binary.
   The only `PH_`-prefixed runtime string is `"PH_CollisionFace - null face\n"`, present in exactly four
   functions (`0x45ea00`, `0x460eb0`, `0x4612c0`, `0x461700`). The `PH_` prefix is therefore weakly anchored
   and every role below is call-graph/arithmetic derived, except the two `V` rows in `names/physics.csv`.
8. **Two existing `names/map.csv` rows are refuted by their own bodies.** `0x460eb0` is not
   `PH_SweepActors` and `0x4612c0` is not `PH_SweepPolyobjs`. See §12 — this is a re-proposal against an
   existing name and is flagged as such in the CSV.

---

## 1. Module identity and anchor evidence

| evidence | value | what it pins |
|---|---|---|
| `"PH_CollisionFace - null face\n"` | `0x45ea00`, `0x460eb0`, `0x4612c0`, `0x461700` | the only `PH_` runtime string; ties the slide loop, the slope slide, the face-collision staging and the mode-1 resolver into one module |
| `"Warning: AllocActorPoolFace: Out of faces\n"` | `0x463410`, `0x463690`, `0x463800` | the actor hull face pool family |
| `"GFFC: A\n"` | `0x463ac0` | `GetFaceFromCell` bisect — links physics to the map face-cell records |
| `MM_Malloc(0x3800,"fixedstack")` | `0x4631f0` | the 256 × 56 B collision event stack |
| collision-record ring | `0x4631f0` | **exactly 256 records and 256 pointer slots** (`0x6cee80..0x6d3e80`; ring `0x6d4300..0x6d46ff`), so `& 0xff` is correct — the draft's "512 allocated, 256 unreachable" claim is **refuted** |
| `MM_Malloc(0x8800,"ph actorpoolface")` + `MM_Malloc(0x1000,"ph actorpoolface vlist")` | `0x463b50` | 256 × 0x88 B actor hull face records + their vertex-pointer vectors |
| `CON_RegisterVariable("ph_friction"/"ph_slopeslide"/"ph_playerbreak")` | `0x4631f0` | the module's own console namespace |
| `CON_RegisterVariable("a_friction"/"a_gravity"/"a_lowgravity"/"a_momentummin"/…)` | `0x401170` | the actor-movement cvars consumed by physics (§8) |

`0x4631f0` is the module init: it is called once from `VP_Init` (`0x4812e0`) and is the only writer of the
collision-record ring, the only caller of `PH_InitSqrtTable`, and the only registrant of the three `ph_*`
cvars. That makes it the unambiguous root even though it carries no string of its own.

**Correction to the tracker note (2026-11-30, subsystem 13 entry; itself corrected the same day — see §0.7):** the entry lists `PH_SL_Alloc` as a co-anchor alongside `PH_CollisionFace`. That string **is** present, at `0x516de0`, but is **not referenced from the decompiled code**, so it anchors the module's name without anchoring any specific function. The entry also lists
`FUN_0048bd30` as a physics function inherited from the animation bucket; that function is
**`FUN_0048bd30` is a particle/FX updater, NOT `HUD_ComposeFrame`** — corrected by the audit; and
`names/renderer.csv` grades it `G`, not `V`. Sole caller `VP_Frame`, runs before
`R_RenderFrame`, composes the 2-D HUD layer and consumes `DAT_006bc684` frametime plus `FUN_004aed40`
`rand`). It is **excluded** from this subsystem.

---

## 2. Subsystem boundary

**Inclusion rule.** A function is owned if its behaviour is (a) collision detection against world/actor/
polyobj geometry, (b) hull/face clipping arithmetic, (c) movement resolution (sweep → slide → writeback),
(d) the collision-record and collision-event pipeline, or (e) the fixed-capacity pools that exist only to
serve those. Everything else is a dependency or a client, not a member.

**Owned: 74 census rows, 46,355 bytes** (the 43,823 figure this heading carried was wrong even before the
widening; `corrections-audit.md` 6.2). `Grid_CellRangeForSphere` (350 B) is counted below but is
**map-owned** and superseded in `physics.csv`, so it is a cross-reference, not owned bytes — 46,005 B is the
owned figure. Adding the 4 named live functions (1,251 B) gives **77 applied functions / 47,256 B**; the four
boundary holes are unmeasured, since the next ledger row after `0x45e3f0` is `0x45e420`, bounding that region
at 48 B rather than the ~35 B its row asserted.

Group census:

| group | fns | bytes | character |
|---|---:|---:|---|
| sweep | 16 | 15,848 | grid walks and the per-cell/per-face tests they drive |
| clip | 11 | 9,198 | pure arithmetic: segment/hull vs plane, face, convex polygon, AABB |
| init | 9 | 665 | module init, sqrt LUT, pool construction, fixed-stack primitives |
| events | 7 | 1,573 | the five `PHC_*` record constructors + `PH_SendCollisionMessages` + `PH_SendStepEvent` |
| records | 6 | 671 | the 0x50-byte collision-record ring (3 of 6 are dead) |
| move | 6 | 12,361 | dispatcher, the three modes, `PH_PhysicsStep`, `PH_MoveWithFriction` |
| hull | 6 | 1,903 | actor cylinder hull construction from the pooled face records |
| moveblock | 4 | 1,345 | entity ↔ move block marshalling |
| scratch | 4 | 1,309 | per-face edge-plane scratch nodes |
| grid | 3 | 1,246 | cell-range helpers (one is shared with map-geometry) |
| friction | 2 | 236 | the `a_friction` velocity law (one is dead) |

Largest members: `PH_MovePolyobj` 5,578 B · `PH_TraceHull` 4,255 B · `PH_ClipToConvexFace` 3,250 B ·
`PH_SweepMoveBlock` 2,892 B · `PH_PhysicsStep` 2,003 B · `PH_ClipSegmentToHull` 1,464 B.

**Explicitly excluded, with reason.**

| excluded | reason |
|---|---|
| `FUN_0048bd30` | **particle/FX updater** (audit correction; the draft called it `HUD_ComposeFrame`). Excluded either way, but for the right reason now. Listed in the tracker by mistake (§1) |
| `FUN_0043edb0` (1,541 B) | pure euler→orthonormal-basis builder (roll/pitch/yaw → three basis vectors), 0 callees, 1 caller (`PH_MovePolyobj`). Shared-math bucket per `subsystem-inventory.md` §5; it has no collision semantics. Listed here because the tracker named it as a physics root. |
| `FUN_0043e6e0` (vector length), `0x43e720` (normalise), `0x43e790` (negate plane), `0x43e820`, `0x43e510`, `0x43f3c0`, `0x43fc10`, `0x4ad270` | shared vector/plane math; `0x43e6e0` alone has 13 owned callers and callers outside the subsystem |
| `FUN_00402980` / `FUN_00402a60` (actor grid link/unlink), `FUN_00401310` `EntityFromIndex`, `FUN_00401330`, `FUN_00484b60` `VP_GetPolyFromActor` | actor-entity / map-geometry ownership; physics is a caller |
| `FUN_00459ba0` `PC_QueueEntityMessage` | scripting; it is the *sink* of the collision-event pipeline (§7.3), not part of it |
| `FUN_00469760`, `0x469830`, `0x46a900`, `0x46c190`, `0x46e0f0`, `0x46ec20`, `0x46e340`–`0x46eb80`, `0x46c4c0` | pcode prim wrappers registered by `FUN_0046c4c0` (`expandActor`, `angleToActor`, `distToActor`, …). They *build a move block, call physics, free the chain*. They belong to scripting; §10 lists them as the interface surface |
| `FUN_00493f00` `ParseVBMFile`, `0x496ad0` `Grid_InsertFace`, `0x463a40` `Grid_BisectByZ` | map-geometry (grid construction). `0x463a40` keeps its existing `Grid_` prefix |
| `FUN_00402b80` | actor frame update (actor-entity); it is the driver that calls `PH_PhysicsStep` once per frame |

---

## 3. The move block

Every physics entry point marshals its inputs into a **420-byte (`0x1a4`) stack record** before doing any
work. `PH_BuildMoveBlock` `0x46d150` builds it from an entity; `PH_BuildMoveBlockFromDelta` `0x46d380`
builds it from a caller-supplied delta; `PH_WriteBackMoveBlock` `0x46d470` writes it back. The 0x1a4 size
is independently confirmed by the pcode prims, which all declare `local_1a4[13]` as the block.

| offset | field | source |
|---:|---|---|
| `+0x00` | move mode (0/1/2) | dispatch key |
| `+0x04..+0x0c` | origin xyz | entity `+0x68..+0x70` |
| `+0x10..+0x18` | velocity xyz | entity `+0x74..+0x7c` |
| `+0x1c..+0x24` | delta xyz (this frame's requested move) | entity `+0x80..+0x8c` |
| `+0x34` / `+0x38` | cylinder radius / height | entity `+0xdc` / `+0xe0` |
| `+0x3c` | step height | entity flag-derived |
| `+0x40` | entity index | `(actor - DAT_005245d0) / 0x1bc` |
| `+0x44` / `+0x48` | copied entity flag words | entity `+0x11c` / `+0x120` |
| `+0x4c` | **sweep mask** | derived, see below |
| `+0x50` | entity index (second copy, used by `PH_SweepCellActors` self-test) | |
| `+0x58..+0x60` | resolved slide delta (output of the plane projection) | written by the slide loop |
| `+0x64..+0x63` | **trace result slot A** (80 bytes) | written by every clip |
| `+0x80` | remaining-delta fraction after a hit | written by the clip |
| `+0x84` | hit face pointer | |
| `+0x88..+0x94` | hit plane (normal xyz + dist) | |
| `+0xa0` | polyobj owner of the hit face | |
| `+0xb4..` / `+0x104..` | **trace result slots B and C** (80 bytes each) | secondary hits recorded by `PH_SweepMoveBlock` |
| `+0xd8..` | ground plane normal (slope source) | read by `PH_SlopeSlide` |
| `+0x158..+0x16c` | swept AABB (mins, maxs) | written by `PH_CellBoxFromBlock` `0x460c40` |
| `+0x154` | head of the collision-record chain | written by `PH_RecordCollision` |

**Trace result record (80 bytes, stride confirmed by the 0x14-dword copy loops).** The layout is pinned by
`PH_RecordCollision`, which copies exactly `+0x00..+0x02`, `+0x1c`, `+0x20`, `+0x24..+0x3b`, `+0x3c`:

| off | meaning |
|---:|---|
| `+0x00` | hit flag (byte). Cleared before each sweep, set on hit. This is the branch every caller tests |
| `+0x01` | sub-type / side flag |
| `+0x02` | **hit type: `0` = none, `1` = face, `2` = actor** — **corrected by the audit; the draft had the type and sub-type swapped** |
| `+0x03` | secondary hit flag |
| `+0x1c` | `fraction` — parametric hit distance along the delta |
| `+0x20` | hit face pointer |
| `+0x24..+0x2f` | hit plane (normal xyz, dist) |
| `+0x30` | **plane distance** — **corrected by the audit; the draft called this end position** |
| `+0x3c` | owning polyobj / other actor pointer |
| `+0x40` | **spawner / owner index** — **added by the audit; absent from the draft** |

**Audit caveat:** the trace slots are 80 bytes, but `PH_RecordCollision` copies only a **`0x40`-byte payload**,
so everything past `+0x40` is never transferred between slots and the draft's field list beyond that point is
unconfirmed.

**Sweep mask bits** (`block+0x4c`), derived in `PH_BuildMoveBlock`: `0x1` = world faces, `0x2` = actors,
`0x4` = polyobjs, `0x800` = **suppress collision messages** (checked in `PH_RecordCollision`,
`PH_SlideMove`, `PH_SlopeSlide` — when set, hits still stop the mover but no `PHC_*` record is queued).
Two further face-level bits gate individual faces inside `PH_CollideFace`: face flag `0x800` = non-solid,
face flag `0x10000` = solid only for movers carrying entity flag `0x1000000`.

---

## 4. Move modes

```
PH_DispatchMoveMode (0x4627a0)   62 B, 17 callers
  switch (block.mode)
    0 -> PH_MoveSingleSlide (0x464310)   265 B
    1 -> PH_TraceHull        (0x461700)  4255 B   returns its value
    2 -> PH_MovePolyobj      (0x467c20)  5578 B   always returns 1
```

**Mode 0 — `PH_MoveSingleSlide`.** Reset the actor face pool, clear the two secondary hit flags at
`+0xb4`/`+0x104`, run **one** `PH_SweepMoveBlock` pass. If no hit, apply the whole delta. If hit, copy the
delta to the slide slot, zero it if `|delta|² < 0.01`, otherwise normalise it and scale by `block+0x80`
(the remaining fraction the clip computed), then add to origin. One bounce, no iteration.

**Mode 1 — `PH_TraceHull`** (existing name, see §12). The actor mover. Order of operations:
1. Select gravity: `a_gravity` (2400.0) normally, `a_lowgravity` (1200.0) under a flag test.
2. Reset the actor face pool (`PH_ResetActorFacePool`) and the collision stack (`PH_FixedStackClear`).
3. `PH_SweepVertical` `0x460820` — floor/ceiling pass; on a floor hit `PH_SendStepEvent` and queue events.
4. `PH_SweepWorldFaces` `0x460430` — the world-face grid pass.
5. `PH_SlideMove` `0x460eb0` — the iterating slide loop (§5.3).
6. Step-up retry: re-run the sweep from the raised origin. The per-cell work is
   `PH_SweepMoveBlock` `0x464420` → `PH_SweepCellActors` `0x463bd0` → `PH_SweepCellFaces` `0x4640b0`, which
   mode 0 also uses as its only pass (see §13.1).
7. `PH_SlopeSlide` `0x4612c0` with `&block+0xd8` — push the mover down a slope it is standing on.
8. Emit pcode events 19, 23 and 67 for the ground/step transitions.

**Mode 2 — `PH_MovePolyobj`.** The largest function in the binary. It calls `PH_BeginCollisionList` and
`PH_ResetActorFacePool` in its prologue, builds a rotation basis with `FUN_0043edb0`, sweeps the polyobj's
own faces (`PH_PolyobjSweepFaces` `0x467650` → `PH_PolyobjClipFace` `0x467860`), and then **re-enters
`PH_DispatchMoveMode` recursively** to move the actors it pushes. `PH_SweepCellFaces` `0x4640b0` is not on
this path (it is reached from `PH_SweepCellActors`); the push path here goes through the mode re-entry.

---

## 5. Sweep stages

### 5.1 Grid cell ranges

Three helpers convert geometry to inclusive cell ranges over the `DAT_006b5d54` × `DAT_006b5d98` grid
(256 world units per cell, origin `DAT_006b5dc0`/`DAT_006b5dc4`):

- `Grid_CellRangeForSphere` `0x46dc00` — point + radius, 14 callers, shared with map-geometry.
- `PH_CellRangeFromSweep` `0x46dd60` — origin + delta + radius, 4 callers.
- `PH_CellRangeFromSegment` `0x46dee0` — segment variant, 1 caller.

All three clamp to the grid and return "outside" when the query misses the grid entirely, which is the only
place an out-of-bounds mover is tolerated.

`PH_CellBoxFromBlock` `0x460c40` is separate: it expands origin+radius+height into the swept AABB at
`block+0x158..+0x16c`, growing the maxs by `delta.x`/`delta.y` when those are non-negative and the mins
when negative. Every sweep calls it first.

### 5.2 The three grid walks

| routine | grids walked | mask bit | notes |
|---|---|---|---|
| `PH_TraceAny` `0x45fb00` | polyobj `DAT_005245d8`, then faces `DAT_006b5d84`/`DAT_006b5dac` | 4, then 1 | **early-out on first hit** — returns 1 immediately. Used only by pcode trace prims |
| `PH_SweepActorsAndPolyobjs` `0x45fec0` | polyobj, faces, actors | 4, 1, 2 | the mover's sweep; collects all hits and keeps the nearest |
| `PH_SweepWorldFaces` `0x460430` | faces only | 1 | uses `PH_BisectFaceMaxZ` `0x4639c0` and `PH_ClipActorFloor` `0x45f9c0` |
| `PH_SweepVertical` `0x460820` | actor-side grid, then face column top-down | — | uses `Grid_BisectByZ` `0x463a40` and `PH_AllocActorFloorFace` |
| `PH_SweepMoveBlock` `0x464420` | clamps the segment to the world box, then per-cell | — | mode 0's only pass; drives `PH_SweepCellActors` |

**Per-query dedup.** A single monotonic epoch counter `DAT_006cea60` is bumped once per query and stamped
into each candidate polyobj (`VP_GetPolyFromActor` returns the stamp slot). A polyobj whose stamp already
equals the current epoch is skipped. This is a mark-and-sweep with no unmark pass — cheap, but it means the
counter must never wrap. It is a plain `int` incremented once per query; a wrap after 2³¹ queries would
produce false "already visited" skips.

**Z-bisect.** Each face-grid cell stores a Z-sorted array of 20-byte records with a running floor height at
`+0x10` and a running ceiling minimum at `+0x08`. `PH_BisectFaceMinZ` `0x463ac0` (4 callers, carries the
`"GFFC: A"` assert) and `PH_BisectFaceMaxZ` `0x4639c0` (1 caller) binary-search those arrays; `Grid_BisectByZ`
`0x463a40` is map-geometry's copy. The three implementations differ only in which accumulator field they
compare and in their off-by-one handling — a port should collapse them into one.

### 5.3 The slide loop — `PH_SlideMove` `0x460eb0`

```
for iteration in 0..N:
    if |delta|^2 < 0.01: zero slide delta, clear hit, return
    PH_CellBoxFromBlock(block)          # recompute swept AABB
    clear hit flag at block+0x64
    PH_SweepActorsAndPolyobjs(block)    # full sweep
    if not hit:
        origin += delta * 0.99          # 1% shrink prevents re-touching the surface
        return
    if !(mask & 0x800):                 # messages enabled
        PH_PushFace(hit face); PH_SendStepEvent(block, hit face); queue PHC_* record; PH_PopFace
    slide = delta
    f = (block+0x80 hit distance) / |slide|
    if block+0x80 < 0: zero slide, return
    origin += delta * f * 0.95          # advance to just before the hit
    slide = (1 - f) * horizontalProjection(delta onto plane) * ph_friction
    delta.z = 0                          # the step's vertical component is dropped
```

> **Corrected by `verification/physics-audit.md` — the draft's slide model was wrong in four ways.**
> `block+0x80` is the **hit distance**, not "remaining"; the origin advances by **`delta * f * 0.95`** (the
> draft omitted this advance step entirely); the slide remainder is **`(1 − f)`** times the horizontal
> projection scaled by `ph_friction`, not `f * 0.95 * ph_friction`; and **`delta.z` is forced to 0**, which
> is what makes a slide stay horizontal. The iteration loop is **capped at 2**, not open-ended.
>
> The draft also **omitted two constants a port needs**: the **slope limit is `0.707`** (≈ cos 45°) and the
> **step-up heights are `1.0` and `0.25`**. Without those, step and slope behaviour cannot be reproduced.

The `0.99` and `0.95` constants are hard-coded anti-jitter shrink factors and appear in mode 0, mode 1 and
`PH_SlopeSlide`. `ph_friction` (default 0.9) is the **slide retention** factor — it is *not* ground
friction (§8).

### 5.4 Slope slide — `PH_SlopeSlide` `0x4612c0`

Given the ground plane normal at `block+0xd8`, build the horizontal vector perpendicular to the steepest
descent: pick the larger of `|n.x|`/`|n.y|` as the divisor to avoid a divide-by-zero, form
`(-n.x/n.y, 1, 0)` or `(1, -n.y/n.x, 0)`, cross with the normal, normalise, and force the result to point
downhill by flipping when the z component is positive. Scale by `ph_slopeslide * frametime`
(default 300.0 × dt), write it as both the block delta and the velocity, recompute the AABB, sweep, and
then either apply the whole vector (free) or `fraction/|delta| * 0.99` of it (blocked).

This is a **constant-speed** slide, not an acceleration: a mover standing on any non-horizontal surface is
driven at exactly `ph_slopeslide` units/second along the fall line, regardless of its own velocity.

---

## 6. Clipping pipeline

### 6.1 Layering

```
PH_CollideFace 0x45f130 (existing)          leaf test, one face
  ├ PH_FaceTraceSetup  0x465080 (existing)  face-local basis
  ├ PH_TracePointHull  0x4656d0 (existing)  static hull vs face
  ├ PH_TraceMovedHull  0x466cd0 (existing)  moved hull vs face
  │   └ PH_ClipToConvexFace 0x465f40 (existing, 3250 B)  convex polygon clipper
```

Three near-duplicate wrappers sit above the leaf — `PH_ClipHullToFace` `0x45eb80`,
`PH_ClipHullSweepToFace` `0x45ec80`, `PH_ClipPointSweepToFace` `0x45eee0` — all with the same shape: bounds
reject → flag gates → `PH_PushFace` → trace → write result → `PH_PopFace`. They differ only in whether the
mover is static or swept and whether the mover carries flag `0x4000000` (which selects `PH_TraceMovedHull`
over `PH_TracePointHull`). `PH_ClipSegmentToHull` `0x4658a0` (segment vs AABB slab clip) sits beside this
family rather than inside it: its callers are `PH_SweepCellActors`, `PH_SweepFaceList` and `0x44fbc0`.

### 6.2 Face gates (in order, from `PH_CollideFace`)

1. Face bounds reject against the swept AABB at `block+0x158..0x168` and against `block+0x0c` / `+0x38` in Z.
2. Face flag `0x800` → skip (non-solid).
3. Face flag `0x10000` → skip unless the mover carries entity flag `0x1000000`.
4. Facing test: require `plane.normal.z * (face.flags & 0x20 ? -1 : 1) <= -0.001`. Face flag `0x20` marks a
   **flipped** face; the same bit drives the plane negation in `PH_PushFace`.
5. Trace; on hit write the 80-byte result and return non-zero.

### 6.3 Face scratch — `PH_PushFace` / `PH_PopFace`

`PH_BuildFaceEdgePlanes` `0x46d6a0` (940 B) allocates a scratch node from the `DAT_0052e628` free list and,
for each of the face's `+0x24` vertices (or `+0x7d` if non-zero), computes the **edge plane**
`normalize(edge × faceNormal)` with its plane distance, storing them as a linked list at `face+0x84`.
`PH_PushFace` then negates the stored plane — the normal triple when face flag `0x20` is set, otherwise the
distance — so the scratch copy always faces the mover. `PH_PopFace` re-negates to restore and releases the
node and its edge-plane list back to `DAT_0052e628` / `DAT_0052f8f4`.

This is a **per-face memoisation**: the edge planes are recomputed on every `PH_PushFace`, not cached across
queries, so a face tested by ten movers in one frame pays the cross-product work ten times.

### 6.4 Actor hull faces

The mover's own cylinder is materialised as pooled face records from the `DAT_006cea80` pool (256 × 0x88 B,
cursor `DAT_006ca254`):

- `PH_AllocActorFloorFace` `0x463690` — bottom cap, horizontal quad at `origin.z`, normal `(0,0,-1)`, corners at ±radius.
- `PH_AllocActorCeilFace` `0x463410` — top cap at `origin.z + height`, normal `(0,0,+1)`. **Dead in this build.**
- `PH_AllocActorSideFace` `0x463800` — an oriented side quad from a caller-supplied 2-float direction pair. **Dead in this build.**
- `PH_InitActorHullFaces` `0x4635a0` — finishes the record after a cap is built.

All three allocators share the overflow path: on `DAT_006ca254 == 0x100` they log
`"Warning: AllocActorPoolFace: Out of faces"` and **reset the cursor to 0**, recycling records that may
still be referenced by an in-flight trace.

---

## 7. Collision records and the event pipeline

### 7.1 The event stack

**Refuted by the audit:** the collision-record ring does **not** allocate 512 records and index mod 256.
`0x4631f0` initialises **exactly 256 records and 256 pointer slots** (`0x6cee80..0x6d3e80`, ring
`0x6d4300..0x6d46ff`), so `& 0xff` is the correct mask and **no half is unreachable**. What survives is
narrower and worse in practice: at 256-deep the ring **exhaustes silently and drops collisions**, and
`DAT_0052e624` is **write-only** — nothing reads the counter that would report it.

`DAT_006d3eb0` is a fixed stack of **256 records × 56 bytes** (`MM_Malloc(0x3800,"fixedstack")`). Five
constructors push typed records onto it:

| routine | type tag | pcode event | payload |
|---|---:|---:|---|
| `PH_PushActorCollision` `0x45e9b0` | 0 `PHC_ACTOR` | 17 | actor index + plane |
| `PH_PushFaceCollision` `0x45ea00` | 1 `PHC_ARCH` | 15 | face pointer + plane (logs on null face) |
| `PH_PushPolyobjCollision` `0x45ea60` | 2 | 18 | polyobj flags + plane |
| `PH_PushOnActorCollision` `0x45eac0` | 3 `PHC_ONACTOR` | 21 | actor being stood on |
| `PH_PushPositionCollision` `0x45eb30` | 4 | 16 | four floats (position triple + scalar) |

`PH_SendCollisionMessages` `0x45e790` walks the stack after the move and calls
`PC_QueueEntityMessage` (`FUN_00459ba0`) once per record. For `PHC_ACTOR` it emits **two** events — one to
each actor — with the impact angle `fpatan(plane.y, plane.x)` and, for the mover, that angle minus π
normalised into `(-π, π]`. Owned code also emits events 19, 22, 23, 56, 57, 58 and 67 directly from the
move functions without going through the stack.

**Overflow behaviour — a heap overrun, not a wrap.** `PH_FixedStackPush` `0x463360` tests
`capacity <= count`, logs `"fixedStack: Stack overflow"`, and then **falls through and writes the record
anyway** at `count * stride`, i.e. starting *at* `base + 0x3800` of the `MM_Malloc(0x3800,"fixedstack")`
buffer, and still increments `count`. Every subsequent push runs further off the end. The stack is a
shared global, so a single frame with more than 256 queued collision events corrupts whatever the zone
allocator placed after that block. The port must make this a hard failure.

### 7.2 The collision-record ring

Separate from the event stack, each move block accumulates a linked list of **0x50-byte collision records**
at `block+0x154`, chained through record `+0x4c`. The backing store is 512 static records at `DAT_006cee80`
(stride 0x50, `0x6cee80 + 512*0x50 = 0x6d3e80`), indexed through a 512-slot pointer ring `DAT_006d4300`.

**Only 256 of the 512 records are reachable.** Every index computation reduces modulo `0x100`
(`((uVar ^ (uVar>>31)) - (uVar>>31)) & 0xff`), so slots 256..511 of both the ring and the record array are
initialised but never handed out. The cursor `DAT_006d4724` is itself kept in `[0,255]`.

`DAT_0052e624` counts outstanding records (increment on alloc, decrement on free) and is read by eight
owned functions. When the ring is exhausted the allocator returns 0 and the collision is **dropped
silently** — no log, no error.

Three of the six record primitives (`PH_AllocCollisionRecord` `0x45e490`, `PH_FreeCollisionRecordChain`
`0x45e510`, `PH_SpliceCollisionRecordChain` `0x45e570`) have **zero callers**: the identical ring-pop and
free loops are inlined at every call site (`PH_RecordCollision`, `PH_SweepActorsAndPolyobjs`,
`PH_FreeCollisionChain`). They are dead scaffolding.

### 7.3 Lifetime contract

Every caller of the pcode trace prims must call `PH_FreeCollisionChain` `0x45e710` after reading results;
six owned functions and all four pcode trace prims do. A caller that forgets leaks records until the ring
is exhausted, after which **all** collision recording stops process-wide. This is the single most fragile
contract in the subsystem.

---

## 8. Gravity, friction, and the actor cvars

`FUN_00401170` (the actor-movement module init) registers the cvars physics consumes:

| cvar | default | clamp | read by | use |
|---|---:|---:|---|---|
| `a_gravity` | 2400.0 | — | `PH_TraceHull`, `0x421a10`, `0x48bb00` | downward velocity per second in mode 1 |
| `a_lowgravity` | 1200.0 | — | same | selected by a flag test in mode 1 |
| `a_friction` | 6.5 | — | `PH_ApplyFriction`, `PH_ApplyFrictionToVec`, `PH_MoveWithFriction`, `0x401170` | velocity damping |
| `a_momentummin` | 12.0 | — | same three | the "stopspeed" floor below which velocity snaps to zero |
| `a_momentummax` | 300.0 | — | **nobody** | dead |
| `a_jumpheight` | 600.0 | — | actor code, not physics | |
| `a_acceleration` | 10.0 | — | actor code, not physics | |
| `ph_friction` | 0.9 | [0, 10.0] | `PH_SlideMove` only | slide retention after a plane projection |
| `ph_slopeslide` | 300.0 | [0, 10000.0] | `PH_SlopeSlide` only | constant downhill speed |
| `ph_playerbreak` | 0 | [0, 1.0] | **nobody** | dead |

**The friction law** (`PH_ApplyFriction` `0x46f0b0`, sole caller `PH_PhysicsStep`):

```
speed = |(vx, vy)|                       # XY only; vz is untouched
s     = max(speed, a_momentummin)        # 12.0
new   = speed - s * a_friction * frametime
if new > 0: v.xy *= new / speed
else:       v.xy = 0
```

This is Quake's `PM_Friction`: the damping is proportional to `a_momentummin`, not to the actual speed,
once the mover is slower than 12 u/s — which is what makes small velocities snap to a stop in one frame
instead of decaying asymptotically. `PH_ApplyFrictionToVec` `0x46f130` is a byte-identical copy applied to
a different field pair and has **no callers**.

`frametime` is the global `DAT_006bc684`, read directly by `PH_ApplyFriction`, `PH_SlopeSlide`,
`PH_WriteBackMoveBlock` and `PH_MoveWithFriction`.

**Liquids are not a physics medium.** There is no water/wade/swim branch anywhere in the owned set and no
`ph_water` cvar. Liquid behaviour is table- and texture-driven (`tables\water.tbl`, `tables\slime.tbl`,
`text\liquid.txt`, `liquidtexinfo`/`liquidscrollu`/`liquidamps`/…), i.e. a renderer + damage-table feature,
not a movement property. A port that expects Quake-style water physics will find nothing to port.

---

## 9. Client / server split

There is no separate server binary and no separate physics path. `VP_Frame` `0x480a10` runs, in order,
demo commands → tic pump → `Input` → `CL_Update` → `SV_Update` → VID service → HUD → `R_RenderFrame` →
blit/present (per `names/renderer.csv`). The actor frame update `FUN_00402b80` — the sole caller of
`PH_PhysicsStep` — is bracketed by timing buckets 3 and 4 inside that same frame loop and iterates the
whole 512-actor pool unconditionally.

Consequences for the port:

- **Physics runs once per frame for every live actor on whichever side is running the frame**, and both
  sides run the frame loop. There is no "server-only" gate inside physics; the gate is upstream, in whether
  an actor is flagged active (`entity+0x11c & 0x80000000`) and whether its think interval has elapsed.
- Physics writes `entity+0x68..+0x7c` (origin, velocity) and `+0x11c/+0x120` (flags). `netcode.md` §6.2
  shows the entity baseline delta ships origin xyz (`+0x68..+0x70`, mask bits `0x2/0x4/0x8`) and velocity
  as **int16** (mask bit `0x10`, reader only). So physics output crosses the wire as a quantised delta
  against a per-client baseline, and the receiving side re-simulates locally between updates.
- Because the same code runs on both sides with float arithmetic and the wire quantises velocity to int16,
  client and server diverge between updates by construction. The 92-byte per-entity prediction record at
  `DAT_005253d0 + index*0x5c` is the client's reconciliation state.

---

## 10. Interface surface (how the rest of the engine reaches physics)

| caller group | entry points | pattern |
|---|---|---|
| actor frame update `0x402b80` | `PH_PhysicsStep` `0x462920` | once per frame, whole pool |
| pcode trace prims (`0x469760`, `0x469830`, `0x46a900`, `0x46c190`) | `PH_BuildMoveBlock` → `PH_TraceAny` → `PH_FreeCollisionChain` | query-and-free |
| pcode move prims (`0x46e9d0`, `0x46ea60`, `0x46eb00`, `0x46eb80`) | `PH_BuildMoveBlock` → `PH_DispatchMoveMode` | build, dispatch, discard |
| pcode `expandActor` `0x46c190` | `PH_BuildMoveBlock` → `PH_TraceAny` | prints `"Usage:\n  %s height radius\n"` / `"No collisions\n"` |
| `0x416600`, `0x47a0c0` | `PH_MoveWithFriction` `0x46f5e0` | delta move + friction |
| `VP_Init` `0x4812e0` | `PH_InitPhysics` `0x4631f0` | once |
| `ParseVBMFile` `0x493f00` | `PH_InitFaceScratchPool` `0x46da50` | per map load |
| renderer / map code | `Grid_CellRangeForSphere`, `PH_CellRangeFromSweep` | shared grid helpers |

---

## 11. Port hazards, in priority order

1. **Collision-record exhaustion is silent.** 256 reachable records, allocator returns 0, caller ignores it.
   A port must either size the pool from the same bound and assert, or make the failure loud. The 512-slot
   allocation with a mod-256 index is a latent bug worth reproducing deliberately or fixing consciously.
2. **`PH_FixedStackPush` overruns its heap buffer on overflow** (§7.1) — log-and-continue instead of
   refuse. This is the only memory-corruption bug found in the subsystem and the highest-priority fix.
   Separately, the actor hull face pool wraps its cursor to 0 on overflow while records may still be live.
3. **`PH_FreeCollisionChain` is an unenforced contract.** One missing call in a new pcode prim silently
   disables collision recording globally once the ring drains.
4. **`DAT_006cea60` epoch dedup has no unmark and no wrap guard.** 2³¹ queries is a lot, but the counter is
   a signed int and a wrap turns every subsequent candidate into a false "already visited".
5. **`ph_playerbreak` and `a_momentummax` are dead.** Do not port behaviour attributed to them; there is
   none. If the port wants a player-break behaviour it must be designed, not restored.
6. **Three near-duplicate Z-bisects and four near-duplicate face-clip wrappers.** Collapsing them is the
   obvious simplification, but their off-by-one handling differs, so the collapse must be driven by tests
   against recorded traces, not by reading.
7. **Hard-coded `0.99` / `0.95` / `0.01` / `0.001` / `0.25` constants** appear inline in the slide loop,
   slope slide, mode 0, the facing test and `PH_ClipActorFloor`. They are tuning values with no cvar and no
   name; a port that "cleans them up" into named constants changes nothing, but one that *re-derives* them
   will change movement feel.
8. **Per-face edge planes are recomputed on every `PH_PushFace`.** Correct but wasteful; a port that caches
   them must handle the face-flag-`0x20` negation symmetry that `PH_PushFace`/`PH_PopFace` currently
   guarantee by construction.
9. **Float determinism.** Physics is x87 float with a 256-entry mantissa sqrt LUT (`PH_InitSqrtTable`) and
   `frametime`-scaled increments. The LUT is bit-exact reproducible, but the x87 80-bit intermediates are
   not reproduced by SSE codegen. Any lockstep or replay requirement needs the same rounding discipline the
   renderer audit already settled.
10. **Velocity is not on the wire — corrected by the audit.** The draft treated `block+0x10` velocity as
    networked state. It is **reader-only with no writer**, so divergence between peers cannot come from an
    int16 velocity encoding. The real divergence sources are **`frametime`, `rand()`, x87 rounding, and the
    insertion order of the cell grids** — which is a harder problem than a wire-format mismatch, because
    none of it is visible in the protocol.

---

## 12. Disagreements with existing names

`names/map.csv` already carries 15 `PH_` rows. Twelve are upheld unchanged and reused verbatim in
`names/physics.csv`. Three are disputed:

**`0x460eb0` — existing `PH_SweepActors`, proposed `PH_SlideMove`.** The body does not sweep any grid. It
is an iteration loop that calls `PH_CellBoxFromBlock` and `PH_SweepActorsAndPolyobjs`, applies
`delta * 0.99` on a free move, and on a hit projects the remaining delta onto the hit plane scaled by
`ph_friction * 0.95`. The actual actor sweep is `0x45fec0`, which map.csv does not name. The existing
comment ("Entity-vs-entity sweep; calls FUN_0045fec0") describes the callee, not the function.

**`0x4612c0` — existing `PH_SweepPolyobjs`, proposed `PH_SlopeSlide`.** The body reads `ph_slopeslide`
(`_DAT_006d3ecc`) — the only reader in the binary — and its sole call site is
`PH_SlopeSlide(block, block + 0xd8)` from `PH_TraceHull`, passing the ground plane normal. It builds a
horizontal downhill vector perpendicular to that normal and writes it as the block delta. It touches no
polyobj geometry. The existing comment ("Second sweep variant over polyobj geometry; same callee shape as
PH_SweepActors") is true of the callee shape and wrong about the role.

**`0x461700` — existing `PH_TraceHull`, kept unchanged.** Flagged as weak rather than wrong. The function is
move mode 1 — the actor move resolver that applies gravity and calls the sweeps, the slide loop and the
slope slide — not a trace primitive. `PH_TraceAny` `0x45fb00` is the function that actually traces a hull
and returns a hit. The existing name is kept to avoid churning a name three other notes already cite; if the
phase prefers accuracy, `PH_MoveActorSlide` is the better name and `PH_TraceHull` should move to `0x45fb00`.

Also noted: `0x460820` `PH_SweepVertical`, `0x460430` `PH_SweepWorldFaces`, `0x45f130` `PH_CollideFace`,
`0x465080` `PH_FaceTraceSetup`, `0x4656d0` `PH_TracePointHull`, `0x466cd0` `PH_TraceMovedHull`,
`0x465f40` `PH_ClipToConvexFace`, `0x463b50` `PH_InitActorPoolFace`, `0x46dab0` `PH_PushFace`,
`0x46db10` `PH_PopFace`, `0x462920` `PH_PhysicsStep` — all upheld. `0x46dc00` `Grid_CellRangeForSphere` and
`0x463a40` `Grid_BisectByZ` keep their `Grid_` prefix and are treated as shared with map-geometry.

---

## 13. Open questions

1. **Is `0x464420` a step-up retry or the general single-pass sweep?** The chain `0x464310 → 0x464420 →
   0x463bd0 → 0x4640b0` is unambiguous, and mode 0 calls `0x464420` unconditionally as its only sweep, so
   the name proposed here (`PH_SweepMoveBlock`) follows the body. But mode 1 also reaches the same chain for
   its step-up retry, and the two uses are not yet distinguished. Needs a trace against real stair geometry.
2. **The three trace-result slots at `+0x64`, `+0xb4`, `+0x104`.** Mode 0 clears `+0xb4` and `+0x104`
   explicitly, and `PH_SweepMoveBlock` is the only writer found. What distinguishes slot B from slot C —
   nearest vs first, or face vs actor — is not yet established.
3. **`PH_SendStepEvent` `0x460d80` uses `FUN_004aed40` (`rand`).** Which events are nondeterministic, and
   whether that rand is the same stream the demo recorder drives, needs to be pinned before any replay work.
4. **`a_lowgravity` selection condition.** Mode 1 picks between `a_gravity` and `a_lowgravity` on a flag
   test whose producing writer has not been traced.
5. **`PH_AllocActorCeilFace` `0x463410` and `PH_ApplyFrictionToVec` `0x46f130` are dead.** Dead-and-superseded
   or reachable through a table not yet found? Neither has an address taken anywhere in the listing.
6. **`ph_playerbreak`.** Registered, clamped to [0,1], never read. Either a stripped feature or a name that
   no longer matches its (renamed) consumer. Worth one targeted pass over the damage code.
