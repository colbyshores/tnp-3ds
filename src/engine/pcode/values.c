/*
 * values.c — typed-value semantics for the Take No Prisoners pcode VM.
 * Phase 3, C11. Lane: this file + tests/values_selftest.c (+ values.md).
 *
 * WHAT THIS IS
 *   Pure evaluation of the value-level pcode operations (arithmetic, comparison,
 *   conversion) over the tagged PcodeValue defined in vm.h. No VM state, no
 *   stack, no allocation, no I/O, no logging: vm.c owns the value stack and the
 *   per-slot tags, this file only answers "what does this opcode do to these
 *   typed operands". Each function returns 0 on success and nonzero on a type
 *   error, an unimplemented opcode, or (int MOD by zero — see PD3). On any
 *   nonzero return *out is set to a PCV_VOID zero value so a caller cannot
 *   publish a half-written result.
 *
 * OPERAND ORDER
 *   The VM pops the RIGHT operand first (it is on top: rccobj.h writes every
 *   binary op as `d1 d2 * d3`). So `a` is the deeper/left operand and `b` the
 *   top/right one, and SUB is a-b, DIV is a/b, SHR is a>>b. Confirmed against
 *   the retail case bodies (I_SUB at 0x455cf8 computes second-popped minus
 *   first-popped).
 *
 * EVIDENCE
 *   Rules are pinned by the retail interpreter PC_Interpret = FUN_00455a40 in
 *   research/bin/tnp_z_extract/tnp.exe unless marked PORT DECISION. Case bodies
 *   were read from the disassembly through the switch jump table at 0x458e30
 *   (case N -> table[N]) and cross-checked against the Ghidra decompile in
 *   ~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c:79280..81342.
 *
 *     opcode   retail VA   pinned behaviour
 *     I_ADD    0x455c55    int+int -> int; any float -> int operand converted
 *                           (fild) and float+float -> float
 *     I_SUB    0x455cf8    same, a-b
 *     I_MUL    0x455d9b    same, a*b
 *     I_DIV    0x455e3f    ALWAYS float: even int/int is (float)a/(float)b and
 *                           the result tag is 2. Divisor raw bits == 0 and
 *                           dividend raw bits != 0 -> CON_Printf("Divide by zero
 *                           error in %s\n") + push 0x7f7fffff (FLT_MAX) tag 2;
 *                           both zero -> push 0.0f tag 2, no message.
 *     I_MOD    0x455f76    int%int -> C remainder (idiv, truncated) tag 1;
 *                           any float -> fmod (FUN_004aeb1a -> CRT fmod at
 *                           0x4b5d20) tag 2. NO zero guard on the int path.
 *     I_TEQ    0x456021    int==int exact (cmp/sete). Any float involved:
 *                           fabsf(a-b) < 0.01 — the difference is rounded to
 *                           float (fstp dword) then compared against the DOUBLE
 *                           0.01 stored at 0x4e49f8. Result tag 1.
 *     I_TNE    0x456112    negation of I_TEQ, same epsilon.
 *     I_TLT    0x4561f8    exact compare; mixed pairs convert the int with fild
 *                           and compare exactly — NO epsilon on the ordering ops.
 *     I_TGT    0x4562bc    as above.
 *     I_TLE    0x456380    as above.
 *     I_TGE    0x456444    as above.
 *     I_BAND   0x456993    raw 32-bit slot AND, result tag 1 (no tag checks).
 *     I_LAND   0x4569cf    (a!=0 && b!=0) on raw slots -> 0/1 tag 1.
 *     I_BOR    0x456a1a    raw OR.
 *     I_LOR    0x456a56    (a!=0 || b!=0) -> 0/1.
 *     I_BXOR   0x456aa1    raw XOR.
 *     I_BNOT   0x456add    ~a (unary).
 *     I_LNOT   0x456b04    (a==0) -> 0/1.
 *     I_NEG    0x456b2b    unary: tag 2 -> -f tag 2, otherwise -i tag 1.
 *     I_SHL    0x456b96    a << (b & 0x1f) — x86 shift-count mask, pinned.
 *     I_SHR    0x456bcd    (int)a >> (b & 0x1f) — ARITHMETIC shift, pinned.
 *     I_CVIF   0x457e12    tag 2 -> fld (value unchanged), else fild (int ->
 *                           float); always stores tag 2. Never fails.
 *     I_CVFI   0x457e65    tag 2 -> fld + call 0x43e510, store low dword, tag 1;
 *                           tag != 2 -> just retag to 1 (value unchanged).
 *
 *   The float->int helper at 0x43e510 (named CRT_FloatToInteger in the workspace)
 *   is 6 instructions of substance:
 *       fistp qword ptr ds:0x4f0f4c ; mov eax,ds:0x4f0f4c ; mov edx,ds:0x4f0f50 ; ret
 *   i.e. a bare x87 `fistp` with NO control-word manipulation, so the rounding
 *   mode is whatever the ambient FPU control word says. The only code in the
 *   image that changes the control word is VID_BeginFrame (0x47e360) and
 *   VID_EndFrame (0x47e380) through Sys_SetFPUControl (0x4b0290) — the render
 *   bracket (24-bit precision + chop in, 64-bit + nearest out). None of
 *   PC_Interpret's ten callers (PC_Prim_*, PC_RunEntityMessages,
 *   PC_CallScriptFunction, ...) is inside that bracket, so the VM runs under the
 *   default control word: round to nearest, ties to even.
 *
 * PORT DECISIONS (not pinned, or pinned only as a hardware accident)
 *   PD1 CVFI rounding = round to nearest, ties to EVEN (floorf + an explicit tie
 *       rule, so the mode cannot be changed by a caller's fesetround), matching
 *       the retail default control word per the above.
 *       This is NOT C's truncation: the retail `(int)` cast (rcc-freeze
 *       Codegen.cpp:1225 emits I_CVFI for TK_INT) rounds, so (int)2.7 == 3 and
 *       (int)2.5 == 2 in the shipped engine. A caller that installs a chop
 *       control word (the render bracket) truncates instead; this port has no
 *       control word and pins nearest-even. Out-of-range or NaN input yields
 *       INT32_MIN; retail stores the low dword of the x87 integer indefinite,
 *       which is 0 — a documented divergence, chosen because C's out-of-range
 *       float->int cast is undefined behaviour and 0 would silently alias a real
 *       value.
 *   PD2 DIV by zero is NOT an error here: it reproduces the retail result
 *       (FLT_MAX float, or 0.0f for 0/0) and returns 0, because the retail
 *       interpreter continues after printing to the console. The console message
 *       is vm.c's job — this file does no I/O. The zero test is on the RAW BITS
 *       of the divisor exactly as retail does (`test edx,edx`), so a divisor of
 *       -0.0f (bits 0x80000000) is NOT caught and yields an IEEE infinity.
 *   PD3 int MOD by zero returns PCODE_VALUE_ERR_MODZERO (nonzero). Retail has no
 *       guard at all: idiv raises #DE and the process dies, which a portable
 *       implementation cannot reproduce. Same reasoning for INT32_MIN % -1,
 *       which also traps on x86; the port returns 0 for that one because it is
 *       representable.
 *   PD4 strings are rejected by arithmetic. Retail treats ANY tag != 2 as the
 *       integer path, so it would happily add two string indices. Tightened to a
 *       type error.
 *   PD5 string comparison is lexicographic on unsigned bytes — strcmp semantics,
 *       spelled locally so the engine keeps its no-libc-string rule — for all six
 *       relations, per the lane brief. Retail compares the raw string index /
 *       pointer as an int, so retail string ORDER is meaningless and retail
 *       string equality is index equality. For interned strings EQ/NE agree with
 *       strcmp; two distinct indices holding identical text disagree (retail:
 *       unequal, port: equal).
 *   PD6 bitwise and shift ops require PCV_INT operands; the logical ops
 *       (LAND/LOR/LNOT) accept PCV_INT, PCV_FLOAT and PCV_STRING. Retail
 *       applies all of them to raw slot bits with no tag check at all.
 *   PD7 truthiness for the logical ops is value-based: int != 0, float != 0.0f,
 *       string != NULL. Retail tests raw bits != 0, which makes -0.0f truthy
 *       there and false here.
 *   PD8 the `op` argument is the RCCInstruction_t value (rccobj.h:15-186).
 *       vm.h/opcodes.h expose no such enum, so the mirror lives here; vm.c must
 *       pass the opcode byte it decoded, which is already that same number.
 *       tests/values_selftest.c drives every case through rccobj.h's own I_*
 *       enumerators, so a wrong number here fails the suite.
 *
 * DEPENDENCIES
 *   libm: fmodf (float MOD) and floorf (CVFI rounding) only — both are already on
 *   the engine's allowlisted platform surface. No libc string/memory calls, no
 *   I/O, no globals, no rounding-mode dependence.
 */

