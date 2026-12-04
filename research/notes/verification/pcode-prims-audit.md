# Adversarial audit — pcode HOST PRIM tail + provider seams

**Provenance:** reviewed by `litellm/deepseek-v4.1-flash` (the header of this session states this model).
Independent pass over the recently-added PRIM tail; not the drafter.

**Scope (TINY, code-only):** read only
- `src/engine/pcode/prims.c` (1684 lines, full)
- `src/engine/pcode/prims.h` (521 lines, full)
- `src/engine/pcode/vm.h` (314 lines, only for `PcodeValue`, tags, `PcodeVm_Push`, pool/self contract)

**NOT read / not verified here:** `vm.c` (`vm_call_prim`, dispatch, how a `*ret` is pushed), `object.c`,
`values.c`, provider implementations, tests, the 6 MB decompile. Any finding that depends on those is
marked *out-of-lane*.

**Verdict legend**
- **R** — reproduced/pinned: code matches the cited pinned body; reviewed clean.
- **P** — passes with a port-decision or seam caveat; behaviour is a documented PD or relies on an
  out-of-lane contract.
- **U** — cannot be pinned from this lane alone (needs `vm.c` / provider); flagged risk, not cleared.

---

## Group verdicts

| # | Group | Verdict | One-line |
|---|-------|---------|----------|
| 1 | Registry / dispatch | **R** | Single/multi dispatch shapes are correct and mutually exclusive; no double-push; every prim checks `argc` before indexing. Two non-blocking defects (observer false positives, `ret` NULL guard is cosmetic). |
| 2 | Entity-index prims | **P** | Read paths guard `index >= 0`; write/void paths forward **negative** indices to providers and the "bounds check" is a compile-time 512, not the real pool size. See F6/F7/F8. |
| 3 | Multi-value prims | **P** | `keyNormalFor` order/count and `manyKeyValuesFor` order/count match the pinned bodies; **257-slot reservation flaw** in `manyKeyValuesFor`; provider return ignored. See F9/F10/F11. |
| 4 | String prims | **P** | Provider-**hit** path pushes the string-table **index**; **default/miss** path can push a raw `PCV_STRING` pointer. Inconsistent shape inside one prim. See F12. |
| 5 | Pure prims | **R** | Coercion and the `frand` formula are correct; non-finite *values* propagate (parity with libm/retail), non-numeric *tags* fault. See F13 (nit). |
| 6 | Seams | **P** | Every provider is NULL-checked and defaulted; but `frand`→0.0 and spawn-clock→0.0 are plausible-but-wrong values a script can consume. See F14. |

---

## Detailed findings

### 1. Registry / dispatch

**No double-push, no over-popping.** No single-value prim calls `PcodeVm_Push`; the only push sites
are `prim_key_normal_for` (`prims.c:1530-1546`) and `prim_many_key_values_for`
(`prims.c:1600-1609`), both registered through `PcodePrims_RegisterMulti` so `fn == NULL`
(`prims.c:1657-1664`, `441-445`). `PcodePrim_Call` rejects `fn == NULL` (`prims.c:514-517`) and
`PcodePrim_MultiCall` rejects `multifn == NULL` (`prims.c:523-526`), so a multi prim cannot be
single-dispatched (and vice-versa). **This assumes `vm.c` honours the "multifn non-NULL ⇒ push
nothing" rule** (prims.h:128-135) — out-of-lane, but the registry data is correct.

**No prim reads past `argc`.** Each prim tests its hardcoded arity before touching args:
`sysprint` 622, `sin` 729, `cos` 744, `floor` 760, `fabs` 779, `sqrt` 803, `asin` 823, `atan2` 843,
`normalizeAngle` 866, `addNormalizedAngles` 903, `frand` 946, `keyValue` 1031, `keyValueFor` 1087,
`keyString` 1201, `keyStringFor` 1249, `remove` 1134, `linkActor` 1299, `linkSubactor` 1347,
`offsetSubactor` 1381, `setAnim` 1427, `spawn` 1471, `keyNormalFor` 1520, `manyKeyValuesFor` 1581.
The arity in the built-in tables (`prims.c:1617-1664`) matches every check.

