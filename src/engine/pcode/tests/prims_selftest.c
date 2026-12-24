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
 *
 * Provenance: original.
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "prims.h"
#include "object.h"
#include "vm.h"

/* ------------------------------------------------------------------ */
/* PAL_Log stub — backs prims.c's default sink without the whole PAL.  */
/* ------------------------------------------------------------------ */

static char g_pal_capture[512];
static int  g_pal_calls;

/* prims.c resolves literal names through the object; this suite has none
 * (vm_selftest.c covers that path with a real one). */
const char *Object_String(const PcodeObject *o, int32_t index)
{
    (void)o; (void)index;
    return NULL;
}
int32_t Object_StringIdentity(const PcodeObject *o, const char *s)
{
    (void)o; (void)s;
    return -1;
}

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
/* PcodeVm_Push stub — prims.c's multi-value prims publish results via  */
/* PcodeVm_Push, which lives in vm.c. This harness links only prims.c,   */
/* so it supplies a faithful stand-in with the same bounds contract: a   */
/* push at a full stack faults (nonzero, no write); otherwise it appends */
/* to the value stack. The multi-prim tests drive the prims directly     */
/* against a real PcodeVm (vm.h) through this helper.                    */
/* ------------------------------------------------------------------ */

#define STUB_STACK_OVERFLOW 4   /* mirrors vm.c's PCVM_STACK_OVERFLOW value */

int PcodeVm_Push(PcodeVm *vm, PcodeValue value)
{
    if (vm == NULL) {
        return -1;
    }
    if (vm->sp >= PC_STACK_MAX) {
        vm->fault = STUB_STACK_OVERFLOW;
        return -1;
    }
    vm->stack[vm->sp].tag = value.tag;
    vm->stack[vm->sp].v = value.v;
    vm->sp++;
    return 0;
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

/* Little-endian dword accessors over a raw entity-pool buffer, so the setAnim /
   spawn provider tests can read back the entity fields the prim's provider wrote
   (+0x00/+0x04/+0x08 state, +0x68/6c/70 origin, +0xa4 yaw, +0x24 parent, +0x64
   clock) without depending on the entity lane's typed accessors. */
static void put_i32(unsigned char *p, size_t off, int32_t v)
{
    uint32_t u = (uint32_t)v;
    p[off + 0] = (unsigned char)(u & 0xffu);
    p[off + 1] = (unsigned char)((u >> 8) & 0xffu);
    p[off + 2] = (unsigned char)((u >> 16) & 0xffu);
    p[off + 3] = (unsigned char)((u >> 24) & 0xffu);
}
static int32_t get_i32(const unsigned char *p, size_t off)
{
    return (int32_t)(((uint32_t)p[off]) | ((uint32_t)p[off + 1] << 8) |
                     ((uint32_t)p[off + 2] << 16) | ((uint32_t)p[off + 3] << 24));
}
static void put_f32(unsigned char *p, size_t off, float f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    put_i32(p, off, (int32_t)u);
}
static float get_f32(const unsigned char *p, size_t off)
{
    uint32_t u = (uint32_t)get_i32(p, off);
    float    f;
    memcpy(&f, &u, sizeof f);
    return f;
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

    CHECK(PcodePrims_Count() == 58, "Init registers exactly 58 built-ins");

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
    p = PcodePrims_FindByName("setAnim");
    CHECK(p && p->arity == 2, "setAnim arity 2");
    p = PcodePrims_FindByName("spawn");
    CHECK(p && p->arity == 1, "spawn arity 1");
    p = PcodePrims_FindByName("frand");
    CHECK(p && p->arity == 1, "frand arity 1");
    p = PcodePrims_FindByName("linkSubactor");
    CHECK(p && p->arity == 2, "linkSubactor arity 2");
    p = PcodePrims_FindByName("offsetSubactor");
    CHECK(p && p->arity == 4, "offsetSubactor arity 4");
    p = PcodePrims_FindByName("playSound");
    CHECK(p && p->arity == 2, "playSound arity 2");
    p = PcodePrims_FindByName("forceSound");
    CHECK(p && p->arity == 2, "forceSound arity 2");
    p = PcodePrims_FindByName("stopSound");
    CHECK(p && p->arity == 2, "stopSound arity 2");
    /* Multi-value prims: registered with a multifn and no single-value fn. */
    p = PcodePrims_FindByName("keyNormalFor");
    CHECK(p && p->arity == 1 && p->multifn != NULL && p->fn == NULL,
          "keyNormalFor arity 1, multi");
    p = PcodePrims_FindByName("manyKeyValuesFor");
    CHECK(p && p->arity == 2 && p->multifn != NULL && p->fn == NULL,
          "manyKeyValuesFor arity 2, multi");

    /* Built-ins start unbound (identity -1), so identity lookup misses. */
    CHECK(PcodePrims_Find(0xffff) == NULL, "unbound built-in not found by identity");
    CHECK(PcodePrims_Find(-1) == NULL, "negative identity never matches");

    /* Names the engine never registers must be NULL (scripting.md §7). */
    CHECK(PcodePrims_FindByName("rand") == NULL, "rand is not registered");
    CHECK(PcodePrims_FindByName("setFaceFlags") == NULL, "setFaceFlags is not registered");
    CHECK(PcodePrims_FindByName("distToActor") == NULL, "distToActor not registered");
    /* The ten camera-path prims are now registered (camera-pcode-service.md F2). */
    p = PcodePrims_FindByName("copyFloatToInt");
    CHECK(p && p->arity == 1 && p->fn != NULL, "copyFloatToInt arity 1");
    p = PcodePrims_FindByName("copyIntToFloat");
    CHECK(p && p->arity == 1 && p->fn != NULL, "copyIntToFloat arity 1");
    p = PcodePrims_FindByName("cameraAngleAdjust");
    CHECK(p && p->arity == 1 && p->fn != NULL, "cameraAngleAdjust arity 1");
    p = PcodePrims_FindByName("cameraAngleAdjust2");
    CHECK(p && p->arity == 1 && p->fn != NULL, "cameraAngleAdjust2 arity 1");
    p = PcodePrims_FindByName("angleToActor");
    CHECK(p && p->arity == 2 && p->fn != NULL, "angleToActor arity 2");
    p = PcodePrims_FindByName("dotProduct");
    CHECK(p && p->arity == 6 && p->fn != NULL, "dotProduct arity 6");
    p = PcodePrims_FindByName("crossProduct");
    CHECK(p && p->arity == 6 && p->multifn != NULL && p->fn == NULL,
          "crossProduct arity 6, multi");
    p = PcodePrims_FindByName("findActor");
    CHECK(p && p->arity == 2 && p->multifn != NULL && p->fn == NULL,
          "findActor arity 2, multi");
    p = PcodePrims_FindByName("spawnXYZ");
    CHECK(p && p->arity == 4 && p->fn != NULL, "spawnXYZ arity 4");
    p = PcodePrims_FindByName("findNonThinkingVisible");
    CHECK(p && p->arity == 9 && p->fn != NULL, "findNonThinkingVisible arity 9");
    /* Service dispatch + lighting are now self-contained prims. */
    p = PcodePrims_FindByName("runService");
    CHECK(p && p->arity == 2 && p->fn != NULL, "runService registered (arity 2)");
    p = PcodePrims_FindByName("setIntensityColor");
    CHECK(p && p->arity == 5 && p->fn != NULL, "setIntensityColor registered (arity 5)");

    /* Case-sensitive binding (PD-P6): retail lazy binding is byte-wise. */
    CHECK(PcodePrims_FindByName("SysPrint") == NULL, "name lookup is case-sensitive");
    CHECK(PcodePrims_FindByName(NULL) == NULL, "NULL name -> NULL");

    /* Init is idempotent. */
    PcodePrims_Init();
    CHECK(PcodePrims_Count() == 58, "Init is idempotent");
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
    args[0] = vf(4835751.0f);               /* 1.15293 * 2^22, cut to 1.1484375 * 2^22 */
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && fabsf(ret.v.f - 2194.7428f) < 1e-3f, "sqrt goes by the first bits");
    args[0] = vf(1.0e-3f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && fabsf(ret.v.f - 0.0316141f) < 1e-6f, "and below 1");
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

    /* A float entity index is rounded to int (retail 0x43e510). */
    args[0] = vf(0.0f); args[1] = vs("hit"); args[2] = vf(9.0f);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.f == 42.5f, "keyValueFor float index");
    args[0] = vf(0.6f);                     /* slot 1 has no key values */
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.f == 9.0f, "keyValueFor float index rounds up");

    /* Beyond the int range retail uses the low dword of a 64-bit store: 2^32 and NaN are
     * slot 0, 2^32 + 512 is outside the pool, 2^31 is negative. */
    {
        static const struct { float index, want; } far[] = {
            { 4294967296.0f, 42.5f }, { -4294967296.0f, 42.5f }, { 1e20f, 42.5f },
            { 4294967808.0f, 9.0f }, { 2147483648.0f, 9.0f }
        };
        size_t k;

        for (k = 0; k < sizeof far / sizeof far[0]; k++) {
            args[0] = vf(far[k].index);
            rc = PcodePrim_Call(p, &vm, args, 3, &ret);
            CHECK(rc == PCODE_PRIM_OK && ret.v.f == far[k].want, "keyValueFor index beyond int32");
        }
        args[0] = vf(nanf(""));
        rc = PcodePrim_Call(p, &vm, args, 3, &ret);
        CHECK(rc == PCODE_PRIM_OK && ret.v.f == 42.5f, "keyValueFor NaN index is slot 0");
    }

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

    /* A negative index is NOT forwarded to the provider (audit F6: avoid OOB). */
    g_destroy_calls = 0; g_destroy_last_index = -999;
    args[0] = vi(-1);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_destroy_calls == 0,
          "remove negative index is skipped, not forwarded (audit F6)");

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

/* ------------------------------------------------------------------ */
/* keyString / keyStringFor (map-string-id seam)                       */
/* ------------------------------------------------------------------ */

/* Test string-id provider: hits for key "hit" (returns a fixed id) and "zero"
   (returns id 0 — retail's FUN_00459d70 miss is a PRESENT key with id 0, not a
   key miss). Records the kvIndex/key it was called with; misses otherwise. */
static int  g_sid_calls;
static int  g_sid_last_index;
static char g_sid_last_key[64];
static int  g_sid_id = 7;

static int test_sid_provider(void *user, int kvIndex, const char *key, int *outStringId)
{
    (void)user;
    g_sid_calls++;
    g_sid_last_index = kvIndex;
    strncpy(g_sid_last_key, key ? key : "", sizeof g_sid_last_key - 1);
    g_sid_last_key[sizeof g_sid_last_key - 1] = '\0';
    if (key != NULL && strcmp(key, "hit") == 0) {
        *outStringId = g_sid_id;
        return 1;
    }
    if (key != NULL && strcmp(key, "zero") == 0) {
        *outStringId = 0;
        return 1;
    }
    return 0;
}

