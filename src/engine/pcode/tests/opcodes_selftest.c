/*
 * opcodes_selftest.c — validation for the PCODE opcode table and decoder.
 *
 * Three independent checks, in this order:
 *
 *   1. Table vs rccobj.h. The list below is the `RCCInstruction_t` enumerator
 *      list; each row is expanded into `{ index, "I_NAME", I_NAME }`, so the
 *      index is checked against the REAL enum value (order drift fails), the
 *      stringified identifier is checked against the table's `name` (a misspelled
 *      or renamed row fails), and the third column — operand sizes re-derived from
 *      the `*[...]` tokens in each rccobj.h comment — is checked against the
 *      table's `operandBytes`.
 *   2. Decoder behaviour on synthetic code: names, operand sizes, next-pc,
 *      branch-target convention, out-of-bounds and unknown-opcode rejection, and
 *      the I_JTAB record walk including its out-of-line JT_TABLE body.
 *   3. Optional real data: `./pcode_selftest /path/to/SCRIPTS.RPC` linear-scans
 *      the object's pcode region and asserts a long run with no unknown opcode.
 *      Nothing is bundled; the path is an argument.
 *
 * The two documented exceptions in column 3 are I_EXSE (rccobj.h writes `*[m_]`
 * with no width; PC_Interpret advances 1) and I_JTAB (variable, see
 * PCODE_OPERAND_VARIABLE). I_CALLDAS keeps its header size of 4 but is flagged
 * unimplemented by Pcode_IsImplemented().
 *
 * Provenance: original.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "opcodes.h"
#include "rccobj.h"

_Static_assert(PCODE_INSTRUCTION_COUNT == PCODE_OPCODE_COUNT,
               "PCODE_OPCODE_COUNT drifted from RCCInstruction_t's terminator");
_Static_assert(JUMPTAB_INSTRUCTION_COUNT == 12,
               "the jump-table mirror assumed 12 RCCJumpTabCommand_t values");
_Static_assert(PCODE_JT_END == JT_END && PCODE_JT_EQB == JT_EQB &&
               PCODE_JT_EQW == JT_EQW && PCODE_JT_EQD == JT_EQD &&
               PCODE_JT_NE == JT_NE && PCODE_JT_LT == JT_LT &&
               PCODE_JT_GT == JT_GT && PCODE_JT_LE == JT_LE &&
               PCODE_JT_GE == JT_GE && PCODE_JT_RANGE == JT_RANGE &&
               PCODE_JT_TABLE == JT_TABLE && PCODE_JT_DEFAULT == JT_DEFAULT,
               "PCODE_JT_* drifted from RCCJumpTabCommand_t");

static int checks;
static int failures;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        checks++;                                                             \
        if (!(cond)) {                                                        \
            failures++;                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));           \
        }                                                                     \
    } while (0)

/* (enumerator, RCCInstruction_t value, operand bytes re-derived from the header) */
#define PCODE_EXPECTED(X)                                                     \
    X(I_NOP, 0, 0) \
    X(I_PSHIB, 1, 1) \
    X(I_PSHIW, 2, 2) \
    X(I_PSHID, 3, 4) \
    X(I_PUSHF, 4, 4) \
    X(I_PUSHS, 5, 2) \
    X(I_PUSHC, 6, 4) \
    X(I_SELF, 7, 0) \
    X(I_ADD, 8, 0) \
    X(I_SUB, 9, 0) \
    X(I_MUL, 10, 0) \
    X(I_DIV, 11, 0) \
    X(I_MOD, 12, 0) \
    X(I_TEQ, 13, 0) \
    X(I_TNE, 14, 0) \
    X(I_TLT, 15, 0) \
    X(I_TGT, 16, 0) \
    X(I_TLE, 17, 0) \
    X(I_TGE, 18, 0) \
    X(I_JEQ, 19, 2) \
    X(I_JNE, 20, 2) \
    X(I_JLT, 21, 2) \
    X(I_JGT, 22, 2) \
    X(I_JLE, 23, 2) \
    X(I_JGE, 24, 2) \
    X(I_BAND, 25, 0) \
    X(I_LAND, 26, 0) \
    X(I_BOR, 27, 0) \
    X(I_LOR, 28, 0) \
    X(I_BXOR, 29, 0) \
    X(I_BNOT, 30, 0) \
    X(I_LNOT, 31, 0) \
    X(I_NEG, 32, 0) \
    X(I_SHL, 33, 0) \
    X(I_SHR, 34, 0) \
    X(I_EXNI, 35, 1) \
    X(I_EXNF, 36, 1) \
    X(I_EXNS, 37, 1) \
    X(I_EXNC, 38, 1) \
    X(I_EXNE, 39, 1) \
    X(I_EXGI, 40, 1) \
    X(I_EXGF, 41, 1) \
    X(I_EXGS, 42, 1) \
    X(I_EXGC, 43, 1) \
    X(I_EXGE, 44, 1) \
    X(I_EXLI, 45, 1) \
    X(I_EXLF, 46, 1) \
    X(I_EXLS, 47, 1) \
    X(I_EXLC, 48, 1) \
    X(I_EXLE, 49, 1) \
    X(I_EXMI, 50, 1) \
    X(I_EXMF, 51, 1) \
    X(I_EXMS, 52, 1) \
    X(I_EXMC, 53, 1) \
    X(I_EXME, 54, 1) \
    X(I_EXSI, 55, 1) \
    X(I_EXSF, 56, 1) \
    X(I_EXSS, 57, 1) \
    X(I_EXSC, 58, 1) \
    X(I_EXSE, 59, 1) \
    X(I_DPNI, 60, 1) \
    X(I_DPNF, 61, 1) \
    X(I_DPNS, 62, 1) \
    X(I_DPNC, 63, 1) \
    X(I_DPNE, 64, 1) \
    X(I_DPGI, 65, 1) \
    X(I_DPGF, 66, 1) \
    X(I_DPGS, 67, 1) \
    X(I_DPGC, 68, 1) \
    X(I_DPGE, 69, 1) \
    X(I_DPLI, 70, 1) \
    X(I_DPLF, 71, 1) \
    X(I_DPLS, 72, 1) \
    X(I_DPLC, 73, 1) \
    X(I_DPLE, 74, 1) \
    X(I_DPMI, 75, 1) \
    X(I_DPMF, 76, 1) \
    X(I_DPMS, 77, 1) \
    X(I_DPMC, 78, 1) \
    X(I_DPME, 79, 1) \
    X(I_DPSI, 80, 1) \
    X(I_DPSF, 81, 1) \
    X(I_DPSS, 82, 1) \
    X(I_DPSC, 83, 1) \
    X(I_DPSE, 84, 1) \
    X(I_ALTNA, 85, 1) \
    X(I_ALTGA, 86, 1) \
    X(I_ALTLA, 87, 1) \
    X(I_ALTNS, 88, 1) \
    X(I_ALTGS, 89, 1) \
    X(I_ALTLS, 90, 1) \
    X(I_ALTNM, 91, 1) \
    X(I_ALTGM, 92, 1) \
    X(I_ALTLM, 93, 1) \
    X(I_ALTND, 94, 1) \
    X(I_ALTGD, 95, 1) \
    X(I_ALTLD, 96, 1) \
    X(I_INCN, 97, 1) \
    X(I_INCG, 98, 1) \
    X(I_INCL, 99, 1) \
    X(I_DECN, 100, 1) \
    X(I_DECG, 101, 1) \
    X(I_DECL, 102, 1) \
    X(I_POP1, 103, 0) \
    X(I_POP2, 104, 0) \
    X(I_POP3, 105, 0) \
    X(I_POP4, 106, 0) \
    X(I_POP5, 107, 0) \
    X(I_POP6, 108, 0) \
    X(I_POP7, 109, 0) \
    X(I_POP8, 110, 0) \
    X(I_POP, 111, 0) \
    X(I_POPD, 112, 1) \
    X(I_CVIF, 113, 0) \
    X(I_CVFI, 114, 0) \
    X(I_DUP, 115, 0) \
    X(I_XCHG, 116, 0) \
    X(I_JMP, 117, 2) \
    X(I_JZ, 118, 2) \
    X(I_JNZ, 119, 2) \
    X(I_DJNZ, 120, 3) \
    X(I_JTAB, 121, PCODE_OPERAND_VARIABLE) \
    X(I_CALL, 122, 0) \
    X(I_CALLD, 123, 4) \
    X(I_RET, 124, 1) \
    X(I_SUS, 125, 0) \
    X(I_END, 126, 0) \
    X(I_DLY, 127, 0) \
    X(I_DUPX, 128, 0) \
    X(I_ABORT, 129, 0) \
    X(I_JGTZ, 130, 2) \
    X(I_JGEZ, 131, 2) \
    X(I_JLTZ, 132, 2) \
    X(I_JLEZ, 133, 2) \
    X(I_PUSHZ, 134, 0) \
    X(I_RAND, 135, 0) \
    X(I_PUSHN1, 136, 0) \
    X(I_CALLAS, 137, 0) \
    X(I_CALLDAS, 138, 4)