**F1 (low, R)** — `PcodePrim_Call` / `PcodePrim_MultiCall` do **not** validate `prim->arity == argc`
(`prims.c:511-527`). The registry's `arity` field is dead at dispatch; correctness depends on the
callee's own hardcoded check, and a loaded object that declares a different arity turns into a
runtime `ERR_ARG` fault rather than a registry error. Not exploitable; note only.

**F2 (low)** — `ret_void(ret)` is NULL-safe (`prims.c:534-540`), but every single-return prim writes
`ret->tag` unconditionally immediately after (e.g. `prims.c:732-733`, `1037`, `1480`). A `NULL`
`ret` therefore still crashes, so the guard is cosmetic/misleading. Either document `ret` as
non-NULL or reject `ret == NULL` once in `PcodePrim_Call`.

**F3 (medium, instrumentation)** — `PcodePrims_FindByName` fires `g_unreg_obs` on **every** miss
(`prims.c:495-497`), but it is also used as an existence probe by `PcodePrims_Init`
(`prims.c:1672,1678`) and by `PcodePrims_BindIdentity` (`prims.c:449`). With the observer installed,
`Init` reports every built-in as "unregistered" once, and a bind-miss (`new` prim name not yet
registered) is counted as the script having *called* it. That corrupts the unregistered-name
frequency table the seam exists to produce. Fix: an internal `find_no_observe()` used by `Init` /
`BindIdentity`, leaving observation only on the call-lookup path.

**F4 (low)** — `PcodePrims_BindIdentity` accepts `nativeId < -1` (only the duplicate check is gated
on `>= 0`, `prims.c:455-462`); the header says `-1` is the sole unbound sentinel. Reject `< -1`.

**F5 (low, unreachable)** — `prim_register`'s validation only rejects `fn == NULL && multifn == NULL`
(`prims.c:413`); a caller passing both non-NULL yields an entry with both a `fn` and a `multifn`.
The public wrappers (`436-445`) prevent it, so it is not reachable today, but the "caller
guarantees exactly one" comment is the only enforcement. `(fn != NULL) ^ (multifn != NULL)` is the
cheap fix.

**Registry lookups are correct otherwise:** case-sensitive `prim_name_eq` (393-400) matches retail
byte-wise binding; `Find(-1)`/`Find(<0)` never matches (470-472); duplicate `(addr,name)` and dup
identity are rejected (419-426); `Reset` (506-509) leaves providers/sinks intact by design.

### 2. Entity-index prims

**Correct entity/member addressing.** All reads use member 77 / byte `0x134` (308 < 444), the same
member vm.h pins as `ENTITY_O_KV_INDEX`:
`keyValue` via `self_member_dword(...,0x134u)` (`prims.c:1045`),
`keyValueFor` (`1100`), `keyString` (`1211`), `keyStringFor` (`1260`), `keyNormalFor` (`1525`),
`manyKeyValuesFor` (`1592`). `pool_member_dword` computes
`poolBase + index*PC_ENTITY_SIZE_BYTES + off` with byte assembly (`prims.c:985-1000`); the last legal
slot (511) ends at byte 227195 < 512*444 = 227328, so the arithmetic itself is in range.

**F6 (medium — real safety asymmetry)** — the **write/void** prims forward entity indices to
providers without a `>= 0` guard:
`remove` (`prims.c:1137`), `linkActor`/`unlinkActor` (`1302`), `linkSubactor` (`1350-1355`),
`offsetSubactor` (`1384-1391`), `setAnim` (`1430-1435`), `spawn` (`1474-1478`).
`arg_as_index` accepts **any** in-range `int`, including negatives (`prims.c:562-565`), so an int
`-1` / `-2147483648` reaches the provider. The read prims *do* guard (`entityIndex >= 0` at
`1099`, `1259`, `1524`, `1591`), so the two halves disagree. The headers explicitly make the
provider own the bounds check (`prims.h:354-356`, `379-382`, `404-406`, `441-443`, `490-493`), and
retail passed the index straight to `EntityFromIndex`; a provider that mirrors that unchecked
`poolBase + index*444` will read/write OOB on a negative index. **Correction:** add
`entityIndex >= 0` (and, where the provider indexes the pool, `< PC_ENTITY_MAX_SLOTS`) before the
provider call, or state in the header that negative indices are a valid pass-through and providers
must reject them.

