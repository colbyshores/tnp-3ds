# Physics broadphase — PD-P1 no-change determination (independent audit)

**Reviewer model:** `deepseek-v4.1-flash` (variant `high`).
**Date:** 2026-12-06.
**Stance:** independent adversarial verifier; I drafted none of this code.
**Scope:** read-only audit of the PD-P1 claim that the broadphase needs no
change — the swept AABB is a conservative superset of the hull, retail's
candidate bounds are AABBs too, the ellipsoid support is narrow-phase only, and
the residual is performance-only.
**Pinned source:** `/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`
(read-only). Ghidra was not used or mutated; `/mnt/nas/Vaults` was not touched.
**Knowledge base:** live Obsidian MCP (`obsidian_search_notes`) queried for
`physics broadphase PD-P1 ellipsoid` and `CellBoxFromBlock CellRangeFromSweep`;
no Take-No-Prisoners physics/broadphase note exists. Prior art is the repo's
`research/notes/verification/pd-p1-cylinder.md` §4, re-verified here independently.
**Build state:** `src/engine/physics/physics.c` and `physics.h` are unmodified at
HEAD `cd58467`. The working tree carried four unrelated in-progress HUD files
(mtime 17:42–17:43); they were not touched by this audit. The only file written
here is this note.

---

## Verdict summary

| # | Question | Verdict |
|---|---|---|
| 1 | Retail candidate bounds: swept AABB / sphere / segment helpers use radius + 256-unit cells, no ellipsoid | **PASS** — `FUN_0046dc00`, `FUN_0046dd60`, `FUN_0046dee0` are centre±radius transforms; `FUN_00460c40` is an AABB with `1.0` slop. |
| 2 | Port swept AABB covers the true swept hull (never misses) | **PASS** — `Phys_CellBoxFromBlock` is exactly the union of the start and end hull boxes; the projection proof closes it. |
| 3 | Port candidate enumeration is complete under its own grid mapping | **PASS** — insert and query share one `floor`/`ceil−1` map (`map.c` ≡ `physics.c`); a face that can touch the hull must share a queried cell. |
| 4 | Ellipsoid support is narrow-phase only | **PASS** — the support is reached only via `phys_swept_entry` → `phys_clip_face`; retail's grid helpers never call `FUN_00465080`. |
| 5 | Residual is performance-only (no fidelity change) | **PASS WITH FINDING** — no contact can be gained or lost; but "candidate set ≤ retail" / "tests fewer" is not literally true across the two quantization conventions (F1, F2). |
| 6 | Prior `physics-trace-audit` X/Y end-box defect is resolved | **PASS** — `physics.c:509–516` adds `±radius` to the end box; F4 notes the missing dedicated regression test. |
| 7 | Build/tests | **PASS** — physics selftest 69 ok / 0 FAIL; engine builds; `boundary` PAL OK; ILP32 `layout` OK. |

**Overall: PASS WITH FINDINGS.** The substantive determination is confirmed:
the broadphase is a complete AABB superset, the ellipsoid lives only in the
narrow phase, and no contact outcome depends on the port-vs-retail candidate
difference. The findings are claim-precision and test-coverage, not behaviour.

---

## 1. Retail helpers — what the bounds actually are

### 1.1 `FUN_0046dc00` — sphere/point range (`0x46dc00`)

`tnp_decompiled.c:96665–96731`. It scales four endpoints by `0.00390625` and
writes the cell indices:

```c
param_1[1] = ROUND(((y - r) - originY) * 0.00390625);   // row lo
param_1[3] = ROUND(((y + r) - originY) * 0.00390625);   // row hi
*param_1   = ROUND(((x - r) - originX) * 0.00390625);   // col lo
param_1[2] = ROUND(((x + r) - originX) * 0.00390625);   // col hi
```

then clamps rows to `[0, rows-1]` and cols to `[0, cols-1]` (and returns the
"empty" sentinel when the low corner is outside on the negative side). So the
retail point/sphere helper is `centre ± radius`, cell size 256, **nearest-integer
quantization**.

