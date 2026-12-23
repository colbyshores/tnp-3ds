/*
 * values_selftest.c — validation for the pcode typed-value semantics in
 * ../values.c (arithmetic, comparison, conversion).
 *
 * Two independent things are checked:
 *
 *   1. The opcode numbers values.c switches on are the RCCInstruction_t values.
 *      Every call below passes rccobj.h's OWN enumerators (I_ADD, I_CVFI, ...),
 *      never a copy of the numbers, so a wrong constant in values.c produces a
 *      wrong answer here rather than agreeing with itself. The _Static_assert
 *      additionally pins the enumerator values themselves, so a reorder in
 *      rccobj.h fails the build.
 *   2. The behaviour, case by case. Cases marked PINNED are fixed by the retail
 *      interpreter PC_Interpret (see the evidence table in values.c); cases
 *      marked PORT are the documented port decisions PD1..PD8 and are asserted
 *      so a future change is a deliberate edit, not a silent drift.
 *
 * The pinned quirks worth knowing before touching this file:
 *   - I_DIV always yields a float: 7 / 2 == 3.5f, not 3.
 *   - I_DIV by zero yields FLT_MAX (0/0 yields 0.0f) and is NOT an error.
 *   - TEQ/TNE use |a-b| < 0.01 whenever a float is involved, so 1.0 == 1.005
 *     and, at the same time, 1.0 < 1.005. The ordering ops have no tolerance.
 *   - I_CVFI rounds to nearest (ties to even), it does not truncate: 2.7 -> 3.
 */

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "rccobj.h"
#include "vm.h"

_Static_assert(I_ADD == 8 && I_SUB == 9 && I_MUL == 10 && I_DIV == 11 &&
                   I_MOD == 12 && I_TEQ == 13 && I_TNE == 14 && I_TLT == 15 &&
                   I_TGT == 16 && I_TLE == 17 && I_TGE == 18 &&
                   I_BAND == 25 && I_LAND == 26 && I_BOR == 27 && I_LOR == 28 &&
                   I_BXOR == 29 && I_BNOT == 30 && I_LNOT == 31 &&
                   I_NEG == 32 && I_SHL == 33 && I_SHR == 34 &&
                   I_CVIF == 113 && I_CVFI == 114,
               "rccobj.h opcode numbers moved; values.c's mirror is now wrong");

static int checks;
static int failures;

#define CHECK(cond, msg)                                                  \
    do {                                                                  \
        checks++;                                                         \
        if (!(cond)) {                                                    \
            failures++;                                                   \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));       \
        }                                                                 \
    } while (0)

static PcodeValue vi(int32_t i)
{
    PcodeValue v;
    v.tag = PCV_INT;
    v.v.i = i;
    return v;
}

static PcodeValue vf(float f)
{
    PcodeValue v;
    v.tag = PCV_FLOAT;
    v.v.f = f;
    return v;
}

static PcodeValue vs(const char *s)
{
    PcodeValue v;
    v.tag = PCV_STRING;
    v.v.s = s;
    return v;
}

/* out must be an int result with the exact value want */
static void expect_int(int rc, PcodeValue out, int32_t want, const char *msg)
{
    CHECK(rc == 0, msg);
    CHECK(out.tag == PCV_INT, msg);
    CHECK(out.v.i == want, msg);
}

static void expect_float(int rc, PcodeValue out, float want, const char *msg)
{
    CHECK(rc == 0, msg);
    CHECK(out.tag == PCV_FLOAT, msg);
    CHECK(out.v.f == want, msg);
}

/* an op+operand combination the port must reject, with *out left as VOID */
static void expect_arith_type_error(int op, PcodeValue a, PcodeValue b,
                                    const char *msg)
{
    PcodeValue out;
    out.tag = PCV_ENTITY;
    out.v.i = 0x5a5a;
    CHECK(Pcode_ValueArith(op, a, b, &out) != 0, msg);
    CHECK(out.tag == PCV_VOID, msg);
}

static void expect_cmp_type_error(int op, PcodeValue a, PcodeValue b,
                                  const char *msg)
{
    int got = 7;
    CHECK(Pcode_ValueCompare(op, a, b, &got) != 0, msg);
    CHECK(got == 0, msg);
}

