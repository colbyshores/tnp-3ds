# Subsystem 7 — Actor / Entity Model

Phase 2, subsystem 7. Evidence base: read-only snapshot `~/tools/ws/tnp_snapshot_v1/decomp/tnp_decompiled.c`,
raw disassembly of `research/bin/tnp_z_extract/tnp.exe`, and the shipped `SCRIPTS.RPC` / `DEFAULT.RPC`
object images. Cross-references: `analysis/map-geometry.md` (world collision, polyobjs, per-cell grids),
`analysis/scripting.md` (pcode access path to entity fields), `types/pcode.md`.

Names in `names/actor.csv` are **proposals only** and are not applied to the Ghidra program.

---

## 0. Headline results

1. **The entity array is a single flat allocation of exactly 512 entities at stride 444.**
   `DAT_005245d0 = MM_Malloc(0x37800, "a_actors")`, and `0x37800 / 444 = 512` exactly. The index→pointer
   helper is a one-liner: `FUN_00401310(i) = DAT_005245d0 + i * 0x1bc`.
2. **Entity allocation is a round-robin scan, not a free list.** `DAT_005245e0` is the allocation cursor;
   a slot is free when `+0x11c` bit 31 is **clear**. The cursor wraps at `DAT_005245d0 + 0xdd91`, i.e. after
   roughly 128 slots — the allocator's scan window is much smaller than the 512-slot array.
3. **`+0x11c` is the entity flag word.** Bit 31 = in use, bit 14 (`0x4000`) = linked into the actor grid,
   bit 15 (`0x8000`) = **polyobj** (selects the `+0x08` union arm and changes velocity Z aiming). **Corrected by `verification/animation-audit.md`: it does NOT block `SEQ_SetNextState`** — the guard at `0x475929` logs and falls through, it does not return.
   bit 25 (`0x2000000`) = pending destruction, serviced lazily by the allocator.
4. **The collider is a vertical cylinder**: `+0x68/+0x6c/+0x70` origin (float x,y,z), `+0xdc` radius,
   `+0xe0` height. 51 / 50 / 44 of the 234 named primitives touch the three origin fields.
5. **Inventory is two intrusive index chains**: `+0x138` item chain, `+0x140` weapon chain, each a
   next-index field terminated by `-1`, destroyed recursively and guarded by the in-use bit.
6. **The `+0x08` field is a class-keyed union** (§5), discriminated by flag bit 15 — polyobj index for
   brush-backed actors, animation-sequence index for sprite actors. Resolved during verification; both
   earlier readings were correct for their own entity class.

---

## 1. Storage

| Global | Content |
|---|---|
| `DAT_005245d0` | entity array base, `MM_Malloc(0x37800, "a_actors")` = 512 × 444 B |
| `DAT_005245e0` | round-robin allocation cursor (an entity *pointer*, advances by `0x6f` dwords) |
| `DAT_005245d4` | actor-grid head array, `MM_Malloc(DAT_006b5d98 * DAT_006b5d54 * 4, "a_actorgrid")` |
| `DAT_006d4a64` | entity index excluded from `countActors` scans (role not established) |

`FUN_00401310` (`EntityFromIndex`) is the only index→pointer helper, 155 callers. It performs **no bounds
check** — callers clamp separately. The pcode `I_EXM*`/`I_DPM*` handlers clamp the index into 0…511 and
otherwise fall back to entity 0.

## 2. Lifecycle

| Address | Proposed name | Notes |
|---|---|---|
| `0x401460` | `Actor_Create` | round-robin scan from `DAT_005245e0`; skips slots with `+0x11c` bit 31 set; a slot flagged `0x2000000` is destroyed on the spot before reuse; prints `"Ran out of actors\n"` when the scan returns to its start; wraps at `base + 0xdd91`; returns the index from `(ptr - base) / 0x1bc`. Initialises via `FUN_00401370(x, y, z, yaw, p5, p6)`. |
| `0x402660` | `Actor_Destroy` | 791 B, 10 callers. Clears `+0x1b0` when `+0x120 & 1`; drains the message list via `PC_EntityMsgQueueHead`; then walks `+0x140` (weapons) and `+0x138` (items), recursively destroying each chained index and emitting `"weapon inv: inactive item\n"` / `"item inv: inactive item\n"` if a chained entity has lost the in-use bit. |
| `0x402980` | `Actor_GridLink` | inserts into the per-cell list; sets `+0x11c |= 0x4000`; refuses when `+0x11c & 0x14000`. |
| `0x402a60` | `Actor_GridUnlink` | removes from the per-cell list; clears `+0x11c & 0x4000`. |

`Actor_GridLink` cell arithmetic:

```c
cx = (int)((entity[0x68] - _DAT_006b5dc0) * 0.00390625);   /* (x - originX) / 256 */
cy = (int)((entity[0x6c] - _DAT_006b5dc4) * 0.00390625);   /* (y - originY) / 256 */
cell = (cy * DAT_006b5d54 + cx) * 4;                       /* DAT_006b5d54 = grid width  */
```

