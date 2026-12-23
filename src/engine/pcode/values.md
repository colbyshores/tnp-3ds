# Typed-value semantics — `values.c`

Lane: `values.c` + `tests/values_selftest.c` + this file. The opcode table and
decoder (`opcodes.c`), the object loader (`object.c`) and the interpreter loop
(`vm.c`) are other lanes; nothing here depends on them beyond `vm.h`.

`values.c` is the pure value layer: given the opcode and the tagged operands
(`PcodeValue` from `vm.h`), it produces the result value and its tag. No stack,
no VM state, no allocation, no I/O, no logging. `vm.c` owns the value stack, the
tags, the console and the fault policy; this file only answers "what does this
opcode do to these operands".

```c
int Pcode_ValueArith  (int op, PcodeValue a, PcodeValue b, PcodeValue *out);
int Pcode_ValueCompare(int op, PcodeValue a, PcodeValue b, int *outBool);
int Pcode_ValueConvert(int op, PcodeValue in, PcodeValue *out);
```

`0` on success, nonzero on a rejected operand, an unimplemented `op`, or int MOD
by zero. On any nonzero return `*out` is a `PCV_VOID` zero value, so a caller
cannot publish a half-written result. `vm.c` already forwards the opcode byte
unchanged (its PD-V1), which is the same numbering used here.

**Operand order.** `a` is the deeper/left operand, `b` the top/right one — the VM
pops the right operand first, because `rccobj.h` writes every binary op as
`d1 d2 * d3`. So `SUB` is `a - b`, `DIV` is `a / b`, `SHR` is `a >> b`.

## 1. Opcode numbering

`opcodes.h` exposes no `PCODE_OPCODE_*` enum, so `values.c` carries a private
mirror of the `RCCInstruction_t` values (`rccobj.h:15-186`): ADD 8, SUB 9,
MUL 10, DIV 11, MOD 12, TEQ 13, TNE 14, TLT 15, TGT 16, TLE 17, TGE 18, BAND 25,
LAND 26, BOR 27, LOR 28, BXOR 29, BNOT 30, LNOT 31, NEG 32, SHL 33, SHR 34,
CVIF 113, CVFI 114. The selftest never re-types those numbers: it calls through
`rccobj.h`'s own `I_*` enumerators and `_Static_assert`s their values, so a wrong
constant in `values.c` produces a wrong answer and a reordered header fails the
build. If the coordinator wants the enum in a shared header later, that is a
`vm.h` edit and belongs to the `vm.c` lane.

## 2. Evidence

Everything marked *pinned* below comes from the retail interpreter
`PC_Interpret` = `FUN_00455a40` in `research/bin/tnp_z_extract/tnp.exe`, read from
the disassembly through the switch jump table at `0x458e30` (case *N* → `table[N]`)
and cross-checked against `~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c:79280-81342`.
Case-body addresses are given so a reviewer can re-check a single rule without
re-deriving the whole switch.

| opcode | retail VA | pinned behaviour |
|---|---|---|
| `I_ADD` | `0x455c55` | int+int → int; if either side is float the int is converted (`fild`) and the result is float |
| `I_SUB` | `0x455cf8` | as ADD, `a - b` |
| `I_MUL` | `0x455d9b` | as ADD, `a * b` |
| `I_DIV` | `0x455e3f` | **always float**: int/int is `(float)a / (float)b`, tag 2. Divisor raw bits == 0 and dividend != 0 → `CON_Printf("Divide by zero error in %s\n")` + push `0x7f7fffff`; both zero → push `0.0f`. Neither is a fault. |
| `I_MOD` | `0x455f76` | int % int → C remainder (`idiv`, truncated toward zero), tag 1; any float → `fmod` (`0x4aeb1a` → CRT `0x4b5d20`), tag 2. **No zero guard** on the int path. |
| `I_TEQ` | `0x456021` | int == int exact. If a float is involved: `fabsf(a - b) < 0.01`, where the difference is rounded to float (`fstp dword`) and compared against the **double** `0.01` at `0x4e49f8`. Result tag 1. |
| `I_TNE` | `0x456112` | negation of `I_TEQ`, same tolerance |
| `I_TLT` | `0x4561f8` | exact compare; mixed pairs `fild` the int. **No tolerance on the ordering ops** |
| `I_TGT` | `0x4562bc` | as `I_TLT` |
| `I_TLE` | `0x456380` | as `I_TLT` |
| `I_TGE` | `0x456444` | as `I_TLT` |
| `I_BAND` | `0x456993` | raw 32-bit slot AND, result tag 1, no tag checks |
| `I_LAND` | `0x4569cf` | `(a != 0 && b != 0)` on raw slots → 0/1, tag 1 |
| `I_BOR` | `0x456a1a` | raw OR |
| `I_LOR` | `0x456a56` | `(a != 0 \|\| b != 0)` → 0/1 |
| `I_BXOR` | `0x456aa1` | raw XOR |
| `I_BNOT` | `0x456add` | `~a` (unary) |
| `I_LNOT` | `0x456b04` | `(a == 0)` → 0/1 |
| `I_NEG` | `0x456b2b` | unary: tag 2 → `-f` tag 2, otherwise `-i` tag 1 |
| `I_SHL` | `0x456b96` | `a << (b & 0x1f)` — the x86 shift-count mask is *pinned* |
| `I_SHR` | `0x456bcd` | `(int)a >> (b & 0x1f)` — **arithmetic** shift, pinned |
| `I_CVIF` | `0x457e12` | tag 2 → `fld` (unchanged), else `fild`; always stores tag 2. Never fails |
| `I_CVFI` | `0x457e65` | tag 2 → `fld` + call `0x43e510`, store low dword, tag 1; tag != 2 → retag to 1 unchanged |

