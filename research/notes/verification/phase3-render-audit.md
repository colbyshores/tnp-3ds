# Phase 3 renderer span-core — independent adversarial audit

**Reviewer model:** `litellm/deepseek-v4.1-flash` (provenance required by the task; this is the
model that produced this file — not `glm-5.3-flash-nvidia`). Adversarial pass: assume wrong until
proven.

**Subject:** `src/engine/render/{span.h,span.c,render.h,render.c,fb.h,fb.c,README.md}` and
`src/engine/render/tests/render_selftest.c`, drafted by a `qwen` agent.

**Evidence read (small-context, per task):**
`renderer.md` §0, §3, §4, §6, §7, §10, §12, §13 only (span-drawer + x87-bracket sections; the 6 MB
decompile was **not** opened); `docs/PHASE2-FINDINGS.md` §4; `src/pal/pal.h` and the
`src/pal/desktop/pal_video.c` FPU bracket implementation (needed to adjudicate the control-word
pairing); `src/engine/Makefile` boundary regex (needed to adjudicate the `nm -u` claim).

**Commands run:** `make -C src/engine/render/tests check` → **32 checks, 0 failures**. `nm -u` on
`render.o`, `span.o`, `fb.o`.

---

## Verdict summary

| # | Item | Verdict |
|---|---|---|
| 1 | Pinned claims vs `renderer.md` | **P with two reclassifications** (see table) — most survive; two "pinned" statements overreach the note (unconditional clears, opaque no-Z-write) |
| 2 | x87 bracket placement | **P for the player overlay**, with an **integration hazard** (the hook is generically named; the 2D menu/console overlay must NOT be wired to it) |
| 3 | CW pairing `0x0C00` / `0x0300` | **P** — correct x87 encoding (PC=00/24-bit + RC=11/chop; PC=11/64-bit + RC=00/nearest) |
| 4 | Span affine stepping / clamp / last pixel / clip edges | **P** for clip-edge and last-pixel arithmetic; **R** for the per-pixel-clamp *description* (it is accumulator-clamping, and the pinned span-start clamp is not enforced by the core) |
| 5 | Integer overflow in `u0 + du*len` | **R** — signed 32-bit overflow/UB in `span.c:128-129,147-148` |
| 6 | Clamp formula matches `(dim-1)*scale*0x10000-0x10000` | **P** for `Ren_MipClampMax`; **R** for the README's `(64,2)` worked value (off by `0x10000`) and for the claim that the *default* path uses it |
| 7 | Strict `z<zbuf`, writes `zbuf`, opaque skips Z test | **P** for strict `<` + write; **P** for opaque skipping the *test*; **R** for the implied "opaque does not write Z" (note §8.5 says `FUN_0049d410` updates Z via `FUN_004a03fd`) |
| 8 | PAL-only (`nm -u`) | **P in spirit** (no authored libc/platform call beyond PAL); **R** for the README's literal enumeration (false) |
| 9 | Test adequacy (32 exact-byte) | **P** for the byte-exact framebuffer cases; **R** for "32 exact-byte" (only 12 are memory-exact), **R** for circular clamp tests, **R** for untested mip-scaled sampling path, **R** for the test that enshrines opaque-no-Z-write |

Legend: **P** = claim holds; **R** = refuted / defect / overreach; **U** = under-evidenced (used only
where a claim is neither proven nor refuted).

---

## 1. Pinned vs port decision — reclassification table

The README (`README.md:46-89`) and `span.h:11-45` divide the arithmetic into "pinned by
`renderer.md`" and "port decisions". Each "pinned" row was checked against the note text. The
"survives?" column is the ruling; the last column is the required fix.

