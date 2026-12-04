/*
 * prims.c — PC_PRIM registry + a few self-contained host primitives.
 * Phase 3, C11. Lane: prims.h + this file + tests/prims_selftest.c. See prims.h
 * for the framework contract (calling convention PD-P1, string args PD-P2,
 * case-sensitive name binding, identity binding).
 *
 * PRIMS IMPLEMENTED HERE
 *   Every name and arity below is PINNED from research/notes/names/scripting.csv
 *   (the `PC_Prim_<name>` rows, graded V on an explicit PC_RegisterPrim binding).
 *   The semantics are pinned only where noted; the rest are PORT DECISIONS and are
 *   labelled inline. Only self-contained prims (no entity/netcode/object access)
 *   are implemented; everything else stays unregistered so the interpreter faults.
 *
 *     name        arity  pinned?            what this port does
 *     sysprint    1      name+arity         emit the string arg via the log sink
 *     dprint      2      name+arity         emit a debug line (arg roles inferred)
 *     sin         1      name+arity         float sin (radians) -> float
 *     cos         1      name+arity         float cos (radians) -> float
 *     floor       1      name+arity         floorf -> float
 *
 *   Deliberately NOT implemented: `rand`. The ledger lists it among the eight
 *   prims the shipped objects DECLARE but the engine never REGISTERS
 *   (scripting.md §7), so a port that registered `rand` would diverge from the
 *   original (which faults "Primary (rand) unregistered!"). Likewise the
 *   entity/netcode prims named in the brief (angleToActor, distToActor,
 *   stuffCmd) are pinned by name+arity but need subsystems this lane cannot
 *   touch, so they are left unregistered.
 *
 * PORT DECISIONS
 *   PD-P1 calling convention (see prims.h): (vm, args[], argc, ret), 0 = ok.
 *   PD-P2 string args: PCV_STRING used directly; PCV_STRING_INDEX / PCV_INT
 *        rendered `<str #N>`; never deref an integer as a pointer.
 *   PD-P3 sysprint sink/format: the retail sysprint forwards its argument to the
 *        system log (Sys_Log -> PAL_Log). The exact prefix is not pinned, so this
 *        port emits the string verbatim (no prefix, no added newline — PAL_Log
 *        already terminates the line).
 *   PD-P4 dprint arg roles: retail arity is 2 but the meaning of the two
 *        arguments is not pinned. Rather than guess an order, this port renders
 *        every argument (string text, `<str #N>`, decimal int, decimal float)
 *        joined by spaces under a "dprint" tag. It is a debug print; the format
 *        is explicitly not load-bearing.
 *   PD-P5 math prims: input is taken as radians and the result is a float
 *        (float in/out, int promoted to float). Radians and the float return are
 *        the near-universal convention but are NOT pinned by the notes, so they
 *        are port decisions. A non-numeric argument is a type fault.
 *   PD-P6 registry is a fixed static table (retail: a bump arena linked list);
 *        name match is case-sensitive (matches retail lazy binding).
 *   PD-P7 identity is bound per loaded object via PcodePrims_BindIdentity because
 *        `0xffff - i` is object-specific (SCRIPTS.RPC and DEFAULT.RPC index the
 *        same prim differently).
 *   PD-P8 the log sink defaults to PAL_Log and is overridable (PcodePrims_SetLogSink).
 *
 * No libc string/memory calls and no sprintf: the integer and float formatters
 * below are hand-rolled (sprintf is not on the engine's PAL-boundary allowlist,
 * src/engine/Makefile:63). libm: sinf, cosf, floorf, plus isnan/isinf macros.
 */

#include "prims.h"

#include <math.h>

#include "pal.h"   /* PAL_Log — the default log sink */

/* ------------------------------------------------------------------ */
/* Bounded string builder (no libc, no sprintf)                        */
/* ------------------------------------------------------------------ */

typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
} prim_sb;

static void sb_init(prim_sb *s, char *buf, size_t cap)
{
    s->buf = buf;
    s->cap = cap;
    s->len = 0;
    if (cap > 0) {
        buf[0] = '\0';
    }
}

static void sb_putc(prim_sb *s, char c)
{
    if (s->len + 1u < s->cap) {
        s->buf[s->len++] = c;
        s->buf[s->len]   = '\0';
    }
    /* else: silently truncate — a debug line is never worth an overflow. */
}

static void sb_puts(prim_sb *s, const char *t)
{
    if (t == NULL) {
        return;
    }
    while (*t != '\0') {
        sb_putc(s, *t++);
    }
}

/* Decimal int32 without UB at INT_MIN (negate in the unsigned domain). */
static void sb_putint(prim_sb *s, int32_t v)
{
    char    tmp[12];
    int     i = 0;
    int     neg = (v < 0);
    uint32_t u = neg ? (uint32_t)(-(v + 1)) + 1u : (uint32_t)v;

    do {
        tmp[i++] = (char)('0' + (int)(u % 10u));
        u /= 10u;
    } while (u != 0u);
    if (neg) {
        sb_putc(s, '-');
    }
    while (i > 0) {
        sb_putc(s, tmp[--i]);
    }
}

