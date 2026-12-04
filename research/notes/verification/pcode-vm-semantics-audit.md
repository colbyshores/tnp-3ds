# Pcode VM semantics audit

- **Subject:** recent VM semantic fixes in the *Take No Prisoners* pcode port
- **Reviewer model:** `litellm/deepseek-v4.1-flash`
- **Scope:** read **only** `src/engine/pcode/vm.c` and `src/engine/pcode/vm.h`. The 6 MB decompile, tests, and other notes were deliberately not read.
- **Mode:** adversarial, code-internal. Engine claims that require the decompile or `rccobj.h`/`opcodes.c`/`object.c` are marked as such rather than assumed.
- **Verdict legend:** `P` = passes as claimed; `R` = refuted / needs correction; `U` = cannot be verified from the two files (not a pass).

No out-of-bounds, use-after-free, or arbitrary-pointer dereference was found in the reviewed paths. The one substantive defect is on the *deposit* side of the string/index model, not on extract.

---

## 1. CALL base — **P**

Claim: `codeBase = code - object->blob` (0x14 bound / 0 raw); CALL target translated `target - codeBase`; entry header +1 (service) vs CALL +2.

Evidence:

```c
// vm.c:1720-1722
if (vm->object != NULL && code >= vm->object->blob &&
    code < vm->object->blob + vm->object->blobSize) {
    codeBase = (size_t)(code - vm->object->blob);
}
```

```c
// vm.c:829-830
hidx = target - codeBase;
if (hidx + 2 > len) {                      /* code address or its header is OOB */
```

```c
// vm.c:875
*pcOut = hidx + 2;                         /* body follows the 2-byte header */
```

```c
// vm.c:1735
vm->localCount  = (codeBase != 0 && entryPc >= 1) ? (int)code[entryPc - 1] : 0;
```

Assessment:
- `codeBase` is **computed**, not hardcoded: it is `0x14` when `code == blob + OBJECT_HEADER_SIZE` and `0` for a raw/self-test buffer. That is strictly better than the "0x14 bound / 0 raw" phrasing and matches the stated intent.
- CALL consumes a 2-byte header at `hidx` and resumes the body at `hidx + 2` (vm.c:829-830, 875). The entry path consumes a 1-byte header at `entryPc - 1` and its body is `entryPc` (vm.c:1735). The +1 vs +2 distinction is internally consistent and matches the comments' engine citations.
- No memory-safety error: `target < codeBase` faults (vm.c:825-828), `hidx + 2 > len` faults (vm.c:830-833), `argc <= reserve` is enforced (vm.c:848-851), `base + reserve > PC_LOCALS_MAX` faults (vm.c:852-855), and `sp >= argc` is checked before any mutation (vm.c:838-841).

Residual (not a fail):
- `code >= blob && code < blob + blobSize` is a relational comparison between pointers that may not share an object in C terms; practically fine for blob-backed buffers, formally UB. Only a code-cleanliness note.
- The claim that the operands are *object-base-relative* is an engine fact; it is documented but not provable from vm.c/vm.h alone.

---

## 2. Entity index — **P**

Claim: I_SELF pushes the self INDEX; EXM*/DPM* pop index -> `poolBase + index*444 + m*4`; EXS*/DPS* use selfIndex; bounds `index<512`, `m<111`; no index dereferenced as a pointer.

Evidence:

```c
// vm.c:1817-1821
if (vm->entityPoolBase == NULL) {
    pcvm_probe(instr.opcode, PCVM_UNIMPLEMENTED, -1, -1);
    PCVM_SET_FAULT(PCVM_UNIMPLEMENTED);
}
PCVM_PUSH(pc_entity(vm->selfIndex));
```

```c
// vm.c:1253-1258
if (index < 0 || index >= PC_ENTITY_MAX_SLOTS) {
    vm->fault = PCVM_ENTITY_RANGE;
    return NULL;
}
return (uint8_t *)vm->entityPoolBase
     + (size_t)index * (size_t)PC_ENTITY_SIZE_BYTES
     + (size_t)member * 4u;
```