| README "pinned" claim | Note citation checked | Note actually says | Survives? |
|---|---|---|---|
| Main drawer is a pure affine byte copy; no colormap/lightmap read | §0.1, §8 | §0.1 "pure affine byte copy"; §8 "There is no colormap lookup and no lightmap read in this loop" | **P** |
| Texture coords 16.16, stepped per pixel | §13.7, §8.3 | §13.7 "16.16 fixed-point texture coordinates"; §8.3 "stepping U/V in 16.16" | **P** |
| Surface row-major, row stride | §8.3 (`DAT_006b5d4c`) | §8.3 "indexing the baked surface at `DAT_006b5cb0` with row stride `DAT_006b5d4c`" | **P** |
| Span start `U = round(U_num*65536/w)+scroll`, clamp `[0,clampMax]`; maxima precomputed | §8.2, §6 | §8.2 exactly this; §6 precomputes `DAT_006afc3c/44` | **P**, but see chop row |
| Clamp max `(dim-1)*scale*0x10000-0x10000`, `scale=0x10>>mip` | §6 mip-select | §6 exactly this | **P** |
| Float→fixed at span start is `(int)` cast under chop = truncation toward zero | §3 | §3 sets PC=24 + RC=chop and says the ~20 `ROUND()` sites are `(int)ROUND(...)`; §8.2 literally says "round" | **P as inference** — the note does not literally write "truncation toward zero"; it writes `round()` in §8.2 and `chop`/`ROUND` in §3. RC_CHOP ⇒ toward-zero is x87 semantics, so it is defensible, but the README must reconcile "round" (§8.2) with "truncation" (§3) instead of listing both as if independent. |
| Z 16-bit; Z-tested fills `z<zbuf` strict; constant z/span; store z | §0.2, §7, §10 | §0.2 "real 16-bit Z-buffer"; §7 functions take a single `z` and write `*puVar4 = z` where `z < zbuf` | **P** ("constant z" follows from the single `z` argument; the note does not separately say "constant", but the signature pins it) |
| Opaque world spans do NOT depth-test; Z exists for translucent/sprite correctness | §10 | §10 "the Z buffer is not used for opaque BSP ordering ... exists to make the translucent and sprite passes depth-correct" | **P** for "do not *test*". **R for the port's extension to "do not *write*"** — §8.5 says the default opaque drawer `FUN_0049d410` calls `FUN_004a03fd(x0,x1,y)` "to update the Z buffer". |
| Framebuffer writes are one INDEX8 byte per pixel at `(x,y)` | §4, §8.3 | §8.3 "writing 4 dwords (16 bytes)" per 16 pixels ⇒ 1 B/px; §4 byte offsets / palette-indexed surface | **P** |

### "Pinned" statements that do **not** survive as written

1. **"both are cleared per frame"** (`render.h:62-65`, `README.md:79-80`). The note does **not** say
   the clears are unconditional:
   - §6: "clear framebuffer **if no new view**";
   - §10: Z "cleared per frame in `FUN_00486670` **when `_DAT_006b5c8c != 0`** (a 'full redisplay /
     no Z reuse' cvar)".
   `render.c:61-64` clears both **unconditionally** whenever `fb`/`zbuf` is non-null. This is a
   *port decision* (dropping the new-view gate and the `_DAT_006b5c8c` gate), not a pinned fact. The
   README sentence should be moved to the port-decision list, or the API should take the two gates.

2. **"opaque world spans do NOT depth-test" ⇒ no Z write.** The note pins only the absence of the
   *test*; §8.5 pins the presence of an opaque Z *update*. The port's frame default
   (`render.c:74-81`) leaves `zTest = 0` **and** `zWrite = 0`, so the opaque path writes no Z. The
   test `render_selftest.c:367-369` then asserts the Z buffer is still `0xFFFF` after the world pass,
   i.e. it *enshrines* the un-pinned no-write behaviour. See correction 3.

3. **"The 16-pixel unroll ... is an optimisation, not semantics"** (`README.md:88-89`,
   `span.h:136-137`). This is in the port-decision list, but it is stated as a fact. The note never
   says the unroll is semantically neutral; §6 explicitly lists `DAT_006b5d3c/40/44` as
   "per-16-pixel w/U/V deltas". That is a numerical re-derivation (a perspective-correctness
   approximation), not a pure loop optimisation. The port's pure-affine core is a legitimate choice,
   but the claim should be "we do not reproduce the per-16-pixel re-derivation; output may differ",
   not "it is only an optimisation".