static void expect_conv_type_error(int op, PcodeValue in, const char *msg)
{
    PcodeValue out;
    out.tag = PCV_ENTITY;
    out.v.i = 0x5a5a;
    CHECK(Pcode_ValueConvert(op, in, &out) != 0, msg);
    CHECK(out.tag == PCV_VOID, msg);
}

/* ------------------------------------------------------------- arithmetic -- */

static void test_add(void)
{
    PcodeValue o;

    expect_int(Pcode_ValueArith(I_ADD, vi(2), vi(3), &o), o, 5, "ADD int 2+3");
    expect_float(Pcode_ValueArith(I_ADD, vf(2.5f), vf(1.5f), &o), o, 4.0f,
                 "ADD float 2.5+1.5");
    /* PINNED: mixed promotes to float, both operand orders */
    expect_float(Pcode_ValueArith(I_ADD, vi(2), vf(2.5f), &o), o, 4.5f,
                 "ADD mixed int+float");
    expect_float(Pcode_ValueArith(I_ADD, vf(2.5f), vi(2), &o), o, 4.5f,
                 "ADD mixed float+int");
    expect_int(Pcode_ValueArith(I_ADD, vi(-5), vi(5), &o), o, 0, "ADD negatives");
    /* int overflow wraps like the retail x86 add, it is not UB */
    expect_int(Pcode_ValueArith(I_ADD, vi(INT32_MAX), vi(1), &o), o, INT32_MIN,
               "ADD wraps at INT32_MAX+1");

    expect_arith_type_error(I_ADD, vs("abc"), vi(1), "ADD string,int rejected");
    expect_arith_type_error(I_ADD, vi(1), vs("abc"), "ADD int,string rejected");
}

static void test_sub(void)
{
    PcodeValue o;

    /* operand order: a is the deeper/left operand, so this is 2-5 */
    expect_int(Pcode_ValueArith(I_SUB, vi(2), vi(5), &o), o, -3, "SUB 2-5");
    expect_int(Pcode_ValueArith(I_SUB, vi(5), vi(2), &o), o, 3, "SUB 5-2");
    expect_float(Pcode_ValueArith(I_SUB, vf(2.5f), vf(1.0f), &o), o, 1.5f,
                 "SUB float 2.5-1.0");
    expect_float(Pcode_ValueArith(I_SUB, vi(3), vf(0.5f), &o), o, 2.5f,
                 "SUB mixed 3-0.5");
    expect_float(Pcode_ValueArith(I_SUB, vf(0.5f), vi(3), &o), o, -2.5f,
                 "SUB mixed 0.5-3");
    expect_int(Pcode_ValueArith(I_SUB, vi(INT32_MIN), vi(1), &o), o, INT32_MAX,
               "SUB wraps at INT32_MIN-1");
    expect_arith_type_error(I_SUB, vs("a"), vs("b"), "SUB string,string rejected");
    expect_arith_type_error(I_SUB, vi(1), vs("b"), "SUB int,string rejected");
}

static void test_mul(void)
{
    PcodeValue o;

    expect_int(Pcode_ValueArith(I_MUL, vi(3), vi(4), &o), o, 12, "MUL 3*4");
    expect_int(Pcode_ValueArith(I_MUL, vi(-3), vi(4), &o), o, -12, "MUL -3*4");
    expect_int(Pcode_ValueArith(I_MUL, vi(0), vi(99), &o), o, 0, "MUL by zero");
    expect_float(Pcode_ValueArith(I_MUL, vf(2.5f), vf(2.0f), &o), o, 5.0f,
                 "MUL float 2.5*2.0");
    expect_float(Pcode_ValueArith(I_MUL, vi(3), vf(1.5f), &o), o, 4.5f,
                 "MUL mixed 3*1.5");
    expect_int(Pcode_ValueArith(I_MUL, vi(0x40000000), vi(2), &o), o,
               (int32_t)0x80000000u, "MUL wraps");
    expect_arith_type_error(I_MUL, vi(2), vs("x"), "MUL int,string rejected");
}

