# Entity runtime spawn — independent adversarial audit

**Subject:** `src/engine/entity/entity.c` + `entity.h` (spawn/pool/layout only).
**Reviewer model:** `litellm/deepseek-v4.1-flash` (drafter is a different model; independent pass).
**Scope:** code only. No decompile, no notes, no tests, no `git`. `map.h` read solely for `MapWorldActor`.
**Not auditable from these files:** "176 checks / 23 maps / 6218 entities / 0 mismatches" — that is a
test-harness claim; nothing in `entity.c/.h` contains, executes, or encodes those counts. It cannot be
confirmed or refuted here and must not be cited as code-validated.

Verdict key: **P** = passes on the code as written; **R** = passes the primary claim but carries a
residual/robustness defect; **U** = unproven / cannot be established from the code.

---

## Item 1 — 444 vs 512 vs member bound — **P**

- `Entity` is a single `uint8_t bytes[444]` (`entity.h:302-304`), so `sizeof(Entity)` is exactly 444
  (alignment 1, no tail padding), and `_Static_assert(sizeof(Entity)==444, …)` at `entity.h:307-308`
  makes any future drift a compile error.
- `ENTITY_MAX_SLOTS 512` (`entity.h:101`) and `_Static_assert(512*444==0x37800)` (`entity.h:309-310`)
  independently pin the engine allocation.
- Member rule: `ENTITY_MEMBER_COUNT = 444/4 = 111` (`entity.h:110`); `Entity_MemberOffset`
  rejects `memberIndex >= 111` with `ENTITY_ERR_RANGE` (`entity.c:242-244`). Accepted m=0..110 → max
  byte offset 440, writing bytes 440..443, wholly inside 444. m=111 (offset 444 = next slot) is
  rejected. Correct.
- **Stride confusion — clean.** There is no `0xb0` literal anywhere in `entity.c`; the pool is
  `Entity slots[512]` (`entity.h:435`) indexed by the C compiler using `sizeof(Entity)=444`. The
  VM-facing pointer is `e->bytes` (`entity.c:747`). `Entity_At`/`Entity_ConstAt` use
  `&pool->slots[slot]` (`entity.c:725,733`). Nothing mixes the 0x1bc entity stride with the 0xb0
  render-object stride. The catastrophe case (indexing 444-byte slots at 0xb0) is not present.

## Item 2 — `liveCount` bounds and takeover decrement — **P (with residual R)**

Under normal pool API the count cannot exceed 512 and cannot go negative:
- A spawn either takes a *free* slot (increment) or reclaims an *in-use + PENDING_DESTROY* slot
  (decrement then re-increment, net 0) — `entity.c:674-693`. A single spawn returns after one
  increment, and at most 512 slots exist, so `liveCount <= 512`. `highWater` (`entity.c:691-693`) is
  monotonic and consistent.
- `Entity_Spawn` full-scan failure increments only `exhausted` and does not touch `liveCount`
  (`entity.c:697`).
- `Entity_Destroy` decrements only behind an `IN_USE` guard, so repeated destroys are idempotent and
  cannot drive the count negative on the module's own paths (`entity.c:709-717`).
- The destructive takeover **does** include the decrement (`entity.c:680`) that the original's
  513/512 overflow lacked — the claimed fix is present.

**Residual R (accounting invariant is not self-defending).** `IN_USE` (bit 31) is set by
`Entity_Init`/`Entity_InitTimed` (`entity.c:430`, flags `0x88000000`). `EntityPool_Init` compensates by
clearing it (`entity.c:644`), but the public `Entity_Init` / `Entity_SetFlags` / `Entity_OrFlags`
applied to a pool slot can set `IN_USE` *without* a matching `liveCount++`; a later `Entity_Destroy`
then decrements a count that never included the slot → unsigned underflow to `0xffffffff`
(`entity.c:717`). Not reachable through `Entity_Spawn`/`Entity_World_Spawn` alone, but the pool does not
enforce the invariant. See correction 2.

## Item 3 — Origin / angle offsets — **P for the code; R for the stated contract wording**

- Origin writes go to `+0x68/+0x6c/+0x70` via `ENTITY_O_ORIGIN_X/Y/Z` (`entity.h:220-222`,
  `entity.c:299-307`): 104/108/112, all < 444. Correct.
- Angle writes go to `+0xa4/+0xa8/+0xac` via `ENTITY_O_YAW/PITCH/ROLL` (`entity.h:226-228`,
  `entity.c:339-348`): 164/168/172, all < 444. Correct. These are the offsets `entity-axis.md` pins
  (yaw/pitch/roll), and the code's comment states the order.
- Deg→rad conversion is the handler form: `(float)((double)degrees * 0.017453293005625408)`
  (`entity.c:410-414`, constant `entity.h:117`), i.e. double multiply, float result. Correct.
- KV wiring (`entity.c:476-517`): `angle` → `+0xa4` (yaw), `pitch` → `+0xa8` (pitch, also clears
  `+0x130`), `yaw` → `+0xac` (roll, also clears `+0x130`). Each writes a member index ≤ 43, so no OOB.
  This matches the header's own table (`entity.h:387-390`) and its "key name ≠ axis name" note
  (`entity.h:403-406`).

**Contract-wording discrepancy (R).** The brief states "heading from the `roll` KV deg→rad." There is
**no `roll` key** in `entity_spawn_keys[]` (`entity.c:597-609`); a map key `roll` is
`ENTITY_KEY_NOT_IN_TABLE` and is dropped. The heading (`+0xa4`, yaw axis) is set from the KV named
`angle`; the KV named `yaw` sets the `+0xac` (roll-axis) slot. So:
- If the intended contract is "the KV named `yaw` writes the roll axis" → **met**.
- If the intended contract is "a KV named `roll` supplies heading" → **not met** (that key does not
  exist). The code follows the documented `0x0051ab90` table; the brief, not the code, is
  mis-stated. This must be reconciled before the claim is repeated.

