# Verification — render particle pool + emit + ACTIVEPULSE reset

- **Subject:** untracked `src/engine/render/particle.c/.h`,
  `src/engine/render/activepulse.c/.h`, `src/engine/render/tests/render_fx_selftest.c`,
  and the `check`/`fxcheck` additions in `src/engine/render/tests/Makefile`.
- **Verifier model:** `litellm/deepseek-v4.1-flash` (`variant: "high"`) — exact
  selection string **`deepseek-v4.1-flash high`**; independent adversarial verifier
  pass, read-only (no Ghidra; decompile snapshot read only).
- **Scope:** the new particle/activepulse lane only. The concurrently modified
  `engine_frame.c`, `hud/*`, `pal/*`, and the rest of the tree were not reviewed.
- **Verdict: PASS WITH FINDINGS.** Every implemented path is faithful and bounded;
  all requested suites pass and the module is inert. One documentation-accuracy
  finding (F1) and two low test-coverage gaps (F2/F3) are recorded below.

---

## Evidence used

- `src/engine/render/particle.c` (all 340 lines), `particle.h` (all 214),
  `activepulse.c` (all 74), `activepulse.h` (all 91),
  `tests/render_fx_selftest.c` (all 356), `tests/Makefile:33-75`.
- `src/engine/clactors/clactors.h:84,161,171` (`CLACTORS_STRIDE_BYTES 0xb0`,
  512 slots, `0xb0*512 == 0x16000`).
- Retail decomp `~/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`
  (read-only, `FUN_*` cited by the byte address the snapshot headers give):
  - `FUN_00487450 @ 0x487450` (decomp 116828): `MM_Malloc(0x16000,"particle")`,
    0x2c stride, links threaded through +0x24, last link cleared to NULL.
  - `FUN_0048bb00 @ 0x48bb00` (decomp 118719): pop free list, push active list,
    write pos/vel/sprite/scalar5, then `{0x21,0x29,0x2a}` / `0x22` / default
    scalar6, and effect byte at +0x28.
  - `FUN_00487860 @ 0x487860` (decomp 117028): classifier groups.
  - `FUN_004878f0 @ 0x4878f0` (decomp 117056): case 0 at 117122-117125; the §7
    reader call at 23780 (`local_e4 & 0xff`) and 23799
    (`FX_DispatchEffect(pos, type0, type1, extra, f)`).
  - `FUN_0041b6b0 @ 0x41b6b0` (decomp 24507): 512×0xb0 walk, zero 0x2c dwords,
    baseline dword `0x10/0xd/0xc/0xe/0xf` = `3f000000/40000000/40000000/3f800000/3f800000`,
    word +0x62 = 0xffff.
  - `FUN_0042c2f0 @ 0x42c2f0` (decomp 36507): LSB-first mask table
    `DAT_004efd78 = {01,02,04,08,10,20,40,80}`.

## Commands run

| Check | Command | Result |
|---|---|---|
| FX selftest (forced) | `make -C src/engine/render/tests -B fxcheck` | **2127 checks, 0 failures** |
| Render selftest (forced) | `make -C src/engine/render/tests -B check` | **105 checks, 0 failures**; fx **2127/0** |
| Scene sink | `make -C src/engine/scene/tests sinktest` | **29 checks, 0 failures** |
| Scene entity | `make -C src/engine/scene/tests realtest` | **64 checks, 0 failures**, `render rc=5725 faces=5725` |
| Scene anim | `make -C src/engine/scene/tests animtest` | **18 checks, 0 failures** |
| Objects (forced) | `make -C src/engine -B render/particle.o render/activepulse.o` | exit 0, no warnings |
| Engine build | `make -C src/engine -j4` | exit 0; links `render/particle.o` + `render/activepulse.o` |
| PAL boundary | `make -C src/engine boundary` | `PAL boundary OK`, exit 0 |
| Headless | `./src/engine/tnp_engine --frames 3` | exit 0, 3 frames |

The reported "2127/0, render 105/0" reproduce exactly; "scene 29/64" is the
29-check sink harness plus the 64-check entity harness, both clean.

## Claim-by-claim

