# PCODE lane — opcode table + decoder (Phase 3, C11)

`opcodes.c` / `opcodes.h` turn the recovered RCC instruction set into a table indexed
by opcode byte plus a bounds-checked single-instruction decoder. The object container
(`.RPC` header, info tables) is `object.c` in this directory — a different lane.

```
src/engine/pcode/opcodes.h        table + decoder API
src/engine/pcode/opcodes.c        the table (139 rows) and the decoder
src/engine/pcode/tests/opcodes_selftest.c
src/engine/pcode/tests/Makefile   make check | make rpc RPC=… | make asan
```

## 1. Count

`PCODE_INSTRUCTION_COUNT` = **139**, so opcodes are **0 … 138** and the table has 139
rows in `RCCInstruction_t` declaration order. The interpreter agrees with that number
on its own: `PC_Interpret`'s `default:` arm
(`~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c:81206-81211`) prints
`"PC_Parse: Unknown Code [%d]%s!"` when the opcode byte is `< 0x8b` (= 139) and the
shorter form above it, i.e. the interpreter's own notion of "declared opcode" is 139.

## 2. Enum ↔ interpreter cross-check

Two independent derivations were compared row by row:

* **[H]** the operand token in each `rccobj.h` comment, using the legend at
  `rccobj.h:17-26` (`i u f s c e a v m d`), e.g. `I_EXMS … e *[m_1] s` → 1 byte,
  `I_DJNZ … *[v_1 a_2]` → 3 bytes. A row with no `*[…]` token is a zero-operand
  stack operation.
* **[I]** the code-cursor advance in `PC_Interpret` (`FUN_00455a40`,
  `tnp_decompiled.c:79280-81342`). `puVar16` starts at `param_1 + 1`; each case sets
  it to the next instruction, so `(int)param_1 + 2` ⇒ 1 operand byte, `+ 3` ⇒ 2,
  `+ 5` ⇒ 4, and `param_1 + 1` (uint\* arithmetic) ⇒ 3.

**Result: 136 of the 139 rows agree exactly.** The interpreter dispatches 138 cases
(0 … 137); of those, 136 match the header token-for-token and the 2 that do not are
`I_EXSE` and `I_JTAB` below. Every zero-operand row in [H] advances
the cursor by exactly 1 byte in [I]; every sized row matches token-width for
token-width. The three exceptions are the whole of the disagreement:

| opcode | [H] rccobj.h | [I] PC_Interpret | resolution |
|---|---|---|---|
| `I_EXSE` (59) | `*[m_]` — width omitted in the comment | case 0x3b: `(int)param_1 + 2` ⇒ 1 B | header typo; size taken from [I] = **1** |
| `I_JTAB` (121) | no operand token | case 0x79: sub-dispatch over a JT record chain | **variable**, see §3 |
| `I_CALLDAS` (138) | `e *[c_4]` ⇒ 4 B | **no case 138** — falls into `default:` and prints `Unknown Code [138]` | size kept at **4** from [H] alone, flagged `PCODE_FLAG_UNIMPLEMENTED` |

The interpreter's jump table covers cases `0 … 0x89` (0 … 137). `I_CALLAS` (137) is
the last implemented opcode; `I_CALLDAS` (138) exists in the compiler's enum but this
build never dispatches it. That is a real disagreement between the recovered header
and the shipped interpreter, not a gap in the recovery: the workspace note on
`PC_Interpret` records the same `cmp $0x89` guard and 138-case switch.

Sizes by family, as applied (all confirmed by both sources unless noted):