static void test_div(void)
{
    PcodeValue o;

    /* PINNED: I_DIV is float division even for two ints — 7/2 is 3.5f. */
    expect_float(Pcode_ValueArith(I_DIV, vi(7), vi(2), &o), o, 3.5f,
                 "DIV int 7/2 promotes to 3.5 (pinned)");
    expect_float(Pcode_ValueArith(I_DIV, vi(6), vi(2), &o), o, 3.0f,
                 "DIV int 6/2 is 3.0f, still float-tagged");
    expect_float(Pcode_ValueArith(I_DIV, vf(7.0f), vf(2.0f), &o), o, 3.5f,
                 "DIV float 7/2");
    expect_float(Pcode_ValueArith(I_DIV, vi(7), vf(2.0f), &o), o, 3.5f,
                 "DIV mixed 7/2.0");
    expect_float(Pcode_ValueArith(I_DIV, vi(-7), vi(2), &o), o, -3.5f,
                 "DIV int -7/2");

    /* PINNED zero-divide: raw-bit test, result is float, NOT an error. */
    expect_float(Pcode_ValueArith(I_DIV, vi(1), vi(0), &o), o, FLT_MAX,
                 "DIV int 1/0 -> FLT_MAX");
    expect_float(Pcode_ValueArith(I_DIV, vf(1.0f), vi(0), &o), o, FLT_MAX,
                 "DIV float 1/0 -> FLT_MAX");
    expect_float(Pcode_ValueArith(I_DIV, vi(0), vi(0), &o), o, 0.0f,
                 "DIV 0/0 -> 0.0f");
    /* -0.0f has non-zero raw bits, so the retail guard misses it and IEEE wins */
    CHECK(Pcode_ValueArith(I_DIV, vi(1), vf(-0.0f), &o) == 0, "DIV 1/-0.0 ok");
    CHECK(o.tag == PCV_FLOAT && isinf(o.v.f) && signbit(o.v.f),
          "DIV 1/-0.0 -> -inf (raw-bit guard, pinned)");
    /* +0.0f has RAW BITS 0, so the pinned guard catches it too: FLT_MAX. */
    expect_float(Pcode_ValueArith(I_DIV, vi(1), vf(0.0f), &o), o, FLT_MAX,
                 "DIV 1/+0.0 -> FLT_MAX (raw-bit guard)");
    expect_arith_type_error(I_DIV, vi(1), vs("z"), "DIV int,string rejected");
}

static void test_mod(void)
{
    PcodeValue o;

    expect_int(Pcode_ValueArith(I_MOD, vi(7), vi(2), &o), o, 1, "MOD 7%2");
    /* PINNED: idiv semantics, i.e. truncated, sign follows the dividend */
    expect_int(Pcode_ValueArith(I_MOD, vi(-7), vi(2), &o), o, -1, "MOD -7%2");
    expect_int(Pcode_ValueArith(I_MOD, vi(7), vi(-2), &o), o, 1, "MOD 7%-2");
    expect_float(Pcode_ValueArith(I_MOD, vf(7.5f), vf(2.0f), &o), o, 1.5f,
                 "MOD float fmodf(7.5,2)");
    expect_float(Pcode_ValueArith(I_MOD, vi(7), vf(2.5f), &o), o, 2.0f,
                 "MOD mixed fmodf(7,2.5)");
    expect_float(Pcode_ValueArith(I_MOD, vf(-7.5f), vf(2.0f), &o), o, -1.5f,
                 "MOD float sign follows dividend");

    /* PORT PD3: retail has no guard and dies with #DE; the port faults instead. */
    o.tag = PCV_ENTITY;
    CHECK(Pcode_ValueArith(I_MOD, vi(7), vi(0), &o) != 0, "MOD int %0 is an error");
    CHECK(o.tag == PCV_VOID, "MOD int %0 leaves out VOID");
    /* PORT PD3: INT32_MIN % -1 also traps on x86; representable, so 0 here. */
    expect_int(Pcode_ValueArith(I_MOD, vi(INT32_MIN), vi(-1), &o), o, 0,
               "MOD INT32_MIN % -1 -> 0");
    /* float mod by zero is not guarded either way: fmodf gives NaN */
    CHECK(Pcode_ValueArith(I_MOD, vf(1.0f), vf(0.0f), &o) == 0, "MOD float /0 ok");
    CHECK(o.tag == PCV_FLOAT && isnan(o.v.f), "MOD float 1/0 -> NaN");
    expect_arith_type_error(I_MOD, vs("a"), vi(2), "MOD string,int rejected");
}

