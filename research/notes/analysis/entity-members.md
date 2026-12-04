# Entity-member access — `I_EXM*` / `I_DPM*` / `I_SELF`

Phase 3, C11. How the pcode VM maps an `I_EXM<type>` / `I_DPM<type>` **member
index** (the `m` operand) to a byte offset in the 444-byte `Entity`, and what the
port does with it.

Evidence: read-only decomp export `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`,
`PC_Interpret` @ `00455a40` (function marker line 79270). Cross-refs:
`analysis/actor-entity.md` §6/§8 (the same rule, independently derived),
`formats/rcc-pcode.md`, `src/engine/pcode/object.h` (Nats record).

---

## 0. Headline — the offset rule is **PINNED**

**The member operand `m` is a raw DWORD index into the entity. Byte offset = `4 * m`.**

Every member-access handler computes the address as

```
DAT_005245d0 + (entityIndex * 0x6f + memberIndex) * 4
```

`0x6f` = 111, and `111 * 4 = 444` = the `Entity` stride (`actor-entity.md` §0/§1:
`DAT_005245d0` is a flat 512×444 array, `EntityFromIndex(i) = base + i*0x1bc`).
So the address is `entityBase + entityIndex*444 + memberIndex*4`, i.e. the member
operand is a dword index and the byte offset within the entity is `4 * memberIndex`.
The deposit handlers spell the same address a second way —
`DAT_005245d0 + memberIndex*4 + entityIndex*0x1bc` (`0x1bc` = 444) — which is the
identical value, confirming the reading rather than a decompiler artifact.

There is **no** per-entity-type member table, **no** Nats-driven index→offset map,
and **no** table lookup of any kind in the handler: the operand is multiplied by 4
and added directly. The compiler is responsible for emitting member indices that
line up with the engine's C layout (from the `establish entity { … }` schema); the
interpreter just does `4 * m`.

### Cited instructions (decomp line numbers)

| opcode | case | lines | what it does |
|---|---|---|---|
| `I_SELF` | `7` | 79362–79365 → 80155–80158 | pushes `DAT_006d4a64` (the **self entity index**) with tag `5` (entity) |
| `I_EXMI..I_EXME` | `0x32..0x36` | 80063–80120 | pop entity index, clamp, read `*(uint*)(DAT_005245d0 + (idx*0x6f + m)*4)` (e.g. 80072), write into the popped slot, tag per type |
| `I_EXSI..I_EXSE` | `0x37..0x3b` | 80121–80159 | same read but with `DAT_006d4a64` (self) substituted for the popped index (e.g. 80124); **pushes** (no pop) |
| `I_DPMI..I_DPME` | `0x4b..0x4f` | 80330–80372 | pop entity index (80336), clamp, pop value (80341), store at `DAT_005245d0 + (m + idx*0x6f)*4` (80348) / `… + m*4 + idx*0x1bc` (80344) |
| `I_DPSI..I_DPSE` | `0x50..0x54` | 80373–80405 | pop value only, store at `DAT_005245d0 + (DAT_006d4a64*0x6f + m)*4` (80382) |

Scope/type grouping matches `rccobj.h`: variable-access opcodes are 5 types
(`I,F,S,C,E`) per scope, scopes grouped `N,G,L,M,S`, so member-extract is
`35 + 3*5 + type = 50..54` (`0x32..0x36`) and member-deposit is `60 + 15 + type =
75..79` (`0x4b..0x4f`). The decomp cases line up exactly.

### Self vs member scope

`I_SELF` pushes the **self entity index** `DAT_006d4a64` (tag entity). The `S`
(self) ops read/write that same `DAT_006d4a64` directly and **do not** pop an
entity from the stack. The `M` (member) ops **pop an entity index** from the value
stack first (`rccobj.h`: `I_EXMI` = `e *[m_1] i`, `I_DPMI` = `d e *[m_1]` — the
entity is on top, the value below it). So `self.health = 5` compiles to
`push 5; I_SELF; I_DPMI health` (value below, self on top).

### Entity-index clamp (member scope only)

The popped entity index is clamped before use:
`if ((int)idx < 0 || 0x1ff < (int)idx) idx = 0;` (e.g. 80068–80070) — out-of-range
indices fall back to entity 0. This matches `actor-entity.md` §1. The **self**
index `DAT_006d4a64` is used unclamped (the engine keeps it in range).

### The member index itself is UNBOUNDED in the binary

`m` is a single operand byte (`*(byte*)puVar16`, 0..255) added directly as a dword
index. The binary does **not** bound-check it: `m >= 111` silently reads/writes the
next entity (or past the array end). The port hardens this (see §2).

### Type letter effect

