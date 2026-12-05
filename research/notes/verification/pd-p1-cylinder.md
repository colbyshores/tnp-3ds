# PD-P1 — mover support is the retail ellipsoid, not the AABB corner

**Reviewer model:** `litellm/deepseek-v4.1-flash` (variant `high`).
**Date:** 2026-12-05.
**Scope (uncommitted):** `src/engine/physics/physics.c` (`phys_support`,
`phys_hull_box` region ~555–590) and
`src/engine/physics/tests/physics_selftest.c` (new `run_cylinder_support`,
updated 60° slide constants).
**Pinned source:** `/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`
(read-only). No Ghidra mutation; `/mnt/nas/Vaults` untouched.
**Knowledge base:** queried the live Obsidian MCP (`obsidian_search_notes`) for
`PH_FaceTraceSetup ellipsoid support PD-P1` and `PD-P1 cylinder hull support`;
no Take-No-Prisoners PD-P1 note exists yet (only unrelated `10-projects/*`
hits). The prior `verification/stat-live.md` calls this change out as
*unrelated* to that slice, so it has not been covered elsewhere.
**Method:** decomp/port comparison, repo-wide support-path search, from-first-
principles recomputation of every new/changed number, full rebuild + suite run,
and a broadphase-conservativeness proof.

---

## Verdict summary

| # | Question | Verdict |
|---|---|---|
| 1 | Decomp formula, operand order, `h` halved, per-axis squares, face **and** edge planes, point **and** moved hull | **PASS** — `sqrt((n.x*r)^2+(n.y*r)^2+(n.z*h*0.5)^2)` confirmed at `0x465080` for the face plane and every edge plane, under both tracers. |
| 2 | Port formula, sign/abs, overflow/NaN, axis reduction, no other AABB-corner path | **PASS** — `e[i]*n[i]` squared and summed; signs vanish; tight `float` ranges; no remaining `|n|·e` support anywhere. |
| 3 | Recompute 45°/60° numbers; old formula fails the clears test; 69 checks not weakened | **PASS** — all numbers reproduce from geometry; the clears case blocks under the old formula (`t=0.914214`); 69 ok / 0 FAIL; only expected constants updated, no tolerance loosened. |
| 4 | Broadphase AABB conservative; retail broadphase; fidelity vs performance | **PASS** — AABB is a proven superset of the swept ellipsoid; retail's `FUN_00460c40` is also an AABB (with `+1.0` slop). Difference is candidate count → **performance**, not fidelity. |
| 5 | Build/tests | **PASS** — selftest `69/69` PASS; `make -C src/engine` up to date; `boundary` **PAL boundary OK**; ILP32 `layout` target OK. |
| 6 | Scope | **PASS (PD-P1)** / **INFO** — the PD-P1 diff is exactly the two subject files; the working tree also carries an unrelated `menu.h` change (see F2). |

**Overall: PASS WITH FINDINGS** — the functional claim is confirmed. The
findings are documentation/terminology/scope, none behavioural.

---

## 1. Retail decompilation — `FUN_00465080` @ `0x465080`

Support computation (face plane), `tnp_decompiled.c:90887–90894`:

```c
    local_c = *pfVar7 * param_2;            // n.x * radius
    local_8 = pfVar7[1] * param_2;          // n.y * radius
    local_4 = pfVar7[2] * param_3 * 0.5;    // n.z * height * 0.5
    fVar9 = FUN_0043e6e0(&local_c);         // sqrt(sum of squares)
    ...
    fVar3 = (float)fVar9;
```

`FUN_0043e6e0` @ `0x43e6e0` (`tnp_decompiled.c:52654–52658`):

```c
float10 FUN_0043e6e0(float *param_1)
{
  return SQRT((float10)*param_1 * (float10)*param_1 +
              (float10)param_1[2] * (float10)param_1[2] +
              (float10)param_1[1] * (float10)param_1[1]);
}
```

So `L = sqrt((n.x*r)^2 + (n.y*r)^2 + (n.z*h/2)^2)` — the support of an
ellipsoid with semi-axes `(r, r, h/2)`, i.e. a **circular horizontal
cross-section** of radius `r`. This is *not* the right-circular-cylinder
support `r*sqrt(nx^2+ny^2)+(h/2)|nz|` and *not* the AABB corner
`r|nx|+r|ny|+(h/2)|nz|`.

