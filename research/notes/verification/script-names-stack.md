# Verification: script names stack

- Model reviewed by: litellm/deepseek-v4.1-flash (variant: high)
- Role: adversarial verifier (no source edits)
- Date: 2026-12-22
- Subject: `src/engine/pcode` — object.c `Object_StringIdentity` / vm.c `pc_string_index_of`; prims.c `primi_name_id`, `prim_find_actor_named`, `prim_find_all_actors_named`, prims_query.c `prim_count_actors_named`; prims.c `prim_normalize`, `prim_acos`; vm.c `vm_drop`, `I_CVFI`; values.c `Pcode_ValueConvert`.
- Evidence: `evidence/tnp_decompiled.c` (`0x44f0c0`, `0x44f160`, `0x44f230`, `0x45bee0`, `0x45bf80`, `PC_Interpret`), `evidence/SCRIPTS.RPC`, `evidence/rpc_dis`.

## Method / measurements

Built throwaway probes under `/tmp/kilo/probe` against the real `object.c`/`vm.c`/`values.c`/`prims.c`/`prims_query.c` and loaded `evidence/SCRIPTS.RPC`:

- `SCRIPTS.RPC`: `stringCount=2325`, `serviceCount=345`, `routines=1242`.
- Shipped string offsets: `unsorted=0`, duplicate offsets `0`, duplicate text `0`.
- `Object_StringIdentity` round-trip over all 2325 heap strings + all 345 service names: 0 mismatches.
- `Object_StringIdentity(mid-string pointer)` -> `-1`; `Object_StringIdentity(heap copy)` -> `-1`; empty/unknown -> `-1` (no dereference).
- All 517 `findActorNamed`, 9 `findAllActorsNamed`, 3 `countActorsNamed` disassembled call sites: literal args are table `PUSHS` indices; non-literal args are `I_EXLS`/`I_EXSS`/`I_EXMS` (indices) or `I_EXSC` (code dword). No `I_PUSHF` argument at a direct call site.
- 619 `I_CVFI` sites: 453 from `EXNF`, 10 from `EXLS 04` (`StockBackpack`), etc. `StockBackpack @0x34380` stores the string returned by `invDropCode` in local string 4 via `DPLS`, then `EXLS 04; CVFI` into float members 10..14. This is the shipped CVFI-on-index path and it works (`PCV_STRING_INDEX` -> `INT` index in `values.c`).
- `prim:normalize` and `prim:acos`: 0 call sites in `SCRIPTS.RPC` (latent paths only).

## Findings

### F1 — vm_deposit resolves only heap strings, maps service names / host strings to index 0
- **Severity:** Medium-High (silent data corruption, wrong string after store)
- **Location:** `src/engine/pcode/vm.c:1486-1498` (compare `src/engine/pcode/vm.c:1086-1094`, `object.c:865-890`)
- **Evidence:** `vm_deposit` does `uint32_t n = Object_StringCount(vm->object);` (= `o->stringCount` only) and scans `Object_String(o, i)` for `i < n` by pointer equality, then stores `hit < 0 ? 0 : hit`. But the runtime table is `stringCount + serviceCount` (see `Object_String`, `object.c:895-907`), and `Object_StringIdentity` explicitly handles service names (`object.c:886-889`). `PUSHS` resolves any table index including service names to a `PCV_STRING` pointer (`vm.c:1815-1827`).
- **Concrete failing scenario (verified with a VM probe on SCRIPTS.RPC):** service-only name `"AmbientSound"` is index 2325 (`>= stringCount`). Bytecode `PUSHS 2325; DPLS 0; EXLS 0` stores `0` (the heap string `"scriptdef.h"`), not `2325`. `Object_StringIdentity` on the same pointer correctly returns `2325`. Any accepted object whose script stores a service-name literal in a local/global gets index 0 silently. Separately, a `PCV_STRING` with no table identity (host natural from `set_string_natural` / `getPlayerName`, `prims_player.c:190-205`) is also silently aliased to index 0 instead of faulting; member deposit (`pc_string_index_of`, `vm.c:1372-1377`) faults `PCVM_TYPE` for the same input.
- **Fix:** In `vm_deposit`, replace the private scan with `pc_string_index_of(vm, val.v.s, &idx)` and fault `PCVM_TYPE` on failure (consistent with `vm_deposit_member`), or at minimum scan `stringCount + serviceCount` and never map a miss to 0.