### 1.2 `FUN_0046dd60` — swept range (`0x46dd60`)

`tnp_decompiled.c:96732–96806`. Per axis:

```c
lo = (origin - worldOrigin) - radius;
hi = (origin - worldOrigin) + radius;
if (delta >= 0) hi += delta; else lo += delta;
colLo = ROUND(lo * 0.00390625);
colHi = ROUND(hi * 0.00390625);
```

clamped to the same grid. This is the union of the start and end circle
intervals, i.e.
`[c − r + min(0,d), c + r + max(0,d)]`, with **no `1.0` slop**.

### 1.3 `FUN_0046dee0` — segment range (`0x46dee0`)

`tnp_decompiled.c:96807–97000`. Builds the min/max of the two segment endpoints
per axis, expands both by `param_5` (radius), then applies the same
`(coord − worldOrigin) * 1/256` quantize-and-clamp. Same AABB family.

### 1.4 `FUN_00460c40` — `PH_CellBoxFromBlock` (`0x460c40`)

`tnp_decompiled.c:88301–88364`. Exactly the claimed slop:

```c
lo.x = (ox - r) - 1.0;      hi.x = (ox + r) + 1.0;
lo.y = (oy - r) - 1.0;      hi.y = (oy + r) + 1.0;
lo.z =  oz      - 1.0;      hi.z = (oz + h) + 1.0;
if (delta >= 0) hi += delta; else lo += delta;   // all three axes
```

The helper stores into `+0x158..+0x16c`, the same `sweptMins`/`sweptMaxs` fields
the port pins at `physics.h:346–347, 392–393`.

### 1.5 Which helper the movement sweep actually queries

- Moved hull `FUN_0045fec0` (`0x45fec0`, `tnp_decompiled.c:87699`) queries with
  `FUN_0046dd60(&local_60, param_1+4, param_1+0x1c, *(float*)(param_1+0x34))` at
  `tnp_decompiled.c:87748`: **origin + delta + radius, no slop**.
- The zero-length/point overlap `FUN_0045fb00` (`0x45fb00`) queries with
  `FUN_0046dc00(&local_60, param_1+4, radius)` (and computes `FUN_00460c40` on
  the next line) at `tnp_decompiled.c:87545–87546`.
- The `+0x158` swept box is re-queried through `FUN_0046dd60(..., radius 0.0)`
  at `tnp_decompiled.c:92148, 92748` — i.e. the slop box is consumed as a box,
  not as a radius query.

There is **no ellipsoid broadphase** anywhere in this path: every candidate
bound is a circle/AABB in the XY grid. Verdict row 1: **PASS**.

---

## 2. Port swept AABB is a true superset

`Phys_CellBoxFromBlock` (`physics.c:480–529`):

- start hull box: `[ox−r, ox+r] × [oy−r, oy+r] × [oz, oz+h]` (`500–505`);
- end hull box: `[ox+dx−r, ox+dx+r] × [oy+dy−r, oy+dy+r] × [oz+dz, oz+dz+h]`
  (`509–520`);
- writes the per-axis union to `sweptMins/Maxs` (`522–527`).

This is exactly retail §1.4 minus the `1.0` slop. Algebraically the X interval is
`ox − r + min(0,dx) .. ox + r + max(0,dx)`, identical to retail's
`FUN_0046dd60` interval in §1.2.

**Proof (independent of retail).** Let the hull be
`H = { c + q + s·d : q ∈ E, s ∈ [0,1] }` with
`E ⊆ [−r,r] × [−r,r] × [−h/2,h/2]` (the ellipsoid is inscribed in the cylinder
box). On each axis `i` the projection of `H` is
`[c_i − e_i + min(0,d_i), c_i + e_i + max(0,d_i)]`, which is precisely the union
of the start and end box intervals the code computes. Hence `H ⊆` the swept box
on every axis, so the XY box sent to the grid covers every face, actor, and
polyobj the hull can touch in XY.