**Operand mapping is correct.** `param_2` is radius (+`0x34`), `param_3` is
**full** height (+`0x38`): the callers build the hull centre as
`origin.z - height * -0.5` (`tnp_decompiled.c:86922`, `:87044`, `:87147`,
`:92308`), and `physics-collision.md:160` pins `+0x34/+0x38 = radius/height`.
Hence `local_4 = n.z * height * 0.5 = n.z*(h/2)`. The radius terms are squared
**separately** inside `FUN_0043e6e0` (one product per axis), not squared as a
sum.

**Face plane** — the inflated plane distance is written at
`tnp_decompiled.c:90897`:

```c
    pfVar7[3] = -((fVar3 * fVar4 + *pfVar5) * *pfVar7 +
                 (fVar1 * fVar3 + pfVar5[1]) * pfVar7[1] + (fVar2 * fVar3 + pfVar5[2]) * pfVar7[2]);
```

with `fVar3 = L` and `fVar4/fVar1/fVar2` the same normal, giving
`-(L + c·n)` for a unit normal.

**Every edge plane** — the loop re-runs the identical support formula per edge
normal (`tnp_decompiled.c:90913–90918`):

```c
      local_c = *pfVar6 * param_2;
      local_8 = pfVar6[1] * param_2;
      local_4 = pfVar6[2] * param_3 * 0.5;
      fVar9 = FUN_0043e6e0(&local_c);
      ...
      pfVar6[3] = (float)-((... (float)fVar9 * *pfVar6 ...) * *pfVar6 + ...);
```

So the ellipsoid support inflates **both** the face plane and every edge plane.

**Both tracers.** `FUN_00465080` is called before `PH_TracePointHull`
(`0x4656d0`) at `tnp_decompiled.c:86943, 87043, 87146`, and
`PH_TraceMovedHull` (`0x466cd0`) calls it itself at `tnp_decompiled.c:91802`
(`FUN_00465080(param_1,param_3,param_4);` is the first statement of
`FUN_00466cd0`). Both the point-hull and moved-hull paths therefore trace the
same ellipsoid-inflated planes. Claim 1 is fully confirmed.

---

## 2. Port formula and callers

`physics.c:568–575`:

```c
static float phys_support(const float n[3], const float e[3])
{
    float sx = e[0] * n[0];
    float sy = e[1] * n[1];
    float sz = e[2] * n[2];

    return sqrtf(sx * sx + sy * sy + sz * sz);
}
```

with `phys_hull_box` (`physics.c:582–590`) supplying `e = (r, r, h/2)`. This is
exactly `sqrt((r n.x)^2+(r n.y)^2+((h/2) n.z)^2)`. Multiplication commutes, so
`e[i]*n[i]` matches the retail operand order.

- **Signs/abs:** each term is squared, so the sign of `n` is irrelevant; no
  `fabsf` guard is needed. The AABB path's `fabsf` was removed correctly.
- **Axis reduction is exact:** for a unit axis normal, `sqrtf(r*r)` rounds back
  to `r` (the relative error of `fl(r*r)` is halved by the square root and is
  below `0.5 ulp`), so axis-aligned results equal the old `|n|·e` exactly.
- **Overflow/NaN:** `n` is a face/edge normal (edge normals can be large but
  bounded by `|n_face|·|edge|`), `e ≤ max(r,h/2)`; products stay well inside
  `float` range. `sqrtf(0)` is `0`. No division, no NaN source is introduced.
  (Retail uses x87 `float10` for the products/sqrt; the port's `float` is a
  pre-existing precision choice across the whole subsystem, not a regression.)
- **Scale invariance is preserved for un-normalised edge normals:** the port's
  edge planes `m = n_face × edge` are not normalised, but
  `phys_swept_entry` computes `g0 = m·c - dplane - |m|·support(mhat)` and
  `denom = m·d`; both scale by `|m|`, so `t` is unchanged. The ellipsoid support
  (homogeneous of degree 1) is therefore applied correctly to non-unit edge
  normals, matching the unit-normal retail formula.

**No other collision path uses the AABB corner.** Repo-wide search:

- `grep -rn "fabsf" src/engine/physics/` — only `physics_selftest.c:87`
  (`nearf`) and a zero-length-normal guard at `physics.c:690`.
- The only caller of `phys_support` is `phys_swept_entry` (`physics.c:618`);
  `phys_swept_entry` is called only from `phys_clip_face` for the face plane
  (`:659`) and each edge plane (`:701`).
- Both trace entry points (`Phys_TraceHull`, `Phys_SweepActorsAndPolyobjs`) and
  every movement routine (`Phys_SlideMove`, `Phys_StepUp`) funnel through
  `phys_clip_face`. `Phys_CellBoxFromBlock` remains the pure broadphase AABB
  (see §4). The old `sum |n_k| e_k` support is gone everywhere.

