# Verification — particle thinker / active-record movement / pinned emit+spawn cases

- **Subject:** uncommitted `src/engine/render/particle.c`, `particle.h`, and
  `src/engine/render/tests/render_fx_selftest.c` (the thinker pinning added on top
  of the already-verified `render-fx.md` lane).
- **Verifier model:** `litellm/deepseek-v4.1-flash` (`variant: "high"`) — exact
  selection string **`deepseek-v4.1-flash high`**; independent adversarial pass,
  read-only (no Ghidra; decompile snapshot read only).
- **Scope:** the particle lane only. Concurrent untouched work (`pal/pal.h`,
  `engine/net/udp_transport.c`, `pal/desktop/pal_udp.c`, HUD) was not reviewed and
  not modified. Pre-existing untracked `net/tests/net_peer_test`,
  `net/tests/net_recv_test` binaries were left alone.
- **Verdict: PASS WITH FINDINGS.** The implemented paths (active-record movement
  for default / `0x29`/`0x2a` / `0x30`, deterministic emit cases `0`/`0x1c`/`0x1d`,
  deterministic thinker-spawn cases, and the render size/blend class) are faithful
  to the cited decomp and correctly bounded. Findings are documentation/ledger
  accuracy, not behaviour defects; the module remains inert. Every suite, build,
  boundary and headless check passes.

---

## Evidence used

- `src/engine/render/particle.c` — `Ren_ParticleEmit` bounds (`:108`, `:271`),
  `Ren_ParticleSpawnThinker` (`:247-300`), `Ren_ParticleThink` (`:306-360`):
  freeze `0x16`/`0x21`/`0x22` (`:330-333`), steering `0x29`/`0x2a` (`:335-346`),
  swirl `0x30` (`:347-350`), default `pos += vel*dt; vel.z -= scalar6*dt` (`:357-359`).
- `src/engine/render/particle.h` — thinker prose (`:46-61`), thinker-array prose
  (`:63-73`), gap ledger (`:89-110`), representation note (`:112-116`).
- `src/engine/render/tests/render_fx_selftest.c` — `0x22` scale test at
  `emitScale = 2.0` (`:113-122`), 65th-thinker `ERR_EXHAUSTED` (`:509`),
  defensive both-lists-empty branch (F3) (`:580-592`).
- Retail decomp `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c` (read-only):
  - `FUN_0048bd30` (`@0x48bd30`, decomp 118894–119233): unique callees are
    `FUN_0043e510` (ftol), `FUN_004878f0` (dispatcher), `FUN_0048bb00` (emit),
    `FUN_004aed40` (LCG). **No HUD/span/status call.** It is the per-frame
    particle/FX updater, not `HUD_ComposeFrame`.
  - `FUN_0048bd30` thinker branch (decomp 118930-118947): `*pfVar8 -= DAT_006bc684;`
    and secondary timer `-= DAT_006bc684;` — the array aging is a plain subtract.
    The per-effect bodies (e.g. case 0xa/0xb at 118950+) are the LCG-heavy part.
  - `FUN_0048bd30` active-record branch (switch at 119115-119214): default
    `pos += vel*dt; vel.z -= scalar6*dt`; `0x29`/`0x2a` steering; `0x30` swirl
    `pos.z -= dt*200`; `0x16` uses ftol + two `FUN_004aed40`; `0x21` uses ftol
    only; `0x22` uses three `FUN_004aed40`.
  - `FUN_0043e510` (`@0x43e510`, decomp 52565): `ROUND(in_ST0)` → int64 — the
    deterministic MSVC float→int (`ftol`) helper, **not** an RNG.
  - `FUN_004aed40` (`@0x4aed40`, decomp 150964): `state = state*0x343fd + 0x269ec3;
    return (state >> 16) & 0x7fff` — the MSVC `rand()` LCG.
  - `FUN_004878f0` (`@0x4878f0`, decomp 117056): 49 case labels / 43 bodies, 140
    `FUN_004aed40` references; `0x1c`=scalar6 0, `0x1d`=scalar6 `0x3e99999a`,
    `0x29`/`0x2a` spawn-only, `0x12`/`0x1f` call `FUN_0048b820`.
  - `FUN_0048bc20` (`@0x48bc20`, decomp 118836): thinker-spawn, `MM_Malloc(0xb00,
    "ptclethink")` = 64×0x2c, first free slot, fixed per-id lifetimes.
  - `FUN_0048b820` (`@0x48b820`, decomp 118608): SEQ-model/sprite-grid **emitter**
    that calls `FUN_0048bb00` per model cell (uses LCG for cells/colour).
  - `FUN_0048ca50` (`@0x48ca50`, decomp 119234): active-list render consumer.
  - `FUN_00480a10` (`@0x480a10`, decomp 112361): second `FUN_0048bd30` call site;
    `FUN_00480a10` is a demo/frame shim (`FUN_004809e0` → `FUN_00480a10`).