### F2 — Object_StringIdentity binary search assumes ascending offsets the loader never enforces
- **Severity:** Medium (accepted-object correctness; no crash)
- **Location:** `src/engine/pcode/object.c:871-884`; loader validation `object.c:498-522`; offsets read `object.c:461-483`
- **Evidence:** `Object_StringIdentity` range-checks with `stringOffsets[0]` / `stringOffsets[stringCount-1]` and binary-searches under the comment "The loader walks the heap once, so stringOffsets ascends." `Object_Load` validates each offset is in `[HEADER, infoOffset)` and NUL-terminated, but never checks monotonicity or uniqueness.
- **Concrete failing scenario (verified with a probe on a modified SCRIPTS.RPC copy):** swapping offsets at indices 10 and 20 still loads with `Object_Load() == OBJECT_OK`; `Object_StringIdentity` then returns `-1` for 4 valid strings (idx 10,11,19,20) because `stringOffsets[0]`/last no longer bound the search properly / binary search misses. Setting `offsets[20] = offsets[10]` also loads OK; `Object_StringIdentity(Object_String(20))` returns 10, collapsing two distinct table indices (observable in CVFI/deposit/index round-trips; retail index equality keeps them distinct).
- **Fix:** In `Object_Load`, require `stringOffsets[i] > stringOffsets[i-1]` (strictly ascending, rejecting duplicates) and store `min`/`max`, or use a linear scan / hash map in `Object_StringIdentity` instead of assuming order. Also guard the upper bound against `stringOffsets[0] > stringOffsets[last]`.

### F3 — Name prims diverge from retail's float conversion for out-of-range / NaN float arguments
- **Severity:** Medium (latent in shipped SCRIPTS.RPC; wrong actor match for float args)
- **Location:** `src/engine/pcode/prims.c:2126-2136` (`primi_name_id`), `prims.c:646-667` (`arg_as_index`); evidence `tnp_decompiled.c:70187-70199`, `70226-70238`, `70267-70276`
- **Evidence:** Retail's three functions do `if (tag == 2) { lVar = FUN_0043e510(); } else raw dword;` where `FUN_0043e510` is bare `fistp qword` and the result is truncated to 32 bits. `arg_as_index` rejects `f >= 2^31` or `f < -2^31` or NaN and returns `-1`. Thus retail's low dword for `2^32f` or NaN is 0 (`0x8000000000000000` indefinite low dword 0), and for `2^31f` is `0x80000000`; the port returns `-1`.
- **Concrete failing scenario (verified with VM probe on SCRIPTS.RPC):** actor slot 0 live with `+0x1c == 0`, self = 511. Bytecode `PUSHF 4294967296.0f; CALLD prim:findActorNamed` returns `-1` (tag 5) in the port, while retail's fistp-then-low-dword gives 0 and matches slot 0. `PUSHF 0.0f` returns slot 0 in both. Same issue for `findAllActorsNamed` / `countActorsNamed` (shared `primi_name_id`) and for NaN.
- **Fix:** Compute the same 64-bit `fistp` result then truncate to `int32_t` (or explicitly emulate low-dword semantics for out-of-int32/NaN) instead of returning `-1`; do not use `lrintf` range guards that change the low dword.

### F4 — Other places still treat a `PCV_STRING` pointer as a number (raw dword truncation)
- **Severity:** Medium (latent for scripts passing text to numeric prims / JTAB)
- **Locations:**
  - `src/engine/pcode/prims_internal.h:28-49` — `primi_int` / `primi_float`: any non-float tag returns `a->v.i`, so a `PCV_STRING` returns the low 32 bits of the host pointer (ASLR-dependent); used throughout `prims_query.c`, `prims_player.c`, `prims_motion.c`.
  - `src/engine/pcode/prims.c:2259-2312` — `copyFloatToInt` / `copyIntToFloat` directly copy `args[0].v.i` for any non-int/non-float tag, including `PCV_STRING`.
  - `src/engine/pcode/vm.c:2240-2247` — `JTAB` non-float selector uses `pc_raw32(&key)`; a `PCV_STRING` selector becomes the pointer low dword instead of its table index.
  - Inverse direction: `arg_as_float` (`prims.c:628-633`) rejects `PCV_STRING`/`PCV_CODE`/`PCV_ENTITY` where retail's `tag != 2` ladder reads the raw dword; `copyFloatToInt`/`copyIntToFloat` are explicitly documented as raw-slot ops, but their raw slot in retail is the string index, not the port pointer.