static void test_key_string(void)
{
    PcodePrim    *p;
    PcodeValue    args[2];
    PcodeValue    ret;
    PcodeVm       vm;
    unsigned char entity[PC_ENTITY_SIZE_BYTES];
    int rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    p = PcodePrims_FindByName("keyString");
    CHECK(p != NULL, "keyString registered");
    if (p == NULL) return;

    memset(entity, 0, sizeof entity);
    memset(&vm, 0, sizeof vm);
    vm.selfEntity = entity;
    entity[0x134] = 5; entity[0x135] = 0; entity[0x136] = 0; entity[0x137] = 0;

    /* No provider: a present key still misses -> default returned (string-tagged). */
    PcodePrims_SetKvStringIdProvider(NULL, NULL);
    args[0] = vs("hit"); args[1] = vsidx(9);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_STRING_INDEX && ret.v.i == 9,
          "keyString no provider -> default index");

    /* Provider hit -> string id tagged string; provider saw self kvIndex + key. */
    g_sid_calls = 0; g_sid_id = 7;
    PcodePrims_SetKvStringIdProvider(test_sid_provider, NULL);
    args[0] = vs("hit"); args[1] = vsidx(9);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_STRING_INDEX && ret.v.i == 7,
          "keyString provider hit -> string id");
    CHECK(g_sid_calls == 1 && g_sid_last_index == 5 && strcmp(g_sid_last_key, "hit") == 0,
          "keyString passed self kvIndex + key to provider");

    /* Present key whose id is 0 (value text absent from the object table) -> id 0,
       NOT the default: retail's FUN_00459d70 miss is a valid id, not a key miss. */
    g_sid_id = 0;
    args[0] = vs("zero"); args[1] = vsidx(99);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_STRING_INDEX && ret.v.i == 0,
          "keyString present key id 0 -> id 0 (not default)");

    /* Provider miss -> default. A string default is preserved as PCV_STRING. */
    args[0] = vs("miss"); args[1] = vs("fallback");
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_STRING && ret.v.s != NULL &&
          strcmp(ret.v.s, "fallback") == 0, "keyString miss -> string default");

    /* Non-string default on a miss -> 0 tagged string (retail pushes 0 tag 3). */
    args[0] = vs("miss"); args[1] = vf(3.5f);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_STRING_INDEX && ret.v.i == 0,
          "keyString miss + non-string default -> 0 string");

    /* Non-string key (retail tag != 3) -> 0 float, provider not consulted. */
    g_sid_calls = 0;
    args[0] = vi(7); args[1] = vsidx(1);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && ret.v.f == 0.0f,
          "keyString non-string key -> 0 float");
    CHECK(g_sid_calls == 0, "keyString non-string key skips provider");

    /* An unresolved string index in arg0 is the non-string case -> 0 float. */
    args[0] = vsidx(4); args[1] = vsidx(1);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && ret.v.f == 0.0f,
          "keyString string-index key -> 0 float");

    /* Arity fault. */
    args[0] = vs("hit");
    rc = PcodePrim_Call(p, &vm, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "keyString argc!=2 faults");

    /* NULL self entity: no crash, default returned (kvIndex stays -1). */
    vm.selfEntity = NULL;
    args[0] = vs("hit"); args[1] = vsidx(8);
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.i == 8, "keyString NULL self -> default");

    PcodePrims_SetKvStringIdProvider(NULL, NULL);
}

static void test_key_string_for(void)
{
    PcodePrim           *p;
    PcodeValue           args[3];
    PcodeValue           ret;
    PcodeVm              vm;
    static unsigned char pool[2 * PC_ENTITY_SIZE_BYTES];
    int rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    p = PcodePrims_FindByName("keyStringFor");
    CHECK(p != NULL, "keyStringFor registered");
    if (p == NULL) return;

    memset(pool, 0, sizeof pool);
    memset(&vm, 0, sizeof vm);
    vm.entityPoolBase = pool;
    pool[0x134] = 5; pool[0x135] = 0; pool[0x136] = 0; pool[0x137] = 0;
    pool[PC_ENTITY_SIZE_BYTES + 0x134] = 0xff;
    pool[PC_ENTITY_SIZE_BYTES + 0x135] = 0xff;
    pool[PC_ENTITY_SIZE_BYTES + 0x136] = 0xff;
    pool[PC_ENTITY_SIZE_BYTES + 0x137] = 0xff;

    /* Provider hit: reads slot 0's kvIndex (5), resolves "hit" -> id 7. */
    g_sid_calls = 0; g_sid_id = 7;
    PcodePrims_SetKvStringIdProvider(test_sid_provider, NULL);
    args[0] = vi(0); args[1] = vs("hit"); args[2] = vsidx(9);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_STRING_INDEX && ret.v.i == 7,
          "keyStringFor provider hit -> string id");
    CHECK(g_sid_calls == 1 && g_sid_last_index == 5 && strcmp(g_sid_last_key, "hit") == 0,
          "keyStringFor passed target kvIndex + key to provider");

    /* A float entity index is rounded to int (retail 0x43e510). */
    args[0] = vf(0.0f); args[1] = vs("hit"); args[2] = vsidx(9);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.i == 7, "keyStringFor float index truncated");

    /* Provider miss -> default index. */
    args[0] = vi(0); args[1] = vs("miss"); args[2] = vsidx(-3);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_STRING_INDEX && ret.v.i == -3,
          "keyStringFor miss -> default index");

    /* Non-string key -> 0 float, provider not consulted. */
    g_sid_calls = 0;
    args[0] = vi(0); args[1] = vi(7); args[2] = vsidx(1);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && ret.v.f == 0.0f,
          "keyStringFor non-string key -> 0 float");
    CHECK(g_sid_calls == 0, "keyStringFor non-string key skips provider");

    /* Out-of-range index (PD-P11) -> default, provider not consulted. */
    g_sid_calls = 0;
    args[0] = vi(9999); args[1] = vs("hit"); args[2] = vsidx(7);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.i == 7 && g_sid_calls == 0,
          "keyStringFor out-of-range index -> default (no provider call)");

    /* Slot whose KV index is -1 (free slot) -> miss -> default. */
    args[0] = vi(1); args[1] = vs("hit"); args[2] = vsidx(4);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.i == 4, "keyStringFor kvIndex -1 -> default");

    /* No pool bound (PD-P11) -> default. */
    vm.entityPoolBase = NULL;
    args[0] = vi(0); args[1] = vs("hit"); args[2] = vsidx(6);
    rc = PcodePrim_Call(p, &vm, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.i == 6, "keyStringFor no pool -> default");
    vm.entityPoolBase = pool;

    /* Arity fault. */
    args[0] = vi(0); args[1] = vs("hit");
    rc = PcodePrim_Call(p, &vm, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "keyStringFor argc!=3 faults");

    PcodePrims_SetKvStringIdProvider(NULL, NULL);
}

/* ------------------------------------------------------------------ */
/* linkActor / unlinkActor (actor-grid seam)                           */
/* ------------------------------------------------------------------ */

static int g_grid_calls;
static int g_grid_last_index;
static int g_grid_last_link;
static int g_grid_links;                /* a digit for each call: 1 = out, 2 = in */

static int test_grid_provider(void *user, int entityIndex, int link)
{
    (void)user;
    g_grid_calls++;
    g_grid_links = g_grid_links * 10 + 1 + link;
    g_grid_last_index = entityIndex;
    g_grid_last_link  = link;
    return 0;
}

static void test_link_unlink_actor(void)
{
    PcodePrim  *plink, *punlink;
    PcodeValue  args[1];
    PcodeValue  ret;
    int rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    plink   = PcodePrims_FindByName("linkActor");
    punlink = PcodePrims_FindByName("unlinkActor");
    CHECK(plink != NULL, "linkActor registered");
    CHECK(punlink != NULL, "unlinkActor registered");
    if (plink == NULL || punlink == NULL) return;

    /* No provider: void no-op, no crash. */
    PcodePrims_SetActorGridProvider(NULL, NULL);
    args[0] = vi(3);
    rc = PcodePrim_Call(plink, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "linkActor no provider -> void ok");
    rc = PcodePrim_Call(punlink, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "unlinkActor no provider -> void ok");

    /* Provider installed: int index + link flag. */
    g_grid_calls = 0; g_grid_last_index = -999; g_grid_last_link = -999;
    PcodePrims_SetActorGridProvider(test_grid_provider, NULL);
    args[0] = vi(3);
    rc = PcodePrim_Call(plink, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "linkActor returns void");
    CHECK(g_grid_calls == 1 && g_grid_last_index == 3 && g_grid_last_link == 1,
          "linkActor passed index + link=1");
    g_grid_calls = 0; g_grid_last_link = -999;
    rc = PcodePrim_Call(punlink, NULL, args, 1, &ret);
    CHECK(g_grid_calls == 1 && g_grid_last_index == 3 && g_grid_last_link == 0,
          "unlinkActor passed index + link=0");

    /* A float index is truncated to int. */
    g_grid_calls = 0; g_grid_last_index = -999;
    args[0] = vf(5.0f);
    rc = PcodePrim_Call(plink, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_grid_calls == 1 && g_grid_last_index == 5,
          "linkActor float index truncated and passed");

    /* A negative index is NOT forwarded to the provider (audit F6). */
    g_grid_calls = 0; g_grid_last_index = -999;
    args[0] = vi(-1);
    rc = PcodePrim_Call(plink, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_grid_calls == 0,
          "linkActor negative index is skipped, not forwarded (audit F6)");

    /* A non-numeric arg0 (PD-P16) skips the grid call. */
    g_grid_calls = 0;
    args[0] = vs("x");
    rc = PcodePrim_Call(plink, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_grid_calls == 0,
          "linkActor non-numeric arg0 skips grid (PD-P16)");

    /* Arity faults. */
    rc = PcodePrim_Call(plink, NULL, args, 0, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "linkActor argc!=1 faults");
    rc = PcodePrim_Call(punlink, NULL, args, 0, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "unlinkActor argc!=1 faults");

    PcodePrims_SetActorGridProvider(NULL, NULL);
}

/* ------------------------------------------------------------------ */
/* setAnim (SEQ animation-state seam)                                  */
/* ------------------------------------------------------------------ */

/* Fake SEQ_SetNextState (0x4759a0): on the entity at entityIndex in g_setanim_pool,
   when state != current(+0x04) it sets previous(+0x00)=current, current(+0x04)=state
   and start frame(+0x08)=state*10 (a stand-in for animHdr[state].startFrame). The
   deadline (+0x0c) needs the SEQ frame table + level clock + jitter and lives in the
   engine provider, so the fake leaves it. Records the (entityIndex, state) it saw. */
static int           g_setanim_calls;
static int           g_setanim_last_entity;
static int           g_setanim_last_state;
static unsigned char *g_setanim_pool;

static int test_setanim_provider(void *user, int entityIndex, int state)
{
    unsigned char *e;
    int cur;
    (void)user;
    g_setanim_calls++;
    g_setanim_last_entity = entityIndex;
    g_setanim_last_state  = state;
    if (g_setanim_pool == NULL || entityIndex < 0) {
        return 0;
    }
    e = g_setanim_pool + (size_t)entityIndex * PC_ENTITY_SIZE_BYTES;
    cur = get_i32(e, 0x04);
    if (state != cur) {
        put_i32(e, 0x00, cur);
        put_i32(e, 0x04, state);
        put_i32(e, 0x08, state * 10);
    }
    return 0;
}

