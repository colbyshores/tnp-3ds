# Physics / collision audit (subsystem 13) — independent verification of `analysis/physics-collision.md`

**Verifier:** independent, read-only. **Target draft:** `research/notes/analysis/physics-collision.md`
(13 sections, 2026-11-30). **Names audited:** `research/notes/names/physics.csv` (74 rows), cross-checked
against `names/map.csv`.

**Evidence:** the read-only snapshot `~/tools/ws/tnp_snapshot_v2/decomp/` (`tnp_decompiled.c`,
`functions.csv`, `calls.txt`, `strings.txt`, `fixups.txt`, `data_symbols.txt`), plus `objdump -D -M intel`
on the retail image `research/bin/tnp_z_extract/tnp.exe` (image base `0x400000`) for the four small gaps the
decompiler lost. No write to `/mnt/nas/Vaults`, no access to `~/tools/ws/tnp_analysis`.

**Rule applied:** a claim is *upheld* only if the cited evidence supports it **as written**. A true
conclusion reached by a wrong mechanism is *refuted*; a mixed claim is *partly upheld* only when distinct
sub-parts are separately true. "Plausible" is not upheld.

**Scope note on `functions.csv`:** the snapshot's function table is **not a complete census**. It has live
code in `0x45e3d3–0x45e42f` and `0x464f6c–0x465080` that it does not enumerate, including the allocator the
draft said was absent. This matters directly to the boundary count (§2).

---

## 0. Verdict table

Verdicts: **U** = upheld, **P** = partly upheld (some sub-parts true, at least one false), **R** = refuted.