typedef struct ExpectedOpcode {
    int         index;
    const char *text;
    int         value;
    int         operandBytes;
} ExpectedOpcode;

#define GEN(ident, idx, bytes) { idx, #ident, ident, bytes },
static const ExpectedOpcode expectedOpcodes[] = { PCODE_EXPECTED(GEN) };
#define EXPECTED_COUNT ((int)(sizeof(expectedOpcodes) / sizeof(expectedOpcodes[0])))

static void test_table_matches_header(void)
{
    int i;
    int k;

    CHECK(EXPECTED_COUNT == PCODE_OPCODE_COUNT,
          "the expected-opcode list does not cover 0..N-1");
    CHECK((int)(sizeof(pcodeOpcodeTable) / sizeof(pcodeOpcodeTable[0])) ==
              PCODE_OPCODE_COUNT,
          "pcodeOpcodeTable is not PCODE_OPCODE_COUNT rows");

    for (k = 0; k < EXPECTED_COUNT; k++) {
        const ExpectedOpcode *e = &expectedOpcodes[k];

        /* order: the enumerator's real value must equal its position in the list */
        CHECK(e->value == e->index, "expected list is not in RCCInstruction_t order");
        if (e->value < 0 || e->value >= PCODE_OPCODE_COUNT) {
            continue;
        }
        /* name: table text must be the enumerator's own identifier */
        CHECK(pcodeOpcodeTable[e->value].name != NULL, "table row has no name");
        if (pcodeOpcodeTable[e->value].name != NULL) {
            if (strcmp(pcodeOpcodeTable[e->value].name, e->text) != 0) {
                printf("FAIL opcode %d: table says \"%s\", rccobj.h says \"%s\"\n",
                       e->value, pcodeOpcodeTable[e->value].name, e->text);
                failures++;
            }
            checks++;
        }
        /* size: re-derived from the header's operand token */
        CHECK(pcodeOpcodeTable[e->value].operandBytes == e->operandBytes,
              "operand size disagrees with the rccobj.h operand token");
        CHECK(Pcode_OpcodeName((unsigned)e->value) == pcodeOpcodeTable[e->value].name,
              "Pcode_OpcodeName disagrees with the table");
        CHECK(Pcode_OperandBytes((unsigned)e->value) == e->operandBytes,
              "Pcode_OperandBytes disagrees with the table");
    }

    /* every name is unique and starts with I_ — the table must stay a bijection */
    for (i = 0; i < PCODE_OPCODE_COUNT; i++) {
        const char *a = pcodeOpcodeTable[i].name;
        CHECK(a != NULL && a[0] == 'I' && a[1] == '_', "opcode name is not I_*");
        for (k = i + 1; k < PCODE_OPCODE_COUNT; k++) {
            if (strcmp(a, pcodeOpcodeTable[k].name) == 0) {
                printf("FAIL duplicate name \"%s\" at %d and %d\n", a, i, k);
                failures++;
            }
            checks++;
        }
    }
}

