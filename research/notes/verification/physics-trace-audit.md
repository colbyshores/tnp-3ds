# Physics slice — independent adversarial audit (trace + slide/step/slope + grids)

**Model / provenance:** `litellm/deepseek-v4.1-flash` (adversarial verifier).
**Reviewer stance:** independent. I drafted none of this code.
**Inputs read:** ONLY `src/engine/physics/physics.c` and `src/engine/physics/physics.h`.
Per the brief I did **not** read the decompile, tests, analysis notes, `map.h`, or the prior
`physics-audit.md`. Therefore verdicts are *code-internal* against the supplied corrected spec; the
plane-sign convention (PD-P6), the `polyobjMins/Maxs` world-space assumption, and every claim that
cites an audit row are **not** re-verified here.

**Verdict key (used below):**
- **U** = Upheld — code matches the corrected spec as written for this item.
- **P** = Problem — a concrete defect / wrong formula / wrong offset / missed candidate.
- **R** = Refuted — a header/comment claim the code does not actually implement.

---

## Summary verdicts

| # | Item | Verdict |
|---|------|---------|
| 1 | Trace math (swept-AABB vs convex face; entry time; clamp; return; record offsets) | **P** — clip math and offsets are correct; the *candidate query box* is wrong. |
| 2 | Slide (advance/remainder/`delta.z`/2-iter cap) | **U** — matches the corrected arithmetic exactly. |
| 3 | Step / slope (1.0 / 0.25 / 0.707) | **U** — constants present and correct; integration gap noted. |
| 4 | Grids (256-unit cells, AABB range, OOB, epoch dedup) | **P** — tiling/clamp/OOB correct, but a face can be missed (wrong queried AABB) and the polyobj/face dedup is asymmetric. |
| 5 | Bounds / UB / `-m32` layout (420, 80) | **U** — no OOB/unaligned/overflow found; 420 and 80 verified; one minor stale-slot issue. |

---

## The three specifics the brief asked to confirm

- **420 vs 412 — UPHELD.** `PHYS_MOVE_BLOCK_BYTES = 0x1a4u` (physics.h:140) = 420. The ILP32 member
  walk sums to exactly `0x1a4`: `lastDword` at `+0x1a0` (physics.h:350) + 4 = `0x1a4`; the assert at
  physics.h:372 gates it. Not 412.
- **Hit DISTANCE vs fraction — UPHELD.** `PhysTrace.distance` is written as `bestT * dlen`
  (physics.c:796, 1057) and both functions return `bestT`. So `return == distance / |delta|` exactly.
  `Phys_SlideMove` recovers `f = distance / dl` (physics.c:1124), consistent.
- **Plane distance at `+0x30` — UPHELD.** `PHYS_TR_PLANEDIST 0x30` / assert physics.h:368; written from
  the effective plane `p->dist` (negated with the normal when `PHYS_FF_DISAGREE`, physics.c:538) to
  `slot->planeDist` (physics.c:801, 1062). This is distinct from the hit distance at `+0x1c`.
- Bonus: `+0x40..+0x4f` is `unused40[4]`, zeroed, never written as a spawner (physics.h:310, 370;
  physics.c:679). The move block's `spawnerIndex` at `+0x40` and `selfIndex` at `+0x50` are correct
  (physics.h:334, 338).

---

## Item 1 — Trace math — **P**

**Entry-time / plane distance: correct.** `phys_swept_entry` (physics.c:585-599) computes
`r = Σ|nᵢ|eᵢ` (AABB support), `g0 = n·c − dplane − r` (signed gap from the box's leading face to the
half-space `n·x ≤ dplane`), and `t = g0 / (−denom)` with `denom = n·d`. This is the correct first
entry time. **Divide-by-zero is handled**: `denom >= 0` returns −1 before dividing (physics.c:595-597),
so a delta parallel to the plane can never divide by zero; `g0 <= 0` returns 0 (already overlapping).
`phys_clip_face` rejects `tf < 0 || tf > 1` (physics.c:627), so the fraction is clamped to `[0,1]`
by rejection, and no-hit paths return `1.0f` (physics.c:727-747, 790-792, 1052-1054).

**Convex-prism clip: correct in shape.** Edge planes `m = n × e` with centroid orientation
(physics.c:653-667) and `te > tf → reject` correctly means "the earliest entry is the face plane, not
an edge." Degenerate edges are skipped. This matches the stated swept-AABB-vs-convex-face contract.