### Port decisions that are correctly labelled as guesses

`>>16` texel extraction, per-pixel clamping, raw-texture default clamp, clip-advances-coordinates,
`far = 0xFFFF`, saturating `Ren_FixedFromWorld`, inclusive integer span bounds, no unroll. These are
honest guesses. `far = 0xFFFF` in particular is **not** in the note (the note pins the *test* and the
*conditional clear*, not the clear constant) and is correctly called a port decision.

### Hidden port decisions (not labelled)

- `Ren_FixedFromWorld` returns `0` when `w == 0` (`span.c:156-157`). The original "divided unchecked"
  (per the source comment); on x87 that yields ∞ then `fistp` ⇒ `0x80000000`. This guard is a
  semantic change not listed in README port decisions (only a code comment).
- `Ren_DrawSolidSpan` takes a **constant colour** and allows `zTest = 0`; the note's `FUN_0048d670`
  gets its colour from `FUN_0048cfc0()` (the style/jitter selector) and always Z-tests. The
  "R_FillSpanZ shape" label is therefore loose and should be listed as an abstraction.
- The frame runs no present/`PAL_Video_Update`. That is fine for `R_RenderFrame`, but the README
  should not imply the full frame loop is modelled.

---

## 2. Bracket-placement ruling

`render.c:61-94`:

```
Clears (fb, Z)                         <-- outside bracket
[view setup / row tables / visible set hooks]  <-- outside
PAL_FpuBeginRender()                   <-- opens here
  world_fn(ds)                         <-- BSP placeholder
  [entities / sprites / translucent hooks]
  overlay_fn(ds)                       <-- LAST, still inside
PAL_FpuEndRender()                     <-- closes here
```

This matches the **address-scoped** note claim (`renderer.md` §0.4): the bracket is
`0x486a85→0x486aaf` inside `FUN_00486670`, i.e. BSP → entities → sprites → translucent →
**player/underwater overlay** only; clears, view setup and visible-set are at default 64-bit.
`renderer.md` §13.1 says the same ("BSP-through-overlay span only").

**Note-quality caveat (not the port's fault):** `renderer.md` §6's linear pseudo-listing places
`FUN_0047e360` *before* "rebuild row table; clear framebuffer ... clear Z buffer", which would put
the clears *inside* the bracket and contradicts §0.4's address range. The port correctly chose
§0.4. The audit file should record that §6 and §0.4 disagree; §0.4 (address range) is authoritative.

**Overlay side — the important reconciliation.**

- `PHASE2-FINDINGS.md` §4: "**Menu and overlay drawing happens outside the bracket** and is
  therefore 64-bit round-nearest."
- `renderer.md` §0.4/§6: the **player/underwater overlay** (`FUN_00487050`, `Vp_main.c`) is *inside*
  the bracket (it is the last thing before `FUN_0047e380`).
- `renderer.md` §12: the **console overlay** is bracketed by `FUN_0044d030`/`FUN_0042f320` in the
  *present* path — outside `R_RenderFrame`, hence outside the x87 bracket.

These are **two different overlays**. The port's `overlay_fn` is documented (`render.h:52-54`,
`README.md:37`) as the `Vp_main.c` player/underwater overlay, so putting it **inside** the bracket
is **correct**. The port did **not** put the overlay on the wrong side.

**Hazard:** the public API is named generically (`Ren_SetOverlayPass`, "overlay pass"). A coordinator
who reads `PHASE2-FINDINGS` §4 ("menu and overlay outside") and wires the 2D menu/console/HUD overlay
into `overlay_fn` will draw it inside the 24-bit/chop bracket — wrong. The test's `overlay_pass` only
draws a solid span, so it cannot detect this. Recommend renaming to `Ren_SetPlayerOverlayPass` (or
adding an explicit comment that the 2D menu/console overlay must **not** use this hook).