static void test_sizes_pinned_by_interpreter(void)
{
    /* The rows sampled in research/notes/formats/rcc-pcode.md plus the operand
     * sizes read directly off PC_Interpret's cursor advances. */
    CHECK(Pcode_OperandBytes(I_NOP) == 0, "I_NOP");
    CHECK(Pcode_OperandBytes(I_PSHIB) == 1, "I_PSHIB");
    CHECK(Pcode_OperandBytes(I_PSHIW) == 2, "I_PSHIW");
    CHECK(Pcode_OperandBytes(I_PSHID) == 4, "I_PSHID");
    CHECK(Pcode_OperandBytes(I_PUSHF) == 4, "I_PUSHF");
    CHECK(Pcode_OperandBytes(I_PUSHS) == 2, "I_PUSHS");
    CHECK(Pcode_OperandBytes(I_PUSHC) == 4, "I_PUSHC");
    CHECK(Pcode_OperandBytes(I_SELF) == 0, "I_SELF");
    CHECK(Pcode_OperandBytes(I_ADD) == 0, "I_ADD");
    CHECK(Pcode_OperandBytes(I_SUB) == 0, "I_SUB");
    CHECK(Pcode_OperandBytes(I_DIV) == 0, "I_DIV");
    CHECK(Pcode_OperandBytes(I_RET) == 1, "I_RET (0x7c: pops the exec frame, 1 B)");
    CHECK(Pcode_OperandBytes(I_SUS) == 0, "I_SUS (0x7d)");
    CHECK(Pcode_OperandBytes(I_DJNZ) == 3, "I_DJNZ is [v_1][a_2]");
    CHECK(Pcode_OperandBytes(I_POPD) == 1, "I_POPD");
    CHECK(Pcode_OperandBytes(I_POP) == 0, "I_POP takes n from the stack");
    CHECK(Pcode_OperandBytes(I_EXSE) == 1, "I_EXSE: header omits the width, [I] says 1");
    CHECK(Pcode_OperandBytes(I_JTAB) == PCODE_OPERAND_VARIABLE, "I_JTAB is variable");
    CHECK(Pcode_OperandBytes(I_CALL) == 0, "I_CALL takes the code pointer from the stack");
    CHECK(Pcode_OperandBytes(I_CALLAS) == 0, "I_CALLAS takes e and c from the stack");
    CHECK(Pcode_OperandBytes(I_CALLD) == 4, "I_CALLD");
    CHECK(Pcode_OperandBytes(I_CALLDAS) == 4, "I_CALLDAS size rests on rccobj.h alone");

    /* The interpreter dispatches cases 0..0x89 and lets 138 fall into default:. */
    CHECK(Pcode_IsImplemented(I_CALLDAS) == 0, "I_CALLDAS has no case in PC_Interpret");
    CHECK(Pcode_IsImplemented(I_NOP) == 1, "I_NOP is dispatched");
    CHECK(Pcode_IsImplemented(I_CALLAS) == 1, "I_CALLAS is dispatched (case 0x89)");
    CHECK(Pcode_IsImplemented(PCODE_OPCODE_COUNT) == -1, "opcode 139 is out of range");
    CHECK(Pcode_IsImplemented(255u) == -1, "opcode 255 is out of range");
    CHECK(Pcode_OpcodeName(PCODE_OPCODE_COUNT) == NULL, "name of opcode 139");
    CHECK(Pcode_OperandBytes(255u) == PCODE_OPERAND_UNPINNED, "size of opcode 255");
}

