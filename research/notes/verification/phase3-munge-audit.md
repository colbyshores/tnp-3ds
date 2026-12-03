# Phase 3 — Adversarial audit: `MungeTexture` lighting bake (`munge.c` / `munge.h`)

Reviewer model: `litellm/deepseek-v4.1-flash` (independent pass, adversarial; not the drafter).
Scope: **only** `src/engine/render/munge/munge.c` + `munge.h`. The 6 MB decompile, tests, other
notes, and other source were **not** read. Conclusions about the decoder (`Map_LightmapDecode`) and
about the exact decompiled `MungeTexture 0x4a05e0` therefore rest on the two in-scope files and the
authoritative formula supplied with the review request; where that is insufficient the verdict is
`U`, not a guessed `P`.

Verdict key: **P** = passes the stated claim, **R** = wrong (needs correction), **U** = genuinely
unverifiable from the allowed scope.

## Summary table

| # | Item | Verdict |
|---|------|---------|
| 1 | `row=(255-clamp(light))>>2` then `colormap[row*256+texel]` | **P** |
| 2 | `light = stored << 1` correct/necessary | **P (conditional)** — highest-risk assumption; cannot be confirmed from scope |
| 3 | surface `16*su x 16*sv` is a defensible mip0 dim | **P** (literal match) with a real **R**-class risk if `face->width` is texture width |
| 4 | texture sampled at the right rate | **P** for the per-surface-texel rate; **R** for the modulo-wrap when `outW != texW` |
| 5 | OOB / integer safety; `0x16900` cap | **R** — cap uses the wrong formula and is absent from `Munge_Bake` |

---

## 1. Does `munge.c` implement exactly `row=(255-clamp(light))>>2` then `colormap[row*256+texel]`?

**PASS.** `Munge_LightToRow` (munge.c:11-22) is exactly the row law:

```
15:    if (v < MUNGE_MINLIGHT) {
16:        v = MUNGE_MINLIGHT;
17:    }
18:    if (v > 0xff) {
19:        v = 0xff;
20:    }
21:    return (0xff - v) >> 2;
```

and the lookup (munge.c:85-86):

```
85:            out[rowBase + sx] =
86:                colormap[(size_t) row * MUNGE_COLORMAP_COLS + (size_t) mip0[(size_t) ty * texW + (size_t) tx]];
```

`MUNGE_COLORMAP_COLS == 256` (munge.h:66), so `row * 256` is the `rowOffset` in the authoritative
`... << 8`. Row range is `[0,63]` for `v` in `[0,255]` (`MUNGE_MINLIGHT=0`, munge.h:53), so
`row*256+texel` ≤ 63*256+255 = 16383 < 64*256. The shape of the law is correct.

Minor note, not a failure: the authoritative formula carries `& 0x3ffffff`; the port omits it. It is
benign **only because** `v` is clamped into `[0,255]` first, making `(0xff - v)` already 0..255.
If the real `0x3ffffff` mask exists because the decompiled `v` is a signed/packed int whose upper
bits are meaningful (not merely sign-extension), dropping it is a latent divergence. Flag for the
Ghidra owner, but the clamped port cannot produce a wrong row from it.

## 2. Is `light = stored << 1` correct/necessary, or double-scaling / off by the clamp?

**PASS, but conditional — and this is the single highest-risk assumption in the bake.**

The code (munge.c:78-79):

```
78:            light = (int) decoded[ly * su + lx] << 1;
79:            row = Munge_LightToRow(light);
```

The authoritative formula supplied with this review contains **no** `<<1`:
`v = (((0xff - v) & 0x3ffffff) >> 2) << 8`. So the note's `v` and the port's `light` are not
obviously the same quantity. The port resolves the discrepancy by asserting (`munge.h:15-21`) that
`Map_LightmapDecode` returns the stored **7-bit** value (`raw >> 1`), and that doubling restores the
8-bit light. This is internally consistent: without the doubling, a 7-bit `v ∈ [0,127]` yields
`(255-v)>>2 ∈ [32,63]` — the dark half only — which contradicts the authoritative "Row 0 =
brightest". With doubling, `stored=127 → light=254 → row 0` is reachable, so the requirement is met.
So, *given the 7-bit premise*, `<<1` is both necessary and correctly placed **before** the clamp/row
law; it is not a `>>2`-of-`<<8` confusion (the `<<8` is the `row*256` multiply in item 1).