```c
// vm.c:1236
if (member >= (unsigned)PC_ENTITY_MEMBER_COUNT) {   /* 4*member + 4 > 444 */
```

```c
// vm.c:1282-1288  (EXM: entity index popped from the top)
if (scope == PC_SCOPE_MEMBER) {      /* pop the entity index (top) */
    PcodeValue ref;
    if (vm_pop(vm, &ref) != 0) {
        return -1;
    }
    index = ref.v.i;
```

```c
// vm.c:1332-1341  (DPM: index on top, value below)
need = (scope == PC_SCOPE_MEMBER) ? 2 : 1;   /* entity index + value, or value alone */
...
index = ref.v.i;
```

Assessment:
- `I_SELF` pushes `pc_entity(vm->selfIndex)` — an index, not `selfEntity` (vm.c:1821; constructor vm.c:620-627 stores `index` in `v.i`). The M/S ops derive the address from `entityPoolBase` and the index; `selfEntity` is only a convenience mirror for host prims.
- Arithmetic is safe even at the maximum: `511*444 + 110*4 = 227324 < 512*444 = 227328`, so `index < 512` and `member < 111` together stay inside the 512-slot pool. `PC_ENTITY_MEMBER_COUNT` is 111 and `PC_ENTITY_MAX_SLOTS` is 512 (vm.h:51,63).
- No integer is cast to a pointer for a member access; only `entityPoolBase + offset` is formed (vm.c:1257-1259).

Residual (not a fail):
- The popped index is used as `ref.v.i` (extract) without checking `ref.tag == PCV_ENTITY` (vm.c:1287, 1341). A non-entity value is reinterpreted as an index, but `vm_entity_member` still bounds-checks it to `[0,512)`, so this is a type-strictness issue, not OOB. Same pattern in CALLAS (`pc_raw32(&selfVal)`, vm.c:2327).
- That `DPM` expects the index on top (so it is popped before the value) is asserted by the comment and is symmetric with `EXM`; the actual bytecode operand order is an `rccobj.h` fact not visible in these two files. The code's pop order is internally consistent with its own comment.

---

## 3. Permissive extract/deposit — **R**

Claim: extract = raw dword copy tagged by opcode letter; deposit converts only float<->int else stores dword under declared tag; member/self string deposit stores the STRING INDEX not a pointer.

### 3a. Extract — passes with the two documented exceptions

```c
// vm.c:1419-1433
if (slot->tag == want) {
    pushed = *slot;
} else if (slot->tag == (uint8_t)PCV_VOID) {
    pushed = pc_typed_zero(type);          /* PD-V13a */
} else if (slot->tag == (uint8_t)PCV_STRING) {
    pcvm_probe(opcode, PCVM_TYPE, (int)slot->tag, (int)want);
    vm->fault = PCVM_TYPE;                 /* a pointer is not a slot dword */
    return -1;
} else if (want == (uint8_t)PCV_STRING) {
    pushed = pc_from_raw32(pc_raw32(slot), (uint8_t)PCV_STRING_INDEX);
} else {
    pushed = pc_from_raw32(pc_raw32(slot), want);
}
```

Extract is a raw-dword retag for every integer-domain tag; VOID becomes a typed zero and a resolved `PCV_STRING` faults rather than being truncated. Both are deliberate and safe. A resolved string is never fabricated from raw bits.

### 3b. Deposit — **refuted for a resolved `PCV_STRING`**

`pc_type_tag(2)` returns `PCV_STRING`, not `PCV_STRING_INDEX`:

```c
// vm.c:1002
case 2:  return (uint8_t)PCV_STRING;
```

Therefore in `vm_deposit` the `val.tag == want` branch fires *before* the string-index branch:

```c
// vm.c:1476-1496
want = pc_type_tag(type);
if (val.tag == (uint8_t)PCV_VOID) {
    val = pc_typed_zero(type);
} else if (val.tag == want) {
    /* store verbatim */
} else if (want == (uint8_t)PCV_FLOAT) {
    val = pc_float((float)(int32_t)pc_raw32(&val));  /* retail `(float)(int)slot` */
} else if (val.tag == (uint8_t)PCV_FLOAT) {
    val = pc_int((int32_t)val.v.f);
} else if (want == (uint8_t)PCV_STRING) {
    val = pc_from_raw32(pc_raw32(&val), (uint8_t)PCV_STRING_INDEX);
} else {
    val = pc_from_raw32(pc_raw32(&val), want);
}
*slot = val;
```

Consequences:

1. **String target, resolved string value (`strvar = "text"`):**
   `want == PCV_STRING` and `val.tag == PCV_STRING`, so the branch at vm.c:1479 stores the **`const char *` pointer verbatim** into the variable slot. This directly contradicts vm.h's stated invariant that "a string slot holds a string-table INDEX, never a pointer" (vm.h around the PD-V22 paragraph) and the deposit-side claim. It is internally readable by `vm_extract` (tag still `PCV_STRING`), but the slot is no longer the retail image.

2. **Non-string target, resolved string value (e.g. `intvar = "text"`):**
   `want` is `PCV_INT`/`PCV_FLOAT`/`PCV_CODE`/`PCV_ENTITY`, so control reaches vm.c:1495 and applies `pc_raw32(&val)` to a `char *`, i.e. it stores the **low 32 bits of the pointer** (or, for a float target, `(float)` of those low bits). Retail stores the **string-table index dword**. The result is ASLR-dependent and can silently differ run to run; it also loses the index identity.

So the answer to "is a resolved string vs index still distinguished?" is: **yes on extract, no on deposit.** The `PCV_STRING` vs `PCV_STRING_INDEX` tags remain distinct, but the deposit path neither recovers the index nor refuses an untranslatable pointer for G/L targets. Only the member path does.

### 3c. Member/self string deposit — passes

```c
// vm.c:1361-1372
isFloat = (val.tag == (uint8_t)PCV_FLOAT);
if (val.tag == (uint8_t)PCV_STRING) {
    if (!pc_string_index_of(vm, val.v.s, &payload)) {
        pcvm_probe(opcode, PCVM_TYPE, (int)val.tag, pc_type_tag(type));
        vm->fault = PCVM_TYPE;
        return -1;
    }
} else {
    memcpy(&payload, &val.v, sizeof payload);
}
```

`I_DPMS`/`I_DPSS` store the recovered **index** and fault when the pointer is not in the bound table (vm.c:1362-1367). This satisfies the "member string deposit stores the index, not a pointer" claim.

### 3d. Does this re-open a raw-index-as-pointer crash?

**No arbitrary-pointer crash.** Every index -> pointer conversion still goes through a bounded lookup:
- `vm_resolve_string_index` calls `Object_String` and only promotes to `PCV_STRING` when the result is non-NULL (`vm.c:1113-1120`; similarly PUSHS at vm.c:1778-1786).
- Entity indices are bounds-checked to `[0,512)` before pool arithmetic (vm.c:1253-1259).
So a stored integer/truncated pointer is never dereferenced as an arbitrary address.

**But the deposit defect is real:** it reintroduces nondeterministic pointer-bit storage and breaks the "string slot = index" invariant, which is exactly the class the string audit removed. It is a `PCV_STRING`-vs-`PCV_STRING_INDEX` confusion at the deposit boundary, not a new deref.

### 3e. Member F coercion (secondary, lower confidence)

```c
// vm.c:1373-1378
if (type == 1) {                              /* F member: store a float */
    if (!isFloat) {
        float f = (float)(int32_t)payload;
        memcpy(&payload, &f, sizeof payload);
    }
} else if (isFloat) {                         /* non-F member: store an int */
    payload = (uint32_t)(int32_t)val.v.f;
}
```