static void test_jump_table_widths(void)
{
    CHECK(Pcode_JumpTabRecordBytes(JT_END) == 1, "JT_END");
    CHECK(Pcode_JumpTabRecordBytes(JT_EQB) == 4, "JT_EQB [u8][i16]");
    CHECK(Pcode_JumpTabRecordBytes(JT_EQW) == 5, "JT_EQW [i16][i16]");
    CHECK(Pcode_JumpTabRecordBytes(JT_EQD) == 7, "JT_EQD [i32][i16]");
    CHECK(Pcode_JumpTabRecordBytes(JT_NE) == 7, "JT_NE");
    CHECK(Pcode_JumpTabRecordBytes(JT_LT) == 7, "JT_LT");
    CHECK(Pcode_JumpTabRecordBytes(JT_GT) == 7, "JT_GT");
    CHECK(Pcode_JumpTabRecordBytes(JT_LE) == 7, "JT_LE");
    CHECK(Pcode_JumpTabRecordBytes(JT_GE) == 7, "JT_GE");
    CHECK(Pcode_JumpTabRecordBytes(JT_RANGE) == 11, "JT_RANGE [i32][i32][i16]");
    CHECK(Pcode_JumpTabRecordBytes(JT_TABLE) == 11, "JT_TABLE header [i32][i32][i16]");
    CHECK(Pcode_JumpTabRecordBytes(JT_DEFAULT) == -1,
          "JT_DEFAULT is not dispatched by PC_Interpret: width unpinned (PD3)");
    CHECK(Pcode_JumpTabRecordBytes(99) == -1, "unknown jump-table kind");
    CHECK(strcmp(Pcode_JumpTabName(JT_RANGE), "JT_RANGE") == 0, "JT_RANGE name");
    CHECK(Pcode_JumpTabName(12) == NULL, "out of range jump-table kind");
}

/* ------------------------------------------------------------------------ */

static const uint8_t prog[] = {
    0x01, 0x2A,                             /* 0x00 I_PSHIB 42                */
    0x02, 0x34, 0x12,                       /* 0x02 I_PSHIW 0x1234            */
    0x04, 0x00, 0x00, 0xC0, 0x3F,           /* 0x05 I_PUSHF 1.5f              */
    0x31, 0x07,                             /* 0x0A I_EXLE v=7                */
    0x75, 0x06, 0x00,                       /* 0x0C I_JMP  field 0x0D -> 0x13 */
    0x78, 0x02, 0xFE, 0xFF,                 /* 0x0F I_DJNZ v=2 field 0x11 -> 0x0F */
    0x7C, 0x02,                             /* 0x13 I_RET 2                   */
    0x7E                                    /* 0x15 I_END                     */
};

static void expect_instr(const uint8_t *code, size_t len, size_t pc,
                         const char *name, int operandBytes, size_t nextPc)
{
    PcodeInstr in;
    PcodeDecodeResult r = Pcode_DecodeOne(code, len, pc, &in);
    char buf[160];

    if (r != PCODE_DECODE_OK) {
        snprintf(buf, sizeof(buf), "decode at 0x%lx failed: %s",
                 (unsigned long)pc, Pcode_StatusText(r));
        CHECK(0, buf);
        return;
    }
    snprintf(buf, sizeof(buf), "opcode at 0x%lx is %s", (unsigned long)pc, name);
    CHECK(in.name != NULL && strcmp(in.name, name) == 0, buf);
    snprintf(buf, sizeof(buf), "%s operandBytes == %d", name, operandBytes);
    CHECK(in.operandBytes == operandBytes, buf);
    snprintf(buf, sizeof(buf), "%s nextPc == 0x%lx", name, (unsigned long)nextPc);
    CHECK(in.nextPc == nextPc, buf);
    {
        size_t scan = 0;
        CHECK(Pcode_ScanNext(code, len, &in, &scan) == PCODE_DECODE_OK &&
                  scan == nextPc,
              "Pcode_ScanNext agrees with nextPc for fixed-size opcodes");
    }
}