static void test_neg(void)
{
    PcodeValue o;

    expect_int(Pcode_ValueArith(I_NEG, vi(5), vi(0), &o), o, -5, "NEG 5");
    expect_int(Pcode_ValueArith(I_NEG, vi(-5), vi(0), &o), o, 5, "NEG -5");
    expect_int(Pcode_ValueArith(I_NEG, vi(0), vi(0), &o), o, 0, "NEG 0");
    /* wraps like x86 neg, like the retail int path */
    expect_int(Pcode_ValueArith(I_NEG, vi(INT32_MIN), vi(0), &o), o, INT32_MIN,
               "NEG INT32_MIN wraps");
    expect_float(Pcode_ValueArith(I_NEG, vf(2.5f), vi(0), &o), o, -2.5f,
                 "NEG float 2.5");
    expect_float(Pcode_ValueArith(I_NEG, vf(-2.5f), vi(0), &o), o, 2.5f,
                 "NEG float -2.5");
    CHECK(Pcode_ValueArith(I_NEG, vf(0.0f), vi(0), &o) == 0 &&
              o.tag == PCV_FLOAT && signbit(o.v.f),
          "NEG +0.0 -> -0.0 (float path keeps the sign bit)");
    expect_arith_type_error(I_NEG, vs("s"), vi(0), "NEG string rejected");
}

/* -------------------------------------------------------------- bitwise --- */

static void test_bitwise(void)
{
    PcodeValue o;

    expect_int(Pcode_ValueArith(I_BAND, vi(0xF0), vi(0x0C), &o), o, 0x00,
               "BAND 0xF0&0x0C");
    expect_int(Pcode_ValueArith(I_BAND, vi(0xFF), vi(0x0F), &o), o, 0x0F,
               "BAND 0xFF&0x0F");
    expect_int(Pcode_ValueArith(I_BOR, vi(0xF0), vi(0x0C), &o), o, 0xFC,
               "BOR 0xF0|0x0C");
    expect_int(Pcode_ValueArith(I_BXOR, vi(0xF0), vi(0x0C), &o), o, 0xFC,
               "BXOR 0xF0^0x0C");
    expect_int(Pcode_ValueArith(I_BXOR, vi(0x5A), vi(0x5A), &o), o, 0,
               "BXOR self");
    expect_int(Pcode_ValueArith(I_BNOT, vi(0), vi(0), &o), o, -1, "BNOT 0");
    expect_int(Pcode_ValueArith(I_BNOT, vi(5), vi(0), &o), o, -6, "BNOT 5");
    expect_int(Pcode_ValueArith(I_BNOT, vi(-1), vi(0), &o), o, 0, "BNOT -1");
    /* PORT PD6: bitwise is int-only, retail would chew raw bits of anything */
    expect_arith_type_error(I_BAND, vf(1.0f), vi(1), "BAND float rejected");
    expect_arith_type_error(I_BOR, vi(1), vs("s"), "BOR string rejected");
    expect_arith_type_error(I_BNOT, vf(1.0f), vi(0), "BNOT float rejected");
}

static void test_shifts(void)
{
    PcodeValue o;

    expect_int(Pcode_ValueArith(I_SHL, vi(1), vi(4), &o), o, 16, "SHL 1<<4");
    expect_int(Pcode_ValueArith(I_SHL, vi(-1), vi(31), &o), o, INT32_MIN,
               "SHL -1<<31");
    /* PINNED: x86 masks the shift count to 5 bits */
    expect_int(Pcode_ValueArith(I_SHL, vi(1), vi(32), &o), o, 1, "SHL 1<<32 -> 1");
    expect_int(Pcode_ValueArith(I_SHL, vi(1), vi(33), &o), o, 2, "SHL 1<<33 -> 2");
    expect_int(Pcode_ValueArith(I_SHR, vi(256), vi(4), &o), o, 16, "SHR 256>>4");
    /* PINNED: SHR is arithmetic, so negatives fill with ones */
    expect_int(Pcode_ValueArith(I_SHR, vi(-8), vi(1), &o), o, -4, "SHR -8>>1");
    expect_int(Pcode_ValueArith(I_SHR, vi(-1), vi(31), &o), o, -1, "SHR -1>>31");
    expect_int(Pcode_ValueArith(I_SHR, vi(INT32_MIN), vi(31), &o), o, -1,
               "SHR INT32_MIN>>31");
    expect_int(Pcode_ValueArith(I_SHR, vi(-8), vi(33), &o), o, -4,
               "SHR -8>>33 -> -4 (count masked)");
    expect_arith_type_error(I_SHL, vi(1), vf(2.0f), "SHL float count rejected");
    expect_arith_type_error(I_SHR, vf(1.0f), vi(2), "SHR float value rejected");
}

