/*
 * prims_selftest.c — validation for the pcode prim registry + built-in prims in
 * ../prims.c. Synthetic and asset-less: it needs no `.RPC`, no entity system and
 * no real PAL (a local PAL_Log stub backs the default sink).
 *
 * Proven here:
 *   1. Registry: register / find-by-identity / find-by-name / count; duplicate
 *      name and duplicate identity are refused; unknown identity and unknown name
 *      resolve to NULL (the interpreter's "unregistered" path).
 *   2. Identity binding (PcodePrims_BindIdentity) makes a name-registered prim
 *      findable by its object `0xffff - i` value.
 *   3. A printing prim actually emits — captured through a test sink installed
 *      with PcodePrims_SetLogSink, and through the default PAL_Log stub.
 *   4. String-arg handling (PD-P2): a resolved PCV_STRING prints verbatim; an
 *      unresolved PCV_STRING_INDEX / PCV_INT prints `<str #N>`.
 *   5. The math prims (sin/cos/floor) return the expected float and fault on a
 *      wrong argc or a non-numeric argument.
 *   6. PcodePrim_Call faults (nonzero) on a NULL prim.
 *
 * The built-in prims' names/arities are pinned from names/scripting.csv; their
 * semantics are PORT DECISIONS (see prims.c), so the assertions below encode the
 * port's chosen behaviour, not a retail-pinned one.
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "prims.h"
#include "vm.h"

/* ------------------------------------------------------------------ */
/* PAL_Log stub — backs prims.c's default sink without the whole PAL.  */
/* ------------------------------------------------------------------ */

static char g_pal_capture[512];
static int  g_pal_calls;

void PAL_Log(const char *msg)
{
    g_pal_calls++;
    if (msg != NULL) {
        size_t n = strlen(msg);
        if (n >= sizeof g_pal_capture) {
            n = sizeof g_pal_capture - 1;
        }
        memcpy(g_pal_capture, msg, n);
        g_pal_capture[n] = '\0';
    } else {
        g_pal_capture[0] = '\0';
    }
}

/* ------------------------------------------------------------------ */
/* Test sink (installed via PcodePrims_SetLogSink)                     */
/* ------------------------------------------------------------------ */

static char g_sink_capture[512];
static int  g_sink_calls;

static void capture_sink(const char *msg)
{
    g_sink_calls++;
    if (msg != NULL) {
        size_t n = strlen(msg);
        if (n >= sizeof g_sink_capture) {
            n = sizeof g_sink_capture - 1;
        }
        memcpy(g_sink_capture, msg, n);
        g_sink_capture[n] = '\0';
    } else {
        g_sink_capture[0] = '\0';
    }
}

/* ------------------------------------------------------------------ */
/* Harness                                                             */
/* ------------------------------------------------------------------ */

static int checks;
static int failures;

#define CHECK(cond, msg)                                             \
    do {                                                             \
        checks++;                                                    \
        if (!(cond)) {                                               \
            failures++;                                              \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));  \
        }                                                            \
    } while (0)

static PcodeValue vi(int32_t i)
{
    PcodeValue v; v.tag = PCV_INT;          v.v.i = i; return v;
}
static PcodeValue vf(float f)
{
    PcodeValue v; v.tag = PCV_FLOAT;        v.v.f = f; return v;
}
static PcodeValue vs(const char *s)
{
    PcodeValue v; v.tag = PCV_STRING;       v.v.s = s; return v;
}
static PcodeValue vsidx(int32_t idx)
{
    PcodeValue v; v.tag = PCV_STRING_INDEX; v.v.i = idx; return v;
}

static int float_eq(float a, float b)
{
    return fabsf(a - b) < 1e-4f;
}

/* A synthetic no-op prim the test registers to exercise Register/Find/Call. */
static int g_noop_calls;
static int noop_prim(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    (void)vm; (void)args; (void)argc;
    g_noop_calls++;
    if (ret != NULL) { ret->tag = PCV_VOID; ret->v.i = 0; }
    return PCODE_PRIM_OK;
}

