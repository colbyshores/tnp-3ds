/*
 * opcodes.c — the PCODE opcode table and single-instruction decoder.
 *
 * The table below was assembled mechanically from exactly two sources and checked
 * row by row, and each row's comment records which one:
 *
 *   [H] research/sources/rtsource/rcc-freeze/rccobj.h — the row order is the
 *       `RCCInstruction_t` declaration order and the comment quotes that line's
 *       operand token from the `i u f s c e a v m d` legend (rccobj.h:17-26).
 *       "no operand token" means the header lists the opcode with no `*[...]`
 *       operand, i.e. a zero-operand stack operation.
 *   [I] PC_Interpret (FUN_00455a40), tnp_decompiled.c:79280-81342 — every row
 *       whose size is not "no operand token" was checked against that case's code
 *       cursor advance (`puVar16`), and every "no operand token" row was checked
 *       to advance the cursor by exactly 1 (the opcode byte).
 *
 * The two sources agree on 136 of 139 opcodes. The exceptions, and nothing else,
 * are called out inline below: I_EXSE (header token is missing its width),
 * I_JTAB (variable), I_CALLDAS (declared, never dispatched). See README.md.
 *
 * Provenance: spec-derived; opcode names, order and operand sizes are facts taken from the
 * recovered rccobj.h (no licence stated) and checked against tnp.exe.
 */

#include "opcodes.h"

/* ------------------------------------------------------------------------ */
/* Opcode table: index == opcode byte, order == RCCInstruction_t             */
/* ------------------------------------------------------------------------ */

