# Phase 3 — Pcode calling convention + Natural (N) scope audit

**Provenance:** produced by `litellm/deepseek-v4.1-flash`. This is the project's
fallback verifier model; no `litellm/glm-5.3-flash-nvidia` attempt is recorded in
this run, so the evidence chain here is the fallback lane, not the preferred one.
This is an independent model from the drafter, not a stronger one.

**Scope (deliberately narrow):** `src/engine/pcode/vm.c` and
`src/engine/pcode/vm.h` only. The 6 MB decompile, other notes, and tests were
not read. Therefore the "1070 checks pass" claim is **not** verified here (test
sources were out of scope), and the caller-side `entryPc` convention is reasoned
from `vm.h`'s comment, not from the call sites.

**Code read:** vm.c `vm_locals_window` (721-732), `vm_enter_frame` (753-804),
`vm_leave_frame` (814-825), `vm_call_prim` (844-897), `vm_slot` N/G/L
(932-979), `vm_writable` (997-1005), `PcodeVm_BindObject` (1328-1348),
`PcodeVm_Execute` entry setup (1399-1407), CALL/CALLD/RET dispatch (1730-1782);
vm.h types/`PC_LOCALS_PER_FRAME` (31-69), N/nat types (95-115), VM state
(142-187).

## Verdicts

| # | Item | Verdict |
|---|------|---------|
| 1 | Header handling (2-byte `[reserve, argc]`, body `target+2`, headerless entry) | **U** — correct on a fresh VM, but entry window is not reset per `Execute`; doc has a `+1`/`+2` conflict |
| 2 | Arg move order, `sp` adjustment, argc vs locals/stack bounds | **P** — order/sp/bounds correct; `reserve==0` is conflated with "undeclared" (over-allocates 4 slots) |
| 3 | N scope bound / console-variable-backed Nats accessor | **U** — bound is sane and N does not fault, but the *console-variable-backed* accessor is **not** implemented; N is a private typed array |
| 4 | Frame/return restore, no caller-stack leak | **P** — localsBase/localCount/self restored, no arg leak; RET operand is ignored, not validated |
| 5 | Negative (prim) targets bypass the header path | **P** — both CALL and CALLD test `cv < 0` before `vm_enter_frame` |
| 6 | Signed/unsigned bug in `reserve`/`argc` | **P** — bytes widen to 0..255 int; prim index is `INT_MIN`-safe |

Legend: P = passes as written; U = passes only under unstated preconditions / the
claimed contract is not fully implemented; R = fails.

---

## Evidence and findings

### 1. Header handling — U

Correct core: `reserve = code[target]`, `argc = code[target+1]`, body pc
`target + 2` (vm.c:763-764, 802). The OOB guard is `target + 2 > len`
(vm.c:759), which correctly allows a header ending at `len` and rejects a
1-byte-truncated header. No header off-by-one in the read or the body pc.

Two defects:

- **Entry window is not reset.** `PcodeVm_Execute` resets `frameDepth = 1` and
  `localsBase = 0` but never resets `localCount` (vm.c:1406-1407). `localCount`
  is only initialized to 0 by `PcodeVm_Init` (memset) and is otherwise written
  by CALL (`= reserve`, vm.c:800) and RET (`= savedLocalCount`, vm.c:821). If a
  prior `Execute` stopped inside a callee (fault / I_END / SUSPEND / ABORT) with
  `frameDepth > 1`, `localCount` survives with the callee's reserve. The next
  `Execute` then enters "headerless" with a stale, non-default window; a large
  stale value (up to 64) pushes the first callee base to `0+64` and makes every
  subsequent call with `reserve > 0` fail `base + reserve > PC_LOCALS_MAX`
  (vm.c:779). This is an entry-frame correctness bug, not a fresh-VM bug.
- **Documentation contradiction on the entry address.** The pinned model says
  body = `target + 2`, but vm.h:66-67 cites callers passing
  `routineAddr + 1 + objectBase`. `Execute` takes `entryPc` as a body address
  with no header/odd-offset validation (vm.c:1394-1399), so a caller using the
  `+1` convention would decode the header's `argc` byte as an opcode. Either the
  comment is stale or the entry convention is off by one relative to the pinned
  `target+2` model; this cannot be settled from vm.c/vm.h alone.

### 2. Arg move — P (with reserve-0 defect)

- Order: `locals[base+i] = stack[sp - argc + i]` (vm.c:794-796) gives
  deepest/earliest-pushed = `locals[0]` = leftmost arg, matching the stated
  "first-pushed = first local". `sp -= argc` (vm.c:797) removes exactly the args;
  no leak.
- No OOB: `sp < argc` is checked before mutation (vm.c:769); `argc > reserve`
  (vm.c:775) plus `base + reserve <= PC_LOCALS_MAX` (vm.c:779) implies
  `base + i < PC_LOCALS_MAX` for every copied slot, and `sp - argc + i` is in
  range. `argc` is a byte widened to `int` (0..255), so it cannot be negative.
- Defect: `localCount = reserve` (vm.c:800), and `vm_locals_window` maps
  `localCount <= 0` to `PC_LOCALS_PER_FRAME` = 4 (vm.c:721-732). A routine whose
  header declares `reserve == 0` therefore gets a 4-slot window, not 0. It is a
  safe over-allocation (windows still tile disjointly), but it (a) makes L
  indices 0..3 legal in a zero-locals routine and (b) can cause a false
  `PCVM_LOCALS_OVERFLOW` earlier than retail in deep call chains.

### 3. N scope — U (bounds pass, backing divergence)