static void test_set_anim(void)
{
    PcodePrim  *p;
    PcodeValue  args[2];
    PcodeValue  ret;
    int rc;
    static unsigned char pool[2 * PC_ENTITY_SIZE_BYTES];

    PcodePrims_Reset();
    PcodePrims_Init();
    p = PcodePrims_FindByName("setAnim");
    CHECK(p != NULL && p->arity == 2, "setAnim registered arity 2");
    if (p == NULL) return;

    memset(pool, 0, sizeof pool);
    put_i32(pool, 0x04, 7);            /* slot 0 current state = 7 */
    g_setanim_pool = pool;

    /* No provider: void no-op, fields untouched (safe to register early). */
    PcodePrims_SetSetAnimProvider(NULL, NULL);
    args[0] = vi(0); args[1] = vi(9);
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "setAnim no provider -> void ok");
    CHECK(get_i32(pool, 0x04) == 7, "setAnim no provider leaves state");

    /* Provider: state 7 -> 9 sets previous=7, current=9, start frame. */
    g_setanim_calls = 0; g_setanim_last_entity = -999; g_setanim_last_state = -999;
    PcodePrims_SetSetAnimProvider(test_setanim_provider, NULL);
    args[0] = vi(0); args[1] = vi(9);
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "setAnim returns void");
    CHECK(g_setanim_calls == 1 && g_setanim_last_entity == 0 && g_setanim_last_state == 9,
          "setAnim passed entity + state to provider");
    CHECK(get_i32(pool, 0x04) == 9, "setAnim set current state (+0x04)");
    CHECK(get_i32(pool, 0x00) == 7, "setAnim set previous state (+0x00)");
    CHECK(get_i32(pool, 0x08) == 90, "setAnim set start frame (+0x08)");

    /* state == current: provider still called, SEQ guard leaves fields unchanged. */
    g_setanim_calls = 0;
    args[0] = vi(0); args[1] = vi(9);   /* current is now 9 */
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_setanim_calls == 1, "setAnim calls provider when state equal");
    CHECK(get_i32(pool, 0x04) == 9 && get_i32(pool, 0x00) == 7,
          "setAnim state==current: SEQ guard leaves fields");

    /* Float args truncated to int on BOTH args (retail CRT_FloatToInteger). */
    g_setanim_calls = 0; g_setanim_last_entity = -999; g_setanim_last_state = -999;
    args[0] = vf(1.0f); args[1] = vf(5.0f);
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(g_setanim_calls == 1 && g_setanim_last_entity == 1 && g_setanim_last_state == 5,
          "setAnim float args truncated to int");

    /* A non-numeric arg (PD-P17) skips the provider. */
    g_setanim_calls = 0;
    args[0] = vs("x"); args[1] = vi(3);
    rc = PcodePrim_Call(p, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID && g_setanim_calls == 0,
          "setAnim non-numeric arg skips provider (PD-P17)");

    /* Arity fault. */
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "setAnim argc!=2 faults");

    PcodePrims_SetSetAnimProvider(NULL, NULL);
    g_setanim_pool = NULL;
}

/* ------------------------------------------------------------------ */
/* spawn (Entity_Spawn seam + level clock)                             */
/* ------------------------------------------------------------------ */

/* Fake Actor_Create + the spawn stamps: read the spawner's origin (+0x68/6c/70) and
   yaw (+0xa4), "create" a new entity at slot 1 with that origin/yaw, stamp
   +0x24 = spawnerIndex and +0x64 = levelClock, and return g_spawn_return (a fixed
   index, or negative to simulate a full pool / creation failure). */
static int           g_spawn_calls;
static int           g_spawn_last_spawner;
static float         g_spawn_last_clock;
static int           g_spawn_return = 1;
static unsigned char *g_spawn_pool;

static int test_spawn_provider(void *user, int spawnerIndex, float levelClock)
{
    unsigned char *sp, *nw;
    (void)user;
    g_spawn_calls++;
    g_spawn_last_spawner = spawnerIndex;
    g_spawn_last_clock   = levelClock;
    if (g_spawn_return < 0) {
        return g_spawn_return;          /* simulate Actor_Create failure */
    }
    if (g_spawn_pool == NULL || spawnerIndex < 0) {
        return -1;
    }
    sp = g_spawn_pool + (size_t)spawnerIndex * PC_ENTITY_SIZE_BYTES;
    nw = g_spawn_pool + 1 * PC_ENTITY_SIZE_BYTES;   /* new entity at slot 1 */
    put_f32(nw, 0x68, get_f32(sp, 0x68));
    put_f32(nw, 0x6c, get_f32(sp, 0x6c));
    put_f32(nw, 0x70, get_f32(sp, 0x70));
    put_f32(nw, 0xa4, get_f32(sp, 0xa4));
    put_i32(nw, 0x24, spawnerIndex);
    put_f32(nw, 0x64, levelClock);
    return g_spawn_return;
}

static float g_clock_value = 12.5f;
static float test_clock_provider(void *user) { (void)user; return g_clock_value; }

static void test_spawn(void)
{
    PcodePrim  *p;
    PcodeValue  args[1];
    PcodeValue  ret;
    int rc;
    static unsigned char pool[2 * PC_ENTITY_SIZE_BYTES];
    unsigned char *nw = pool + PC_ENTITY_SIZE_BYTES;

    PcodePrims_Reset();
    PcodePrims_Init();
    p = PcodePrims_FindByName("spawn");
    CHECK(p != NULL && p->arity == 1, "spawn registered arity 1");
    if (p == NULL) return;

    memset(pool, 0, sizeof pool);
    put_f32(pool, 0x68, 10.0f); put_f32(pool, 0x6c, 20.0f);
    put_f32(pool, 0x70, 30.0f); put_f32(pool, 0xa4, 1.5f);
    g_spawn_pool = pool;

    /* No provider: pushes -1 (the "could not create" value), no crash. */
    PcodePrims_SetSpawnProvider(NULL, NULL);
    args[0] = vi(0);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_INT && ret.v.i == -1,
          "spawn no provider -> pushes -1");

    /* Provider + clock: creates at slot 1, pushes its index. */
    g_spawn_calls = 0; g_spawn_return = 1; g_clock_value = 12.5f;
    PcodePrims_SetSpawnProvider(test_spawn_provider, NULL);
    PcodePrims_SetLevelClockProvider(test_clock_provider, NULL);
    args[0] = vi(0);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_INT && ret.v.i == 1,
          "spawn pushes new index");
    CHECK(g_spawn_calls == 1 && g_spawn_last_spawner == 0 && float_eq(g_spawn_last_clock, 12.5f),
          "spawn passed spawner index + level clock");
    CHECK(float_eq(get_f32(nw, 0x68), 10.0f) && float_eq(get_f32(nw, 0x6c), 20.0f) &&
          float_eq(get_f32(nw, 0x70), 30.0f), "spawn new entity origin = spawner origin");
    CHECK(float_eq(get_f32(nw, 0xa4), 1.5f), "spawn new entity yaw = spawner yaw");
    CHECK(get_i32(nw, 0x24) == 0, "spawn stamped +0x24 = spawner index");
    CHECK(float_eq(get_f32(nw, 0x64), 12.5f), "spawn stamped +0x64 = level clock");

    /* Provider returns negative (pool full) -> pushes -1. */
    g_spawn_return = -2;
    args[0] = vi(0);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_INT && ret.v.i == -1,
          "spawn provider failure -> pushes -1");
    g_spawn_return = 1;

    /* Float arg truncated to int. */
    g_spawn_calls = 0; g_spawn_last_spawner = -999;
    args[0] = vf(0.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(g_spawn_calls == 1 && g_spawn_last_spawner == 0, "spawn float arg truncated to int");

    /* A non-numeric arg (PD-P12) -> -1, provider skipped. */
    g_spawn_calls = 0;
    args[0] = vs("x");
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.i == -1 && g_spawn_calls == 0,
          "spawn non-numeric arg -> -1, provider skipped");

    /* No clock provider -> clock passed to the provider is 0.0 (PD-P18). */
    g_spawn_calls = 0; g_spawn_last_clock = -999.0f;
    PcodePrims_SetLevelClockProvider(NULL, NULL);
    args[0] = vi(0);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(g_spawn_calls == 1 && float_eq(g_spawn_last_clock, 0.0f),
          "spawn no clock provider -> 0.0 clock");

    /* Arity fault. */
    rc = PcodePrim_Call(p, NULL, args, 0, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "spawn argc!=1 faults");

    PcodePrims_SetSpawnProvider(NULL, NULL);
    PcodePrims_SetLevelClockProvider(NULL, NULL);
    g_spawn_pool = NULL;
}

/* ------------------------------------------------------------------ */
/* Multi-value prims (keyNormalFor / manyKeyValuesFor)                 */
/*                                                                     */
/* Driven directly through PcodePrim_MultiCall against a real PcodeVm   */
/* using the PcodeVm_Push stub above. The stack layout encodes the      */
/* PINNED push order from the decomp (keyNormalFor reverses the three   */
/* parsed floats; manyKeyValuesFor pushes N floats then an int count).  */
/* ------------------------------------------------------------------ */

static int   g_norm_present;
static float g_norm_vals[3];

static int test_norm_provider(void *user, int kvIndex, const char *key, float out[3])
{
    (void)user;
    if (kvIndex == 5 && key != NULL && strcmp(key, "normal") == 0 && g_norm_present) {
        out[0] = g_norm_vals[0];
        out[1] = g_norm_vals[1];
        out[2] = g_norm_vals[2];
        return 1;
    }
    return 0;
}

static int   g_find_count;
static float g_find_vals[8];

static int test_find_provider(void *user, int kvIndex, const char *key,
                              float *out, int maxOut, int *outCount)
{
    int n, i;

    (void)user;
    *outCount = 0;
    if (kvIndex != 5 || key == NULL || strcmp(key, "match") != 0) {
        return 0;
    }
    n = g_find_count;
    if (n > maxOut) {
        n = maxOut;
    }
    for (i = 0; i < n; i++) {
        out[i] = g_find_vals[i];
    }
    *outCount = n;
    return 0;
}