The ellipsoid is *inside* that box (its semi-axes are `(r,r,h/2)`), so using an
AABB here cannot drop a contact; it can only add candidates. Verdict row 2:
**PASS**.

---

## 3. Port candidate enumeration is complete under its own grid map

The port's insert and query paths share one transform:

- `physics.c:61–93` (`phys_floor_long`, `phys_ceil_long`, `phys_cell_span`):
  low = `floor((lo−origin)*1/256)`, high = `ceil((hi−origin)*1/256) − 1`;
- `physics.c:95–120` (`phys_cell_rect`) clamps to `[0,n−1]` and returns empty
  only when the interval misses the grid entirely;
- `physics.c:162–179` (`Phys_CellIndex`) uses the same `floor` for point
  membership;
- `map.c:650–695` and `Map_CellIndex` (`map.c:720–733`) use the identical
  helpers, so the map face grid and the physics grids tile identically
  (README PD-6; the port makes this convention explicit, and `map.c:3028` calls
  the `ceil−1` high edge an open item only for an *independent* oracle).

Therefore: a face whose XY AABB intersects the hull's XY box shares at least
one cell with the query box; that face is inserted into every cell its AABB
overlaps by the same `floor`/`ceil−1` map; and the query enumerates every cell
the box overlaps. The shared cell is queried, so the face is a candidate. This
is the airtight "never misses" argument and it does not depend on retail's
convention. Verdict row 3: **PASS**.

The query itself is the XY swept box, at `physics.c:777–778` (`Phys_TraceHull`)
and `physics.c:995–996, 1021–1022, 1074–1075` (polyobj/face/actor stages).
`sweptMins/Maxs[2]` are never read anywhere (grep: only writes at `522–527`), so
the omitted Z slop is inert for the 2-D grids.

---

## 4. Ellipsoid support is narrow-phase only

Port: `phys_support` (`physics.c:568–575`) is called only from
`phys_swept_entry` (`physics.c:618`), which is called only from
`phys_clip_face` (`physics.c:659, 701`), which is called only from the three
per-candidate trace loops (`physics.c:812, 914, 1052`). No grid/range/AABB
function calls it.

Retail: `FUN_00465080` (`0x465080`, `tnp_decompiled.c:90861`) is called at
`86943, 87043, 87146, 91762, 91802, 92309` — the trace/point-clip sites. In
particular `PH_TraceMovedHull` (`0x466cd0`) calls it at
`tnp_decompiled.c:91802`, and the moved-hull grid query at `87748` is
`FUN_0046dd60` (radius only). The range helpers `FUN_0046dc00`, `FUN_0046dd60`,
`FUN_0046dee0`, and `FUN_00460c40` never call `FUN_00465080`.

So retail's ellipsoid support, like the port's, is a narrow-phase plane/edge
inflate applied to candidates the AABB grid already returned. Verdict row 4:
**PASS**.

---

## 5. The residual is performance-only — with a precision finding

Two distinct facts must not be conflated:

1. Retail's `CellBoxFromBlock` has `1.0` slop on all six faces. The port's
   `CellBoxFromBlock` omits it. Since the port's tight box already covers the
   hull, the slop is not needed for completeness; the omission only changes how
   many candidates are visited.
2. Retail's **actual moved-hull query** (`FUN_0046dd60` at `87748`) has **no
   slop** at all. The port's tight XY box equals that query interval. So on the
   path that matters, the port is not "smaller than retail"; it matches it.

**Finding F1 (claim precision, not a defect).** The statement "the port
candidate set is ≤ retail and never misses" is not literally true as a
cell-index comparison, because the two engines quantize differently:

- retail's quantizer is `FUN_004ad270` → `FUN_004b2870`
  (`tnp_decompiled.c:155750–155756`, body `return (float10)ROUND(param_1);`)
  followed by `FUN_0043e510` (`(longlong)ROUND(in_ST0)`), i.e.
  **round-to-nearest**;
