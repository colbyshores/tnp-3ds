# Phase 3 — Sprite Orientation Audit (adversarial)

**Reviewer model:** `litellm/deepseek-v4.1-flash` (as declared by the dispatching header).
**Scope:** orientation only — `src/engine/render/sprite/sprite.c` and `sprite.h`.
**Evidence basis:** those two files only, plus a from-scratch numeric reimplementation of the
five cases in `/tmp/kilo/spr_check.py` (no decompile, no tests, no other notes read).
**Method:** for each case, reproduce the code's arithmetic, then check unit length, pairwise
orthogonality, and handedness (`right × up` vs `normal`) over 200,000 random angle triples and
targeted degenerate inputs. Analytic checks were also done by hand and agree with the numeric run.

Verdict key: **U** = claim upheld; **P** = partially upheld (formula present, edge/degenerate defect);
**R** = claim refuted.

---

## Summary of verdicts

| Case | Claim | Verdict |
|---|---|---|
| 0 FULL | 3-angle entity Euler, no camera term | **U** |
| 1 VERTICAL | alt 3-angle entity Euler | **U** |
| 2 FLOOR | XY plane, normal +Z, spin by a3 | **U** |
| 3 VECTOR | (+0.25 z) then normalise about supplied normal | **P** |
| 4 CAMERA | up=+Z, normal horizontal toward eye | **P** |
| *provenance* | "transcribed from the decomp" (cases 0-3) | **R** |

The blanket header claim "All three are unit and mutually orthogonal for every case (verified)"
(`sprite.h:215`) is **false** for two inputs (VECTOR zero-normal and CAMERA eye==pos). It is true
for FULL/VERTICAL/FLOOR for all angles.

Numeric orthonormality (200k random `a3,a4,a5`): worst `|up·right| = 3.2e-16`,
worst `|cross-dot| = 2.6e-16`, worst `|len-1| = 3.3e-16`. FULL/VERTICAL/FLOOR are genuinely
orthonormal for arbitrary angles, including pitch/roll extremes.

---

## Case 0 — FULL (`SPRITE_TYPE_FULL`)

Implementation: `sprite.c:720-729`.

```c
case SPRITE_TYPE_FULL: { /* case 0: full 3-angle rotation of the entity */
    float f14 = cosf(a5), f15 = sinf(a4), f10 = sinf(a5), f11 = cosf(a4);
    float f12 = sinf(a3 - PI2), f13 = cosf(a3 - PI2);
    ...
    *up    = Ren_V3(f2 * f4 - f5, f1 * f3, f2 * (f10 * f1) + (f14 * f6));
    *right = Ren_V3(f14 * f3, -f2, f10 * f3);
    *nrm   = Ren_V3(-(-f12 * (f14 * f6)) - (f10 * f1), -(f6 * f3),
                    f4 - f2 * f5);
```

- **3-angle, no camera term: upheld.** Only `a3,a4,a5` are read; `eye`/`pos` are never
  referenced in this case. (They are only read in CAMERA, `sprite.c:759`.)
- **Orthonormality: upheld.** Unit length and all three pairwise dots vanish analytically and
  numerically for arbitrary angles.
- **Euler order: self-consistent.** The frame is a valid orthonormal frame using the `a3-π/2`
  offset on the low angle only. Nothing in the code is internally contradictory.
- **Observation (verify, not a hard failure):** handedness is `det[up;right;nrm] = -1`, i.e. the
  frame is a reflection, not a proper rotation. That is *consistent* with FLOOR and CAMERA
  (all `-1`), so it is likely the engine's row/axis convention. Note separately that at
  `a3=a4=a5=0` this case yields `up=(1,0,0)`, `right=(0,-1,0)`, `nrm=(0,0,1)` — identical to
  FLOOR at `a3=0`, i.e. the "up" axis lies in world XY, not world +Z. Given CAMERA defines world
  up as +Z, this base orientation deserves an explicit decomp citation (it is not derivable from
  the code alone).

**Verdict: U.**

---

## Case 1 — VERTICAL (`SPRITE_TYPE_VERTICAL`)

Implementation: `sprite.c:731-741`.

```c
case SPRITE_TYPE_VERTICAL: { /* case 1: 3-angle rotation, alt convention */
    float f14 = cosf(a5), f15 = sinf(a5), f10 = sinf(a4);
    float f11 = sinf(a3 - PI2), f12 = cosf(a3 - PI2), f13 = cosf(a4);
    ...
    *up    = Ren_V3(-(f6 * f4) - f12 * (f15 * f2), f5 * f3,
                    f3 * (f14 * f2) - f1 * f4);
```