static void test_decode_synthetic(void)
{
    const size_t len = sizeof(prog);
    PcodeInstr in;
    size_t target;

    expect_instr(prog, len, 0x00, "I_PSHIB", 1, 0x02);
    expect_instr(prog, len, 0x02, "I_PSHIW", 2, 0x05);
    expect_instr(prog, len, 0x05, "I_PUSHF", 4, 0x0A);
    expect_instr(prog, len, 0x0A, "I_EXLE", 1, 0x0C);
    expect_instr(prog, len, 0x0C, "I_JMP", 2, 0x0F);
    expect_instr(prog, len, 0x0F, "I_DJNZ", 3, 0x13);
    expect_instr(prog, len, 0x13, "I_RET", 1, 0x15);
    expect_instr(prog, len, 0x15, "I_END", 0, 0x16);

    /* branch convention: target = address of the 2-byte field + int16 offset */
    CHECK(Pcode_DecodeOne(prog, len, 0x0C, &in) == PCODE_DECODE_OK, "decode I_JMP");
    CHECK(Pcode_JumpTarget(prog, len, 0x0C, &in, &target) == PCODE_DECODE_OK,
          "I_JMP target");
    CHECK(target == 0x13, "I_JMP target is field(0x0D) + 6");
    CHECK(Pcode_DecodeOne(prog, len, 0x0F, &in) == PCODE_DECODE_OK, "decode I_DJNZ");
    CHECK(Pcode_JumpTarget(prog, len, 0x0F, &in, &target) == PCODE_DECODE_OK,
          "I_DJNZ target");
    CHECK(target == 0x0F, "I_DJNZ target is field(0x11) - 2");
    CHECK(Pcode_DecodeOne(prog, len, 0x00, &in) == PCODE_DECODE_OK, "decode I_PSHIB");
    CHECK(Pcode_JumpTarget(prog, len, 0x00, &in, &target) == PCODE_DECODE_NOT_JUMP_TABLE,
          "I_PSHIB has no branch target");

    /* a full linear walk of the synthetic program must land exactly on len */
    {
        size_t pc = 0;
        int steps = 0;
        while (pc < len) {
            PcodeInstr step;
            if (Pcode_DecodeOne(prog, len, pc, &step) != PCODE_DECODE_OK) {
                break;
            }
            pc = step.nextPc;
            steps++;
        }
        CHECK(steps == 8, "the synthetic program is 8 instructions");
        CHECK(pc == len, "the linear walk ends exactly at the buffer end");
    }
}

static void test_rejects(void)
{
    PcodeInstr in;
    static const uint8_t unknown[] = { 139u };
    static const uint8_t high[] = { 255u };
    static const uint8_t shortOperand[] = { 0x03u, 0x00u, 0x00u }; /* I_PSHID, 2 of 4 */
    static const uint8_t truncatedJtab[] = { 0x79u, 0x01u, 0x2Au }; /* JT_EQB cut short */
    static const uint8_t defaultJtab[] = { 0x79u, 0x0Bu, 0x00u };   /* JT_DEFAULT */

    CHECK(Pcode_DecodeOne(NULL, 4, 0, &in) == PCODE_DECODE_NULL_ARG, "null code");
    CHECK(Pcode_DecodeOne(prog, sizeof(prog), 0, NULL) == PCODE_DECODE_NULL_ARG,
          "null out");
    CHECK(Pcode_DecodeOne(prog, sizeof(prog), sizeof(prog), &in) == PCODE_DECODE_PC_OOB,
          "pc == len");
    CHECK(Pcode_DecodeOne(prog, sizeof(prog), 9000, &in) == PCODE_DECODE_PC_OOB,
          "pc past len");
    CHECK(Pcode_DecodeOne(unknown, sizeof(unknown), 0, &in) == PCODE_DECODE_UNKNOWN_OPCODE,
          "opcode 139 is unknown");
    CHECK(Pcode_DecodeOne(high, sizeof(high), 0, &in) == PCODE_DECODE_UNKNOWN_OPCODE,
          "opcode 255 is unknown");
    CHECK(in.name == NULL, "unknown opcode has no name");
    CHECK(Pcode_DecodeOne(shortOperand, sizeof(shortOperand), 0, &in) ==
              PCODE_DECODE_OPERAND_OOB,
          "I_PSHID with 2 of 4 operand bytes");
    CHECK(in.nextPc == 0, "failed decode reports the failing pc");
    CHECK(Pcode_DecodeOne(truncatedJtab, sizeof(truncatedJtab), 0, &in) ==
              PCODE_DECODE_TRUNCATED_JUMP_TABLE,
          "I_JTAB whose record chain runs off the end");
    CHECK(Pcode_DecodeOne(defaultJtab, sizeof(defaultJtab), 0, &in) ==
              PCODE_DECODE_UNPINNED_JUMP_TABLE,
          "JT_DEFAULT has no pinned width");
}