### The rounding mode question (`I_CVFI`)

`0x43e510` (`CRT_FloatToInteger` in the workspace) is six instructions of
substance:

```
fistp qword ptr ds:0x4f0f4c
mov  eax, ds:0x4f0f4c
mov  edx, ds:0x4f0f50
ret
```

A bare x87 `fistp` with **no** control-word manipulation, so the rounding mode is
whatever the ambient FPU control word says. Searching the whole image for `fldcw`
finds no site inside the engine range (`0x414000-0x4ab000`); every writer lives in
the CRT, and the only reachable ones are `VID_BeginFrame` (`0x47e360`) and
`VID_EndFrame` (`0x47e380`) through `Sys_SetFPUControl` (`0x4b0290`) — the render
bracket (24-bit precision + chop in, 64-bit + nearest out). None of
`PC_Interpret`'s ten callers (`PC_Prim_spawnClass`, `PC_Prim_runService`,
`SpawnThing`, `PC_SpawnActorError`, `PC_Con_RunService`, `PC_CallScriptFunction`,
`PC_CallEntityScriptFunction`, `FUN_00459390`, `PC_EvalScriptFunction`,
`PC_RunEntityMessages`) is inside that bracket. So the VM runs under the default
control word: **round to nearest, ties to even**.

That makes `I_CVFI` a *rounding* conversion, not a truncation, which matters
because the recovered compiler emits it for a plain `(int)` cast
(`rcc-freeze/Codegen.cpp:1225`, `TK_INT`): in the shipped engine `(int)2.7 == 3`
and `(int)2.5 == 2`.

## 3. Port decisions

Not pinned, or pinned only as a hardware accident. Each is asserted in the
selftest so a future change is a deliberate edit.

| id | decision | why |
|---|---|---|
| **PD1** | `CVFI` rounds to nearest, ties to even — `floorf` plus an explicit tie rule, so the mode is fixed by the source and cannot be changed by a caller's `fesetround`. Beyond int32 the low dword of the 64-bit result, NaN and beyond int64 → 0, as retail. | Pinned by §2 for the interpreter's actual context. Retail's `fistp qword` stores 64 bits and the caller takes the low dword: 2^31..2^63 wraps, and the integer indefinite `0x8000000000000000` gives 0. `Pcode_FloatToInt` computes the same without C's undefined cast; every float→int in the VM and the prims goes through it. A caller that installs a chop control word truncates instead — the port has no control word and pins nearest-even. |
| **PD2** | `DIV` by zero is **not** an error: it reproduces the retail result (`FLT_MAX` float, or `0.0f` for `0/0`) and returns 0. | Retail prints and continues; a portable VM has no reason to be stricter. The console message is `vm.c`'s job — this file does no I/O. The guard is on the **raw bits** of the divisor, exactly like retail's `test edx,edx`, so `+0.0f` (bits 0) is caught and yields `FLT_MAX`, while `-0.0f` (bits `0x80000000`) escapes and yields `-inf`. |
| **PD3** | int `MOD` by zero returns nonzero (`PCODE_VALUE_ERR_MODZERO`). `INT32_MIN % -1` returns 0. | Retail has no guard: `idiv` raises `#DE` and the process dies. That is not reproducible portably, so it becomes a fault the caller can attribute. `INT32_MIN % -1` traps on x86 too but is representable, so the port answers 0. |
| **PD4** | Strings are rejected by arithmetic. | Retail treats *any* tag != 2 as the integer path, so it happily adds two string indices. Tightened to a type error. |
| **PD5** | String comparison is lexicographic on **unsigned** bytes — `strcmp` semantics, spelled locally as `pcv_strcmp` so the engine keeps its no-libc-string rule — for all six relations; a string never compares against a number, and a `NULL` string is a type error. | Required by the lane brief. Retail compares the raw string index/pointer as an int, so retail string **order** is meaningless and retail string equality is index equality. For interned strings EQ/NE agree with `strcmp`; two distinct indices holding identical text disagree (retail unequal, port equal). |
| **PD6** | Bitwise and shift ops require `PCV_INT`; `LAND`/`LOR`/`LNOT` accept `PCV_INT`, `PCV_FLOAT`, `PCV_STRING`. | Retail applies all of them to raw slot bits with no tag check at all. |
| **PD7** | Truthiness is value-based: int != 0, float != 0.0f, string != NULL. | Retail tests raw bits != 0, which makes `-0.0f` truthy there and false here. |
| **PD8** | `op` is the `RCCInstruction_t` value / the opcode byte. | See §1. |