`isFloat` is false for `PCV_INT`, `PCV_CODE`, `PCV_ENTITY`, and `PCV_STRING_INDEX`, so an `F` member converts **all** of them to float, not just int<->float. If retail's `F` deposit stores the dword verbatim for non-float tags (as the sibling `vm_deposit` comment suggests and the "float<->int only" claim states), this is a divergence for code/entity/index values. Needs a decompile cross-check; flagged, not asserted.

---

## 4. String typed zero = index 0 (not NULL) — **P**

Evidence:

```c
// vm.c:1025-1028
case 0:  return pc_int(0);
case 1:  return pc_float(0.0f);
case 2:  return pc_value((uint8_t)PCV_STRING_INDEX);   /* string-table index 0 */
case 3:  return pc_code(0);
```

`pc_value` zeroes the whole union (vm.c:578-585), so the payload is `v.code == 0`, i.e. string-table **index 0**, with tag `PCV_STRING_INDEX`. It is consumed by the VOID paths on extract (vm.c:1422) and deposit (vm.c:1477-1478). A NULL `char *` is never produced. Claim holds.

---

## 5. JTAB / CALLAS / CALLDAS — **P**

### 5a. JTAB via `Pcode_WalkJumpTable`

```c
// vm.c:2176-2184
jr = Pcode_WalkJumpTable(code, len, &instr, recs, PCVM_JTAB_MAX,
                         &nrec, &endPc);
if (jr != PCODE_DECODE_OK) {
    ...
    PCVM_SET_FAULT(PCVM_DECODE);
}
if (nrec > PCVM_JTAB_MAX) {           /* walk reports the TOTAL count */
    ...
    PCVM_SET_FAULT(PCVM_DECODE);
}
```

- The fixed record cap is 128 (vm.c:491); a walk that reports a total above the cap faults before the scan, so the `for (i < nrec)` loop never reads past `recs[]`.
- Not-taken advances to the next record (`newPc = r->nextAddr` at vm.c:2196, 2239, 2254, 2284), and a taken target is bounds-checked `tgt < 0 || tgt >= len` -> `PCVM_JUMP_TARGET_OOB` (vm.c:2278-2281). `JT_TABLE` additionally rechecks `entryAddr + 2 > len` (vm.c:2259-2262) and bounds `entryAddr` through its range test.
- `JT_END`/range-out resume at `r->nextAddr`; the compile-time width of `JT_DEFAULT` is rejected upstream by `Pcode_DecodeOne`, so the default arm is defensive only.
- Dependency: the direct reads `code[r->addr + 1]` and `pc_rd32(code + r->addr + 1)` (vm.c:2205-2231) trust that `Pcode_WalkJumpTable` validated each record's operand width against `len`. That is an `opcodes.c` fact not visible in vm.c/vm.h. Given that contract, the loop is bounded.

### 5b. CALLAS alt-self

```c
// vm.c:2317-2341
if (vm->entityPoolBase == NULL) {     /* no pool: same fault as the M/S ops */
    pcvm_probe(instr.opcode, PCVM_UNIMPLEMENTED, -1, -1);
    PCVM_SET_FAULT(PCVM_UNIMPLEMENTED);
}
altIndex = (int32_t)pc_raw32(&selfVal);
if (altIndex < 0 || altIndex >= PC_ENTITY_MAX_SLOTS) {
    PCVM_SET_FAULT(PCVM_ENTITY_RANGE);
}
/* Enter the frame FIRST: ... */
if (vm_enter_frame(vm, code, len, instr.nextPc, (size_t)cv, codeBase,
                   &newPc) != 0) {
    goto finished;
}
PcodeVm_SetSelf(vm, vm->entityPoolBase, altIndex);
```

- The alt self is installed **after** `vm_enter_frame` saves the caller's self, so the frame holds the caller's triple and `I_RET` restores it:

```c
// vm.c:887-898
static size_t vm_leave_frame(PcodeVm *vm)
{
    ...
    vm->selfEntity     = f->selfEntity;
    vm->entityPoolBase = f->selfPoolBase;
    vm->selfIndex      = f->selfIndex;
```

  This is correct and matches "restored by RET".
