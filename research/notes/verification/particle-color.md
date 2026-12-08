# Verification — particle colour + software sprite box (`particle_color.{c,h}`)

- **Subject:** untracked `src/engine/render/particle_color.{c,h}` and its test
  `src/engine/render/tests/render_color_selftest.c` — the deterministic particle
  colour index, the two-level palette→RGB lookup, and the software sprite box
  (`FUN_0048d230` geometry + `FUN_0048d670` opaque span fill).
- **Verifier:** `litellm/deepseek-v4.1-flash` (`variant: high`) — adversarial
  pass. Different model from the drafter; independence, not superiority.
- **Date:** 2026-12-08
- **Retail oracle (read-only):** `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`
  (read with `sed`/`grep`; decomp line numbers verified against the addresses,
  which are stable across snapshot offsets). No Ghidra, no workspace mutation.
- **Scope:** only the two particle files + their selftest. The uncommitted HUD
  lane is a separate subject (`hud-glyphs.md`).
- **Verdict:** **PASS WITH ONE FINDING.** Colour classification, palette lookup,
  and the full box geometry reproduce the decomp; the box fill's z comparison is
  documented **backwards** relative to `FUN_0048d670`/`FUN_0048d6c0` (F1). No
  other file was written.

---

## What was verified

| Claim (particle_color.h) | Result | Evidence (decomp) |
|---|---|---|
| Deterministic effect set = 25 ids | PASS | `FUN_0048cfc0` @0x48cfc0 4-way select; the 25-constant `DAT_004a…` group |
| RNG effects = 24: 9 RNG4 + 15 full-RNG, + conditional `0x27` | PASS | same function: `(rand&0xff)>>4` arm (9) vs `rand` arm (15); `0x27` handled separately |
| RNG index = noise table `DAT_0051a9c0` (`>>4` or full, `+sprite*0x10`) | PASS | `(&DAT_0051a9c0)[((rand&0xff)>>4)+sprite*0x10]` / `[…][rand+sprite*0x10]` |
| Two-level palette lookup (remap → rgb), inactive → r=g=b=0 | PASS | `FUN_00482920` @0x482920: `remap[idx]` then `rgb[…]`, guarded by the active flag |
| Build path `Ren_ParticleColorIndex` is caller-seamed (no RNG/palette invented) | PASS | code returns kind and leaves index to caller; header discloses it |
| Depth gate strict `w > 20` | PASS | `FUN_0048d230` @0x48d230: `if (local_10 <= 20.0) return;` (119620) |
| `sx = rx·invw·fx + (centreX−0.5)`, `sy = (centreY−0.5) − ry·invw·fy` | PASS | 119624–119625 (`DAT_006b61e4`, `DAT_006b61e0`); port `centreX−0.5f` (`particle_color.c:158`) |
| basis `(rx,ry,w) = (right,up,forward)·(pos−eye)` | PASS | `FUN_0043e820`/`FUN_00485610` fold; matches `Ren_View` field use |
| half = base/w; base class = 1.5·W / W / 0.25·W by effect byte | PASS | 119632–119649; groups match header 76–80 exactly |
| halfX clamp keys on stride `DAT_006bc608`; halfY on `DAT_006bc600` | PASS | 119652–119661; min-first/override structure matches `particle_color.c:174–186` |
| degenerate nudge (`+= 1`) and reject predicate | PASS | 119666–119673; port `:192–200` |
| clamp `top<0→0`, `renderH≤bottom→renderH−1`, draw iff `top<bottom` | PASS | 119674–119680; port `:207–211` |
| Edge truncation = `(int)` under the 24-bit/chop bracket | PASS | `FUN_0043e510` @0x43e510 = `ROUND(frndint)`; bracket `0x0C7F`→`0x037F` documented (PHASE3-TRACKER:83, bracket `0x486a85`→`0x486aaf`). Chop makes `ROUND`=truncate, so the C `(int)` cast is justified. 24-bit mantissa deviation disclosed. |
| Span fill half-open `[x0,x1)`, rows `[top,bottom)` | PASS | `FUN_0048d670`: `iVar2=param_2-param_1`, loop `while(0<iVar2)` → `[x0,x1)` |
| Blend class → `REN_PARTICLE_FILL_SEAM_BLEND`, writes nothing | PASS | `FUN_0048d6c0` @0x48d6c0 is the transtbl drawer (out of lane); port declines it honestly |

I also examined the three-band span loop at 119693–119709 (top / body / bottom
bands with per-band `x0..x1` recomputed from the same floats, band 2's args
emitted reversed by the decompiler). The bands resolve to the same integer
extents, so the port's single `[left,right)×[top,bottom)` rectangle is an
acceptable reading — **not** raised as a finding.

## Tests / build (all run, all green)

- `make -C src/engine/render/tests colorcheck` → **176 checks, 0 failures**.
- `make -C src/engine/render/tests check` → **105 + 2333 + 176 = 2614**, 0 failures.
- `make -C src/engine boundary` → `PAL boundary OK`.
- `timeout 90 make -C src/engine run` → headless engine, 3 frames, exit 0.

The box tests discriminate the boundary cases they claim: `test_box_depth_gate`
uses `w = 20.0f` (strict-`>` cull) plus `20.5f`; `test_box_half_clamp` hits both
min and max clamps; `test_box_reject` covers the four reject edges.

## Finding

### F1 — span z test is documented in the opposite direction from retail (LOW)
`particle_color.h:86–88` states `FUN_0048d670` fills “where `z < zbuf`. This is
exactly the `Ren_DrawSolidSpan` shape”, and `span.h:24–25` repeats the claim
citing `FUN_0048d670`/`FUN_0048d6c0` as the pin. The retail comparison is the
**reverse**: `FUN_0048d670` writes `if (*puVar4 < param_4)` (decomp 119737) and
`FUN_0048d6c0` `if (*puVar3 < (ushort)param_4)` (119769) — i.e. it writes when
`zbuf < z` and stores `z`, keeping the **largest** z (reverse-Z / larger = nearer).
The port's `z_pass` (`span.c`) writes when `ds->z < ds->zbuf[…]` (forward-Z,
smaller = nearer).

- Impact: none today — `Ren_ParticleSoftwareBox`/`Ren_ParticleFillBox` have **no
  production caller** (selftest only) and the header correctly makes `ds.z` a
  caller seam (“the fill never derives a z”). But the pinned *direction* is
  stated backwards in two headers; a caller that feeds the retail z straight into
  `ds.z` would invert depth ordering (keep the far particle). Fix: change the
  prose to `zbuf < z` (reverse-Z) in `particle_color.h:86–88` and `span.h:24–25`,
  or explicitly document that `ds.z` must be the forward-Z (depth-`w`) equivalent
  of retail's reverse-Z value.
- Severity: LOW (inert; documentation/pin direction, not code output). No other
  discrepancies found — the geometry, clamps, class split, palette and colour
  classification all reproduce the decomp.
