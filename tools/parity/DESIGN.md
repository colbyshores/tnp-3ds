# Phase 3 differential parity harness — design

**Lane:** `tools/parity/` only. Slice 1 of Phase 3 §3.2 item 3.
**Status:** asset-load validation is **executable today**; gameplay replay parity is
**designed and scaffolded, pending an instrumented engine build**.

This document states what parity can be *demonstrated*, what can only be
*constrained*, and what cannot be checked at all from the artifacts that ship. It is
written so that a later reader can tell which claims are backed by a running check
and which are design intent.

---

## 0. Language choice, and why

**Python 3 (3.10+; developed and verified on 3.13.2). No third-party dependencies.**

Justification, in order of weight:

1. **The project already does this.** `tools/vpk_unpack.py` and every Phase 1/2
   validation script (`formats/validation.md`, `formats/demo-samples.md` — "throwaway
   Python under `/tmp/kilo/`") are Python. The Phase 2 numbers this harness
   re-derives were produced by Python. Re-deriving them in a different language
   introduces a second implementation to reconcile, which is exactly the class of
   error Phase 2 §8.4 records ("drafters' chat summaries drift from their artifacts").
2. **The executable checks are parsing and arithmetic**, not hot loops. 1033 `.TEX`
   + 650 `.SFD` + 1184 RLE blobs validate in ~4 s wall clock. There is no
   performance argument for C here.
3. **`PROJECT-SPEC.md` §3.2 item 1 puts the portability requirement on the engine
   and the PAL**, not on the test harness. The harness runs where the golden traces
   are analysed, not on 3DS.
4. **The engine-side dumper that will eventually emit `.tnptrace` must be C**, because
   it instruments the engine. That is why the trace format is specified as a byte
   layout (§3), not as Python objects: a C writer and a Python reader must agree
   byte-for-byte. `parity/trace_format.py` is the executable form of that spec and
   `make selftest` proves the Python side round-trips.

**Not portable C, explicitly:** a C harness would re-implement the same format
parsers a second time, and the value of this harness is that its parsers are the
same ones the Phase 2 corpus was measured with.

---

## 1. What parity means here, and its ceiling

The exit criterion (`PROJECT-SPEC.md` §3.4) is *"demo levels play to completion on
desktop with replay parity against the original"*. Three facts from Phase 2 bound
what that can mean:

| Fact | Source | Consequence |
|---|---|---|
| **Entity velocity is not on the wire.** Delta mask bit `0x10` (3 × `MSG_RS`) has a reader that stores into `baseline[6..8]` and **no writer anywhere in the image**. | `analysis/netcode.md` §6.4 | Velocity **cannot be oracle-checked from a `.DEM` recording or from any captured network stream.** It can only be checked against captured *engine state*, i.e. a dumper inside the original. |
| **Divergence between two runs comes from `frametime`, `rand()`, x87 rounding and cell-grid insertion order** — none of which is visible in the protocol. | `PHASE2-FINDINGS.md` §4 | A replay harness must *drive* those four directly. Feeding it a recorded stream is not sufficient; the simulation must be re-run under pinned inputs. |
| **The packet layer is a Huffman byte coder**, tree built from a static `freq[256]`, codewords MSB-first in stream order but packed LSB-first per byte, merge tie-break (`<=` vs `<`) load-bearing across 12 of 256 codewords. | `PHASE2-FINDINGS.md` §4, `analysis/netcode.md` §3 | The **re-encoded wire is a bit-exact oracle**. This is the strongest parity signal available and it does not need engine internals — see §4.3. |

So the honest statement is:

> Parity is demonstrable at three levels — asset parsing (bit-exact), re-encoded
> network output (bit-exact), and simulated engine state (tolerance-bounded). It is
> **not** demonstrable for anything the original never exposes and the port computes
> differently but invisibly, e.g. the internal order of a hash-free linear scan that
> never affects an observable. The harness is built to *catch* divergence, not to
> certify its absence.

---

## 2. Oracle sources

| Oracle | Path (user-supplied) | What it gives | Status |
|---|---|---|---|
| Retail `tnp.exe` | `research/bin/tnp_z_extract/tnp.exe` (1,310,208 B, sha256 `1b67aba5…`) | The subject of the RE; the build a golden trace must declare | present |
| **Demo sibling build** | `research/bin/tnp_demo_extract/tnp.exe` (1,196,032 B, sha256 `c8f95768…`) | Independent build; different size, same formats. Cross-build corroboration so a loader validated only on retail is not falsely confirmed | present |
| Loose demo assets | `data32/tnp/` from `research/artifacts/TNP_DEMO_I.ISO` | 379 `.SFD`, 247 `.TEX`, 2 `.RPC`, 1 `.SEQ`, 2 `.VBM`, 226 `.WAV` — **uncompressed, no VPK, no RLE**. Cleanest format ground truth available | present (ISO extraction, `/tmp/kilo`) |
| Retail VPKs | `TC/TNP.VPK` (2169 entries), `TC/MAPS.VPK` (23) | The shipped, RLE-compressed corpus | present |
| `.DEM` recordings | `TC/DEMO1-3.DEM` (identical copies in `research/bin/tnp_z_extract/demo1-3.dem`, sha256 verified) | Recorded VCR transport stream. **Header only is pinned** — see §4.4 | present |
| Golden `.tnptrace` | to be produced | Entity state, damage, script results per tick | **does not exist yet** |

**No game content is bundled.** Every path above is passed in via `--assets` or read
from the research tree; the harness contains no asset bytes and no hashes of asset
bytes beyond the format constants.

### 2.1 The `.DEM` header, as measured

All three shipped recordings agree byte-for-byte on this skeleton:

```
+0x00  char[8]   "VAMPDEMO"
+0x08  u32       0
+0x0c  u32       0x3f000000  (constant; unexplained)
+0x10  float     duration in seconds (DEMO1 768.5 s, DEMO2 524.2 s, DEMO3 1606.8 s)
+0x14  u32       Unix-style timestamp (DEMO1 0x441e48e5 = 1997-09-09, matches mtime)
+0x18  48 B      zero
+0x48  u32       0x3b (constant across all three; unexplained)
+0x4c  ...       body
```

`check dem` validates this and then **refuses to interpret the body**, emitting a
WARN that says why (§4.4).

---

## 3. Trace format — `.tnptrace`

Machine-readable authority is `parity/trace_format.py`; this is the prose spec.

### 3.1 Container

```
u32     crc32 of everything after this field
Header  160 B, fixed, versioned (§3.2)
meta    metaLen bytes of UTF-8 JSON (free-form, not load-bearing)
body    record_count records, sorted by (tick, kind)
```

CRC32 over the whole payload, not the header: a truncated capture is the most likely
failure mode of a Wine-instrumented dumper, and a header-only check would not catch it.

### 3.2 Header — 160 bytes

Every determinism input that Phase 2 identified as a divergence source is in the
header, so a comparator can *refuse* to compare two traces that were not run under
the same pinned conditions rather than reporting a meaningless diff.

| Off | Size | Field | Why it is here |
|---:|---:|---|---|
| 0 | 8 | magic `"TNPTRACE"` | |
| 8 | 2 | format major | reader **refuses** a major mismatch instead of guessing field layout |
| 10 | 2 | format minor | |
| 12 | 64 | oracle build sha256 | ties the trace to a specific `tnp.exe`; retail vs demo sibling differ |
| 76 | 32 | map name | `BAMC`, `DEMO`, … |
| 108 | 4 | `frametime` (f32) | determinism control 1 (§6.1) |
| 112 | 4 | RNG seed (u32) | determinism control 2 (§6.2) |
| 116 | 4 | x87 FPU control word (i32) | determinism control 3 (§6.3); **raw** x87 word — PC is bits 8-9, RC bits 10-11. `0x037F` = 64-bit/nearest, `0x027F` = 53-bit/nearest, `0x0C7F` = 24-bit/chop. The reader decodes the label from the word; it does not assume one. |
| 120 | 4 | entity stride (i32) | `444` = `0x1bc`. `PC_LoadObject` **logs** the file's `entsize` against this and always strides by 444; it does not assert. |
| 124 | 4 | grid cell size (f32) | `256.0` world units, all three collision grids |
| 128 | 4 | tick count | |
| 132 | 4 | record count | reader verifies the body actually contains this many |
| 136 | 4 | meta JSON length | |
| 140 | 8 | reserved | |
| 148 | 12 | reserved | |

### 3.3 Record framing

```
u8   kind
u8   flags
u32  tick
u32  payloadLen
...  payloadLen bytes
```

`tick` is a monotonic simulation tick, not wall time. Records are sorted by
`(tick, kind)` on write so a diff is reproducible regardless of the order the dumper
observed them in.

### 3.4 Record kinds

**`META` (0x01) — 20 B — one per tick.** The determinism witness.

| field | type | meaning |
|---|---|---|
| `rng_calls` | i32 | how many `rand()` calls this tick |
| `time` | f32 | absolute clock in seconds (the engine's global float clock) |
| `rng_value` | i32 | last `rand()` return this tick, `0` if none |
| `collisions` | i32 | collision records produced this tick |

`rng_calls` is the single most diagnostic field in the format. Phase 2 found **two**
native consumers of `FUN_004aed40` (MSVC `rand`): the `.SEQ` state-start jitter
(`deadline = duration(start)·speed + now + rand()/32767·0.127`, `animation.md` §0.4,
sign corrected by the audit) and `PH_SendStepEvent` (`0x460d80`,
`physics-collision.md:603`), which also calls `FUN_004aed40`. So a *count* difference
means one of those paths fired a different number of times — a logic divergence, not a
rounding one — and it cannot be attributed to animation alone.

**`ENTITY` (0x02) — 50 B — one per live entity per tick.**

| field | type | engine source | note |
|---|---|---|---|
| `ent` | i32 | entity index | |
| `model` | u16 | **unresolved** | delta mask `0x100` reads `actor+0x08`, but `+0x08` is the **frame/class union** (polyobj index vs animation-sequence index, gated by flag `0x8000`, `actor-entity.md`), not a model index. No confirmed model field; do not sample `+0x08` as `model`. |
| `health` | i32 | `actor+0xec` | **not networked** — state-only oracle (`actor-entity.md:97`) |
| `flags` | u32 | `actor+0x11c` | delta mask `0x01000000..0x08000000` |
| `frame` | i32 | **contested** | delta mask `0x2000`. `netcode.md:378,411` reads `actor+0x130` for the wire frame, but `animation.md:252` documents `+0x130` as **actor kind** (the tick advances animation only when `< 5`) and `+0x08` as the current frame. The two Phase 2 notes conflict; the source is **not settled** and must not be asserted. `.SEQ` has **no interpolation**, so a 1-frame slip is a real divergence. |
| `x,y,z` | f32×3 | `actor+0x68/6c/70` | delta mask `0x2/0x4/0x8` |
| `vx,vy,vz` | f32×3 | `actor+0x74/78/7c` | **not on the wire** (§1) |
| `scale_x,scale_y` | f32×2 | `actor+0x124/128` | delta mask `0x1000` |

The `0x100` and `0x2000` wire masks are real fields; the defect is their **source**, not
the mask. Sampling `+0x08` and calling it `model`, or `+0x130` and calling it `frame`,
would let a trace compare equal while the true model/frame diverges — exactly the
field-source error a determinism oracle cannot tolerate. Until the `+0x130`
(`animation.md` kind vs `netcode.md` frame) contradiction is resolved with new
evidence, the dumper must leave `model` and `frame` unresolved rather than pick a winner
by assertion.

`flags` bit `0x0001` (`FLAG_SNAP`) marks a tick where the client snapped position and
zeroed velocity — `netcode.md` §6.5. The comparator uses it to reset drift budgets
(§4.2).

**`DAMAGE` (0x03) — 18 B.** `attacker`, `victim`, `dtype` (the four shipped types:
Fire / Energy / Impact / one more per the Steam guide), `result` (bit0 kill, bit1
absorbed, bit2 resisted), `source`, then `amount` f32 last. Damage resolution is a
pure function of state plus `rand()`, so it is the cleanest place to see a logic
divergence rather than a numeric one.

**`SCRIPT` (0x04) — 20 B.** `entity`, `result_int`, `result_float`, `opcode`,
`service`. `service` indexes the `.RPC` Services table (`PC_LoadObject` FUN_004546c0;
215 services in `DEFAULT.RPC`, 345 in `SCRIPTS.RPC`). `I_RAND` (opcode 135) is the
pcode-visible RNG and must consume the same sequence as the native jitter.

**`GRID` (0x05) — 18 B.** `cx`, `cy`, `grid` (0 = faces, 1 = actors, 2 = polyobjs),
`ordinal` = visit index within the tick. This is the only way to make *iteration
order* observable: the three 256-unit 2-D grids have no BSP, and the Z-sorted
per-cell arrays are binary-searched, so a different insertion order changes which
face wins a collision.

**`WIRE` (0x06) — 6 B + raw.** The message the port *would* have sent, after its own
Huffman encode. `msg_type`, `entity`, `mask`, then the raw bytes. See §4.3.

---

## 4. Comparator policy

Implementation: `parity/comparator.py`. Self-tested by `make selftest`, which
synthesises traces and asserts the comparator separates identical / tolerable /
divergent — so the policy itself is tested, not just asserted.

### 4.1 Three verdicts

| Verdict | Rule |
|---|---|
| **EXACT** | bit-identical |
| **TOLERABLE** | float, within `float_max_ulps` (4) — or `velocity_max_ulps` (8) for velocity |
| **MISMATCH** | anything else, or a drift budget exceeded |

**Integers are always exact and the policy does not expose a knob for them.** That
set is: entity index, model index, health, flag word, animation frame, damage
attacker/victim/type/result, script result int, grid cell/ordinal, and every byte of
a re-encoded wire message.

### 4.2 Floats are compared in ULPs, not with an epsilon

The divergence Phase 2 identified is a *representation* difference: the original is
MSVC 5.0 / x87, where intermediates keep 80-bit precision, while a portable build
will use SSE 32-bit. That error scales with magnitude, so a fixed epsilon is wrong
in both directions — too tight for large coordinates, too loose for small ones.

`classify_float(a, b, max_ulps)` measures distance in **float32** ULPs. Note the
deliberate detail: `math.ulp()` in Python returns the *float64* spacing, which is
2^29 finer; using it would classify a genuine one-ULP float32 difference as
~5×10^8 ULPs and flag every legitimate x87 wobble as a mismatch. The helper computes
the float32 spacing explicitly.

Why 4 ULPs: one multiply-add reassociation can move a result by 1–2 ULPs, and a
position is typically `origin + vel·dt` accumulated, so a handful of operations can
reach 3–4. It is a starting budget, not a measured constant, and it is a policy
field so it can be tightened once real traces exist. **It must never be widened to
make a diff go away** — that is the failure mode this whole harness exists to avoid.

**Drift budgets, carried forward.** Tolerating a small error every tick is not the
same as tolerating unbounded accumulation. Position drift accumulates against
`position_drift_budget` (1.0 world units) and velocity drift against
`velocity_drift_budget` (2.0 units/s). Exceeding a budget is a MISMATCH even though
each individual tick was within ULP tolerance.

**Resync resets the budget.** A `FLAG_SNAP` entity record means the client zeroed
velocity and reseeded its interpolation copies (`netcode.md` §6.5). Downstream of a
snap the two runs are genuinely re-synchronised, so carrying old drift forward would
be wrong. The comparator resets both budgets and counts the resync.

**A global tolerance budget.** More than `max_tolerable` (1000) tolerated comparisons
is itself a FAIL. A run that "passes" by tolerating 400,000 float comparisons is
drifting, not matching.

### 4.3 The wire comparison is the strongest check, and it is bit-exact

`WIRE` records hold the message the port encoded. Because the Huffman tree is built
from a **static** `freq[256]` table that both peers agree on without negotiation, and
because the merge tie-break asymmetry is load-bearing (flipping `<=` vs `<` changes
12 of 256 codewords), a correct port re-encodes to **identical bytes**. Any
difference is unambiguous: no tolerance, no ULP argument, no drift budget.

This is also the check that bounds what the tolerance policy is hiding. If the state
comparison tolerates a 4-ULP wobble but the wobble crosses an origin-threshold
comparison (`abs(a − baseline) > DAT_006c19cc`) or a quantised field
(`MSG_WFrac8`, `MSG_WRatio8(f, 16.0)`), the *wire* bytes differ and the harness
catches it. **Quantisation boundaries are exactly where "small numeric drift" becomes
an observable divergence**, and the wire check is what makes that visible.

Conversely: a wire match does **not** prove state parity, because velocity, health
and much of the flag word never reach the wire. Both checks are needed.

### 4.4 What is *not* pinned, and is therefore reported as WARN, not FAIL

Being explicit about the gaps, because silently skipping them is how a harness starts
lying:

- **`.DEM` body framing.** The VCR driver (vtable `0x515030`, 2048-byte buffer,
  `GetMaxMessageSize() = 2048`, `GetTimeoutMs() = 1000`) records the Huffman-coded
  transport stream, but neither the block header nor the per-tick framing is
  documented in `netcode.md`. Until it is, `.DEM` files cannot be replayed and the
  harness says so per file rather than guessing.
- **`Entity +0xa4 / +0xa8 / +0xac` axis assignment — RESOLVED.** `analysis/entity-axis.md`
  settles `{+0xa4=yaw, +0xa8=pitch, +0xac=roll}` from the forward-vector construction in
  `PC_Prim_thrustPitch` (`v = (cos a4·cos a8, sin a4·cos a8, sin a8)`), corroborated by the
  writer's mask↔offset pairing. The ENTITY record now carries `yaw, pitch, roll`
  (`trace_format.py`, 62 B payload). `netcode.md` had yaw/roll transposed and is corrected.

### 4.5 Divergence classification

The first mismatch is tagged with a best-fit class, so the output points at a cause:

| class | trigger | what to look at |
|---|---|---|
| `RNG_SEQUENCE` | `rng_calls` or `rng_value` differs | §6.2 — MSVC `rand()` not reproduced, or a path fired a different number of times |
| `FRAMETIME` | `time` differs, or tick sets differ | §6.1 — frame clock not pinned |
| `GRID_ORDER` | `GRID` cell/ordinal differs | §6.4 — cell walk or per-cell insertion order |
| `X87_ROUNDING` | float beyond ULP budget | §6.3 — control word, or SSE used where x87 was required |
| `SCRIPT_LOGIC` | pcode result differs | interpreter or native-prim divergence |
| `WIRE_FRAMING` | re-encoded bytes differ | Huffman table, tie-break, or bit packing |

---

## 5. Asset-load validation suite — executable today

`parity/asset_checks.py`. Each check re-derives a Phase 2 result from the shipped
data, so a regression in a reimplemented loader is a FAIL rather than a wrong pixel.
Every check reports a **population** (`n/n`), never a bare pass, because "0 files
scanned" otherwise looks identical to success.

| check | assertion | Phase 2 oracle | runs today |
|---|---|---|---|
| `vpk` | 48 B header, `0x1A`+`"VPK"` marker, major 1, `dirPos+dirLen == filesize`, `dirLen % 64 == 0`, all records in range, compressed set ⊆ {SFD, TEX} | `formats/validation.md` §1.1–1.3 | **yes** — 2169 + 23 entries |
| `rle` | every `compresstype==1` blob decodes to its declared size and the next byte is `0x97` | `validation.md` §1.4 — 1184/1184 | **yes** |
| `tex` | `rmiptex_t`: `texOfs[0]==20`, `texOfs[i+1]==texOfs[i]+size_i`, mip3 ends at EOF | `validation.md` §5.1, `tex.md` — 1033/1033 retail, 247/247 demo | **yes** |
| `sfd` | `offsets[0]==4+4n`, `offsets[i+1]==offsets[i]+8+w·h`, last frame ends at EOF | `sfd.md`, `demo-samples.md` §1 — 379/379 demo | **yes** |
| `seq` | `.seq` v4; all four tables tile to the next table's offset and the anim table lands on EOF; 999 ascending starts tile all 3922 frames; **every frame visited exactly once across the 999 chains (partition)**; runtime 206 loops / 793 one-shots | `seq.md` — retail 397/464/999/3922 | **yes** |
| `rpc` | `RCC-OBJ\0`; major **must** be 2 (hard error in engine); minor 17 exact, else warn; `infoTableOffset` in range; **full six-sub-table + tail walk lands exactly on EOF (FAIL on a short walk)** | `rcc-pcode.md`, `scripting.md` §2.2 | **yes** |
| `vbm` | `"VBM "` magic, v10.5, header `fileSize == actual`, `collDataOffset == -1` | `validation.md` §2.1 — 23/23 | **yes** (header only) |
| `dem` | `VAMPDEMO` header, plausible duration, constant tag | §2.1 above | **header only**; body pending |

### 5.1 Two findings this harness produced while being built

Both are recorded because they change how the shipped data must be read.

1. **The RLE decoder loop is driven by the output cursor, not the input cursor.**
   It takes tokens until the declared size is reached, *then* requires the next
   input byte to be `0x97` (`research/notes/formats/rle-codec.md`, section 4). A decoder that scans input bytes until it sees `0x97`
   decodes past the terminator into whatever follows and silently returns the wrong
   length — it produced 213 bogus `.TEX` tiling failures before this was
   understood. Any port that reimplements `CCompressor_Decompress` must reproduce the
   output-driven loop and the post-loop terminator test.
2. **`.SEQ` animation chains partition the frames exactly, and a frame whose `next`
   equals its own index is a self-link, not a cycle.** The frame record's next-link is
   at `+12` (`+20` is render flags). Full traversal from each of the 999 starts — using
   the engine's own termination test `next < 1` (`animation.md:285`, so both `-1` and
   `0` stop) and stopping when a chain returns to its own start — visits each of the
   3922 frames **exactly once**: zero orphans, zero sharing. The chains are therefore
   **disjoint and covering**, i.e. a partition. The earlier claim that "chains run past
   the next animation's start / are not disjoint" is **false**: a chain that ran past
   the next start would visit that start frame twice, contradicting the exact-once
   traversal. Runtime classification is **206 loops / 793 one-shots**; the structural
   self-link count is 207 (frames 0, 1582, 3316), but the engine treats frame 0's
   self-link as termination (`next < 1`), so it is a one-shot at runtime. A validator
   that treats chains as overlapping, or that counts frame 0's self-link as a loop,
   misreports the data.

### 5.2 Deliberate negative behaviour

Pointing the suite at `unpacked/TNP` — the earlier extraction, which wrote the 1184
compressed entries as **raw RLE blobs** (`validation.md` §1.5) — produces a specific
diagnosis ("this file is an undecompressed VPK RLE blob, not an asset") rather than a
wall of nonsense tiling failures. That is a supported input, not user error, and the
suite is expected to say so.

---

## 6. Determinism controls — what must be pinned for a replay to mean anything

A replay is only meaningful if every input the simulation consumes is pinned. These
are the four Phase 2 identified, plus the ones that follow from them.

### 6.1 Frame delta time

`frametime` must be a fixed constant, not wall-clock-derived. The engine keeps a
global float clock in seconds and `SEQ_SetState` schedules
`deadline = duration(startFrame)·speed + now + jitter` against it
(`animation.md` §0.4, §7). A wall-clock `dt` makes every deadline differ.

**Control:** the harness supplies `dt`; the port must accept an injected clock and
never call a wall timer in simulation code. Recorded in the trace header and echoed
per tick in `META.time`, so a violation is visible rather than inferred.

### 6.2 RNG

The engine uses **MSVC CRT `rand()`** (`FUN_004aed40`), consumed as `rand()/32767`.
That is the MSVC linear congruential generator:

```
seed = (seed * 214013 + 2531011) & 0xFFFFFFFF
return (seed >> 16) & 0x7FFF
```

glibc `rand()` is a completely different generator, so a portable build that calls
libc `rand()` diverges at the first jittered animation start. `I_RAND` (pcode opcode
135) must consume the **same** sequence, not a second one.

**Control:** one generator instance, seeded from the trace header, stepped only by
the engine. `META.rng_calls` and `META.rng_value` make the sequence observable, so a
count mismatch is distinguishable from a value mismatch — the former is a logic
divergence, the latter a generator divergence.

### 6.3 x87 rounding and precision

The original is MSVC 5.0: floating point is x87, intermediates keep 80-bit
precision, and the FPU control word matters. Phase 2 established that the 24-bit/chop
bracket inside `FUN_00486670` covers BSP→entity→sprite→translucent→player-overlay
only, and **restores 64-bit mantissa / round-to-nearest** — so menu and overlay
drawing, which happens outside the bracket, runs 64-bit/nearest.

The control word is the **raw** x87 word: precision control is bits 8-9 and rounding
control is bits 10-11. The relevant raw values are `0x037F` = 64-bit/nearest (the
outside-bracket mode), `0x027F` = **53-bit**/nearest (a common mislabel — it is *not*
64-bit), and `0x0C7F` = 24-bit/chop (the bracket's mode). The MSVC `_control87`
abstract masks (`_MCW_PC = 0x30000`, `_PC_24 = 0x20000`, `_MCW_RC = 0x300`,
`_RC_CHOP = 0x300`) are a different number space and must not be handed to `fldcw`.

**Control:**
- pin the control word to `0x037F` (64-bit mantissa, round-to-nearest, all exceptions
  masked) outside the bracket, and reproduce the bracket's 24-bit/chop setting
  (`0x0C7F`, i.e. `(saved & ~0x0F00) | 0x0C00`) inside it;
- compile the port with x87, not SSE, for any code path that must be bit-comparable
  (`-mfpmath=387`, or the platform's equivalent). On a target with no x87 (3DS) exact
  parity with the original is **not achievable** and the tolerance policy is what
  remains — this must be stated in the conformance report, not discovered later;
- record the control word in the trace header; the comparator refuses to compare
  traces with different control words.

### 6.4 Collision-grid iteration order

Three parallel 256-unit 2-D cell grids (faces / actors / polyobjs), no BSP. Each
face-grid cell holds a Z-sorted array of 20-byte records with a running floor height,
binary-searched by `Grid_BisectByZ` / `PH_BisectFaceMaxZ`.

**Control:**
- walk cells in a fixed order over the inclusive cell range returned by
  `Grid_CellRangeForSphere` / `PH_CellRangeFromSweep` / `PH_CellRangeFromSegment`;
- preserve **insertion order** within a cell's list — the Z-sort is built by
  insertion, so a different insertion order yields a different bisect result and
  therefore a different winning face;
- reproduce the collision-record ring exactly: 256 records / 256 slots, `& 0xff`, and
  its **silent drop at 256 deep** (`PHASE2-FINDINGS.md` §6). A port that grows the
  ring or errors instead of dropping will resolve collisions differently at depth.
  Fix it behind a flag, not silently.

`GRID` records make the order observable. Without them, a grid-order divergence
surfaces only as an unexplained position mismatch several ticks later.

### 6.5 Secondary controls that also must be pinned

| control | why |
|---|---|
| entity iteration order | must be by entity index; the engine's lookup is a linear scan, not a hash |
| animation-frame source cvar | delta mask `0x2000` uses `DAT_006c18cc == 0 ? actor[+0x130] : (int)realtime` — a cvar selects animation-frame vs wall-clock, and wall-clock is unpinnable |
| origin threshold `DAT_006c19cc` | cvar-driven epsilon deciding whether origin is sent; a different value changes the wire |
| all cvars and config | configs are literal-path disk files (`DISK_AllocLoad(…,0)`, `userdef.cfg` raw `fopen`), substitution is `%%name` — the harness must supply a pinned config, not the user's |
| Huffman frequency table | static `freq[256]` at `0x513ee0`; the port must build the tree from the same table with the same `<=` tie-break |
| lightmap scroll offsets | deterministic `((int)(W·face[0x40])+64000)%W`, **not** `qrand` — do not "modernise" this into a random offset |

---

## 7. Replay pipeline — designed, pending an engine build

```
                    ┌─ original tnp.exe under Wine ─┐
 pinned inputs ───► │  dumper hook (C, in-engine)   │──► golden .tnptrace
 (dt, seed, cw,     └───────────────────────────────┘
  config, map)              │
                            ▼
                    ┌─ port build (same inputs) ──┐
 pinned inputs ───► │  same dumper hook           │──► candidate .tnptrace
                    └───────────────────────────────┘
                            │
                            ▼
              parity trace-diff golden.tnptrace candidate.tnptrace
```

What must exist before this runs, none of which is in this lane:

1. **A dumper hook in the original.** A Wine-runnable `tnp.exe` with a patch point
   after the tick's simulation step that serialises the §3.4 records. Needs the
   entity array base, the `444`-byte stride, and the three grid heads — all known
   addresses, but the hook itself is engine work.
2. **The same hook in the port**, writing the identical format.
3. **`.DEM` body framing** (§4.4), if the recordings rather than fresh captures are
   to drive the replay.
4. **A pinned config** so cvars are identical across the two runs.

Until those exist, `parity trace-diff` is exercised on synthetic traces by
`make selftest`, which proves the format round-trips and the policy discriminates.
It does **not** prove anything about the engine, and is not presented as doing so.

---

## 8. What parity can and cannot be claimed

**Can be demonstrated, today:**
- every shipped asset class parses per its documented layout, on both the retail VPK
  corpus and the independent loose demo corpus;
- the RLE decoder is byte-faithful to `CCompressor_Decompress`;
- the trace format round-trips and the comparator distinguishes identical, tolerable
  and divergent runs (synthetic).

**Can be demonstrated once the dumper exists:**
- bit-exact re-encoded network output for a pinned replay;
- entity position, model, frame, flags, health and damage resolution within the
  stated ULP and drift budgets;
- RNG sequence identity and collision-grid visit order.

**Cannot be demonstrated:**
- **velocity from any recorded stream.** It is not on the wire. It is checkable only
  against captured engine state, and only while the two runs remain in the same
  determinism regime.
- **anything the original exposes nowhere.** Internal ordering that never reaches an
  observable is unobservable by construction.
- **bit-exact floating point on a target without x87.** On 3DS the best available is
  bounded drift, and the conformance report must say so per level.
- **"no divergence exists"** in general. The harness is a divergence *detector*. A
  clean run means "no divergence found by these checks on this input", which is the
  strongest honest claim available.

---

## 9. Known limitations of this slice

- `vbm` validates the header only. Full 13-section tiling (the decisive test of the
  variable-length face record, `validation.md` §2.2) is not reimplemented here; the
  asset lane owns the VBM loader and this check should be extended once it lands.
- `rpc` validates the header and walks all six sub-tables plus the
  `entsize`/globals/strings tail to EOF (`scripting.md` §2.2); a short walk is a FAIL.
  The `globalCount` field is a count, not a separately stored record table.
- No `.WAV` / `.MDS` / `.PAL` / `.LMP` / `.TBL` checks. They are trivially sized or
  RIFF-tagged and lower value than the ones implemented; adding them is mechanical.
- The ULP and drift budgets are reasoned, not measured. They must be recalibrated
  against the first real golden trace, and the recalibration recorded here.
- `.DEM` header fields `+0x0c` (`0x3f000000`) and `+0x48` (`0x3b`) are observed
  constants with no explanation. The check asserts them and does not interpret them.