## Item 4 — Bounds / OOB — **P on pool paths; R on map-input trust**

Pool-side access is in-bounds:
- Spawn slot is `(start+scan) % 512`, always `0..511` (`entity.c:667-671`); the entity pointer is
  `&pool->slots[slot]`.
- All writes funnel through `Entity_SetRaw`, which bounds-checks via `Entity_MemberOffset`
  (`entity.c:259-271`). `Entity_MemberOffset` returns `4*m`, max 440 (`entity.c:245`). No offset inside
  a slot can exceed 443.
- `key_centroid` member offsets: `0x110/0x3c/0x38` = members 68/15/14, all < 111
  (`entity.c:561-570`); no overrun of the 3-element `offsets[]`.
- KV field handling: `ent_field_is`/`ent_field_copy` stop at the 32-byte field bound
  (`entity.c:93-120`); `ent_field_is`'s trailing `name[fieldLen]` read (`entity.c:107`) is only reached
  after all 32 field bytes matched a non-NUL sequence, which forces the name to be ≥32 chars, so the
  read cannot leave the string object. Not an OOB.

**Residual R (untrusted map metadata).**
- `actor_type_value` and `apply_actor_kvs` loop `j < (uint32_t)wa->kvCount`
  (`entity.c:786`, `entity.c:809`). A negative `MapWorldActor.kvCount` casts to a huge unsigned and
  makes `wa->kvIndices[j]` read far past the actor's index array. The loader/`Map_Validate` is
  documented to reject such data (`map.h:759-809`), and `actor_kv` itself range-checks each *index*
  against `map->kvCount` (`entity.c:772-775`), but nothing here guards the *loop count*. Defence-in-depth
  gap, not a defect on shipped data.
- `Entity_World_Spawn` dereferences `map->worldActors[i]` without checking it is non-NULL when
  `worldActorCount > 0` (`entity.c:847-848`); trusted from the loader.

## Item 5 — present / live flag — **P**

- `ENTITY_FLAG_IN_USE = 0x80000000` (bit 31) at `+0x11c` (`entity.h:269-271`, `entity.h:235`).
  `ENTITY_O_FLAGS = 0x11c` → member 71, offset 284 < 444. Correct.
- `Entity_IsPresent` tests that bit (`entity.c:405-408`); `Entity_Spawn` re-inits (which sets it,
  `entity.c:430,685`); `EntityPool_Init` clears it on free slots (`entity.c:644`); `Entity_Destroy`
  clears bit 31 (plus bit 14 and bit 25) (`entity.c:715-716`). `0x88000000` = bit 31 | bit 27; bit 27 is
  the documented unknown init bit, not the live flag. The flag is at `+0x11c`, **not** `+0x28` — the
  header's warning (`entity.h:142-143`) is honoured.

---

## Concrete findings (file:line)

No stride, offset, or `liveCount` OOB exists on the module's normal spawn/destroy paths. Residuals:

1. `entity.c:680` — takeover decrement is correct; the 513/512 overflow is fixed. No change required.
2. `entity.c:717` — `Entity_Destroy` can underflow `liveCount` if `IN_USE` was set outside
   `Entity_Spawn` (e.g. `Entity_Init` on a pool slot, `Entity_SetFlags`/`Entity_OrFlags` with bit 31).
   `liveCount` is not a self-healing invariant.
3. `entity.c:786`, `entity.c:809` — `(uint32_t)wa->kvCount` on a negative count yields a huge loop bound
   → OOB read of `wa->kvIndices`. Only reachable with map data the loader/`Map_Validate` is supposed to
   reject.
4. `entity.c:847-848` — no NULL check on `map->worldActors` when `worldActorCount > 0`.
5. Contract text vs code (item 3): there is no `roll` spawn key; heading (`+0xa4`) comes from `angle`,
   and the `yaw` key writes the `+0xac` roll-axis slot.

## Numbered correction list

1. Keep `ENTITY_SIZE_BYTES`/sizeof(Entity)/static asserts and the m≥111 rejection as-is — no change.
2. Make the pool accounting robust: either document `liveCount` as valid only when slots are mutated
   solely through `Entity_Spawn`/`Entity_Destroy`, or add a setter path that adjusts `liveCount`
   whenever `IN_USE` transitions, and guard `Entity_Destroy`'s decrement (e.g. clamp at 0 / assert) so
   external flag writes cannot underflow the counter.
3. Harden the actor KV loops against `kvCount < 0` (treat negative as 0) before casting to unsigned, so
   a malformed record cannot drive an OOB read of `kvIndices`.
4. Add a NULL guard for `map->worldActors` when `worldActorCount > 0` in `Entity_World_Spawn`.
5. Fix the contract/claim wording: state that heading comes from the `angle` KV into `+0xa4` (yaw) and
   that the `yaw` KV targets `+0xac` (roll axis); remove any claim of a `roll` spawn key.
6. Do not present "176 checks / 23 maps / 6218 entities / 0 mismatches" as code-verified until the
   harness that produces it is named and reviewed; it is not substantiated by `entity.c/.h`.

## 444 vs 0xb0 — explicit statement

`Entity` is 444 (0x1bc) bytes; the render-object array is a separate stride-0xb0 structure that this
module deliberately does not model (`entity.h:11-20`). `EntityPool` stores `Entity slots[512]` and all
indexing is `pool->slots[slot]` / `e->bytes`; no code path multiplies an index by 0xb0 or treats a
0xb0 stride as an entity. 512 × 444 = 0x37800 is statically enforced. The stride mixup that the brief
warns about is absent.