static void test_key_normal_for(void)
{
    PcodeVm    vm;
    PcodeValue args[1];
    PcodePrim *p;
    uint8_t    pool[2 * PC_ENTITY_SIZE_BYTES];
    int        rc;

    PcodePrims_Init();
    p = PcodePrims_FindByName("keyNormalFor");
    if (p == NULL) {
        CHECK(0, "keyNormalFor registered");
        return;
    }

    memset(pool, 0, sizeof pool);
    memset(&vm, 0, sizeof vm);
    vm.entityPoolBase = pool;
    pool[0x134] = 5;                 /* entity 0 world-actor KV index = 5 */

    /* Present: provider returns 10,20,30 (string order) -> pushed reversed. */
    g_norm_present = 1;
    g_norm_vals[0] = 10.0f; g_norm_vals[1] = 20.0f; g_norm_vals[2] = 30.0f;
    PcodePrims_SetKvNormalProvider(test_norm_provider, NULL);
    vm.sp = 0; vm.fault = 0;
    args[0] = vi(0);
    rc = PcodePrim_MultiCall(p, &vm, args, 1);
    CHECK(rc == PCODE_PRIM_OK, "keyNormalFor present -> ok");
    CHECK(vm.sp == 3, "keyNormalFor present pushes 3 floats");
    CHECK(vm.stack[0].tag == PCV_FLOAT && vm.stack[0].v.f == 30.0f, "knf stack[0]=30 (3rd)");
    CHECK(vm.stack[1].v.f == 20.0f, "knf stack[1]=20 (2nd)");
    CHECK(vm.stack[2].v.f == 10.0f, "knf stack[2]=10 (1st, top)");

    /* Absent (provider returns 0) -> 0,0,1. */
    g_norm_present = 0;
    vm.sp = 0; vm.fault = 0;
    args[0] = vi(0);
    rc = PcodePrim_MultiCall(p, &vm, args, 1);
    CHECK(rc == PCODE_PRIM_OK, "keyNormalFor absent -> ok");
    CHECK(vm.sp == 3 && vm.stack[0].v.f == 0.0f && vm.stack[1].v.f == 0.0f &&
          vm.stack[2].v.f == 1.0f, "keyNormalFor absent -> 0,0,1");

    /* No provider -> absent (0,0,1). */
    PcodePrims_SetKvNormalProvider(NULL, NULL);
    vm.sp = 0; vm.fault = 0;
    args[0] = vi(0);
    rc = PcodePrim_MultiCall(p, &vm, args, 1);
    CHECK(vm.sp == 3 && vm.stack[2].v.f == 1.0f, "keyNormalFor no provider -> 0,0,1");

    /* Unresolvable entity (no pool) -> absent (PD-P13). */
    PcodePrims_SetKvNormalProvider(test_norm_provider, NULL);
    vm.entityPoolBase = NULL;
    vm.sp = 0; vm.fault = 0;
    args[0] = vi(0);
    rc = PcodePrim_MultiCall(p, &vm, args, 1);
    CHECK(vm.sp == 3 && vm.stack[2].v.f == 1.0f, "keyNormalFor no pool -> 0,0,1");
    vm.entityPoolBase = pool;

    /* Bounds guarantee: a multi-push that runs off the end faults and stops at the
     * stack bound rather than writing past it. sp starts one slot from full, so the
     * first push fills the stack and the second faults. */
    g_norm_present = 1;
    vm.sp = PC_STACK_MAX - 1; vm.fault = 0;
    args[0] = vi(0);
    rc = PcodePrim_MultiCall(p, &vm, args, 1);
    CHECK(rc != PCODE_PRIM_OK, "keyNormalFor stack overflow faults");
    CHECK(vm.sp == PC_STACK_MAX, "overflow stops at the stack bound");
    CHECK(vm.fault != 0, "overflow sets the VM fault");

    /* Wrong arity faults. */
    vm.sp = 0; vm.fault = 0;
    rc = PcodePrim_MultiCall(p, &vm, args, 2);
    CHECK(rc != PCODE_PRIM_OK, "keyNormalFor wrong argc faults");

    PcodePrims_SetKvNormalProvider(NULL, NULL);
}

static void test_many_key_values_for(void)
{
    PcodeVm    vm;
    PcodeValue args[2];
    PcodePrim *p;
    uint8_t    pool[2 * PC_ENTITY_SIZE_BYTES];
    int        rc;

    PcodePrims_Init();
    p = PcodePrims_FindByName("manyKeyValuesFor");
    if (p == NULL) {
        CHECK(0, "manyKeyValuesFor registered");
        return;
    }

    memset(pool, 0, sizeof pool);
    memset(&vm, 0, sizeof vm);
    vm.entityPoolBase = pool;
    pool[0x134] = 5;

    /* 3 matches -> 3 floats then the count int 3. */
    g_find_count = 3;
    g_find_vals[0] = 1.5f; g_find_vals[1] = 2.5f; g_find_vals[2] = 3.5f;
    PcodePrims_SetKvFindProvider(test_find_provider, NULL);
    vm.sp = 0; vm.fault = 0;
    args[0] = vi(0); args[1] = vs("match");
    rc = PcodePrim_MultiCall(p, &vm, args, 2);
    CHECK(rc == PCODE_PRIM_OK, "manyKeyValuesFor 3 matches -> ok");
    CHECK(vm.sp == 4, "manyKeyValuesFor 3 matches -> 4 slots");
    CHECK(vm.stack[0].tag == PCV_FLOAT && vm.stack[0].v.f == 1.5f, "mkvf val0=1.5");
    CHECK(vm.stack[1].v.f == 2.5f, "mkvf val1=2.5");
    CHECK(vm.stack[2].v.f == 3.5f, "mkvf val2=3.5");
    CHECK(vm.stack[3].tag == PCV_INT && vm.stack[3].v.i == 3, "mkvf count int 3");

    /* Zero matches -> count 0 only. */
    g_find_count = 0;
    vm.sp = 0; vm.fault = 0;
    args[0] = vi(0); args[1] = vs("match");
    rc = PcodePrim_MultiCall(p, &vm, args, 2);
    CHECK(vm.sp == 1 && vm.stack[0].tag == PCV_INT && vm.stack[0].v.i == 0,
          "manyKeyValuesFor 0 matches -> count 0");

    /* Non-string key -> single 0.0 float (no count). */
    vm.sp = 0; vm.fault = 0;
    args[0] = vi(0); args[1] = vi(7);
    rc = PcodePrim_MultiCall(p, &vm, args, 2);
    CHECK(vm.sp == 1 && vm.stack[0].tag == PCV_FLOAT && vm.stack[0].v.f == 0.0f,
          "manyKeyValuesFor non-string key -> 0.0");

    /* No provider -> count 0. */
    PcodePrims_SetKvFindProvider(NULL, NULL);
    vm.sp = 0; vm.fault = 0;
    args[0] = vi(0); args[1] = vs("match");
    rc = PcodePrim_MultiCall(p, &vm, args, 2);
    CHECK(vm.sp == 1 && vm.stack[0].v.i == 0, "manyKeyValuesFor no provider -> count 0");

    /* Wrong arity faults. */
    vm.sp = 0; vm.fault = 0;
    rc = PcodePrim_MultiCall(p, &vm, args, 1);
    CHECK(rc != PCODE_PRIM_OK, "manyKeyValuesFor wrong argc faults");

    PcodePrims_SetKvFindProvider(NULL, NULL);
}

/* ------------------------------------------------------------------ */
/* frand (RNG seam)                                                    */
/* ------------------------------------------------------------------ */

static uint32_t g_rand_value;
static int      g_rand_calls;
static uint32_t test_rand_provider(void *user)
{
    (void)user;
    g_rand_calls++;
    return g_rand_value;
}

static void test_frand(void)
{
    PcodePrim  *p;
    PcodeValue  args[1];
    PcodeValue  ret;
    int         rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    p = PcodePrims_FindByName("frand");
    if (p == NULL) { CHECK(0, "frand registered"); return; }

    /* No provider: draw is 0 -> pushes 0.0f (float), no crash. */
    PcodePrims_SetRandProvider(NULL, NULL);
    args[0] = vf(10.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && ret.v.f == 0.0f,
          "frand no provider -> 0.0 float");

    /* Provider: rng 16384 = 32768/2 -> (16384/32768)*scale = 0.5*scale. */
    g_rand_calls = 0; g_rand_value = 16384u;
    PcodePrims_SetRandProvider(test_rand_provider, NULL);
    args[0] = vf(2.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_FLOAT && float_eq(ret.v.f, 1.0f),
          "frand(2.0) rng=16384 -> 1.0");
    CHECK(g_rand_calls == 1, "frand draws once per call");

    /* int scale widened to float: rng 16384, scale 4 -> 0.5*4 = 2.0. */
    g_rand_value = 16384u;
    args[0] = vi(4);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, 2.0f), "frand(4) int scale -> 2.0");

    /* rng 0 -> 0.0 regardless of scale. */
    g_rand_value = 0u;
    args[0] = vf(100.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.v.f == 0.0f, "frand rng=0 -> 0.0");

    /* rng drawn as SIGNED int: 0xFFFFFFFF -> (int)-1 -> -1/32768*scale. */
    g_rand_value = 0xFFFFFFFFu;
    args[0] = vf(32768.0f);
    rc = PcodePrim_Call(p, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_OK && float_eq(ret.v.f, -1.0f),
          "frand rng=0xFFFFFFFF -> -1.0 (signed cast)");

    /* Wrong arity faults. */
    rc = PcodePrim_Call(p, NULL, args, 0, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "frand argc!=1 faults");

    PcodePrims_SetRandProvider(NULL, NULL);
}

/* ------------------------------------------------------------------ */
/* linkSubactor / offsetSubactor (subactor seam)                       */
/* ------------------------------------------------------------------ */

static int    g_sub_calls;
static int    g_sub_actor, g_sub_sub;
static float  g_sub_dx, g_sub_dy, g_sub_dz;
static int test_subactor_provider(void *user, int actorIndex, int subactorIndex,
                                  float dx, float dy, float dz)
{
    (void)user;
    g_sub_calls++;
    g_sub_actor = actorIndex;
    g_sub_sub   = subactorIndex;
    g_sub_dx = dx; g_sub_dy = dy; g_sub_dz = dz;
    return 0;
}

static void test_subactors(void)
{
    PcodePrim  *plink, *poff;
    PcodeValue  args[4];
    PcodeValue  ret;
    int         rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    plink = PcodePrims_FindByName("linkSubactor");
    poff  = PcodePrims_FindByName("offsetSubactor");
    if (plink == NULL || poff == NULL) { CHECK(0, "subactor prims registered"); return; }

    /* No provider: void no-op, no crash. */
    PcodePrims_SetSubactorProvider(NULL, NULL);
    args[0] = vi(3); args[1] = vi(5);
    rc = PcodePrim_Call(plink, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "linkSubactor no provider -> void ok");
    args[0] = vi(3); args[1] = vf(1.0f); args[2] = vf(2.0f); args[3] = vf(3.0f);
    rc = PcodePrim_Call(poff, NULL, args, 4, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "offsetSubactor no provider -> void ok");

    /* linkSubactor provider: actor + subactor indices, zero offsets. */
    g_sub_calls = 0; g_sub_actor = -999; g_sub_sub = -999;
    g_sub_dx = g_sub_dy = g_sub_dz = -1.0f;
    PcodePrims_SetSubactorProvider(test_subactor_provider, NULL);
    args[0] = vi(3); args[1] = vi(5);
    rc = PcodePrim_Call(plink, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "linkSubactor returns void");
    CHECK(g_sub_calls == 1 && g_sub_actor == 3 && g_sub_sub == 5,
          "linkSubactor passes actor/sub indices");
    CHECK(g_sub_dx == 0.0f && g_sub_dy == 0.0f && g_sub_dz == 0.0f,
          "linkSubactor passes zero offsets");

    /* float actor index rounds (retail FUN_0043e510). */
    g_sub_calls = 0;
    args[0] = vf(7.9f); args[1] = vi(1);
    rc = PcodePrim_Call(plink, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_sub_actor == 8, "linkSubactor rounds float index");

    /* offsetSubactor provider: actor + three offset floats, subactor 0. */
    g_sub_calls = 0; g_sub_actor = -999; g_sub_sub = -999;
    args[0] = vi(2); args[1] = vf(1.5f); args[2] = vf(-2.0f); args[3] = vf(4.0f);
    rc = PcodePrim_Call(poff, NULL, args, 4, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "offsetSubactor returns void");
    CHECK(g_sub_calls == 1 && g_sub_actor == 2 && g_sub_sub == 0,
          "offsetSubactor passes actor, subactor 0");
    CHECK(float_eq(g_sub_dx, 1.5f) && float_eq(g_sub_dy, -2.0f) && float_eq(g_sub_dz, 4.0f),
          "offsetSubactor passes dx/dy/dz");

    /* Non-numeric actor index skips the provider (PD-P20). */
    g_sub_calls = 0;
    args[0] = vs("nope"); args[1] = vi(1);
    rc = PcodePrim_Call(plink, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID && g_sub_calls == 0,
          "linkSubactor non-numeric actor -> void no-op");

    /* Wrong arity faults. */
    rc = PcodePrim_Call(plink, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "linkSubactor argc!=2 faults");
    rc = PcodePrim_Call(poff, NULL, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "offsetSubactor argc!=4 faults");

    PcodePrims_SetSubactorProvider(NULL, NULL);
}

