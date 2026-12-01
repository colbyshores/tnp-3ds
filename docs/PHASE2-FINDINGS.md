# Phase 2 findings — Take No Prisoners

**Status: Phase 2 complete (2026-11-30).** Phase 3 (portable reimplementation) is unblocked; licensing
posture is GPL v2 (`PROJECT-SPEC.md §3.1.1`). This document is the durable summary a Phase 3 engineer
reads first. It is not a substitute for the per-subsystem notes; it records what was measured, what the
audits changed, and what will break a port if ignored.

---

## 1. What the binary is

Retail `tnp.exe` — 1,310,208 B, SHA-256 `1b67aba5…af92b`, PE, MSVC 5.0, Win32. *Vampire* engine: a heavily
modified Quake 1 lineage, written in **C** (57 RTTI classes, all of them CRT/STL — zero engine classes).

- **4104** functions in the working set; **54.7 %** is MSVC CRT/STL/OS thunk code (2193 functions,
  291,094 B) and is excluded from the naming target.
- Non-library functions: **1919**.
- Engine band heuristic: `[0x414000, 0x4aa000)` — outside it is CRT prologue/epilogue.

---

## 2. Exit criteria (measured, not asserted)

| # | Criterion | Result |
|---|---|---|
| 1 | All subsystems documented + independently audited | ✅ 13 subsystems, each with a `verification/*.md` pass |
| 2 | No unexplained function on a hot path from `WinMain` | ✅ **0** unnamed engine functions (704 engine functions reachable) |
| 3 | ≥50 % of non-library functions named with evidence | ✅ **1328 / 1919 = 69.2 %** |
| 4 | Every runtime struct backed by a loader/writer | ⚠️ tick-with-caveat — see §7 |
| 5 | pcode opcode table enumerated and matched | ✅ 138 dispatch targets; binary mnemonic table matches `rccobj.h` 137/137 |

---

## 3. Name ledger

`research/notes/names/*.csv`, 15 files:

- **1316 live rows**, **499 `V`** / **817 `G`**, **80 `SUPERSEDED_*`** kept for provenance.
- Distinct addresses **1316**, distinct names **1316** — a clean bijection.
- Of the 1316 addresses, **1310 were applied as Ghidra function renames, 6 are ledger-only labels**
  (four physics boundary holes + two missed pcode-prim entries). Do not describe 1316 as "1316 renames".
- Validator (`/tmp/kilo/validate_names.py`) enforces three rules: address→many-names, name→many-addresses,
  duplicate `(addr,name)`. All three pass.

**The `V` bar** (`DEDUP.md`) — a `V` must name its tier:
1. unique embedded string naming only this function;
2. a **binding site** (`PC_RegisterPrim`, `CON_AddCommand`) attaching a name to this exact address, plus a
   consistent body;
3. shared family string **where the body independently pins identity**;
4. everything else → `G`.

---

## 4. Port-critical findings (ignore these and the port silently diverges)

These are the corrections that cost the most during Phase 2 — each is a place where the obvious reading was
wrong.

| Area | Finding |
|---|---|
| **Netcode determinism** | Entity **velocity is not on the wire** — the `+0x10` reader has no writer. Divergence between peers comes from `frametime`, `rand()`, x87 rounding and cell-grid insertion order, none of which is visible in the protocol. A replay-parity harness must control those directly. |
| **Huffman framing** | The packet layer is a Huffman byte coder, not Quake's bit buffer. `freq[256]` at `0x513ee0` sums to 0.99999995, Kraft sum exactly 1.0, max depth 10. The merge tie-break asymmetry (`<=` vs `<`) is **load-bearing**: flipping it changes 12 of 256 codewords. Codewords are emitted MSB-first in stream order but **packed LSB-first per byte**. |
| **x87 rounding** | The 24-bit/chop bracket covers BSP→entity→sprite→translucent→player-overlay only, inside `FUN_00486670`; it restores `0` = **64-bit/nearest**. **Menu and overlay drawing happens outside the bracket** and is therefore 64-bit round-nearest. |
| **Lightmaps** | Surface size is **per-face** (`face+0x3a`/`+0x3c`), **never** texture/16 — across 206,990 faces only 1.88 % match texture/16 on both axes. Texture scroll offsets are **deterministic** (`((int)(W·face[0x40])+64000)%W`), not `qrand`. |
| **Baked lighting** | Survives for **world faces only**; sprites compute a per-object colormap row. The 64×256 colormap table (`DAT_006b8460`) stays live at runtime for sprites. `DAT_006b7e50` is `transtbl.lmp`. |
| **Tex tint** | Sprite tint index is `actor+0x2d`, not an `rface_t` field. Only slots 3=`char`, 4=`black1`, 8=`goldtst`, 9=`redtint` are pinned. |
| **Collision** | No BSP for collision. Three parallel **256-unit 2-D cell grids** (faces / actors / polyobjs), confirmed against the map notes. |
| **Console config** | Configs are **literal-path disk files**, not VPK-mounted (`exec` uses `DISK_AllocLoad(…,0)`; `userdef.cfg` is raw `fopen`). Substitution is **`%%name`**, not `$name`. |
| **`sb_` prefix** | `sb_` = **statbar**, not sound buffer. `sb_speed` scales nine statbar overlays. |

---

## 5. Subsystem notes (all audited, all corrected)