/* A prim that returns its int argument doubled — proves a value-returning prim. */
static int double_prim(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    (void)vm;
    if (argc != 1 || args[0].tag != PCV_INT) {
        if (ret != NULL) { ret->tag = PCV_VOID; ret->v.i = 0; }
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = PCV_INT;
    ret->v.i = args[0].v.i * 2;
    return PCODE_PRIM_OK;
}

static void reset_capture(void)
{
    g_pal_capture[0] = '\0';  g_pal_calls  = 0;
    g_sink_capture[0] = '\0'; g_sink_calls = 0;
    g_noop_calls = 0;
}

/* ------------------------------------------------------------------ */

static void test_registry_basics(void)
{
    PcodePrim *p;

    PcodePrims_Reset();
    PcodePrims_Init();

    CHECK(PcodePrims_Count() == 19, "Init registers exactly 19 built-ins");

    /* Pinned names present with pinned arities. */
    p = PcodePrims_FindByName("sysprint"); CHECK(p && p->arity == 1, "sysprint arity 1");
    p = PcodePrims_FindByName("dprint");   CHECK(p && p->arity == 2, "dprint arity 2");
    p = PcodePrims_FindByName("dprint2");  CHECK(p && p->arity == 3, "dprint2 arity 3");
    p = PcodePrims_FindByName("dprint3");  CHECK(p && p->arity == 4, "dprint3 arity 4");
    p = PcodePrims_FindByName("pcprint");  CHECK(p && p->arity == 1, "pcprint arity 1");
    p = PcodePrims_FindByName("pcprint2"); CHECK(p && p->arity == 2, "pcprint2 arity 2");
    p = PcodePrims_FindByName("pcprint3"); CHECK(p && p->arity == 3, "pcprint3 arity 3");
    p = PcodePrims_FindByName("sin");      CHECK(p && p->arity == 1, "sin arity 1");
    p = PcodePrims_FindByName("cos");      CHECK(p && p->arity == 1, "cos arity 1");
    p = PcodePrims_FindByName("floor");    CHECK(p && p->arity == 1, "floor arity 1");
    p = PcodePrims_FindByName("fabs");     CHECK(p && p->arity == 1, "fabs arity 1");
    p = PcodePrims_FindByName("sqrt");     CHECK(p && p->arity == 1, "sqrt arity 1");
    p = PcodePrims_FindByName("asin");     CHECK(p && p->arity == 1, "asin arity 1");
    p = PcodePrims_FindByName("atan2");    CHECK(p && p->arity == 2, "atan2 arity 2");
    p = PcodePrims_FindByName("normalizeAngle");
    CHECK(p && p->arity == 1, "normalizeAngle arity 1");
    p = PcodePrims_FindByName("addNormalizedAngles");
    CHECK(p && p->arity == 2, "addNormalizedAngles arity 2");
    p = PcodePrims_FindByName("keyValue");
    CHECK(p && p->arity == 2, "keyValue arity 2");
    p = PcodePrims_FindByName("keyValueFor");
    CHECK(p && p->arity == 3, "keyValueFor arity 3");
    p = PcodePrims_FindByName("remove");
    CHECK(p && p->arity == 1, "remove arity 1");

    /* Built-ins start unbound (identity -1), so identity lookup misses. */
    CHECK(PcodePrims_Find(0xffff) == NULL, "unbound built-in not found by identity");
    CHECK(PcodePrims_Find(-1) == NULL, "negative identity never matches");

    /* Names the engine never registers must be NULL (scripting.md §7). */
    CHECK(PcodePrims_FindByName("rand") == NULL, "rand is not registered");
    CHECK(PcodePrims_FindByName("setFaceFlags") == NULL, "setFaceFlags is not registered");
    CHECK(PcodePrims_FindByName("angleToActor") == NULL, "entity prim not registered");
    /* frand is registered by retail but draws from an unpinned RNG; not ported. */
    CHECK(PcodePrims_FindByName("frand") == NULL, "frand is not registered (RNG unpinned)");

    /* Case-sensitive binding (PD-P6): retail lazy binding is byte-wise. */
    CHECK(PcodePrims_FindByName("SysPrint") == NULL, "name lookup is case-sensitive");
    CHECK(PcodePrims_FindByName(NULL) == NULL, "NULL name -> NULL");

    /* Init is idempotent. */
    PcodePrims_Init();
    CHECK(PcodePrims_Count() == 19, "Init is idempotent");
}

static void test_register_find_call(void)
{
    PcodePrim *p;
    PcodeValue args[1];
    PcodeValue ret;
    int rc;

    PcodePrims_Reset();

    /* Register a value-returning prim with a known identity. */
    rc = PcodePrims_Register("selftest.double", 0xfff0, 1, double_prim);
    CHECK(rc == PCODE_PRIM_OK, "register value prim");
    CHECK(PcodePrims_Count() == 1, "count after one register");

    p = PcodePrims_Find(0xfff0);
    CHECK(p != NULL && p->fn == double_prim, "find by identity");
    p = PcodePrims_FindByName("selftest.double");
    CHECK(p != NULL && p->arity == 1, "find by name");

    /* Call it through the invoke helper. */
    args[0] = vi(21);
    ret.tag = PCV_VOID; ret.v.i = -1;
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_INT && ret.v.i == 42,
          "value prim returns doubled int");

    /* Wrong argc / wrong type faults and clears ret. */
    rc = PcodePrim_Call(p, NULL, args, 0, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "value prim faults on argc 0");
    args[0] = vs("x");
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG && ret.tag == PCV_VOID,
          "value prim faults on non-int arg");

    /* A no-op prim: effect is a side-effect counter, ret stays void. */
    rc = PcodePrims_Register("selftest.noop", 0xfff1, 0, noop_prim);
    CHECK(rc == PCODE_PRIM_OK, "register noop prim");
    p = PcodePrims_Find(0xfff1);
    CHECK(p != NULL, "find noop by identity");
    ret.tag = PCV_INT; ret.v.i = 99;
    rc = PcodePrim_Call(p, NULL, NULL, 0, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_noop_calls == 1 && ret.tag == PCV_VOID,
          "noop prim ran once and returned void");

    /* Unknown identity / name -> NULL. */
    CHECK(PcodePrims_Find(0x1234) == NULL, "unknown identity -> NULL");
    CHECK(PcodePrims_FindByName("nope") == NULL, "unknown name -> NULL");

    /* PcodePrim_Call on a NULL prim faults. */
    rc = PcodePrim_Call(NULL, NULL, NULL, 0, &ret);
    CHECK(rc == PCODE_PRIM_ERR_STATE, "call NULL prim -> ERR_STATE");
}