`vm_slot(PC_SCOPE_NATURAL)` bounds by `natCount` when bound (even 0 = reject
all), else `PC_NATS_MAX` (256) when unbound (vm.c:934-947); `natCount` comes from
`Object_NatCount` clamped to 256 on bind (vm.c:1343). A one-byte index cannot
exceed 256, so there is no OOB, and N does **not** fault. That part is sane.

However the pinned claim is that N is the object's **console-variable-backed**
Nats table (`DAT_0052e5f0 + 8 + n*0x10`, value at `+0xc`, engine read-only bit
at `+0x18`). The code does not touch that table or any console variable: it
stores a private `PcodeNat nats[256]` array (vm.h:112-115, 158; used at
vm.c:946) and the only read-only source is the explicit
`PcodeVm_SetNatReadOnly` API (vm.c:1350-1356). There is no `CON_AddVariable`
equivalent, no per-natural string heap, and no propagation of an engine-set
read-only bit. So the "accessor implemented?" answer is: implemented only as a
port substitute, not as the claimed console-backed table. This is a contract
divergence, not an OOB/fault.

### 4. Frame/return — P

`vm_leave_frame` restores `localsBase`, `localCount`, `selfEntity`, and
`frameDepth` from the callee's frame slot (vm.c:814-825), and RET refuses to pop
the entry frame (vm.c:1777-1780). Windows are disjoint (`base =
localsBase + window`), so the callee's writes to its window cannot clobber the
caller's locals, and the caller's args were already removed by `sp -= argc`, so
nothing leaks back. The value-stack pointer is intentionally not adjusted on
RET, which is right for "no arg leak" (any callee-pushed return value must
survive).

One unverified divergence: the RET operand (the engine's exec-stack adjustment,
vm.c:54-55, 201-206) is decoded but never compared against the frame's
`reserve`; the port realises the adjustment purely by frame pop. A routine whose
RET operand disagrees with its header reserve would silently no-op here but
misalign `DAT_006d4a68` in retail. This is a validation gap, not a stack leak.

### 5. Prim bypass — P

`I_CALL` pops the code value, rejects non-`PCV_CODE`, then tests
`cv < 0` and dispatches `vm_call_prim` before `vm_enter_frame` (vm.c:1735-1753).
`I_CALLD` reads the 32-bit immediate and tests `cv < 0` first (vm.c:1760-1769).
Neither path reads `code[target]`/`code[target+1]` or pushes a frame for a prim,
so negative targets bypass the header path exactly as claimed. Minor note:
`I_CALL` requires the prim identity to be tagged `PCV_CODE`; a negative value
pushed as an int would fault `PCVM_TYPE` rather than dispatch (not a header bug,
but caller-dependent).

### 6. Signed/unsigned — P

`reserve` and `argc` are `(int)code[target]` / `(int)code[target+1]` from a
`uint8_t *` (vm.c:763-764), so they widen to 0..255 with no sign extension.
`base + reserve` is int arithmetic bounded by the 64 check (vm.c:779). In
`vm_call_prim`, `index = (uint32_t)(-(codeValue + 1))` is safe even for
`codeValue == INT32_MIN` (vm.c:860), and `argc = (int)entry->aux` is guarded by
`argc < 0 || argc > PC_STACK_MAX` (vm.c:872-875). No signedness bug found in
this scope.

---

## Numbered correction list

1. **Reset the entry frame in `PcodeVm_Execute`:** set `localCount` (and any
   per-run window state) to a deterministic entry value alongside
   `frameDepth = 1` / `localsBase = 0`, so a second `Execute` after an abnormal
   stop cannot inherit a callee's reserve. (vm.c:1406-1407)
2. **Separate "declared zero window" from "undeclared":** use a sentinel
   (e.g. `localCount = -1` for undeclared) or pass the header reserve explicitly
   so a callee with `reserve == 0` gets window 0, while only the truly
   headerless entry frame gets `PC_LOCALS_PER_FRAME`. (vm.c:721-732, 800)
3. **Reconcile the `entryPc` contract:** `Execute` treats `entryPc` as a body
   address (`target+2`); fix the `routineAddr + 1` example in vm.h:67 to `+2`
   (or reject/translate a header address), and validate that the entry is not
   landing one byte into a routine header.
4. **Validate I_RET against the frame:** compare the decoded RET operand with the
   callee's declared `reserve` (or document why it is deliberately ignored);
   otherwise a mismatched operand is silently accepted here but corrupts the
   engine's exec SP. (vm.c:1777-1782)
5. **Resolve the N-backing claim:** either bind `nats[]` to the object's
   Nats/console-variable blocks (read-only bit, string storage) or restate the
   contract as "VM-private typed Nats array bounded by `Object_NatCount`". As
   written, the claimed console-variable-backed accessor does not exist.
   (vm.c:932-948, 1328-1356; vm.h:95-115)
6. **Document the `argc <= reserve` assumption:** the code rejects
   `argc > reserve` (vm.c:775), which is correct only under the pinned model that
   the header reserve *includes* the argument slots. If the compiler ever emits
   `[0, argc>0]`, every such call faults; state this as a pinned invariant so it
   is not later "fixed" into an OOB.
7. **Do not claim test coverage from this audit:** the "1070 checks pass" figure
   was not verified because tests were out of scope; verify it in the test lane.

---

### Bottom line

The two-byte-header/`target+2` read, the `argc` arg move into callee locals with
`sp -= argc`, prim bypass, and signed handling are all correct as implemented.
The material gaps are (a) non-deterministic entry-frame window across `Execute`
runs, (b) `reserve == 0` being mapped to a 4-slot window, (c) the `+1`/`+2`
entry-address contradiction, and (d) the N scope being a private typed array
rather than the claimed console-variable-backed Nats table. No OOB,
stack-underflow, or stack-imbalance was found on the CALL/RET path itself.