#include "vm.h"

#include <float.h>
#include <math.h>
#include <string.h>

/* ---- PD8: opcode numbers, mirroring RCCInstruction_t (rccobj.h:15-186) ---- */
enum {
    PCODE_OPCODE_ADD  = 8,
    PCODE_OPCODE_SUB  = 9,
    PCODE_OPCODE_MUL  = 10,
    PCODE_OPCODE_DIV  = 11,
    PCODE_OPCODE_MOD  = 12,
    PCODE_OPCODE_TEQ  = 13,
    PCODE_OPCODE_TNE  = 14,
    PCODE_OPCODE_TLT  = 15,
    PCODE_OPCODE_TGT  = 16,
    PCODE_OPCODE_TLE  = 17,
    PCODE_OPCODE_TGE  = 18,
    PCODE_OPCODE_BAND = 25,
    PCODE_OPCODE_LAND = 26,
    PCODE_OPCODE_BOR  = 27,
    PCODE_OPCODE_LOR  = 28,
    PCODE_OPCODE_BXOR = 29,
    PCODE_OPCODE_BNOT = 30,
    PCODE_OPCODE_LNOT = 31,
    PCODE_OPCODE_NEG  = 32,
    PCODE_OPCODE_SHL  = 33,
    PCODE_OPCODE_SHR  = 34,
    PCODE_OPCODE_CVIF = 113,
    PCODE_OPCODE_CVFI = 114
};

