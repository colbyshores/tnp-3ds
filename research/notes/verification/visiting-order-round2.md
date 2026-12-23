# Visiting-order verification, round 2

Reviewer model: `litellm/deepseek-v4.1-flash` (variant: high).

Adversarial pass over the visiting-order work described in F3/F4 and C1-C5:
`src/engine/world/world_collide.c/.h`, `world_query.c`, `world_effects.c`,
`world_motion.c`, and `Pcode_FloatToInt` use in `src/engine/pcode/prims*.c` / `vm.c`,
against `evidence/tnp_decompiled.c` (`0x4022f0`, `0x402980`, `0x402a60`, `0x45fec0`,
`0x460430`, `0x45f7b0`, `0x45f9c0`, `0x46d6a0`, `0x43e510`) and `evidence/rpc_dis`.

Note: `research/notes/verification/playthrough.md` and
`bottom-screen-clock-outline.md` are **not present in this workspace**; scope was
reconstructed from the code, its comments (PD-WC*, PD-WQ*, PD-WE*), and the evidence
binary. No source was edited; only this file was created.

## Verdict

**Not accepted as parity-clean.** The edge-plane winding, the `0x43e510` float->int
semantics itself, the static scratch use in `sweep`/`trace_vertical`, and the
`BrushFirst`/`ActorKey` keys are internally consistent and match the decompiled retail
routines in the cases I could test by reading. Four findings below have concrete failing
scenarios; the first two are likely to be observable in normal play or scripted levels.

## Findings

### V1. Cell index conversion: retail rounds (`0x43e510`), the port truncates/floors

Confidence: high. Files: `src/engine/world/world_collide.c:449-458` (`cell_of`),
`src/engine/entity/entity.c:795-817` (`Entity_GridCell`), `src/engine/physics/physics.c:75-120,164-194,220-221`.

Retail calls `FUN_004ad270` (load double) then `FUN_0043e510` (the 18-byte x87 `fistp`
helper, round-to-nearest-even under the default control word; the port's own
`values.c:266-273` pins exactly this) before the range test in:
`0x402980` (actor link, lines 1256-1264), `0x4022f0` (brush relink, lines 963-1010),
`0x46dd60` (mover trace cell range, lines 96732+), `0x46dc00` (sphere cell range),
`0x46dee0`, and `0x496ad0` (face grid insert). The port uses `(int)c` truncation in
`cell_of`/`Entity_GridCell` and floor/ceil-1 in `Phys_CellRangeForAABB`, and the
comment at `entity.c:805-808` explicitly claims the helper "truncates" -- contradicting
`values.c`'s pinned round-to-even semantics.

Concrete failing scenarios:
- Actor at grid coordinate `x = 2.6` cells: retail `0x402980` links it into cell 3;
  port `Entity_GridCell` / `WorldCollide_ActorKey` (`cell_of`) put it in cell 2. An
  actor at 2.4 and one at 2.6 are in different cells in retail (row-major visit order
  decided by cell) but the same cell in the port (order decided by link stamp), so
  `floor_actor`'s last-met-wins rule and `met_before` ties can pick a different actor.
  The same shift changes `WorldCollide_BrushFirst`'s "first cell" for brush minima.
- Actor at grid coordinate `-0.6` cells (about 154 world units outside the grid's min
  corner): retail rounds to cell `-1`, fails the bounds test and does **not** link it
  (`0x402980:1264`); the port's `Entity_GridCell` truncates `-0.6` to `0` and links it
  into cell 0, making it a collision/query candidate that retail does not have.
- A mover at `x = 2.6` cells, radius 16 units (0.0625 cell): retail `0x46dd60` rounds
  both ends to cell 3; the port's `cells_under` truncates both to cell 2, so
  `trace_faces`/`brushes_met` test a different column and can hit/miss different faces.
- A face/brush whose AABB minimum is at 2.6 cells is filed into cell 3 by retail
  (`0x496ad0`/`0x4022f0`) and into cell 2 by `Phys_CellRangeForAABB` (floor/ceil-1).
  Grid construction and queries are self-consistent in the port, but the partition is
  shifted half a cell from retail's, which moves borders and cell-list order.

### V2. Link/relink order is batched in slot order, not chronological (script origins, spawns, same-tick queries)

Confidence: high for order reversal; medium for visible consequence.
Files: `world_effects.c:219-254` (`grid_upkeep`), `world.c:386-434` (`World_Tick`),
`world_effects.c:1472`, `world_collide.c:551-555`.

Retail's `0x402980` inserts at the cell-list head at the moment of the call, and a
script that sets an actor's origin relinks it right there (the port's own comment
`world_effects.c:240` names `0x401560`). The port only notices origin changes in
`grid_upkeep`, and then walks slots `0..511`, calling `WorldCollide_Linked` in slot
order. It also stamps newly spawned actors in that same slot order.

Concrete failing scenarios:
- A script/tick moves actor A (slot 100) and then actor B (slot 10) into the same cell.
  Retail relinks A then B, so B is head (met first; with `floor_actor`, the last met is
  A). The port's upkeep relinks B (slot 10) then A (slot 100), so A gets the newer
  stamp and is treated as head: `under`/`met_before` makes the opposite actor the
  floor / tie winner.
- A script moves an actor and then (same tick, before upkeep) calls a sight or
  position query. `world_query.c` computes the actor's key from current origins but
  `WorldCollide_LinkedAt` still holds the pre-move stamp, so same-distance ties resolve
  against retail's "just relinked = newest" order.