static void test_logical(void)
{
    PcodeValue o;

    expect_int(Pcode_ValueArith(I_LAND, vi(1), vi(2), &o), o, 1, "LAND 1&&2");
    expect_int(Pcode_ValueArith(I_LAND, vi(0), vi(2), &o), o, 0, "LAND 0&&2");
    expect_int(Pcode_ValueArith(I_LAND, vi(0), vi(0), &o), o, 0, "LAND 0&&0");
    expect_int(Pcode_ValueArith(I_LOR, vi(0), vi(3), &o), o, 1, "LOR 0||3");
    expect_int(Pcode_ValueArith(I_LOR, vi(0), vi(0), &o), o, 0, "LOR 0||0");
    expect_int(Pcode_ValueArith(I_LNOT, vi(0), vi(0), &o), o, 1, "LNOT 0");
    expect_int(Pcode_ValueArith(I_LNOT, vi(5), vi(0), &o), o, 0, "LNOT 5");
    /* PORT PD7: truthiness is by value, so any non-zero float is true */
    expect_int(Pcode_ValueArith(I_LAND, vf(1.0f), vf(1.0f), &o), o, 1,
               "LAND float true");
    expect_int(Pcode_ValueArith(I_LNOT, vf(0.0f), vi(0), &o), o, 1,
               "LNOT 0.0f -> true");
    /* PD7 divergence: retail tests raw bits, so -0.0f is truthy there. */
    expect_int(Pcode_ValueArith(I_LNOT, vf(-0.0f), vi(0), &o), o, 1,
               "LNOT -0.0f -> true (PD7)");
    expect_int(Pcode_ValueArith(I_LAND, vs("x"), vi(1), &o), o, 1,
               "LAND string,true");
    expect_int(Pcode_ValueArith(I_LOR, vs("x"), vi(0), &o), o, 1,
               "LOR string,false");
    expect_int(Pcode_ValueArith(I_LNOT, vs(""), vi(0), &o), o, 0,
               "LNOT empty string -> false (non-NULL)");
    expect_int(Pcode_ValueArith(I_LNOT, vs(NULL), vi(0), &o), o, 1,
               "LNOT NULL string -> true");
}

/* -------------------------------------------------------------- compare --- */

static int cmp(int op, PcodeValue a, PcodeValue b)
{
    int got = -1;
    int rc = Pcode_ValueCompare(op, a, b, &got);
    if (rc != 0) {
        failures++;
        checks++;
        printf("FAIL %s:%d: compare %d unexpectedly failed\n", __FILE__,
               __LINE__, op);
        return -1;
    }
    return got;
}

static void test_compare_int(void)
{
    CHECK(cmp(I_TEQ, vi(3), vi(3)) == 1, "TEQ int 3==3");
    CHECK(cmp(I_TEQ, vi(3), vi(4)) == 0, "TEQ int 3==4");
    CHECK(cmp(I_TNE, vi(3), vi(4)) == 1, "TNE int 3!=4");
    CHECK(cmp(I_TNE, vi(3), vi(3)) == 0, "TNE int 3!=3");
    CHECK(cmp(I_TLT, vi(1), vi(2)) == 1, "TLT 1<2");
    CHECK(cmp(I_TLT, vi(2), vi(1)) == 0, "TLT 2<1");
    CHECK(cmp(I_TLT, vi(2), vi(2)) == 0, "TLT 2<2");
    CHECK(cmp(I_TGT, vi(3), vi(2)) == 1, "TGT 3>2");
    CHECK(cmp(I_TGT, vi(2), vi(3)) == 0, "TGT 2>3");
    CHECK(cmp(I_TLE, vi(2), vi(2)) == 1, "TLE 2<=2");
    CHECK(cmp(I_TLE, vi(3), vi(2)) == 0, "TLE 3<=2");
    CHECK(cmp(I_TGE, vi(2), vi(2)) == 1, "TGE 2>=2");
    CHECK(cmp(I_TGE, vi(1), vi(2)) == 0, "TGE 1>=2");
    CHECK(cmp(I_TEQ, vi(-1), vi(-1)) == 1, "TEQ negatives");
    CHECK(cmp(I_TLT, vi(-5), vi(5)) == 1, "TLT signed, not unsigned");
}