/*
 * Fixed-point float (sign, integer part, '.', 4 fractional digits, truncated).
 * NaN/Inf and out-of-range magnitudes get a short tag rather than a wrong number.
 * Only used by dprint (PD-P4), whose format is explicitly not load-bearing.
 */
static void sb_putfloat(prim_sb *s, float f)
{
    uint32_t ip;
    float    frac;
    int      k;

    if (isnan(f)) { sb_puts(s, "nan"); return; }
    if (isinf(f)) { sb_puts(s, f < 0.0f ? "-inf" : "inf"); return; }
    if (f < 0.0f) { sb_putc(s, '-'); f = -f; }
    if (f >= 1e9f) { sb_puts(s, "big"); return; }

    ip   = (uint32_t)f;
    frac = f - (float)ip;
    sb_putint(s, (int32_t)ip);
    sb_putc(s, '.');
    for (k = 0; k < 4; k++) {
        int d;
        frac *= 10.0f;
        d = (int)frac;
        if (d < 0) d = 0;
        if (d > 9) d = 9;
        sb_putc(s, (char)('0' + d));
        frac -= (float)d;
    }
}

/* ------------------------------------------------------------------ */
/* Registry storage                                                    */
/* ------------------------------------------------------------------ */

static PcodePrim g_prims[PCODE_PRIMS_MAX];
static int       g_prim_count;

/* Default sink is PAL_Log (PD-P8). PcodePrims_SetLogSink may override it. */
static void (*g_log_sink)(const char *msg) = PAL_Log;

void PcodePrims_SetLogSink(void (*sink)(const char *msg))
{
    g_log_sink = sink ? sink : PAL_Log;
}