The 256-unit cell size and the `DAT_006b5d54 × DAT_006b5d98` extent match the face grid documented in
`analysis/map-geometry.md`; the actor grid and the face grid are separate structures with the same tiling.
Intrusive list links live in the entity at `+0x1a4` (prev) and `+0x1a8` (next).

## 3. Field map

Offsets are byte offsets from the entity base. "Prims" counts how many of the 234 named primitives
reference the field, which is the strength signal used for confidence.

| Offset | Type | Meaning | Evidence |
|---|---|---|---|
| `+0x00` | int | animation state **previous** | `SEQ_SetNextState`: `piVar1[0] = piVar1[1]` |
| `+0x04` | int | animation state **current** | `SEQ_SetNextState`: compared against the requested state |
| `+0x08` | int | **class-keyed union** — polyobj index **or** animation-sequence index, gated by flag bit 15 (`0x8000`). Resolved by `verification/scripting-entity-audit.md` | `0x4976b8` writes `entity+8` = polyobj index together with `0x8000`; `SEQ_SetNextState` writes a sequence index. **Corrected by `verification/animation-audit.md`: it does not reject `0x8000` entities** — `0x475929 je` → log → `0x475944` compare, with no return |
| `+0x0c` | int | animation end time | `SEQ_SetNextState` computes it from the sequence table and `DAT_006bc64c` |
| `+0x10` | **float** | **speed** — corrected by audit: it is a float, not an int KV target | `keyValueActor`, `leadTarget`, `leadTargetShotGun` |
| `+0x1c` | **int** | **string index** into the string table (not a `char*`) | `findActorNamed`, `findAllActorsNamed`, `countActorsNamed`, `countActorsInLargeRangeNamed` |
| `+0x20` | ? | floor-alignment / camera reference | `alignActorSpriteToFloor`, `cameraTarget` |
| `+0x24` | int | **spawner index** | written by the `spawn` prim to the new actor; read by `spawn`, `spawnXYZ`, `findVisibleActorsInRange` |
| `+0x54` | uint mask | type mask A | first `countActors`/`findActors*` filter argument |
| `+0x58` | uint mask | type mask B | second `countActors`/`findActors*` filter argument |
| `+0x64` | float | **next-think time** | read by `I_DLY`; written by the `spawn` prim from `DAT_006bc64c` |
| `+0x68` | float | origin **x** | 51 prims |
| `+0x6c` | float | origin **y** | 50 prims |
| `+0x70` | float | origin **z** | 44 prims |
| `+0x74` | float | velocity **x** | `actorAlreadyMoving`, `elasticCollision`, `moveToward`, `FUN_0046e340` |
| `+0x78` | float | velocity **y** | as above |
| `+0x7c` | float | velocity **z** | as above, plus the `jump` prim |
| `+0xa4` | float | **yaw** | `findActorsInCone`, `angleToActor`, `swingDirection`; passed to `Actor_Create` by `spawn` |
| `+0xa8` | float | **pitch** | `thrustPitch`, `thrustStrafePitch`, `swingDirection`, `leadTarget` |
| `+0xac` | float | **roll** (probable) | `alignActorSpriteToFloor`, `setVertical`, `swingDirection` |
| `+0xdc` | float | collider **radius** | `distBetweenActors`, `expandActor`, `shootAt`, `findActorsInLine` |
| `+0xe0` | float | collider **height** | 20 prims; `FUN_0046e340` uses `z - height * -0.5` as the aim point for non-player-like entities |
| `+0xe8` | float | mass (probable) | only `elasticCollision`, `inelasticCollision`, `perfectInelasticCollision` |
| `+0xec` | int | **health** — corrected by audit; it is not owner/team | `performDamage`, `findPlayer`, `findPlayers`, `findNearestVisiblePlayer` |
| `+0x11c` | uint | **flags** — see §4 | 22 prims plus the allocator, grid link/unlink and `SEQ_SetNextState` |
| `+0x120` | uint | bit 0 = has a `PCsav` block | set by `I_SUS`, cleared by `Actor_Destroy` |
| `+0x134` | **int index** | keyed-value store index — corrected by audit; not a pointer | `getKeyValue`, `getKeyValueTo`, `keyString`, `keyNormalFor`, `dimmerGetIndexFromTargetName` |
| `+0x138` | int | **item inventory** chain head / next-index, `-1` terminated | `Actor_Destroy` |
| `+0x140` | int | **weapon inventory** chain head / next-index, `-1` terminated | `Actor_Destroy` |
| `+0x148` | ? | unresolved | seen in pcode-adjacent code, semantics not established |
| `+0x174` | float | animation speed multiplier | `SEQ_SetNextState`: `piVar1[0x5d]` scales the sequence duration |
| `+0x19c` | ? | engine-private (beyond the file's `entsize` of 400) | — |
| `+0x1a0` | ? | engine-private | — |
| `+0x1a4` | ptr | actor-grid **prev** link | `Actor_GridLink` / `Actor_GridUnlink` |
| `+0x1a8` | ptr | actor-grid **next** link | as above; 11 `findActors*` prims traverse it |
| `+0x1b0` | ptr | **`PCsav`** suspension block | allocated by `I_SUS` (0x810 B, tag `"PCsav"`), cleared by `Actor_Destroy` |
| `+0x1bc` | — | stride | `EntityFromIndex`, `Actor_Destroy`, `countActors` |

Fields between `+0x148` and `+0x174`, and between `+0x178` and `+0x19c`, are **not characterised**. The
`SCRIPTS.RPC` `entsize` of 400 implies script-visible members stop at `+0x18f`; everything from `+0x190`
onward is engine-private (see `analysis/scripting.md` §2.4).

## 4. Flag word `+0x11c`

| Bit | Mask | Meaning | Evidence |
|---|---|---|---|
| 31 | `0x80000000` | **in use** | allocator takes slots where it is clear; `countActors` counts only slots where it is set; `Actor_Destroy` refuses inventory chains whose members lost it |
| 15 | `0x00008000` | **polyobj** — corrected by audit; the engine's own string is `"SEQ_SetNextState: Invalid on polyobj"` | `FUN_0046e340` aims at the origin instead of the mid-height point when set; `SEQ_SetNextState` **logs a warning but does not refuse them** — corrected by `verification/animation-audit.md`; `0x4976b8` sets it alongside the polyobj index |
| 14 | `0x00004000` | linked into the actor grid | set/cleared by `Actor_GridLink` / `Actor_GridUnlink` |
| 12 | `0x00001000` | blocks grid insertion | `Actor_GridLink` returns early when `+0x11c & 0x14000` |
| 25 | `0x02000000` | pending destruction | serviced inline by `Actor_Create` when the cursor reaches such a slot |

## 5. Resolved: the `+0x08` union

`analysis/map-geometry.md` records `entity + 0x08` as the **polyobj index** used by
`VP_GetPolyFromActor`. `SEQ_SetNextState` (`0x47f1xx` family, anchored by the unique string
`"SEQ_SetNextState:"`) writes `piVar1[2]` — byte offset `+0x08` — with a sequence index looked up in the
state table at `DAT_0068e590 + 4 + state * 8`, and then uses it to index a 24-byte-per-entry table at
`DAT_0068e58c + 0x10`.

**Resolved by `verification/scripting-entity-audit.md`: it is a class-keyed union gated by flag bit 15.**
Polyobj actors store the polyobj index there — `0x4976b8` writes `entity+8` together with `0x8000` —
while sprite/sequence actors store the animation sequence index, and `SEQ_SetNextState` explicitly
*rejects* entities carrying `0x8000` (`"SEQ_SetNextState: Invalid on polyobj"`). The two readings were
never in conflict; each is correct for its own entity class, and the flag bit is the discriminator.
A port must reproduce the union and the guard, not pick one field.
Do not encode either meaning in a port until it is settled.

## 6. Script access path

Scripts reach these fields only through pcode. The `I_EXM*` / `I_EXS*` / `I_DPM*` / `I_DPS*` handlers are the
only opcode handlers that dereference `DAT_005245d0`; they compute
`base + (111 * entityIndex + memberIndex) * 4`, i.e. the bytecode member operand is a **dword index** into
the 111-dword entity. `I_EXS*`/`I_DPS*` use the currently executing entity; `I_EXM*`/`I_DPM*` pop an entity
index from the value stack first.

Because the member operand is a raw dword index with no symbol table in the object file, the entity layout
cannot be completed from bytecode alone — it has to come from the engine's own C code, which is what §3 does.

## 7. Open questions

1. The `+0x08` conflict (§5).
2. Why the allocator's round-robin window (`base + 0xdd91`, ≈128 slots) is smaller than the 512-slot array.
3. Semantics of `DAT_006d4a64`, the index excluded from `countActors`.
4. The `+0x148`…`+0x174` and `+0x178`…`+0x19c` gaps.
5. Whether `+0x54`/`+0x58` are two independent masks or one 64-bit mask (the prim signature takes two
   arguments, which argues for two).
6. The entity message queue: `PC_EntityMsgQueueHead` is only known through `Actor_Destroy`'s drain loop;
   the queue record layout is unrecovered.

## 8. Corrections to earlier notes

- `types/pcode.md` / the type-library audit's claim that the 444-byte entity is "~10 % characterised and
  cannot be finished statically" is now **outdated**: §3 pins 30 fields with disassembly evidence, including
  the collider triple, the velocity triple, the angle triple, both inventory chains, the flag word and the
  grid links. The residual gap is the `+0x148`–`+0x19c` band, not the whole struct.
- The claim that pcode "addresses entity fields by bytecode offset" is confirmed and made precise: the
  operand is a **dword** index, so member *m* is byte `4m`, and the maximum script-visible member index is
  99 for `SCRIPTS.RPC` (which declares `entsize` 400).