static void test_compare_float(void)
{
    /* PINNED: equality with a float involved uses |a-b| < 0.01 */
    CHECK(cmp(I_TEQ, vf(1.0f), vf(1.005f)) == 1, "TEQ float 1.0 vs 1.005 (eps)");
    CHECK(cmp(I_TNE, vf(1.0f), vf(1.005f)) == 0, "TNE float 1.0 vs 1.005 (eps)");
    CHECK(cmp(I_TEQ, vf(1.0f), vf(1.02f)) == 0, "TEQ float 1.0 vs 1.02 (outside)");
    CHECK(cmp(I_TNE, vf(1.0f), vf(1.02f)) == 1, "TNE float 1.0 vs 1.02");
    CHECK(cmp(I_TEQ, vf(1.0f), vf(1.0f)) == 1, "TEQ float exact");
    CHECK(cmp(I_TEQ, vf(-0.0f), vf(0.0f)) == 1, "TEQ -0.0 vs 0.0");
    /* the tolerance is absolute, not relative */
    CHECK(cmp(I_TEQ, vf(1000.0f), vf(1000.005f)) == 1, "TEQ eps absolute, small");
    CHECK(cmp(I_TEQ, vf(1000.0f), vf(1001.0f)) == 0, "TEQ eps absolute, large");
    /* mixed pairs promote; the int side is exact-converted then tolerated */
    CHECK(cmp(I_TEQ, vi(1), vf(1.005f)) == 1, "TEQ mixed int/float eps");
    CHECK(cmp(I_TEQ, vi(1), vf(1.5f)) == 0, "TEQ mixed outside eps");
    /* PINNED: the ordering ops have NO tolerance — both of these are true */
    CHECK(cmp(I_TEQ, vf(1.0f), vf(1.005f)) == 1 &&
              cmp(I_TLT, vf(1.0f), vf(1.005f)) == 1,
          "TEQ and TLT both true inside the epsilon (pinned quirk)");
    CHECK(cmp(I_TLT, vf(1.5f), vf(2.5f)) == 1, "TLT float");
    CHECK(cmp(I_TGT, vf(2.5f), vf(1.5f)) == 1, "TGT float");
    CHECK(cmp(I_TLE, vf(2.5f), vf(2.5f)) == 1, "TLE float equal");
    CHECK(cmp(I_TGE, vf(2.5f), vf(2.5f)) == 1, "TGE float equal");
    CHECK(cmp(I_TLT, vi(1), vf(1.5f)) == 1, "TLT mixed int<float");
    CHECK(cmp(I_TGT, vi(2), vf(1.5f)) == 1, "TGT mixed int>float");
    CHECK(cmp(I_TLT, vf(1.0f), vi(2)) == 1, "TLT mixed float<int");
    /* inf - inf is NaN, and |NaN| < 0.01 is false — retail behaves the same. */
    CHECK(cmp(I_TEQ, vf(INFINITY), vf(INFINITY)) == 0, "TEQ +inf vs +inf");
    CHECK(cmp(I_TEQ, vf(NAN), vf(NAN)) == 0, "TEQ NaN vs NaN (|nan|<0.01 false)");
    CHECK(cmp(I_TLT, vf(NAN), vf(1.0f)) == 0, "TLT NaN is false");
}

static void test_compare_entity(void)
{
    PcodeValue e3, e5;
    e3.tag = PCV_ENTITY; e3.v.i = 3;
    e5.tag = PCV_ENTITY; e5.v.i = 5;

    /* Entity references compare as their slot index (mixed with int sentinels). */
    CHECK(cmp(I_TEQ, e5, vi(5)) == 1, "TEQ entity5 == int5");
    CHECK(cmp(I_TEQ, e5, vi(6)) == 0, "TEQ entity5 != int6");
    CHECK(cmp(I_TNE, e5, vi(-1)) == 1, "TNE entity5 != int -1");
    CHECK(cmp(I_TEQ, e5, e5) == 1, "TEQ entity5 == entity5");
    CHECK(cmp(I_TLT, e3, vi(5)) == 1, "TLT entity3 < int5");
    CHECK(cmp(I_TGT, e5, vi(3)) == 1, "TGT entity5 > int3");
}