static void test_registration_errors(void)
{
    int rc;

    PcodePrims_Reset();
    PcodePrims_Init();   /* 5 built-ins */

    /* Duplicate name (case-sensitive) refused. */
    rc = PcodePrims_Register("sin", -1, 1, noop_prim);
    CHECK(rc == PCODE_PRIM_ERR_STATE, "duplicate name refused");

    /* NULL name / NULL fn / negative arity refused. */
    CHECK(PcodePrims_Register(NULL, -1, 1, noop_prim) == PCODE_PRIM_ERR_STATE, "NULL name refused");
    CHECK(PcodePrims_Register("x", -1, 1, NULL) == PCODE_PRIM_ERR_STATE, "NULL fn refused");
    CHECK(PcodePrims_Register("x", -1, -1, noop_prim) == PCODE_PRIM_ERR_STATE, "negative arity refused");

    /* Duplicate identity refused (built-ins are -1, so use a fresh id twice). */
    CHECK(PcodePrims_Register("a", 0xffee, 0, noop_prim) == PCODE_PRIM_OK, "register a");
    CHECK(PcodePrims_Register("b", 0xffee, 0, noop_prim) == PCODE_PRIM_ERR_STATE, "duplicate identity refused");
}

static void test_bind_identity(void)
{
    PcodePrim *p;

    PcodePrims_Reset();
    PcodePrims_Init();

    /* Built-in sin is unbound; bind it to an object identity, then find it. */
    CHECK(PcodePrims_Find(0xfffe) == NULL, "sin unbound before bind");
    CHECK(PcodePrims_BindIdentity("sin", 0xfffe) == PCODE_PRIM_OK, "bind sin");
    p = PcodePrims_Find(0xfffe);
    CHECK(p != NULL && p->fn == PcodePrims_FindByName("sin")->fn, "find sin by bound identity");

    /* Binding an unknown name fails; a conflicting identity fails. */
    CHECK(PcodePrims_BindIdentity("nosuch", 0xfffd) == PCODE_PRIM_ERR_STATE, "bind unknown name fails");
    CHECK(PcodePrims_BindIdentity("cos", 0xfffe) == PCODE_PRIM_ERR_STATE, "conflicting identity fails");
    CHECK(PcodePrims_BindIdentity("cos", 0xfffd) == PCODE_PRIM_OK, "bind cos to free identity");
}