**F7 (medium, *out-of-lane dependent*)** — `pool_member_dword`'s bounds check is the
**compile-time** `PC_ENTITY_MAX_SLOTS` (512), not the real size of the borrowed pool
(`prims.c:989-992`). `PcodeVm` tracks no slot count (vm.h:188-190). The `PcodeVm_SetSelfEntity`
compatibility shim "binds `entity` as a one-slot pool" (vm.h:240-249); if it sets
`entityPoolBase` to that single buffer, then `keyValueFor`/`keyStringFor`/`keyNormalFor`/
`manyKeyValuesFor` with `index >= 1` read up to `index*444` past a 444-byte allocation. If instead
the shim leaves `entityPoolBase == NULL`, those prims silently take the miss/default path. Either
way the one-slot shim is not correctly handled for cross-entity reads. This is the answer to
"any index dereferenced unsafely?": **not against a full 512-slot pool, but the prim cannot know
the real pool bound, and the public single-entity shim violates the 512-slot assumption.**
Correction: have the VM expose the bound pool's slot count and clamp against it, or route
cross-entity reads through a provider that owns the true bound (as the write prims already do).

**F8 (low — self read uses cached mirror)** — `keyValue`/`keyString` read `vm->selfEntity` via
`self_member_dword` (`prims.c:968-975`, called `1044-1046`, `1210-1212`), whereas the `*For`
variants derive the entity from `entityPoolBase + index*444`. vm.h documents `selfEntity` as a
cached mirror of `poolBase + selfIndex*444` (vm.h:183-190), but nothing in `prims.c` enforces it and
the struct fields are public. If a host populates only `entityPoolBase`/`selfIndex` (the engine's
"bind by index" model) the SELF lookups silently miss (kvIndex = -1 → default) while M/S ops and
the `*For` prims read the pool fine. Derive SELF the same way as `pool_member_dword`, or assert the
mirror. `self_member_dword` itself has no NULL/range check; it is safe only because its two callers
guard (`vm != NULL && vm->selfEntity != NULL`).

**No-provider behaviour is safe:** `remove`, `linkActor`/`unlinkActor`, `linkSubactor`/
`offsetSubactor`, `setAnim` all return `PCODE_PRIM_OK` with `ret` void → dispatcher pushes nothing
(`1137-1140`, `1302-1305`, `1354-1357`, `1390-1393`, `1434-1437`); `spawn` pushes int `-1`
(`1474-1481`). Correct per PD-P12/P16/P17/P18/P20.

### 3. Multi-value prims

**`keyNormalFor` (prims.c:1512-1549).** Reads entity via `pool_member_dword`, hardcodes the key
`"normal"`, and on a provider hit pushes `n[2], n[1], n[0]` (`1531-1538`). The provider contract
(prims.h:304-306) fills `out[0..2]` in **string order**; the pinned retail body pushes the parsed
floats in reverse string order (`prims.c:1499-1503`), so last-pushed/top = `n[0]`. **Order/count
match.** Absent path pushes `0, 0, 1` (`1540-1546`), matching the pinned `0,0,0x3f800000`. Every
push is checked; an overflow returns `ERR_STATE` and the VM faults (`1534-1546`). No `sscanf`/
format string exists in this lane — parsing is wholly delegated to the provider, and the key is a
literal, so there is no format-string overread of an unresolved index here.

**F9 (medium, `manyKeyValuesFor` reservation)** — `float vals[PC_STACK_MAX]` (256) and the
provider is asked for up to `PC_STACK_MAX` values (`prims.c:1578`, `1594-1596`), then the prim
pushes `count` floats **plus one count int** (`1600-1609`) = up to 257 pushes. Even on an empty
stack, `count == 256` makes the final count push overflow (and if the stack already holds anything,
smaller counts fail too). It faults safely, but a legitimate maximum-size result can never be
returned. Reserve the count slot: request `PC_STACK_MAX - vm->sp - 1`, or clamp `count` to that
room before pushing.