static void test_compare_string(void)
{
    /* PORT PD5: strcmp-based content comparison (retail compared raw indices) */
    CHECK(cmp(I_TEQ, vs("abc"), vs("abc")) == 1, "TEQ string equal");
    CHECK(cmp(I_TEQ, vs("abc"), vs("abd")) == 0, "TEQ string differ");
    CHECK(cmp(I_TNE, vs("abc"), vs("abd")) == 1, "TNE string differ");
    CHECK(cmp(I_TLT, vs("abc"), vs("abd")) == 1, "TLT string abc<abd");
    CHECK(cmp(I_TLT, vs("Z"), vs("a")) == 1, "TLT string is byte-wise signed");
    CHECK(cmp(I_TGT, vs("b"), vs("a")) == 1, "TGT string b>a");
    CHECK(cmp(I_TLE, vs("abc"), vs("abc")) == 1, "TLE string equal");
    CHECK(cmp(I_TGE, vs("abc"), vs("abc")) == 1, "TGE string equal");
    CHECK(cmp(I_TLT, vs(""), vs("a")) == 1, "TLT empty string sorts first");
    CHECK(cmp(I_TEQ, vs(""), vs("")) == 1, "TEQ two empty strings");
    /* a string never compares against a number, and NULL is not a value */
    expect_cmp_type_error(I_TEQ, vs("a"), vi(1), "TEQ string,int rejected");
    expect_cmp_type_error(I_TLT, vi(1), vs("a"), "TLT int,string rejected");
    expect_cmp_type_error(I_TEQ, vs(NULL), vs("a"), "TEQ NULL string rejected");
    expect_cmp_type_error(I_TGE, vs("a"), vs(NULL), "TGE string,NULL rejected");
}

/* -------------------------------------------------------------- convert --- */

static void test_convert(void)
{
    PcodeValue o;

    expect_float(Pcode_ValueConvert(I_CVIF, vi(3), &o), o, 3.0f, "CVIF 3 -> 3.0f");
    expect_float(Pcode_ValueConvert(I_CVIF, vi(-7), &o), o, -7.0f, "CVIF -7");
    expect_float(Pcode_ValueConvert(I_CVIF, vi(0), &o), o, 0.0f, "CVIF 0");
    /* PINNED: CVIF on a float is a no-op retag */
    expect_float(Pcode_ValueConvert(I_CVIF, vf(2.5f), &o), o, 2.5f,
                 "CVIF float passthrough");
    expect_conv_type_error(I_CVIF, vs("x"), "CVIF string rejected");

    expect_int(Pcode_ValueConvert(I_CVFI, vi(7), &o), o, 7,
               "CVFI int passthrough");
    /* PORT PD1 / pinned rounding mode: nearest, ties to EVEN — not truncation */
    expect_int(Pcode_ValueConvert(I_CVFI, vf(2.7f), &o), o, 3,
               "CVFI 2.7 -> 3 (rounds, not truncates)");
    expect_int(Pcode_ValueConvert(I_CVFI, vf(2.4f), &o), o, 2, "CVFI 2.4 -> 2");
    expect_int(Pcode_ValueConvert(I_CVFI, vf(2.5f), &o), o, 2,
               "CVFI 2.5 -> 2 (ties to even)");
    expect_int(Pcode_ValueConvert(I_CVFI, vf(3.5f), &o), o, 4,
               "CVFI 3.5 -> 4 (ties to even)");
    expect_int(Pcode_ValueConvert(I_CVFI, vf(-2.5f), &o), o, -2,
               "CVFI -2.5 -> -2 (ties to even)");
    expect_int(Pcode_ValueConvert(I_CVFI, vf(-2.7f), &o), o, -3, "CVFI -2.7 -> -3");
    expect_int(Pcode_ValueConvert(I_CVFI, vf(0.0f), &o), o, 0, "CVFI 0.0");
    expect_int(Pcode_ValueConvert(I_CVFI, vf(-0.0f), &o), o, 0, "CVFI -0.0");
    /* PORT PD1: out of range and NaN give INT32_MIN (retail stores 0) */
    expect_int(Pcode_ValueConvert(I_CVFI, vf(1e20f), &o), o, INT32_MIN,
               "CVFI huge -> INT32_MIN");
    expect_int(Pcode_ValueConvert(I_CVFI, vf(-1e20f), &o), o, INT32_MIN,
               "CVFI tiny -> INT32_MIN");
    expect_int(Pcode_ValueConvert(I_CVFI, vf(2147483648.0f), &o), o, INT32_MIN,
               "CVFI 2^31 -> INT32_MIN");
    expect_int(Pcode_ValueConvert(I_CVFI, vf(INFINITY), &o), o, INT32_MIN,
               "CVFI +inf -> INT32_MIN");
    expect_int(Pcode_ValueConvert(I_CVFI, vf(NAN), &o), o, INT32_MIN,
               "CVFI NaN -> INT32_MIN");
    /* largest float that survives a round-to-nearest into int32 */
    expect_int(Pcode_ValueConvert(I_CVFI, vf(2147483520.0f), &o), o, 2147483520,
               "CVFI 2^31-128 is the last in-range float");
    expect_conv_type_error(I_CVFI, vs("7"), "CVFI on a string with no index rejected");
    {   /* PINNED 0x457eb4: any non-float is relabelled, value unchanged */
        PcodeValue in = vi(41);
        in.tag = PCV_STRING_INDEX;
        expect_int(Pcode_ValueConvert(I_CVFI, in, &o), o, 41, "CVFI string index -> int");
        in.tag = PCV_ENTITY;
        expect_int(Pcode_ValueConvert(I_CVFI, in, &o), o, 41, "CVFI entity -> int");
    }

    /* NULL out / outBool are rejected, not dereferenced */
    CHECK(Pcode_ValueArith(I_ADD, vi(1), vi(1), NULL) != 0, "arith NULL out");
    CHECK(Pcode_ValueCompare(I_TEQ, vi(1), vi(1), NULL) != 0, "compare NULL out");
    CHECK(Pcode_ValueConvert(I_CVIF, vi(1), NULL) != 0, "convert NULL out");
}

