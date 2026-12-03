# Phase 3 — `.RPC` object loader audit (`object.c` / `object.h` / `object.md`)

**Reviewer model (provenance):** `litellm/deepseek-v4.1-flash` (independent adversarial pass,
not the drafting model).
**Scope:** `src/engine/pcode/object.c`, `src/engine/pcode/object.h`,
`src/engine/pcode/object.md` only. No decompile, no other notes, no tests, no git.
**Verdict legend:** **P** = passes the check as written; **R** = fails / claim refuted;
**U** = cannot be decided from the three permitted files.

---

## Summary

| # | Check | Verdict |
|---|---|---|
| 1 | Version gate: major hard-reject, minor warn-only, offsets 8 / 0xc, non-inverted | **P** |
| 2 | Six-table parse: all six, defensible order, counts bounded, record widths | **P** (safety/order) / **U** (prim/nat width truth) |
| 3 | `field2` left unknown (honest), not quietly used | **R** |
| 4 | `entitySize` is a debug print, not an assertion of 444 | **P** |
| 5 | First-match case-insensitive lookup; Rhoid/RHOID duplicate | **P** |
| 6 | OOB read / unsigned underflow / infinite loop on truncated/zero tables | **P** (reads) with one init/free dependency |

No out-of-bounds read and no inverted/wrong version gate was found. The material defects are
(3) the field-2 meaning is assigned and load-bearing, contradicting the "must stay unknown"
contract, with a concrete API bug for Nat records, and (6) `Object_Free` relies on an
undocumented zero-fill from `PAL_Mem_Alloc`.

---

## 1. Version gate — **P**

- Magic is checked first (`object.c:410-412`, `magic_matches` `object.c:228-239`), after the
  `len < 0x14` guard (`object.c:407-409`), so bytes 0..19 are known readable before any header
  field is decoded. `OBJECT_MAGIC_SIZE == 8` and the loop includes byte 7 (the NUL), matching
  `"RCC-OBJ\0"` (`object.h:122-123`).
- **Major = hard reject.** `object.c:413-415` reads `blob + 8` and returns
  `OBJECT_ERR_VERSION` on any value other than `OBJECT_MAJOR_REQUIRED == 2`
  (`object.h:136`). Correct: refusal, not a warning.
- **Minor = warning only.** `object.c:436` reads `blob + 0x0c`; `object.c:548-550` warns
  only when `minorVersion != OBJECT_MINOR_PREFERRED (17)`, then keeps loading. The comparison
  is `!=`, i.e. **not inverted**; `2.1` warns and loads, `2.17` is silent. Correct.
- **Offsets are correct:** major at `obj+8`, minor at `obj+0xc`, `infoOffset` at `obj+0x10`
  (`object.c:424`). Header size 0x14 = magic(8)+major(4)+minor(4)+infoOffset(4)
  (`object.h:129`) makes all three reads in-bounds.

Caveat: minor is read only after `infoOffset` passes the range gate (`object.c:424-436`), so an
object with a bad `infoOffset` fails without ever emitting the minor warning. That is a
reasonable ordering, not a violation.

## 2. Six-table parse — **P** (safety/order), **U** (record-width truth)

- All six are parsed: Services `KIND_CODE` (`object.c:443`), Routines `KIND_CODE`
  (`object.c:445`), Prims `KIND_PRIM` (`object.c:448`), Nats `KIND_NAT` (`object.c:451`),
  `entitySize` (`object.c:454`), `globalCount` (`object.c:457`), then `stringCount` +
  offsets (`object.c:459-483`). Order matches `object.md:31-39`. Defensible.
- **Counts are bounded before allocation/iteration.** `parse_named_table` reads the count,
  then rejects `count > room / minRecord` where `room = c->size - c->pos` and `minRecord` is
  the 1-byte-name minimum for the kind (`object.c:325-335`, `kind_min_record` `object.c:300-309`).
  `c->pos <= c->size` is an invariant of the cursor, so `room` cannot underflow. `stringCount`
  gets the analogous `> (c.size - c.pos)/4` plus overflow check (`object.c:465-466`). A malicious
  count therefore cannot overrun the blob; at worst the loop returns `OBJECT_ERR_TRUNCATED`
  because a variable-length record does not fit. This is sound.
- Record reads match the code's own table: Services/Routines `name\0 + u32 + u16`
  (`object.c:361-366`); Prims `name\0 + u16 + u8` (`object.c:367-373`); Nats `name\0 + u8`
  (`object.c:374-380`). These match `object.h:47-56` and `object.md:44-48`.
- **Divergence from the stated contract:** the brief says every record is
  `name\0 + 4-byte address + 2-byte field`. The implementation does *not* do that for Prims or
  Nats. The code is internally consistent with the repo's detailed doc, but the "uniform 4+2"
  contract and the code cannot both be true. Verifying which is correct requires the binary or
  the shipped files, which are outside this review's allotted sources, hence **U** on the width
  truth. This is not a memory-safety bug in itself. See correction 4.