**The failure mode to guard:** if `Map_LightmapDecode` in fact returns full 8-bit samples (the RLE
run-flag being a property of a count/control byte, not of the sample byte itself), then `decoded`
already holds 0..255 and this `<<1` makes every surface **2× too bright**, saturating `light` to 255
and collapsing rows toward 0. Nothing in the two in-scope files refutes that; the header's evidence
("COMPANY.VBM raw source spans 88..255, stored 44..127", munge.h:19-21) is a single asset and is the
entire basis for the 7-bit claim. This cannot be confirmed without reading the decoder — out of
scope — so the *assumption* is `U`; the *code given the assumption* is `P`.

Side effect worth recording: doubling a 7-bit value quantizes light to the even numbers 0..254 and
makes every odd raw level unrepresentable. Both 254 and 255 map to row 0, so there is no visible
band at the top, but the engine loses one bit of lighting resolution versus a full-8-bit store.

## 3. Is `16*su x 16*sv` a defensible mip0 surface?

**PASS on the literal wording, with an R-class risk.** `Munge_SurfaceDims` (munge.c:32-33) computes
`w = su * MUNGE_SURFACE_SCALE`, `h = sv * MUNGE_SURFACE_SCALE` with `MUNGE_SURFACE_SCALE = 16`
(munge.h:57) — i.e. `16*su x 16*sv`. The note as quoted is
`(0x10>>mip)*face->width`; at mip0 `0x10>>0 = 16`, so `16 * face->width`. **If `face->width` is the
lightmap sample width (`su`, munge.h:88), the port matches the note exactly.**

The open risk is precisely the ambiguity posed: if `face->width` in the note is the *texture* width
(`texW`) rather than the lightmap width, the surface should be `16*texW` and the port is 16× too
small. The header treats the 16× upscale as "the face's texture-space extent (one lightmap sample per
16×16 texture texels)" (munge.h:24-27), which is the correct Quake-style relationship only when the
texture is ~16× the lightmap. The code neither validates nor asserts `outW == texW` (see item 4),
so this identity is assumed, not checked.

## 4. Is the texture sampled into the surface at the right rate?

**PASS for lighting rate; R for the wrap when surface and texture disagree.**

- Lightmap rate: `lx = sx/16`, `ly = sy/16` (munge.c:61,68) → one lightmap sample shades each 16×16
  block. Correct against the claim (one sample per 16×16 texture texels).
- Texture rate: `tx = sx % texW`, `ty = sy % texH` (munge.c:82-83) and the texel is read 1:1 per
  surface texel (munge.c:86). That is the right rate **iff** the surface is exactly the texture mip
  extent, i.e. `outW == texW` and `outH == texH`.

The `% texW` / `% texH` wrap is the problem when that identity is not exact:
- if `16*su > texW` (e.g. lightmap is `texW/16 + 1` samples, the Quake `+1` edge sample), the surface
  is slightly wider than the texture and the bake **tiles/repeats** the last columns/rows of mip0
  instead of clamping or scaling. That is a visible texture-space error, not a faithful wrap.
- if `16*su < texW`, the surface shows only the top-left sub-rectangle of mip0 — a **crop**, not a
  downscale.

The header itself concedes the alignment is an unpinned approximation (munge.h:32-35), so this is a
disclosed limitation rather than a hidden bug, but it is still incorrect when the dims are not equal
and should be rejected/asserted rather than silently tiled.

## 5. Out-of-bounds / integer issues; is the `0x16900` cap applied?

**R — the cap is applied with the wrong formula and is not enforced in the bake path.**

The retail check per the port's own header is `w*(w+h) > 0x16900` (munge.h:59-61), but
`Munge_SurfaceDims` (munge.c:37) implements a flat **area** cap:

```
37:    if ((unsigned long) (w * h) > (unsigned long) MUNGE_MAX_SURFACE_TEXELS) {
```

`w*h` is not `w*(w+h)`. Consequences:
- For square-ish faces (`w≈h`) the port admits up to ~√2× the linear dimension the retail check
  allows (it permits `w² ≤ 0x16900` instead of `2w² ≤ 0x16900`), i.e. it can allocate a surface the
  original would have rejected as "Invalid texture size".
- For elongated faces (`w >> h`) it is stricter than retail (`w*h` ≪ `w*(w+h)`), rejecting faces the
  original accepted.
Either way it is **not** the authoritative 0x16900 predicate. The header text and the code disagree.

Second gap: `Munge_Bake` (munge.c:45-90) **never calls** `Munge_SurfaceDims` and never re-checks the
cap. It only rejects nulls and non-positive dims (munge.c:53-58). A direct caller passing large
`outW/outH` bypasses the 0x16900 budget entirely. The cap exists only on the helper path.