- Multiple actors spawned in one tick (e.g. a burst/explosion service) are ordered by
  slot instead of creation order. The player created after `engine_hook_level` /
  `World_SpawnLevel` (`engine_subsystems.c:1229-1260`) inherits the same issue if its
  slot is not the highest: retail links it last (newest), the port sorts it by slot.

### V3. Link clock wrap and the `UINT32_MAX` sentinel

Confidence: deterministic, but needs ~4.29e9 `WorldCollide_Linked` calls.
Files: `world_collide.c:549-570`, `world_effects.c:237-252`.

`WorldCollide_Linked` does `g_linkedAt[slot] = ++g_linkClock` with no wrap handling,
and `WorldCollide_LinkNew` uses `UINT32_MAX` as "not yet linked". When `g_linkClock`
reaches `UINT32_MAX`, that stamp is indistinguishable from the LinkNew sentinel:
`grid_upkeep` (`fresh = ... || LinkedAt == UINT32_MAX`) then relinks the slot every
frame until the clock wraps to 0. On that wrap the linked actor gets stamp 0, so
`actor_key` produces `UINT32_MAX - 0 = UINT32_MAX` for the stamp field, sorting it
behind every other actor as if it were the oldest link, and `grid_upkeep`'s
`LinkedAt <= S.linkClock` test misclassifies same-pass relinks. With 512 moving solid
actors at 30 Hz this is roughly 78 hours of continuous play; a benchmark/soak wrapper
or a busy script calling `linkActor` in a loop can reach it sooner.

### V4. `WorldCollide_BrushFirst` is not irreflexive; equal poly indices compare as "a before a"

Confidence: medium (needs two live polyobj entities sharing one `union_08` index).
Files: `world_collide.c:580-607`; used at `world_collide.c:1004` and
`world_query.c:474-475,969`.

When `a == b` and the poly is in the cell's list, the scan returns 1 ("a comes
before b"). The function documents a strict order ("1 = a is met before b"), so
`BrushFirst(p, p)` returning true violates the contract used by the insertion sort in
`brushes_met`/`wq_sweep` and by `wq_ray_cell`'s min-selection. If two live entities
carry `ENTITY_FLAG_POLYOBJ` with the same `MapPolyobj` index (a second spawn of an
existing brush actor type, or a save/load duplicate), equal-poly entries are reordered
on every insertion and `wq_ray_cell` keeps selecting the duplicate against itself
before either is marked `done`; retail's cell list would keep both nodes in link
order. The fix is a guard (`a == b` -> return 0, or key on slot, not poly index).

## Checks that found no failure (for the record)

- (5) Edge planes by winding: `face_plane` merges the two `0x46dab0` forms correctly
  (`n = s*normal, w = -s*dist`). `corner()`'s `n-1-i` is the retail stored order
  (`map.c` keeps disk order; `Map_ConvexOutline` emits `n-1-i` in `out[]`), so
  `edge_plane`'s `e x n` matches `0x46d6a0` for both full and reduced outlines, and the
  DISAGREE negation in retail equals using the effective normal. `ceiling_actor`'s
  square is listed in disk order and `corner()` reverses it, so its edges point
  outward for the downward-facing plane.
- (3) Static scratch `met`/`under`: `sweep_brush`, `trace_faces`, `test_face`,
  `floor_actor` and `brushes_met` do not post messages or run scripts; `World_PostMessage`
  only queues, and messages are dispatched in `World_Tick` between moves. No nested trace
  or re-entry into the static arrays was found from these paths.
- (6) `WorldCollide_FaceTouches`/`nearest_plane` use all vertices in `inside_face` /
  `outline_point`, matching `0x465f40`'s `vertexCount` loop; the prism test in
  `world_query.c` uses `wq_corners` (convex outline) like `0x466c00` does via
  `0x465080`.
- (7) `Pcode_FloatToInt` reproduces `0x43e510`'s low dword, ties-to-even and x87
  indefinite cases (NaN/overflow -> 0, `2^31` -> `INT32_MIN`). A scan of
  `rpc_dis evidence/SCRIPTS.RPC -all` found no non-integral `I_PUSHF` literal fed
  directly to an index-taking prim (candidates were coordinates/angles/ranges, e.g.
  `spawnXYZ`, `jump`, `findActorsInRange`, `keyValueFor`); so no shipped-RPC index is
  known to have changed.

## What I did NOT verify

- Did not read `playthrough.md` or `bottom-screen-clock-outline.md` (missing), so the
  exact F3/F4/C1-C5 diffs (and whether cell rounding was intentionally out of scope)
  could not be checked against the change description.
- Did not build or run any test suite, the playthrough bot, or a level; all conclusions
  are from code and decompiled evidence.
- Did not exhaustively trace every retail link/unlink/relink caller outside the cited
  functions (e.g. every spawn or save/load path); I checked `WorldEffects_OnDestroy`
  and `WorldCollide_Reset` via `World_SetMotion`/`engine_hook_level`.
- Did not verify `0x45f130`/`0x45fab0` tie replacement semantics for upward actor hits
  against `met_before`'s `<=` in `trace_vertical`.
- Did not analyse the push chain ordering (`0x467650`/`0x467c20`) beyond reading
  `push_linear`/`push_turn`, nor the RPC stack flow control-flow-sensitively (only an
  instruction-window scan for literal index arguments).