**CW pairing:** `0x0C00` = PC bits `00` (24-bit) + RC bits `11` (chop); `0x0300` = PC bits `11`
(64-bit) + RC bits `00` (nearest). Correct for this renderer. The PAL comment
(`pal.h:228-231`) also correctly flags the note's `_PC_53` mislabel: raw `0x027F` is 53-bit, the
64-bit word is `0x037F`. `PAL_FpuEndRender` rebuilds 64-bit/nearest from the saved word, preserving
the exception-mask bits, which is faithful to `_control87`'s read-modify-write. Non-reentrant
(single static `pal_saved_cw`) but fine for the single-threaded frame.

**Test gap:** the test proves the CW is open **inside the passes** and closed **after** the frame. It
does **not** prove the clears/view-setup are outside the bracket (no probe during the clear), and it
cannot prove the entities/sprites/translucent hooks are inside (they are no-ops). The central
"clears outside" half rests on code order, not a test assertion.

---

## 3. Span correctness — `Ren_DrawTexturedSpan`

Read `span.c:99-150`.

**Correct:**
- Inclusive last pixel: `for (x = x0; x <= x1; x++)` samples then steps; the unused final step is
  harmless.
- Clip edges: `origX0` is saved before `clip_span`, and `u = u0 + (x0-origX0)*du`
  (`span.c:105,128-129`) advances the coordinate by the number of clipped-away pixels. The
  `x=-2..9, du=0.25` test confirms this (`11 11 22 22 22 22 22 22`).
- Clamp max formula in `Ren_MipClampMax` is a faithful transcription of §6
  (`span.c:32-38`), with a `>=0` guard and `int32` saturation on `long long` arithmetic.
- `uMax/vMax` are further capped to the real extent `uLast/vLast` (`span.c:118-125`), preventing an
  over-broad caller clamp from indexing past the texture (for `stride >= width`; see below).

**Defects / deviations:**