### Divergences from retail, in one place

1. int `MOD` by zero faults instead of killing the process (PD3).
2. `INT32_MIN % -1` answers 0 instead of faulting (PD3).
3. Strings in arithmetic are a type error; retail coerced them (PD4).
4. String ordering is lexicographic; retail's was index order (PD5).
5. `-0.0f` is falsy for the logical ops; retail's raw-bit test made it truthy (PD7).
6. `CVFI` is nearest-even unconditionally; retail's depended on the ambient FPU
   control word, which is chop inside the render bracket (PD1).

Everything else — including the three quirks most likely to be "fixed" by
accident (`7 / 2 == 3.5f`, the `0.01` float-equality tolerance, and rounding
`CVFI`) — is reproduced exactly.

## 4. Notes for `vm.c`

- Map `PCODE_VALUE_ERR_MODZERO` to a divide-error fault and `ERR_TYPE` to a
  type fault; the distinct codes exist only for attribution, callers need
  zero/nonzero.
- The retail div-by-zero console line is `vm.c`'s to emit. Detect it as
  `numeric(a) && numeric(b) && raw_bits(b) == 0 && raw_bits(a) != 0` on the
  `DIV` case; `values.c` deliberately does not report it, because it is a
  *successful* result here.
- Unary ops (`NEG`, `BNOT`, `LNOT`) ignore `b`; `vm.c` passes a `PCV_VOID` zero.
- `Pcode_ValueCompare` is also what the compare-*jumps* want; `vm.c` already maps
  `I_JEQ`/`I_JNE`/… onto `TEQ`/`TNE` (its PD-V4), which inherits the `0.01`
  tolerance for float comparisons. That is faithful: retail's `I_JEQ` path uses
  the same tolerance.

## 5. Build and tests

```sh
cd src/engine/pcode/tests
make check          # opcode table + decoder, then the value suite
make values         # value suite only
make asan           # both suites under ASan/UBSan
```

`values_selftest.c` runs **376 checks, 0 failures**, and is clean at `-O0/-O1/-O2/-Os`
and under `-fsanitize=address,undefined`. `values.c` compiles warning-free under
`-std=c11 -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes`.
Coverage is one or more cases per implemented opcode, plus: mixed int/float
promotion in both operand orders, int wrap-around on ADD/SUB/MUL/NEG, the shift
count mask and arithmetic `SHR`, the div-by-zero matrix (`1/0`, `0/0`, `1/+0.0f`,
`1/-0.0f`), float `MOD` NaN, the equality tolerance inside and outside `0.01`, the
`TEQ`-and-`TLT`-both-true quirk, string compare including `NULL` and mixed-type
rejection, the `CVFI` tie-to-even cases and out-of-range/NaN, and rejection of
every opcode that is *not* part of this layer (`I_NOP`, `I_JEQ`, `I_PSHID`, …) so
an unimplemented opcode cannot silently compute something.

Two environment notes:

- Needs libm for `fmodf` (float MOD) and `floorf` (CVFI rounding) only — `-lm`. Both are already on the engine's allowlisted platform surface; `values.o`'s undefined symbols are exactly `fmodf`, `floorf`, `__stack_chk_fail`, so this lane adds no boundary violation and `make -C src/engine boundary` passes with it linked.
- The float-equality rule stores the difference into a `float` before comparing,
  mirroring retail's `fstp dword`. On an x87 build without SSE2 that only holds
  if the compiler honours the conversion; `-std=c11` implies
  `-fexcess-precision=standard` on GCC, which does. An x86-32 target should be
  built with SSE2 enabled to keep the tolerance identical to the retail image.
