/*
 * opcodes.h — Take No Prisoners (Vampire engine) PCODE lane: the pcode opcode
 * table and the single-instruction decoder, Phase 3 C11.
 *
 * The Vampire engine runs Raven C (RCC) pcode in a stack VM. The opcode set is
 * `RCCInstruction_t` in research/sources/rtsource/rcc-freeze/rccobj.h and the
 * dispatch is `PC_Interpret` = FUN_00455a40 in the retail image. This lane turns
 * those two sources into (a) a table indexed by opcode byte and (b) a decoder that
 * can walk a code buffer one instruction at a time.
 *
 * EVIDENCE (every operand size in opcodes.c cites one of these two tiers):
 *   [H] research/sources/rtsource/rcc-freeze/rccobj.h — the operand-size legend at
 *       :17-26 (`i u f s c e a v m d`) and the per-opcode comment tokens, e.g.
 *       `I_PSHIW ... *[i_2] i` (:30), `I_EXMS ... e *[m_1] s` (:84),
 *       `I_DJNZ ... *[v_1 a_2]` (:163). Terminator `PCODE_INSTRUCTION_COUNT` (:185).
 *   [I] PC_Interpret (FUN_00455a40) in ~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c
 *       lines 79280..81342 — `switch((byte)*param_1)` with `puVar16` as the code
 *       cursor (initialised to `param_1 + 1`, i.e. pc+1). Each case's operand size
 *       is the cursor advance: `(int)param_1 + 2` => 1 operand byte, `+ 3` => 2,
 *       `+ 5` => 4, and `param_1 + 1` (uint* arithmetic) => 3.
 *   [N] research/notes/formats/rcc-pcode.md §"Instruction set" — the sampled
 *       head cases (I_NOP 0, I_PSHIB 1, I_PSHIW 2, I_PSHID 4, I_PUSHF 4, I_PUSHS 2,
 *       I_PUSHC 4, I_SELF 0, I_ADD 0, I_SUB 0) and the 0x7c/0x7d/0x7f rows.
 *
 * ENUM-vs-INTERPRETER CROSS-CHECK (see README.md in this directory for the full
 * table; the two disagreements are recorded here because they change the API):
 *   1. `PCODE_INSTRUCTION_COUNT` = 139, and PC_Interpret's own bound test agrees:
 *      its `default:` arm prints `"PC_Parse: Unknown Code [%d]%s!"` for opcodes
 *      `< 0x8b` (= 139) and the bare form above it. So the interpreter's opcode
 *      count is 139 = the header's count.
 *   2. The interpreter's jump table covers cases 0..0x89 (0..137). Enum value 138
 *      (`I_CALLDAS`) has NO case: it falls into `default:` and prints "Unknown
 *      Code [138]". Its size therefore rests on [H] alone and is flagged
 *      PCODE_FLAG_UNIMPLEMENTED rather than silently presented as confirmed.
 *   3. `I_JTAB` (121) is the only variable-length opcode. Everything else is
 *      fixed-size — including calls, which take their operands from the value
 *      stack (`I_CALL` 0 bytes, `I_CALLD` 4 bytes, `I_CALLAS` 0 bytes), and
 *      string/address operands, which are fixed 2-byte immediates.
 *
 * WHAT THIS LANE IS, AND IS NOT.
 *   IN  — opcode -> {name, operandBytes}, one instruction at a time, bounds-checked,
 *         plus the jump-table record walk that `I_JTAB` needs.
 *   OUT — the object-file container (magic/version/info tables) — that is the
 *         pcode object lane (`object.c`), not this file.
 *   OUT — execution. Nothing here evaluates the VM; operand *meaning* beyond size
 *         and branch-offset convention is not modelled.
 *
 * PORT DECISIONS (unpinned by either source, chosen here and documented):
 *   PD1 — operand sizes are byte counts AFTER the opcode byte. `nextPc` is always
 *         `pc + 1 + operandBytes`, i.e. the LINEAR continuation. For the branch
 *         opcodes the runtime target is a separate quantity; use
 *         Pcode_JumpTarget() for it.
 *   PD2 — `I_JTAB`'s operandBytes is the extent of the record chain through the
 *         terminating `JT_END`, which is what the interpreter's not-taken path
 *         consumes. A `JT_TABLE` record additionally references an out-of-line
 *         i16 table that the interpreter never skips; a linear disassembler must,
 *         so Pcode_ScanNext() exists for that and only that.
 *   PD3 — `JT_DEFAULT` (11) is not dispatched by PC_Interpret (its `default:` arm
 *         prints "PC_MAN: Unknown opcode in JmpTbl!" and advances 1 byte), so its
 *         record size is unpinned: Pcode_DecodeOne() reports
 *         PCODE_DECODE_UNPINNED_JUMP_TABLE rather than guessing a width.
 *
 * Provenance: spec-derived (GPL v2 posture), from rcc-pcode.md.
 */