- **Alt-convention 3-angle Euler: upheld.** Uses all three angles, and swaps the `sin/cos(a5)`
  roles relative to FULL (`f14=cos a5, f15=sin a5` vs FULL's `f15=sin a4, f10=sin a5`), which is
  the stated "alt convention".
- **Entity-only: upheld.** No `eye`/`pos` reference.
- **Orthonormality: upheld** for all inputs (numeric worst error 3e-16).
- **Observation:** at zero angles this yields `up=(-1,0,0)`, `right=(0,1,0)` — both axes negated
  relative to FULL's zero-angle frame (a 180° in-plane rotation). That is a legal consequence of
  a different convention, not an orthonormality fault, but it means FULL and VERTICAL at equal
  zero angles render the sprite upside-down relative to each other. Confirm this is intended.

**Verdict: U.**

---

## Case 2 — FLOOR (`SPRITE_TYPE_FLOOR`)

Implementation: `sprite.c:742-748`.

```c
case SPRITE_TYPE_FLOOR: { /* case 2: flat in world XY, normal +Z, spun by a3 */
    float s = sinf(a3 - PI2), c = cosf(a3 - PI2);
    *up    = Ren_V3(-s, c, 0.0f);
    *right = Ren_V3(c, s, 0.0f);
    *nrm   = Ren_V3(0.0f, 0.0f, 1.0f);
```

- Flat in world XY (`up.z = right.z = 0`), normal exactly `+Z`, in-plane spin by `a3` (through the
  `-π/2` offset). Exactly the stated formula.
- `|up|=|right|=1`, `up·right = -sc + cs = 0`, both perpendicular to the normal. Orthonormal
  for every `a3`. No degeneracy, no division.
- Matches legacy `spr_billboard_axes` FLOOR axes at `a3=0` (`sprite.c:556-557`).

**Verdict: U.**

---

## Case 3 — VECTOR (`SPRITE_TYPE_VECTOR`)

Implementation: `sprite.c:749-756`, helper `sprite.c:576-580`.

```c
case SPRITE_TYPE_VECTOR: { /* case 3: orthonormalise about a supplied normal */
    Ren_Vec3 C = spr_vnorm(Ren_V3(normal.x, normal.y, normal.z + 0.25f));
    Ren_Vec3 A = Ren_V3(-sinf(a3 - PI2), cosf(a3 - PI2), 0.0f);
    Ren_Vec3 B = spr_vnorm(Ren_V3Cross(C, A));
    A = spr_vnorm(Ren_V3Cross(B, C));
    *up = A; *right = B; *nrm = C;
```

```c
static Ren_Vec3 spr_vnorm(Ren_Vec3 a)
{
    float l = sqrtf(Ren_V3Dot(a, a));
    return (l > 0.0f) ? Ren_V3Scale(a, 1.0f / l) : a;
}
```

- **`+0.25` on `normal.z` then normalise: upheld.** Present exactly at `sprite.c:750`.
- **Supplied-normal zero guard: FAILED.** `spr_vnorm` returns the *input* when its length is zero
  (`sprite.c:579`). It does not substitute a fallback axis. Therefore
  `normal = (0, 0, -0.25)` (the exact value that the `+0.25` bias cancels) gives
  `C = (0,0,0)`, then `B = normalize(C×A) = 0`, then `A = normalize(B×C) = 0`. The whole basis
  collapses to the zero vector. Numerically confirmed:
  `VECTOR a3=0 n=(0,0,-0.25)` → `|up|=|right|=|nrm|=0`, `det=0`.
  This is a plausible caller input (an unnormalised down direction), and `sprite.h:232` describes
  `normal` as "the supplied direction", i.e. no unit-length precondition.
- **Near-parallel degeneracy:** when `C×A ≈ 0` (biased normal horizontal and `A` parallel to it),
  `B` is built from a vector of magnitude ~1e-8; it is still normalised to unit, so the frame is
  orthonormal but the in-plane roll is determined by rounding noise, not by `a3`. Not NaN, but the
  result is arbitrary.
- **Handedness is inverted relative to every other case.** Numeric check:
  - FULL/VERTICAL/FLOOR/CAMERA: `right × up == +normal`;
  - VECTOR (all normals tested): `right × up == −normal`.
  Concretely, at `a3=0`, `normal=(0,0,1)`: VECTOR gives `right=(0,1,0)` while FULL gives
  `right=(0,-1,0)` with the same `up=(1,0,0)` — a horizontal mirror. Since `spr_render_axes`
  maps texture `u` onto `right` (`sprite.c:608-614`), a VECTOR sprite renders mirrored relative to
  FULL/FLOOR/CAMERA with the same effective normal. This is the one case whose winding is
  inconsistent with the rest.
- `Sprite_OrientationBasis` does not validate `normal` finiteness (`sprite.c:779-790`), so a NaN
  normal yields a NaN basis while the function returns 1 (contrary to its "0 otherwise" contract at
  `sprite.h:238`).

**Verdict: P.**

---

## Case 4 — CAMERA (`SPRITE_TYPE_CAMERA`)

Implementation: `sprite.c:757-775`.

```c
case SPRITE_TYPE_CAMERA:
default: { /* case 4: cylindrical — up = world +Z, normal = horizontal to eye */
    Ren_Vec3 d = Ren_V3(eye.x - pos.x, eye.y - pos.y, 0.0f);
    float len = sqrtf(Ren_V3Dot(d, d));
    *up = Ren_V3(0.0f, 0.0f, 1.0f);
    ...
    if (len > 0.0f) {
        d = Ren_V3Scale(d, 1.0f / len);
        *nrm   = d;
        *right = Ren_V3(-d.y, d.x, 0.0f);
    } else {
        *nrm   = Ren_V3(0.0f, 0.0f, 0.0f);
        *right = Ren_V3(1.0f, 0.0f, 0.0f);
    }
```

- **`up = +Z`, `normal = horizontal toward eye`: upheld for `len > 0`.** `d = eye − pos` and `z`
  is zeroed, so `nrm` points from the sprite toward the viewer — correct sign for a billboard.
  `right = (−d.y, d.x, 0)` is the +90° z-rotation of `d`; `right·nrm = 0`, `|right|=1`,
  `right × up = +nrm`. Orthonormal.
- **Eye directly above / eye==pos: degenerate, not "safe" in the claimed sense.** With the
  horizontal component zero (`eye.x==pos.x && eye.y==pos.y`, including straight above), `len==0`
  takes the else branch and sets `*nrm = (0,0,0)`. The basis is rank-2, not orthonormal, and the
  normal is meaningless. Numerically confirmed: `CAMERA eye==pos` and `eye above pos` →
  `|nrm| = 0`. It is finite (no NaN) and the quad still draws (normal is unused by
  `spr_render_axes`), but the `sprite.h:215` claim of unit orthogonality is violated, and the
  facing is arbitrarily pinned to `right=+X` regardless of camera azimuth.
- **Divergence from the decomp:** the comment at `sprite.c:762-765` states the decomp skips
  normalisation for horizontal distance `< 5` and leaves the width row stale; this port normalises
  for any nonzero distance. That is a deliberate, disclosed behaviour change — but it means case 4
  is *not* a faithful transcription either, despite `sprite.h:30` calling it "the fully specified
  case".

**Verdict: P.**

---

## Provenance: "pinned transcription" is partly a guess

The code presents cases 0-3 as transcriptions:

- `sprite.c:703` — "SetupRenderSprite 0x4909f0 orientation, transcribed per case …"
- `sprite.h:80-83` — "The orientation math is now transcribed from the decomp …"

But the same header says the opposite:

- `sprite.h:26-30` — "the per-spritetype orientation math (cases 0-3) … are port decisions.
  Camera-facing (spritetype 4) is the fully specified case."

These cannot both be true. Per the project's own header, FULL/VERTICAL/FLOOR/VECTOR are **port
decisions** (guesses), not pinned transcriptions. This is the substantive provenance defect: the
per-case comments ("case 0: full 3-angle rotation", "case 1: … alt convention", "cited to its
SetupRenderSprite case label" at `sprite.c:709`) assert decomp fidelity that the header disclaims.
The `+0.25` bias is genuinely present, but whether the surrounding 3×3 is copied or invented is
contradicted within the two files.

Additionally, `sprite.h:215` ("unit and mutually orthogonal for every case (verified)") is refuted
by VECTOR `(0,0,-0.25)` and CAMERA `eye==pos` (both zero normal), so the "(verified)" provenance is
false as written.

---

## Legacy `Sprite_DrawQuad` fallbacks vs `Sprite_DrawQuadOriented`

`spr_billboard_axes` (`sprite.c:526-574`) is the legacy path. It does **not** call the decomp basis:

- FULL/VECTOR/CAMERA all hit the `default` arm and use `v->right`/`v->up` — a view-aligned
  billboard (`sprite.c:559-571`). FULL and VECTOR therefore silently render camera-facing, which is
  disclosed (`sprite.h:245-251`).
- VERTICAL uses a cylindrical upright (`up=+Z`, horizontal-perp-of-`forward`),
  `sprite.c:537-551` — **not** the decomp VERTICAL entity rotation. This is noted at
  `sprite.c:567-568`, so it is disclosed, but it shares the same `SPRITE_TYPE_VERTICAL` enum value
  and a nearly identical signature, so callers can easily pick the wrong function.
- **CAMERA is the real silent mismatch.** Legacy CAMERA falls into the `default` arm and uses
  `v->right`/`v->up` (screen-aligned, pitches and rolls with the camera). Oriented CAMERA uses
  `up=+Z` / horizontal normal (cylindrical, does **not** pitch). Yet `sprite.h:248-250` says the
  oriented variant differs for "FULL/VERTICAL/FLOOR/VECTOR … rather than the camera-facing/
  axis-aligned fallback" — it explicitly excludes CAMERA, implying CAMERA is unchanged. It is not:
  legacy CAMERA and oriented CAMERA produce different axes whenever the view is pitched or rolled.
  This is an undocumented, caller-visible behaviour split under the same enum value.
- Legacy FLOOR (`sprite.c:552-558`) equals oriented FLOOR at `a3=0`; consistent.
- Note also that legacy VERTICAL is essentially the same construction as oriented CAMERA
  (up=+Z, right = horizontal perpendicular of `forward`), so the old and new APIs effectively
  swap the meaning of VERTICAL and CAMERA.

---

## Numbered corrections

1. **VECTOR zero-normal:** in `spr_decomp_basis` case 3 (`sprite.c:750-753`), detect a near-zero
   `|normal + (0,0,0.25)|` (and a near-zero `C×A`) and substitute a documented fallback axis
   (e.g. `C=(0,0,1)`, `B` from a fixed non-parallel reference) or return failure. Do not let
   `spr_vnorm` return a zero vector into the cross products.
2. **`spr_vnorm` contract:** make `spr_vnorm` (`sprite.c:576-580`) return a fallback axis or signal
   failure on `l==0`, instead of returning the zero input. As written, every caller can silently
   propagate a zero frame.
3. **VECTOR handedness:** reconcile `right = C×A`, `up = B×C` so that `right × up == +normal`
   like the other four cases (swap the cross order: `B = normalize(A×C)`), or document that
   VECTOR intentionally mirrors. Currently VECTOR is the sole case with `right×up = −normal`
   (verified numerically for all normals), which mirrors the sprite.
4. **CAMERA eye==pos:** replace `*nrm=(0,0,0)` (`sprite.c:771`) with a valid fallback normal
   (e.g. `−v->forward` horizontalised, or reject), so the basis stays orthonormal. At minimum,
   stop claiming unit orthogonality for this case.
5. **Header orthonormality claim:** correct `sprite.h:215` — it is not "for every case"; VECTOR
   zero-normal and CAMERA eye==pos violate it.
6. **Provenance contradiction:** reconcile `sprite.h:26-30` ("cases 0-3 are port decisions") with
   `sprite.h:80-83` and `sprite.c:702-711` ("transcribed from the decomp"). Either cite the exact
   decomp instructions for cases 0-3, or label them as port decisions; do not describe them as
   pinned.
7. **Camera fidelity note:** `sprite.c:762-765` admits the `<5`-unit normalise skip was changed.
   If case 4 is called "the fully specified case" (`sprite.h:30`), either match the decomp or
   reclassify it as a port decision in the PINNED/PORT table.
8. **CAMERA legacy/oriented split:** update `sprite.h:248-250` to state that CAMERA also changes
   (legacy = view-aligned `v->right/v->up`; oriented = cylindrical about `+Z`), or unify the two
   so the same enum value means the same thing in both functions.
9. **Argument validation:** `Sprite_OrientationBasis` (`sprite.c:779-790`) returns 1 without
   checking finiteness of `angles`/`normal`. Add `spr_finite` checks (or document that NaN input
   yields an undefined basis) so the "0 otherwise" contract at `sprite.h:238` is honest.
10. **FULL base orientation:** confirm against the decomp that FULL/VERTICAL/FLOOR at zero angles
    producing a horizontal `up` (world ±X, not world +Z) is intended. If not, there is a missing
    base rotation common to cases 0-3; the code alone cannot distinguish an intended convention
    from a transcription error.

---

*Prepared read-only. One file created. No git, no vault writes.*