- Note (hardening, not a bug): the count bound reserves only enough room for the table being
  parsed, not for the following tables, so a hostile `serviceCount` can force an allocation of
  roughly `len/minRecord * sizeof(ObjectEntry)` (~3x blob) before the later table fails. Bounded
  by input, so acceptable, but it is an amplification factor.

## 3. `field2` meaning — **R**

The contract for this review says the 2-byte field's meaning is **unknown and must stay marked
unknown**. The code does the opposite: it assigns meaning and makes it load-bearing.

- `object.c:366` stores the `u16` into `field2` for Services/Routines; the header names it
  `sourceFileIndex` (`object.h:243-244`).
- It is used to drive diagnostics: `object.c:566` and `object.c:573` resolve
  `(int16_t)field2` through `Object_String` and warn `unresolvableSource`.
- `Object_SourceFile` returns `Object_String(o, (int16_t)entry->field2)` (`object.c:853-859`).
- For Prims, `field2` is treated as the native identity and used by
  `Object_FindPrimByIdentity` (`object.c:786-802`).

So the answer to the check is: **not kept unknown, and used** — though it is documented loudly
rather than "quietly." The proof in `object.h:57-68` cites decompiled addresses that are not in
the permitted review set, so from the code alone the meaning is an unverifiable assertion. If
the "must stay unknown" bar is authoritative, this is a fail.

**Concrete latent bug from the assignment:** `Object_SourceFile` cannot honor its own documented
contract. `object.h:420-422` says it returns NULL for a Prim or Nat record; the function has no
table/kind information, so it blindly resolves `field2`. A Nat entry has `field2 == 0` (zeroed at
`object.c:354` and never set by the `KIND_NAT` branch), so for any object with `stringCount > 0`
`Object_SourceFile(o, natEntry)` returns **string 0**, not NULL. Prims happen to return NULL only
because `0xffff - i` cast to `int16_t` is negative on shipped data (`object.c:858`), which is
accidental, not designed. The loader's internal warning loops never pass Nat/Prim entries, so the
parse itself is unaffected; this is an API-correctness defect.

## 4. `entitySize` — **P**

- Read once into `o->entitySize` (`object.c:454`).
- Used only in the warning branch: `if (o->entitySize != OBJECT_ENTITY_SIZE_ENGINE)` →
  `warn_entsize` (`object.c:551-553`, `warn_entsize` `object.c:214-224`), which prints
  `"entsize is <file>, actual is <444>"`. `OBJECT_ENTITY_SIZE_ENGINE == 0x1bc == 444`
  (`object.h:152`).
- No `assert`, no `OBJECT_ERR_*`, and `entitySize` is not used in any region/size computation or
  in `Object_Describe`. `332`/`400` both load with a warning as claimed. Correct.

## 5. Lookup — **P**

- `find_by_name` is a linear scan returning the **first** hit (`object.c:678-695`); lookup
  functions preserve table/file order.
- `name_equal_ci` folds ASCII A–Z to a–z on both sides and terminates on `'\0'`
  (`object.c:116-131`), giving case-insensitive equality with first-match semantics. This is the
  behavior the header promises (`object.h:359-372`).
- The Rhoid/RHOID collision is therefore deterministic: the earlier record wins, which is exactly
  the documented `__strcmpi` first-hit behavior. No "prefer exact case" logic exists, so there is
  no silent wrong pick. Table order is preserved by the parser, so the answer is stable.
- Minor: folding is ASCII-only, so non-ASCII bytes would not match a locale-aware `strcmpi`.
  The shipped names are ASCII, and `__strcmpi` is byte-wise ASCII in practice, so this is
  acceptable. `name_equal_ci` also trusts both operands to be NUL-terminated; parsed names are
  guaranteed terminated by `cur_name`, and the caller's lookup key is a normal C string.
- `index_of` (`object.c:697-715`) re-scans by pointer identity; correct, if slightly O(n²) per
  call. Not a defect.

## 6. OOB / underflow / infinite loop — **P** on reads, with an init/free dependency

- **Cursor is bounded.** `cur_u32`/`cur_u16` use `c->size - c->pos < N`, and `cur_u8` uses
  `pos >= size` (`object.c:48-76`). `c->pos` starts at `infoOffset < len` and only advances by
  helper-checked amounts, and `cur_name` advances only while `pos < size` then consumes the NUL
  (`object.c:84-97`), so `pos` never exceeds `size` and the subtractions cannot underflow.
- **Names:** a missing NUL before end-of-blob is `OBJECT_ERR_TRUNCATED` (`object.c:357-360`); no
  unbounded scan, no infinite loop.
- **Strings:** every offset is checked to lie in `[0x14, infoOffset)` and to terminate before
  `infoOffset` before being used (`object.c:499-518`); `Object_String` can therefore only return
  a pointer into the blob.
- **Code:** every live Service/Routine address is checked into `[0x14, heapStart)` and
  `OBJECT_CODEADDR_NONE` is exempted (`object.c:282-288`, `527-538`); `Object_CodeAt` re-checks
  and computes `avail = end - addr` with `addr < end` (`object.c:869-890`), so no underflow and
  no walk past the code region.
