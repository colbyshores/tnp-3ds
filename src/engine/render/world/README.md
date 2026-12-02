# `render/world` — BSP world-face collection (Phase 3)

`World_CollectFaces` is `R_RenderWorld` 0x483230 → `R_RecursiveWorldNode` 0x483000
plus the `R_EmitFace` 0x48d740 / `R_DrawFace` 0x48d890-head filter. It produces the
ordered face list the world pass draws; it does not project, rasterise, or touch the
framebuffer.

```
src/engine/render/world/world.h    public types + pinned constants
src/engine/render/world/world.c    traversal + filter (no libc, no libm)
src/engine/render/world/tests/     world_selftest (synthetic always, real map on demand)
```

## Build / run

```sh
make -C src/engine/render/world/tests                       # build (synthetic tests need nothing)
make -C src/engine/render/world/tests check VPK=/path/to/TC/MAPS.VPK
make -C src/engine/render/world/tests check VPK=... MAP='MAPS\COMPANY.VBM'
```

No assets are bundled; the pack path is an argument. `world.c` is also compiled by
`src/engine/Makefile` (`-Irender/world` is already wired) and `make -C src/engine
boundary` passes: the object's only undefined symbol is `__stack_chk_fail`.

## What was implemented

Traversal, per node:

```
node = bspNodes[i]
if (child < 0) -> leaf, never recursed
side = dot(plane->normal, camPos) - plane->dist        # R_SetFaceTexScale 0x482990
side >  +0.25 : front child -> agree list -> back child
side <  -0.25 : back  child -> disagree list -> front child
otherwise     : back child -> front child, NO list     # both scratch bits clear
stop flag checked before every child and after every face
```

Filter, per face (order as implemented, see PD-W5):

```
flags & 0x11000            -> skip   (FF_NODRAW | FF_MONSTERBLOCK)
textureId == -1 (int16)    -> skip
vertexCount > 61           -> skip
vertexCount < 3            -> skip   (port addition)
(flags & 0x80006) && !(flags & 0x10) -> deferred translucent
otherwise                  -> opaque
```

`World_OpaqueFaces` / `World_TranslucentFaces` partition a collected list in place
(pointer copy, order preserved) so the translucent pass can walk it backwards, which
is what `R_DrawTranslucentFaces` 0x493970 does with the engine's deferred array.

## Leaf-sentinel encoding chosen

`child < 0` ⇒ leaf. That is the original's own test (`child > -1` guards every
recursion, and a node is only "real" when `planeNum`, front child or back child is
`>= 0`), and shipped data uses `-1` as the only negative child value in all 23 maps
(the same encoding `map.h` `Map_Validate` accepts). Non-negative values are node
indices. Two guards the original does not have:

* a non-negative child `>= bspCount` is treated as a leaf and counted in
  `World_Stats.badChildren` (the original would index past the array);
* termination: at most `bspCount` node visits (`stoppedByNodeCap`, a cycle cannot
  spin) and at most `WORLD_MAX_DEPTH = 512` levels (`stoppedByDepth`). The deepest
  shipped tree measured is 172 levels (`MAPS\GENERATE.VBM`), typical 27–172, so the
  cap is ~3x headroom and bounds the stack.

## Port decisions

**PD-W1 — the runtime node lists are agree/disagree, not front/back (§5 is wrong).**
The on-disk node is 12 shorts in the writer's order
`posChild, negChild, plane, numFacesSubtree, front.first, front.num, back.first,
back.num, agree.first, agree.num, disagree.first, disagree.num`
(`research/sources/rtsource/bspbin/bspbin.c:1131-1138`, struct `bsp_node_t` in
`vr_defs.h:246-260`). The loader reads the first four shorts into runtime
`+0x00..+0x06`, discards the next four into a throwaway temp, and stores the
following four at runtime `+0x08/+0x0a/+0x0c/+0x0e` (`ParseVBMFile`, BSP loop). So
runtime `+0x08/+0x0a` = **agree** and `+0x0c/+0x0e` = **disagree** — coplanar faces
whose winding agrees/disagrees with the splitting plane (`FF_DISAGREE` 0x20) — and
`§5`'s "front first/num, back first/num" describes the four discarded on-disk shorts.
Shipped data confirms: `front.*`/`back.*` are zero in 100 % of the nodes of all 23
maps; `agree.*`/`disagree.*` are populated (COMPANY: agree 5295/6591 nodes,
disagree 798). This also explains the emit asymmetry the decompile shows: the camera
side picks the list whose winding faces that side.
**Consequence, open defect outside this lane:** `src/engine/map/map.c:1468-1471`
loads `countA..countD` from `rec+8..15` (the always-zero front/back) and comments
that `rec+16..23` are discarded — the opposite of the engine. Every `MapBspNode`
list range is therefore 0 and no traversal over the Map API can emit anything. The
selftest applies the corrected shorts in memory from the raw VBM (`bsp_list_fixup`)
and reports how many nodes it patched; it becomes a no-op when `map.c` is fixed.
Reported to the coordinator on the board.