/* Nonzero failure codes. Callers only need zero/nonzero; the distinct values
 * exist so vm.c can attribute a fault and so the selftest can be specific. */
enum {
    PCODE_VALUE_OK        = 0,
    PCODE_VALUE_ERR_NULL  = 1,  /* a NULL out / outBool                     */
    PCODE_VALUE_ERR_TYPE  = 2,  /* operand tag invalid for this opcode      */
    PCODE_VALUE_ERR_OPCODE = 3, /* op is not one of the implemented opcodes  */
    PCODE_VALUE_ERR_MODZERO = 4 /* int MOD by zero — retail traps, we fault  */
};

/* Pinned: the double 0.01 at 0x4e49f8, used only by TEQ/TNE when a float is
 * involved. Absolute, not relative. */
#define PCODE_FLOAT_EQ_EPSILON 0.01

/* CVFI input range that survives a round-to-nearest into int32. The largest
 * float below 2^31 is 2^31-128; INT32_MIN is exactly representable. */
#define PCODE_CVFI_LO (-2147483648.0f)
#define PCODE_CVFI_HI 2147483520.0f

static void pcv_clear(PcodeValue *out)
{
    out->tag = PCV_VOID;
    out->v.i = 0;
}

static int pcv_is_numeric(PcodeValue v)
{
    return v.tag == PCV_INT || v.tag == PCV_FLOAT;
}