const PcodeOpcodeInfo pcodeOpcodeTable[PCODE_OPCODE_COUNT] = {
    { "I_NOP", 0 },       /* no operand token */
    { "I_PSHIB", 1 },     /* *[i_1] */
    { "I_PSHIW", 2 },     /* *[i_2] */
    { "I_PSHID", 4 },     /* *[i_4] */
    { "I_PUSHF", 4 },     /* *[f_4] */
    { "I_PUSHS", 2 },     /* *[s_2] */
    { "I_PUSHC", 4 },     /* *[c_4] */
    { "I_SELF", 0 },      /* no operand token */
    { "I_ADD", 0 },       /* no operand token */
    { "I_SUB", 0 },       /* no operand token */
    { "I_MUL", 0 },       /* no operand token */
    { "I_DIV", 0 },       /* no operand token */
    { "I_MOD", 0 },       /* no operand token */
    { "I_TEQ", 0 },       /* no operand token */
    { "I_TNE", 0 },       /* no operand token */
    { "I_TLT", 0 },       /* no operand token */
    { "I_TGT", 0 },       /* no operand token */
    { "I_TLE", 0 },       /* no operand token */
    { "I_TGE", 0 },       /* no operand token */
    { "I_JEQ", 2 },       /* *[a_2] */
    { "I_JNE", 2 },       /* *[a_2] */
    { "I_JLT", 2 },       /* *[a_2] */
    { "I_JGT", 2 },       /* *[a_2] */
    { "I_JLE", 2 },       /* *[a_2] */
    { "I_JGE", 2 },       /* *[a_2] */
    { "I_BAND", 0 },      /* no operand token */
    { "I_LAND", 0 },      /* no operand token */
    { "I_BOR", 0 },       /* no operand token */
    { "I_LOR", 0 },       /* no operand token */
    { "I_BXOR", 0 },      /* no operand token */
    { "I_BNOT", 0 },      /* no operand token */
    { "I_LNOT", 0 },      /* no operand token */
    { "I_NEG", 0 },       /* no operand token */
    { "I_SHL", 0 },       /* no operand token */
    { "I_SHR", 0 },       /* no operand token */
    { "I_EXNI", 1 },      /* *[v_1] */
    { "I_EXNF", 1 },      /* *[v_1] */
    { "I_EXNS", 1 },      /* *[v_1] */
    { "I_EXNC", 1 },      /* *[v_1] */
    { "I_EXNE", 1 },      /* *[v_1] */
    { "I_EXGI", 1 },      /* *[v_1] */
    { "I_EXGF", 1 },      /* *[v_1] */
    { "I_EXGS", 1 },      /* *[v_1] */
    { "I_EXGC", 1 },      /* *[v_1] */
    { "I_EXGE", 1 },      /* *[v_1] */
    { "I_EXLI", 1 },      /* *[v_1] */
    { "I_EXLF", 1 },      /* *[v_1] */
    { "I_EXLS", 1 },      /* *[v_1] */
    { "I_EXLC", 1 },      /* *[v_1] */
    { "I_EXLE", 1 },      /* *[v_1] */
    { "I_EXMI", 1 },      /* *[m_1] */
    { "I_EXMF", 1 },      /* *[m_1] */
    { "I_EXMS", 1 },      /* *[m_1] */
    { "I_EXMC", 1 },      /* *[m_1] */
    { "I_EXME", 1 },      /* *[m_1] */
    { "I_EXSI", 1 },      /* *[m_1] */
    { "I_EXSF", 1 },      /* *[m_1] */
    { "I_EXSS", 1 },      /* *[m_1] */
    { "I_EXSC", 1 },      /* *[m_1] */
    { "I_EXSE", 1 },      /* *[m_] -- width omitted in rccobj.h; [I] advance is 1 */
    { "I_DPNI", 1 },      /* *[v_1] */
    { "I_DPNF", 1 },      /* *[v_1] */
    { "I_DPNS", 1 },      /* *[v_1] */
    { "I_DPNC", 1 },      /* *[v_1] */
    { "I_DPNE", 1 },      /* *[v_1] */
    { "I_DPGI", 1 },      /* *[v_1] */
    { "I_DPGF", 1 },      /* *[v_1] */
    { "I_DPGS", 1 },      /* *[v_1] */
    { "I_DPGC", 1 },      /* *[v_1] */
    { "I_DPGE", 1 },      /* *[v_1] */
    { "I_DPLI", 1 },      /* *[v_1] */
    { "I_DPLF", 1 },      /* *[v_1] */
    { "I_DPLS", 1 },      /* *[v_1] */
    { "I_DPLC", 1 },      /* *[v_1] */
    { "I_DPLE", 1 },      /* *[v_1] */
    { "I_DPMI", 1 },      /* *[m_1] */
    { "I_DPMF", 1 },      /* *[m_1] */
    { "I_DPMS", 1 },      /* *[m_1] */
    { "I_DPMC", 1 },      /* *[m_1] */
    { "I_DPME", 1 },      /* *[m_1] */
    { "I_DPSI", 1 },      /* *[m_1] */
    { "I_DPSF", 1 },      /* *[m_1] */
    { "I_DPSS", 1 },      /* *[m_1] */
    { "I_DPSC", 1 },      /* *[m_1] */
    { "I_DPSE", 1 },      /* *[m_1] */
    { "I_ALTNA", 1 },     /* *[v_1] */
    { "I_ALTGA", 1 },     /* *[v_1] */
    { "I_ALTLA", 1 },     /* *[v_1] */
    { "I_ALTNS", 1 },     /* *[v_1] */
    { "I_ALTGS", 1 },     /* *[v_1] */
    { "I_ALTLS", 1 },     /* *[v_1] */
    { "I_ALTNM", 1 },     /* *[v_1] */
    { "I_ALTGM", 1 },     /* *[v_1] */
    { "I_ALTLM", 1 },     /* *[v_1] */
    { "I_ALTND", 1 },     /* *[v_1] */
    { "I_ALTGD", 1 },     /* *[v_1] */
    { "I_ALTLD", 1 },     /* *[v_1] */
    { "I_INCN", 1 },      /* *[v_1] */
    { "I_INCG", 1 },      /* *[v_1] */
    { "I_INCL", 1 },      /* *[v_1] */
    { "I_DECN", 1 },      /* *[v_1] */
    { "I_DECG", 1 },      /* *[v_1] */
    { "I_DECL", 1 },      /* *[v_1] */
    { "I_POP1", 0 },      /* no operand token */
    { "I_POP2", 0 },      /* no operand token */
    { "I_POP3", 0 },      /* no operand token */
    { "I_POP4", 0 },      /* no operand token */
    { "I_POP5", 0 },      /* no operand token */
    { "I_POP6", 0 },      /* no operand token */
    { "I_POP7", 0 },      /* no operand token */
    { "I_POP8", 0 },      /* no operand token */
    { "I_POP", 0 },       /* no operand token */
    { "I_POPD", 1 },      /* *[u_1] */
    { "I_CVIF", 0 },      /* no operand token */
    { "I_CVFI", 0 },      /* no operand token */
    { "I_DUP", 0 },       /* no operand token */
    { "I_XCHG", 0 },      /* no operand token */
    { "I_JMP", 2 },       /* *[a_2] */
    { "I_JZ", 2 },        /* *[a_2] */
    { "I_JNZ", 2 },       /* *[a_2] */
    { "I_DJNZ", 3 },      /* *[v_1 a_2] */
    { "I_JTAB", PCODE_OPERAND_VARIABLE },      /* no operand token: variable JT record chain [I case 0x79] */
    { "I_CALL", 0 },      /* no operand token */
    { "I_CALLD", 4 },     /* *[c_4] */
    { "I_RET", 1 },       /* *[u_1] */
    { "I_SUS", 0 },       /* no operand token */
    { "I_END", 0 },       /* no operand token */
    { "I_DLY", 0 },       /* no operand token */
    { "I_DUPX", 0 },      /* no operand token */
    { "I_ABORT", 0 },     /* no operand token */
    { "I_JGTZ", 2 },      /* *[a_2] */
    { "I_JGEZ", 2 },      /* *[a_2] */
    { "I_JLTZ", 2 },      /* *[a_2] */
    { "I_JLEZ", 2 },      /* *[a_2] */
    { "I_PUSHZ", 0 },     /* no operand token */
    { "I_RAND", 0 },      /* no operand token */
    { "I_PUSHN1", 0 },    /* no operand token */
    { "I_CALLAS", 0 },    /* no operand token */
    { "I_CALLDAS", 4 },   /* *[c_4] -- [I] has NO case 138: header-only */

};