static void test_sysprint_emit(void)
{
    PcodePrim *p;
    PcodeValue args[1];
    PcodeValue ret;
    int rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    p = PcodePrims_FindByName("sysprint");
    CHECK(p != NULL, "sysprint present");

    /* Default sink (PAL_Log stub): a resolved string is emitted verbatim. */
    reset_capture();
    args[0] = vs("hello world");
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK, "sysprint ok");
    CHECK(g_pal_calls == 1, "sysprint emitted once via default sink");
    CHECK(strcmp(g_pal_capture, "hello world") == 0, "sysprint emitted the string verbatim");
    CHECK(ret.tag == PCV_VOID, "sysprint returns void");

    /* Installed capture sink: unresolved index -> <str #N>. */
    PcodePrims_SetLogSink(capture_sink);
    reset_capture();
    args[0] = vsidx(7);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_sink_calls == 1, "sysprint via capture sink");
    CHECK(strcmp(g_sink_capture, "<str #7>") == 0, "unresolved index -> <str #7>");

    /* A bare int is treated as an index too (PD-P2). */
    reset_capture();
    args[0] = vi(42);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && strcmp(g_sink_capture, "<str #42>") == 0,
          "int arg -> <str #42>");

    /* A float arg is not a string -> <not-str>, still success. */
    reset_capture();
    args[0] = vf(1.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && strcmp(g_sink_capture, "<not-str>") == 0,
          "non-string arg -> <not-str>");

    /* Wrong argc faults and emits nothing. */
    reset_capture();
    rc = PcodePrim_Call(p, NULL, args, 0, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG && g_sink_calls == 0, "sysprint argc!=1 faults, no emit");

    /* NULL resolved string pointer is tolerated (empty emit, no crash). */
    reset_capture();
    args[0] = vs(NULL);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_sink_calls == 1, "NULL string tolerated");

    PcodePrims_SetLogSink(NULL);   /* restore PAL_Log default */
}

static void test_dprint_emit(void)
{
    PcodePrim *p;
    PcodeValue args[2];
    PcodeValue ret;
    int rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    p = PcodePrims_FindByName("dprint");
    CHECK(p != NULL, "dprint present");

    PcodePrims_SetLogSink(capture_sink);

    reset_capture();
    args[0] = vi(5);
    args[1] = vs("hi");
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_sink_calls == 1, "dprint emitted once");
    CHECK(strstr(g_sink_capture, "dprint") != NULL, "dprint tagged");
    CHECK(strstr(g_sink_capture, "5") != NULL, "dprint rendered the int");
    CHECK(strstr(g_sink_capture, "hi") != NULL, "dprint rendered the string");

    /* A float arg renders as a decimal (PD-P4 format is not load-bearing). */
    reset_capture();
    args[0] = vf(3.5f);
    args[1] = vsidx(9);
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK, "dprint float ok");
    CHECK(strstr(g_sink_capture, "3.5") != NULL, "dprint rendered float");
    CHECK(strstr(g_sink_capture, "<str #9>") != NULL, "dprint rendered index");

    /* Wrong argc faults. */
    reset_capture();
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG && g_sink_calls == 0, "dprint argc!=2 faults");

    PcodePrims_SetLogSink(NULL);
}

static void test_math_prims(void)
{
    PcodePrim *s, *c, *f;
    PcodeValue args[1];
    PcodeValue ret;
    int rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    s = PcodePrims_FindByName("sin");
    c = PcodePrims_FindByName("cos");
    f = PcodePrims_FindByName("floor");

    /* sin */
    args[0] = vf(0.0f);
    rc = PcodePrim_Call(s, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && float_eq(ret.v.f, 0.0f), "sin(0)=0");
    args[0] = vf(1.5707963f);   /* pi/2 */
    rc = PcodePrim_Call(s, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 1.0f), "sin(pi/2)=1");
    args[0] = vi(0);            /* int promoted to float */
    rc = PcodePrim_Call(s, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && float_eq(ret.v.f, 0.0f), "sin(int 0)=0");
    args[0] = vs("x");
    rc = PcodePrim_Call(s, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG && ret.tag == PCV_VOID, "sin(string) faults");
    rc = PcodePrim_Call(s, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "sin argc!=1 faults");

    /* cos */
    args[0] = vf(0.0f);
    rc = PcodePrim_Call(c, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && float_eq(ret.v.f, 1.0f), "cos(0)=1");

    /* floor */
    args[0] = vf(2.7f);
    rc = PcodePrim_Call(f, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && float_eq(ret.v.f, 2.0f), "floor(2.7)=2");
    args[0] = vf(-2.3f);
    rc = PcodePrim_Call(f, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, -3.0f), "floor(-2.3)=-3");
    args[0] = vi(5);
    rc = PcodePrim_Call(f, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 5.0f), "floor(int 5)=5");
}