/* ------------------------------------------------------------------ */
/* playSound / forceSound / stopSound (audio mixer seam)               */
/* ------------------------------------------------------------------ */

/* Fake sound provider: records the (entityIndex, soundIndex, mode) it was called
   with so the test can assert the prim resolved the args and named the right prim.
   The provider stands in for the engine's Audio_Play / Audio_Stop routing (which
   reads the emitter's origin from the pool and maps the sound id to a loaded
   sound); the prim only resolves args + names the operation. */
static int g_sound_calls;
static int g_sound_entity;
static int g_sound_index;
static int g_sound_mode;

static int test_sound_provider(void *user, int entityIndex, int soundIndex, int mode)
{
    (void)user;
    g_sound_calls++;
    g_sound_entity = entityIndex;
    g_sound_index  = soundIndex;
    g_sound_mode   = mode;
    return 0;
}

static void test_sound(void)
{
    PcodePrim  *play, *force, *stop;
    PcodeValue  args[2];
    PcodeValue  ret;
    int         rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    play  = PcodePrims_FindByName("playSound");
    force = PcodePrims_FindByName("forceSound");
    stop  = PcodePrims_FindByName("stopSound");
    CHECK(play && play->arity == 2, "playSound registered arity 2");
    CHECK(force && force->arity == 2, "forceSound registered arity 2");
    CHECK(stop && stop->arity == 2, "stopSound registered arity 2");
    if (play == NULL || force == NULL || stop == NULL) return;

    /* No provider: void no-op, no crash (safe to register before audio is wired). */
    PcodePrims_SetSoundProvider(NULL, NULL);
    args[0] = vi(3); args[1] = vi(7);
    rc = PcodePrim_Call(play, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "playSound no provider -> void ok");
    rc = PcodePrim_Call(force, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "forceSound no provider -> void ok");
    rc = PcodePrim_Call(stop, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "stopSound no provider -> void ok");

    /* Provider installed: each prim passes (entity, sound) + its own mode. */
    g_sound_calls = 0; g_sound_entity = -999; g_sound_index = -999; g_sound_mode = -999;
    PcodePrims_SetSoundProvider(test_sound_provider, NULL);
    args[0] = vi(3); args[1] = vi(7);
    rc = PcodePrim_Call(play, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID, "playSound returns void");
    CHECK(g_sound_calls == 1 && g_sound_entity == 3 && g_sound_index == 7 &&
          g_sound_mode == PCODE_PRIM_SOUND_PLAY,
          "playSound passed entity + sound + PLAY mode");

    g_sound_calls = 0; g_sound_mode = -999;
    rc = PcodePrim_Call(force, NULL, args, 2, &ret);
    CHECK(g_sound_calls == 1 && g_sound_entity == 3 && g_sound_index == 7 &&
          g_sound_mode == PCODE_PRIM_SOUND_FORCE,
          "forceSound passed entity + sound + FORCE mode");

    g_sound_calls = 0; g_sound_mode = -999;
    rc = PcodePrim_Call(stop, NULL, args, 2, &ret);
    CHECK(g_sound_calls == 1 && g_sound_entity == 3 && g_sound_index == 7 &&
          g_sound_mode == PCODE_PRIM_SOUND_STOP,
          "stopSound passed entity + sound + STOP mode");

    /* Float args truncated to int on BOTH args (retail CRT_FloatToInteger). */
    g_sound_calls = 0; g_sound_entity = -999; g_sound_index = -999;
    args[0] = vf(4.0f); args[1] = vf(9.0f);
    rc = PcodePrim_Call(play, NULL, args, 2, &ret);
    CHECK(g_sound_calls == 1 && g_sound_entity == 4 && g_sound_index == 9,
          "playSound float args truncated to int");

    /* A negative ENTITY index is NOT forwarded (audit F6, as remove/linkActor). */
    g_sound_calls = 0;
    args[0] = vi(-1); args[1] = vi(5);
    rc = PcodePrim_Call(play, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID && g_sound_calls == 0,
          "playSound negative entity index skipped (audit F6)");

    /* A negative SOUND index IS forwarded (forceSound negates it; not a pool slot). */
    g_sound_calls = 0; g_sound_index = -999;
    args[0] = vi(2); args[1] = vi(-6);
    rc = PcodePrim_Call(force, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && g_sound_calls == 1 && g_sound_entity == 2 &&
          g_sound_index == -6,
          "playSound/forceSound forward a negative sound index");

    /* A non-numeric arg (PD-P21) skips the provider. */
    g_sound_calls = 0;
    args[0] = vs("x"); args[1] = vi(3);
    rc = PcodePrim_Call(play, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID && g_sound_calls == 0,
          "playSound non-numeric arg0 skips provider (PD-P21)");
    g_sound_calls = 0;
    args[0] = vi(2); args[1] = vs("y");
    rc = PcodePrim_Call(stop, NULL, args, 2, &ret);
    CHECK(rc == PCODE_PRIM_OK && ret.tag == PCV_VOID && g_sound_calls == 0,
          "stopSound non-numeric arg1 skips provider (PD-P21)");

    /* Arity faults. */
    rc = PcodePrim_Call(play, NULL, args, 1, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "playSound argc!=2 faults");
    rc = PcodePrim_Call(force, NULL, args, 3, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "forceSound argc!=2 faults");
    rc = PcodePrim_Call(stop, NULL, args, 0, &ret);
    CHECK(rc == PCODE_PRIM_ERR_ARG, "stopSound argc!=2 faults");

    PcodePrims_SetSoundProvider(NULL, NULL);
}

static int test_handicap_provider(void *user, int playerIndex)
{
    (void)user;
    return playerIndex == 0 ? 25 : 0;
}

static int test_player_index(void *user, int entityIndex)
{
    (void)user;
    return entityIndex == 0 ? 0 : -1;
}

static void test_service_and_intensity(void)
{
    PcodePrim  *p;
    PcodeValue  args[5];
    PcodeValue  ret;
    PcodeVm     vm;
    unsigned char entity[PC_ENTITY_SIZE_BYTES];
    uint32_t    packed;
    uint32_t    flags;

    PcodePrims_Reset();
    PcodePrims_Init();

    memset(entity, 0, sizeof entity);
    memset(&vm, 0, sizeof vm);
    vm.entityPoolBase = entity;
    vm.selfPoolCount = 1;
    vm.selfEntity = entity;

    p = PcodePrims_FindByName("setIntensityColor");
    CHECK(p != NULL, "setIntensityColor found");
    if (p == NULL) return;
    args[0] = vi(0); args[1] = vi(1); args[2] = vi(2); args[3] = vi(3); args[4] = vi(4);
    CHECK(PcodePrim_Call(p, &vm, args, 5, &ret) == PCODE_PRIM_OK, "setIntensityColor call");
    memcpy(&packed, entity + 0x150, sizeof packed);
    memcpy(&flags, entity + 0x11c, sizeof flags);
    CHECK(packed == 0x02030401u, "intensity packs b1 | b4<<8 | b3<<16 | b2<<24");
    CHECK((flags & 0x00120000u) == 0x00120000u, "intensity sets +0x11c bits 0x120000");

    memcpy(&packed, entity + 0x150, sizeof packed);
    args[0] = vi(5);   /* out of range */
    CHECK(PcodePrim_Call(p, &vm, args, 5, &ret) == PCODE_PRIM_OK, "out-of-range call is a no-op");
    {
        uint32_t after;
        memcpy(&after, entity + 0x150, sizeof after);
        CHECK(after == packed, "out-of-range entity leaves the field unchanged");
    }

    /* runService with no bound object is a silent no-op (retail uVar6 < 0 path). */
    p = PcodePrims_FindByName("runService");
    CHECK(p != NULL, "runService found");
    if (p != NULL) {
        args[0] = vi(0); args[1] = vs("player_spawn");
        CHECK(PcodePrim_Call(p, &vm, args, 2, &ret) == PCODE_PRIM_OK &&
              ret.tag == PCV_VOID, "runService with no object is a void no-op");
    }

    /* Player record prims, with entity 0 mapped to player 0. */
    PcodePrims_SetPlayerProvider(test_player_index, NULL);
    p = PcodePrims_FindByName("getPlayerHandicap");
    CHECK(p != NULL, "getPlayerHandicap registered");
    if (p != NULL) {
        args[0] = vi(0);
        CHECK(PcodePrim_Call(p, &vm, args, 1, &ret) == PCODE_PRIM_OK &&
              ret.tag == PCV_INT && ret.v.i == 0, "handicap is int 0 by default");
    }
    p = PcodePrims_FindByName("setAssassinTarget");
    CHECK(p != NULL, "setAssassinTarget registered");
    if (p != NULL) {
        args[0] = vi(0); args[1] = vi(42);
        CHECK(PcodePrim_Call(p, &vm, args, 2, &ret) == PCODE_PRIM_OK &&
              ret.tag == PCV_VOID, "setAssassinTarget is void");
    }
    p = PcodePrims_FindByName("getAssassinTarget");
    CHECK(p != NULL, "getAssassinTarget registered");
    if (p != NULL) {
        args[0] = vi(0);
        CHECK(PcodePrim_Call(p, &vm, args, 1, &ret) == PCODE_PRIM_OK &&
              ret.v.i == 42, "assassin target round-trips");
        args[0] = vi(1);   /* not mapped to a player */
        CHECK(PcodePrim_Call(p, &vm, args, 1, &ret) == PCODE_PRIM_OK &&
              ret.v.i == -1, "non-player target is -1");
    }
    /* Handicap provider overrides the record value. */
    PcodePrims_SetHandicapProvider(test_handicap_provider, NULL);
    p = PcodePrims_FindByName("getPlayerHandicap");
    if (p != NULL) {
        args[0] = vi(0);
        CHECK(PcodePrim_Call(p, &vm, args, 1, &ret) == PCODE_PRIM_OK &&
              ret.v.i == 25, "handicap provider value is pushed");
    }
    PcodePrims_SetHandicapProvider(NULL, NULL);
    PcodePrims_SetPlayerProvider(NULL, NULL);

    /* actorAlreadyMoving reads velocity/angular velocity. */
    memset(entity, 0, sizeof entity);
    p = PcodePrims_FindByName("actorAlreadyMoving");
    CHECK(p != NULL, "actorAlreadyMoving registered");
    if (p != NULL) {
        args[0] = vi(0);
        CHECK(PcodePrim_Call(p, &vm, args, 1, &ret) == PCODE_PRIM_OK &&
              ret.v.i == 0, "still actor is not moving");
        {
            float moving = 1.0f;
            memcpy(entity + 0x74, &moving, sizeof moving);
        }
        CHECK(PcodePrim_Call(p, &vm, args, 1, &ret) == PCODE_PRIM_OK &&
              ret.v.i == 1, "velocity > 0.001 is moving");
    }
}