/* ------------------------------------------------------------------------ */
/* I_JTAB: one of every record kind, plus an out-of-line JT_TABLE body.      */
/* ------------------------------------------------------------------------ */

static const uint8_t jtabProg[] = {
    0x79,                                   /* 0x00 I_JTAB                    */
    0x01, 0x2A, 0x04, 0x00,                 /* 0x01 JT_EQB  2A off +4         */
    0x04, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, /* 0x05 JT_NE 7 off 0           */
    0x09, 0x01, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, /* 0x0C RANGE 1..3 */
    0x0A, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x03, 0x00, /* 0x17 TABLE 0..1, base 3 */
    0x00,                                   /* 0x22 JT_END                    */
    0x11, 0x00, 0x22, 0x00                  /* 0x23 the out-of-line i16 body  */
};

static void test_jump_table_decode(void)
{
    const size_t len = sizeof(jtabProg);
    PcodeInstr in;
    PcodeJumpTabRecord recs[8];
    PcodeDecodeResult r;
    int count = -1;
    size_t endPc = 0;
    size_t scan = 0;

    r = Pcode_DecodeOne(jtabProg, len, 0, &in);
    CHECK(r == PCODE_DECODE_OK, "I_JTAB decodes");
    CHECK(in.name != NULL && strcmp(in.name, "I_JTAB") == 0, "name is I_JTAB");
    CHECK((in.flags & PCODE_FLAG_JUMP_TABLE) != 0u, "I_JTAB sets JUMP_TABLE");
    CHECK((in.flags & PCODE_FLAG_TABLE_BODY) != 0u, "I_JTAB sets TABLE_BODY");
    CHECK(in.jtabRecords == 5u, "five JT records (JT_END included)");
    /* operand = 4 + 7 + 11 + 11 + 1 = 34 bytes, i.e. through the JT_END */
    CHECK(in.operandBytes == 34, "I_JTAB operand is the record chain through JT_END");
    CHECK(in.nextPc == 35, "I_JTAB nextPc is just past JT_END");

    r = Pcode_WalkJumpTable(jtabProg, len, &in, recs, 8, &count, &endPc);
    CHECK(r == PCODE_DECODE_OK, "Pcode_WalkJumpTable");
    CHECK(count == 5, "record count");
    CHECK(endPc == 35, "endPc past JT_END");
    CHECK(recs[0].kind == JT_EQB && recs[0].recordBytes == 4 &&
              recs[0].offset == 4 && recs[0].offsetField == 3,
          "JT_EQB record fields");
    CHECK(recs[1].kind == JT_NE && recs[1].recordBytes == 7 &&
              recs[1].offsetField == 10,
          "JT_NE record fields");
    CHECK(recs[2].kind == JT_RANGE && recs[2].lo == 1 && recs[2].hi == 3 &&
              recs[2].offsetField == 21,
          "JT_RANGE record fields");
    CHECK(recs[3].kind == JT_TABLE && recs[3].lo == 0 && recs[3].hi == 1 &&
              recs[3].tableAddr == 0x23 && recs[3].tableCount == 2,
          "JT_TABLE record fields");
    CHECK(recs[4].kind == JT_END && recs[4].recordBytes == 1 &&
              recs[4].nextAddr == 35,
          "JT_END record fields");

    /* truncation: ask for fewer records than exist — count still reports the total */
    {
        int few = -1;
        CHECK(Pcode_WalkJumpTable(jtabProg, len, &in, recs, 2, &few, NULL) ==
                  PCODE_DECODE_OK,
              "Pcode_WalkJumpTable with a small record array");
        CHECK(few == 5, "record count reports the table size, not the array size");
    }
    {
        PcodeInstr notJtab;
        CHECK(Pcode_DecodeOne(prog, sizeof(prog), 0x00, &notJtab) == PCODE_DECODE_OK,
              "decode I_PSHIB for the not-a-jump-table check");
        CHECK(Pcode_WalkJumpTable(prog, sizeof(prog), &notJtab, recs, 8, &count, &endPc) ==
                  PCODE_DECODE_NOT_JUMP_TABLE,
              "Pcode_WalkJumpTable refuses a non-I_JTAB instruction");
    }

    /* linear scan must skip the out-of-line table body; the VM itself does not */
    CHECK(Pcode_ScanNext(jtabProg, len, &in, &scan) == PCODE_DECODE_OK, "ScanNext");
    CHECK(scan == 0x27, "ScanNext skips the JT_TABLE body to the end of the buffer");

    /* a JT_TABLE whose body falls outside the buffer is rejected, not guessed */
    {
        static const uint8_t bad[] = {
            0x79u, 0x0Au, 0x00u, 0x00u, 0x00u, 0x01u, 0x00u, 0x00u,
            0x00u, 0x40u, 0x00u, 0x00u
        };
        PcodeInstr badIn;
        CHECK(Pcode_DecodeOne(bad, sizeof(bad), 0, &badIn) == PCODE_DECODE_BAD_JUMP_TABLE,
              "JT_TABLE body outside the buffer is malformed");
    }
    {
        static const uint8_t inverted[] = {
            0x79u, 0x0Au, 0x05u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
            0x00u, 0x00u, 0x00u, 0x00u
        };
        PcodeInstr invIn;
        CHECK(Pcode_DecodeOne(inverted, sizeof(inverted), 0, &invIn) ==
                  PCODE_DECODE_BAD_JUMP_TABLE,
              "JT_TABLE with hi < lo is malformed");
    }
}