static void test_math_prims_extra(void)
{
    PcodePrim *p;
    PcodeValue args[2];
    PcodeValue ret;
    int rc;

    PcodePrims_Reset();
    PcodePrims_Init();

    /* fabs — PINNED (0x45a720): ABS(float) -> float. */
    p = PcodePrims_FindByName("fabs");
    args[0] = vf(-3.5f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && float_eq(ret.v.f, 3.5f), "fabs(-3.5)=3.5");
    args[0] = vi(-7);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 7.0f), "fabs(int -7)=7");
    args[0] = vs("x");
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG && ret.tag == PCV_VOID, "fabs(string) faults");
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "fabs argc!=1 faults");

    /* sqrt — PINNED (0x45a640): sqrt -> float, 0 for 0. */
    p = PcodePrims_FindByName("sqrt");
    args[0] = vf(0.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && float_eq(ret.v.f, 0.0f), "sqrt(0)=0");
    args[0] = vf(9.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 3.0f), "sqrt(9)=3");
    args[0] = vi(16);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 4.0f), "sqrt(int 16)=4");
    args[0] = vs("x");
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "sqrt(string) faults");

    /* asin — PINNED (0x45bfc0): asin(radians) -> float. */
    p = PcodePrims_FindByName("asin");
    args[0] = vf(0.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && float_eq(ret.v.f, 0.0f), "asin(0)=0");
    args[0] = vf(1.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 1.5707963f), "asin(1)=pi/2");
    args[0] = vf(2.0f);                 /* out of domain -> NaN, still success */
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && isnan(ret.v.f), "asin(2)=nan");
    rc = PcodePrim_Call(p, NULL, args, 0, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "asin argc!=1 faults");

    /* atan2 — PINNED (0x45c040): atan2(y=arg0, x=arg1) -> float. */
    p = PcodePrims_FindByName("atan2");
    args[0] = vf(0.0f); args[1] = vf(1.0f);
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && float_eq(ret.v.f, 0.0f), "atan2(0,1)=0");
    args[0] = vf(1.0f); args[1] = vf(0.0f);
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 1.5707963f), "atan2(1,0)=pi/2");
    args[0] = vf(1.0f); args[1] = vf(1.0f);
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 0.7853982f), "atan2(1,1)=pi/4");
    args[0] = vf(0.0f); args[1] = vf(-1.0f);
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 3.1415927f), "atan2(0,-1)=pi");
    args[0] = vs("x"); args[1] = vf(1.0f);
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "atan2(string arg) faults");
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "atan2 argc!=2 faults");

    /* normalizeAngle — PINNED (0x46c060): wrap radians to [-pi, pi); 0 if |x|>1e15. */
    p = PcodePrims_FindByName("normalizeAngle");
    args[0] = vf(0.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && float_eq(ret.v.f, 0.0f), "normalizeAngle(0)=0");
    args[0] = vf(1.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 1.0f), "normalizeAngle(1)=1 (in range)");
    args[0] = vf(6.2831855f);           /* 2*pi -> 0 */
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 0.0f), "normalizeAngle(2pi)=0");
    args[0] = vf(3.1415927f);           /* pi -> -pi (range is [-pi, pi)) */
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, -3.1415927f), "normalizeAngle(pi)=-pi");
    args[0] = vf(1e18f);                /* |x|>1e15 -> 0 */
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 0.0f), "normalizeAngle(1e18)=0 (guard)");
    args[0] = vs("x");
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "normalizeAngle(string) faults");

    /* addNormalizedAngles — PINNED (0x46c0d0): one-step normalised sum. */
    p = PcodePrims_FindByName("addNormalizedAngles");
    args[0] = vf(1.0f); args[1] = vf(1.0f);   /* 2 < pi, no adjust */
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && float_eq(ret.v.f, 2.0f), "add(1,1)=2");
    args[0] = vf(2.0f); args[1] = vf(2.0f);   /* 4 >= pi -> 4 - 2pi */
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 4.0f - 6.2831855f), "add(2,2)=4-2pi");
    args[0] = vf(-2.0f); args[1] = vf(-2.0f); /* -4 <= -pi -> -4 + 2pi */
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, -4.0f + 6.2831855f), "add(-2,-2)=-4+2pi");
    args[0] = vf(0.0f); args[1] = vf(0.0f);
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 0.0f), "add(0,0)=0");
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "addNormalizedAngles argc!=2 faults");
}