| Subsystem | Note | Audit shape |
|---|---|---|
| Resource / VPK | `analysis/resource-layer.md` | 48 B VPK header, 64 B index (name[55]), RLE only for `.SFD`/`.TEX` |
| Zone allocator | `analysis/foundation.md` | `MM_MallocFromZone 0x440140`; `MemBlock` 0x28 header, `name[0]` doubles as state |
| Map / geometry | `analysis/map-geometry.md` | VBM 108 B header; 444-byte faces; no collision BSP |
| Renderer | `analysis/renderer.md` | x87 bracket scope; `R_RenderFrame 0x486670`; span drawers |
| Scripting / entity | `analysis/scripting.md`, `analysis/actor-entity.md` | `.RPC` lands on EOF exactly; 138 targets = `I_*`; 230 prims; 512×444 entities |
| Netcode | `analysis/netcode.md` | Huffman; 18-slot vtable, 3 drivers; 25-retry disconnect |
| Textures | `analysis/textures.md` | `.TEX` 1033/1033 tile; per-face lightmaps |
| Animation | `analysis/animation.md` | `.SEQ` v4; 397/464/999/3922 retail; jitter `+rand/32767·0.127` |
| Audio | `analysis/audio-subsystem.md` | mixer attenuation/pan/cap; DirectX claim withdrawn |
| Console / config | `analysis/console-config.md` | 25 bit-0 deferred commands; no single cvar funnel; `CON_Printf` |
| Menu / UI | `analysis/menu-ui.md` | 17 static `menu_t` stride 0x1FD8; `.MNU` unused (0 files ship); console/chat key grab |
| Physics / collision | `analysis/physics-collision.md` | 3 move modes; 420-byte move block; slide model |
| Foundation / types | `analysis/foundation.md`, `types/engine-types.h` | 40 structs |

---

## 6. Defects in the original (fix behind flags in the port)

- **`PH_FixedStackPush` `0x463360`** logs `"fixedStack: Stack overflow"` then writes at
  `count == capacity` and increments. **Real but unreachable** — the stack is cleared each `0x461700`
  iteration; worst case ≈14 pushes against 256. Latent defect, not a live hazard.
- **Collision-record ring**: exactly 256 records/256 slots, so `& 0xff` is correct, but at 256-deep it
  **exhausts silently** and drops collisions; `DAT_0052e624` is write-only.
- **Two 16-bit `.WAV` files** against an 8-bit-hardcoded loader.
- **Dead header fields** `lightMapOffset` / `collDataOffset`.
- **`OVL_SortList`** copies into `local_c8[50]` unchecked — a stack overflow if exceeded, though only
  **34 distinct overlays** ship, so it is unreachable.

---

## 7. Open items carried into Phase 3

- **Type library has no netcode structs.** ≥6 concrete message structs + 2 wire headers + a transport
  vtable live only in `netcode.md`. Blocks a faithful multiplayer port.
- **`Entity` axis — RESOLVED 2026-12-01.** `{+0xa4=yaw, +0xa8=pitch, +0xac=roll}`, proven by the
  forward-vector construction in `PC_Prim_thrustPitch` (`analysis/entity-axis.md`). `netcode.md` had yaw/roll
  transposed and is corrected; the trace format now carries orientation.
- **Struct criterion is tick-with-caveat.** All 40 structs cite a named loader/writer, but three field
  claims were refuted on re-check (see `types/backing-audit.md` "Verification outcome") and two structs are
  size-only.
- **Entity residual fields** are recoverable only by cross-referencing the `.OBJ` `Nats` table against the
  interpreter's member-index dispatch — pcode addresses entity fields by bytecode offset.

---

## 8. Method — what the verification actually caught

Every subsystem note was drafted by one model and audited by a **different** model. That is the whole
reason this document exists: drafted work contained real, load-bearing errors that only an independent pass
surfaced.

Concrete meta-lessons, all from this project:

1. **A signature is not an identity.** `VP_DimmerSetIntensity` was assigned to a function whose `byte *`
  parameter *looked* like the pcode native. It was dead code — zero callers, zero references. The live
  native took an `int` index. Check the registration table and the caller count.
2. **Write the grade bar down once.** Two incompatible `V` standards coexisted until `SC_GetFloat` (`V`)
  and `SC_ExpectFloat` (`G`) were found on the *same* literal.
3. **A name that encodes position is not a name.** 591 rows named by table slot or address
  (`SB_DrawSlotNN`, `PREFIX_sub_<addr>`) were excluded from the ledger; a wrong prefix is worse than `FUN_`.
4. **Drafters' chat summaries drift from their artifacts.** Three lanes in one sprint each reported rosier
   numbers than their own tables. Read the file, not the report.
5. **Audit citations rot.** Two headline proofs cited line numbers that pointed into a *different*
   function. Verify the citation lands where it claims.
6. **A different model buys independence, not superiority.** The verifier was wrong at least once per
   round; its findings still have to be checked. That is not a flaw in the policy — it is why the policy is
   "verify", not "defer".

---

## 9. Artifact index

- `docs/PROJECT-SPEC.md` — the 4-phase plan; §3.1.1 licensing decision.
- `docs/PHASE2-TRACKER.md` — running log and exit-criteria boxes.
- `research/notes/analysis/*.md` — 13 subsystem notes.
- `research/notes/verification/*.md` — 14 independent audits, including `coordinator-review.md` and
  `corrections-audit.md` which audited the coordinator's own work.
- `research/notes/names/*.csv` + `DEDUP.md` — the ledger and its rulings.
- `research/notes/types/engine-types.h`, `types/backing-audit.md` — the type library.
- `research/notes/analysis/coverage-unresolved.txt` — the 591 classified-but-unnamed functions.