**PD-W2 — `dist` is the distance from `camPos` to the face bbox centre.** Chosen over
a vertex centroid because `mins`/`maxs` are always present and the original's own
per-face culls are bbox-based (`R_FrustumRejectFace` 0x48f460 reads `face+0x08..0x1c`).
The original's translucent key is *not* a distance: `R_EmitFace` stores its 4th
argument into `DAT_006b7820[]`, and that slot is the traversal's frustum/PVS bitmask
(`R_PVSCheck` writes it, `R_FrustumRejectFace` ORs plane bits into it, `0x1f` is the
"skip the test" sentinel). The real far-to-near order comes from
`R_DrawTranslucentFaces` walking the deferred array in reverse. The port therefore
supplies a real distance (useful to the sort lane) and keeps emit order as the order
that matters.

**PD-W3 — `textureId == -1` is read as the 0xFFFF bit pattern.** `R_DrawFace` tests
`*(short *)(face+0x38) == -1`; `MapFace.textureId` is `uint16_t` in `map.h` (the
loader rejects a negative id at parse, so no shipped map carries the sentinel). The
port compares against `WORLD_NO_TEXTURE` 0xFFFF, which is the same predicate and
still catches a synthetic -1.

**PD-W4 — culls deliberately not ported.** `R_PVSCheck` 0x482ee0 (PVS/portal, owned
by the visible-set lane), `R_DrawFaceZRange` 0x482b30 and `R_DrawFaceZRangeSmall`
0x482d50 (node Z-range), the per-face frustum reject (projection lane), and the two
child-skip bits the original also reads out of plane scratch:
bit 0x02 (skip back child) and bit 0x04 (skip front child), set by
`R_SetFaceTexScale` when `dot(normal, playerOrigin)` exceeds ±0.827887
(`_DAT_00691558`). That test omits `- dist`, so it is a distance from the world
origin rather than from the plane and its geometric meaning is not pinned; guessing
it could silently drop whole subtrees. The port is therefore a **superset** of the
original's visible set — safe for the lanes downstream, which do the culling.

**PD-W5 — filter order and two deliberate strictness changes.** In the original the
`vertexCount > 61` and `textureId == -1` rejects live in `R_DrawFace`, which the
translucent path never reaches, so a translucent face with 62 vertices *is* deferred
and only rejected later at draw time. This lane applies both rejects to every face
before the translucent decision, so the collected list is exactly the set that can
actually be drawn (and the test can assert `vertexCount in 3..61` over all entries).
Two more: a `vertexCount < 3` face is dropped (the original has no lower bound, but
such a face has `(vertexCount-2)*3` triangle-index bytes, i.e. an underflow), and
the `> 61` compare is unsigned, where the original's is signed — the difference is
only visible for `vertexCount >= 32768`, which the loader's bounds check makes
impossible in a valid map.

**PD-W6 — the 256-entry translucent ceiling is kept.** `R_EmitFace` warns
"Warning:  MAX_TRANSLUCENT_FACES exceeded.\n" and drops the face past 256
(`DAT_006b61d8 > 0xff`). The port keeps `WORLD_MAX_TRANSLUCENT_FACES 256` so the
downstream array bound is the same, and counts drops in `droppedTransFull` instead of
printing. Because the port does no PVS/frustum pruning (PD-W4), the whole-map
translucent set exceeds 256 in half the shipped maps (12 of 23 hit the cap at the
world-AABB camera); the number drops once the caller's frustum reject is applied
upstream. The ceiling is a compile-time constant mirroring the engine's fixed array,
and `droppedTransFull` reports how many faces it cost, so a caller that wants the
whole set raises the constant rather than guessing from the count.