| family | opcodes | operand bytes |
|---|---|---|
| `I_NOP`, `I_SELF`, `I_ADD … I_TGE`, `I_BAND … I_SHR`, `I_POP1 … I_POP`, `I_CVIF`, `I_CVFI`, `I_DUP`, `I_XCHG`, `I_CALL`, `I_SUS`, `I_END`, `I_DLY`, `I_DUPX`, `I_ABORT`, `I_PUSHZ`, `I_RAND`, `I_PUSHN1`, `I_CALLAS` | — | 0 |
| `I_PSHIB` | 1 | 1 |
| `I_PSHIW`, `I_PUSHS` | 2, 5 | 2 |
| `I_PSHID`, `I_PUSHF`, `I_PUSHC`, `I_CALLD` | 3, 4, 6, 123 | 4 |
| `I_JEQ … I_JGE`, `I_JMP`, `I_JZ`, `I_JNZ`, `I_JGTZ … I_JLEZ` | 19–24, 117–119, 130–133 | 2 |
| `I_EX*`, `I_DP*`, `I_ALT*`, `I_INC*`, `I_DEC*` | 35–102 | 1 |
| `I_POPD` | 112 | 1 |
| `I_DJNZ` | 120 | 3 (`[v_1][a_2]`) |
| `I_RET` | 124 | 1 |
| `I_JTAB` | 121 | variable (§3) |
| `I_CALLDAS` | 138 | 4 — header only, never dispatched |

`I_POP` is 0 bytes: the count comes off the value stack (`sp -= stack[sp]`,
case 0x6f), which is exactly what `rccobj.h`'s `... i *` means. `I_DLY` is 0 bytes for
the same reason (the delay is a stack value, not an immediate).

## 3. Variable operands — `I_JTAB`

`I_JTAB` is the **only** variable-length opcode. Calls are not: `I_CALL` / `I_CALLAS`
take their target from the value stack (0 bytes) and `I_CALLD` is a fixed 4-byte code
pointer; string and address operands are fixed 2-byte immediates.

An `I_JTAB` operand is a chain of jump-table records terminated by `JT_END`. Each
record's width is the distance the interpreter's *not-taken* path advances past the
record's kind byte (case 0x79):

| kind | layout | bytes |
|---|---|---|
| `JT_END` | `[]` | 1 |
| `JT_EQB` | `[u8][i16 off]` | 4 |
| `JT_EQW` | `[i16][i16 off]` | 5 |
| `JT_EQD` | `[i32][i16 off]` | 7 |
| `JT_NE`, `JT_LT`, `JT_GT`, `JT_LE`, `JT_GE` | `[i32][i16 off]` | 7 |
| `JT_RANGE` | `[i32 lo][i32 hi][i16 off]` | 11 |
| `JT_TABLE` | `[i32 lo][i32 hi][i16 tbl]` | 11 (header only) |
| `JT_DEFAULT` | not dispatched | **unpinned** (PD3) |

`Pcode_DecodeOne` returns `operandBytes` = the whole chain through its `JT_END`, so
`nextPc` is the interpreter's not-taken continuation, and sets
`PCODE_FLAG_JUMP_TABLE` + `jtabRecords`. `Pcode_WalkJumpTable` exposes the individual
records (kind, width, `lo`/`hi`, offset, offset-field address, table address/count).

Two consequences that are easy to get wrong:

* **`JT_TABLE`'s i16 body is out-of-line.** The record header is 11 bytes and the
  not-taken path resumes at `record + 11` regardless of the range, so the table cannot
  be inline; the 2-byte field at `record + 9` is a self-relative pointer to it.
  Confirmed on retail `SCRIPTS.RPC`: the first `JT_TABLE` (pcode 0x371) has base 6,
  putting its 4-byte body at 0x380 — past the `JT_END` at 0x37c and a 3-byte `I_JMP`.
  The VM never skips it, but a *linear disassembler* walks straight into it, so
  `Pcode_ScanNext` skips past any referenced body. That function is a disassembly aid,
  not VM semantics, and is documented as such.
* **`JT_DEFAULT` has no pinned width.** The interpreter's `default:` arm prints
  `"PC_MAN: Unknown opcode in JmpTbl! [%d]"` (`tnp_decompiled.c:80913`) and advances 1 byte, which is an error
  path, not an encoding. `Pcode_DecodeOne` reports
  `PCODE_DECODE_UNPINNED_JUMP_TABLE` instead of guessing a width.

## 4. Branch-offset convention

Every fixed-size branch encodes its target the same way, which the interpreter
computes three different-looking ways that all reduce to one rule:

```
target = (address of the 2-byte offset field) + int16(offset)
```