/* ------------------------------------------------------------------------ */
/* Jump-table records (rccobj.h:188-204, PC_Interpret case 0x79)             */
/* ------------------------------------------------------------------------ */

#define PCODE_JT_KIND_COUNT 12

static const char *const pcodeJumpTabNames[PCODE_JT_KIND_COUNT] = {
    "JT_END", "JT_EQB", "JT_EQW", "JT_EQD", "JT_NE", "JT_LT",
    "JT_GT", "JT_LE", "JT_GE", "JT_RANGE", "JT_TABLE", "JT_DEFAULT"
};

/*
 * Record widths, each one the distance the interpreter's not-taken path advances
 * past the record's kind byte (PC_Interpret case 0x79):
 *
 *   JT_END     puVar16 = puVar17 + 1                       -> 1
 *   JT_EQB     puVar18 = puVar17 + 2; puVar16 = puVar18+1  -> 4  [u8][i16 off]
 *   JT_EQW     puVar18 = puVar17 + 3; puVar16 = puVar18+1  -> 5  [i16][i16 off]
 *   JT_EQD     puVar18 = puVar17 + 5; puVar16 = puVar18+1  -> 7  [i32][i16 off]
 *   JT_NE..GE  puVar16 = puVar17 + 7                       -> 7  [i32][i16 off]
 *   JT_RANGE   puVar16 = puVar17 + 0xb                     -> 11 [i32][i32][i16 off]
 *   JT_TABLE   puVar16 = puVar17 + 0xb                     -> 11 [i32][i32][i16 tbl]
 *
 * JT_DEFAULT is not one of the interpreter's 11 cases; its `default:` arm prints
 * "PC_MAN: Unknown opcode in JmpTbl! [%d]" and advances 1 byte, which is an error
 * path, not an encoding. Width therefore stays unpinned (PORT DECISION PD3).
 */