static void test_find_and_particle(void)
{
    PcodePrim  *p;
    PcodeValue  args[6];
    PcodeValue  ret;
    PcodeVm     vm;
    unsigned char pool[2 * PC_ENTITY_SIZE_BYTES];
    uint32_t    live = 0x80000000u, cls = 2, typ = 4;
    int         rc;

    PcodePrims_Reset();
    PcodePrims_Init();
    memset(pool, 0, sizeof pool);
    memcpy(pool + 0 * PC_ENTITY_SIZE_BYTES + 0x11c, &live, sizeof live);
    memcpy(pool + 1 * PC_ENTITY_SIZE_BYTES + 0x11c, &live, sizeof live);
    memcpy(pool + 1 * PC_ENTITY_SIZE_BYTES + 0x54, &cls, sizeof cls);
    memcpy(pool + 1 * PC_ENTITY_SIZE_BYTES + 0x58, &typ, sizeof typ);
    {
        float x = 5.0f;
        memcpy(pool + 1 * PC_ENTITY_SIZE_BYTES + 0x68, &x, sizeof x);
    }
    memset(&vm, 0, sizeof vm);
    vm.entityPoolBase = pool;
    vm.selfPoolCount = 2;
    vm.selfIndex = 0;

    p = PcodePrims_FindByName("findActorsInRange");
    CHECK(p != NULL && p->multifn != NULL && p->arity == 6, "findActorsInRange multi/6");
    if (p != NULL) {
        args[0] = vi(0); args[1] = vi(2); args[2] = vi(4);
        args[3] = vf(1.0f); args[4] = vf(10.0f); args[5] = vi(0);
        rc = PcodePrim_MultiCall(p, &vm, args, 6);
        CHECK(rc == PCODE_PRIM_OK && vm.sp == 2, "find pushes entity + count");
        CHECK(vm.stack[0].tag == PCV_ENTITY && vm.stack[0].v.i == 1,
              "find entity index 1");
        CHECK(vm.stack[1].tag == PCV_INT && vm.stack[1].v.i == 1,
              "find count 1");
    }
    p = PcodePrims_FindByName("findActorsInRangeNoGrid");
    CHECK(p != NULL && p->multifn != NULL, "findActorsInRangeNoGrid registered");

    p = PcodePrims_FindByName("angleSubactor");
    CHECK(p != NULL && p->arity == 2 && p->fn != NULL, "angleSubactor registered");
    if (p != NULL) {
        float angle = 0.0f;
        args[0] = vi(0); args[1] = vf(1.25f);
        CHECK(PcodePrim_Call(p, &vm, args, 2, &ret) == PCODE_PRIM_OK &&
              ret.tag == PCV_VOID, "angleSubactor is void");
        memcpy(&angle, pool + 0x19c, sizeof angle);
        CHECK(angle == 1.25f, "angleSubactor writes entity+0x19c");
    }
    p = PcodePrims_FindByName("manyKeyStringsFor");
    CHECK(p != NULL && p->multifn != NULL && p->arity == 2,
          "manyKeyStringsFor multi/2");
    if (p != NULL) {
        vm.sp = 0;
        args[0] = vi(0); args[1] = vs("key");
        CHECK(PcodePrim_MultiCall(p, &vm, args, 2) == PCODE_PRIM_OK &&
              vm.sp == 1 && vm.stack[0].tag == PCV_INT && vm.stack[0].v.i == 0,
              "manyKeyStringsFor with no provider pushes count 0");
        vm.sp = 0;
        args[1] = vi(3);   /* non-string key -> one float 0 */
        CHECK(PcodePrim_MultiCall(p, &vm, args, 2) == PCODE_PRIM_OK &&
              vm.sp == 1 && vm.stack[0].tag == PCV_FLOAT && vm.stack[0].v.f == 0.0f,
              "non-string key pushes float 0");
    }

    /* named queries + moveActor */
    {
        int name = 7;
        float mv[3] = { 1.0f, 2.0f, 3.0f };
        memcpy(pool + 1 * PC_ENTITY_SIZE_BYTES + 0x1c, &name, sizeof name);
        p = PcodePrims_FindByName("findActorNamed");
        CHECK(p != NULL && p->arity == 1 && p->fn != NULL, "findActorNamed registered");
        if (p != NULL) {
            args[0] = vi(7);
            CHECK(PcodePrim_Call(p, &vm, args, 1, &ret) == PCODE_PRIM_OK &&
                  ret.tag == PCV_ENTITY && ret.v.i == 1, "findActorNamed finds entity 1");
            args[0] = vi(8);
            CHECK(PcodePrim_Call(p, &vm, args, 1, &ret) == PCODE_PRIM_OK &&
                  ret.tag == PCV_ENTITY && ret.v.i == -1, "findActorNamed miss -> -1");
            vm.selfIndex = 1;
            args[0] = vi(7);
            CHECK(PcodePrim_Call(p, &vm, args, 1, &ret) == PCODE_PRIM_OK &&
                  ret.v.i == -1, "findActorNamed excludes self");
            vm.selfIndex = 0;
        }
        p = PcodePrims_FindByName("findAllActorsNamed");
        CHECK(p != NULL && p->multifn != NULL, "findAllActorsNamed registered");
        if (p != NULL) {
            vm.sp = 0;
            args[0] = vi(7);
            CHECK(PcodePrim_MultiCall(p, &vm, args, 1) == PCODE_PRIM_OK &&
                  vm.sp == 2 && vm.stack[0].tag == PCV_ENTITY && vm.stack[0].v.i == 1 &&
                  vm.stack[1].tag == PCV_ENTITY && vm.stack[1].v.i == 1,
                  "findAllActorsNamed pushes entity + count (both tag 5)");
            vm.sp = 0;
            args[0] = vi(8);
            CHECK(PcodePrim_MultiCall(p, &vm, args, 1) == PCODE_PRIM_OK &&
                  vm.sp == 1 && vm.stack[0].v.i == 0, "findAll zero matches");
        }
        p = PcodePrims_FindByName("moveActor");
        CHECK(p != NULL && p->arity == 4 && p->fn != NULL, "moveActor registered");
        if (p != NULL) {
            uint32_t flags, pcsav;
            float    got[3];
            memcpy(pool + 1 * PC_ENTITY_SIZE_BYTES + 0x120, &(uint32_t){ 0x20000u }, 4);
            args[0] = vi(1); args[1] = vf(mv[0]); args[2] = vf(mv[1]); args[3] = vf(mv[2]);
            g_grid_calls = g_grid_links = 0;
            PcodePrims_SetActorGridProvider(test_grid_provider, NULL);
            CHECK(PcodePrim_Call(p, &vm, args, 4, &ret) == PCODE_PRIM_OK &&
                  ret.tag == PCV_VOID, "moveActor is void");
            CHECK(g_grid_links == 12 && g_grid_last_index == 1,
                  "moveActor takes the actor out of the grid and links it again");
            PcodePrims_SetActorGridProvider(NULL, NULL);
            memcpy(got, pool + 1 * PC_ENTITY_SIZE_BYTES + 0x68, sizeof got);
            memcpy(&flags, pool + 1 * PC_ENTITY_SIZE_BYTES + 0x11c, sizeof flags);
            memcpy(&pcsav, pool + 1 * PC_ENTITY_SIZE_BYTES + 0x120, sizeof pcsav);
            CHECK(got[0] == 1.0f && got[1] == 2.0f && got[2] == 3.0f,
                  "moveActor writes the origin");
            args[0] = vi(1); args[1] = vi(4); args[2] = vi(5); args[3] = vi(6);
            CHECK(PcodePrim_Call(p, &vm, args, 4, &ret) == PCODE_PRIM_OK, "int coords");
            memcpy(got, pool + 1 * PC_ENTITY_SIZE_BYTES + 0x68, sizeof got);
            CHECK(got[0] == 4.0f && got[1] == 5.0f && got[2] == 6.0f,
                  "moveActor converts int coordinates");
            CHECK((flags & 0x08000000u) != 0u && (pcsav & 0x00020000u) == 0u,
                  "moveActor sets +0x11c bit 27 and clears +0x120 bit 17");
        }
    }

    CHECK(PcodePrims_IsRetailUnregistered("setFaceFlags") &&
          !PcodePrims_IsRetailUnregistered("spawn"), "only setFaceFlags is absent in retail");
}

/* ------------------------------------------------------------------ */
/* Camera-path prims (copy / angle-wrap / vector / actor-scan)         */
/* ------------------------------------------------------------------ */

/* Reinterpret a float's bits as an int32 (matches the prim's union bit cast). */
static int32_t f_as_i32(float f)
{
    union { float f; int32_t i; } u;
    u.f = f;
    return u.i;
}

/* Independent retail-formula reference for the two angle wraps. */
static float ref_wrap(float x, float lo, float hi)
{
    while (x < lo) { x += 6.2831855f; }
    while (x >= hi) { x -= 6.2831855f; }
    return x;
}

/* spawnXYZ seam stub: records args, stamps the new entity, returns a fixed index. */
static int           g_sxyz_calls;
static int           g_sxyz_return = 1;
static int           g_sxyz_last_spawner;
static float         g_sxyz_last_x, g_sxyz_last_y, g_sxyz_last_z, g_sxyz_last_clock;
static unsigned char *g_sxyz_pool;

static int test_spawnxyz_provider(void *user, int spawnerIndex, float x, float y,
                                  float z, float levelClock)
{
    unsigned char *sp, *nw;
    float yaw = 0.0f;
    (void)user;
    g_sxyz_calls++;
    g_sxyz_last_spawner = spawnerIndex;
    g_sxyz_last_x = x; g_sxyz_last_y = y; g_sxyz_last_z = z;
    g_sxyz_last_clock = levelClock;
    if (g_sxyz_return < 0) { return g_sxyz_return; }
    if (g_sxyz_pool == NULL || spawnerIndex < 0) { return -1; }
    sp = g_sxyz_pool + (size_t)spawnerIndex * PC_ENTITY_SIZE_BYTES;
    yaw = get_f32(sp, 0xa4);
    nw = g_sxyz_pool + (size_t)g_sxyz_return * PC_ENTITY_SIZE_BYTES;
    put_f32(nw, 0x68, x); put_f32(nw, 0x6c, y); put_f32(nw, 0x70, z);
    put_f32(nw, 0xa4, yaw);
    put_i32(nw, 0x24, spawnerIndex);
    put_f32(nw, 0x64, levelClock);
    return g_sxyz_return;
}