---

## 3. Tests — from-first-principles recomputation

Mover `r=5`, `h=10` ⇒ `e=(5,5,5)`, hull centre `c=(origin.x, origin.y, origin.z+5)`.

### 45° diagonal wall (`run_cylinder_support`, `physics_selftest.c:317–364`)

Wall normal `n=(-1/√2,-1/√2,0)`, plane `x+y = -dist·√2`, `c=(0,0,25)`,
`d=(10,10,0)`.

- Ellipsoid support: `sqrt((5/√2)^2+(5/√2)^2+0)=sqrt(12.5+12.5)=5`.
- Clears, `dist=-20`: `g0 = 0 - (-20) - 5 = 15`; `|n·d| = 20/√2 = 14.142136`;
  `t = 15/14.142136 = 1.060660 > 1` ⇒ **miss** (`frac=1.0, hit=0`). ✓
- Still blocks, `dist=-15`: `g0 = 15 - 5 = 10`; `t = 10/14.142136 = 0.707107`
  ⇒ **face hit**, normal `(-0.7071,-0.7071,0)`. ✓
- **Old AABB corner:** support `= 5/√2+5/√2 = 5√2 = 7.071068`.
  At `dist=-20`: `g0 = 12.928932`, `t = 0.914214` ⇒ would **block**.
  At `dist=-15`: `g0 = 7.928932`, `t = 0.560627`.

So the clears test genuinely fails under the old formula, and the block test's
expected `0.707107` also differs from the old `0.560627`. Both new checks
discriminate. The `dist=-15` case also proves the wall is a live grid candidate,
so the `dist=-20` clear is a **clip-level** miss (support change), not a
broadphase dropout.

### 60° slide (`run_slide`, `physics_selftest.c:437–505`)

Face `n=(-√3/2, 0, 1/2)`, `dist=-43.30127`, `c=(0,0,5)`, `d=(100,0,0)`.

- Support: `sqrt((0.8660254·5)^2 + (0.5·5)^2) = sqrt(18.75+6.25) = 5`.
- `g0 = 0.5·5 + 43.30127 - 5 = 40.80127`; `|n·d| = 86.60254`;
  `t = 0.4711325`.
- Advance `= d·t·0.95 = 44.757588` (matches the expected constant, `1e-3` tol).
- Remainder: contour `=(0,-1)`, `dot(d,contour)=0` ⇒ `s=0`; slide
  `=(-0.8660254,0,0)`; second iteration moves away, free-move `0.99`:
  `44.757588 - 0.8660254·0.99 = 43.900222`. ✓
- Angled `d=(100,-80,0)`: same `t` (`n.y=0`); `s=(1-t)·80·0.9=38.078460`;
  slide `=(-0.8660254,-38.078460,0)`; advance `=(44.757588,-35.806070)`. ✓
- **Old AABB corner:** support `=0.8660254·5+0.5·5=6.830127`;
  `g0=38.971143`, `t=0.45`, origin `=41.892635` — a ~2.0-unit difference from
  the new expected value, far outside `1e-3`. The slide tests are sensitive to
  the change, not merely retuned to whatever the code emits.

### Suite integrity

- `69` `ok`, `0` `FAIL` (the change adds exactly four checks: two
  `Phys_BuildGrids` + the two diagonal cases; prior total was 65).
- No tolerance was relaxed (`nearf(...,1e-3)`, `1e-5`, `1e-6` unchanged).
- The 2-iteration corner test (axis-aligned walls, where old and new support are
  identical at `5`) is untouched. No test was deleted or weakened.

---

## 4. Broadphase residual — AABB is conservative; retail is AABB too

`phys_hull_box` / `Phys_CellBoxFromBlock` (`physics.c:478–525`) build the swept
AABB as the union of start and end hull boxes with half-extents `(r,r,h/2)`.

**Proof it never misses the ellipsoid.** The swept hull is
`H = { c + E + s·d : s∈[0,1] }`, `E = ellipsoid(r,r,h/2) ⊆ [-r,r]×[-r,r]×[-h/2,h/2]`.
On each axis the projection of `H` is
`[c_i - e_i + min(0,d_i), c_i + e_i + max(0,d_i)]`, which is exactly the union
of the start/end AABB intervals. Therefore `H ⊆` the computed swept AABB, so the
2-D face-grid candidate range is a superset of every face the hull can touch.