**Record offsets: correct** (see table above). One caveat: the trace slot's `+0x3c` is written as
`owner` (a pointer, physics.c:802, 1063), not as a float. The supplied spec line lists `+0x3c extra-Z`
adjacent to trace fields, but `+0x50 self-index` cannot live inside an 0x50-byte slot and the same
line says `+0x40..0x4f` is not a spawner, so `+0x3c/+0x40/+0x50` must be **move-block** fields (which
the code matches). If `+0x3c` in the *trace slot* is meant to be extra-Z, then `owner` is a wrong
field/type; this needs the spec owner to confirm (see correction 4). Header PD-P12 also admits `owner`
is a port reinterpretation.

**The actual defect: the swept AABB fed to the grid query is too small.** In
`Phys_CellBoxFromBlock` (physics.c:496-503) the X/Y end box is represented by the single end **centre**
(`emin = emax = ox + delta[0]`), then min/maxed against the start box `[ox−r, ox+r]`. The correct swept
box is the union of the start box and the end **box** `[ox+dx−r, ox+dx+r]`. Z is done correctly
(physics.c:504-507 adds `h` to the end min), which proves the omission is a bug and not a convention:
X/Y forget to add `±radius` to the end hull.

Concrete failure: with `r=16`, `delta.x=+5`, the true swept X range is `[ox−16, ox+21]` but the code
queries only `[ox−16, ox+16]`. A thin face whose AABB lives only in `[ox+16, ox+21]` is never a
candidate and can be tunnelled. This makes `Phys_TraceHull` and all three sweeps return a false "no
hit" for end-of-move contacts. `Phys_TraceHull` also never uses `PHYS_FACE_EPS` (physics.h:200): the
"−0.001 front" epsilon gate is not implemented; approach is the exact `denom < 0` test.

**Item 1 verdict: P** (formula/offset correct; candidate enumeration wrong).

---

## Item 2 — Slide loop — **U**

`Phys_SlideMove` (physics.c:1071-1168) reproduces the corrected arithmetic exactly:

- `|delta|² < 0.01` gate: `!(dl*dl >= PHYS_MIN_DELTA_SQ)` with `PHYS_MIN_DELTA_SQ = 0.01`
  (physics.h:218), zeroes `slideDelta`, clears the hit, returns (physics.c:1092-1099). Correct.
- on hit `f = traceA.distance / dl` (physics.c:1124) — the distance→fraction recovery, not a
  remaining-fraction misread.
- origin advance `origin += delta * f * 0.95` (`PHYS_SHRINK_ADVANCE`, physics.c:1129). Correct.
- remainder `s = (1 − f) * along * ph_friction`, `along = delta.xy · dir` (physics.c:1151-1157);
  `dir = normalize(−n.y, n.x, 0)` flipped so `along ≥ 0` (physics.c:1138-1156). This is
  `(1−f) · horizontalProjection · ph_friction`. Correct.
- `slideDelta = (s·dir.x + n.x, s·dir.y + n.y, 0)`; `delta = slideDelta`; **`delta.z = 0`**
  (physics.c:1159-1164). Correct.
- loop `for (iter = 0; iter < PHYS_SLIDE_MAX_ITER; iter++)` with `PHYS_SLIDE_MAX_ITER = 2`
  (physics.h:225); leftover delta retained (physics.c:1081, 1166-1167). Correct.

No refuted draft arithmetic is present. Degenerate handling: `dirlen > 1e-6f` guards the normalize
(physics.c:1142-1150); `dl ≥ 0.1` after the min-delta gate, so `distance/dl` cannot divide by zero.
A NaN delta fails `dl*dl >= 0.01` and exits safely; a NaN normal produces NaN output but no crash
(degenerate input, not a spec violation).

**Item 2 verdict: U.**

---

## Item 3 — Step / slope — **U**

- Slope limit: `Phys_GroundIsWalkable` requires `normal[2] > 0.707f` and rejects
  `PHYS_FF_NO_STEP (0x100000)` (physics.c:1174-1186; `PHYS_SLOPE_LIMIT` physics.h:209). Correct.
- Step constants: `PHYS_STEP_CLEAR = 1.0f`, `PHYS_STEP_LIFT = 0.25f` (physics.h:210-211). Clearance
  test `top − origin.z > 1.0` rejects (physics.c:1221-1224); lift is `0.25` normally and `1.0` when
  the floor hit is an actor (`traceC.type == PHYS_HIT_ACTOR`, physics.c:1226-1228). Matches the
  specified 1.0/0.25.