**F10 (low)** — `manyKeyValuesFor` ignores the provider's return value (`prims.c:1595`). On a
provider error that leaves a partially-written `count`, the prim pushes partial values (and reads
`vals[]` the provider may not have filled). Check the return and treat non-zero as 0 matches (or
fault).

**F11 (low)** — `keyNormalFor` reads `float n[3]` uninitialized (`prims.c:1517`) if a provider
returns non-zero without filling all three. Contract violation, but there is no defensive zeroing.
`manyKeyValuesFor`'s non-string branch pushes exactly one float 0 (`1584-1589`), matching the pinned
else-branch; the normal branch pushes floats then the count int, matching retail.

### 4. String prims

**Provider-hit path is correct.** `keyString` / `keyStringFor` push `PCV_STRING_INDEX` with the
provider's interned object-string-table id (`prims.c:1213-1218`, `1262-1266`) — an **index**, not a
pointer, as required. A hit that yields id `0` is still a hit and is pushed as index `0`; a key miss
falls to the default. The two are indistinguishable only when the default itself is index `0` — which
matches retail (the miss branch pushes the default). Non-string key → float `0.0`
(`1205-1208`, `1253-1256`), matching the pinned bodies.

**F12 (medium/P — mixed string representation)** — the default/miss path `ret_default_string`
(`prims.c:1160-1172`) returns a raw **`PCV_STRING` pointer** (`ret->v.s = def->v.s`) when the
default argument is a resolved string, while the hit path returns `PCV_STRING_INDEX`. Script
string literals arrive as resolved `PCV_STRING` (vm.h:203-209), so the common default path really
does emit a pointer from a prim whose sibling path emits an index. PD-P15 (`prims.c:1156-1158`)
asserts "the interpreter consumes either", but that is out-of-lane and untested here. This directly
conflicts with the audit requirement "push the string-table INDEX (not a pointer)". Correction:
pick one canonical result form for both paths (e.g. have the seam also map a default pointer to its
index, or have `vm_call_prim` resolve `STRING_INDEX`/normalise `STRING` on push), and document
which the dispatcher accepts.

### 5. Pure prims

`arg_as_float` coerces int→float and rejects non-numeric tags (`prims.c:543-548`); every math prim
faults on a wrong tag (`729`, `744`, `760`, `779`, `803`, `823`, `843`, `866`, `903`). `frand`'s
formula is exactly `(float)(int32_t)rng * (1.0f/32768.0f) * scale` (`prims.c:954`), i.e. `rng*2^-15*scale`
as pinned; `1.0f/32768.0f` is the exact `2^-15`. `normalizeAngle` reduces `|x|>30π` through
`atan2(sin,cos)` and otherwise steps by `2π`; the loops terminate for every finite input that passes
the `1e15` guard (`869-884`). `addNormalizedAngles` is a single wrap as pinned (`907-916`).
`sqrt(0)==0`, negative→NaN via libm as documented.

**F13 (low, parity/nit)** — non-finite **values** propagate: `sin/cos` of Inf or NaN, `floor(Inf)`,
and `frand` with `scale = NaN/Inf` (`prims.c:949-954`) push NaN/Inf, because `arg_as_float` only
rejects non-numeric *tags*, not non-finite floats. There is no NaN/Inf guard in the math prims.
This is probably acceptable retail/libm parity, but if the requirement is "no NaN/inf on bad input"
it is unmet for non-finite numerics. Also the comment at `prims.c:928` states `3.051851e-05` for
`2^-15`; the true value is `3.0517578e-05` (the code is right; the comment is wrong).

### 6. Seams