/* ------------------------------------------------------------------------ */
/* Real data: a shipped .RPC object.                                         */
/* ------------------------------------------------------------------------ */

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/*
 * Decode from real entry points.
 *
 * A linear scan from 0x14 is only as good as the assumption that the whole
 * [0x14, infoTableOffset) region is instruction bytes; it is not — the region also
 * holds out-of-line JT_TABLE bodies and non-code padding, so a linear run stops at
 * the first data island (0x149 in DEFAULT.RPC, 0xa5e in SCRIPTS.RPC). The
 * interpreter never linear-scans: it enters at a service/routine address.
 *
 * So this peeks at the info table's Services records — `count` at infoTableOffset,
 * then `name\0` + u32 pcode address + u16 per record, the layout PC_LoadObject
 * walks at tnp_decompiled.c:78270-78290 — and decodes forward from a few real
 * entry addresses. The object lane owns the full info-table parser; this is a
 * read-only probe used only as decoder evidence.
 */
static void test_real_rpc_entries(const uint8_t *buf, size_t size, size_t info,
                                int showCount)
{
    uint32_t count;
    size_t p;
    uint32_t i;
    int tried = 0;
    unsigned long best = 0;

    count = rd_le32(buf + info);
    if (count == 0u || count > 100000u) {
        printf("  services table: implausible count %lu, skipped\n",
               (unsigned long)count);
        return;
    }
    p = info + 4u;
    for (i = 0; i < count && tried < showCount; i++) {
        size_t nameEnd = p;
        size_t pc;
        unsigned long run = 0;
        const char *name;
        size_t entry;

        while (nameEnd < size && buf[nameEnd] != 0u) {
            nameEnd++;
        }
        if (nameEnd >= size || nameEnd + 7u > size) {
            break;
        }
        name = (const char *)(buf + p);
        entry = (size_t)rd_le32(buf + nameEnd + 1u);
        p = nameEnd + 7u; /* name\0 + u32 address + u16 field */
        if (entry < 0x14u || entry >= info) {
            continue;
        }
        tried++;
        pc = entry;
        while (pc < info) {
            PcodeInstr entry_instr;
            size_t next;
            if (Pcode_DecodeOne(buf, info, pc, &entry_instr) != PCODE_DECODE_OK) {
                break;
            }
            if (Pcode_ScanNext(buf, info, &entry_instr, &next) != PCODE_DECODE_OK) {
                break;
            }
            run++;
            pc = next;
        }
        if (run > best) {
            best = run;
        }
        printf("  service \"%s\" entry 0x%lx -> %lu instructions, no unknown opcode"
               " (stopped at 0x%lx)\n", name, (unsigned long)entry, run,
               (unsigned long)pc);
        CHECK(run >= 1u, "a real service entry starts with a known opcode");
    }
    CHECK(tried > 0, "at least one service entry was probed");
    CHECK(best >= 500u, "at least one probed service decodes a long clean run");
    printf("  longest clean run from a real entry point: %lu instructions\n",
           (unsigned long)best);
}