#ifndef TNP_ENGINE_PCODE_OPCODES_H
#define TNP_ENGINE_PCODE_OPCODES_H

#include <stddef.h>
#include <stdint.h>

/* == PCODE_INSTRUCTION_COUNT (rccobj.h:185). Opcodes are 0 .. 138.
 * Asserted against the real enum in tests/opcodes_selftest.c. */
#define PCODE_OPCODE_COUNT 139

/* operandBytes sentinels. Any other value is a plain byte count >= 0. */
#define PCODE_OPERAND_UNPINNED (-1) /* no size can be cited for this opcode   */
#define PCODE_OPERAND_VARIABLE (-2) /* size depends on the operand bytes      */

/* Mirror of RCCJumpTabCommand_t (rccobj.h:188-204). The selftest static-asserts
 * these against the real enum so a drift in either direction fails the build. */
#define PCODE_JT_END     0  /* []                        */
#define PCODE_JT_EQB     1  /* [u_1][i16 off]           */
#define PCODE_JT_EQW     2  /* [i_2][i16 off]           */
#define PCODE_JT_EQD     3  /* [i_4][i16 off]           */
#define PCODE_JT_NE      4  /* [i_4][i16 off]           */
#define PCODE_JT_LT      5  /* [i_4][i16 off]           */
#define PCODE_JT_GT      6  /* [i_4][i16 off]           */
#define PCODE_JT_LE      7  /* [i_4][i16 off]           */
#define PCODE_JT_GE      8  /* [i_4][i16 off]           */
#define PCODE_JT_RANGE   9  /* [i_4 lo][i_4 hi][i16 off]*/
#define PCODE_JT_TABLE  10  /* [i_4 lo][i_4 hi][i16 tbl]*/
#define PCODE_JT_DEFAULT 11 /* unpinned: see PD3        */

/* Opcodes whose size is [H]-only because PC_Interpret does not dispatch them. */
#define PCODE_I_CALLDAS 138

typedef enum PcodeOpcodeFlag {
    PCODE_FLAG_JUMP_TABLE    = 1u << 0, /* I_JTAB: operand is a JT record chain */
    PCODE_FLAG_UNIMPLEMENTED = 1u << 1, /* declared in rccobj.h, no case in PC_Interpret */
    PCODE_FLAG_TABLE_BODY    = 1u << 2  /* I_JTAB contains a JT_TABLE whose i16
                                         * body lives beyond nextPc (PD2)       */
} PcodeOpcodeFlag;

/* One row of the opcode table. */
typedef struct PcodeOpcodeInfo {
    const char *name;  /* the rccobj.h identifier text, e.g. "I_EXMS" */
    int         operandBytes; /* bytes after the opcode byte, or a PCODE_OPERAND_* sentinel */
} PcodeOpcodeInfo;

/* Indexed 0 .. PCODE_OPCODE_COUNT-1, in RCCInstruction_t order. */
extern const PcodeOpcodeInfo pcodeOpcodeTable[PCODE_OPCODE_COUNT];

typedef enum PcodeDecodeResult {
    PCODE_DECODE_OK = 0,
    PCODE_DECODE_NULL_ARG,
    PCODE_DECODE_PC_OOB,
    PCODE_DECODE_OPERAND_OOB,
    PCODE_DECODE_UNKNOWN_OPCODE,
    PCODE_DECODE_TRUNCATED_JUMP_TABLE,
    PCODE_DECODE_UNPINNED_JUMP_TABLE,
    PCODE_DECODE_UNPINNED_OPERAND,
    PCODE_DECODE_NOT_JUMP_TABLE,
    PCODE_DECODE_BAD_JUMP_TABLE
} PcodeDecodeResult;

/* One decoded instruction. */
typedef struct PcodeInstr {
    uint8_t      opcode;        /* the byte at code[pc]                          */
    const char  *name;          /* NULL only when the opcode is unknown          */
    int          operandBytes;  /* >= 0, or PCODE_OPERAND_UNPINNED               */
    size_t       nextPc;        /* pc + 1 + operandBytes (linear continuation)   */
    uint32_t     flags;         /* PcodeOpcodeFlag bits                          */
    uint32_t     jtabRecords;   /* I_JTAB: number of JT records consumed, else 0 */
} PcodeInstr;

/* One jump-table record of an I_JTAB operand (rccobj.h:188-204 + PC_Interpret
 * case 0x79). Sizes and the branch convention below are [I]-pinned:
 *
 *   target = offsetField + int16(offset)
 *
 * i.e. the 2-byte offset is relative to the address of the offset field itself,
 * which is what the interpreter computes (`puVar16 + (short)*puVar18 + -2` with
 * puVar16 = record+4 for JT_EQB, and `(int)puVar17 + 7 + off - 2` for JT_NE..GE).
 * The same convention holds for the ordinary code jumps — see Pcode_JumpTarget().
 */
