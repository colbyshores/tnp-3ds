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

    CHECK(PcodePrims_Count() == 5, "Init registers exactly 5 built-ins");

    /* Pinned names present with pinned arities. */
    p = PcodePrims_FindByName("sysprint"); CHECK(p && p->arity == 1, "sysprint arity 1");
    p = PcodePrims_FindByName("dprint");   CHECK(p && p->arity == 2, "dprint arity 2");
    p = PcodePrims_FindByName("sin");      CHECK(p && p->arity == 1, "sin arity 1");
    p = PcodePrims_FindByName("cos");      CHECK(p && p->arity == 1, "cos arity 1");
    p = PcodePrims_FindByName("floor");    CHECK(p && p->arity == 1, "floor arity 1");

    /* Built-ins start unbound (identity -1), so identity lookup misses. */
    CHECK(PcodePrims_Find(0xffff) == NULL, "unbound built-in not found by identity");
    CHECK(PcodePrims_Find(-1) == NULL, "negative identity never matches");

    /* Names the engine never registers must be NULL (scripting.md §7). */
    CHECK(PcodePrims_FindByName("rand") == NULL, "rand is not registered");
    CHECK(PcodePrims_FindByName("setFaceFlags") == NULL, "setFaceFlags is not registered");
    CHECK(PcodePrims_FindByName("angleToActor") == NULL, "entity prim not registered");

    /* Case-sensitive binding (PD-P6): retail lazy binding is byte-wise. */
    CHECK(PcodePrims_FindByName("SysPrint") == NULL, "name lookup is case-sensitive");
    CHECK(PcodePrims_FindByName(NULL) == NULL, "NULL name -> NULL");

    /* Init is idempotent. */
    PcodePrims_Init();
    CHECK(PcodePrims_Count() == 5, "Init is idempotent");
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

int main(void)
{
    test_registry_basics();
    test_register_find_call();
    test_registration_errors();
    test_bind_identity();
    test_sysprint_emit();
    test_dprint_emit();
    test_math_prims();

    printf("prims_selftest: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