int Pcode_JumpTabRecordBytes(int kind)
{
    switch (kind) {
    case PCODE_JT_END:   return 1;
    case PCODE_JT_EQB:   return 4;
    case PCODE_JT_EQW:   return 5;
    case PCODE_JT_EQD:   return 7;
    case PCODE_JT_NE:
    case PCODE_JT_LT:
    case PCODE_JT_GT:
    case PCODE_JT_LE:
    case PCODE_JT_GE:    return 7;
    case PCODE_JT_RANGE: return 11;
    case PCODE_JT_TABLE: return 11;
    default:             return -1;
    }
}

const char *Pcode_JumpTabName(int kind)
{
    if (kind < 0 || kind >= PCODE_JT_KIND_COUNT) {
        return NULL;
    }
    return pcodeJumpTabNames[kind];
}

/* Little-endian reads without alignment assumptions (pcode is byte-packed). */
static uint16_t pcode_rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static uint32_t pcode_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

typedef struct JtabWalk {
    size_t   endPc;     /* pc after the terminating JT_END            */
    size_t   bodyEnd;   /* furthest end of any out-of-line JT_TABLE body */
    uint32_t records;   /* records consumed, JT_END included          */
    int      hasTable;  /* a JT_TABLE record was seen                 */
} JtabWalk;

/*
 * Walk the JT record chain starting at `at` (the first record's kind byte).
 * Fills `recs` (optional, up to maxRecs) and `out`. Every read is bounds-checked
 * against `len`; a record kind with no pinned width stops the walk rather than
 * guessing (PD3).
 */