## Verified — matches the decomp

- Active pool: `MM_Malloc(0x16000,"particle")` = 512×0xb0 slots, stride 0x2c,
  linked through `+0x24`, 2048 particle records; thinker storage 64 records.
- `Ren_ParticleThink` default movement, gravity (`scalar6` at `+0x20` = `3f000000`),
  `0x29`/`0x2a` steering (`+0x28 = [+4,-8,+2]`), and `0x30` swirl (`pos.z -= dt*200`)
  are reproduced exactly; the per-record lifetime `scalar5(+0x1c) -= dt` and free
  on `<= 0` match the active-record aging.
- Emit cases `0`/`0x1c`/`0x1d` (scalar6 `0`/`0`/`0.3f`) and thinker-spawn cases
  `0xa`/`0xb`/`0xc`/`0xe`/`0x20`/`0x23`/`0x29`/`0x2a` are deterministic and
  reproduced (`Ren_ParticleSpawn` / `Ren_ParticleSpawnThinker`).
- Render size/blend class (`Ren_ParticleRenderClass`) matches the `FUN_0048ca50`
  classification; the callback seam does not rasterise (correct — draw is out of lane).
- Bounds: pool emit returns `ERR_EXHAUSTED` when both lists are empty (`:108`);
  thinker array returns `ERR_EXHAUSTED` on the 65th (`:271`). Both guarded.

## Findings

**F1 — Thinker-array aging is deterministic, not "entirely RNG-driven" (medium, doc).**
`particle.h:70-72` says "*The array's per-frame AGING … is entirely RNG-driven and
is NOT ported*". The decomp shows aging is a plain subtract:
`*pfVar8 -= DAT_006bc684` and secondary timer `-= DAT_006bc684` (decomp
118933-118936). Only the per-effect *behaviour* the timer gates (spawn particles at
intervals, jitter/colour) uses `FUN_004aed40`. Correct the prose: the array's aging
is deterministic; its effect bodies are RNG-driven, and *that* is why the per-frame
thinker behaviour is unported. This is the stated reason for not porting, so the
current wording misattributes the gap. (`Ren_ParticleSpawnThinker` itself remains
correctly described as a faithful, inert spawner.)

**F2 — `0x21` active-record movement has no `FUN_004aed40`; "RNG-driven (FUN_004aed40)"
is unsupported for it (medium, analysis).**
`particle.h:59-61` groups `0x16`/`0x21`/`0x22` as "RNG-driven (FUN_004aed40)".
The decomp active-record switch bodies are: `0x16` = ftol + two `FUN_004aed40`
(genuine LCG); `0x22` = three `FUN_004aed40` (genuine LCG); **`0x21` = one
`FUN_0043e510` (ftol) and no LCG**. The ftol operand is implicit `ST0` (decomp
52566-52571), and the decomp does not show what loads it, so `0x21`'s movement is
*unresolved*, not demonstrated RNG. It may be deterministic; the port's position
freeze is still a safe disclosure, but the justification must not name
`FUN_004aed40` for `0x21`. Either disassemble the `0x21` body to pin the `ST0`
source, or reword to "`0x16`/`0x22` RNG; `0x21` unanalyzed (ftol of an unresolved
ST0)".