| Claim | Result |
|---|---|
| 2048 records × 0x2c = 0x16000, free list through +0x24 | **Verified.** `particle.h:91-95`, `particle.c:59-76`; retail 116828-116861. Port re-encodes retail NULL as index −1, which is disclosed. |
| Emit fields pos/vel/sprite/scalar5/scalar6/link/effect | **Verified.** `particle.c:110-152` matches `FUN_0048bb00` offsets +0x00,+0x0c,+0x18,+0x1c,+0x20,+0x24,+0x28. |
| `{0x21,0x29,0x2a}` raw, `0x22` raw + velocity:=pos, default ×scale | **Verified.** Same branch structure and raw/scaled distinction; `_DAT_006e974c` is exposed as the disclosed `emitScale`. |
| Free-list-empty reuse of active head; count unchanged | **Verified.** `particle.c:100-108` matches retail's `if (free!=NULL)` push then unconditional use of active head. The both-empty `ERR_EXHAUSTED` guard is a disclosed, safe divergence (retail would write through NULL). |
| Classifier groups | **Verified.** `particle.c:159-178` equals `FUN_00487860` exactly (`{0,0xf,0x11,0x31}→1`, `{1,2,4,6,8,9,0x2e}→0`, else 2). |
| §7 mapping: pos→param_1, type0→param_2, type1→param_3, extra→param_4, f→param_5 | **Verified at the reader call** (decomp 23799) and against case 0's emit call (117122). |
| Case 0: `Emit(type0,pos,extra,type1,f,0)` → scalar5=f, scalar6=0 | **Verified.** `particle.c:205-209`; no RNG in case 0 (117122-117125). |
| "48 RNG dispatcher cases; 139 rand" | **Inaccurate — F1.** 49 labels/43 groups; **140** `FUN_004aed40` call sites (decomp 117127-118273); 12 non-zero labels are deterministic (13 including case 0). |
| Records inert / not drawn | **Verified.** No thinker/consumer; module only fills caller-owned bytes. |
| Not wired into NetEffects/frame | **Verified.** `grep` for `particle.h`, `activepulse.h`, `Ren_Particle*`, `Ren_ActivePulse*` finds only the module and its selftest. Engine links the objects, but no caller; `hud_effects.c` keeps its separate, older 0x26/0x36 handling. |
| ACTIVEPULSE: LSB-first, 0..511, clear→zero 0xb0 + baseline, set→preserve | **Verified.** `activepulse.c:35-74` and `activepulse.h:5-38` match 24507-24544 and 36507 exactly, including `0xffff` at +0x62 and only testing 512 of the 576 block bits. |

## Bounds / safety

- Particle: every write is within `rec[0..0x2b]` (`0x28` byte is last); pool index is
  `freeHead`/`activeHead` in `0..2047`; `p_idx_ok` guards all accessors; `memset`
  covers exactly `0x16000`. No overflow found.
- ActivePulse: `memset(rec,0,0xb0)` and baseline writes `0x30..0x43` / `0x62..0x63`
  stay inside the `0xb0` record; bit index is bounded to `<512`, byte `≤63 < 72`.
  No overflow found.
- The only divergence is the disclosed both-lists-empty guard (retail NULL write).

## Findings

**F1 — dispatcher/RNG documentation is wrong (low, documentation only).**
`particle.h:47` and `particle.c:201` state that all 48 non-zero cases are
"RNG-driven", and `particle.h:44/172` state case 0 is the only deterministic path.
The decomp shows 49 labels / 43 case groups and **140** LCG call sites, not 139.
Thirteen labels (eight groups) contain **no** `FUN_004aed40`:
`0`; `0xa/0xb/0x20`, `0xc`, `0xe/0x23/0x29/0x2a` (all `FUN_0048bc20`);
`0x12` and `0x1f` (`FUN_0048b820`); and `0x1c`/`0x1d`
(`FUN_0048bb00` with fixed scalar6 `0` / `0x3e99999a`). So 36 non-zero labels are
RNG-driven and 12 are deterministic. In particular `0x1c`/`0x1d` are one-call
deterministic emits that the already-verified `Ren_ParticleEmit` could reproduce
exactly. The port's behavior (return `CASE_UNPINNED` for all non-zero) is safe and
invents no visuals; only the disclosure mischaracterises the gap. Recommend
fixing the prose to "36 RNG cases" and noting `0x1c`/`0x1d` as deterministic but
unported (or pinning them).

**F2 — `0x22` raw-scalar test is not discriminating (low, test gap).**
`test_emit_switch` (`render_fx_selftest.c:106-133`) checks `0x22` scalar6 raw at
`emitScale == 1.0`, where raw and scaled are indistinguishable. A regression that
applied `emitScale` to `0x22` would still pass. Repeat the `0x22` case at scale ≠ 1.

**F3 — `REN_PARTICLE_ERR_EXHAUSTED` branch is untested (low, test gap).**
The both-lists-empty branch (`particle.c:102-105`) is unreachable through the
public API (a pop always pushes to the active list) and no test constructs that
state. It is guarded and disclosed; add a direct constructed-pool test or state
in the header that it is defensive/unreachable.

## Verdict

**PASS WITH FINDINGS.** Pool geometry/init, the emit primitive, the classifier,
the case-0 mapping, and the ACTIVEPULSE reset are faithful to the cited decomp and
correctly bounded; the honest-gap posture holds (module inert, no invented
visuals); and every requested suite/build/boundary/headless check passes. F1 is a
documentation correction, F2/F3 are test-coverage nits; none changes current
engine behaviour because nothing calls the module yet. Only this note was written.