/* findNonThinkingVisible seam stub: records args, returns a fixed count. */
static int   g_vis_calls;
static int   g_vis_return = 3;
static int   g_vis_last_self, g_vis_last_maskA, g_vis_last_maskB, g_vis_last_maxCount;
static float g_vis_last_minD, g_vis_last_maxD, g_vis_last_hCone, g_vis_last_vCone,
             g_vis_last_pitch;

static int test_visible_provider(void *user, int selfIndex, int maskA, int maskB,
                                 float minDist, float maxDist, int maxCount,
                                 float hCone, float vCone, float pitchRef)
{
    (void)user;
    g_vis_calls++;
    g_vis_last_self = selfIndex; g_vis_last_maskA = maskA; g_vis_last_maskB = maskB;
    g_vis_last_maxCount = maxCount;
    g_vis_last_minD = minDist; g_vis_last_maxD = maxDist;
    g_vis_last_hCone = hCone; g_vis_last_vCone = vCone; g_vis_last_pitch = pitchRef;
    return g_vis_return;
}

static void test_camera_prims(void)
{
    PcodePrim  *p;
    PcodeValue  args[9];
    PcodeValue  ret;
    PcodeVm     vm;

    PcodePrims_Reset();
    PcodePrims_Init();

    /* ---- copyFloatToInt: float bits / int->float bits ---- */
    p = PcodePrims_FindByName("copyFloatToInt");
    if (p) {
        args[0] = vf(706.0f);
        CHECK(PcodePrim_Call(p, NULL, args, 1, &ret) == PCODE_PRIM_OK &&
              ret.tag == PCV_INT && ret.v.i == f_as_i32(706.0f),
              "copyFloatToInt(float) bit-casts float bits to int");
        args[0] = vi(706);
        CHECK(PcodePrim_Call(p, NULL, args, 1, &ret) == PCODE_PRIM_OK &&
              ret.tag == PCV_INT && ret.v.i == f_as_i32(706.0f),
              "copyFloatToInt(int) stores (float)x bits");
        CHECK(PcodePrim_Call(p, NULL, args, 0, &ret) == PCODE_PRIM_ERR_ARG,
              "copyFloatToInt argc!=1 faults");
    }

    /* ---- copyIntToFloat: int bits / float round ---- */
    p = PcodePrims_FindByName("copyIntToFloat");
    if (p) {
        args[0] = vi(706);
        CHECK(PcodePrim_Call(p, NULL, args, 1, &ret) == PCODE_PRIM_OK &&
              ret.tag == PCV_FLOAT && ret.v.i == 706,
              "copyIntToFloat(int) bit-casts int bits to float");
        args[0] = vf(3.7f);
        CHECK(PcodePrim_Call(p, NULL, args, 1, &ret) == PCODE_PRIM_OK &&
              ret.tag == PCV_FLOAT && ret.v.i == 4,
              "copyIntToFloat(float) rounds (fistpll) then reinterprets");
        args[0] = vf(3000000000.0f);
        CHECK(PcodePrim_Call(p, NULL, args, 1, &ret) == PCODE_PRIM_OK &&
              (uint32_t)ret.v.i == 0xb2d05e00u, "copyIntToFloat(3e9) keeps the low dword");
        args[0] = vf(4294967296.0f);
        CHECK(PcodePrim_Call(p, NULL, args, 1, &ret) == PCODE_PRIM_OK && ret.v.i == 0,
              "copyIntToFloat(2^32) is +0, not -0");
        args[0] = vf(nanf(""));
        CHECK(PcodePrim_Call(p, NULL, args, 1, &ret) == PCODE_PRIM_OK && ret.v.i == 0,
              "copyIntToFloat(NaN) is +0, not -0");
        /* Lossless round trip on an int state word (the camera's usage). */
        args[0] = vi(706);
        PcodePrim_Call(p, NULL, args, 1, &ret);          /* int -> float(bits 706) */
        {
            PcodePrim *q = PcodePrims_FindByName("copyFloatToInt");
            PcodeValue  r2;
            PcodePrim_Call(q, NULL, &ret, 1, &r2);        /* float -> int */
            CHECK(r2.tag == PCV_INT && r2.v.i == 706, "copy round-trip preserves int");
        }
    }

    /* ---- cameraAngleAdjust: wrap [-90,270) deg = [-pi/2, 3pi/2) ---- */
    p = PcodePrims_FindByName("cameraAngleAdjust");
    if (p) {
        float in[] = { 0.0f, 3.1415927f, -1.5707964f, 4.712389f, 6.2831855f,
                       -3.1415927f, 1.0f, -2.0f };
        size_t k;
        for (k = 0; k < sizeof in / sizeof in[0]; k++) {
            float want = ref_wrap(in[k], -1.5707964f, 4.712389f);
            args[0] = vf(in[k]);
            CHECK(PcodePrim_Call(p, NULL, args, 1, &ret) == PCODE_PRIM_OK &&
                  ret.tag == PCV_FLOAT && float_eq(ret.v.f, want),
                  "cameraAngleAdjust matches retail wrap");
        }
        /* Boundary: 270 deg (3pi/2) is the exclusive upper bound -> -pi/2. */
        args[0] = vf(4.712389f);
        PcodePrim_Call(p, NULL, args, 1, &ret);
        CHECK(float_eq(ret.v.f, -1.5707964f), "cameraAngleAdjust 270deg -> -90deg");
        /* int argument widened to float. */
        args[0] = vi(0);
        CHECK(PcodePrim_Call(p, NULL, args, 1, &ret) == PCODE_PRIM_OK &&
              float_eq(ret.v.f, 0.0f), "cameraAngleAdjust int arg widened");
    }

    /* ---- cameraAngleAdjust2: wrap [-180,180) deg = [-pi, pi) ---- */
    p = PcodePrims_FindByName("cameraAngleAdjust2");
    if (p) {
        float in[] = { 0.0f, 3.1415927f, -3.1415927f, 4.712389f, 6.2831855f,
                       -4.0f, 2.0f };
        size_t k;
        for (k = 0; k < sizeof in / sizeof in[0]; k++) {
            float want = ref_wrap(in[k], -3.1415927f, 3.1415927f);
            args[0] = vf(in[k]);
            CHECK(PcodePrim_Call(p, NULL, args, 1, &ret) == PCODE_PRIM_OK &&
                  ret.tag == PCV_FLOAT && float_eq(ret.v.f, want),
                  "cameraAngleAdjust2 matches retail wrap");
        }
        /* pi (180 deg) is the exclusive upper bound -> -pi. */
        args[0] = vf(3.1415927f);
        PcodePrim_Call(p, NULL, args, 1, &ret);
        CHECK(float_eq(ret.v.f, -3.1415927f), "cameraAngleAdjust2 180deg -> -180deg");
    }

    /* ---- angleToActor: 2D yaw [0,2pi), zero-length -> 0 ---- */
    {
        unsigned char pool[2 * PC_ENTITY_SIZE_BYTES];
        memset(pool, 0, sizeof pool);
        memset(&vm, 0, sizeof vm);
        vm.entityPoolBase = pool;
        vm.selfPoolCount = 2;
        /* A at origin (0,0); B varies. */
        p = PcodePrims_FindByName("angleToActor");
        CHECK(p && p->arity == 2 && p->fn != NULL, "angleToActor registered");
        if (p) {
            args[0] = vi(0); args[1] = vi(1);
            put_f32(pool + PC_ENTITY_SIZE_BYTES, 0x68, 1.0f);   /* B = (+1,0) */
            PcodePrim_Call(p, &vm, args, 2, &ret);
            CHECK(ret.tag == PCV_FLOAT && float_eq(ret.v.f, 0.0f), "angleToActor +x -> 0");
            put_f32(pool + PC_ENTITY_SIZE_BYTES, 0x68, 0.0f);
            put_f32(pool + PC_ENTITY_SIZE_BYTES, 0x6c, 1.0f);   /* B = (0,+1) */
            PcodePrim_Call(p, &vm, args, 2, &ret);
            CHECK(float_eq(ret.v.f, 1.5707963f), "angleToActor +y -> pi/2");
            put_f32(pool + PC_ENTITY_SIZE_BYTES, 0x6c, -1.0f);  /* B = (0,-1) */
            PcodePrim_Call(p, &vm, args, 2, &ret);
            CHECK(float_eq(ret.v.f, 4.7123890f), "angleToActor -y -> 3pi/2");
            put_f32(pool + PC_ENTITY_SIZE_BYTES, 0x6c, 0.0f);
            put_f32(pool + PC_ENTITY_SIZE_BYTES, 0x68, -1.0f);  /* B = (-1,0) */
            PcodePrim_Call(p, &vm, args, 2, &ret);
            CHECK(float_eq(ret.v.f, 3.1415927f), "angleToActor -x -> pi");
            /* Zero-length: B == A -> 0. */
            put_f32(pool + PC_ENTITY_SIZE_BYTES, 0x68, 0.0f);
            args[0] = vi(0); args[1] = vi(0);
            PcodePrim_Call(p, &vm, args, 2, &ret);
            CHECK(float_eq(ret.v.f, 0.0f), "angleToActor zero-length -> 0");
            /* Diagonal matches atan2 folded to [0,2pi). */
            put_f32(pool + PC_ENTITY_SIZE_BYTES, 0x68, 1.0f);
            put_f32(pool + PC_ENTITY_SIZE_BYTES, 0x6c, 1.0f);   /* B = (1,1) */
            args[0] = vi(0); args[1] = vi(1);
            PcodePrim_Call(p, &vm, args, 2, &ret);
            CHECK(float_eq(ret.v.f, atan2f(1.0f, 1.0f)), "angleToActor (1,1) -> atan2");
            /* Unresolvable index -> 0.0 (PD-P22). */
            args[0] = vi(0); args[1] = vi(99);
            CHECK(PcodePrim_Call(p, &vm, args, 2, &ret) == PCODE_PRIM_OK &&
                  float_eq(ret.v.f, 0.0f), "angleToActor bad index -> 0");
        }
    }

    /* ---- dotProduct: single float ---- */
    p = PcodePrims_FindByName("dotProduct");
    if (p) {
        args[0]=vf(1); args[1]=vf(2); args[2]=vf(3);
        args[3]=vf(4); args[4]=vf(5); args[5]=vf(6);
        CHECK(PcodePrim_Call(p, NULL, args, 6, &ret) == PCODE_PRIM_OK &&
              ret.tag == PCV_FLOAT && float_eq(ret.v.f, 32.0f),
              "dotProduct (1,2,3).(4,5,6)=32");
        args[0]=vi(1); args[1]=vi(0); args[2]=vi(0);
        args[3]=vi(0); args[4]=vi(1); args[5]=vi(0);
        CHECK(PcodePrim_Call(p, NULL, args, 6, &ret) == PCODE_PRIM_OK &&
              float_eq(ret.v.f, 0.0f), "dotProduct orthogonal int args = 0");
        CHECK(PcodePrim_Call(p, NULL, args, 5, &ret) == PCODE_PRIM_ERR_ARG,
              "dotProduct argc!=6 faults");
    }

    /* ---- crossProduct: MULTI, pushes z,y,x of u x v ---- */
    p = PcodePrims_FindByName("crossProduct");
    if (p) {
        vm.sp = 0;
        args[0]=vf(1); args[1]=vf(0); args[2]=vf(0);   /* u = x-hat */
        args[3]=vf(0); args[4]=vf(1); args[5]=vf(0);   /* v = y-hat */
        CHECK(PcodePrim_MultiCall(p, &vm, args, 6) == PCODE_PRIM_OK && vm.sp == 3,
              "crossProduct pushes 3 floats");
        /* x-hat x y-hat = z-hat = (0,0,1); push order z,y,x = (1,0,0). */
        CHECK(vm.stack[0].tag == PCV_FLOAT && float_eq(vm.stack[0].v.f, 1.0f),
              "crossProduct push1 = z = 1");
        CHECK(float_eq(vm.stack[1].v.f, 0.0f) && float_eq(vm.stack[2].v.f, 0.0f),
              "crossProduct push2/3 = y,x = 0");
        /* y-hat x z-hat = x-hat: push order z,y,x = (0,0,1). */
        vm.sp = 0;
        args[0]=vf(0); args[1]=vf(1); args[2]=vf(0);
        args[3]=vf(0); args[4]=vf(0); args[5]=vf(1);
        PcodePrim_MultiCall(p, &vm, args, 6);
        CHECK(float_eq(vm.stack[0].v.f, 0.0f) && float_eq(vm.stack[1].v.f, 0.0f) &&
              float_eq(vm.stack[2].v.f, 1.0f), "crossProduct y x z = x");
    }

    /* ---- normalize: MULTI, pushes z,y,x of v/|v|; acos ---- */
    p = PcodePrims_FindByName("normalize");
    CHECK(p != NULL && p->arity == 3, "normalize registered, arity 3");
    if (p) {
        vm.sp = 0;
        args[0]=vf(2); args[1]=vf(-3); args[2]=vi(6);   /* |v| = 7 */
        CHECK(PcodePrim_MultiCall(p, &vm, args, 3) == PCODE_PRIM_OK && vm.sp == 3,
              "normalize pushes 3 floats");
        CHECK(float_eq(vm.stack[0].v.f, 6.0f/7.0f) && float_eq(vm.stack[1].v.f, -3.0f/7.0f) &&
              float_eq(vm.stack[2].v.f, 2.0f/7.0f), "normalize push order z, y, x");
    }
    p = PcodePrims_FindByName("acos");
    CHECK(p != NULL && PcodePrim_Call(p, NULL, (args[0]=vf(-1), args), 1, &ret) == PCODE_PRIM_OK &&
          ret.tag == PCV_FLOAT && float_eq(ret.v.f, 3.14159265f), "acos(-1) = pi");

    /* ---- findActor: MULTI, pool scan by type mask + count ---- */
    {
        unsigned char pool[3 * PC_ENTITY_SIZE_BYTES];
        uint32_t live = 0x80000000u;
        memset(pool, 0, sizeof pool);
        memset(&vm, 0, sizeof vm);
        vm.entityPoolBase = pool;
        vm.selfPoolCount = 3;
        /* entity 0: live, cls=2 typ=4 (matches mask 2/4). entity 1: live, cls=8 (no match).
           entity 2: dead (no match). */
        put_i32(pool + 0 * PC_ENTITY_SIZE_BYTES, 0x11c, (int32_t)live);
        put_i32(pool + 0 * PC_ENTITY_SIZE_BYTES, 0x54, 2);
        put_i32(pool + 0 * PC_ENTITY_SIZE_BYTES, 0x58, 4);
        put_i32(pool + 1 * PC_ENTITY_SIZE_BYTES, 0x11c, (int32_t)live);
        put_i32(pool + 1 * PC_ENTITY_SIZE_BYTES, 0x54, 8);
        put_i32(pool + 1 * PC_ENTITY_SIZE_BYTES, 0x58, 4);
        /* entity 2 left dead (flags 0). */
        p = PcodePrims_FindByName("findActor");
        CHECK(p && p->arity == 2 && p->multifn != NULL, "findActor registered multi");
        if (p) {
            vm.sp = 0;
            args[0] = vi(2); args[1] = vi(4);
            CHECK(PcodePrim_MultiCall(p, &vm, args, 2) == PCODE_PRIM_OK && vm.sp == 2,
                  "findActor pushes one entity + count");
            CHECK(vm.stack[0].tag == PCV_ENTITY && vm.stack[0].v.i == 0,
                  "findActor matched entity 0");
            CHECK(vm.stack[1].tag == PCV_INT && vm.stack[1].v.i == 1,
                  "findActor count 1");
            vm.sp = 0;
            args[0] = vi(0); args[1] = vi(0);   /* zero masks match nothing */
            CHECK(PcodePrim_MultiCall(p, &vm, args, 2) == PCODE_PRIM_OK &&
                  vm.sp == 1 && vm.stack[0].v.i == 0, "findActor no match -> count 0");
        }
    }

    /* ---- spawnXYZ: seam with explicit coords ---- */
    {
        static unsigned char pool[2 * PC_ENTITY_SIZE_BYTES];
        memset(pool, 0, sizeof pool);
        put_f32(pool, 0xa4, 1.5f);   /* spawner yaw */
        g_sxyz_pool = pool;
        p = PcodePrims_FindByName("spawnXYZ");
        CHECK(p && p->arity == 4 && p->fn != NULL, "spawnXYZ registered arity 4");
        if (p) {
            PcodePrims_SetSpawnXYZProvider(NULL, NULL);
            args[0]=vi(0); args[1]=vf(5); args[2]=vf(6); args[3]=vf(7);
            CHECK(PcodePrim_Call(p, NULL, args, 4, &ret) == PCODE_PRIM_OK &&
                  ret.tag == PCV_INT && ret.v.i == -1, "spawnXYZ no provider -> -1");
            g_sxyz_calls = 0; g_sxyz_return = 1; g_clock_value = 9.5f;
            PcodePrims_SetSpawnXYZProvider(test_spawnxyz_provider, NULL);
            PcodePrims_SetLevelClockProvider(test_clock_provider, NULL);
            args[0]=vi(0); args[1]=vf(5); args[2]=vf(6); args[3]=vf(7);
            CHECK(PcodePrim_Call(p, NULL, args, 4, &ret) == PCODE_PRIM_OK &&
                  ret.tag == PCV_INT && ret.v.i == 1, "spawnXYZ pushes new index");
            CHECK(g_sxyz_calls == 1 && g_sxyz_last_spawner == 0 &&
                  float_eq(g_sxyz_last_x, 5.0f) && float_eq(g_sxyz_last_y, 6.0f) &&
                  float_eq(g_sxyz_last_z, 7.0f) && float_eq(g_sxyz_last_clock, 9.5f),
                  "spawnXYZ passed coords + clock");
            {
                unsigned char *nw = pool + PC_ENTITY_SIZE_BYTES;
                CHECK(float_eq(get_f32(nw, 0x68), 5.0f) && float_eq(get_f32(nw, 0x6c), 6.0f) &&
                      float_eq(get_f32(nw, 0x70), 7.0f), "spawnXYZ new entity coords");
                CHECK(float_eq(get_f32(nw, 0xa4), 1.5f), "spawnXYZ new entity yaw = spawner yaw");
                CHECK(get_i32(nw, 0x24) == 0, "spawnXYZ stamped +0x24 = spawner");
                CHECK(float_eq(get_f32(nw, 0x64), 9.5f), "spawnXYZ stamped +0x64 = clock");
            }
            g_sxyz_return = -2;
            CHECK(PcodePrim_Call(p, NULL, args, 4, &ret) == PCODE_PRIM_OK &&
                  ret.v.i == -1, "spawnXYZ provider failure -> -1");
            CHECK(PcodePrim_Call(p, NULL, args, 3, &ret) == PCODE_PRIM_ERR_ARG,
                  "spawnXYZ argc!=4 faults");
            PcodePrims_SetSpawnXYZProvider(NULL, NULL);
            PcodePrims_SetLevelClockProvider(NULL, NULL);
            g_sxyz_pool = NULL;
        }
    }

    /* ---- findNonThinkingVisible: seam, returns int count ---- */
    p = PcodePrims_FindByName("findNonThinkingVisible");
    CHECK(p && p->arity == 9 && p->fn != NULL, "findNonThinkingVisible arity 9");
    if (p) {
        PcodePrims_SetVisibleProvider(NULL, NULL);
        args[0]=vi(0); args[1]=vi(2); args[2]=vi(4); args[3]=vf(10); args[4]=vf(850);
        args[5]=vi(1); args[6]=vf(0.5f); args[7]=vf(0.5f); args[8]=vf(0.0f);
        CHECK(PcodePrim_Call(p, NULL, args, 9, &ret) == PCODE_PRIM_OK &&
              ret.tag == PCV_INT && ret.v.i == 0, "findNonThinkingVisible no provider -> 0");
        g_vis_calls = 0; g_vis_return = 5;
        PcodePrims_SetVisibleProvider(test_visible_provider, NULL);
        args[0]=vi(3); args[1]=vi(2); args[2]=vi(4); args[3]=vf(10); args[4]=vf(850);
        args[5]=vi(1); args[6]=vf(0.7f); args[7]=vf(0.6f); args[8]=vf(0.3f);
        CHECK(PcodePrim_Call(p, NULL, args, 9, &ret) == PCODE_PRIM_OK &&
              ret.tag == PCV_INT && ret.v.i == 5, "findNonThinkingVisible pushes provider count");
        CHECK(g_vis_calls == 1 && g_vis_last_self == 3 && g_vis_last_maskA == 2 &&
              g_vis_last_maskB == 4 && g_vis_last_maxCount == 1 &&
              float_eq(g_vis_last_minD, 10.0f) && float_eq(g_vis_last_maxD, 850.0f) &&
              float_eq(g_vis_last_hCone, 0.7f) && float_eq(g_vis_last_vCone, 0.6f) &&
              float_eq(g_vis_last_pitch, 0.3f), "findNonThinkingVisible arg resolution");
        CHECK(PcodePrim_Call(p, NULL, args, 8, &ret) == PCODE_PRIM_ERR_ARG,
              "findNonThinkingVisible argc!=9 faults");
        PcodePrims_SetVisibleProvider(NULL, NULL);
    }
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
    test_key_string();
    test_key_string_for();
    test_remove();
    test_link_unlink_actor();
    test_set_anim();
    test_spawn();
    test_frand();
    test_subactors();
    test_sound();
    test_key_normal_for();
    test_many_key_values_for();
    test_service_and_intensity();
    test_find_and_particle();
    test_camera_prims();

    printf("prims_selftest: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