* `I_JEQ … I_JGE` — `iVar9 = *(short *)((int)param_1 + 1) + -2` with `puVar16 = pc+3`
  ⇒ `pc + 1 + off`, field at `pc+1`.
* `I_JMP`, `I_JZ`, `I_JNZ`, `I_JGTZ … I_JLEZ` — `puVar16 += (short)*(ushort *)puVar16`
  with `puVar16 = pc+1` ⇒ field at `pc+1`.
* `I_DJNZ` — `puVar16 = (uint *)((int)param_1 + 2 + (short)uVar25)` ⇒ field at `pc+2`.

Uniformly: the offset is the **last 2 bytes of the operand**. `Pcode_JumpTarget`
implements it and refuses non-branch opcodes. `nextPc` is always the *linear*
continuation (`pc + 1 + operandBytes`), never a branch target — PORT DECISION PD1.

## 5. Real-data evidence

`make rpc RPC=unpacked/TNP/SCRIPTS.RPC` (also run on `DEFAULT.RPC`):

```
SCRIPTS.RPC  version 2.17, 369781 B, pcode [0x14, 0x4ef4b)
  linear scan from 0x14: 1029 instructions, 56 distinct opcodes, 12 I_JTAB,
                         stops at 0xa5e (data island)
  service "Beret"        entry 0x29a24 -> 11607 instructions, no unknown opcode
  service "BabySphere"   entry 0x370c7 ->  3652 instructions, no unknown opcode
  exhaustive per-pc decode: 323403 positions, 284734 decoded, 38669 rejected
DEFAULT.RPC  version 2.1, 150929 B, pcode [0x14, 0x2061f)
  linear scan from 0x14: 141 instructions, 31 distinct opcodes, stops at 0x149
  service "gasSpray"     entry 0x272   ->  1776 instructions, no unknown opcode
```

The code region the interpreter treats as executable is `[0x14, infoTableOffset)`:
its "non-compiled code hit" test rejects addresses below `0x14` (the 20-byte header:
magic 8 + major 4 + minor 4 + info-table offset 4) and at or past the info-table
offset. A linear scan from `0x14` is bounded by the first data island (out-of-line
`JT_TABLE` bodies and non-code padding), which is why the entry-point runs are the
load-bearing check: 11607 consecutive instructions with no unknown opcode is not
compatible with a wrong operand width anywhere in the table.

The selftest also decodes at **every** pc in the code region so an ASan/UBSan run
exercises every row and every truncated-operand path (`make asan RPC=…`, clean).

## 6. PORT DECISIONS

* **PD1** — `operandBytes` counts bytes *after* the opcode byte; `nextPc` is the
  linear continuation, not a branch target. Branch targets are `Pcode_JumpTarget`.
* **PD2** — `I_JTAB`'s `operandBytes` is the record chain through `JT_END` (what the
  interpreter's not-taken path consumes). `Pcode_ScanNext` additionally skips
  out-of-line `JT_TABLE` bodies for linear disassembly only.
* **PD3** — `JT_DEFAULT` width is unpinned; the decoder refuses rather than guessing.
* **PD4** — `I_CALLDAS` keeps its `rccobj.h` size (4) but is flagged
  `PCODE_FLAG_UNIMPLEMENTED`, because the shipped interpreter never dispatches it.
  A port that executes opcode 138 would be adding behaviour the retail VM does not have.
* **PD5** — nothing in the table is `PCODE_OPERAND_UNPINNED`; the sentinel exists so a
  future opcode whose size cannot be cited can be added without inventing one.

## 7. Tests

```
cd src/engine/pcode/tests
make check                       # 10686 checks, no assets needed
make rpc RPC=../../../../unpacked/TNP/SCRIPTS.RPC
make asan RPC=../../../../unpacked/TNP/SCRIPTS.RPC
```

The table test includes the recovered `rccobj.h` itself (`-I…/rcc-freeze`) and expands
each enumerator into `{ index, "I_NAME", I_NAME, expectedBytes }`, so order drift, a
renamed row, or a size that disagrees with the header's operand token fails the run —
the expectations are not a second hand-typed copy of the table.