/* Value of a numeric slot as a float, applying the pinned promotion rule: an
 * int slot is converted (retail `fild`), a float slot is used as-is. */
static float pcv_as_float(PcodeValue v)
{
    return (v.tag == PCV_FLOAT) ? v.v.f : (float)v.v.i;
}

/* Raw 32-bit slot image, independent of the tag — retail reads the slot as
 * DWORDs, which is what PD2's zero test needs. */
static uint32_t pcv_bits(PcodeValue v)
{
    uint32_t u = 0;
    memcpy(&u, &v.v.i, sizeof u);
    return u;
}

/* Truthiness (PD7). */
static int pcv_truthy(PcodeValue v)
{
    switch (v.tag) {
    case PCV_INT:    return v.v.i != 0;
    case PCV_FLOAT:  return v.v.f != 0.0f;
    case PCV_STRING: return v.v.s != NULL;
    default:         return 0;   /* unreachable: callers reject other tags */
    }
}

/* Arithmetic on int32 without signed overflow UB: wrap in the unsigned domain
 * and reinterpret. Retail is x86 add/sub/imul, which wraps identically. */
static int32_t i32_wrap(uint32_t u)
{
    int32_t r;
    memcpy(&r, &u, sizeof r);
    return r;
}

/* Arithmetic (sign-propagating) shift right for k in [0,31], spelled without
 * relying on >> of a negative value (implementation-defined in C11). */
static int32_t i32_sar(int32_t x, unsigned k)
{
    uint32_t r;

    if (k == 0u) {
        return x;
    }
    r = (uint32_t)x >> k;                 /* logical shift */
    if (x < 0) {
        r |= (uint32_t)~0u << (32u - k);  /* fill with the sign bit */
    }
    return i32_wrap(r);
}

/* Round to nearest, ties to even, for f already known to be inside
 * [INT32_MIN, 2^31-128] so both floorf(f) and the answer are representable.
 * Spelled out instead of calling lrintf so the rounding mode is fixed by the
 * source rather than inherited from fesetround() state, and so the engine's
 * platform surface stays at the libm calls it already allowlists.
 *
 * floorf + the tie rule is exact here: every float in range with a fractional
 * part has |f| < 2^24, where x.5 is exactly representable and f - floorf(f) is
 * exact, so the == 0.5f test really is a tie and not a rounding artefact. */
static int32_t f32_round_even(float f)
{
    float base = floorf(f);
    float frac = f - base;
    int32_t r = (int32_t)base;

    if (frac > 0.5f) {
        r += 1;
    } else if (frac == 0.5f && (r & 1) != 0) {
        r += 1;                           /* tie: move to the even neighbour */
    }
    return r;
}

/* strcmp with the C semantics the port decision names (compare as unsigned char,
 * so high bytes order above ASCII). Local so the engine keeps its no-libc-string
 * rule; behaviour is identical to strcmp for every input. */
static int pcv_strcmp(const char *x, const char *y)
{
    const unsigned char *a = (const unsigned char *)x;
    const unsigned char *b = (const unsigned char *)y;

    while (*a != 0u && *a == *b) {
        a++;
        b++;
    }
    return (int)*a - (int)*b;
}

/* Pinned TEQ/TNE float arm: |a-b| < 0.01, difference rounded to float first
 * (retail `fsub` + `fstp dword ptr`), then compared as a double. */
static int f32_eq_epsilon(float a, float b)
{
    float d = a - b;
    return (double)fabsf(d) < PCODE_FLOAT_EQ_EPSILON;
}

/* PINNED (every arithmetic/compare case of PC_Interpret): only tag 2 (float) is
 * special; an entity, code address or string index is the raw dword it is. */
static PcodeValue pcv_raw(PcodeValue v)
{
    if (v.tag == PCV_ENTITY || v.tag == PCV_CODE || v.tag == PCV_STRING_INDEX)
        v.tag = PCV_INT;
    return v;
}