/* ------------------------------------------------------------- dispatch --- */

static void test_unknown_opcodes(void)
{
    PcodeValue o;
    int b;

    /* every implemented opcode is covered above; anything else must be refused
     * rather than silently doing something */
    o.tag = PCV_ENTITY;
    CHECK(Pcode_ValueArith(I_NOP, vi(1), vi(1), &o) != 0, "I_NOP is not an arith op");
    CHECK(o.tag == PCV_VOID, "unknown arith leaves out VOID");
    CHECK(Pcode_ValueArith(I_JEQ, vi(1), vi(1), &o) != 0, "I_JEQ is not an arith op");
    CHECK(Pcode_ValueArith(I_PSHID, vi(1), vi(1), &o) != 0, "I_PSHID rejected");
    CHECK(Pcode_ValueArith(I_CVIF, vi(1), vi(1), &o) != 0, "CVIF is not arith");
    CHECK(Pcode_ValueArith(9999, vi(1), vi(1), &o) != 0, "out-of-range arith op");
    CHECK(Pcode_ValueCompare(I_ADD, vi(1), vi(1), &b) != 0, "I_ADD is not compare");
    CHECK(Pcode_ValueCompare(I_BNOT, vi(1), vi(1), &b) != 0, "I_BNOT is not compare");
    CHECK(Pcode_ValueCompare(9999, vi(1), vi(1), &b) != 0, "out-of-range compare op");
    CHECK(Pcode_ValueConvert(I_ADD, vi(1), &o) != 0, "I_ADD is not a conversion");
    CHECK(Pcode_ValueConvert(I_BAND, vi(1), &o) != 0, "I_BAND is not a conversion");
    CHECK(Pcode_ValueConvert(9999, vi(1), &o) != 0, "out-of-range convert op");
}

int main(void)
{
    test_add();
    test_sub();
    test_mul();
    test_div();
    test_mod();
    test_neg();
    test_bitwise();
    test_shifts();
    test_logical();
    test_compare_int();
    test_compare_entity();
    test_compare_float();
    test_compare_string();
    test_convert();
    test_unknown_opcodes();

    printf("values_selftest: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