static PcodeDecodeResult pcode_walk_jtab(const uint8_t *code, size_t len, size_t at,
                                         PcodeJumpTabRecord *recs, int maxRecs,
                                         JtabWalk *out, int *countOut)
{
    JtabWalk w;
    int count = 0;

    w.endPc = at;
    w.bodyEnd = at;
    w.records = 0u;
    w.hasTable = 0;

    for (;;) {
        PcodeJumpTabRecord rec;
        int kind;
        int width;

        if (at >= len) {
            if (out != NULL) { *out = w; }
            return PCODE_DECODE_TRUNCATED_JUMP_TABLE;
        }
        kind = (int)code[at];
        width = Pcode_JumpTabRecordBytes(kind);
        if (width < 0) {
            if (out != NULL) { *out = w; }
            return PCODE_DECODE_UNPINNED_JUMP_TABLE;
        }
        if (at + (size_t)width > len) {
            if (out != NULL) { *out = w; }
            return PCODE_DECODE_TRUNCATED_JUMP_TABLE;
        }

        rec.kind = kind;
        rec.addr = at;
        rec.recordBytes = width;
        rec.nextAddr = at + (size_t)width;
        rec.lo = 0;
        rec.hi = 0;
        rec.offset = 0;
        rec.offsetField = 0;
        rec.tableAddr = 0;
        rec.tableCount = 0;

        switch (kind) {
        case PCODE_JT_END:
            break;
        case PCODE_JT_EQB:
            rec.offsetField = at + 2;
            rec.offset = (int32_t)(int16_t)pcode_rd16(code + at + 2);
            break;
        case PCODE_JT_EQW:
            rec.offsetField = at + 3;
            rec.offset = (int32_t)(int16_t)pcode_rd16(code + at + 3);
            break;
        case PCODE_JT_EQD:
        case PCODE_JT_NE:
        case PCODE_JT_LT:
        case PCODE_JT_GT:
        case PCODE_JT_LE:
        case PCODE_JT_GE:
            rec.offsetField = at + 5;
            rec.offset = (int32_t)(int16_t)pcode_rd16(code + at + 5);
            break;
        case PCODE_JT_RANGE:
            rec.lo = (int32_t)pcode_rd32(code + at + 1);
            rec.hi = (int32_t)pcode_rd32(code + at + 5);
            rec.offsetField = at + 9;
            rec.offset = (int32_t)(int16_t)pcode_rd16(code + at + 9);
            if (rec.hi < rec.lo) {          /* match JT_TABLE's sanity bound */
                if (out != NULL) { *out = w; }
                return PCODE_DECODE_BAD_JUMP_TABLE;
            }
            break;
        case PCODE_JT_TABLE: {
            int64_t entries;
            int64_t body;
            rec.lo = (int32_t)pcode_rd32(code + at + 1);
            rec.hi = (int32_t)pcode_rd32(code + at + 5);
            rec.offsetField = at + 9;
            rec.offset = (int32_t)(int16_t)pcode_rd16(code + at + 9);
            /* The i16 table is self-relative from its own field and out-of-line:
             * the interpreter's not-taken path resumes at at+11 regardless, so
             * the body cannot be inline (PORT DECISION PD2, confirmed on retail
             * SCRIPTS.RPC where the first JT_TABLE has base 6 and lands past the
             * JT_END + I_JMP that follow it). */
            if (rec.hi < rec.lo) {
                if (out != NULL) { *out = w; }
                return PCODE_DECODE_BAD_JUMP_TABLE;
            }
            entries = (int64_t)rec.hi - (int64_t)rec.lo + 1;
            body = (int64_t)at + 9 + (int64_t)rec.offset;
            if (entries < 0 || entries > (int64_t)len || body < 0 ||
                body + entries * 2 > (int64_t)len) {
                if (out != NULL) { *out = w; }
                return PCODE_DECODE_BAD_JUMP_TABLE;
            }
            rec.tableAddr = (size_t)body;
            rec.tableCount = (uint32_t)entries;
            w.hasTable = 1;
            if ((size_t)body + (size_t)entries * 2 > w.bodyEnd) {
                w.bodyEnd = (size_t)body + (size_t)entries * 2;
            }
            break;
        }
        default:
            /* unreachable: Pcode_JumpTabRecordBytes() rejected it above */
            if (out != NULL) { *out = w; }
            return PCODE_DECODE_UNPINNED_JUMP_TABLE;
        }

        if (recs != NULL && count < maxRecs) {
            recs[count] = rec;
        }
        count++;
        w.records++;
        at = rec.nextAddr;
        if (kind == PCODE_JT_END) {
            break;
        }
    }

    if (countOut != NULL) {
        *countOut = count;
    }
    w.endPc = at;
    if (out != NULL) {
        *out = w;
    }
    return PCODE_DECODE_OK;
}

/* ------------------------------------------------------------------------ */
/* Table access                                                            */
/* ------------------------------------------------------------------------ */

const char *Pcode_OpcodeName(unsigned opcode)
{
    if (opcode >= (unsigned)PCODE_OPCODE_COUNT) {
        return NULL;
    }
    return pcodeOpcodeTable[opcode].name;
}

int Pcode_OperandBytes(unsigned opcode)
{
    if (opcode >= (unsigned)PCODE_OPCODE_COUNT) {
        return PCODE_OPERAND_UNPINNED;
    }
    return pcodeOpcodeTable[opcode].operandBytes;
}

int Pcode_IsImplemented(unsigned opcode)
{
    if (opcode >= (unsigned)PCODE_OPCODE_COUNT) {
        return -1;
    }
    /* PC_Interpret's jump table covers cases 0..0x89; 138 falls into default:. */
    return (opcode == (unsigned)PCODE_I_CALLDAS) ? 0 : 1;
}