/* ------------------------------------------------------------------ arith -- */

int Pcode_ValueArith(int op, PcodeValue a, PcodeValue b, PcodeValue *out)
{
    if (out == NULL) {
        return PCODE_VALUE_ERR_NULL;
    }
    pcv_clear(out);
    a = pcv_raw(a);
    b = pcv_raw(b);

    switch (op) {
    case PCODE_OPCODE_ADD:
    case PCODE_OPCODE_SUB:
    case PCODE_OPCODE_MUL: {
        if (!pcv_is_numeric(a) || !pcv_is_numeric(b)) {
            return PCODE_VALUE_ERR_TYPE;   /* PD4 */
        }
        if (a.tag == PCV_FLOAT || b.tag == PCV_FLOAT) {
            float x = pcv_as_float(a), y = pcv_as_float(b), r;
            if (op == PCODE_OPCODE_ADD)      r = x + y;
            else if (op == PCODE_OPCODE_SUB) r = x - y;
            else                             r = x * y;
            out->tag = PCV_FLOAT;
            out->v.f = r;
        } else {
            uint32_t x = (uint32_t)a.v.i, y = (uint32_t)b.v.i;
            int32_t r;
            if (op == PCODE_OPCODE_ADD)      r = i32_wrap(x + y);
            else if (op == PCODE_OPCODE_SUB) r = i32_wrap(x - y);
            else                             r = i32_wrap(x * y);
            out->tag = PCV_INT;
            out->v.i = r;
        }
        return PCODE_VALUE_OK;
    }

    case PCODE_OPCODE_DIV: {
        uint32_t xa, yb;
        if (!pcv_is_numeric(a) || !pcv_is_numeric(b)) {
            return PCODE_VALUE_ERR_TYPE;
        }
        /* Pinned: the guard is a raw-bit test on the divisor, then on the
         * dividend, and BOTH outcomes are stored as float (tag 2). */
        yb = pcv_bits(b);
        xa = pcv_bits(a);
        out->tag = PCV_FLOAT;
        if (yb == 0u) {
            /* Retail prints "Divide by zero error in %s\n" here; vm.c owns the
             * console. FLT_MAX is the retail bit pattern 0x7f7fffff. */
            out->v.f = (xa == 0u) ? 0.0f : FLT_MAX;
            return PCODE_VALUE_OK;
        }
        /* Pinned: I_DIV is float division even for two ints. */
        out->v.f = pcv_as_float(a) / pcv_as_float(b);
        return PCODE_VALUE_OK;
    }

    case PCODE_OPCODE_MOD: {
        if (!pcv_is_numeric(a) || !pcv_is_numeric(b)) {
            return PCODE_VALUE_ERR_TYPE;
        }
        if (a.tag == PCV_INT && b.tag == PCV_INT) {
            if (b.v.i == 0) {
                return PCODE_VALUE_ERR_MODZERO;   /* PD3 */
            }
            if (a.v.i == INT32_MIN && b.v.i == -1) {
                out->tag = PCV_INT;               /* PD3: representable here */
                out->v.i = 0;
                return PCODE_VALUE_OK;
            }
            out->tag = PCV_INT;
            out->v.i = a.v.i % b.v.i;             /* truncated, pinned */
        } else {
            out->tag = PCV_FLOAT;
            out->v.f = fmodf(pcv_as_float(a), pcv_as_float(b));
        }
        return PCODE_VALUE_OK;
    }

    case PCODE_OPCODE_NEG: {
        (void)b;                                  /* unary: b is ignored */
        if (!pcv_is_numeric(a)) {
            return PCODE_VALUE_ERR_TYPE;
        }
        if (a.tag == PCV_FLOAT) {
            out->tag = PCV_FLOAT;
            out->v.f = -a.v.f;
        } else {
            out->tag = PCV_INT;
            out->v.i = i32_wrap(0u - (uint32_t)a.v.i);   /* wraps like x86 neg */
        }
        return PCODE_VALUE_OK;
    }

    case PCODE_OPCODE_BAND:
    case PCODE_OPCODE_BOR:
    case PCODE_OPCODE_BXOR: {
        uint32_t x, y, r;
        if (a.tag != PCV_INT || b.tag != PCV_INT) {   /* PD6 */
            return PCODE_VALUE_ERR_TYPE;
        }
        x = (uint32_t)a.v.i;
        y = (uint32_t)b.v.i;
        if (op == PCODE_OPCODE_BAND)      r = x & y;
        else if (op == PCODE_OPCODE_BOR)  r = x | y;
        else                              r = x ^ y;
        out->tag = PCV_INT;
        out->v.i = i32_wrap(r);
        return PCODE_VALUE_OK;
    }

    case PCODE_OPCODE_BNOT: {
        (void)b;
        if (a.tag != PCV_INT) {
            return PCODE_VALUE_ERR_TYPE;
        }
        out->tag = PCV_INT;
        out->v.i = i32_wrap(~(uint32_t)a.v.i);
        return PCODE_VALUE_OK;
    }

    case PCODE_OPCODE_LAND:
    case PCODE_OPCODE_LOR: {
        int x, y;
        if (!pcv_is_numeric(a) && a.tag != PCV_STRING) {   /* PD6 */
            return PCODE_VALUE_ERR_TYPE;
        }
        if (!pcv_is_numeric(b) && b.tag != PCV_STRING) {
            return PCODE_VALUE_ERR_TYPE;
        }
        x = pcv_truthy(a);
        y = pcv_truthy(b);
        out->tag = PCV_INT;
        out->v.i = (op == PCODE_OPCODE_LAND) ? (x && y) : (x || y);
        return PCODE_VALUE_OK;
    }

    case PCODE_OPCODE_LNOT: {
        (void)b;
        if (!pcv_is_numeric(a) && a.tag != PCV_STRING) {
            return PCODE_VALUE_ERR_TYPE;
        }
        out->tag = PCV_INT;
        out->v.i = !pcv_truthy(a);
        return PCODE_VALUE_OK;
    }

    case PCODE_OPCODE_SHL:
    case PCODE_OPCODE_SHR: {
        unsigned k;
        if (a.tag != PCV_INT || b.tag != PCV_INT) {   /* PD6 */
            return PCODE_VALUE_ERR_TYPE;
        }
        k = (unsigned)b.v.i & 0x1fu;      /* pinned x86 shift-count mask */
        out->tag = PCV_INT;
        if (op == PCODE_OPCODE_SHL) {
            out->v.i = i32_wrap((uint32_t)a.v.i << k);
        } else {
            out->v.i = i32_sar(a.v.i, k);              /* pinned arithmetic */
        }
        return PCODE_VALUE_OK;
    }

    default:
        return PCODE_VALUE_ERR_OPCODE;
    }
}