- `Phys_SlopeSlide` builds the true fall line `t × n` from the horizontal contour `(-n.y, n.x, 0)`
  and flips when `fall.z > 0` (physics.c:1318-1335); constant speed `ph_slopeslide · frametime`
  (physics.c:1338-1344); `|v| >= 1.0` gate (physics.c:1346-1349). Correct.

**Integration gap (not a formula error):** only `traceA` is ever written by the sweeps. `traceB`
and `traceC` are never populated anywhere in this file, yet `Phys_StepUp` derives "ground" from
`traceB`/`traceC` (physics.c:1205) and `Phys_SlopeSlide` reads `traceB` (physics.c:1307). Unless a
caller fills B/C, both return 0 unconditionally. This is a cross-slice wiring requirement to verify,
not a math defect in the constants requested here.

**Item 3 verdict: U** (with the B/C wiring caveat).

---

## Item 4 — Grids — **P**

**Cell tiling: correct.** `PHYS_CELL_SIZE 256` / `PHYS_CELL_SCALE 1/256` (physics.h:132-133).
`phys_cell_span` uses `floor(lo')` / `ceil(hi')−1` (physics.c:70-82), which is the right half-open
interval-to-cell mapping: a boundary hit at an integer is assigned to the cell that owns it, a
non-integer `hi` maps to `floor(hi)`, and the degenerate `hiIdx < loIdx` case is widened to one cell.
Negative coordinates are floored correctly via the truncate-then-step `phys_floor_long` (physics.c:50-58).
`phys_cell_rect` clamps `a,b` into `[0,n−1]`, returns 0 when the interval is wholly outside, and
re-establishes `b ≥ a` (physics.c:84-109). No off-by-one into `[0,n]`.

**No OOB indexing found:** cell spans are clamped; `Phys_CellEntries` rejects `cell >= cols*rows`
and yields count 0 when `cells == NULL` (physics.c:185-197); `phys_sweep_polyobj` bounds-checks
`pi` and face ranges (physics.c:891, 865); the actor loop bounds-checks `ai` and `polyIndex`
(physics.c:1037-1042). Build-pass counts and fills use identical spans, so `cursor` cannot overrun
(physics.c:310-362).

**Dedup — two real concerns:**

1. **A face can be missed** because the query rectangle is derived from the undersized swept AABB
   (Item 1): cells covering the omitted end-radius band are never visited, so a face there is never a
   candidate. This is a *grid-query* miss, not an epoch miss.
2. **Polyobj/face dedup is asymmetric.** The polyobj stage clips a brush's faces and stamps only
   `polyobjEpoch`, not `faceEpoch` (physics.c:897-903, 908). Those same faces, if also present in the
   world face grid, are tested *again* in the face stage (physics.c:994-1006) because their
   `faceEpoch` was never set. Result is unchanged (tie keeps the earlier record via strict `<`,
   physics.c:837), but the header's claim that the second array prevents "the same brush clipped
   twice" is only partly true — it prevents double *recording* via polyobj index, not double *testing*.
   Worse for typing: a brush reachable both as a world polyobj and as an actor is stamped in the
   polyobj stage (type `PHYS_HIT_FACE`) and then skipped in the actor stage, so it can never be
   reported `PHYS_HIT_ACTOR`. If an actor hit must carry type 2, that contract is violated for such
   brushes.

**Also flag (semantic risk):** the actor grid keys each actor on its **origin point** (physics.c:254-263)
but the actor is swept as its brush's faces. The query is the mover's swept AABB only; an actor whose
brush overlaps the mover while its origin lies outside the queried cells is never swept. Confirm the
original expands the actor query or links actors by brush AABB. The same caveat applies to the
`polyobjMins/Maxs` world-space assumption for the polyobj grid (physics.c:265-276).

**Epoch mechanics themselves are correct:** bumped once per query (physics.c:688-703, 750, 939),
stamp-before-solid-check is safe because `phys_clip_face` is cell-independent, and wrap zeroes the
stamp arrays before reusing epoch 1. A face spanning several cells is therefore tested once, never
dropped.

**Item 4 verdict: P** (mechanics U; candidate completeness + actor/type dedup are defects).

---

## Item 5 — Bounds / UB / `-m32` layout — **U**