All providers are optional and NULL-checked before use: KV float (`1047`), KV find (`1594`), KV
normal (`1527`), KV string-id (`1213`, `1262`), destroy (`1137`), actor grid (`1302`), setAnim
(`1434`), clock (`1475`), spawn (`1474`), rand (`950`), subactor (`1354`, `1390`). None can be
dereferenced while unset. Defaults: miss→default/miss-branch, void→no-op, spawn→`-1`, rand→`0.

**F14 (medium — silently-wrong unwired values)** — two unwired seams produce values that are
*plausible* rather than detectably absent, so a script can consume them as real:
1. `frand` with no RNG provider pushes `0.0f` (`prims.c:950-954`) — not a fault; a script using it
   for spread/jitter gets deterministic zero (and any later division by it divides by zero).
2. `spawn` with a spawn provider but **no clock provider** passes `levelClock = 0.0f`
   (`prims.c:1474-1478`), stamping the new entity's next-think `+0x64` with 0 — a real-looking
   timestamp, not an error. (`spawn` *with no spawn provider* correctly pushes `-1`, which is
   detectable.)
The no-op `remove`/`linkActor`/`setAnim`/`linkSubactor`/`offsetSubactor` paths are less dangerous
only because they are void and change no pushed value, but they also silently do nothing. Consider
faulting (or exposing an "unwired seam hit" counter) when a seam is required, and making the
frand/clock stand-ins distinguishable from valid zeros (e.g. fault on `g_rand_fn == NULL`,
require the clock whenever the spawn provider is set).

---

## Numbered correction list (priority order)

1. **F6** — Reject negative entity indices (and, where applicable, `>= PC_ENTITY_MAX_SLOTS`) in
   `prim_remove`, `prim_actor_grid`, `prim_link_subactor`, `prim_offset_subactor`,
   `prim_set_anim`, `prim_spawn` before forwarding to a provider; or make "negative is valid
   pass-through, provider must reject" an explicit, enforced seam contract.
2. **F7** — Stop trusting the constant 512 as the real pool bound. Add a pool-slot-count to the VM
   (or a provider that resolves/validates indices) and clamp `pool_member_dword` against it; make
   the `PcodeVm_SetSelfEntity` one-slot shim safe for cross-entity reads.
3. **F14** — Do not silently return `0.0` from `frand` or a `0.0` level clock when the provider is
   unwired; fault or expose an observability counter, and/or require the clock when the spawn
   provider is set.
4. **F9** — In `manyKeyValuesFor`, reserve the count slot: ask the provider for
   `PC_STACK_MAX - vm->sp - 1` values (or clamp `count` to that) so `count + 1` pushes fit.
5. **F12** — Normalise `keyString`/`keyStringFor` to a single string-result form; the miss/default
   path currently emits a `PCV_STRING` pointer while the hit path emits a `PCV_STRING_INDEX`.
6. **F3** — Add an internal `FindByName` variant that does **not** fire `g_unreg_obs`, and use it
   from `PcodePrims_Init` and `PcodePrims_BindIdentity`; keep observation only on the actual
   call-lookup miss.
7. **F10** — Check the `g_kv_find_fn` return in `manyKeyValuesFor`; on error treat as 0 matches or
   fault instead of pushing partial results.
8. **F1** — Either enforce `prim->arity == argc` in `PcodePrim_Call`/`PcodePrim_MultiCall`, or
   document that the registry arity is advisory and the callee validates.
9. **F2** — Make the `ret == NULL` contract explicit; the current `ret_void` guard does not protect
   the subsequent `ret->tag` writes.
10. **F4/F5** — Reject `nativeId < -1` in `BindIdentity`; enforce `(fn != NULL) ^ (multifn != NULL)`
    in `prim_register`.
11. **F8** — Derive SELF from `entityPoolBase + selfIndex*444` (or assert the `selfEntity` mirror)
    so `keyValue`/`keyString` cannot silently miss on a host that only sets the pool/index.
12. **F11/F13** — Zero `n[3]` defensively in `keyNormalFor`; decide whether non-finite numeric
    inputs to the math/frand prims must be rejected/sanitised or explicitly left as retail parity;
    fix the `2^-15` comment constant.

---

## Residual risk / out-of-lane items I could not clear

- `vm.c` `vm_call_prim`: whether **multi** prims really push nothing extra, whether a **single**
  prim's `*ret` is pushed only for non-void tags, and whether a returned `PCV_STRING_INDEX` is
  resolved on push. These decide the real severity of F12 and the "no double-push" claim.
- Provider implementations: the write/void prims' safety depends entirely on every provider
  bounds-checking (F6); the multi prims' value correctness depends on providers filling `out[]` /
  `outFloats[]` exactly per contract without overrunning `maxOut`.
- Real pool allocation size behind `entityPoolBase` (F7) is not represented in `PcodeVm`, so it is
  unknowable from this lane.