The type letter does **not** change the width — every member is a 4-byte slot. It
changes only:
- **extract**: the tag attached to the pushed value (`1=int, 2=float, 3=string,
  4=code, 5=entity`), via the epilogues `LAB_00457e9d` (int), `LAB_004581dc`
  (float), `LAB_0045711c` (string), `LAB_0045701d` (code), `LAB_0045707f`/`LAB_0045718c`
  (entity). The 4 raw bytes are read identically for every type.
- **deposit**: a float↔int coercion. Only the `F` cases (`0x4c`, `0x51`) differ
  from the grouped `I/S/C/E` cases (`0x4b,0x4d,0x4e,0x4f` / `0x50,0x52,0x53,0x54`):
  an `F` member stores a float (int→float if the pushed value was int); every
  other member stores an int (float→int if the pushed value was float). A string
  member therefore holds a string-table **index** (a dword), consistent with
  `actor-entity.md` §3 (`+0x1c` "int string index … not a `char*`").

### Nats give names/types only — NOT an offset map

`object.h` Nat record = `name\0  uint8 valueType` (one byte, the `RCCVarType_t`).
There is no offset field. The Nats table names and types members; it does **not**
map a member index to a byte offset. The interpreter never consults Nats for the
address — it uses `4 * m` directly. So the answer to "does the Nats table give an
index→offset mapping?" is **no**: names + value types only.

---

## 1. What the port does now (`src/engine/pcode/vm.c` / `vm.h`)

`PcodeVm.selfEntity` is a `void *` the caller points at a real **444-byte** entity
buffer (borrowed). New accessor (additive to `vm.h`):

```c
void PcodeVm_SetSelfEntity(PcodeVm *vm, void *entity);   /* NULL unbinds */
```

With an entity bound:

- **`I_SELF`** pushes a `PCV_ENTITY` carrying the self-entity pointer (the port has
  a single entity and no entity-index space, so the pointer *is* the reference).
- **`I_EXM<type>`** pops the entity reference (stack effect matches the engine),
  reads the 4-byte member at `selfEntity + 4*m`, and pushes it tagged per the type
  letter (int / float / string-index / code / entity).
- **`I_DPM<type>`** pops the entity reference then the value and stores the value's
  32-bit form at `selfEntity + 4*m`, with the same float↔int coercion as the engine.
- **`I_EXS<type>` / `I_DPS<type>`** (self scope) do the same access without popping
  an entity reference (self is implicit), matching the engine.

With **no** entity bound (`selfEntity == NULL`) all of `I_SELF` and the M/S ops
fault `PCVM_UNIMPLEMENTED` — the prior stage's fault, retained so the existing
"needs selfEntity" tests stay green.

### PORT DECISION PD-V23 — single-entity model

The engine indexes a 512-entity array with the popped entity index; `PcodeVm` has
exactly one entity (`selfEntity`) and no array. So the `M`-scope ops **consume** the
popped entity reference but always address `selfEntity`. For the overwhelmingly
common `I_SELF; I_EXM…` / `…; I_SELF; I_DPM…` sequences (self-referential member
access) this is byte-for-byte the engine's behaviour, because `I_SELF` pushes the
self entity and the member op reads the self entity. A cross-entity access
(`somePrimReturningOtherEntity; I_EXM…`) would read `selfEntity` instead of the
other entity — a known, documented limitation of the single-entity port, not a
silent wrong-byte read. The stack effects (pop counts, replace-vs-push) match the
engine exactly in all cases.

### Hardening (stricter than the original, on purpose)

- **Member-index bound**: `4*m + 4 > 444` (i.e. `m >= 111`) faults
  `PCVM_MEMBER_RANGE` instead of spilling into the next entity. Checked **before**
  any pop, so a bad index never mutates the stack (PD-V14 discipline).
- **Resolved-string deposit**: storing a resolved `PCV_STRING` (a pointer) into a
  4-byte member faults `PCVM_TYPE` — a pointer is not a member dword. A
  `PCV_STRING_INDEX` round-trips as the index (matches the engine storing a string
  index).
- Entity buffer is read/written little-endian (the engine's x86 layout), so the
  synthetic entity is byte-compatible with the real one on any host.

---

## 2. Open / not pinned here

- The engine's entity-index clamp (0..511 → else 0) is engine-array-specific; the
  single-entity port has no analogue and does not reproduce it (the reference is
  consumed, not used).
- `DAT_006d4a64` (the self index) is the same global `actor-entity.md` §1 lists as
  "entity index excluded from `countActors` scans (role not established)"; here it
  is unambiguously the interpreter's current-self index. The two roles are not
  reconciled here.
- The `establish entity` schema → member-index assignment lives in the compiler
  (`rcc`), not the interpreter; this note pins the interpreter's `4*m` rule only.