| # | Claim as filed | Decisive evidence | Verdict |
|--:|---|---|---|
| 1 | Module is a Quake-lineage swept-hull mover; no inertia tensor / impulse solver / contact manifold | no such structures exist in the 74 rows; every entry is sweep → plane clip → slide; `0x460eb0`/`0x4612c0`/`0x461700` bodies | **U** |
| 2 | Exactly three move modes, dispatched by a 62-byte switch at `PH_DispatchMoveMode 0x4627a0` on `block+0x00` | `0x4627a0` decomp 89240: `if (*p==0) 0x464310; else if (*p==1) 0x461700; else if (*p==2) 0x467c20; return 1`; size 62 | **U** |
| 3 | The dispatcher has **17** callers | `functions.csv`: `callers=18`; `calls.txt` unique callers of `0x4627a0` = 18 | **R** |
| 4 | Mode 0 = single-slide `0x464310`, mode 1 = iterating slide `0x461700`, mode 2 = polyobj push `0x467c20`; mode 2 always returns 1 | `0x4627a0`; `0x464310` (2 callers); `0x467c20` returns 1 from its dispatch arm | **U** |
| 5 | Collision geometry is **three parallel 2-D cell grids**, 256 world units, not a BSP | face grid `DAT_006b5d84` counts / `0x6b5dac` records / `0x6b5da4` presence; actor grid `DAT_005245d4` (`0x402980` indexes `(x-origin)*1/256`); polyobj grid `DAT_005245d8`; `0x46dc00` scales by `0x0.00390625 = 1/256`; dims `0x6b5d54 × 0x6b5d98`, origin `0x6b5dc0/dc4` | **U** |
| 6 | No BSP traversal in the collision path | the only `"BSPnodes"` allocation is `ParseVBMFile` `0x493f00` → `DAT_006b5d94`, a per-cell `0x5c`-byte draw record consumed only by `0x4827xx–0x482axx`; no collision function reads `0x6b5d94` | **U** |
| 7 | Boundary is **74 functions / 43,823 bytes** | physics.csv has 74 rows; `functions.csv` sizes sum to **43,823** (verified) | **U** |
| 8 | Three fixed-capacity pools degrade badly and one corrupts the heap | fixed stack (`0x463360`) and actor-face pool (`0x463690`) behaviours are real; the third ("ring") claim is refuted, §6.2 | **P** |
| 9 | `ph_playerbreak` is a dead cvar (registered/clamped, never read) | registered `0x4631f0` at `0x6d3e80`; clamp only; value cell `0x6d3e8c` has **zero** reads in the image | **U** |
| 10 | `a_momentummax` is dead | registered `0x401170` at `0x6e9600`; value cell `0x6e960c` has **zero** reads | **U** |
| 11 | `PH_SL_Alloc` exists at `0x516de0` between `Key not found\n` (`0x516dd0`) and `SendCollisionMessages: Invalid event type\n` (`0x516dec`) | `strings.txt` 1655; addresses confirmed | **U** |
| 12 | `PH_SL_Alloc` has **no cross-reference in the decompiled C**, and the "unreferenced" inference | the decompiled-C statement is true; the inference is false: `fixups.txt` 12478 `0x45e3f8 → 0x516de0` is a real `push 0x516de0` at `0x45e3f7` | **P** (see §1.1) |
| 13 | The only `PH_`-prefixed runtime string is `"PH_CollisionFace - null face\n"` | `PH_SL_Alloc` is also a `PH_` string in `.rdata`, referenced by code at `0x45e3f0` (dead allocator); the draft itself treats it as a string anchor in §0.7 | **R** |
| 14 | `"PH_CollisionFace - null face\n"` is referenced by exactly four functions: `0x45ea00, 0x460eb0, 0x4612c0, 0x461700` | `fixups.txt` 12523/12641/12671/12702/12744; five refs, four distinct functions (`0x461700` twice) | **U** |
| 15 | `0x4631f0` is the module init: called once from `VP_Init 0x4812e0`, sole initialiser of the record ring, sole caller of `PH_InitSqrtTable`, sole registrant of the three `ph_*` cvars | `calls.txt`: `0x4812e0 → 0x4631f0` (1); `0x4631f0 → 0x46d090`, `0x463b50`; three `CON` registrations in body | **U** |
| 16 | `FUN_0048bd30` is correctly **excluded** from physics | no collision semantics; it is a particle/effect list updater (see #17) | **U** |
| 17 | `FUN_0048bd30` is `HUD_ComposeFrame`, "already named `V` in `names/renderer.csv`", composes the HUD | body walks particle list `DAT_00691578/74`, `switch` on effect ids `10, 0x29, 0x2a, 0x30`, calls `0x48bb00` (node alloc) and `0x4aed40` per particle; `renderer.csv` grades it **G**, not V. It is `FX_UpdateParticles`-class, not HUD | **R** |
| 18 | Inclusion rule (a)–(e): collision detection, clip arithmetic, movement resolution, record/event pipeline, dedicated pools | rule itself is coherent and matches most members | **U** |
| 19 | Group census sums: sweep 16/15,848, clip 11/9,198, init 9/665, events 7/1,573, records 6/671, move 6/12,361, hull 6/1,903, moveblock 4/1,345, scratch 4/1,309, grid 3/1,246, friction 2/236 | CSV `group=` tags give sweep 13,831; clip 9,148; init 695; events 1,253; move 12,401; hull 1,688 (others match). The draft table sums to **46,355**, not 43,823 | **R** |
| 20 | `0x4615e0` (283 B) is not collision and is properly excluded | body iterates a face's edge-plane list after `PH_PushFace`, returns the nearest edge distance/impact angle; sole caller is `0x461700` (mode 1); calls `0x46dab0`/`0x46db10`. It is face-clip arithmetic, rule (b) | **R** |
| 21 | `0x45f6c0` (238 B) is not collision / not mentioned | cylinder-vs-cylinder actor push-out (`block+0x34/+0x38/+4/+8` vs actor `+0x68..+0x70,+0xdc,+0xe0`); sole caller `0x45fb00` (`PH_TraceAny`); rule (a) | **R** |
| 22 | `0x4652e0` (191 B) and `0x467430` (539 B) are not collision / not mentioned | ray-plane intersection and point-in-polygon respectively; each has exactly one caller, `0x465f40` (`PH_ClipToConvexFace`); rule (b) | **R** |
| 23 | `0x46e0f0` (581 B) is a pcode prim wrapper that "builds a move block, calls physics, frees the chain" | body projects velocity onto a face plane (`FUN_00483ac0`, `FUN_0046d6a0`, `FUN_00465eb0`) and writes velocity back; it builds no move block and never calls `0x4627a0`. Rule (c) | **R** |
| 24 | `0x43e510` is "shared vector/plane math" | `objdump 0x43e510`: `fistp qword [0x4f0f4c]; mov eax; mov edx; ret` = MSVC CRT `__ftol` (399 callers, 18 B) | **R** (settled finding) |
| 25 | `0x4ad270` is "shared vector/plane math" | `objdump 0x4ad270`: CRT double special-case/floor helper (checks exponent `0x7ff0`, calls `0x4b3530/0x4b33a0`), 22 callers | **R** (CRT, not engine geometry) |
| 26 | `0x43e6e0` (vector length) has 13 owned callers | ownedcallers in `calls.txt` = **15** | **R** |
| 27 | The move block is a **412-byte (0x1a4)** stack record | `0x1a4` = **420**, not 412; `0x461700` copies `0x69` dwords = 105×4 = 420 B; `0x46d150` highest write is `param_2[0x68]` = `+0x1a0` (last dword of a 420-B record) | **R** |
| 28 | 0x1a4 is "independently confirmed by the pcode prims, which all declare `local_1a4[13]`" | `local_1a4[13]` is a 52-byte decompiler local, not the block; it does not confirm anything. The `0x69`-dword copy does | **R** |
| 29 | `+0x00` mode | `0x46d150` writes `*p = 1` or `2`; dispatcher reads it | **U** |
| 30 | `+0x04..+0x0c` origin from entity `+0x68..+0x70` | `0x46d150` `param_2[1..3] = entity+0x68/6c/70` | **U** |
| 31 | `+0x10..+0x18` velocity from entity `+0x74..+0x7c` | `param_2[4..6]` | **U** |
| 32 | `+0x1c..+0x24` delta from entity `+0x80..+0x8c` | `param_2[7..9] = entity+0x74/78/7c * frametime`; entity `+0x80` is a separate accumulator, not the delta source | **R** |
| 33 | `+0x34/+0x38` radius/height from `+0xdc/+0xe0` | `param_2[0xd]/[0xe]` | **U** |
| 34 | `+0x3c` step height, "entity flag-derived" | `param_2[0xf] = entity+0x16c`, a float copied verbatim, not derived from flags; it is used as an extra Z extent of the horizontal sweep box, not a step threshold | **R** |
| 35 | `+0x40` entity index = `(actor - DAT_005245d0)/0x1bc` | `param_2[0x10] = entity+0x24`; `actor-entity.md` `+0x24` = spawner index. It is the mover's **spawner/owner** index, not self | **R** |
| 36 | `+0x44/+0x48` flag words from `+0x11c/+0x120` | `param_2[0x11]/[0x12]` | **U** |
| 37 | `+0x4c` sweep mask: `1` faces, `2` actors, `4` polyobjs, `0x800` suppress messages, "derived in `PH_BuildMoveBlock`" | `0x46d150` default **7**, sets `0x20/0x10/8/0x80/0x400/0x200` from flags; it never sets `0x800`. `0x46d380` (delta path) sets `0x801`/`0x811`. The 1/2/4 and 0x800 meanings are correct; the derivation is not | **P** |
| 38 | `+0x50` entity index ("second copy", used by `PH_SweepCellActors` self-test) | `param_2[0x14] = FUN_00401330(entity)` = **the** mover index; `0x45fb00`/`0x45fec0` compare it to candidate `+0x24`; `+0x40` is used to skip the mover's parent/siblings; "second copy" and "self-test" are wrong | **P** |
| 39 | `+0x58..+0x60` slide delta | written by `0x460eb0`; read by `0x464310` | **U** |
| 40 | `+0x64..+0x63` trace slot A (80 B) | range is a typo; slot starts `+0x64`, ends `+0xb3`; size 80 B confirmed by `0x45fb00`/`0x45fec0` `0x14`-dword copies | **P** |
| 41 | `+0x80` remaining-delta fraction | `0x464420` sets it to the **length of the clamped delta** (`fVar19 = |clamped delta|`), and `0x464310` multiplies the normalised delta by it; it is a **hit/segment distance**, not a remaining fraction | **R** |
| 42 | `+0x84` face ptr, `+0x88..+0x94` plane, `+0xa0` owner | `0x460eb0` reads `+0x84` face, `+0x88/+0x8c/+0x90/+0x94` normal+dist, `+0xa0` owner; `0x463bd0` writes them | **U** |
| 43 | `+0xb4` / `+0x104` trace slots B/C (80 B each) | `+0xb4−+0x64 = 0x50`; `+0x104−+0xb4 = 0x50`; `0x460430` writes `+0xb4`, `0x460820` writes `+0x104` | **U** |
| 44 | `+0xd8` ground plane normal, read by `PH_SlopeSlide` | `0x461700` calls `0x4612c0(block, block+0x36)`; `block+0xd8` = slot B `+0x24` = normal.x | **U** |
| 45 | `+0x158..+0x16c` swept AABB | `0x460c40` writes mins `+0x158/15c/160`, maxs `+0x164/168/16c` | **U** |
| 46 | `+0x154` collision-record chain head | `0x45e640` links at `param_1+0x154`; `0x45e710` frees it | **U** |
| 47 | Trace-result slot is 80 bytes (0x50), stride confirmed by `0x14`-dword copy loops | `0x45fb00`/`0x45fec0` copy `0x14` dwords (80 B); slots at `+0x64/+0xb4/+0x104` are `0x50` apart | **U** |
| 48 | The copy loop is in `PH_RecordCollision` | `0x45e640` copies bytes `0,+1,+2`, dwords `+0x1c,+0x20`, six dwords `+0x24`, dword `+0x3c` — a `0x40`-byte payload, not an `0x14`-dword copy | **R** |
| 49 | `+0x00` hit flag | `0x463bd0`/`0x460430`/`0x460820` clear it and set it on hit; readers test `block+0x64`/`+0xb4`/`+0x104` | **U** |
| 50 | `+0x01` hit type (`0` none, `1` face, `2` actor) | type is **`+0x02`**: `0x463bd0` writes `block+0x66 = 2`; `0x461700` reads `+0xb6`/`+0x106`; `0x45f130` writes `param_5[2] = type` | **R** |
| 51 | `+0x02` sub-type / side flag | `+0x02` is the **hit type** (0/1/2), not a sub-type | **R** |
| 52 | `+0x03` secondary hit flag | `0x45f130` writes `param_5[3] = (char)traceReturn`; `0x45f9c0` writes `param_3[3] = 1`. It is a trace-result sub-code, not a "secondary hit" flag | **R** |
| 53 | `+0x1c` `fraction` (parametric hit distance) | `0x460eb0` reads it as `block+0x80` and divides by `|delta|`; `0x45f9c0` writes a Z distance here. It is a **distance along the move**, not a 0..1 fraction | **P** |
| 54 | `+0x20` hit face pointer | `0x460eb0`/`0x45f130` | **U** |
| 55 | `+0x24..+0x2f` hit plane (normal xyz, dist) | normal xyz is `+0x24,+0x28,+0x2c`; the **distance is `+0x30`**, so the range stops one dword short | **P** |
| 56 | `+0x30..+0x3b` end position xyz + one scalar | `+0x30` is the **plane distance** (`0x45f9c0` writes `-(z+height)` there; `0x460eb0` reads `+0x94` as plane dist); `+0x34/+0x38` are unclassified; `+0x3c` is the owner | **R** |
| 57 | `+0x3c` owning polyobj / other actor pointer | `0x45f9c0` writes `param_3[0x3c] = other`; `0x460eb0` reads `+0xa0` = slot A `+0x3c` | **U** |
| 58 | Mode 0: reset face pool, clear `+0xb4/+0x104`, one `PH_SweepMoveBlock`, apply delta or scale by `+0x80`; one bounce | `0x464310` body | **P** |
| 59 | Mode 1 order: gravity, reset pools, vertical, world faces, slide, step retry, slope, events 19/23/67 | `0x461700` body; emits `0x11/0x13/0x17/0x43` (17/19/23/67) | **P** (order broadly right; step retry mechanism wrong, #60) |
| 60 | Mode 1 step-up retry re-runs `PH_SweepMoveBlock 0x464420 → 0x463bd0 → 0x4640b0` | `0x464420` has **one** caller, `0x464310` (mode 0); mode 1 never calls it. Mode 1's retry re-runs `0x460430` and adjusts Z by the vertical fraction | **R** |
| 61 | Mode 1 is the only mode that touches gravity | `_DAT_006e974c/0x6e970c` are read only in `0x461700` (and `0x421a10`, outside); `0x467c20`/`0x464310` do not read them | **U** |
| 62 | Mode 2 calls `PH_BeginCollisionList`/`PH_ResetActorFacePool`, builds a basis, sweeps its faces, re-enters the dispatcher for pushed actors; `PH_SweepCellFaces` not on this path | `calls.txt` `0x467c20 → 0x45e780, 0x463400, 0x43edb0, 0x467650, 0x467860, 0x4627a0 ×2`; `0x4640b0` single caller `0x463bd0` | **U** |
| 63 | Mode 2 `PH_MovePolyobj` is "the largest function in the binary" | largest are `0x4878f0` 15,973 B, `PC_Interpret` 13,293 B, `ParseVBMFile` 11,172 B; `0x467c20` is 5,578 B (largest in the subsystem only) | **R** |
| 64 | Slide loop runs "0..N" iterations, up to N | `0x460eb0` counter `local_80`; bottom `if (1 < local_80) return;` ⇒ at most **2** iterations | **P** |
| 65 | On hit: `f = (block+0x80 remaining)/|slide|`; slide scaled by `f * 0.95 * ph_friction` | `0x460eb0`: `f = block+0x80/|delta|` is the **hit fraction**; origin advances `delta*f*0.95`; the slide is `(1−f) * horizontalProjection * ph_friction` | **R** |
| 66 | Slide is the remaining delta projected onto the hit plane | actual: a **horizontal** direction is built from `n.xy`, normalised, flipped downhill, dotted with `delta.xy`; result is `(1−f)·dot·ph_friction` added to `n.x/n.y`, and `delta.z` is **set to 0** — not a vector projection onto the plane | **R** |
| 67 | `0.99` and `0.95` appear in mode 0, mode 1 and `PH_SlopeSlide` | `0.95` only in `0x460eb0`; `0.99` in `0x460eb0` and `0x4612c0`; mode 0 `0x464310` has neither (it uses `+0x80`) | **R** |
| 68 | `PH_SlopeSlide` is a constant-speed downhill mover, `ph_slopeslide*frametime`, full/free or scaled/blocked | `0x4612c0` builds a perpendicular horizontal vector, normalises, flips if `z>0`, writes delta `+0x1c..0x24` and velocity `+0x10/+0x14`, sweeps, applies `0.99` free or `fraction/|delta|*0.99` blocked (with a `|delta| ≥ 1.0` gate) | **U** |
| 69 | `ph_slopeslide` is the only reader in the binary | `_DAT_006d3ecc` appears only at decomp 88602–88606, inside `0x4612c0` | **U** |
| 70 | Slope limit is documented | **omitted**. `0x461700` uses `0.707` (cos 45°) on the ground-plane `normal.z` and face flag `0x100000` to decide walkable vs steep; a steep floor sets entity flag `0x800` (block `+0x44`) | **R** |
| 71 | Step-up height is documented | **omitted / mislabelled**. Step-up uses a hard `1.0`-unit clearance test and a `0.25`-unit lift (`local_224 = 0.25`, `1.0` when standing on an actor); `+0x3c` is not a step threshold | **R** |
| 72 | `PH_CellRangeForSphere 0x46dc00` has 14 callers | `functions.csv`/`calls.txt` = **13** | **R** |
| 73 | Cell size 256 units, origin `0x6b5dc0/0x6b5dc4` | `0x46dc00` multiplies by `0.00390625`; `0x402980` and `0x464420` use `*1/256` / `*256.0`; origin fields confirmed | **U** |
| 74 | `PH_SweepVertical 0x460820` walks "the actor-side grid, then a face column top-down" | first branch walks the **polyobj** grid `DAT_005245d8` (same grid `0x45fb00` uses for polyobjs), not the actor grid `0x5245d4` | **R** |
| 75 | "Every sweep calls `PH_CellBoxFromBlock` first" | `0x460c40` has exactly **3** callers: `0x45fb00`, `0x460eb0`, `0x4612c0`; `0x464420`, `0x460430`, `0x460820` do not call it | **R** |
| 76 | `DAT_006cea60` epoch is "bumped once per query" | bumped once after the polyobj stage and again after the face stage (conditionally), and again at the end; multiple bumps per query | **P** |
| 77 | Face-cell Z records: running **floor** at `+0x10`, **ceiling minimum** at `+0x08` | `0x4639c0` (`MaxZ`) compares `+0x10`; `0x463ac0` (`MinZ`) compares `+0x08`. `+0x10` is max-Z, `+0x08` is min-Z — the labels are swapped | **R** |
| 78 | `PH_SweepActorsAndPolyobjs 0x45fec0` has 4 callers | `calls.txt`: 2 (`0x460eb0`, `0x4612c0`) | **R** |
| 79 | `PH_SweepActorsAndPolyobjs` actor branch uses `PH_ClipActorFloor` | it uses `PH_SweepFaceList 0x45f7b0` on the actor's face array; `0x45f9c0` has **one** caller, `0x460430` | **R** |
| 80 | `PH_ClipSegmentToHull` callers are `PH_ResolveHullSlide`, `PH_SweepFaceList`, `0x44fbc0` | actual: `0x463bd0` (`PH_SweepCellActors`), `0x45f7b0`, `0x44fbc0`; `PH_ResolveHullSlide` does not exist in the CSV | **R** |
| 81 | `PH_ClipSegmentToBox` sole caller is `PH_ResolvePush` | sole caller is `0x4640b0` (`PH_SweepCellFaces`) | **R** |
| 82 | `PH_ClipFaceThunk` is a thunk to `PH_ClipHullToFaceList` | it calls `0x463690` (alloc floor face) then `0x45f130` (`PH_CollideFace`); dead (0 callers) | **R** |
| 83 | `PH_AllocActorSideFace 0x463800` has 1 caller (CSV header) / is dead | 0 callers; the same row's prose says dead | **R** |
| 84 | Five `PHC_*` constructors push typed records, with 5/4/3/3/2 callers | all five have **0 callers** (`functions.csv`, `calls.txt`, and no call text in the decompile); their bodies are duplicated inline at the live sites | **R** |
| 85 | Type tags 0..4 and pcode events 17/15/18/21/16 | `0x45e790` switch: 0→`0x11`(17), 1→`0xf`(15), 2→`0x12`(18), 3→`0x15`(21), 4→`0x10`(16) | **U** |
| 86 | `PHC_ACTOR` second event angle is `fpatan(y,x) − π`, normalised | code is `fVar6 - -3.1415927` = **+π**, then subtract `2π` if `≥π` | **R** |
| 87 | `PH_SendCollisionMessages 0x45e790` walks the stack, 1 caller | `calls.txt`: 1 caller (`0x462920`); reads count via `0x463340`, records via `0x463310` | **U** |
| 88 | Ring: 512 records, 512-pointer ring, index mod 256, 256 unreachable | init loop `0x4631f0`: base `0x6cee80`, stride `0x50`, `while (p < 0x6d3e80)` ⇒ `(0x6d3e80−0x6cee80)/0x50 = 0x100 = 256` records; pointer ring `0x6d4300` free-scans only to `0x6d4700` = 256 slots; `&0xff` is correct | **R** |
| 89 | `0x6cee80 + 512*0x50 = 0x6d3e80` | `512*0x50 = 0xa000`; `0x6cee80+0xa000 = 0x6d8e80`. The draft's own arithmetic proves 256, not 512 | **R** |
| 90 | `DAT_0052e624` counts outstanding records and is **read** by eight owned functions | all ten references are `DAT_0052e624 = DAT_0052e624 ± 1`; it is **write-only** — no reader anywhere | **R** |
| 91 | Ring exhaustion returns 0 and the collision is dropped silently | `0x45e490`/inline loops return 0 when all 256 slots are null; `0x45e640` and `0x45fec0` guard `if (rec != 0)` and skip the copy — no log | **U** |
| 92 | Three of six record primitives have zero callers and are dead scaffolding | `0x45e490`, `0x45e510`, `0x45e570` all 0 callers | **U** |
| 93 | Every record caller frees; "six owned functions and all four pcode trace prims" call `PH_FreeCollisionChain` | `0x45e710` callers = `0x467c20`, `0x46f5e0` (2 owned) + `0x469760/0x469830/0x46a900/0x46c190` (4 pcode) = 6 total | **R** |
| 94 | Fixed event stack is 256 × 56 B at `DAT_006d3eb0`, `MM_Malloc(0x3800,"fixedstack")` | `0x4631f0`: count 0, capacity `0x100`, stride `0x38`, base malloc `0x3800`; 256×56 = 0x3800 | **U** |
| 95 | `PH_FixedStackPush` logs and then writes at `count == capacity`, increments, and corrupts the heap | `0x463360`: `if (cap <= count) log;` then copies `stride` bytes to `base + count*stride`, then `count++`; no return | **U** |
| 96 | The overflow write is "0x3800 bytes past the end" | at `count=256` it starts at `base+0x3800` = **exactly the end**, and writes `0x38` bytes beyond; each later push advances `0x38`. The draft overstates the displacement by `0x3800` | **R** |
| 97 | The overflow is "the highest-priority port hazard" and reachable with a busy frame (>256 queued events) | stack is cleared at the top of **every** `0x461700` loop iteration and by `0x45e780` at the head of mode 2; the only live push sites are inside those moves; worst case is at most ~7 per iteration / ~14 per move (the stack is cleared between iterations), not 256. Bounded ⇒ **not reachable with shipped data** | **R** |
| 98 | Friction defaults: `a_gravity 2400`, `a_lowgravity 1200`, `a_friction 6.5`, `a_momentummin 12`, `a_momentummax 300`, `ph_friction 0.9`, `ph_slopeslide 300`, `ph_playerbreak 0`; clamps | `0x401170` literals `0x45160000/0x44960000/0x40d00000/0x41400000/0x43960000`; `0x4631f0` `0x3f666666/0x43960000/0`; `CON_ClampVariable` `0x41200000`/`0x461c4000`/`0x3f800000` | **U** |
| 99 | `a_friction` is read by `PH_ApplyFriction`, `PH_ApplyFrictionToVec`, `PH_MoveWithFriction`, `0x401170` | the three readers are correct (`97625/97658/97862`); `0x401170` **registers** it, it does not read the value | **P** |
| 100 | Friction law: `s=max(|v.xy|,a_momentummin); new=|v|−s*a_friction*dt; v.xy*=new/|v|` else 0; Z untouched | `0x46f0b0` exact | **U** |
| 101 | `PH_ApplyFrictionToVec` is a "byte-identical copy" on `+0x18/+0x1c` | logic identical; offsets differ (`+0x18/+0x1c`), so not byte-identical; 0 callers | **P** |
| 102 | Liquids are not a physics medium; tables/texture-driven, no `ph_water`/swim branch | `water.tbl`, `slime.tbl`, `text\liquid.txt`, `liquidtexinfo/scrollu/amps/frames/speeds/resids` all present at `0x51a5xx`; no movement branch; `AF2_ONLIQUID` exists only as a printed flag | **U** |
| 103 | There is no separate server binary / separate physics path | one `tnp.exe`; `VP_Frame` runs both update directions | **U** |
| 104 | "Both sides run the frame loop" and physics has no server-only gate; gate is the actor active flag | `0x402b80` is called from `VP_Frame` only inside `DAT_0068e6a4 != 0 && DAT_006c1978 == 0 && DAT_0068e6a0 == 0 && DAT_006c1748 == 1`; it then scans all 512 slots. There is an upstream frame gate the note omits | **P** |
| 105 | Physics output crosses the wire; velocity is shipped as int16 (mask `0x10`, reader only) | `netcode.md` §6.4: `0x10` is **reader-only and no writer exists** — velocity is *not* transmitted. Origin is `MSG_WF` (float), angles may be 16-bit; there is no int16 velocity on the wire | **R** |
| 106 | Client/server diverge because the wire quantises velocity to int16 | divergence is real, but the cause is wall-clock `frametime` (`DAT_006bc684`) and `rand`, not int16 velocity | **R** |
| 107 | `names/map.csv` carries 15 `PH_` rows | 14 (`12` live + `2` `SUPERSEDED_`) | **R** |
| 108 | Physics reuses 12 `map.csv` `PH_` names verbatim | 12/12 non-superseded rows match address and spelling | **U** |
| 109 | `0x460eb0` old name `PH_SweepActors` is refuted; `PH_SlideMove` is right | body is the iteration loop (calls `0x45fec0`), no grid walk | **U** |
| 110 | `0x4612c0` old name `PH_SweepPolyobjs` is refuted; `PH_SlopeSlide` is right | sole reader of `ph_slopeslide`; sole call `0x461700(block, block+0xd8)` | **U** |
| 111 | `0x461700` kept as `PH_TraceHull` but flagged weak | it is mode 1 (move resolver), not a trace primitive; `0x45fb00` is the trace. The note admits this | **U** |

**Tally: 47 U, 14 P, 50 R** (111 numbered rows; every row carries exactly one verdict).

---

## 1. The `PH_SL_Alloc` correction was itself wrong

### 1.1 The string is referenced, and it is a heap tag

`strings.txt:1655` puts `PH_SL_Alloc` at `0x516de0`. `fixups.txt:12478` records
`0045e3f8  00516de0  DATA  -  "PH_SL_Alloc"`. The decompiler has no function covering
`0x45e3d3–0x45e42f`, which is why a decompile-only search missed it. `objdump` at the site:

```
0045e3f0  push esi
0045e3f1  mov  esi,[esp+0xc]        ; n = arg2
0045e3f7  push 0x516de0             ; "PH_SL_Alloc"
0045e3fc  shl  eax,5                ; n * 0x20
0045e400  call 0x440220             ; MM_Malloc
...
0045e40c  mov [ecx],esi             ; out->count = n
0045e40e  mov [ecx+8],eax           ; out->base  = block
0045e412  ret
0045e420  mov eax,[esp+4] ; mov [eax+4],0 ; ret     ; cursor = 0
0045e430  ... append up to 8 dwords to a 0x20-byte-stride list ...
```

So `PH_SL_Alloc` is an **MM_Malloc allocation tag** for a 32-byte-record list allocator, not a
function symbol and not an orphaned assert. The draft's inference ("string retained for an assert
whose call site was inlined away") is wrong on both counts. The allocator family
(`0x45e3f0`/`0x45e420`/`0x45e430`) has no direct callers in this image, so it is dead — but it is
present, lifted-able, and it *does* reference the string.

This also means the draft's #13 ("only `PH_` runtime string") fails, and the `PH_` module anchoring
is weaker than claimed: the only `PH_` string that names a **function** is `PH_CollisionFace`.

### 1.2 `0x48bd30` is not the HUD

`0x48bd30` walks the doubly-linked particle list rooted at `DAT_00691578`/`DAT_00691574`, decrements
per-node lifetimes by `DAT_006bc684`, and switches on effect ids `0x0a`, `0x29`, `0x2a`, `0x30`,
calling `0x48bb00` (node allocation) and `0x4aed40` several times per particle. That is the **FX
particle updater** family beside `FX_DispatchEffect 0x4878f0`, not `HUD_ComposeFrame`. Its exclusion
from physics is correct; its identification is not, and `renderer.csv` grades it `G`, not `V`.

---

## 2. Boundary audit

### 2.1 The arithmetic is right, the census is not

74 rows and 43,823 bytes are arithmetically correct. But the inclusion set is **over-narrow**, for
two independent reasons:

**(a) Live collision code omitted from the 74.** Four functions are called *only* from owned code and
are pure rule-(a)/(b) arithmetic:

| addr | size | caller(s) | role |
|---|---:|---|---|
| `0x4615e0` | 283 | `0x461700` | face edge-plane distance/impact-angle helper after `PH_PushFace`; returns the nearest edge |
| `0x45f6c0` | 238 | `0x45fb00` | cylinder-vs-cylinder actor push-out; writes a horizontal separation vector |
| `0x4652e0` | 191 | `0x465f40` | ray/plane intersection |
| `0x467430` | 539 | `0x465f40` | point-in-polygon crossing test |

That is **1,251 B** of collision arithmetic a port must reproduce. The draft's own rule (b) ("hull/face
clipping arithmetic") explicitly covers `0x4652e0` and `0x467430`; rule (a)/(b) covers `0x45f6c0` and
`0x4615e0`.

**(b) The snapshot's function table itself has holes.** `functions.csv` does not enumerate:

* `0x45e3f0` (~35 B), `0x45e420` (12 B) — the `PH_SL_Alloc` list allocator/cursor;
* `0x464f80` (~108 B), `0x464ff0` (~132 B) — face/edge normalisation helpers immediately before
  `PH_FaceTraceSetup 0x465080`.

None of these are in the draft's 74, and none can be found by summing `functions.csv`. The count is a
census of the table, not of the code.

### 2.2 Exclusions that are mis-reasoned

* `0x46e0f0` (581 B) is listed under "pcode prim wrappers … build a move block, call physics, free the
  chain". Its body does none of that: it traces to a face (`0x483ac0`), builds edge planes
  (`0x46d6a0`), projects the actor's velocity onto the face plane (`0x465eb0`), and writes the velocity
  back. That is movement resolution (rule c). Its only caller is `0x469520`; the *caller* may be a
  prim, but the function is collision response.
* `0x43e510` and `0x4ad270` are CRT, not shared vector/plane math (see #24/#25). `0x43e510` is
  `__ftol`; `0x4ad270` is a CRT double special-value/floor helper. Both are dependencies, but they
  must not be described as engine geometry.
* `0x43edb0` exclusion (pure euler→basis, 0 callees, 1 caller) is sound.
* The `Grid_` and pcode-prim exclusions are otherwise defensible.

### 2.3 Boundary verdict

**Over-narrow by at least 1,251 B of live collision code (and ~2.4 KB if `0x46e0f0`/`0x465eb0` are
added), plus ~290 B of code the snapshot table never enumerated.** The 74/43,823 headline should not
be presented as a closed boundary. The `0x48bd30` exclusion is right, but the identification attached
to it is wrong.

---

## 3. The move block (0x1a4) — 420 bytes, not 412

`0x1a4` is **420**. The draft's "412-byte (0x1a4)" is an arithmetic error. The strongest size proof is
`0x461700`: it copies `0x69` dwords (105 × 4 = 420) from the block to a local and back. `0x46d150`'s
last write is `param_2[0x68]` = `+0x1a0` (4 bytes), which is the last dword of a 420-byte record.
`local_1a4[13]` is a decompiler local name, not a 13-float block; cite the `0x69`-dword copy instead.

| offset | verified content | source / proof | draft label | verdict |
|---:|---|---|---|---|
| `+0x00` | mode 1/2 | `0x46d150 *p=1/2`; `0x4627a0` switch | mode 0/1/2 | U |
| `+0x04..+0x0c` | origin xyz | entity `+0x68/6c/70` | same | U |
| `+0x10..+0x18` | velocity xyz | entity `+0x74/78/7c` | same | U |
| `+0x1c..+0x24` | delta = velocity × `frametime` | `param_2[7..9] = entity+0x74..7c * DAT_006bc684` | entity `+0x80..8c` | **R** |
| `+0x28..+0x30` | unclassified / unused (not written by either builder) | `0x46d150`/`0x46d380` write no field there | — | unconfirmed |
| `+0x34/+0x38` | radius / height | entity `+0xdc/+0xe0` | same | U |
| `+0x3c` | float from entity `+0x16c`; extra Z extent of sweep box | `0x461700 local_21c = param_1[0xf]` | "step height, flag-derived" | **R** |
| `+0x40` | entity `+0x24` = spawner/owner index | `0x46d150 param_2[0x10]`; `0x45fb00`/`0x45fec0` parent/sibling test | "entity index" | **R** |
| `+0x44/+0x48` | entity flags `+0x11c/+0x120` | `param_2[0x11]/[0x12]` | same | U |
| `+0x4c` | sweep mask, default 7; `0x800` only from the delta builder | `0x46d150`, `0x46d380` (0x801/0x811) | "1/2/4/0x800 derived here" | **P** |
| `+0x50` | self entity index | `param_2[0x14] = FUN_00401330(entity)` | "second copy" | P |
| `+0x54` | zeroed (0x46d150 `param_2[0x15]=0`) | — | — | unconfirmed |
| `+0x58..+0x60` | slide delta | `0x460eb0`, `0x464310` | same | U |
| `+0x64..+0xb3` | trace slot A (80 B) | `0x45fb00`/`0x45fec0` copy `0x14` dwords | same | U |
| `+0x80` | **hit/segment distance** (slot A `+0x1c`) | `0x464420` sets `|clamped delta|`; `0x464310` normalises × it | "remaining fraction" | **R** |
| `+0x84` | face pointer (slot A `+0x20`) | `0x460eb0` | same | U |
| `+0x88..+0x94` | plane normal xyz + distance (slot A `+0x24..+0x30`) | `0x460eb0`, `0x463bd0` | "normal+dist" | U |
| `+0xa0` | owner/other actor (slot A `+0x3c`) | `0x460eb0` | same | U |
| `+0xb4..+0x103` | trace slot B (80 B) — horizontal face hit | `0x460430` writes `+0xb4` | same | U |
| `+0x104..+0x153` | trace slot C (80 B) — vertical/floor hit | `0x460820` writes `+0x104` | same | U |
| `+0x154` | collision-record chain head | `0x45e640` | same | U |
| `+0x158..+0x16c` | swept AABB mins/maxs | `0x460c40` | same | U |
| `+0x170..+0x184` | 6 floats from entity `+0xc4..+0xd8` (polyobj basis storage) | `0x46d150 param_2[0x5c..0x61]` | not listed | unconfirmed |
| `+0x188..+0x190` | 3 floats from entity `+0x98/+0x9c/+0xa0` (mode-2 path) | `param_2[0x62..0x64]` | not listed | unconfirmed |
| `+0x194..+0x19c` | 3 floats from entity `+0xa8/+0xac/+0xa4` | `param_2[0x65..0x67]` | not listed | unconfirmed |
| `+0x1a0` | last dword (zeroed) | `param_2[0x68]` | — | U |

**Offsets I could not confirm:** `+0x28..+0x30`, `+0x54..+0x57`, `+0x170..+0x19c` purposes (the
sources are known; the semantic names are not). The draft does not mention the `+0x170`/`+0x18c`
polyobj-basis storage at all.

---

## 4. The 80-byte trace record

The slot is genuinely 80 bytes: `0x45fb00` and `0x45fec0` copy `0x14` dwords into `block+0x64`, and
the three slots are `0x50` apart (`0x64/0xb4/0x104`). `0x45e640` copies only a `0x40`-byte payload,
so the record's upper 16 bytes are not part of the event copy.

| off | verified | proof | draft | verdict |
|---:|---|---|---|---|
| `+0x00` | hit flag | `0x463bd0` `*(block+100)=1`; readers test `+0x64/+0xb4/+0x104` | same | U |
| `+0x01` | not the type; cleared by `0x45fec0` (`puVar9[1]=0`) | — | "hit type" | **R** |
| `+0x02` | **hit type 0/1/2** | `0x463bd0` writes `+0x66=2`; `0x461700` branches on `+0xb6/+0x106`; `0x45f130` writes `param_5[2]` | "sub-type" | **R** |
| `+0x03` | trace sub-result / return code | `0x45f130` writes `param_5[3]=(char)iVar4`; `0x45f9c0` writes 1 | "secondary hit flag" | **R** |
| `+0x04..+0x1b` | unknown; `0x45f130` ends with a six-dword copy to `+0x00..+0x17` whose meaning is not decoded (possibly a decompiler artefact) | not decoded | — | unconfirmed |
| `+0x1c` | hit **distance** along the move | `0x460eb0` reads `+0x80` and divides by `|delta|`; `0x45f9c0` writes a Z distance | "fraction" | **P** |
| `+0x20` | face pointer | `0x45f130`/`0x460eb0` | same | U |
| `+0x24/+0x28/+0x2c` | plane normal xyz | `0x45f9c0` writes `0,0,1` | "plane 0x24..0x2f" | **P** |
| `+0x30` | plane distance | `0x45f9c0` writes `-(z+height)`; `0x460eb0` reads `+0x94` as dist | "end position xyz" | **R** |
| `+0x34/+0x38` | unknown floats (six-dword plane copy in `0x45f130`) | not decoded | "end pos xyz + scalar" | unconfirmed |
| `+0x3c` | owner / other actor | `0x45f9c0` writes `param_3[0x3c]`; `0x460eb0` reads `+0xa0` | same | U |
| `+0x40..+0x4f` | unused; never copied by `0x45e640` | — | — | U |

The port hazard is real: a port that keys on `+0x01`/`+0x02` exactly as the draft labels them will
read the wrong byte, and a port that treats `+0x30` as an end-position component will corrupt every
slide plane.

---

## 5. Grid / no-BSP, and the slide model

### 5.1 Grids (upheld)

* Face grid: `DAT_006b5d84` counts, `DAT_006b5dac` 20-byte records, `DAT_006b5da4` per-cell
  presence; cell index `row*DAT_006b5d54+col`.
* Actor grid: `DAT_005245d4`, chain `+0x1a8`, linked by `0x402980` at `(x−origin)*1/256`.
* Polyobj grid: `DAT_005245d8`, chain `[1]`, `VP_GetPolyFromActor` stamp.
* `0x46dc00`, `0x402980`, and `0x464420` all use 1/256 or 256.0; dimensions `0x6b5d54 × 0x6b5d98`;
  origin `0x6b5dc0/0x6b5dc4`.
* No BSP traversal. `"BSPnodes"` is a per-cell `0x5c`-byte draw record consumed by `0x4827xx`; no
  collision function touches `DAT_006b5d94`.

### 5.2 Slide model (refuted in detail)

`0x460eb0` does not project the remaining delta onto the plane. Its actual hit path is:

```
f  = hit_distance / |delta|                 (hit_distance == block+0x80)
origin += delta * f * 0.95                  (stop just short of the surface)
dir = normalized( perpendicular-to-n.xy )   (flipped if dot<0)
slide_xy = (1 - f) * dot(delta.xy, dir) * ph_friction
delta.x = slide_xy*dir.x + n.x
delta.y = slide_xy*dir.y + n.y
delta.z = 0
```

Consequences for the port: the slide is **horizontal**, `z` is discarded, the retention is
`(1−f)·ph_friction`, and `0.95` belongs to the origin advance, not the slide. The draft's
`f·0.95·ph_friction` is wrong on both the factor and the 0.95 placement. The loop is also capped at
**2** iterations (`if (1 < local_80) return;`), not "N".

**Slope limit:** the note never states the rule. `0x461700` treats a floor as walkable when
`plane.normal.z > 0.707` and `face->flags & 0x100000` is clear; otherwise it sets entity flag `0x800`
(steep/sliding) and skips step-up. That `0.707` is the single most important movement constant the
draft omits.

**Step-up:** the retry uses a hard `1.0`-unit clearance test and a `0.25`-unit lift (`local_224 =
0.25`; `1.0` when standing on an actor). `+0x3c`/entity `+0x16c` only extends the horizontal sweep
box; it is not a discrete step-height threshold.

**SlopeSlide velocity bug (new):** `0x4612c0` writes
`block+0x10 = ph_slopeslide * normalised_x` and then `block+0x14 = ph_slopeslide * normalised_x`
again (the `local_40` Y factor is missing). `PH_WriteBackMoveBlock` copies `+0x10/+0x14` to entity
velocity, so the Y velocity of a slope slide is set to the X component. This is not mentioned in the
draft. It may be an original bug; verify against the disassembly before reproducing.

---

## 6. The two memory bugs

### 6.1 `PH_FixedStackPush 0x463360` — bug real, hazard overstated

**Mechanism upheld.** Disassembly/decompile order is exactly: `if (capacity <= count) log("fixedStack:
Stack overflow\n");` then copy `stride` bytes to `base + count*stride`, then `count++`; there is no
early return. Capacity 256, stride 56, buffer `MM_Malloc(0x3800,"fixedstack")`.

**Wording refuted.** At `count == 256` the destination is `base + 0x3800`, i.e. the first byte *at*
the end of the allocation, not "0x3800 bytes past the end". The overrun is 56 bytes on the first
overflow and 56 bytes further per subsequent push.

**Reachability: not demonstrated; the shipped-data hazard claim is refuted.** The only live push
callers are `0x460eb0`, `0x4612c0`, `0x461700` (the five `0x45e9b0–0x45eb30` constructors are dead).
`0x461700` clears the stack at the top of **every** loop iteration; `0x467c20` clears it via
`0x45e780`. A single mode-1 iteration pushes at most ~7 records (vertical hit + step event + up to two slide
hits + slope + step/on-actor records), so even the two-iteration worst case is ~14 — reaching 256
requires a path that does not exist. The stack is not "a shared global that a single busy frame can overflow": it is cleared per
move, not per frame. Treat this as a **latent missing-return bug**, fix it (add `return` / hard fail),
but do not rank it as the top port hazard.

### 6.2 The collision-record ring — the 512/mod-256 bug does not exist

`0x4631f0`:

```
puVar2 = &DAT_006d4300;  puVar1 = &DAT_006cee80;
do { *puVar2 = puVar1; puVar1 += 0x50; puVar2++; }
while ((int)puVar1 < 0x6d3e80);
```

`(0x6d3e80 − 0x6cee80) / 0x50 = 0x5000 / 0x50 = 0x100 = 256`. The pointer ring runs
`0x6d4300..0x6d46ff` (256 × 4 B); `0x6d4700` is already the `ph_friction` cvar. The allocator's
`& 0xff` and the free loop's scan to `&DAT_006d4700` are therefore **correct**, not a mod-256 bug.
The draft's own equation `0x6cee80 + 512*0x50 = 0x6d3e80` is false (`512*0x50 = 0xa000`, result
`0x6d8e80`). **Refuted: there are 256 records, 256 slots, and no unreachable half.**

What is true: (a) capacity is 256; (b) when all 256 slots are outstanding the allocator returns 0 and
`0x45e640`/`0x45fec0` silently skip the record copy — the hit is dropped, and because the hit
flag/`block+0x80` are only committed together with a record, the mover can pass through the face
(tunnelling); (c) `DAT_0052e624` is
incremented/decremented at every alloc/free but **never read**, so nothing guards the pool.

**Ruling.** A port should treat this as a 256-deep pool with a silent-exhaustion failure, not as a
deliberately wasted 512. Fix: check the allocator result at every site, assert/log, and never leak;
do not reproduce a mod-256 waste that is not in the binary.

---

## 7. Dead cvars and liquids

* `ph_playerbreak`: registered and clamped at `0x4631f0` (`0x6d3e80`), value cell `0x6d3e8c` — zero
  reads. **Dead.** Caveat: console/script name lookup could still read it at runtime; no *engine*
  reader exists.
* `a_momentummax`: registered at `0x401170` (`0x6e9600`), value cell `0x6e960c` — zero reads.
  **Dead.**
* `ph_friction` (`0x6d470c`) is read only inside `0x460eb0`; `ph_slopeslide` (`0x6d3ecc`) only inside
  `0x4612c0`. Both confirmed.
* Liquids: no `ph_water`, no swim/wade branch. `water.tbl`, `slime.tbl`, `text\liquid.txt`, and the
  `liquidtexinfo/scrollu/scrollv/amps/frames/speeds/resids` arrays are all present and renderer/damage
  side. `AF2_ONLIQUID` is a printed entity flag with no movement consumer in this image. **Upheld**,
  but the port may still need the flag for damage/visuals.

---

## 8. Determinism hazards (the draft underplays these)

The draft's determinism paragraph is only half right. Corrections and additions:

1. **`frametime` is wall-clock.** `DAT_006bc684` scales gravity (`g·dt²` into `delta.z`), friction,
   slope slide, delta-from-velocity, and speed writeback. Two machines at different frame rates
   integrate different trajectories. This is the dominant desync source; there is no fixed timestep.
2. **`rand` is shared.** `PH_SendStepEvent 0x460d80` calls CRT `rand 0x4aed40`; the same global stream
   is consumed by particles/FX (`0x48bd30`, `FX_DispatchEffect 0x4878f0`) that only the rendering side
   runs. Client and server therefore consume different numbers of rand values. Movement itself does
   not branch on rand, but event payloads (and any future re-derivation) will diverge; demo replay
   must reproduce the rand consumption order.
3. **x87 80-bit intermediates.** `float10` temporaries appear in every clip/friction path. SSE
   recompilation, or a different FPU control word, changes classification against the hard thresholds
   (`0.001`, `0.01`, `0.707`, `0.25`, `1.0`). Preserve x87 `double`-extended evaluation or emulate it.
4. **Iteration order is insertion-order dependent.** The actor pool scan is fixed (`0..0x1ff`), but the
   actor and polyobj grid chains are **head-inserted** (`0x402980`), so the order within a cell depends
   on link/unlink history. The sweep keeps the nearest hit with a strict `<`; ties keep the earlier
   candidate, so a differing insertion order can choose a different face and change the slide. A
   client/server pair that creates/destroys actors in a different order will diverge even with identical
   floats.
5. **Epoch `DAT_006cea60` is not per-query-uniform.** It is bumped a variable number of times per query
   (polyobj stage, face stage, early-out). It only gates dedup, so it is not itself a movement desync,
   but it means the stamp values are not comparable across sides.
6. **The event stack is global and is cleared recursively.** `0x460eb0`/`0x4612c0`/`0x461700` push to
   `DAT_006d3eb0`; a mode-2 move clears once and then re-enters mode 1, whose `0x461700` clears the
   stack again. Polyobj events queued before the recursive move are lost. That is an event-delivery
   hazard, not a movement hazard, but a port that batches events per frame will change behaviour.
7. **Wire facts.** Origin is `MSG_WF` (float), not quantised; velocity (`0x10`) is reader-only and
   **never written**, so it is not on the wire at all. The draft's "quantises velocity to int16" is
   false; the realistic quantisation is 16-bit angles for polyobjs, 8-bit radius/height, and 16-bit scale.
8. **What runs on both sides.** `VP_Frame` runs the same update on host and client; `0x402b80` is
   gated by `DAT_0068e6a4 != 0 && DAT_006c1978 == 0 && DAT_0068e6a0 == 0 && DAT_006c1748 == 1`, then
   scans all 512 slots. The client also runs `CL_Interp*` and the 92-byte prediction record at
   `DAT_005253d0 + index*0x5c`; the server ships origin/angle deltas against `DAT_005253cc + index*0xb0`.
   Physics is therefore run on both sides, but only while the in-game gate is open.

---

## 9. Regression check against settled findings

| settled finding | draft treatment | result |
|---|---|---|
| Frame loop `VP_Frame 0x480a10` | §9 uses it | **consistent** |
| Entity `+0x08` class-keyed union, gated by polyobj flag `0x8000` | not discussed; no claim touches `+0x08` | **no contradiction** |
| `SEQ_Set*` polyobj guards log-only, do not return | not discussed | **no contradiction** |
| Lightmap size per-face from `face+0x3a/+0x3c`, not tex/16 | not discussed | **no contradiction** |
| `0x43e510` = CRT `__ftol`, not engine math | §2 lists it under "shared vector/plane math" | **contradiction (R)** |
| `0x4aed40` = CRT `rand`, not engine math | §1/§13.3 correctly call it `rand` | **consistent** |
| Netcode Huffman MSB-first / LSB-packed | not discussed | **no contradiction** |
| `DAT_006b7e50` `transtbl.lmp`, colormap `DAT_006b8460` | not discussed | **no contradiction** |
| (additional) `0x4ad270` is CRT, not engine geometry | §2 lists it under vector/plane math | **contradiction (R)** |

---

## 10. Name CSV audit

### 10.1 Mechanical checks

All 74 sizes match `functions.csv`. Caller-count mismatches:

| addr | CSV says | actual |
|---|---:|---:|
| `0x45e9b0` | 5 | **0** |
| `0x45ea00` | 4 | **0** |
| `0x45ea60` | 3 | **0** |
| `0x45eac0` | 3 | **0** |
| `0x45eb30` | 2 | **0** |
| `0x463800` | 1 (prose says 0) | **0** |

Internal inconsistencies: `0x4627a0` header 18 vs prose 17 (actual 18); `0x45fec0` header 2 vs prose
"4 callers" (actual 2); `0x46dc00` 13 vs prose 14 (actual 13).

### 10.2 The two `V` rows fail the V test

* `0x45ea00` `PH_PushFaceCollision`: contains `"PH_CollisionFace - null face\n"`, which names
  **`PH_CollisionFace 0x45f130`**, a different function. It has **0 callers** and is dead. It does not
  anchor "this specific function". **V not earned → G at most.**
* `0x45e9b0` `PH_PushActorCollision`: contains no string at all; the prose says "anchored by the
  sibling … assert family", i.e. by another function's anchor. **0 callers, dead. V not earned.**

The one row that *does* have a self-naming anchor, `0x45e790 SendCollisionMessages` (string
`"SendCollisionMessages: …"`), is graded **G**. The V/G assignment is therefore inverted relative to
its own rule. The CSV's 72 G / 2 V count is correct arithmetically, but **0 of 2 V are earned**.

### 10.3 Behavioural inaccuracies inside graded rows

* `0x45fab0 PH_ClipFaceThunk` — not a thunk to `PH_ClipHullToFaceList`; calls `0x463690` then
  `0x45f130`. Dead.
* `0x4653a0 PH_ClipSegmentToBox` — caller is `0x4640b0` (`SweepCellFaces`), not `PH_ResolvePush`.
* `0x4658a0 PH_ClipSegmentToHull` — callers are `SweepCellActors`, `SweepFaceList`, `0x44fbc0`, not
  `PH_ResolveHullSlide`.
* `0x45fec0 PH_SweepActorsAndPolyobjs` — actor branch uses `PH_SweepFaceList`, not `PH_ClipActorFloor`;
  caller count is 2.
* `0x46d150 PH_BuildMoveBlock` — `+0x40` is the spawner index, delta is `velocity*dt`, mask prose
  incomplete.
* `0x46f5e0 PH_MoveWithFriction` — operates on a mover struct (`+0x28` flags, `+0x18/+0x1c` friction
  pair), not directly on the 444-byte entity.
* `0x463800` header/prose contradiction (1 vs 0 callers).

### 10.4 Reuse and the `SUPERSEDED_*` ruling

12 of 12 live `map.csv` `PH_` rows are reused verbatim at the same addresses. `map.csv` has **14**
`PH_` rows, not 15 (12 live + 2 `SUPERSEDED_`).

**Ruling on `SUPERSEDED_PH_SweepActors` / `SUPERSEDED_PH_SweepPolyobjs`:** the renames are **right**,
and they are evidence-backed, not merely owner-subsystem assertions. `0x460eb0` is an iteration loop
whose only sweep is `0x45fec0`; `0x4612c0` is the sole `ph_slopeslide` reader and is called with the
ground-plane normal. Both old names describe callees, not the function. Keeping the old strings as
`SUPERSEDED_*` is a reasonable audit trail.

---

## 11. Requested corrections, ranked by port impact

1. **Fix the trace-record field map.** Type is `+0x02` (not `+0x01`); `+0x01` is not the type;
   `+0x03` is a sub-result (not a secondary-hit flag); plane distance is `+0x30` (not an
   end-position component); `+0x34/+0x38` are unknown; `+0x3c` is the owner. A port keyed on the
   draft's bytes will misclassify every hit.
2. **Fix the move-block size and sources.** `0x1a4 = 420`, not 412; `+0x1c` delta is
   `velocity*frametime`, not entity `+0x80`; `+0x40` is the spawner/owner index from entity `+0x24`,
   not self; `+0x3c` is an entity `+0x16c` float, not flag-derived; `+0x800` is set by the delta
   builder, not `PH_BuildMoveBlock`.
3. **Widen the boundary.** Add `0x4615e0`, `0x45f6c0`, `0x4652e0`, `0x467430` (1,251 B of live
   collision arithmetic). Reconsider `0x46e0f0`/`0x465eb0` (movement resolution). State that
   `functions.csv` itself omits `0x45e3f0`, `0x45e420`, `0x464f80`, `0x464ff0`.
4. **Correct `PH_SlideMove`.** `block+0x80` is the **hit distance**; `f = hit_distance/|delta|`; the
   origin advances `delta*f*0.95`; the slide is `(1−f)·horizontalProjection·ph_friction` with
   `delta.z = 0`. The loop is capped at 2.
5. **Retract the ring bug.** There are 256 records and 256 slots, and `&0xff` is correct. Keep only
   the true facts: 256-deep capacity, silent drop on exhaustion, `DAT_0052e624` is write-only.
6. **Demote the fixed-stack overflow.** It is a real missing-return bug but not reachable with
   shipped data (cleared per move; ~14 pushes/move worst case). Fix "0x3800 bytes past the end" to "writes 56
   bytes starting at the end of the 0x3800 buffer".
7. **Add the slope limit and step-up numbers.** `normal.z > 0.707` and `face->flags & 0x100000` gate
   walkable vs steep (sets entity `0x800`); step-up is a `1.0` clearance + `0.25` lift.
8. **Fix the client/server determinism section.** Velocity is not on the wire (`0x10` reader-only,
   no writer); origin is float; divergence comes from wall-clock `frametime`, global `rand`, x87
   rounding, and head-inserted grid order. Note the `VP_Frame`/`0x402b80` gate.
9. **Fix the `0x48bd30` identification.** It is excluded correctly, but it is a particle/FX updater,
   not `HUD_ComposeFrame`; `renderer.csv` grades it G, not V.
10. **Fix the name CSV V rows and constructor caller counts.** The five `0x45e9b0–0x45eb30`
    constructors have 0 callers; both V rows are dead and unanchored; `0x45e790` is the row that has a
    self-naming anchor.
11. **Fix the CRT misclassifications.** `0x43e510` = `__ftol`, `0x4ad270` = CRT floor/special-value
    helper; neither is engine vector math.
12. **Fix the grid/bisect details.** `SweepVertical` walks the **polyobj** grid; `+0x10` is max-Z and
    `+0x08` is min-Z; `CellBoxFromBlock` is not called by every sweep (3 callers); `SweepActorsAndPolyobjs`
    has 2 callers and its actor branch uses `SweepFaceList`; `0x464420` is mode-0-only (no mode-1
    step-up path).
13. **Correct the group-census arithmetic.** The eleven rows sum to **46,355 B**, not 43,823; the CSV
    `group=` tags give sweep 13,831, clip 9,148, init 695, events 1,253, move 12,401, hull 1,688.
14. **Investigate the `PH_SlopeSlide` velocity-Y write.** `block+0x14` receives the X component; if
    this is an original bug it is a cross-frame movement difference the draft never mentions.

---

## 12. Summary

The note's structure is sound and much of the subsystem description is correct: three modes, three
256-unit grids, no BSP, the friction law, the dead cvars, the liquid finding, and the
`PH_SweepActors`/`PH_SweepPolyobjs` renames all hold. But the two highest-priority claims are wrong
in opposite directions: the **collision-record "512/mod-256" bug does not exist** (the pool is 256/256),
and the **fixed-stack overflow, while real, is not reachable** in shipped play. The byte-level port
contract is also wrong in critical places: the block is 420 bytes, the trace record's type is `+0x02`,
the plane distance is `+0x30`, and the slide is a horizontal `(1−f)` retention. The boundary is
over-narrow by at least 1,251 B of live collision code, and the snapshot's own function table has holes
that the 74-function count inherits. The `PH_SL_Alloc` correction is incomplete: the string is
not unreferenced — it is an `MM_Malloc` tag in a missed allocator at `0x45e3f0`. The group-census table is also internally
inconsistent: its eleven byte counts sum to 46,355, not the 43,823 headline.