**F3 — `0x48bd30` is still `HUD_ComposeFrame` in the name ledger (medium-high, ledger).**
`research/notes/names/renderer.csv:9` carries `0048bd30,HUD_ComposeFrame,G` with a
"2-D HUD/status composition" rationale; `research/notes/analysis/renderer.md:106,
624,719` repeat it; and `research/notes/names/hotpath.csv:117` lists
`HUD_ComposeFrame` among `FUN_0048bb00`'s callers. `particle.h:46` asserts
`FX_DrawParticleThinkers @ 0x48bd30` as if settled. The function's callee set is
`{ftol, dispatcher, emit, LCG}` and contains **no** HUD/span call, so the ledger
row is factually wrong. `research/notes/analysis/physics-collision.md:91-92,136`
already records the correction. Per the pre-apply naming gate this is not a clean
bijection: reconcile `renderer.csv`/`renderer.md`/`hotpath.csv` to the particle/FX
updater identity before treating the name as applied (the port applies no ledger
name; this is a record-accuracy gate, not a code defect).

**F4 — `0x12`/`0x1f` "draws a sprite directly (not a pool record)" is inaccurate
(low, doc).** `particle.h:100-102` says `FX_DrawEffectSprite @ 0x48b820` "draws a
sprite directly (not a pool record)". `FUN_0048b820` (decomp 118608) is a
SEQ-model/sprite-grid **emitter** that calls `FUN_0048bb00` once per model cell, so
it *does* append pool records (and uses `FUN_004aed40` for cells/colour). The
`CASE_UNPINNED` classification stays safe, but the name and rationale should be
"particle-grid emitter" rather than "draw". (Same for the `0x12`/`0x1f` comment in
`particle.c` if present.)

**F5 — Call-site framing unverified (low, doc).** `particle.h:47` calls the
`FUN_0048bd30` callers "client/server frame loops". Decomp 112260 is inside
`FUN_004809e0` (the demo/frame shim) and 112454 is inside `FUN_00480a10`
(`callers=1, size=1260`), which is reached from `FUN_004809e0`. This is a
reasonable description but not established as separate client/server loops; soften
to "the frame shim(s)" unless a caller trace confirms the split.

## Test / build results (re-run this session)

- `make -C src/engine/render/tests -B check`: render selftest **105 checks, 0
  failures**; FX selftest **2284 checks, 0 failures**.
- `make -C src/engine/render/tests fxcheck`: **2284 checks, 0 failures**.
- `make -C src/engine -j4`: relinked `tnp_engine` cleanly (includes
  `render/particle.o`; the concurrent `net/udp_transport.o` also links — not part
  of this audit).
- `make -C src/engine boundary`: `PAL boundary OK`.
- `./src/engine/tnp_engine --frames 3`: exit 0; 3 frames, 16 ms each, no faults.

## Verdict

**PASS WITH FINDINGS.** Pool geometry/init/threading, the active-record movement for
default/`0x29`/`0x2a`/`0x30`, the deterministic emit and thinker-spawn cases, the
bounds, and the render size/blend class are faithful to the cited decomp. The
frozen `0x16`/`0x21`/`0x22` position is a disclosed approximation; the repo is
inert (nothing calls the lane yet), so none of F1–F5 changes current behaviour.
F1/F2 are analysis/documentation corrections, F3 is a ledger reconciliation the
pre-apply gate already flags, F4/F5 are wording. Only this note was written; no
source, test, ledger or concurrent-net/HUD file was modified.