static void test_print_prims(void)
{
    PcodePrim *p;
    PcodeValue args[4];
    PcodeValue ret;
    int rc;
    int i;

    PcodePrims_Reset();
    PcodePrims_Init();
    PcodePrims_SetLogSink(capture_sink);

    /* dprint2 (arity 3) and dprint3 (arity 4) share the dprint renderer. */
    p = PcodePrims_FindByName("dprint2");
    reset_capture();
    for (i = 0; i < 3; i++) args[i] = vi(i + 1);
    rc = PcodePrim_Call(p, NULL, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_sink_calls == 1, "dprint2 emitted once");
    CHECK(strstr(g_sink_capture, "dprint") != NULL, "dprint2 tagged dprint");
    CHECK(strstr(g_sink_capture, "3") != NULL, "dprint2 rendered third arg");
    CHECK(ret.tag == PCV_VOID, "dprint2 returns void");
    reset_capture();
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG && g_sink_calls == 0, "dprint2 argc!=3 faults, no emit");

    p = PcodePrims_FindByName("dprint3");
    reset_capture();
    args[0] = vi(1); args[1] = vi(2); args[2] = vi(3); args[3] = vs("four");
    rc = PcodePrim_Call(p, NULL, args, 4, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_sink_calls == 1, "dprint3 emitted once");
    CHECK(strstr(g_sink_capture, "four") != NULL, "dprint3 rendered string arg");
    reset_capture();
    rc = PcodePrim_Call(p, NULL, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG && g_sink_calls == 0, "dprint3 argc!=4 faults");

    /* pcprint family (arity 1/2/3) share the pcprint renderer, tagged pcprint. */
    p = PcodePrims_FindByName("pcprint");
    reset_capture();
    args[0] = vs("hello");
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_sink_calls == 1, "pcprint emitted once");
    CHECK(strstr(g_sink_capture, "pcprint") != NULL, "pcprint tagged");
    CHECK(strstr(g_sink_capture, "hello") != NULL, "pcprint rendered arg");
    reset_capture();
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG && g_sink_calls == 0, "pcprint argc!=1 faults");

    p = PcodePrims_FindByName("pcprint2");
    reset_capture();
    args[0] = vi(7); args[1] = vs("x");
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && strstr(g_sink_capture, "7") != NULL, "pcprint2 rendered int");
    reset_capture();
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "pcprint2 argc!=2 faults");

    p = PcodePrims_FindByName("pcprint3");
    reset_capture();
    args[0] = vf(1.5f); args[1] = vi(2); args[2] = vsidx(4);
    rc = PcodePrim_Call(p, NULL, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && strstr(g_sink_capture, "1.5") != NULL, "pcprint3 rendered float");
    CHECK(strstr(g_sink_capture, "<str #4>") != NULL, "pcprint3 rendered index");
    reset_capture();
    rc = PcodePrim_Call(p, NULL, args, 4, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "pcprint3 argc!=3 faults");

    PcodePrims_SetLogSink(NULL);
}

/* ------------------------------------------------------------------ */
/* keyValue (entity-bound)                                             */
/* ------------------------------------------------------------------ */

/* Test KV provider: hits only for key "hit" with the expected kvIndex, returning
   a fixed float; misses otherwise. Records the kvIndex/key it was called with. */
static int  g_kv_calls;
static int  g_kv_last_index;
static char g_kv_last_key[64];

static int test_kv_provider(void *user, int kvIndex, const char *key, float *outFloat)
{
    (void)user;
    g_kv_calls++;
    g_kv_last_index = kvIndex;
    strncpy(g_kv_last_key, key ? key : "", sizeof g_kv_last_key - 1);
    g_kv_last_key[sizeof g_kv_last_key - 1] = '\0';
    if (key != NULL && strcmp(key, "hit") == 0) {
        *outFloat = 42.5f;
        return 1;
    }
    return 0;
}