Bounds inside the loop are otherwise sound **because of the clamps**, not because of dimension
validation:
- `decoded[ly*su + lx]`: `ly` clamped to `sv-1` (munge.c:64-66), `lx` clamped to `su-1`
  (munge.c:74-76) → in bounds even if the caller passes `outW/outH` bigger than `16*su/16*sv` (which
  silently distorts lighting rather than faulting). `ly*su+lx` as `int` is fine for real lightmap
  sizes.
- `mip0[(size_t)ty*texW + (size_t)tx]`: `tx<texW`, `ty<texH`, and the cast to `size_t` happens
  **before** the multiply — correct, no `int` overflow on the index.
- `colormap[row*256 + texel]`: `row∈[0,63]`, `texel∈[0,255]` → max 16383, in bounds for 64×256.
- `out[rowBase + sx]` with `rowBase = sy*outW` (munge.c:62): **not** size-checked (no buffer-size
  parameter exists; the header's claim at munge.h:96 that it returns 0 when `out` is "smaller than
  outW*outH" is **unimplementable and not implemented**). `sy*outW` is `int`; for a caller-supplied
  oversized `outH*outW` this can overflow before indexing.

Integer/UB notes:
- `(unsigned long)(w * h)` multiplies signed `long` **before** the cast. If `w*h` overflows, that is
  signed-overflow UB before the range check can catch it. With `long` 64-bit and real lightmaps this
  is remote; on LP64 it needs `su,sv ~ 2^31`, but on LLP64 (`long` 32-bit) plausible oversized inputs
  can wrap and defeat the cap — exactly the inputs the cap exists to reject.
- `su*16`/`sv*16` are computed as `long` (`(long)su * 16`), so no overflow on 64-bit `long` for
  `su`/`sv` up to `INT_MAX`; on 32-bit `long` the product itself can overflow first.

---

## Numbered corrections (priority order)

1. **`Munge_SurfaceDims` cap formula (R, munge.c:37).** Replace the flat `w*h` test with the
   authoritative `w*(w+h) > 0x16900` (matching munge.h:59-61), computing it in `unsigned long`/
   `uint64_t` with an overflow-safe form (e.g. check `w > MUNGE_MAX_SURFACE_TEXELS / (w+h)` before
   multiplying) so the cap cannot be overflowed.
2. **Enforce the cap on the bake path (R).** Have `Munge_Bake` either recompute expected dims via
   `Munge_SurfaceDims(su,sv,…)` and require `outW/outH` to equal them, or apply the same
   `w*(w+h)`/bounds check to `outW*outH` before looping. Reject mismatched `outW/outH` instead of
   silently clamping `lx/ly` (munge.c:64-76).
3. **Pin the `<<1` contract (P→verify, munge.c:78).** Add an explicit decoder-contract assertion or a
   unit test that (a) `Map_LightmapDecode` output max ≤ 127 and (b) doubling reproduces the known
   raw range on more than one asset. If the decoder ever returns 8-bit, remove the shift; otherwise
   the bake is 2× too bright. Document that this path quantizes light to even values.
4. **Pin `outW == texW` / `outH == texH` (R for wrap, munge.c:82-83).** If the geometry guarantees
   the surface equals the texture mip extent, assert it and drop the `% texW/% texH` wraps (or make
   them clamp). If it does not, decide crop-vs-scale deliberately rather than tiling the texture.
5. **Resolve the `face->width` ambiguity (item 3).** Record in the header which quantity
   `face->width` denotes. If it is the texture width, `16*su` is 16× too small and the dim formula
   must change; if it is the lightmap width, state that explicitly so this cannot regress.
6. **Fix the header's unimplementable promise (munge.c doc, munge.h:96).** `Munge_Bake` has no buffer
   size, so it cannot detect "out smaller than outW*outH". Either add a capacity parameter or delete
   the claim.
7. **Document the omitted `& 0x3ffffff` (item 1).** Confirm with the Ghidra owner that the mask is
   redundant sign-extension masking; if it can carry data bits, restore equivalent masking.

## Bottom line

The row law and the `row*256+texel` indexing are faithful (item 1). The `<<1` is correctly placed and
necessary **under the header's 7-bit premise**, but that premise — and therefore whether lighting is
2× too bright — is the one thing this scope cannot prove and must be evidenced at the decoder. The
real defects are mechanical: the `0x16900` cap uses `w*h` instead of `w*(w+h)` and is skipped entirely
by `Munge_Bake` (item 5), and the texture wrap silently tiles on any surface/texture dimension
mismatch (item 4).

---
Appended audit trail: pass completed 2026-12-03T19:26Z by `litellm/deepseek-v4.1-flash`. Independent
adversarial review; file written before this summary line was added. Scope held to `munge.c` and
`munge.h` only. No decompile, tests, or other notes consulted. No Vault writes, no git.