**PD-W7 — a node with an unusable `planeNum`.** The original enters the node body
whenever `planeNum >= 0 || front >= 0 || back >= 0` and then indexes
`planes[planeNum]` unconditionally, i.e. it reads `planes[-1]` for a node with
`planeNum == -1`. The port recurses both children and emits nothing, counted in
`nodesWithoutPlane`. `Map_Validate` guarantees `planeNum` in range for shipped data.

**PD-W8 — what the face cap counts.** The original's `_DAT_006b842c` is compared
against `DAT_006b61d4`, the number of faces actually *drawn*, which excludes the
deferred translucent faces and anything the frustum reject dropped. The port counts
every collected entry against `faceCap`, because in this lane the collected list is
the budget the caller allocated. `*stopOut` is set for any early stop (cap, `max`,
node cap, depth cap) and `World_Stats.truncatedByCap` / `truncatedByOutput` say which.

**PD-W9 — `Ren_View` is accepted and unused.** The signature carries the view so the
caller does not have to keep a parallel API, but nothing in this lane reads it: the
frustum planes belong to the projection lane's per-face reject, and the node-level
culls that would use them are not pinned (PD-W4).

**PD-W10 — no libm.** `World_FaceDistance` uses a local float square root (IEEE-754
exponent-halving seed + four Newton steps) because `src/engine/Makefile`'s boundary
check whitelists no math symbols for engine objects. Verified against `sqrtf` in the
selftest to < 1e-4.

## Where §5 / §6 were ambiguous or wrong

1. §5's node layout labels runtime `+0x08..+0x0e` "front/back first/num"; they are
   agree/disagree (PD-W1). §5 also says "for each of the node's two face lists" — the
   original emits exactly **one** list per node visit, chosen by the camera side, and
   the back-side emit is additionally gated on scratch bit 0x10, so a camera within
   0.25 units of the plane emits nothing from that node.
2. §5's `plane->type & 8` reads renderer scratch, not map data: `plane+0x14` is
   uninitialised after load (only bit 0 is force-cleared) and `R_SetFaceTexScale`
   recomputes bits 0x02/0x04/0x08/0x10 once per plane per frame from the eye
   position (stamp at `plane+0x10`). A port that reads `type` from the file gets
   garbage.
3. §6 places the `vertexCount > 61` / `textureId == -1` rejects in `R_DrawFace`,
   after the translucent defer, so they do not gate deferral (PD-W5).
4. §6 labels `DAT_006b7820[]` "sort dist"; it holds the traversal bitmask (PD-W2).
5. §5's stop flag is described as the face cap and the span budget; the span budget
   (`DAT_006b5cac < 1`) is a rasteriser-side counter this lane cannot know about, so
   the port's stop is the face cap plus the output bound only.

## Test results

`world_selftest` (34 synthetic checks + real-map checks), all passing:

* synthetic 3-node BSP: front-side order `f3, f0, f1(T), f4`; back-side order
  `f4, f2, f3`; on-plane `f4, f3` with no root list; four `-1` children not recursed;
  out-of-range child counted as a leaf; cyclic BSP stopped by the node cap; 520-deep
  chain stopped by the depth cap at exactly `WORLD_MAX_DEPTH`; every reject counted;
  `FF_FLATSHADE|FF_TRANSLUCENT` stays opaque; `faceCap`/`max` truncation; partition
  helpers.
* real map (`TC/MAPS.VPK`, `MAPS\COMPANY.VBM`, camera at the world-AABB centre
  (2409, 775, −579)): **5656 faces** (5428 opaque, 228 translucent), 5610 of 6591
  nodes visited, max depth 135, 24 faces rejected by `flags & 0x11000`, 0 duplicates,
  every emitted face a valid `MapFace` with `vertexCount` in 3..61; `faceCap 100`
  → 100 faces with `*stopOut` set; output bound 37 honoured; far-outside camera
  (100000, 100000, 100000) → 6467 faces, still terminates.
* all 23 shipped maps traverse with 0 failures: face counts 474 (`KAW1`) … 6103
  (`RIVER`), max depth 27 … 172, no guard fired, no duplicate emission.