static void test_key_value(void)
{
    PcodePrim  *p;
    PcodeValue  args[2];
    PcodeValue  ret;
    PcodeVm     vm;
    unsigned char entity[PC_ENTITY_SIZE_BYTES];
    int rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    p = PcodePrims_FindByName("keyValue");
    CHECK(p != NULL, "keyValue registered");
    if (p == NULL) return;

    memset(entity, 0, sizeof entity);
    memset(&vm, 0, sizeof vm);
    vm.selfEntity = entity;
    /* world-actor KV index (member 77, byte 0x134) = 5, little-endian. */
    entity[0x134] = 5; entity[0x135] = 0; entity[0x136] = 0; entity[0x137] = 0;

    /* No provider installed: a present key still misses -> default is returned. */
    PcodePrims_SetKvFloatProvider(NULL, NULL);
    args[0] = vs("hit"); args[1] = vf(9.0f);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && ret.v.f == 9.0f,
          "keyValue no provider -> default");

    /* Provider installed, key present -> the provider's float, and it saw the
       self entity's kvIndex (5) and the key text. */
    g_kv_calls = 0;
    PcodePrims_SetKvFloatProvider(test_kv_provider, NULL);
    args[0] = vs("hit"); args[1] = vf(9.0f);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && ret.v.f == 42.5f,
          "keyValue provider hit -> KV value");
    CHECK(g_kv_calls == 1 && g_kv_last_index == 5 && strcmp(g_kv_last_key, "hit") == 0,
          "keyValue passed self kvIndex + key to provider");

    /* Provider installed, key absent -> default. */
    args[0] = vs("miss"); args[1] = vf(-3.0f);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.f == -3.0f, "keyValue provider miss -> default");

    /* Non-string key (retail tag != 3) -> -2.0f, provider not consulted. */
    g_kv_calls = 0;
    args[0] = vi(7); args[1] = vf(1.0f);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && ret.v.f == -2.0f,
          "keyValue non-string key -> -2.0f");
    CHECK(g_kv_calls == 0, "keyValue non-string key skips provider");

    /* An int default is widened to float (PD-P10). */
    args[0] = vs("miss"); args[1] = vi(11);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && ret.v.f == 11.0f,
          "keyValue int default widened");

    /* Arity fault. */
    args[0] = vs("hit");
    rc = PcodePrim_Call(p, &vm, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "keyValue argc!=2 faults");
    /* Non-numeric default: retail reads it unconditionally and never faults, so the
       port falls back to a 0.0 default (PD-P10) instead of faulting. */
    args[0] = vs("miss"); args[1] = vs("notnum");
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && ret.v.f == 0.0f,
          "keyValue non-numeric default -> 0.0 (no fault)");

    /* NULL self entity: no crash, default returned (kvIndex stays -1). */
    vm.selfEntity = NULL;
    args[0] = vs("hit"); args[1] = vf(8.0f);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.f == 8.0f, "keyValue NULL self -> default");

    PcodePrims_SetKvFloatProvider(NULL, NULL);
}

/* ------------------------------------------------------------------ */
/* keyValueFor (entity-index-bound KV)                                 */
/* ------------------------------------------------------------------ */

static void test_key_value_for(void)
{
    PcodePrim  *p;
    PcodeValue  args[3];
    PcodeValue  ret;
    PcodeVm     vm;
    /* Two 444-byte pool slots so the prim can address index 0 and 1. */
    static unsigned char pool[2 * PC_ENTITY_SIZE_BYTES];
    int rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    p = PcodePrims_FindByName("keyValueFor");
    CHECK(p != NULL, "keyValueFor registered");
    if (p == NULL) return;

    memset(pool, 0, sizeof pool);
    memset(&vm, 0, sizeof vm);
    vm.entityPoolBase = pool;
    /* slot 0 world-actor KV index (byte 0x134) = 5; slot 1 left at 0 (no KV). */
    pool[0x134] = 5; pool[0x135] = 0; pool[0x136] = 0; pool[0x137] = 0;
    /* slot 1: set its KV index to -1 (free-slot init value) -> always a miss. */
    pool[PC_ENTITY_SIZE_BYTES + 0x134] = 0xff;
    pool[PC_ENTITY_SIZE_BYTES + 0x135] = 0xff;
    pool[PC_ENTITY_SIZE_BYTES + 0x136] = 0xff;
    pool[PC_ENTITY_SIZE_BYTES + 0x137] = 0xff;

    /* Provider hit: reads slot 0's kvIndex (5) and resolves "hit" -> 42.5. */
    g_kv_calls = 0;
    PcodePrims_SetKvFloatProvider(test_kv_provider, NULL);
    args[0] = vi(0); args[1] = vs("hit"); args[2] = vf(9.0f);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && ret.v.f == 42.5f,
          "keyValueFor provider hit -> KV value");
    CHECK(g_kv_calls == 1 && g_kv_last_index == 5 && strcmp(g_kv_last_key, "hit") == 0,
          "keyValueFor passed target kvIndex + key to provider");

    /* Provider miss -> default. */
    args[0] = vi(0); args[1] = vs("miss"); args[2] = vf(-3.0f);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.f == -3.0f, "keyValueFor miss -> default");

    /* A float entity index is truncated to int (retail CRT_FloatToInteger). */
    args[0] = vf(0.0f); args[1] = vs("hit"); args[2] = vf(9.0f);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.f == 42.5f, "keyValueFor float index truncated");

    /* Non-string key (retail tag != 3) -> -2.0f, provider not consulted. */
    g_kv_calls = 0;
    args[0] = vi(0); args[1] = vi(7); args[2] = vf(1.0f);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && ret.v.f == -2.0f,
          "keyValueFor non-string key -> -2.0f");
    CHECK(g_kv_calls == 0, "keyValueFor non-string key skips provider");

    /* Out-of-range index (PD-P11) -> default, provider not consulted. */
    g_kv_calls = 0;
    args[0] = vi(9999); args[1] = vs("hit"); args[2] = vf(7.0f);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.f == 7.0f && g_kv_calls == 0,
          "keyValueFor out-of-range index -> default (no provider call)");

    /* Slot whose KV index is -1 (free slot) -> miss -> default. */
    args[0] = vi(1); args[1] = vs("hit"); args[2] = vf(4.0f);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.f == 4.0f, "keyValueFor kvIndex -1 -> default");

    /* No pool bound (PD-P11) -> default. */
    vm.entityPoolBase = NULL;
    args[0] = vi(0); args[1] = vs("hit"); args[2] = vf(6.0f);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.f == 6.0f, "keyValueFor no pool -> default");
    vm.entityPoolBase = pool;

    /* Arity fault. */
    args[0] = vi(0); args[1] = vs("hit");
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "keyValueFor argc!=3 faults");

    /* Non-numeric default -> 0.0 (PD-P10). */
    args[0] = vi(0); args[1] = vs("miss"); args[2] = vs("notnum");
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && ret.v.f == 0.0f,
          "keyValueFor non-numeric default -> 0.0");

    PcodePrims_SetKvFloatProvider(NULL, NULL);
}