1. **Pinned span-start clamp is not performed by the core.** `renderer.md` §8.2 pins "`U =
   round(...) + scroll`, clamped into `[0, clampMax]`" **at the span start**, i.e. once, before
   stepping. `Ren_DrawTexturedSpan` accepts `u0/v0` already in 16.16 and does **no** start clamp; it
   only clamps per pixel. The header (`span.h:19-23,39-40`) and README call per-pixel clamping a
   port decision, which is honest, but the net effect is that the *pinned* start clamp is delegated
   to the caller and is not enforced or tested. The helper `Ren_MipClampMax` exists but is never
   called by the core. Correction 5.

2. **The per-pixel clamp mutates the accumulator, so the coordinate is not the affine value once
   clamping engages.** `u` is overwritten with the clamped value (`span.c:134-137`) and then stepped
   (`span.c:147-148`). For an in-range start with a monotone step this is a defensible "hold at the
   edge" generalisation (and matches clamp-then-step at the span start). But it is **not** the same
   as sampling `u0 + k*du` and clamping the extracted index; a span that starts out of range and
   steps back into range cannot recover the unclamped offset. This is the documented per-pixel port
   decision, but the README's wording ("clamping every pixel is the memory-safe generalisation")
   hides the accumulator semantic. Correction 6.

3. **Signed 32-bit overflow / UB.** `(int32_t)(x0-origX0) * du` (`span.c:128-129`) and the per-pixel
   `u += du` / `v += dv` (`span.c:147-148`) are 32-bit signed operations; a long span with a large
   step can overflow, which is UB in C (the original x86 wrapped). Use `int64_t` accumulators or
   document the wrap. Task explicitly asked about `u0 + du*len`; yes, it can overflow. Correction 7.

4. **`stride < width` is accepted and can read out of bounds.** The header contract says
   `stride >= width` (`span.h:83`), but neither `Ren_TextureInit` (`span.c:18`) nor
   `Ren_DrawTexturedSpan` (`span.c:110`) enforces it. With `stride < width`, `uLast` allows
   `su = width-1 > stride-1`; on the last row `sv*(stride)+su` runs past the buffer. Reject
   `stride < width`, or cap `uMax`/`uLast` to `stride-1`. Correction 8.

5. **Mip-scaled sampling is unverified and can be silently defeated.** `Ren_DrawTexturedSpan`'s
   `uLast` guard is built from `tex->width`, not from the mip formula. If a caller uses
   `Ren_MipClampMax(dim, scale)` with `tex->width = dim` (native width) the pinned clamp is larger
   than `uLast` for `scale > 1` and is silently clamped back to `(dim-1)<<16 | 0xFFFF`, i.e. the
   mip clamp is defeated. The pinned formula only works if `tex->width`/`stride` describe the
   *munged* surface (`width*scale`), which the header does not spell out. No test exercises
   `scale > 1` through the sampler. Correction 9.

**Solid span neighbours:** `Ren_DrawSolidSpan` writes only `x0..x1` on row `y`
(`span.c:91-96`), clipped to the inclusive rect; `test_solid_clips` proves off-row and empty spans
are no-ops and neighbours are untouched. **P**.

---

## 4. Z test — strictness, writes, opaque path

- `z_pass` (`span.c:72-77`) returns true iff `z < zbuf[...]` — **strict**, matching §7's
  `FUN_0048d670`/`FUN_0048d6c0`. Verified by `test_z_solid` (`z=10` vs `{10,5,20,1}` ⇒ only column 2).
- `z_store` (`span.c:79-83`) writes `ds->z` only where the pixel was written (it is called inside
  `if (z_pass)`), and only when `zWrite`. This matches §7's `*puVar4 = z`. **P**.
- Opaque path: `Ren_DrawStateInit`/`Ren_RenderFrame` leave `zTest = 0` (`span.c:53`,
  `render.c:74-81`), so `z_pass` always returns 1 and the opaque world path does **not** test. **P**
  for "no depth *test*", as §10 pins.
- **But the opaque path also leaves `zWrite = 0`, so it writes no Z.** `renderer.md` §8.5 pins that
  `FUN_0049d410` calls `FUN_004a03fd(x0,x1,y)` to **update the Z buffer** for the span. §10 says the
  Z buffer exists to make translucent/sprite passes depth-correct. With the port's default, opaque
  spans leave every Z entry at `0xFFFF`, so later translucent/sprite `z < zbuf` tests have no opaque
  occluder and always pass. The test (`render_selftest.c:367-369`) asserts the Z buffer is still
  `0xFFFF` after the world pass — it locks in the missing update. **R**. See correction 3.
- The Z *update* value/format is not pinned by the note (`FUN_004a03fd` is described but not
  formula-dumped), and the port's draw state carries only a single constant `z` per draw call. If
  `FUN_004a03fd` interpolates Z per pixel, the API cannot express it. At minimum this must be
  documented as an unmodelled pinned behaviour; better, add a per-span `z` parameter and an explicit
  `zWrite`-without-`zTest` opaque update.
- Caller footgun: `render.c:77` sets `ds.z = REN_Z_FAR`. A pass that sets `zTest = 1` but forgets to
  set `ds.z` will fail every test (`0xFFFF < zbuf` is never true). An opaque pass that sets
  `zWrite = 1` but forgets `ds.z` would write `0xFFFF` everywhere. Fine if documented, but the API
  has no per-span z argument.

---

## 5. PAL-only boundary (`nm -u`)

Actual output:

```
render.o: U PAL_FpuBeginRender, PAL_FpuEndRender, Ren_Clear, Ren_DrawStateInit, __stack_chk_fail
span.o:   (no undefined symbols)
fb.o:     U PAL_Video_GetFramebuffer, __stack_chk_fail
```

- **No authored libc/platform call** beyond `PAL_*`. `Ren_*` are intra-subsystem; `__stack_chk_fail`
  is compiler-inserted stack-protector support, not a call written by the code, and the engine
  boundary allowlist (`src/engine/Makefile:63-64`) already permits `__stack_chk` and `Ren_`.
  **P in spirit.**
- **The README's literal claim is false** (`README.md:106-112`): it says "render.o's only external
  undefineds are `PAL_Video_GetFramebuffer`, `PAL_FpuBeginRender`, `PAL_FpuEndRender`". In fact
  `render.o` does **not** reference `PAL_Video_GetFramebuffer` (that is `fb.o`), and it **does**
  reference `Ren_Clear`, `Ren_DrawStateInit`, and `__stack_chk_fail`. **R**. Also `span.o` is clean
  only because it happens to need no stack protector; that is a compiler-configuration fact, not a
  property of the code.
- The README's "boundary currently fails only because its allowlist regex lacks the `Ren_` prefix"
  is stale: `src/engine/Makefile:63-64` already contains `Ren_` (and `Tex_`). Unless the Makefile was
  edited after the README, that sentence is wrong. (I did not run `make boundary`, per the task's
  build restriction.)

---

## 6. Test adequacy

**What is genuinely independent (good):**
- All framebuffer byte-array expectations are hard-coded literals, not recomputed by the
  implementation: solid mid-row, solid clip, 1×1, three 2×2 patterns, textured clip, both Z cases,
  the frame case.
- `Ren_FixedFromWorld` expectations are numeric literals (`98304`, `-98304`, `21845`, `-21845`), so
  the chop direction is independently checked.
- The CW literals `0x0C00`/`0x0300` come from the x87 spec, not from `pal_video.c`, so the bracket
  encoding check is independent.

**What is weak / circular / missing:**
- **"32 exact-byte checks" is an overstatement** (`README.md:116`). Of the 32 `CHECK`s, only
  12 are `memcmp` over a memory region (10 framebuffer + 2 Z buffers); the rest are scalar/boolean
  (fixed-point equality, clamp-max equality, headless return code, frame flags/counter, CW masks).
  Reword to "32 checks, of which 12 are exact-byte buffer comparisons".
- **`test_clampmax` is formula-circular** (`render_selftest.c:287-294`): the "want" values are the
  same expression the implementation evaluates (`63*16*65536-65536`, etc.). It checks transcription,
  not that the formula is the right one. It also cannot catch the README's wrong worked value (below).
- **No test exercises the mip path through the sampler.** All `Ren_DrawTexturedSpan` cases use
  `Ren_TextureInit`'s raw clamp (`(dim-1)<<16 | 0xFFFF`) and `du` of 0.5 or 1 texel
  (`0x8000`/`0x10000`). No test uses `Ren_MipClampMax(dim, scale>1)` as `uClampMax`, so the
  `>>16`-with-`scale` coordinate space that the pinned formula implies is never tested. Given the
  `uLast` override hazard (correction 9), this is the most important missing test.
- **The `du=1 texel, 2×2 ⇒ A B B B` test encodes a port decision, not a pinned behaviour.**
  `render_selftest.c:162-168` asserts the per-pixel accumulator clamp. That is fine as a
  regression, but it should be labelled "port decision" and not presented as evidence of pinned
  span semantics.
- **The frame test enshrines opaque-no-Z-write** (`render_selftest.c:367-369`) — see §4. If the
  opaque Z update is added, this assertion must change.
- **The bracket test cannot distinguish player overlay from 2D menu overlay** (it draws a solid
  span), and it does not probe the CW during the clears/setup. A wrong overlay wiring would pass.
- **README worked-value error:** `README.md:130` lists `Ren_MipClampMax(64,2) → 8257536`. The formula
  (and the test, and the code) give `63*2*65536 - 65536 = 8192000`. `8257536` is the value *before*
  subtracting `0x10000`. The test uses the correct expression, so the test passes while the README is
  wrong by `0x10000`. Concrete documentation defect.

---

## 7. Numbered correction list

1. **Reclassify the clears.** `README.md:79-80` / `render.h:62-65` claim the note pins "both are
   cleared per frame". The note pins conditional clears: framebuffer "if no new view" (§6) and Z
   "when `_DAT_006b5c8c != 0`" (§10). Either move this to the port-decision list or add the two
   gates to `Ren_RenderFrame`'s API. The `0xFFFF` constant remains a correctly-labelled guess.
2. **Reclassify the unroll.** `README.md:88-89` / `span.h:136-137`: "optimisation, not semantics" is
   not in the note and is contradicted by §6's per-16-pixel `w/U/V` deltas. State that the port is
   pure-affine and may differ; do not assert the re-derivation is semantically neutral.
3. **Model or explicitly document the opaque Z write.** `renderer.md` §8.5 pins that `FUN_0049d410`
   calls `FUN_004a03fd` to update Z. The port defaults `zWrite = 0` and the test asserts Z stays
   `0xFFFF`. Add an explicit opaque-update path (a `z`-per-span parameter, `zWrite=1, zTest=0`), or
   add a README "unmodelled" entry and remove the assertion that the world pass leaves Z untouched.
4. **Fix the `nm -u` claim.** `README.md:106-112` is factually wrong (see §5). Restate the actual
   three object lists; keep the "spirit: PAL only" conclusion. Also correct the stale "boundary
   regex lacks `Ren_`" sentence (the Makefile already has it).
5. **Enforce or clearly delegate the pinned span-start clamp.** `renderer.md` §8.2 clamps U/V once at
   the span start. `Ren_DrawTexturedSpan` does not; it only clamps per pixel. Either clamp
   `u0/v0` to `[0,uMax]/[0,vMax]` at entry (matching the pinned order), or state in `span.h` that the
   caller must pass a span-start-clamped `u0/v0`.
6. **Document the accumulator-clamp semantics.** `span.c:131-149` clamps `u`/`v` in place, so the
   sampled coordinate is not the raw affine value after clamping. This is acceptable as a port
   decision but must be described as "clamp-and-hold", not "affine + clamp".
7. **Eliminate 32-bit signed overflow.** `span.c:128-129,147-148`: use `int64_t` accumulators for
   `u/v` (or explicitly implement the original's 32-bit wrap with unsigned arithmetic and a defined
   cast). Today the behaviour is UB.
8. **Validate `stride >= width`.** `span.c:18,110`: reject `stride < width` (or cap `uMax/uLast` to
   `stride-1`) so the documented contract cannot be violated into an out-of-bounds read.
9. **Fix the mip-clamp integration.** The `uLast` guard (`span.c:118-119`) silently overrides
   `Ren_MipClampMax(dim, scale>1)` when `tex->width = dim`. Document that `tex->width`/`stride` must
   be the **munged** surface dimensions for the mip path, or split the raw vs munged clamp into
   separate state. Add a `scale>1` sampler test.
10. **Correct the README worked value.** `README.md:130`: `(64,2)` must be `8192000`, not `8257536`.
11. **Relabel the tests.** Call `du=1 texel ⇒ A B B B` a port-decision test; note that `test_clampmax`
    is a transcription check; replace "32 exact-byte checks" with the accurate count.
12. **Document the `w == 0` guard and the solid-span abstraction.** Add `Ren_FixedFromWorld`'s
    `w == 0 → 0` deviation (original: unchecked division → `fistp` `0x80000000`) to the README port
    decisions; add that `Ren_DrawSolidSpan` takes a constant colour instead of `FUN_0048cfc0()`'s
    style/jitter and can run without the Z test.
13. **Disambiguate the overlay hook.** Rename `Ren_SetOverlayPass` to
    `Ren_SetPlayerOverlayPass` (or add a hard comment) so the 2D menu/console overlay from
    `PHASE2-FINDINGS` §4 is not wired inside the 24-bit/chop bracket. Record in the audit that
    "overlay" means the `Vp_main.c` player/underwater overlay here, and the menu/console overlay is
    outside.
14. **Record the §6 vs §0.4 inconsistency.** The port correctly follows §0.4's address-scoped
    bracket, but `renderer.md` §6's linear listing implies the clears are inside. Note this so a
    future reader does not "fix" the port back to the wrong order.
15. **Make the bracket test stronger if cheap.** Add a probe (or a clear hook) that reads the CW
    during the clear/setup phase, so the "clears outside" half is asserted rather than inferred from
    source order; and add a second overlay-shaped test that would fail if a 2D-style overlay were
    drawn under 24-bit/chop.

---

## 8. Bottom line

The span core is a faithful, honest, and unusually well-labelled transcription of the **affine
copy** the note describes. The 16.16 stepping, the `(dim-1)*scale*0x10000-0x10000` clamp, the strict
`z<zbuf` test with Z store, and the "no colormap/lightmap in the loop" conclusion all genuinely
survive against `renderer.md`.

The two places where the README crosses from "pinned" into guesswork are:

- **unconditional clears** (the note gates both clears — new-view and `_DAT_006b5c8c`), and
- **opaque-no-Z-write** (the note pins no Z *test* but pins an opaque Z *update* via `FUN_004a03fd`).

The bracket placement is correct for the **player/underwater** overlay; the only real risk is the
generic `Ren_SetOverlayPass` name colliding with `PHASE2-FINDINGS` §4's "menu and overlay outside".
The CW pairing `0x0C00`/`0x0300` is correct. The main span-core defects are the 32-bit overflow UB,
the unvalidated `stride >= width`, the silently-defeatable mip clamp, and the test suite's
opaque-no-Z-write assertion and untested mip path.

**Verdict: accept with corrections**, not as-is. None of the corrections requires re-doing the core;
they are documentation reclassifications, two guard clauses, an int64 accumulator, and test
strengthening.

---

### Appendix — exact note quotes used for the reclassification

- §0.4: "the bracket is `0x486a85`→`0x486aaf` inside `FUN_00486670` (single `ret`), i.e. BSP →
  entities → sprites → translucent → overlay only. View setup, buffer/Z allocation, clears and the
  visible-set build all run at default 64-bit."
- §3: "`FUN_004b0290(0x20300, 0x300)` | set `_MCW_PC` = `_PC_24` (`0x20000`) and `_MCW_RC` =
  `_RC_CHOP` (`0x300`)"; "~20 `ROUND()` sites that Ghidra renders as `(int)ROUND(...)`".
- §6: "clear framebuffer if no new view"; "`DAT_006afc3c = (width - 1) * scale * 0x10000 -
  0x10000`".
- §7: "`FUN_0048d670(x0, x1, y, z)` — fill with a flat colour where `z < zbuf` ... writes
  `*puVar3 = (char)uVar1; *puVar4 = z;`".
- §8.2: "Clamps `U = round(U * 65536/w) + DAT_006b5d24` into `[0, DAT_006afc3c]`".
- §8.3: "Unrolls 16 pixels at a time, stepping U/V in 16.16 and indexing the baked surface at
  `DAT_006b5cb0` with row stride `DAT_006b5d4c`, writing 4 dwords (16 bytes)".
- §8.5: "Calls `FUN_004a03fd(x0, x1, y)` to update the Z buffer for the span."
- §10: "cleared per frame in `FUN_00486670` when `_DAT_006b5c8c != 0`"; "the Z buffer is not used
  for opaque BSP ordering ... it exists to make the translucent and sprite passes depth-correct."
- §12: "`FUN_0044d030` / `FUN_0042f320` bracket the console overlay in the present path."
- `PHASE2-FINDINGS` §4: "The 24-bit/chop bracket covers BSP→entity→sprite→translucent→player-overlay
  only ... **Menu and overlay drawing happens outside the bracket**".