**Retail also uses an AABB.** `FUN_00460c40` @ `0x460c40`
(`tnp_decompiled.c:88309–88330`) builds an axis-aligned box:

```c
  fVar3 = (*(float *)(param_1 + 4) - *(float *)(param_1 + 0x34)) - 1.0;
  fVar5 = (*(float *)(param_1 + 8) - *(float *)(param_1 + 0x34)) - 1.0;
  fVar6 = *(float *)(param_1 + 0xc) - 1.0;
  fVar2 = (*(float *)(param_1 + 0x34) + *(float *)(param_1 + 4)) - -1.0;
  ...
```

i.e. `origin ± radius` on X/Y (plus a `+1.0` slop) and `z-1 .. z+h+1`, expanded
by `delta`. It is called before both the point-hull-ish sweep
(`tnp_decompiled.c:87546`) and the moved-hull sweep (`tnp_decompiled.c:88607`).
There is **no ellipsoid broadphase in retail**, so there is no
fidelity divergence to worry about.

The only difference is that retail's candidate set is inflated by `1.0` more
than the port's tight AABB. The port's set is still complete (proof above), so
the result is unchanged; it merely tests fewer candidates. **Classification:
performance (candidate count), not fidelity.** (The missing `+1.0` slop is
pre-existing and orthogonal to PD-P1.)

---

## 5. Build and test evidence

| Command | Result |
|---|---|
| `make -C src/engine/physics/tests check VPK=./TC/MAPS.VPK` | **PASS**, `69 ok / 0 FAIL` |
| `make -C src/engine` | **up to date** (`physics/physics.o` is newer than the edited `physics.c`; no warnings) |
| `make -C src/engine boundary` | `PAL boundary OK` |
| `make -C src/engine/physics/tests layout` | `physics.h record offsets hold for a 32-bit target` (recompiles `physics.c -m32 -Wall -Wextra` with no warnings) |

The `check` target requires `VPK=`; with `TC/MAPS.VPK` it exercises the real
`maps\company.vbm` path as well as the synthetic DP-P1 cases.

---

## 6. Scope

- `git diff --name-only -- src/engine/physics` → exactly
  `physics.c` and `tests/physics_selftest.c`. The PD-P1 change is correctly
  scoped; no `physics.h`, decomp, or vault file was touched by the draft.
- The working tree also contains an **unrelated** in-flight change:
  `M src/engine/menu/menu.h` and untracked `research/notes/analysis/menu-values.md`
  (menu/UI value handlers). These are not part of the PD-P1 subject and are
  attributed to concurrent work.

---

## Findings

### F1 — LOW (documentation): public trace API still describes an AABB clip

`src/engine/physics/physics.h:535–547` still says the tracer "sweep[s] the mover
AABB", that "the bounding box is the AABB stand-in for this slice (the
cylinder-hull clip is the next slice)", and describes the test as a
"swept-AABB vs convex-face clip". After this change the clip uses the retail
**ellipsoid** support (`physics.c:555–575`), so the header now contradicts the
implementation. Behaviour is correct; only the doc is stale.
*Reproduction:* `grep -n "swept AABB\|swept-AABB\|AABB stand-in" src/engine/physics/physics.h`
vs `sed -n '555,575p' src/engine/physics/physics.c`.
*Fix:* update the header wording to "ellipsoid support `sqrt((n.x·r)^2+(n.y·r)^2+(n.z·h/2)^2)`" (and optionally the file-top history line 7).

### F2 — INFO (scope): working tree is not limited to the two subject files

`git status` shows `M src/engine/menu/menu.h` and `?? research/notes/analysis/menu-values.md`
in addition to the physics change. These are unrelated concurrent menu work; the
PD-P1 delta itself is the two files. Recorded so the literal "only physics.c and
its test changed" is not mistaken for a clean tree.

### F3 — NIT (terminology): "cylinder support" is really ellipsoid support

The test helper/section names say "cylinder support" / "the cylinder clears"
(`physics_selftest.c:300,317,342`). The formula is the retail **ellipsoid**
support; its horizontal cross-section is circular, but its mixed/vertical
support differs from a true right-circular cylinder. `physics.c`'s own comment
correctly says "ellipsoid". Functionally irrelevant (retail is ellipsoid);
recommend "ellipsoid support" in the test comments to avoid future confusion.

No functional defects found. Core claim confirmed:
`phys_support` now matches `FUN_00465080`, both new diagonal tests discriminate
the old AABB corner, the broadphase remains a conservative AABB superset, and
the suite/build/boundary/layout gates all pass.