const char *Pcode_StatusText(PcodeDecodeResult result)
{
    switch (result) {
    case PCODE_DECODE_OK:                   return "ok";
    case PCODE_DECODE_NULL_ARG:             return "null argument";
    case PCODE_DECODE_PC_OOB:               return "pc outside code buffer";
    case PCODE_DECODE_OPERAND_OOB:          return "operand runs past code buffer";
    case PCODE_DECODE_UNKNOWN_OPCODE:       return "unknown opcode";
    case PCODE_DECODE_TRUNCATED_JUMP_TABLE: return "jump table runs past code buffer";
    case PCODE_DECODE_UNPINNED_JUMP_TABLE:  return "jump table record width unpinned";
    case PCODE_DECODE_BAD_JUMP_TABLE:       return "malformed jump table record";
    case PCODE_DECODE_NOT_JUMP_TABLE:       return "not a jump-table instruction";
    case PCODE_DECODE_UNPINNED_OPERAND:     return "operand size unpinned";
    }
    return "unknown status";
}

/* ------------------------------------------------------------------------ */
/* Decoder                                                                 */
/* ------------------------------------------------------------------------ */

PcodeDecodeResult Pcode_DecodeOne(const uint8_t *code, size_t len, size_t pc,
                                  PcodeInstr *out)
{
    PcodeInstr instr;
    unsigned op;
    int n;

    if (code == NULL || out == NULL) {
        return PCODE_DECODE_NULL_ARG;
    }

    instr.opcode = 0u;
    instr.name = NULL;
    instr.operandBytes = PCODE_OPERAND_UNPINNED;
    instr.nextPc = pc;
    instr.flags = 0u;
    instr.jtabRecords = 0u;

    if (pc >= len) {
        *out = instr;
        return PCODE_DECODE_PC_OOB;
    }

    op = (unsigned)code[pc];
    instr.opcode = (uint8_t)op;
    if (op >= (unsigned)PCODE_OPCODE_COUNT) {
        *out = instr;
        return PCODE_DECODE_UNKNOWN_OPCODE;
    }

    instr.name = pcodeOpcodeTable[op].name;
    if (op == (unsigned)PCODE_I_CALLDAS) {
        instr.flags |= (uint32_t)PCODE_FLAG_UNIMPLEMENTED;
    }
    n = pcodeOpcodeTable[op].operandBytes;

    if (n == PCODE_OPERAND_VARIABLE) {
        JtabWalk w;
        PcodeDecodeResult r;
        int64_t extent;

        instr.flags |= (uint32_t)PCODE_FLAG_JUMP_TABLE;
        r = pcode_walk_jtab(code, len, pc + 1u, NULL, 0, &w, NULL);
        if (r != PCODE_DECODE_OK) {
            *out = instr;
            return r;
        }
        extent = (int64_t)w.endPc - (int64_t)pc - 1;
        if (extent < 0 || extent > 0x7fffffff) {
            *out = instr;
            return PCODE_DECODE_BAD_JUMP_TABLE;
        }
        instr.operandBytes = (int)extent;
        instr.jtabRecords = w.records;
        if (w.hasTable && w.bodyEnd > w.endPc) {
            instr.flags |= (uint32_t)PCODE_FLAG_TABLE_BODY;
        }
        instr.nextPc = w.endPc;
        *out = instr;
        return PCODE_DECODE_OK;
    }

    if (n < 0) {
        *out = instr;
        return PCODE_DECODE_UNPINNED_OPERAND;
    }

    if ((size_t)n > len - 1u - pc) {
        *out = instr;
        return PCODE_DECODE_OPERAND_OOB;
    }

    instr.operandBytes = n;
    instr.nextPc = pc + 1u + (size_t)n;
    *out = instr;
    return PCODE_DECODE_OK;
}

/* The JT record chain of a decoded I_JTAB starts operandBytes before nextPc. */
static PcodeDecodeResult pcode_jtab_start(const uint8_t *code, const PcodeInstr *in,
                                          size_t *startOut)
{
    if (!(in->flags & PCODE_FLAG_JUMP_TABLE) || in->operandBytes < 0 ||
        in->nextPc < (size_t)in->operandBytes + 1u || code == NULL) {
        return PCODE_DECODE_NOT_JUMP_TABLE;
    }
    *startOut = in->nextPc - (size_t)in->operandBytes;
    return PCODE_DECODE_OK;
}