/* ------------------------------------------------------------------ */
/* remove (entity destroy seam)                                        */
/* ------------------------------------------------------------------ */

static int  g_destroy_calls;
static int  g_destroy_last_index;

static int test_destroy_provider(void *user, int entityIndex)
{
    (void)user;
    g_destroy_calls++;
    g_destroy_last_index = entityIndex;
    return 0;
}

static void test_remove(void)
{
    PcodePrim  *p;
    PcodeValue  args[1];
    PcodeValue  ret;
    int rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    p = PcodePrims_FindByName("remove");
    CHECK(p != NULL, "remove registered");
    if (p == NULL) return;

    /* No provider: a no-op that still returns void success (no crash). */
    PcodePrims_SetDestroyProvider(NULL, NULL);
    args[0] = vi(3);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "remove no provider -> void ok");

    /* Provider installed: int index passed through. */
    g_destroy_calls = 0; g_destroy_last_index = -999;
    PcodePrims_SetDestroyProvider(test_destroy_provider, NULL);
    args[0] = vi(3);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "remove returns void");
    CHECK(g_destroy_calls == 1 && g_destroy_last_index == 3,
          "remove passed int index to destroy provider");

    /* A float index is truncated to int. */
    g_destroy_calls = 0; g_destroy_last_index = -999;
    args[0] = vf(5.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_destroy_calls == 1 && g_destroy_last_index == 5,
          "remove float index truncated and passed");

    /* A numeric-but-negative index is passed through (provider bounds-checks). */
    g_destroy_calls = 0; g_destroy_last_index = -999;
    args[0] = vi(-1);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_destroy_calls == 1 && g_destroy_last_index == -1,
          "remove negative index passed through (PD-P12)");

    /* A non-numeric arg0 (PD-P12) skips the destroy. */
    g_destroy_calls = 0;
    args[0] = vs("x");
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_destroy_calls == 0,
          "remove non-numeric arg0 skips destroy (PD-P12)");

    /* Arity fault. */
    rc = PcodePrim_Call(p, NULL, args, 0, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "remove argc!=1 faults");

    PcodePrims_SetDestroyProvider(NULL, NULL);
}

int main(void)
{
    test_registry_basics();
    test_register_find_call();
    test_registration_errors();
    test_bind_identity();
    test_sysprint_emit();
    test_dprint_emit();
    test_math_prims();
    test_math_prims_extra();
    test_print_prims();
    test_key_value();
    test_key_value_for();
    test_remove();

    printf("prims_selftest: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