/* Case-sensitive name equality (retail lazy binding is byte-wise). */
static int prim_name_eq(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

int PcodePrims_Register(const char *name, int nativeId, int arity, PcodePrimFn fn)
{
    int i;

    if (name == NULL || fn == NULL || arity < 0) {
        return PCODE_PRIM_ERR_STATE;
    }
    if (g_prim_count >= PCODE_PRIMS_MAX) {
        return PCODE_PRIM_ERR_STATE;
    }
    for (i = 0; i < g_prim_count; i++) {
        if (prim_name_eq(g_prims[i].name, name)) {
            return PCODE_PRIM_ERR_STATE;          /* duplicate name (PD-P6) */
        }
        if (nativeId >= 0 && g_prims[i].nativeId == nativeId) {
            return PCODE_PRIM_ERR_STATE;          /* identity already taken */
        }
    }
    g_prims[g_prim_count].name     = name;
    g_prims[g_prim_count].fn       = fn;
    g_prims[g_prim_count].arity    = arity;
    g_prims[g_prim_count].nativeId = nativeId;
    g_prim_count++;
    return PCODE_PRIM_OK;
}

int PcodePrims_BindIdentity(const char *name, int nativeId)
{
    PcodePrim *target = PcodePrims_FindByName(name);
    int        i;

    if (target == NULL) {
        return PCODE_PRIM_ERR_STATE;
    }
    if (nativeId >= 0) {
        for (i = 0; i < g_prim_count; i++) {
            if (&g_prims[i] != target && g_prims[i].nativeId == nativeId) {
                return PCODE_PRIM_ERR_STATE;
            }
        }
    }
    target->nativeId = nativeId;
    return PCODE_PRIM_OK;
}

PcodePrim *PcodePrims_Find(int nativeIdentity)
{
    int i;

    if (nativeIdentity < 0) {
        return NULL;
    }
    for (i = 0; i < g_prim_count; i++) {
        if (g_prims[i].nativeId == nativeIdentity) {
            return &g_prims[i];
        }
    }
    return NULL;
}

PcodePrim *PcodePrims_FindByName(const char *name)
{
    int i;

    if (name == NULL) {
        return NULL;
    }
    for (i = 0; i < g_prim_count; i++) {
        if (prim_name_eq(g_prims[i].name, name)) {
            return &g_prims[i];
        }
    }
    return NULL;
}

int PcodePrims_Count(void)
{
    return g_prim_count;
}

void PcodePrims_Reset(void)
{
    g_prim_count = 0;
}

int PcodePrim_Call(const PcodePrim *prim, PcodeVm *vm, const PcodeValue *args,
                   int argc, PcodeValue *ret)
{
    if (prim == NULL || prim->fn == NULL) {
        return PCODE_PRIM_ERR_STATE;
    }
    return prim->fn(vm, args, argc, ret);
}

/* ------------------------------------------------------------------ */
/* Argument helpers                                                    */
/* ------------------------------------------------------------------ */

/* Clear a result slot to a void zero (so a fault cannot publish a half value). */
static void ret_void(PcodeValue *ret)
{
    if (ret != NULL) {
        ret->tag = PCV_VOID;
        ret->v.i = 0;
    }
}

/* Numeric -> float (PD-P5). Returns 0 on success, nonzero for a non-numeric tag. */
static int arg_as_float(const PcodeValue *a, float *out)
{
    if (a->tag == PCV_FLOAT) { *out = a->v.f;        return 0; }
    if (a->tag == PCV_INT)   { *out = (float)a->v.i; return 0; }
    return -1;
}

/*
 * Append a string argument to `s`, honouring PD-P2: a resolved PCV_STRING is
 * copied verbatim; an unresolved index (PCV_STRING_INDEX, or a bare PCV_INT the
 * caller passed as an index) becomes `<str #N>`; anything else is `<not-str>`.
 */
static void sb_putstr_arg(prim_sb *s, const PcodeValue *a)
{
    if (a->tag == PCV_STRING) {
        sb_puts(s, a->v.s ? a->v.s : "");
    } else if (a->tag == PCV_STRING_INDEX || a->tag == PCV_INT) {
        sb_puts(s, "<str #");
        sb_putint(s, a->v.i);
        sb_putc(s, '>');
    } else {
        sb_puts(s, "<not-str>");
    }
}

/* Append any argument for dprint (PD-P4). */
static void sb_putany_arg(prim_sb *s, const PcodeValue *a)
{
    switch (a->tag) {
    case PCV_STRING:       sb_puts(s, a->v.s ? a->v.s : ""); break;
    case PCV_STRING_INDEX:
    case PCV_INT:          sb_putstr_arg(s, a);              break;
    case PCV_FLOAT:        sb_putfloat(s, a->v.f);           break;
    case PCV_VOID:         sb_puts(s, "<void>");             break;
    default:               sb_puts(s, "<tag>");              break;
    }
}

/* ------------------------------------------------------------------ */
/* Built-in prims                                                      */
/* ------------------------------------------------------------------ */

/* sysprint(string) — PINNED name+arity; sink/format PD-P3. */
static int prim_sysprint(PcodeVm *vm, const PcodeValue *args, int argc,
                         PcodeValue *ret)
{
    char buf[40];

    (void)vm;
    ret_void(ret);
    if (argc != 1) {
        return PCODE_PRIM_ERR_ARG;
    }
    if (args[0].tag == PCV_STRING) {
        /* Resolved: emit the text directly, no length cap. */
        g_log_sink(args[0].v.s ? args[0].v.s : "");
    } else {
        prim_sb s;
        sb_init(&s, buf, sizeof buf);
        sb_putstr_arg(&s, &args[0]);
        g_log_sink(buf);
    }
    return PCODE_PRIM_OK;
}

/* dprint(a, b) — PINNED name+arity; arg roles PD-P4 (render everything). */
static int prim_dprint(PcodeVm *vm, const PcodeValue *args, int argc,
                       PcodeValue *ret)
{
    char    buf[256];
    prim_sb s;
    int     i;

    (void)vm;
    ret_void(ret);
    if (argc != 2) {
        return PCODE_PRIM_ERR_ARG;
    }
    sb_init(&s, buf, sizeof buf);
    sb_puts(&s, "dprint");
    for (i = 0; i < argc; i++) {
        sb_putc(&s, ' ');
        sb_putany_arg(&s, &args[i]);
    }
    g_log_sink(buf);
    return PCODE_PRIM_OK;
}

/* sin(x) — PINNED name+arity; radians + float return PD-P5. */
static int prim_sin(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = sinf(x);
    return PCODE_PRIM_OK;
}

/* cos(x) — PINNED name+arity; radians + float return PD-P5. */
static int prim_cos(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = cosf(x);
    return PCODE_PRIM_OK;
}

/* floor(x) — PINNED name+arity; float return PD-P5. */
static int prim_floor(PcodeVm *vm, const PcodeValue *args, int argc,
                      PcodeValue *ret)
{
    float x;

    (void)vm;
    ret_void(ret);
    if (argc != 1 || arg_as_float(&args[0], &x) != 0) {
        return PCODE_PRIM_ERR_ARG;
    }
    ret->tag = PCV_FLOAT;
    ret->v.f = floorf(x);
    return PCODE_PRIM_OK;
}

/* ------------------------------------------------------------------ */
/* Built-in table                                                      */
/* ------------------------------------------------------------------ */

static const struct {
    const char  *name;
    int          arity;
    PcodePrimFn  fn;
} k_builtins[] = {
    { "sysprint", 1, prim_sysprint },
    { "dprint",   2, prim_dprint   },
    { "sin",      1, prim_sin      },
    { "cos",      1, prim_cos      },
    { "floor",    1, prim_floor    },
};

void PcodePrims_Init(void)
{
    size_t i;

    for (i = 0; i < sizeof k_builtins / sizeof k_builtins[0]; i++) {
        /* Idempotent: never clobber an existing registration. */
        if (PcodePrims_FindByName(k_builtins[i].name) == NULL) {
            PcodePrims_Register(k_builtins[i].name, -1, k_builtins[i].arity,
                                k_builtins[i].fn);
        }
    }
}