- The prim path (negative `cv`) calls `vm_call_prim` and returns without touching self (vm.c:2316-2321), so the alt self is discarded as claimed.
- On prim path, both `selfVal` and `codeVal` are already popped; that is fine because the call either completes the instruction or faults the VM.

### 5c. CALLDAS

```c
// vm.c:2348-2357
case PC_OP_RAND:           /* needs the process RNG                   */
case PC_OP_CALLDAS:
    /* I_CALLDAS (138) is declared in rccobj.h but PC_Interpret has NO case
     * for it ... */
    pcvm_probe(instr.opcode, PCVM_UNIMPLEMENTED, -1, -1);
    PCVM_SET_FAULT(PCVM_UNIMPLEMENTED);
```

Faults as unimplemented, matching the claim.

Residual: `CALLAS` does not type-check `selfVal` as `PCV_ENTITY` (vm.c:2327); it uses the raw dword. The subsequent `[0,512)` bound keeps it safe, but it is a permissive reinterpretation like the M-op index pop.

---

## Numbered corrections

1. **`vm_deposit`, resolved string into a string G/L slot (vm.c:1479).** Move the `PCV_STRING` handling ahead of the `val.tag == want` short-circuit: if `val.tag == PCV_STRING`, call `pc_string_index_of()` and store `PCV_STRING_INDEX`, or fault if the pointer has no table identity. This restores "string slots hold an index, not a pointer" and matches `I_DPSS`/`I_DPMS`.
2. **`vm_deposit`, resolved string into a non-string G/L slot (vm.c:1481-1495).** Before the int/float conversion chain, resolve `PCV_STRING` to its index (fault if unresolvable). Today vm.c:1495 `pc_raw32(&val)` truncates the `char *` to its low 32 bits for `INT`/`CODE`/`ENTITY` (and vm.c:1481 makes a float from those bits), which is ASLR-dependent and loses the index retail stores.
3. **`vm_deposit_member`, F-member coercion (vm.c:1373-1376).** Restrict the int->float conversion to `val.tag == PCV_INT`; for `PCV_CODE`/`PCV_ENTITY`/`PCV_STRING_INDEX`, store the raw dword under the declared tag, consistent with "deposit converts only float<->int." Confirm against the decompile before applying, since the engine's treatment of non-int, non-float tags on an F store is only partially pinned here.
4. **Type-strictness (defense in depth):** in `vm_extract_member`/`vm_deposit_member` and `CALLAS`, require the popped entity operand to be `PCV_ENTITY` (or at least reject `PCV_STRING`/`PCV_CODE`) instead of reading `v.i`/`pc_raw32` unconditionally (vm.c:1287, 1341, 2327). Bounds checks already prevent OOB; this prevents silent reinterpretation.
5. **Verify the pointer-identity assumption in `pc_string_index_of` (vm.c:1078-1095).** It assumes `Object_String(i)` returns a distinct pointer per table entry for `i < StringCount + ServiceCount`. If `object.c` interns/deduplicates identical text, two indices collapse to one pointer and the first is returned, breaking index identity. This needs an `object.c` check (out of this audit's scope).
6. **Confirm the operand stack order for `I_DPMS`/`I_DPSS`** (index on top, value below) against `rccobj.h`; vm.c:1332-1341 implements one consistent convention but the engine order is not verifiable from vm.c/vm.h.
7. **No action required for the entry-frame window default.** `localCount == 0` maps to `PC_LOCALS_PER_FRAME` (vm.c:791-793); frames remain disjoint and this is not observable behavior. Noted only because it differs from the engine's literal declared 0.

---

### Bottom line

Items 1, 2, 4, and 5 are internally consistent and free of memory-safety errors in the reviewed code. Item 3 is **refuted on the deposit side**: a resolved string deposited into a G/L slot either stores the `char *` itself (string target) or stores truncated pointer bits (non-string target), instead of the string-table index retail stores. That does not re-open an arbitrary-pointer dereference, because all index->pointer paths are table-bounded, but it reintroduces nondeterminism and violates the stated string-slot invariant.