/* ---------------------------------------------------------------- compare -- */

int Pcode_ValueCompare(int op, PcodeValue a, PcodeValue b, int *outBool)
{
    if (outBool == NULL) {
        return PCODE_VALUE_ERR_NULL;
    }
    *outBool = 0;

    switch (op) {
    case PCODE_OPCODE_TEQ:
    case PCODE_OPCODE_TNE:
    case PCODE_OPCODE_TLT:
    case PCODE_OPCODE_TGT:
    case PCODE_OPCODE_TLE:
    case PCODE_OPCODE_TGE:
        break;
    default:
        return PCODE_VALUE_ERR_OPCODE;
    }

    /* PD5: strings compare by content, and never against a number. */
    if (a.tag == PCV_STRING || b.tag == PCV_STRING) {
        int c;
        if (a.tag != PCV_STRING || b.tag != PCV_STRING) {
            return PCODE_VALUE_ERR_TYPE;
        }
        if (a.v.s == NULL || b.v.s == NULL) {
            return PCODE_VALUE_ERR_TYPE;
        }
        c = pcv_strcmp(a.v.s, b.v.s);
        switch (op) {
        case PCODE_OPCODE_TEQ: *outBool = (c == 0); break;
        case PCODE_OPCODE_TNE: *outBool = (c != 0); break;
        case PCODE_OPCODE_TLT: *outBool = (c <  0); break;
        case PCODE_OPCODE_TGT: *outBool = (c >  0); break;
        case PCODE_OPCODE_TLE: *outBool = (c <= 0); break;
        default:               *outBool = (c >= 0); break;
        }
        return PCODE_VALUE_OK;
    }

    a = pcv_raw(a);
    b = pcv_raw(b);

    if (!pcv_is_numeric(a) || !pcv_is_numeric(b)) {
        return PCODE_VALUE_ERR_TYPE;
    }

    if (a.tag == PCV_INT && b.tag == PCV_INT) {
        int32_t x = a.v.i, y = b.v.i;
        switch (op) {
        case PCODE_OPCODE_TEQ: *outBool = (x == y); break;   /* exact, pinned */
        case PCODE_OPCODE_TNE: *outBool = (x != y); break;
        case PCODE_OPCODE_TLT: *outBool = (x <  y); break;
        case PCODE_OPCODE_TGT: *outBool = (x >  y); break;
        case PCODE_OPCODE_TLE: *outBool = (x <= y); break;
        default:               *outBool = (x >= y); break;
        }
        return PCODE_VALUE_OK;
    }

    /* At least one float: the int is converted (pinned promotion). Ordering is
     * exact; only equality carries the pinned 0.01 tolerance. */
    {
        float x = pcv_as_float(a), y = pcv_as_float(b);
        switch (op) {
        case PCODE_OPCODE_TEQ: *outBool = f32_eq_epsilon(x, y); break;
        case PCODE_OPCODE_TNE: *outBool = !f32_eq_epsilon(x, y); break;
        case PCODE_OPCODE_TLT: *outBool = (x <  y); break;
        case PCODE_OPCODE_TGT: *outBool = (x >  y); break;
        case PCODE_OPCODE_TLE: *outBool = (x <= y); break;
        default:               *outBool = (x >= y); break;
        }
    }
    return PCODE_VALUE_OK;
}