- **Zero count:** `parse_named_table` returns `OBJECT_OK` with a NULL array when `count == 0`
  (`object.c:336-338`); loops over count 0 do nothing. No divide-by-zero (`minRecord` is never 0)
  and no infinite loop.
- **Overflow:** both `count * sizeof(ObjectEntry)` and `stringCount * sizeof(u32)` are guarded
  with `need / sizeof != count` (`object.c:332-335`, `462-466`).

**Dependency / latent issue (not an OOB read):** `Object_Load` calls `PAL_Mem_Alloc(sizeof *o)`
and then assigns `o->services/routines/prims/nats/stringOffsets` only as each table is reached
(`object.c:429-483`). On any early parse failure it calls `Object_Free(o)` (`object.c:485-488`),
which frees all five pointer fields (`object.c:587-598`). Fields for tables not yet parsed — and
`stringOffsets` whenever `stringCount == 0`, since `o->stringOffsets` is assigned only inside the
`stringCount > 0` branch — are read by `Object_Free` without ever being initialized by this code.
This is only safe if `PAL_Mem_Alloc` zero-fills. The file itself asserts that it does
(`object.c:344`), but the same comment claims "the invariants do not depend on that promise,"
which is false at the struct level. `pal.h` is outside the permitted sources, so the guarantee
cannot be confirmed here. See correction 1.

---

## Out-of-bounds / wrong-gate findings

- **Wrong gate:** none. Major `!= 2` is a hard error (`object.c:413-415`); minor `!= 17` is a
  warning (`object.c:548-550`); neither comparison is inverted.
- **OOB read:** none found. Every blob access is length-checked through the cursor or a
  pre-validated offset (`object.c:48-97`, `228-239`, `499-518`, `527-538`, `869-890`).
- **Unsigned underflow:** none in the parse; `c->size - c->pos`, `heapStart - 0x14`,
  `infoOffset - heapStart`, `end - addr` all operate on proven-ordered values.
- **Infinite loop:** none; all loops are count- or size-bounded.

---

## Numbered correction list

1. **Initialize the whole `PcodeObject` before any parse can fail.** Immediately after
   `PAL_Mem_Alloc` (`object.c:429`), zero every pointer/count field (`services`, `routines`,
   `prims`, `nats`, `stringOffsets` and the counts), or `memset(o, 0, sizeof *o)`, and set
   `o->stringOffsets = NULL` explicitly when `stringCount == 0`. As written, `Object_Free`
   (`object.c:587-598`) depends on `PAL_Mem_Alloc` zero-filling on every early-failure path and
   in the zero-string case; do not leave that undocumented. Alternatively validate `pal.h` and
   cite the guarantee explicitly instead of the contradictory comment at `object.c:344-345`.
2. **Resolve the `field2` contract contradiction.** Either (a) keep the 2-byte field uninterpreted
   as the review contract requires, or (b) if the source-file reading is retained, make it
   explicitly non-load-bearing and clearly labelled as an external-evidence inference, not a code
   fact. Today it drives warnings (`object.c:566,573`), `Object_SourceFile` (`object.c:858`) and
   prim identity (`object.c:797`).
3. **Fix `Object_SourceFile` for Nat (and any non-Services/Routines entry).** It currently cannot
   satisfy `object.h:420-422`: a Nat entry has `field2 == 0` (`object.c:354`) and therefore
   resolves to string 0 (`object.c:858`). Carry the record kind/table on `ObjectEntry` (or pass
   the table) and return NULL unless the entry is a Service/Routine. Prim returning NULL today is
   incidental (`0xffff - i` cast to `int16_t`), not a designed guard.
4. **Confirm the Prim/Nat record shapes before treating the uniform `name\0 + u32 + u16` statement
   as authoritative.** `object.c:367-380` parses `u16+u8` and `u8`; if the brief's uniform 4+2
   layout is correct, those two tables are misparsed and every later table desynchronizes. This is
   **U** from the permitted sources; it needs the binary or a shipped-object re-parse to settle.
5. **Stop using `int16_t` for a 16-bit string index unless 32767 is a hard format bound.**
   `Object_SourceFile` (`object.c:858`) and the warning loops (`object.c:566,573`) truncate a
   `field2` above 32767 to a negative index and silently resolve to NULL. Use a validated
   non-negative `int32_t`/`uint32_t` index (retail's "signed short" reading should be confirmed,
   not assumed).
6. **Optional hardening:** tighten `parse_named_table`'s count bound (`object.c:328-329`) to also
   reserve the minimum bytes for the remaining tables, to remove the ~3x-blob allocation
   amplification on a hostile `serviceCount`. Not required for memory safety.
7. **Document the ASCII-only case fold** as intentional in `Object_Find*` (`object.c:116-131`);
   it is correct for these ASCII symbol tables but differs from a locale-aware `strcmpi`.
8. **Re-verify the "335 synthetic + 36 real checks" claim separately.** It is a test-count claim,
   not visible in `object.c`/`object.h`/`object.md` except as prose (`object.md:148-157`), so it is
   **U** here and does not substitute for the code review above.