static int test_real_rpc(const char *path)
{
    FILE *f = NULL;
    uint8_t *buf = NULL;
    long size;
    size_t info;
    size_t pc;
    unsigned long decoded = 0;
    unsigned long distinct = 0;
    unsigned long jtabs = 0;
    unsigned long scanPc;
    int histogram[PCODE_OPCODE_COUNT];
    int i;
    PcodeDecodeResult stop = PCODE_DECODE_OK;
    PcodeInstr in;

    memset(histogram, 0, sizeof(histogram));
    f = fopen(path, "rb");
    if (f == NULL) {
        printf("SKIP real .RPC: cannot open %s\n", path);
        return 0;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 1;
    }
    size = ftell(f);
    rewind(f);
    if (size < 0x15) {
        fclose(f);
        printf("SKIP real .RPC: %s is too small\n", path);
        return 0;
    }
    buf = (uint8_t *)malloc((size_t)size);
    if (buf == NULL || fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf);
        fclose(f);
        printf("FAIL could not read %s\n", path);
        return 1;
    }
    fclose(f);

    CHECK(memcmp(buf, "RCC-OBJ", 7) == 0 && buf[7] == 0, "magic is \"RCC-OBJ\\0\"");
    CHECK(rd_le32(buf + 8) == 2, "major version is 2 (PC_LoadObject's hard gate)");
    info = rd_le32(buf + 16);
    CHECK(info > 0x14 && info <= (size_t)size, "info table offset is inside the file");
    printf("  %s: version %lu.%lu, %ld bytes, pcode [0x14, 0x%lx)\n", path,
           (unsigned long)rd_le32(buf + 8), (unsigned long)rd_le32(buf + 12), size,
           (unsigned long)info);

    /* PC_Interpret treats [0x14, infoTableOffset) as the code region: its
     * "non-compiled code hit" test rejects addresses below 0x14 (the 20-byte
     * header) and addresses at or past the info table offset. */
    pc = 0x14;
    scanPc = pc;
    while (scanPc < info) {
        size_t next;
        stop = Pcode_DecodeOne(buf, info, scanPc, &in);
        if (stop != PCODE_DECODE_OK) {
            pc = scanPc;
            break;
        }
        if (Pcode_ScanNext(buf, info, &in, &next) != PCODE_DECODE_OK) {
            stop = PCODE_DECODE_BAD_JUMP_TABLE;
            pc = scanPc;
            break;
        }
        if (decoded < 6u) {
            printf("  0x%04lx  %-10s %d operand byte(s)\n", (unsigned long)scanPc,
                   in.name ? in.name : "?", in.operandBytes);
        }
        histogram[in.opcode]++;
        decoded++;
        scanPc = next;
    }
    pc = scanPc;
    for (i = 0; i < PCODE_OPCODE_COUNT; i++) {
        if (histogram[i] != 0) {
            distinct++;
        }
    }
    jtabs = (unsigned long)histogram[I_JTAB];

    printf("  decoded %lu instructions, %lu distinct opcodes, %lu I_JTAB, stopped at "
           "0x%lx: %s\n",
           decoded, distinct, jtabs, (unsigned long)pc, Pcode_StatusText(stop));
    /* The linear run from 0x14 is bounded by the first data island, so the bar is
     * modest; the entry-point probe below is the load-bearing check. */
    CHECK(decoded >= 100, "a real .RPC linear-scans a long run with no unknown opcode");
    CHECK(distinct >= 20, "the run uses a plausible spread of opcodes");
    CHECK(histogram[I_END] + histogram[I_RET] > 0, "the run contains a terminator");
    test_real_rpc_entries(buf, (size_t)size, info, 4);

    /* Decode at every possible pc in the code region. Most positions are mid-
     * instruction and must be rejected rather than read out of bounds; this is the
     * pass that makes an ASan/UBSan run meaningful over every opcode row and every
     * truncated-operand path. */
    {
        size_t probe;
        unsigned long clean = 0;
        unsigned long rejected = 0;

        for (probe = 0; probe < info; probe++) {
            PcodeInstr probeIn;
            if (Pcode_DecodeOne(buf, info, probe, &probeIn) == PCODE_DECODE_OK) {
                clean++;
            } else {
                rejected++;
            }
        }
        printf("  exhaustive per-pc decode: %lu positions, %lu decoded, %lu rejected\n",
               (unsigned long)info, clean, rejected);
        CHECK(clean > 0u, "some positions decode cleanly");
        CHECK(rejected > 0u, "mid-instruction positions are rejected");
    }

    free(buf);
    return 0;
}

int main(int argc, char **argv)
{
    printf("pcode opcode table: %d opcodes (PCODE_INSTRUCTION_COUNT = %d)\n",
           PCODE_OPCODE_COUNT, (int)PCODE_INSTRUCTION_COUNT);
    test_table_matches_header();
    test_sizes_pinned_by_interpreter();
    test_jump_table_widths();
    test_decode_synthetic();
    test_rejects();
    test_jump_table_decode();

    if (argc > 1) {
        printf("real .RPC sample:\n");
        test_real_rpc(argv[1]);
    } else {
        printf("note: pass a .RPC path to also linear-scan real pcode "
               "(e.g. unpacked/TNP/SCRIPTS.RPC)\n");
    }

    printf("checks=%d failures=%d\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