typedef struct PcodeJumpTabRecord {
    int      kind;         /* PCODE_JT_*                                        */
    size_t   addr;         /* address of the record's kind byte                 */
    int      recordBytes;  /* total record size incl. the kind byte             */
    size_t   nextAddr;     /* addr + recordBytes (interpreter's not-taken path) */
    int32_t  lo;           /* JT_RANGE / JT_TABLE lower bound; else 0           */
    int32_t  hi;           /* JT_RANGE / JT_TABLE upper bound; else 0           */
    int32_t  offset;       /* branch offset, or the JT_TABLE table base         */
    size_t   offsetField;  /* address of the 2-byte field `offset` came from    */
    size_t   tableAddr;    /* JT_TABLE: address of the i16 body; else 0         */
    uint32_t tableCount;   /* JT_TABLE: number of i16 entries; else 0           */
} PcodeJumpTabRecord;

/* --- table access ------------------------------------------------------- */

/* Name for an opcode byte, or NULL if >= PCODE_OPCODE_COUNT. */
const char *Pcode_OpcodeName(unsigned opcode);

/* Operand size for an opcode byte, or PCODE_OPERAND_UNPINNED for an opcode byte
 * outside the table. */
int Pcode_OperandBytes(unsigned opcode);

/* 1 if PC_Interpret dispatches this opcode, 0 if it is declared in rccobj.h but
 * falls into the interpreter's `default:` arm, -1 for an unknown opcode byte. */
int Pcode_IsImplemented(unsigned opcode);

/* Total size of a jump-table record of the given kind, or -1 if unpinned. */
int Pcode_JumpTabRecordBytes(int kind);

/* Name of a jump-table record kind, or NULL. */
const char *Pcode_JumpTabName(int kind);

const char *Pcode_StatusText(PcodeDecodeResult result);

/* --- decoder ------------------------------------------------------------ */

/*
 * Decode the instruction at `pc` in `code[0..len)`.
 *
 * Rejects: pc >= len (PCODE_DECODE_PC_OOB), an opcode byte >= PCODE_OPCODE_COUNT
 * (PCODE_DECODE_UNKNOWN_OPCODE), an operand that would read past `len`
 * (PCODE_DECODE_OPERAND_OOB), and a jump table that runs off the end
 * (PCODE_DECODE_TRUNCATED_JUMP_TABLE) or contains a record kind with no pinned
 * width (PCODE_DECODE_UNPINNED_JUMP_TABLE, see PD3).
 *
 * `out` is filled on every return except PCODE_DECODE_NULL_ARG, with `nextPc`
 * pointing at the failing pc so a caller can report the position.
 *
 * For I_JTAB the operand is the JT record chain through its terminating JT_END
 * (PD2); `operandBytes` is that extent and `jtabRecords` the record count.
 */
PcodeDecodeResult Pcode_DecodeOne(const uint8_t *code, size_t len, size_t pc,
                                  PcodeInstr *out);

/*
 * Linear-scan continuation (PD2). For a non-I_JTAB instruction this is
 * `in->nextPc`. For I_JTAB it is the larger of `nextPc` and the end of every
 * out-of-line JT_TABLE body the instruction references, so a disassembler that
 * keeps scanning stays in sync. This is a disassembly aid, NOT VM semantics:
 * PC_Interpret's not-taken path resumes at the record's own nextAddr and never
 * skips the table body.
 */
PcodeDecodeResult Pcode_ScanNext(const uint8_t *code, size_t len,
                                 const PcodeInstr *in, size_t *nextOut);

/*
 * Enumerate the JT records of an I_JTAB instruction decoded from the same
 * `code`. Fills at most `maxRecords` records; `*countOut` (optional) receives the
 * number of records in the table, which may exceed `maxRecords`. `*endPcOut`
 * (optional) receives the pc after the terminating JT_END. Returns
 * PCODE_DECODE_NOT_JUMP_TABLE if `in` is not an I_JTAB.
 */
PcodeDecodeResult Pcode_WalkJumpTable(const uint8_t *code, size_t len,
                                      const PcodeInstr *in,
                                      PcodeJumpTabRecord *records,
                                      int maxRecords, int *countOut,
                                      size_t *endPcOut);

/*
 * Branch target of a fixed-size conditional/unconditional jump, using the
 * interpreter's convention: the operand's final 2 bytes are an int16 offset
 * relative to their own address. Applies to I_JEQ..I_JGE, I_JMP, I_JZ, I_JNZ,
 * I_DJNZ and I_JGTZ..I_JLEZ; every other opcode returns
 * PCODE_DECODE_NOT_JUMP_TABLE. `*targetOut` is an index into the same buffer.
 */
PcodeDecodeResult Pcode_JumpTarget(const uint8_t *code, size_t len, size_t pc,
                                   const PcodeInstr *in, size_t *targetOut);

#endif /* TNP_ENGINE_PCODE_OPCODES_H */