/* ---------------------------------------------------------------- convert -- */

int Pcode_ValueConvert(int op, PcodeValue in, PcodeValue *out)
{
    if (out == NULL) {
        return PCODE_VALUE_ERR_NULL;
    }
    pcv_clear(out);
    in = pcv_raw(in);

    switch (op) {
    case PCODE_OPCODE_CVIF:
        /* Pinned: int -> float, float passes through unchanged, tag becomes 2. */
        if (!pcv_is_numeric(in)) {
            return PCODE_VALUE_ERR_TYPE;
        }
        out->tag = PCV_FLOAT;
        out->v.f = pcv_as_float(in);
        return PCODE_VALUE_OK;

    case PCODE_OPCODE_CVFI:
        /* Pinned: float -> int, int passes through unchanged, tag becomes 1. */
        if (!pcv_is_numeric(in)) {
            return PCODE_VALUE_ERR_TYPE;
        }
        out->tag = PCV_INT;
        if (in.tag == PCV_INT) {
            out->v.i = in.v.i;
            return PCODE_VALUE_OK;
        }
        /* PD1: round to nearest, ties to even (retail fistp under the default
         * control word). Out of range or NaN -> INT32_MIN. */
        if (!(in.v.f >= PCODE_CVFI_LO && in.v.f <= PCODE_CVFI_HI)) {
            out->v.i = INT32_MIN;
            return PCODE_VALUE_OK;
        }
        out->v.i = f32_round_even(in.v.f);
        return PCODE_VALUE_OK;

    default:
        return PCODE_VALUE_ERR_OPCODE;
    }
}