- **420**: verified (see specifics above); ILP32 member walk ends at `0x1a4`.
- **80**: `PhysTrace` on ILP32 is 4 (four `uint8`) + 24 (`unk04[6]`) + 4 (`distance`) + 4 (`face`)
  + 12 (`normal[3]`) + 4 (`planeDist`) + 4 + 4 (`unk34/38`) + 4 (`owner`) + 16 (`unused40[4]`) = 80 =
  `0x50`; slot bases `0x64/0xb4/0x104` differ by `0x50` each and end at `0x154` (physics.h:341-344,
  387-389). Assert physics.h:359.
- **Integer math:** `phys_grid_dims` caps `cols,rows ≤ 8192` and `cols·rows ≤ 2²²` before the
  multiply (physics.c:216), so `cells`, `row*cols+col`, `iy*cols+ix`, and the various
  `cells*sizeof` products cannot overflow uint32 on this path. The `cols*rows` product is computed
  in `long` and short-circuits on the size test.
- **Unaligned access:** none. The trace/move records are typed structs written by member name; no
  byte buffer is cast to `float*`. All record float fields sit at 4-byte offsets on ILP32
  (`distance +0x1c`, `normal +0x24`, `planeDist +0x30`); slot bases are 4-aligned.
- **Minor stale-slot issue (R against the doc, not UB):** `Phys_TraceHull` and
  `Phys_SweepActorsAndPolyobjs` test `!grids->built` in the same guard as NULL and return `1.0`
  **before** `phys_clear_trace` (physics.c:721-725, 923-927). The header says traceA is left cleared
  for an unbuilt grid; it is not. A caller holding a stale `traceA.hit == 1` gets "no hit" from the
  return value while the slot still says hit. Clear after a non-NULL `block` check.

**Item 5 verdict: U** (no OOB/UB; 420/80 confirmed; stale-slot is a minor R).

---

## Numbered correction list

1. **`Phys_CellBoxFromBlock` X/Y end box (physics.c:496-503).** Add the hull radius to the end box:
   `emin = ox + delta[0] − r; emax = ox + delta[0] + r;` and likewise for Y (`oy`, `+delta[1]`, `r`),
   keeping the existing Z form. This is the highest-impact defect: it under-queries the grid and can
   miss end-of-move face/actor/polyobj contacts in every sweep.
2. **Clear trace slots before the unbuilt/NULL early return** in both `Phys_TraceHull`
   (physics.c:721-725) and `Phys_SweepActorsAndPolyobjs` (physics.c:923-927), or restructure so the
   guard only rejects NULL pointers and `!built` is handled after `phys_clear_trace` when `block` is
   valid.
3. **Resolve `PHYS_FACE_EPS`:** either apply the documented −0.001 front epsilon in the plane-approach
   test (`phys_swept_entry`/`phys_clip_face`) or delete the unused macro and correct the header's
   claim that a facing-epsilon gate is implemented (physics.h:198-200; physics.c:592-598).
4. **Confirm trace-slot `+0x3c`.** The code writes a pointer (`owner`) at trace `+0x3c`
   (physics.h:170, 309; physics.c:802, 1063). The supplied spec's `+0x3c extra-Z` must be the
   *move block* field (which the code matches at physics.h:332/380). If the *trace slot* `+0x3c` is
   meant to be extra-Z, this is a wrong field/type and must be changed to a float. Get an explicit
   ruling before release.
5. **Fix polyobj/actor dedup typing.** Stamp polyobj-owned faces in `faceEpoch` during
   `phys_sweep_face_range`/polyobj stage, or gate the actor stage on a separate condition, so an
   actor brush that is also a world polyobj can still be reported `PHYS_HIT_ACTOR`. As-is, polyobj
   stage runs first and permanently hides the actor type (physics.c:897-909, 944-967, 1044).
6. **Actor-grid query coverage.** Decide whether actors must be linked over their brush AABB rather
   than their origin point, or expand the actor query by the brush extent; otherwise a large actor
   brush can be missed when only its edge (not its origin cell) overlaps the mover (physics.c:254-263,
   1017-1050). Same review for the `polyobjMins/Maxs` world-space assumption.
7. **Wire `traceB`/`traceC`.** No function in this file populates them, yet `Phys_StepUp` and
   `Phys_SlopeSlide` depend on them. Either the caller populates them (document and test) or the
   slope-source selection must fall back to `traceA`. Until then both are effectively no-ops
   (physics.c:1205, 1307).
8. **(Optional, non-correctness)** The combined sweep re-tests polyobj faces in the face stage
   (Item 4). If perf matters, stamp those faces with `faceEpoch` in `phys_sweep_face_range`; it will
   not change results but will remove duplicate clipping work.