- the port uses `floor` for the low edge and `ceil−1` for the high edge.

Nearest-integer cells are effectively `[k−0.5, k+0.5)`; the port's cells are
`[k, k+1)`. The two grids are offset by half a cell (128 world units). Concrete
scaled interval `[10.6, 11.9]`: the port queries cells `{10, 11}`, retail
`{11, 12}` — neither is a subset of the other, yet both cover the interval and
each engine inserts objects with its own map. Cell-index comparison is therefore
the wrong invariant. The correct invariant is §2+§3: the port's box covers the
hull and its insert/query maps agree, so no contact is missed. The *substantive*
"performance-only, no fidelity change" conclusion still holds; only the "≤" and
"tests fewer" wording is unsupported. This is documentation precision.

**Finding F2 (INFO).** "Retail adds `1.0` slop" must be qualified: the slop is
in `CellBoxFromBlock`, while the moved-hull sweep query is the slop-free
`CellRangeFromSweep`. The port's tight box is the faithful counterpart of the
latter.

**Finding F3 (INFO).** The port also omits the slop on Z (`oz .. oz+h` vs retail
`oz−1 .. oz+h+1`). No port consumer reads `sweptMins[2]/sweptMaxs[2]`, so this
is inert.

---

## 6. Prior `physics-trace-audit` defect — resolved

That audit found the X/Y end box was the end **centre** only, so an end-of-move
contact in `[c+r, c+r+dx]` was never a candidate. Current
`physics.c:507–516` explicitly adds `±r` to the end box on X and Y, matching the
union formula in §2. The defect is fixed.

**Finding F4 (LOW, test coverage).** No selftest case targets a face reachable
only in the end-expansion tail (e.g. `r=16, dx=+5`, face AABB in
`[c+16, c+21]`). The real-map sweep checks are indirect; a direct regression
case would lock the fix. This is coverage, not a code defect.

---

## 7. Build and test evidence

Run from the repo root; pack `TC/MAPS.VPK`:

```
make -C src/engine/physics/tests check VPK=$PWD/TC/MAPS.VPK
  → 69 ok / 0 FAIL; real map company.vbm: faces=12269 entries=18999
    actors=275 polyobjs=69; downward sweeps hit COMPANY faces; slide/step/
    slope/actor/polyobj checks pass.

make -C src/engine
  → links tnp_engine (all objects, no errors).

make -C src/engine boundary
  → "PAL boundary OK".

make -C src/engine/physics/tests layout
  → "-m32" compile; "physics.h record offsets hold for a 32-bit target".
```

No decompiler, Ghidra workspace, or vault was modified.

---

## 8. Findings list

| ID | Severity | Finding |
|---|---|---|
| F1 | claim precision (no behaviour) | "Port candidate set ≤ retail" is false as a cell-index statement: retail quantizes to nearest (`ROUND`), the port uses `floor`/`ceil−1`; the grids are half a cell apart. Completeness (the actual no-miss property) is independently proved; the conclusion "performance-only" is unchanged. |
| F2 | INFO | The `1.0` slop is in `CellBoxFromBlock`; the live moved-hull query (`CellRangeFromSweep`) has none, so the port's tight box matches the relevant retail query. |
| F3 | INFO | Port omits Z slop; `sweptMins/Maxs[2]` are never consumed, so no effect. |
| F4 | LOW | No dedicated regression test for the fixed end-of-move candidate bug; real-map coverage is indirect. |
| — | — | Ellipsoid narrow-phase-only and the AABB-superset proof are clean. |

**Determination:** the PD-P1 broadphase requires no change. The port's swept
AABB is a complete, conservative XY superset of the ellipsoid hull under a
consistent insert/query grid; the ellipsoid support is confined to the
narrow-phase clip; and the remaining port-vs-retail difference changes candidate
count only, not the set of contacts that can be found. **PASS WITH FINDINGS**
(F1–F4).