- **Concrete failing scenario:** `PUSHS <table index>; CALLD prim:distToActor` (or any `primi_int`/`primi_float` prim, `JTAB`, `copyFloatToInt`): retail reads the string-table index; the port reads the low 32 bits of the object-blob pointer, which changes with ASLR and does not match the index. `primi_name_id` was fixed to route `PCV_STRING` through `Object_StringIdentity`; these prims were not. No shipped call site in `SCRIPTS.RPC` passes a literal string directly to a numeric prim (all `PUSHS`->`CALLD` pairs are name/text prims), so this is currently latent for shipped scripts.
- **Fix:** Route every numeric primitive argument through a shared `pc_argument_int`/`pc_argument_float` that resolves a `PCV_STRING` via `Object_StringIdentity` (and `PCV_STRING_INDEX` via its payload), matching retail's raw tag-3 index. For JTAB convert a `PCV_STRING` selector to its table index before selecting; for `copyFloatToInt`/`copyIntToFloat`, convert `PCV_STRING` to its index first.

### F5 — CVFI faults on strings without a table identity; out-of-range/NaN CVFI differs from retail
- **Severity:** Low-Medium (host-string CVFI aborts the process; numeric edge differs)
- **Location:** `src/engine/pcode/vm.c:1939-1953`; `src/engine/pcode/values.c:568-586`; retail cases in `tnp_decompiled.c` `case 0x72` (around 78311-78322)
- **Evidence:** Retail `case 0x72` (I_CVFI): if input tag != 2 it simply writes tag 1 and leaves the dword unchanged; if tag == 2 it calls `FUN_0043e510` and stores the low dword. The port's VM pre-resolves only `PCV_STRING` with table identity (`pc_string_index_of`); a `PCV_STRING` with no identity remains tag 3 when passed to `Pcode_ValueConvert`, whose `pcv_raw` only rewrites `PCV_ENTITY`/`PCV_CODE`/`PCV_STRING_INDEX` to `PCV_INT`, so `pcv_is_numeric` fails and returns `PCODE_VALUE_ERR_TYPE` -> `PCVM_TYPE` fault. Entities, code addresses and `PCV_STRING_INDEX` do convert correctly (verified: `Pcode_ValueConvert` retags them to int with the same payload). Separately, `values.c:580-584` returns `INT32_MIN` for out-of-range/NaN floats, whereas retail stores the low dword of the x87 integer indefinite (`0` per the file's own PD1 comment).
- **Concrete failing scenario (verified with VM probe):** bind a host string to a natural (as `getPlayerName` does via `set_string_natural`) and execute `EXNS <nat>; I_CVFI`: port returns `rc=6` / `fault=type-error` and leaves `sp=0`; retail would retag the tag-3 dword to int and continue. `PUSHF NaN; I_CVFI` returns `-2147483648` in the port vs `0` in retail (`values.c` PD1).
- **Fix:** For CVFI/other raw conversions, decide and document the no-identity string policy: either fault before mutating (consistent with `vm_deposit_member` but divergent from retail) or preserve the raw payload by retagging to int (retail's tag != 2 rule). Fix out-of-range/NaN CVFI to return `0` if bit-faithful to retail is desired, or keep PD1 and record the divergence as intentional.

### F6 — prim_acos / prim_normalize diverge on arg tags / precision (latent; no shipped callers)
- **Severity:** Low
- **Location:** `src/engine/pcode/prims.c:927-937` (`prim_acos`), `prims.c:2457-2483` (`prim_normalize`), `prims.c:628-633` (`arg_as_float`); evidence `tnp_decompiled.c:82443-82480` (`FUN_0045bee0`), `82483-82496` (`FUN_0045bf80`)
- **Evidence:** `prim_acos` uses `acosf(x)`; retail `FUN_0045bf80` calls the CRT `acos` in double precision (`double dVar1 = acos(in_stack_00000000);`) and casts the result to float before pushing. That is double-rounding versus correctly-rounded `acosf`, which can differ by 1 ulp near domain boundaries. `prim_normalize` uses `sqrtf` and `arg_as_float`, which rejects `PCV_STRING`/`PCV_CODE`/`PCV_ENTITY`; retail `FUN_0045bee0`'s `else` arm reads the raw dword as `(float)(int)*param_2` for every non-tag-2 value (so a tag-3 string index, entity or code value is widened, never rejected). Push order (`z, y, x`) and the zero-length NaN behavior match retail.
- **Concrete failing scenario:** `CALLD prim:acos` or `CALLD prim:normalize` with an entity/code/string argument: port returns `PCODE_PRIM_ERR_ARG` -> `PCVM_PRIM_FAULT`; retail converts the raw dword and pushes a float. For `acos(1.0f)`/near-1 inputs the float vs double-then-float results can differ by one ulp. Neither prim is called in `SCRIPTS.RPC` (0 call sites), so this is latent only.
- **Fix:** Compute `(float)acos((double)x)` (and `prim_asin` similarly) and mirror the retail `tag == 2 ? float : (float)(int)raw_dword` ladder (including tags 3/4/5) rather than rejecting non-numeric tags, or document the stricter port decision.

### F7 — prim_find_texture uses content/case-insensitive index lookup, not identity
- **Severity:** Low (latent; no duplicate/case-only entries in SCRIPTS.RPC)
- **Location:** `src/engine/pcode/prims_motion.c:128-152`; `object.c:844-863` (`Object_StringIndex`)
- **Evidence:** `prim_find_texture` resolves a `PCV_STRING` with `Object_StringIndex`, which does case-insensitive content comparison and returns the first matching index (and returns `0` on a miss; the caller compensates only for the `first != text` case). Retail's `findTexture`/`FUN_00459d70` returns the table index; two distinct indices with identical text (or case variants) should remain distinct, but the port collapses them to the first.
- **Concrete failing scenario:** an object with two strings `"Door"` and `"door"` (or duplicate offsets/text): `PUSHS <second index>; CALLD findTexture` returns the first index in the port, whereas retail returns the index carried by the tag-3 slot. Also `findTexture` on a `PCV_STRING` whose text case-insensitively equals entry 0 but is not entry 0 returns 0 instead of the exact index. SCRIPTS.RPC has `dupstext=0` and no case-only duplicate cluster, so no shipped failure was found.
- **Fix:** For `PCV_STRING` use `Object_StringIdentity` (exact index) when the text is a literal/resolved table pointer; for `PCV_STRING_INDEX` return the payload directly. Use content lookup only if the input is a host string with no table identity and case-insensitive matching is required.

### F8 — vm_drop clamp: no shipped script found where clamp changes a visible result, but the invariant is weaker than the comment claims
- **Severity:** Info / Low risk (needs dynamic confirmation)
- **Location:** `src/engine/pcode/vm.c:684-698`; retail `PC_Interpret` cases `0x67..0x70` (`tnp_decompiled.c:78185-78295`)
- **Evidence:** Retail `case 0x67..0x6e` subtracts 1..8 from `[sp]` with no clamp; `case 0x6f` (POP count) and `case 0x70` (POPD) subtract an operand without checking. `vm_drop` clamps at 0. For a deficit of exactly 1, subsequent relative pushes/pops still pair up and write the same physical value slots relative to the shifted base only if all consumers use relative addressing; however the absolute stack pointer differs (retail writes below `DAT_006d4924`, port writes at `stack[0]`), and any later operation that pops while empty faults in the port (`vm_pop` sets `PCVM_STACK_UNDERFLOW`) whereas retail reads memory below the array. `I_SUS` saves/restores the full 0x810 block (including the raw sp word) in retail; the port saves its clamped sp, so a -1 vs 0 deficit survives suspension (`tnp_decompiled.c:78524-78560`), still relatively consistent until a read/underflow exposes it.
- **Concrete failing scenario / search:** static scan of `SCRIPTS.RPC` found all 3 `I_SUS` sites stack-balanced, `I_POP` (variable count) sites in `@0x0006xx` used in a balanced conditional-discard idiom, `POP3/POP4` used only after multi-value prims (`clearLineOfSightPosPosVerbose`, `findActorsInRange`), and `POP1` sites mostly after calls that return a value. `CallDamage @0x4c75` has reachable `RET`s that push a result; its callers' `POP1`s are balanced against the call result (e.g. `DangerousGasSprayAI @0x36951`). I did **not** find a shipped script whose visible result changes from clamping at 0, but I did not dynamically execute all 1242 routines or every `CallDamage` path through `I_CALL`/`I_SUS`.
- **Fix:** If full retail equivalence is required, keep an explicit signed depth or a separate "underflow deficit" counter for save/restore and prim-arg addressing, or at least assert/clamp only at points where no later absolute stack access can observe the difference. At minimum, correct the comment's claim that "only the unused depth differs": the physical stack addresses and later underflow behavior differ.

## Verdict

**Conditionally correct for shipped SCRIPTS.RPC, with real latent/loader-level defects.** The three name prims match retail for table-literal strings, extracted string indices, entities/code dwords, index 0, case distinctions and duplicate text (identity preserves duplicates; shipped object has no duplicate offsets), and the `Object_StringIdentity` round-trip is exact on all 2670 shipped table entries. However:
- `vm_deposit` silently maps service-name literals and host strings to string index 0 (F1), a real correctness bug in string storage.
- `Object_StringIdentity` relies on an unenforced sorted-offset invariant; valid-by-loader unsorted/duplicate objects break identity (F2).
- Float arguments to the name prims diverge for out-of-range/NaN inputs (F3).
- Several other numeric paths still treat a `PCV_STRING` as raw pointer bits (F4), and `prim_acos`/`prim_normalize`/CVFI have divergent non-numeric handling or precision/edge behavior (F5-F6).
- The `vm_drop` clamp was not shown to alter a visible shipped result, but it is only an observational stand-in, not an equivalence proof for underflow/absolute-stack cases (F8).

**Recommendation:** fix F1 and F2 before claiming the string-identity stack is sound (they are cheap, unambiguous fixes); address F3/F4 for API-level retail equivalence.

## What I did NOT verify

- No dynamic execution of the full shipped script set (1242 routines, 512 actor pool, map KV/entity state, network-message drivers) — F8 and the absence of shipped call sites for F3-F7 are based on static disassembly of `SCRIPTS.RPC` and targeted VM bytecode probes, not a full game run.
- `DEFAULT.RPC` and other `.RPC` objects were not available; `prim:normalize` and `prim:acos` have zero call sites in `SCRIPTS.RPC` only.
- Retail rounding behavior of `FUN_0043e510` at ties/out-of-range was inferred from the documented decompiled `fistp` sequence and `values.c` PD1 notes; I did not execute retail `tnp.exe`.
- `I_CVFI` on a `PCV_VOID` stack value (likely unreachable) and malformed/truncated bytecode objects were not exhaustively tested.
- `Object_StringIdentity` pointer-range comparisons are integer casts; I did not test segmented/unusual platforms or objects whose blob and service-name allocations are adjacent in ways that make a service pointer numerically fall inside the blob range.
- `vm_drop` behavior across nested `CALL`/`CALLD` frames with `CallDamage`'s `I_CALL` indirect path and across `I_SUS` resume was reasoned from code and static balance, not traced dynamically for every path.

---

## Resolution (coordinator, 2026-12-22)

| Finding | Outcome |
|---|---|
| F1 | Fixed: `vm_deposit` uses the identity lookup, which covers service names. Text outside the table still stores 0 |
| F2 | Fixed: `Object_Load` refuses offsets that do not ascend. Both shipped objects do |
| F3, F5 (numeric part) | Fixed for `CVFI` and variable stores: `Pcode_FloatToInt` gives retail's low dword, 0 for NaN. `arg_as_index` keeps -1 for such values |
| F4, F5 (host strings), F6 | Latent, not changed. The claim that `normalize` and `acos` have no call sites is wrong: each has two, and `bounce_object` calls `normalize` in play |
| F7 | Fixed: identity first, text lookup only for host text |
| F8 | Accepted; the comment in `vm_drop` states the decision |

Found while fixing F1: every store of a float into an integer variable or actor field TRUNCATED. Retail
rounds (cases 0x46, 0x48 to 0x4a and 0x4b, 0x4d to 0x4f call 0x43e510). Two tests had pinned the
truncation. Fixed and re-pinned.