PcodeDecodeResult Pcode_ScanNext(const uint8_t *code, size_t len,
                                 const PcodeInstr *in, size_t *nextOut)
{
    JtabWalk w;
    size_t start;
    PcodeDecodeResult r;

    if (code == NULL || in == NULL || nextOut == NULL) {
        return PCODE_DECODE_NULL_ARG;
    }
    *nextOut = in->nextPc;
    if (!(in->flags & PCODE_FLAG_JUMP_TABLE)) {
        return PCODE_DECODE_OK;
    }
    r = pcode_jtab_start(code, in, &start);
    if (r != PCODE_DECODE_OK) {
        return r;
    }
    r = pcode_walk_jtab(code, len, start, NULL, 0, &w, NULL);
    if (r != PCODE_DECODE_OK) {
        return r;
    }
    if (w.bodyEnd > *nextOut) {
        *nextOut = w.bodyEnd;
    }
    return PCODE_DECODE_OK;
}

PcodeDecodeResult Pcode_WalkJumpTable(const uint8_t *code, size_t len,
                                      const PcodeInstr *in,
                                      PcodeJumpTabRecord *records,
                                      int maxRecords, int *countOut,
                                      size_t *endPcOut)
{
    JtabWalk w;
    size_t start;
    int written = 0;
    PcodeDecodeResult r;

    if (code == NULL || in == NULL) {
        return PCODE_DECODE_NULL_ARG;
    }
    if (countOut != NULL) {
        *countOut = 0;
    }
    r = pcode_jtab_start(code, in, &start);
    if (r != PCODE_DECODE_OK) {
        return r;
    }
    r = pcode_walk_jtab(code, len, start, records, maxRecords, &w, &written);
    if (endPcOut != NULL) {
        *endPcOut = w.endPc;
    }
    if (countOut != NULL) {
        *countOut = written;
    }
    return r;
}

/*
 * The fixed-size branch opcodes. Every one of them stores a 2-byte offset as the
 * last two bytes of its operand, relative to that field's own address:
 *
 *   I_JEQ..I_JGE  iVar9 = *(short *)((int)param_1 + 1) + -2;  (puVar16 = pc+3)
 *   I_JMP/I_JZ/I_JNZ/I_JGTZ..I_JLEZ
 *                 puVar16 = puVar16 + (short)*(ushort *)puVar16;  (puVar16 = pc+1)
 *   I_DJNZ        puVar16 = (uint *)((int)param_1 + 2 + (short)uVar25);
 *
 * which all reduce to target = fieldAddress + int16(offset).
 */
static int pcode_is_fixed_jump(unsigned op)
{
    if (op >= 19u && op <= 24u) { return 1; }  /* I_JEQ .. I_JGE */
    if (op == 117u || op == 118u || op == 119u) { return 1; } /* I_JMP, I_JZ, I_JNZ */
    if (op == 120u) { return 1; }              /* I_DJNZ: [v_1][a_2] */
    if (op >= 130u && op <= 133u) { return 1; } /* I_JGTZ .. I_JLEZ */
    return 0;
}

PcodeDecodeResult Pcode_JumpTarget(const uint8_t *code, size_t len, size_t pc,
                                   const PcodeInstr *in, size_t *targetOut)
{
    size_t field;
    int64_t target;
    int16_t off;

    if (code == NULL || in == NULL || targetOut == NULL) {
        return PCODE_DECODE_NULL_ARG;
    }
    if (!pcode_is_fixed_jump((unsigned)in->opcode) || in->operandBytes < 2) {
        return PCODE_DECODE_NOT_JUMP_TABLE;
    }
    field = pc + 1u + (size_t)in->operandBytes - 2u;
    if (field + 2u > len) {
        return PCODE_DECODE_OPERAND_OOB;
    }
    off = (int16_t)pcode_rd16(code + field);
    target = (int64_t)field + (int64_t)off;
    if (target < 0 || target >= (int64_t)len) {
        return PCODE_DECODE_PC_OOB;
    }
    *targetOut = (size_t)target;
    return PCODE_DECODE_OK;
}
