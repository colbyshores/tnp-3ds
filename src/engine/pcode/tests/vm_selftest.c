/*
 * vm_selftest.c — validation for the PCODE interpreter loop (PcodeVm_Execute).
 *
 * Every program here is assembled by hand from the REAL enumerator names in
 * research/sources/rtsource/rcc-freeze/rccobj.h — the same header the shared
 * opcode table is built from — so a drift in vm.c's private opcode constants
 * shows up here as a behavioural failure rather than as a silent mis-dispatch:
 * if vm.c's notion of I_PSHIW were wrong, the push test would not produce the
 * value the header's opcode actually means.
 *
 * Coverage, in order:
 *   1. push forms and their tags (PSHIB sign-extension, PSHIW, PSHID, PUSHF,
 *      PUSHS as a raw index, PUSHC, PUSHZ, PUSHN1, NOP).
 *   2. arithmetic / compare / convert through values.c (ADD, SUB operand order,
 *      TEQ/TNE, CVIF/CVFI round trip). The VM is checked for operand ORDER and
 *      for pushing the result — the arithmetic itself is values.c's own suite.
 *   3. stack shufflers: POP1..POP8, POP (count on the stack), POPD (immediate
 *      count), DUP, XCHG, DUPX.
 *   4. jumps: JMP, JZ taken and not-taken, JNZ, the compare jumps, the J*Z
 *      forms, and a DJNZ counted loop verified by accumulation (forward and
 *      backward targets, both resolved with the offset-field convention).
 *   5. stops: I_RET / I_END clean, I_SUS / I_DLY / I_ABORT notable.
 *   6. faults: every unimplemented opcode, stack overflow/underflow, step cap,
 *      branch target outside the buffer, truncated operand, unknown opcode byte,
 *      entry pc outside the buffer, NULL arguments, type error. Each must return
 *      nonzero, set a distinguishable fault, leave `sp` inside 0..PC_STACK_MAX
 *      and not crash.
 *
 * Dependency: the loop delegates value semantics to values.c, so this harness
 * links it (see Makefile.vm). Nothing is bundled and no game data is read.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vm.h"
#include "rccobj.h"
#include "object.h"   /* Object_Load / Object_Free / Object_String for the bind tests */
#include "prims.h"    /* PcodePrims_Init / SetLogSink — host prim dispatch */
#include "pal.h"      /* PAL_Mem_Alloc/Free + PAL_Log — stubbed below, no real PAL */

/* Defined by vm.c; vm.h is not this lane's to edit, so it is declared here. */
extern const char *PcodeVm_FaultText(int fault);

/* ------------------------------------------------------------------------ */
/* PAL stubs — object.c needs PAL_Mem_Alloc/Free and prims.c's default sink  */
/* needs PAL_Log. Linking the real libpal.a would drag in SDL (PAL_Log lives */
/* in the desktop backend), so the harness supplies minimal stubs instead,    */
/* exactly as prims_selftest.c does for PAL_Log. PAL_Mem_Alloc zero-fills,   */
/* matching the PAL contract object.c relies on.                             */
/* ------------------------------------------------------------------------ */

void *PAL_Mem_Alloc(size_t bytes)
{
    return calloc(1u, bytes != 0u ? bytes : 1u);
}

void PAL_Mem_Free(void *p)
{
    free(p);
}

void PAL_Log(const char *msg)
{
    (void)msg;   /* the tests capture through PcodePrims_SetLogSink, not here */
}

/* Fault names vm.c publishes — asserted by text so the numeric codes are not
 * duplicated in this file. */
#define F_OK       "clean-stop"
#define F_PC_OOB   "pc-out-of-range"
#define F_DECODE   "decode-failed"
#define F_OVERFLOW "stack-overflow"
#define F_UNDER    "stack-underflow"
#define F_TYPE     "type-error"
#define F_UNIMPL   "unimplemented-opcode"
#define F_STEPS    "step-limit"
#define F_JUMP_OOB "jump-target-out-of-range"
#define F_SUSPEND  "process-suspend"
#define F_ABORT    "abort"
#define F_VAR_RANGE "variable-index-out-of-range"
#define F_FRAME_OVERFLOW "call-frame-overflow"
#define F_CALL_TARGET_OOB "call-target-out-of-range"
#define F_PRIM_UNREG   "prim-unregistered"
#define F_MEMBER_RANGE "member-index-out-of-range"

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

/* CHECK with a formatted message. */
#define CHECKF(cond, ...)                                                     \
    do {                                                                      \
        char msg_[160];                                                       \
        snprintf(msg_, sizeof msg_, __VA_ARGS__);                            \
        CHECK(cond, msg_);                                                    \
    } while (0)

/* ------------------------------------------------------------------------ */
/* Bytecode assembler                                                        */
/* ------------------------------------------------------------------------ */

typedef struct {
    uint8_t code[1024];
    size_t  len;
} Asm;

static void asm_reset(Asm *a)
{
    memset(a->code, 0, sizeof a->code);
    a->len = 0;
}

static size_t asm_here(const Asm *a)
{
    return a->len;
}

static void asm_b(Asm *a, unsigned byte)
{
    a->code[a->len++] = (uint8_t)byte;
}

static void asm_i16(Asm *a, int value)
{
    uint16_t u = (uint16_t)(int16_t)value;

    a->code[a->len++] = (uint8_t)(u & 0xffu);
    a->code[a->len++] = (uint8_t)(u >> 8);
}

static void asm_u32(Asm *a, uint32_t u)
{
    a->code[a->len++] = (uint8_t)(u & 0xffu);
    a->code[a->len++] = (uint8_t)((u >> 8) & 0xffu);
    a->code[a->len++] = (uint8_t)((u >> 16) & 0xffu);
    a->code[a->len++] = (uint8_t)(u >> 24);
}

static void asm_f32(Asm *a, float f)
{
    uint32_t bits;

    memcpy(&bits, &f, sizeof bits);
    asm_u32(a, bits);
}

static void asm_patch16(Asm *a, size_t at, int value)
{
    uint16_t u = (uint16_t)(int16_t)value;

    a->code[at] = (uint8_t)(u & 0xffu);
    a->code[at + 1] = (uint8_t)(u >> 8);
}

/* Emit a 2-operand-byte jump with a zero offset; returns the instruction's pc. */
static size_t asm_jump(Asm *a, unsigned opcode)
{
    size_t mark = a->len;

    asm_b(a, opcode);
    asm_i16(a, 0);
    return mark;
}

/* I_DJNZ is [v_1 a_2]: the (ignored, PD-V3) variable index first, offset last. */
static size_t asm_djnz(Asm *a, unsigned varIndex)
{
    size_t mark = a->len;

    asm_b(a, I_DJNZ);
    asm_b(a, varIndex);
    asm_i16(a, 0);
    return mark;
}

/*
 * Point the jump emitted at `mark` at `target`, using the interpreter's
 * convention: the offset is relative to the address of the offset field, which
 * is the last 2 bytes of the operand, i.e. mark + operandBytes - 1.
 */
static void asm_link(Asm *a, size_t mark, int operandBytes, size_t target)
{
    size_t field = mark + (size_t)operandBytes - 1u;

    asm_patch16(a, field, (int)target - (int)field);
}

static void asm_ret(Asm *a)
{
    asm_b(a, I_RET);
    asm_b(a, 0);
}

static void asm_push_int(Asm *a, int value)
{
    asm_b(a, I_PSHIB);
    asm_b(a, (unsigned)value & 0xffu);
}

/* I_PUSHC: push a CODE value (a bytecode offset) — the indirect-call target. */
static void asm_push_code(Asm *a, uint32_t code)
{
    asm_b(a, I_PUSHC);
    asm_u32(a, code);
}

/* Patch a 4-byte little-endian operand already emitted at `at`. */
static void asm_patch32(Asm *a, size_t at, uint32_t u)
{
    a->code[at]     = (uint8_t)(u & 0xffu);
    a->code[at + 1] = (uint8_t)((u >> 8) & 0xffu);
    a->code[at + 2] = (uint8_t)((u >> 16) & 0xffu);
    a->code[at + 3] = (uint8_t)((u >> 24) & 0xffu);
}

/* I_CALLD: direct call with a 4-byte code-address operand. Emits the opcode and
 * a zero placeholder; returns the offset of the operand field to patch. */
static size_t asm_calld(Asm *a)
{
    size_t mark = a->len;

    asm_b(a, I_CALLD);
    asm_u32(a, 0);
    return mark + 1;            /* operand field starts one byte after the opcode */
}

/* I_CALL: indirect call — pops the CODE value on top of the stack. */
static void asm_call(Asm *a)
{
    asm_b(a, I_CALL);
}

/* ------------------------------------------------------------------------ */
/* Run + assert helpers                                                      */
/* ------------------------------------------------------------------------ */

static int run(PcodeVm *vm, const Asm *a, size_t entry)
{
    int rc;

    PcodeVm_Init(vm);
    rc = PcodeVm_Execute(vm, a->code, a->len, entry);
    CHECKF(vm->sp >= 0 && vm->sp <= PC_STACK_MAX, "sp %d outside 0..%d",
           vm->sp, PC_STACK_MAX);
    CHECKF((rc == 0) == (vm->fault == 0),
           "return %d and vm->fault %d disagree on cleanliness", rc, vm->fault);
    return rc;
}

static void expect_clean(PcodeVm *vm, int rc)
{
    CHECKF(rc == 0, "expected a clean stop, got %d (%s)", rc,
           PcodeVm_FaultText(vm->fault));
    CHECK(strcmp(PcodeVm_FaultText(vm->fault), F_OK) == 0, "clean-stop text");
}

static void expect_fault(PcodeVm *vm, int rc, const char *text)
{
    CHECKF(rc != 0, "expected a nonzero return, got 0");
    CHECKF(rc == vm->fault, "return value %d should equal vm->fault %d", rc,
           vm->fault);
    CHECKF(strcmp(PcodeVm_FaultText(vm->fault), text) == 0, "fault is \"%s\", expected \"%s\"",
           PcodeVm_FaultText(vm->fault), text);
    CHECKF(vm->sp >= 0 && vm->sp <= PC_STACK_MAX, "sp %d must stay in range on a fault",
           vm->sp);
}

static void expect_sp(PcodeVm *vm, int want)
{
    CHECKF(vm->sp == want, "sp is %d, expected %d", vm->sp, want);
}

static void expect_int_at(PcodeVm *vm, int index, int32_t want)
{
    if (index < 0 || index >= vm->sp) {
        CHECKF(0, "slot %d out of range (sp=%d)", index, vm->sp);
        return;
    }
    CHECKF(vm->stack[index].tag == (uint8_t)PCV_INT && vm->stack[index].v.i == want,
           "slot %d is tag %d i=%d, expected tag %d i=%d", index,
           vm->stack[index].tag, vm->stack[index].v.i, (int)PCV_INT, want);
}

static void expect_int_top(PcodeVm *vm, int32_t want)
{
    expect_sp(vm, 1);
    expect_int_at(vm, 0, want);
}

static void expect_float_top(PcodeVm *vm, float want)
{
    CHECKF(vm->sp == 1 && vm->stack[0].tag == (uint8_t)PCV_FLOAT &&
           vm->stack[0].v.f == want,
           "expected one float %g, got sp=%d tag=%d f=%g", (double)want, vm->sp,
           vm->sp > 0 ? vm->stack[0].tag : -1,
           vm->sp > 0 ? (double)vm->stack[0].v.f : 0.0);
}

/* PD-V2: PUSHS carries the raw string index in the union's uint32 slot. */
static void expect_string_index_top(PcodeVm *vm, uint32_t want)
{
    CHECKF(vm->sp == 1 && vm->stack[0].tag == (uint8_t)PCV_STRING_INDEX &&
           vm->stack[0].v.code == want,
           "expected string index %u, got sp=%d tag=%d code=%u", want, vm->sp,
           vm->sp > 0 ? vm->stack[0].tag : -1,
           vm->sp > 0 ? vm->stack[0].v.code : 0u);
}

static void expect_code_top(PcodeVm *vm, uint32_t want)
{
    CHECKF(vm->sp == 1 && vm->stack[0].tag == (uint8_t)PCV_CODE &&
           vm->stack[0].v.code == want,
           "expected code %u, got sp=%d tag=%d code=%u", want, vm->sp,
           vm->sp > 0 ? vm->stack[0].tag : -1,
           vm->sp > 0 ? vm->stack[0].v.code : 0u);
}

/* ------------------------------------------------------------------------ */
/* 1. pushes                                                               */
/* ------------------------------------------------------------------------ */

static void test_push_forms(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    asm_reset(&a);
    asm_push_int(&a, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 2);

    /* PSHIB is sign-extended: 0xFF is -1, not 255. */
    asm_reset(&a);
    asm_b(&a, I_PSHIB);
    asm_b(&a, 0xffu);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, -1);

    /* PSHIW is a sign-extended int16. */
    asm_reset(&a);
    asm_b(&a, I_PSHIW);
    asm_i16(&a, -300);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, -300);

    /* PSHID is a full int32. */
    asm_reset(&a);
    asm_b(&a, I_PSHID);
    asm_u32(&a, 0x01020304u);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 0x01020304);

    asm_reset(&a);
    asm_b(&a, I_PSHID);
    asm_u32(&a, 0xffffffffu);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, -1);

    /* PUSHF pushes a float, not an int. */
    asm_reset(&a);
    asm_b(&a, I_PUSHF);
    asm_f32(&a, 1.5f);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 1.5f);

    /* PUSHS pushes the raw string index with tag string (PD-V2). */
    asm_reset(&a);
    asm_b(&a, I_PUSHS);
    asm_i16(&a, 7);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_string_index_top(&vm, 7u);

    /* PUSHC pushes a code pointer with tag code. */
    asm_reset(&a);
    asm_b(&a, I_PUSHC);
    asm_u32(&a, 0x1234u);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_code_top(&vm, 0x1234u);

    asm_reset(&a);
    asm_b(&a, I_PUSHZ);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 0);

    asm_reset(&a);
    asm_b(&a, I_PUSHN1);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, -1);

    /* I_NOP advances and changes nothing. */
    asm_reset(&a);
    asm_push_int(&a, 4);
    asm_b(&a, I_NOP);
    asm_push_int(&a, 5);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 2);
    expect_int_at(&vm, 0, 4);
    expect_int_at(&vm, 1, 5);
}

/* ------------------------------------------------------------------------ */
/* 2. value ops (delegated to values.c) — operand order and result push      */
/* ------------------------------------------------------------------------ */

static void test_value_ops(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    /* push 2, push 3, ADD -> top int 5 */
    asm_reset(&a);
    asm_push_int(&a, 2);
    asm_push_int(&a, 3);
    asm_b(&a, I_ADD);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 5);

    /* operand order: 9 - 4 must be 5, not -5 */
    asm_reset(&a);
    asm_push_int(&a, 9);
    asm_push_int(&a, 4);
    asm_b(&a, I_SUB);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 5);

    /* float + float stays float */
    asm_reset(&a);
    asm_b(&a, I_PUSHF);
    asm_f32(&a, 1.5f);
    asm_b(&a, I_PUSHF);
    asm_f32(&a, 1.0f);
    asm_b(&a, I_ADD);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 2.5f);

    /* push 5, push 5, TEQ -> int 1 */
    asm_reset(&a);
    asm_push_int(&a, 5);
    asm_push_int(&a, 5);
    asm_b(&a, I_TEQ);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 1);

    /* TNE on equals -> int 0: a compare pushes 0/1, never an operand */
    asm_reset(&a);
    asm_push_int(&a, 5);
    asm_push_int(&a, 5);
    asm_b(&a, I_TNE);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 0);

    /* CVIF then CVFI round-trips an int through a float */
    asm_reset(&a);
    asm_push_int(&a, 7);
    asm_b(&a, I_CVIF);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 7.0f);

    asm_reset(&a);
    asm_push_int(&a, 7);
    asm_b(&a, I_CVIF);
    asm_b(&a, I_CVFI);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 7);

    /* CVFI on a whole float */
    asm_reset(&a);
    asm_b(&a, I_PUSHF);
    asm_f32(&a, 3.0f);
    asm_b(&a, I_CVFI);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 3);
}

/* ------------------------------------------------------------------------ */
/* 3. stack shufflers                                                      */
/* ------------------------------------------------------------------------ */

static void test_stack_ops(void)
{
    PcodeVm vm;
    Asm a;
    int i;
    int k;
    int rc;

    /* DUP copies the top */
    asm_reset(&a);
    asm_push_int(&a, 4);
    asm_push_int(&a, 7);
    asm_b(&a, I_DUP);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 3);
    expect_int_at(&vm, 0, 4);
    expect_int_at(&vm, 1, 7);
    expect_int_at(&vm, 2, 7);

    /* XCHG swaps the top two */
    asm_reset(&a);
    asm_push_int(&a, 1);
    asm_push_int(&a, 2);
    asm_b(&a, I_XCHG);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 2);
    expect_int_at(&vm, 0, 2);
    expect_int_at(&vm, 1, 1);

    /* DUPX: d1 d2 -> d2 d1 d2 (PD-V6) */
    asm_reset(&a);
    asm_push_int(&a, 4);
    asm_push_int(&a, 7);
    asm_b(&a, I_DUPX);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 3);
    expect_int_at(&vm, 0, 7);
    expect_int_at(&vm, 1, 4);
    expect_int_at(&vm, 2, 7);

    /* POP1..POP8 widths: push 1..8, pop i, the survivor is the i-th from top */
    for (i = 1; i <= 8; i++) {
        asm_reset(&a);
        for (k = 1; k <= 8; k++) {
            asm_push_int(&a, k);
        }
        asm_b(&a, (unsigned)(I_POP1 + i - 1));
        asm_ret(&a);
        rc = run(&vm, &a, 0);
        expect_clean(&vm, rc);
        expect_sp(&vm, 8 - i);
        if (8 - i > 0) {
            expect_int_at(&vm, 8 - i - 1, 8 - i);
        }
    }

    /* POPD takes its count as an immediate operand byte */
    asm_reset(&a);
    for (i = 1; i <= 4; i++) {
        asm_push_int(&a, i);
    }
    asm_b(&a, I_POPD);
    asm_b(&a, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 2);
    expect_int_at(&vm, 0, 1);
    expect_int_at(&vm, 1, 2);

    /* POP takes its count from the stack (PD-V5): [A B C n] -> [A] */
    asm_reset(&a);
    asm_push_int(&a, 100);
    asm_push_int(&a, 200);
    asm_push_int(&a, 300);
    asm_push_int(&a, 2);
    asm_b(&a, I_POP);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 1);
    expect_int_at(&vm, 0, 100);

    /* POP with a zero count consumes only the count itself */
    asm_reset(&a);
    asm_push_int(&a, 55);
    asm_push_int(&a, 0);
    asm_b(&a, I_POP);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 1);
    expect_int_at(&vm, 0, 55);
}

/* ------------------------------------------------------------------------ */
/* 4. jumps                                                                */
/* ------------------------------------------------------------------------ */

/*
 * Each "not taken" case links its jump past the end of the program, so taking
 * it would surface as a jump-target fault instead of passing silently.
 */
static void test_jumps(void)
{
    PcodeVm vm;
    Asm a;
    size_t mark;
    size_t target;
    int rc;

    /* unconditional JMP forward to a known target, skipping a push */
    asm_reset(&a);
    mark = asm_jump(&a, I_JMP);
    asm_push_int(&a, 1);                       /* skipped */
    target = asm_here(&a);
    asm_push_int(&a, 42);
    asm_ret(&a);
    asm_link(&a, mark, 2, target);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 42);

    /* a backward JMP lands exactly where the offset-field convention says:
     * target 0 from the field at pc 1 means offset -1. Prove the landing by
     * jumping back onto a push that then runs. */
    asm_reset(&a);
    asm_push_int(&a, 1);                       /* pc 0..1 */
    mark = asm_jump(&a, I_JMP);                /* pc 2..4 */
    asm_link(&a, mark, 2, 0);                  /* back to the push: loops */
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_OVERFLOW);         /* each pass pushes one value */

    /* JZ taken: pops the zero and skips a push */
    asm_reset(&a);
    asm_b(&a, I_PUSHZ);
    mark = asm_jump(&a, I_JZ);
    asm_push_int(&a, 99);                      /* skipped */
    target = asm_here(&a);
    asm_push_int(&a, 7);
    asm_ret(&a);
    asm_link(&a, mark, 2, target);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 1);
    expect_int_at(&vm, 0, 7);

    /* JZ not taken: a non-zero value falls through, and JZ still consumed it */
    asm_reset(&a);
    asm_b(&a, I_PUSHN1);
    mark = asm_jump(&a, I_JZ);
    asm_link(&a, mark, 2, asm_here(&a) + 4);   /* would run off the end */
    asm_push_int(&a, 5);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 1);
    expect_int_at(&vm, 0, 5);

    /* JNZ taken */
    asm_reset(&a);
    asm_push_int(&a, 3);
    mark = asm_jump(&a, I_JNZ);
    asm_push_int(&a, 99);                      /* skipped */
    target = asm_here(&a);
    asm_push_int(&a, 8);
    asm_ret(&a);
    asm_link(&a, mark, 2, target);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 8);

    /* JNZ not taken on zero */
    asm_reset(&a);
    asm_b(&a, I_PUSHZ);
    mark = asm_jump(&a, I_JNZ);
    asm_link(&a, mark, 2, asm_here(&a) + 4);
    asm_push_int(&a, 10);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 10);

    /* compare jumps pop both operands: 3 < 5 takes JLT */
    asm_reset(&a);
    asm_push_int(&a, 3);
    asm_push_int(&a, 5);
    mark = asm_jump(&a, I_JLT);
    asm_push_int(&a, 99);                      /* skipped */
    target = asm_here(&a);
    asm_push_int(&a, 11);
    asm_ret(&a);
    asm_link(&a, mark, 2, target);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 11);

    /* JGT not taken (and both operands were consumed) */
    asm_reset(&a);
    asm_push_int(&a, 3);
    asm_push_int(&a, 5);
    mark = asm_jump(&a, I_JGT);
    asm_link(&a, mark, 2, asm_here(&a) + 4);
    asm_push_int(&a, 12);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 1);
    expect_int_at(&vm, 0, 12);

    /* JEQ on equal operands */
    asm_reset(&a);
    asm_push_int(&a, 6);
    asm_push_int(&a, 6);
    mark = asm_jump(&a, I_JEQ);
    asm_push_int(&a, 99);
    target = asm_here(&a);
    asm_push_int(&a, 13);
    asm_ret(&a);
    asm_link(&a, mark, 2, target);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 13);

    /* JNE not taken on equal operands */
    asm_reset(&a);
    asm_push_int(&a, 6);
    asm_push_int(&a, 6);
    mark = asm_jump(&a, I_JNE);
    asm_link(&a, mark, 2, asm_here(&a) + 4);
    asm_push_int(&a, 18);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 18);

    /* J*Z forms compare the popped value against zero: -1 takes JLTZ */
    asm_reset(&a);
    asm_b(&a, I_PUSHN1);
    mark = asm_jump(&a, I_JLTZ);
    asm_push_int(&a, 99);
    target = asm_here(&a);
    asm_push_int(&a, 14);
    asm_ret(&a);
    asm_link(&a, mark, 2, target);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 14);

    /* JGTZ not taken on -1 */
    asm_reset(&a);
    asm_b(&a, I_PUSHN1);
    mark = asm_jump(&a, I_JGTZ);
    asm_link(&a, mark, 2, asm_here(&a) + 4);
    asm_push_int(&a, 15);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 15);

    /* JGEZ taken on 0 */
    asm_reset(&a);
    asm_b(&a, I_PUSHZ);
    mark = asm_jump(&a, I_JGEZ);
    asm_push_int(&a, 99);
    target = asm_here(&a);
    asm_push_int(&a, 16);
    asm_ret(&a);
    asm_link(&a, mark, 2, target);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 16);

    /* JLEZ taken on 0 */
    asm_reset(&a);
    asm_b(&a, I_PUSHZ);
    mark = asm_jump(&a, I_JLEZ);
    asm_push_int(&a, 99);
    target = asm_here(&a);
    asm_push_int(&a, 17);
    asm_ret(&a);
    asm_link(&a, mark, 2, target);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 17);
}

/*
 * The counted loop. DJNZ decrements the top int and branches while it is not
 * zero (PD-V3), and each pass pushes one accumulator item and XCHGs it below the
 * counter, so the accumulated sum proves the iteration count exactly.
 *
 *   push 0            ; accumulator
 *   push N            ; counter on top
 * loop:
 *   push 5
 *   XCHG              ; counter back on top
 *   DJNZ loop         ; backward branch, [v_1 a_2]
 *   POP1              ; drop the exhausted counter
 *   ADD ...           ; fold the accumulated 5s
 *   RET
 */
static void test_djnz_loop(int counter, int expectedTop)
{
    PcodeVm vm;
    Asm a;
    size_t loop;
    size_t mark;
    int rc;
    int passes;

    asm_reset(&a);
    asm_push_int(&a, 0);
    asm_push_int(&a, counter);
    loop = asm_here(&a);
    asm_push_int(&a, 5);
    asm_b(&a, I_XCHG);
    mark = asm_djnz(&a, 0);
    asm_link(&a, mark, 3, loop);
    asm_b(&a, I_POP1);
    for (passes = 0; passes < counter; passes++) {
        asm_b(&a, I_ADD);
    }
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, expectedTop);
}

static void test_djnz_zero_counter(void)
{
    PcodeVm vm;
    Asm a;
    size_t loop;
    size_t mark;
    int rc;

    /*
     * A counter of 0 decrements to -1, which is not zero, so the branch is
     * taken and the loop never ends: the stack cap stops it. This is the same
     * behaviour a variable-based DJNZ shows for a zero counter, and it proves
     * the loop cannot run away past the stack bound.
     */
    asm_reset(&a);
    asm_push_int(&a, 0);
    asm_push_int(&a, 0);
    loop = asm_here(&a);
    asm_push_int(&a, 5);
    asm_b(&a, I_XCHG);
    mark = asm_djnz(&a, 0);
    asm_link(&a, mark, 3, loop);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_OVERFLOW);
}

/* ------------------------------------------------------------------------ */
/* 5. stops                                                                */
/* ------------------------------------------------------------------------ */

static void test_stops(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    /* I_RET stops cleanly and leaves the stack as it was */
    asm_reset(&a);
    asm_push_int(&a, 1);
    asm_push_int(&a, 2);
    asm_push_int(&a, 3);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 3);
    expect_int_at(&vm, 2, 3);

    /* I_END terminates the process: also a clean stop */
    asm_reset(&a);
    asm_push_int(&a, 9);
    asm_b(&a, I_END);
    asm_push_int(&a, 99);                      /* never reached */
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 9);

    /* I_SUS / I_DLY stop with their own code: process control is a later stage */
    asm_reset(&a);
    asm_push_int(&a, 1);
    asm_b(&a, I_SUS);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_SUSPEND);

    asm_reset(&a);
    asm_b(&a, I_DLY);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_SUSPEND);

    /* I_ABORT is the compiler's "stop interpreting" marker */
    asm_reset(&a);
    asm_push_int(&a, 1);
    asm_b(&a, I_ABORT);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_ABORT);
    expect_int_at(&vm, 0, 1);
}

/* ------------------------------------------------------------------------ */
/* 6. faults                                                               */
/* ------------------------------------------------------------------------ */

static void test_unimplemented(void)
{
    /* Only opcodes that still fault this stage: I_SELF, the natural (N) and
     * member/self (M/S) variable ops (no storage / no selfEntity), the
     * alternate-self calls (I_CALLAS/I_CALLDAS, PD-V20), and the jump-table /
     * random group. The direct/indirect calls (I_CALL/I_CALLD) now run and are
     * covered by test_call_* below; the G/L variable ops that used to be here
     * (I_EXGF, I_DPGI, I_DPLE, I_ALTLA, I_INCG, I_DECL) run and are covered by
     * test_var_* below. */
    static const unsigned unimplemented[] = {
        I_SELF, I_EXNI, I_EXMS, I_EXSE, I_DPSE, I_ALTNA,
        I_JTAB, I_CALLAS, I_CALLDAS, I_RAND
    };
    PcodeVm vm;
    Asm a;
    size_t i;
    int rc;

    for (i = 0; i < sizeof unimplemented / sizeof unimplemented[0]; i++) {
        asm_reset(&a);
        asm_push_int(&a, 7);
        asm_b(&a, unimplemented[i]);
        /* every opcode here has at most 4 operand bytes; pad so the decoder
         * never sees a truncated operand and the fault is the opcode itself */
        asm_b(&a, 0);
        asm_b(&a, 0);
        asm_b(&a, 0);
        asm_b(&a, 0);
        asm_ret(&a);
        rc = run(&vm, &a, 0);
        expect_fault(&vm, rc, F_UNIMPL);
        CHECKF(vm.sp == 1 && vm.stack[0].v.i == 7,
               "opcode %u faulted but moved the stack (sp=%d)",
               unimplemented[i], vm.sp);
    }
}

static void test_bounds_and_decode(void)
{
    PcodeVm vm;
    Asm a;
    size_t mark;
    int i;
    int rc;

    /* underflow: POP1 with nothing on the stack */
    asm_reset(&a);
    asm_b(&a, I_POP1);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_UNDER);

    /* underflow through arithmetic */
    asm_reset(&a);
    asm_push_int(&a, 1);
    asm_b(&a, I_ADD);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_UNDER);

    /* underflow through XCHG / DUPX, which need two slots */
    asm_reset(&a);
    asm_push_int(&a, 1);
    asm_b(&a, I_XCHG);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_UNDER);

    asm_reset(&a);
    asm_push_int(&a, 1);
    asm_b(&a, I_DUPX);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_UNDER);

    /* POPD asking for more than is there */
    asm_reset(&a);
    asm_push_int(&a, 1);
    asm_b(&a, I_POPD);
    asm_b(&a, 5);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_UNDER);

    /* overflow: more pushes than PC_STACK_MAX */
    asm_reset(&a);
    for (i = 0; i < PC_STACK_MAX + 8; i++) {
        asm_push_int(&a, 1);
    }
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_OVERFLOW);
    CHECKF(vm.sp == PC_STACK_MAX, "overflow must stop exactly at the ceiling, sp=%d",
           vm.sp);

    /* step cap: JMP to itself */
    asm_reset(&a);
    mark = asm_jump(&a, I_JMP);
    asm_link(&a, mark, 2, 0);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_STEPS);

    /* branch target outside the buffer */
    asm_reset(&a);
    mark = asm_jump(&a, I_JMP);
    asm_patch16(&a, mark + 1, 1000);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_JUMP_OOB);

    /* truncated operand: PSHID with only 2 bytes left */
    asm_reset(&a);
    asm_b(&a, I_PSHID);
    asm_b(&a, 0);
    asm_b(&a, 0);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_DECODE);

    /* unknown opcode byte */
    asm_reset(&a);
    asm_b(&a, 200);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_DECODE);

    /* entry pc outside the buffer */
    asm_reset(&a);
    asm_push_int(&a, 1);
    asm_ret(&a);
    PcodeVm_Init(&vm);
    rc = PcodeVm_Execute(&vm, a.code, a.len, a.len);
    expect_fault(&vm, rc, F_PC_OOB);
    PcodeVm_Init(&vm);
    rc = PcodeVm_Execute(&vm, a.code, a.len, a.len + 99);
    expect_fault(&vm, rc, F_PC_OOB);

    /* NULL arguments must not crash */
    PcodeVm_Init(&vm);
    rc = PcodeVm_Execute(&vm, NULL, 0, 0);
    CHECKF(rc != 0, "NULL code must be rejected (fault %d)", vm.fault);
    rc = PcodeVm_Execute(NULL, a.code, a.len, 0);
    CHECKF(rc != 0, "NULL vm must be rejected");

    /* a type error: JZ has no zero test for a code pointer */
    asm_reset(&a);
    asm_b(&a, I_PUSHC);
    asm_u32(&a, 4);
    mark = asm_jump(&a, I_JZ);
    asm_link(&a, mark, 2, asm_here(&a));
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_TYPE);
}

/* ------------------------------------------------------------------------ */

static void test_init(void)
{
    PcodeVm vm;
    int i;

    memset(&vm, 0xa5, sizeof vm);
    PcodeVm_Init(&vm);
    CHECK(vm.sp == 0, "Init clears sp");
    CHECK(vm.fault == 0, "Init clears fault");
    for (i = 0; i < PC_STACK_MAX; i++) {
        if (vm.stack[i].tag != 0) {
            CHECK(0, "Init clears the stack slots");
            break;
        }
    }
    PcodeVm_Init(NULL);
    CHECK(1, "Init tolerates NULL");
    CHECK(strcmp(PcodeVm_FaultText(1 << 20), "unknown-fault") == 0,
          "an out-of-range fault code still names itself");
}

/* Crash regression: two unresolved string indices compared must FAULT, not
 * strcmp() an integer (audit: PUSHS raw index was treated as a char*). */
static void test_string_index_fault(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    PcodeVm_Init(&vm);
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 1);
    asm_b(&a, I_PUSHS); asm_i16(&a, 2);
    asm_b(&a, I_TEQ);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    CHECK(rc != 0, "PUSHS;PUSHS;TEQ faults on unresolved string index (no pointer deref)");
}

/* ------------------------------------------------------------------------ */
/* 7. variable access (G / L scopes)                                         */
/* ------------------------------------------------------------------------ */

/* Run with the global/local counts preset (the bounds rule uses them when set). */
static int run_counts(PcodeVm *vm, const Asm *a, int globalCount, int localCount)
{
    int rc;

    PcodeVm_Init(vm);
    vm->globalCount = globalCount;
    vm->localCount  = localCount;
    rc = PcodeVm_Execute(vm, a->code, a->len, 0);
    CHECKF(vm->sp >= 0 && vm->sp <= PC_STACK_MAX, "sp %d outside 0..%d",
           vm->sp, PC_STACK_MAX);
    CHECKF((rc == 0) == (vm->fault == 0),
           "return %d and vm->fault %d disagree", rc, vm->fault);
    return rc;
}

static void expect_global_int(PcodeVm *vm, int idx, int32_t want)
{
    CHECKF(vm->globals[idx].tag == (uint8_t)PCV_INT && vm->globals[idx].v.i == want,
           "global[%d] is tag %d i=%d, expected int %d", idx,
           vm->globals[idx].tag, vm->globals[idx].v.i, want);
}

static void expect_local_int(PcodeVm *vm, int idx, int32_t want)
{
    CHECKF(vm->locals[idx].tag == (uint8_t)PCV_INT && vm->locals[idx].v.i == want,
           "local[%d] is tag %d i=%d, expected int %d", idx,
           vm->locals[idx].tag, vm->locals[idx].v.i, want);
}

static void expect_global_float(PcodeVm *vm, int idx, float want)
{
    CHECKF(vm->globals[idx].tag == (uint8_t)PCV_FLOAT && vm->globals[idx].v.f == want,
           "global[%d] is tag %d f=%g, expected float %g", idx,
           vm->globals[idx].tag, (double)vm->globals[idx].v.f, (double)want);
}

/* Emit "<opcode> <operand-byte>" (a one-byte-operand variable instruction). */
static void asm_var(Asm *a, unsigned opcode, unsigned slot)
{
    asm_b(a, opcode);
    asm_b(a, slot);
}

static void test_var_global(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    /* The brief's exact case: PUSHID 7; DPGI 2; PUSHZ; EXGI 2 -> 7 */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 7);
    asm_var(&a, I_DPGI, 2);
    asm_b(&a, I_PUSHZ);
    asm_var(&a, I_EXGI, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 2);                 /* the PUSHZ 0, then the extracted 7 */
    expect_int_at(&vm, 1, 7);
    expect_global_int(&vm, 2, 7);

    /* float deposit / extract keeps the float tag */
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 1.5f);
    asm_var(&a, I_DPGF, 3);
    asm_var(&a, I_EXGF, 3);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 1.5f);
    expect_global_float(&vm, 3, 1.5f);

    /* compound alter: global += pop  (ALTGA) */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 7);
    asm_var(&a, I_DPGI, 2);
    asm_b(&a, I_PSHID); asm_u32(&a, 5);
    asm_var(&a, I_ALTGA, 2);
    asm_var(&a, I_EXGI, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 12);
    expect_global_int(&vm, 2, 12);

    /* compound alter: global -= pop (ALTGS), slot is the LEFT operand */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 20);
    asm_var(&a, I_DPGI, 2);
    asm_b(&a, I_PSHID); asm_u32(&a, 8);
    asm_var(&a, I_ALTGS, 2);
    asm_var(&a, I_EXGI, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 12);           /* 20 - 8, not 8 - 20 */

    /* compound alter: global *= pop (ALTGM) */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 6);
    asm_var(&a, I_DPGI, 2);
    asm_b(&a, I_PSHID); asm_u32(&a, 7);
    asm_var(&a, I_ALTGM, 2);
    asm_var(&a, I_EXGI, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 42);

    /* compound alter: global /= pop (ALTGD) — DIV is always float (values.c) */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 9);
    asm_var(&a, I_DPGI, 2);
    asm_b(&a, I_PSHID); asm_u32(&a, 2);
    asm_var(&a, I_ALTGD, 2);
    asm_var(&a, I_EXGF, 2);            /* result is float, so extract as float */
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 4.5f);

    /* INCG: global += 1 (int) */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 5);
    asm_var(&a, I_DPGI, 2);
    asm_var(&a, I_INCG, 2);
    asm_var(&a, I_EXGI, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 6);

    /* DECG: global -= 1 (int) */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 5);
    asm_var(&a, I_DPGI, 2);
    asm_var(&a, I_DECG, 2);
    asm_var(&a, I_EXGI, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 4);

    /* INCG on a float global adds 1.0f and stays float */
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 1.5f);
    asm_var(&a, I_DPGF, 2);
    asm_var(&a, I_INCG, 2);
    asm_var(&a, I_EXGF, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 2.5f);
}

static void test_var_local(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    /* DPLI / EXLI round trip */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 9);
    asm_var(&a, I_DPLI, 1);
    asm_var(&a, I_EXLI, 1);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 9);
    expect_local_int(&vm, 1, 9);

    /* local compound alter (ALTLA) and inc/dec (INCL / DECL) */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 10);
    asm_var(&a, I_DPLI, 3);
    asm_b(&a, I_PSHID); asm_u32(&a, 5);
    asm_var(&a, I_ALTLA, 3);           /* 10 + 5 = 15 */
    asm_var(&a, I_INCL, 3);            /* 16 */
    asm_var(&a, I_DECL, 3);            /* 15 */
    asm_var(&a, I_EXLI, 3);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 15);
    expect_local_int(&vm, 3, 15);
}

static void test_var_uninitialised(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    /* An unwritten slot reads back as a typed zero of the declared type. */
    asm_reset(&a);
    asm_var(&a, I_EXGI, 5);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 0);

    asm_reset(&a);
    asm_var(&a, I_EXGF, 5);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 0.0f);

    /* INC on an unwritten slot is an UNINITIALIZED use -> FAULT (audit), not a
     * silent int 0 that would mis-tag a float/entity/code variable. */
    asm_reset(&a);
    asm_var(&a, I_INCG, 7);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, "variable-uninitialized");
}

static void test_var_type_mismatch(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    /* PD-V13: a slot stored as int, extracted as float, faults (no coercion). */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 5);
    asm_var(&a, I_DPGI, 2);
    asm_var(&a, I_EXGF, 2);            /* declared float, stored int */
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_TYPE);

    /* and the reverse: stored float, extracted int */
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 2.0f);
    asm_var(&a, I_DPGF, 2);
    asm_var(&a, I_EXGI, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_TYPE);
}

static void test_var_string_roundtrip(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    /* PD-V13b: PUSHS -> DPGS -> EXGS round-trips the unresolved string index. */
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 7);
    asm_var(&a, I_DPGS, 4);
    asm_var(&a, I_EXGS, 4);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_string_index_top(&vm, 7u);
}

static void test_var_bounds(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    /* local index >= PC_LOCALS_MAX (64) faults on the array bound */
    asm_reset(&a);
    asm_var(&a, I_EXLI, 100);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_VAR_RANGE);

    /* deposit bounds-checks BEFORE popping, so the value stays on the stack */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 5);
    asm_var(&a, I_DPLI, 100);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_VAR_RANGE);
    CHECKF(vm.sp == 1 && vm.stack[0].v.i == 5,
           "deposit must not pop on an out-of-range index (sp=%d)", vm.sp);

    /* global index >= globalCount (when set) faults */
    asm_reset(&a);
    asm_var(&a, I_EXGI, 5);
    asm_ret(&a);
    rc = run_counts(&vm, &a, 4, 0);
    expect_fault(&vm, rc, F_VAR_RANGE);

    /* the same index is fine once the count covers it (reads typed zero) */
    asm_reset(&a);
    asm_var(&a, I_EXGI, 5);
    asm_ret(&a);
    rc = run_counts(&vm, &a, 8, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 0);

    /* local index within localCount is fine */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 3);
    asm_var(&a, I_DPLI, 2);
    asm_var(&a, I_EXLI, 2);
    asm_ret(&a);
    rc = run_counts(&vm, &a, 0, 4);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 3);
}

static void test_var_scope_faults(void)
{
    /* Member (M) and self (S) variable ops fault (need selfEntity); natural (N)
     * ops fault (no Nats storage). None may touch the stack or crash. */
    static const unsigned faulting[] = {
        I_EXMI, I_EXMF, I_EXMS, I_EXME,   /* member extract */
        I_DPMI, I_DPMS,                    /* member deposit */
        I_EXSI, I_EXSF, I_EXSE,            /* self extract   */
        I_DPSI, I_DPSS, I_DPSE,            /* self deposit   */
        I_EXNI, I_EXNF,                    /* natural extract*/
        I_DPNI,                            /* natural deposit*/
        I_ALTNA, I_ALTNS,                  /* natural alter  */
        I_INCN, I_DECN                     /* natural inc/dec*/
    };
    PcodeVm vm;
    Asm a;
    size_t i;
    int rc;

    for (i = 0; i < sizeof faulting / sizeof faulting[0]; i++) {
        asm_reset(&a);
        asm_push_int(&a, 7);
        asm_var(&a, faulting[i], 0);
        asm_ret(&a);
        rc = run(&vm, &a, 0);
        expect_fault(&vm, rc, F_UNIMPL);
        CHECKF(vm.sp == 1 && vm.stack[0].v.i == 7,
               "opcode %u faulted but moved the stack (sp=%d)", faulting[i], vm.sp);
    }
}

/* ------------------------------------------------------------------------ */
/* 8. calls / exec frames                                                    */
/* ------------------------------------------------------------------------ */

/* A callee that pushes a value and RETs returns control to the caller, which
 * then continues exactly after the CALLD. The stack order proves the return
 * landed where the call left off. */
static void test_call_nested(void)
{
    PcodeVm vm;
    Asm a;
    size_t calld, callee;
    int rc;

    asm_reset(&a);
    asm_push_int(&a, 1);                 /* caller: push 1 */
    calld = asm_calld(&a);               /* CALLD callee */
    asm_push_int(&a, 3);                 /* caller resumes here: push 3 */
    asm_ret(&a);                         /* entry-frame RET: clean stop */
    callee = asm_here(&a);
    asm_push_int(&a, 2);                 /* callee: push 2 */
    asm_ret(&a);                         /* pop frame, return to caller */
    asm_patch32(&a, calld, (uint32_t)callee);

    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 3);                   /* [1, 2, 3] */
    expect_int_at(&vm, 0, 1);
    expect_int_at(&vm, 1, 2);
    expect_int_at(&vm, 2, 3);
}

/* Two levels of nesting: caller -> mid -> leaf, unwinding in order. */
static void test_call_nested2(void)
{
    PcodeVm vm;
    Asm a;
    size_t call_mid, call_leaf, mid, leaf;
    int rc;

    asm_reset(&a);
    asm_push_int(&a, 1);                 /* caller push 1 */
    call_mid = asm_calld(&a);
    asm_push_int(&a, 4);                 /* caller resumes: push 4 */
    asm_ret(&a);

    mid = asm_here(&a);
    asm_push_int(&a, 2);                 /* mid push 2 */
    call_leaf = asm_calld(&a);
    asm_push_int(&a, 3);                 /* mid resumes: push 3 */
    asm_ret(&a);                         /* back to caller */

    leaf = asm_here(&a);
    asm_push_int(&a, 99);                /* leaf push 99 */
    asm_ret(&a);                         /* back to mid */

    asm_patch32(&a, call_mid, (uint32_t)mid);
    asm_patch32(&a, call_leaf, (uint32_t)leaf);

    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 5);                   /* [1, 2, 99, 3, 4] */
    expect_int_at(&vm, 0, 1);
    expect_int_at(&vm, 1, 2);
    expect_int_at(&vm, 2, 99);
    expect_int_at(&vm, 3, 3);
    expect_int_at(&vm, 4, 4);
}

/* I_CALL (indirect, code pointer off the stack) reaches the same callee as
 * I_CALLD; the code pointer itself is consumed and is not left on the stack. */
static void test_call_indirect(void)
{
    PcodeVm vm;
    Asm a;
    size_t pushc, callee;
    int rc;

    asm_reset(&a);
    asm_push_int(&a, 1);                 /* caller push 1 */
    pushc = a.len;
    asm_push_code(&a, 0);                /* PUSHC <callee> (patched) */
    asm_call(&a);                        /* CALL pops the code value, calls it */
    asm_push_int(&a, 3);                 /* caller resumes: push 3 */
    asm_ret(&a);
    callee = asm_here(&a);
    asm_push_int(&a, 2);                 /* callee push 2 */
    asm_ret(&a);
    asm_patch32(&a, pushc + 1, (uint32_t)callee);

    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 3);                   /* [1, 2, 3] — the code ptr was consumed */
    expect_int_at(&vm, 0, 1);
    expect_int_at(&vm, 1, 2);
    expect_int_at(&vm, 2, 3);
}

/* A local written in the callee must not clobber the caller's local of the same
 * index: each frame owns its own locals window (PD-V17). */
static void test_call_locals_isolation(void)
{
    PcodeVm vm;
    Asm a;
    size_t calld, callee;
    int rc;

    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 100);
    asm_var(&a, I_DPLI, 0);              /* caller local[0] = 100 */
    calld = asm_calld(&a);
    asm_var(&a, I_EXLI, 0);              /* caller reads local[0] back */
    asm_ret(&a);
    callee = asm_here(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 200);
    asm_var(&a, I_DPLI, 0);              /* callee local[0] = 200 (own window) */
    asm_ret(&a);
    asm_patch32(&a, calld, (uint32_t)callee);

    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 100);            /* the caller's local survived the call */
    CHECKF(vm.locals[0].tag == (uint8_t)PCV_INT && vm.locals[0].v.i == 100,
           "caller local window (base 0) clobbered: tag %d i=%d",
           vm.locals[0].tag, vm.locals[0].v.i);
    CHECKF(vm.locals[PC_LOCALS_PER_FRAME].tag == (uint8_t)PCV_INT &&
           vm.locals[PC_LOCALS_PER_FRAME].v.i == 200,
           "callee local window (base %d) not written: tag %d i=%d",
           PC_LOCALS_PER_FRAME, vm.locals[PC_LOCALS_PER_FRAME].tag,
           vm.locals[PC_LOCALS_PER_FRAME].v.i);
}

/* A routine that calls itself recurses until the frame cap, then faults. The
 * value stack never grows, so the frame bound (not the stack bound) stops it. */
static void test_call_frame_overflow(void)
{
    PcodeVm vm;
    Asm a;
    size_t calld;
    int rc;

    asm_reset(&a);
    calld = asm_calld(&a);               /* CALLD self (target 0) */
    asm_ret(&a);
    asm_patch32(&a, calld, 0);

    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_FRAME_OVERFLOW);
    CHECKF(vm.sp == 0,
           "frame overflow must not have grown the value stack (sp=%d)", vm.sp);
}

/* A CALLD whose code address is past the buffer faults without touching the
 * frame or the stack. */
static void test_call_target_oob(void)
{
    PcodeVm vm;
    Asm a;
    size_t calld;
    int rc;

    asm_reset(&a);
    asm_push_int(&a, 7);
    calld = asm_calld(&a);
    asm_ret(&a);
    asm_patch32(&a, calld, 9999u);       /* beyond the buffer */

    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_CALL_TARGET_OOB);
    CHECKF(vm.sp == 1 && vm.stack[0].v.i == 7,
           "bad call target must leave the stack alone (sp=%d)", vm.sp);
}

/* I_CALL on a non-CODE value is a type fault (the popped value is not a target). */
static void test_call_indirect_type(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    asm_reset(&a);
    asm_push_int(&a, 7);                 /* an INT, not a CODE pointer */
    asm_call(&a);
    asm_ret(&a);

    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_TYPE);
}

/* ------------------------------------------------------------------------ */
/* 9. object binding — string resolution + prim dispatch (PD-V21 / PD-V22)    */
/* ------------------------------------------------------------------------ */

/*
 * A synthetic .RPC object, built in memory and parsed by the REAL Object_Load so
 * the string table, the Prims table and the Globals count are produced by the same
 * code the interpreter will use at runtime. Layout (base-relative):
 *   0x00 header (magic, major 2, minor 17, infoOffset)
 *   0x14 16 bytes of filler bytecode
 *   0x24 string heap "hello" (string index 0)
 *   info: services 0, routines 0, prims 3, nats 0, entsize 444, globals 3,
 *         strings 1 + 1 offset
 * Prims (identity = 0xffff - i, arity = aux):
 *   0 "sysprint" 0xffff arity 1   -> code value -1  (registered built-in)
 *   1 "rand"     0xfffe arity 0   -> code value -2  (deliberately unregistered)
 *   2 "floor"    0xfffd arity 1   -> code value -3  (registered built-in, returns float)
 */
typedef struct {
    uint8_t d[512];
    size_t  n;
} ObjBuf;

static void ob_u8(ObjBuf *b, uint8_t v) { b->d[b->n++] = v; }
static void ob_u16(ObjBuf *b, uint16_t v)
{
    ob_u8(b, (uint8_t)(v & 0xffu));
    ob_u8(b, (uint8_t)(v >> 8));
}
static void ob_u32(ObjBuf *b, uint32_t v)
{
    ob_u8(b, (uint8_t)(v & 0xffu));
    ob_u8(b, (uint8_t)((v >> 8) & 0xffu));
    ob_u8(b, (uint8_t)((v >> 16) & 0xffu));
    ob_u8(b, (uint8_t)(v >> 24));
}
static void ob_str(ObjBuf *b, const char *s)
{
    size_t i;

    for (i = 0; s[i] != '\0'; i++) {
        ob_u8(b, (uint8_t)s[i]);
    }
    ob_u8(b, 0u);
}
static void ob_patch32(ObjBuf *b, size_t at, uint32_t v)
{
    b->d[at]     = (uint8_t)(v & 0xffu);
    b->d[at + 1] = (uint8_t)((v >> 8) & 0xffu);
    b->d[at + 2] = (uint8_t)((v >> 16) & 0xffu);
    b->d[at + 3] = (uint8_t)((v >> 24) & 0xffu);
}

static size_t build_vm_object(ObjBuf *b)
{
    size_t   infoField;
    uint32_t strHello;
    uint32_t infoOffset;
    int      i;

    memset(b, 0, sizeof *b);
    ob_str(b, OBJECT_MAGIC);                       /* 8 bytes incl NUL */
    ob_u32(b, 2u);                                 /* major */
    ob_u32(b, OBJECT_MINOR_PREFERRED);             /* minor 17 (no warning) */
    infoField = b->n;
    ob_u32(b, 0u);                                 /* infoOffset placeholder */

    for (i = 0; i < 16; i++) {
        ob_u8(b, 0x90u);                           /* filler bytecode */
    }
    strHello = (uint32_t)b->n;                     /* 0x24 */
    ob_str(b, "hello");

    infoOffset = (uint32_t)b->n;
    ob_patch32(b, infoField, infoOffset);

    ob_u32(b, 0u);                                 /* services */
    ob_u32(b, 0u);                                 /* routines */
    ob_u32(b, 3u);                                 /* prims */
    ob_str(b, "sysprint"); ob_u16(b, 0xffffu); ob_u8(b, 1u);
    ob_str(b, "rand");     ob_u16(b, 0xfffeu); ob_u8(b, 0u);
    ob_str(b, "floor");    ob_u16(b, 0xfffdu); ob_u8(b, 1u);
    ob_u32(b, 0u);                                 /* nats */
    ob_u32(b, OBJECT_ENTITY_SIZE_ENGINE);          /* entsize 444 (no warning) */
    ob_u32(b, 3u);                                 /* globals */
    ob_u32(b, 1u);                                 /* strings */
    ob_u32(b, strHello);                           /* string 0 -> "hello" */

    return b->n;
}

/* Capture sink for the printing prims (PD-P8 seam). Kept small so the CHECKF
 * messages that embed it cannot overflow the 160-byte diagnostic buffer. */
static char g_log_buf[64];
static int  g_log_calls;

static void capture_sink(const char *msg)
{
    size_t i = 0;

    while (msg != NULL && msg[i] != '\0' && i + 1u < sizeof g_log_buf) {
        g_log_buf[i] = msg[i];
        i++;
    }
    g_log_buf[i] = '\0';
    g_log_calls++;
}

/* Init + bind + run, with the same sp / fault-consistency checks run() applies. */
static int run_bound(PcodeVm *vm, const Asm *a, const PcodeObject *o)
{
    int rc;

    PcodeVm_Init(vm);
    PcodeVm_BindObject(vm, o);
    rc = PcodeVm_Execute(vm, a->code, a->len, 0);
    CHECKF(vm->sp >= 0 && vm->sp <= PC_STACK_MAX, "sp %d outside 0..%d",
           vm->sp, PC_STACK_MAX);
    CHECKF((rc == 0) == (vm->fault == 0),
           "return %d and vm->fault %d disagree", rc, vm->fault);
    return rc;
}

static void expect_string_top(PcodeVm *vm, const char *want)
{
    CHECKF(vm->sp == 1 && vm->stack[0].tag == (uint8_t)PCV_STRING &&
           vm->stack[0].v.s != NULL && strcmp(vm->stack[0].v.s, want) == 0,
           "expected PCV_STRING \"%s\", got sp=%d tag=%d s=%s", want, vm->sp,
           vm->sp > 0 ? vm->stack[0].tag : -1,
           (vm->sp > 0 && vm->stack[0].tag == (uint8_t)PCV_STRING &&
            vm->stack[0].v.s) ? vm->stack[0].v.s : "(null)");
}

/* PD-V22: a bound VM resolves a valid PUSHS index to PCV_STRING; an out-of-range
 * index stays a raw index; an unbound VM keeps the index (as before). */
static void test_bind_string_resolution(void)
{
    ObjBuf       b;
    size_t       len = build_vm_object(&b);
    PcodeObject *o = NULL;
    PcodeVm      vm;
    Asm          a;
    int          rc;

    CHECKF(Object_Load(b.d, len, &o, NULL) == OBJECT_OK, "synthetic object must load");
    if (o == NULL) {
        return;
    }

    /* Bind sets globalCount from the object's Globals count. */
    PcodeVm_Init(&vm);
    PcodeVm_BindObject(&vm, o);
    CHECK(vm.object == o, "BindObject stores the object");
    CHECKF(vm.globalCount == 3, "globalCount from object is %d, expected 3",
           vm.globalCount);

    /* PUSHS 0 -> PCV_STRING "hello". */
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 0);
    asm_ret(&a);
    rc = run_bound(&vm, &a, o);
    expect_clean(&vm, rc);
    expect_string_top(&vm, "hello");

    /* PUSHS 99 (out of range) stays a raw index (never a bogus pointer). */
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 99);
    asm_ret(&a);
    rc = run_bound(&vm, &a, o);
    expect_clean(&vm, rc);
    expect_string_index_top(&vm, 99u);

    /* Unbound VM: the same valid index stays a raw index (PD-V2 preserved). */
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 0);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_string_index_top(&vm, 0u);

    /* The bound globalCount bounds variable access (PD-V15). */
    asm_reset(&a);
    asm_var(&a, I_EXGI, 2);                        /* index 2 < 3 -> typed zero */
    asm_ret(&a);
    rc = run_bound(&vm, &a, o);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 0);

    asm_reset(&a);
    asm_var(&a, I_EXGI, 5);                        /* index 5 >= 3 -> out of range */
    asm_ret(&a);
    rc = run_bound(&vm, &a, o);
    expect_fault(&vm, rc, F_VAR_RANGE);

    Object_Free(o);
}

/* PD-V21: a CALL whose target is a negative code value dispatches the registered
 * prim (sysprint), consumes its argument, and returns cleanly. */
static void test_bind_prim_call(void)
{
    ObjBuf       b;
    size_t       len = build_vm_object(&b);
    PcodeObject *o = NULL;
    PcodeVm      vm;
    Asm          a;
    int          rc;

    PcodePrims_Init();
    PcodePrims_SetLogSink(capture_sink);
    CHECKF(Object_Load(b.d, len, &o, NULL) == OBJECT_OK, "synthetic object must load");
    if (o == NULL) {
        PcodePrims_SetLogSink(NULL);
        return;
    }

    /* sysprint("hello"): PUSHS 0; PUSHC -1 (prim 0); CALL; RET */
    g_log_calls = 0;
    g_log_buf[0] = '\0';
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 0);
    asm_b(&a, I_PUSHC); asm_u32(&a, 0xffffffffu);  /* code value -1 -> prim index 0 */
    asm_b(&a, I_CALL);
    asm_ret(&a);
    rc = run_bound(&vm, &a, o);
    expect_clean(&vm, rc);
    CHECKF(g_log_calls == 1, "sysprint invoked %d times, expected 1", g_log_calls);
    CHECKF(strcmp(g_log_buf, "hello") == 0, "sysprint printed \"%s\", expected \"hello\"",
           g_log_buf);
    expect_sp(&vm, 0);                             /* arg consumed, void prim pushes nothing */

    /* The same prim reached through the direct CALLD form. */
    g_log_calls = 0;
    g_log_buf[0] = '\0';
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 0);
    {
        size_t calld = asm_calld(&a);
        asm_patch32(&a, calld, 0xffffffffu);       /* CALLD prim index 0 */
    }
    asm_ret(&a);
    rc = run_bound(&vm, &a, o);
    expect_clean(&vm, rc);
    CHECKF(g_log_calls == 1 && strcmp(g_log_buf, "hello") == 0,
           "CALLD sysprint printed \"%s\" (%d calls)", g_log_buf, g_log_calls);
    expect_sp(&vm, 0);

    Object_Free(o);
    PcodePrims_SetLogSink(NULL);
}

/* PD-V21: a prim that returns a value pushes it (floor(2.7) -> float 2.0). */
static void test_bind_prim_return_value(void)
{
    ObjBuf       b;
    size_t       len = build_vm_object(&b);
    PcodeObject *o = NULL;
    PcodeVm      vm;
    Asm          a;
    int          rc;

    PcodePrims_Init();
    CHECKF(Object_Load(b.d, len, &o, NULL) == OBJECT_OK, "synthetic object must load");
    if (o == NULL) {
        return;
    }

    /* floor(2.7): PUSHF 2.7; PUSHC -3 (prim 2); CALL; RET */
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 2.7f);
    asm_b(&a, I_PUSHC); asm_u32(&a, 0xfffffffdu);  /* code value -3 -> prim index 2 */
    asm_b(&a, I_CALL);
    asm_ret(&a);
    rc = run_bound(&vm, &a, o);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 2.0f);

    Object_Free(o);
}

/* PD-V21: a CALL to a declared-but-unregistered prim faults cleanly (rand). */
static void test_bind_prim_unregistered(void)
{
    ObjBuf       b;
    size_t       len = build_vm_object(&b);
    PcodeObject *o = NULL;
    PcodeVm      vm;
    Asm          a;
    int          rc;

    PcodePrims_Init();                             /* registers sysprint/sin/... not rand */
    CHECKF(PcodePrims_FindByName("rand") == NULL, "rand must stay unregistered");
    CHECKF(Object_Load(b.d, len, &o, NULL) == OBJECT_OK, "synthetic object must load");
    if (o == NULL) {
        return;
    }

    /* PUSHC -2 (prim 1 = "rand"); CALL; RET -> unregistered fault */
    asm_reset(&a);
    asm_b(&a, I_PUSHC); asm_u32(&a, 0xfffffffeu);
    asm_b(&a, I_CALL);
    asm_ret(&a);
    rc = run_bound(&vm, &a, o);
    expect_fault(&vm, rc, F_PRIM_UNREG);

    /* With no object bound, a negative target cannot be resolved either. */
    asm_reset(&a);
    asm_b(&a, I_PUSHC); asm_u32(&a, 0xffffffffu);
    asm_b(&a, I_CALL);
    asm_ret(&a);
    rc = run(&vm, &a, 0);                          /* unbound */
    expect_fault(&vm, rc, F_PRIM_UNREG);

    Object_Free(o);
}

/* PD-V21: a prim whose declared arity exceeds the values on the stack faults on
 * underflow WITHOUT partially popping (bounds checked before the pop). */
static void test_bind_prim_arg_underflow(void)
{
    ObjBuf       b;
    size_t       len = build_vm_object(&b);
    PcodeObject *o = NULL;
    PcodeVm      vm;
    Asm          a;
    int          rc;

    PcodePrims_Init();
    CHECKF(Object_Load(b.d, len, &o, NULL) == OBJECT_OK, "synthetic object must load");
    if (o == NULL) {
        return;
    }

    /* sysprint wants 1 arg but none is pushed: PUSHC -1; CALL -> underflow. */
    asm_reset(&a);
    asm_b(&a, I_PUSHC); asm_u32(&a, 0xffffffffu);
    asm_b(&a, I_CALL);
    asm_ret(&a);
    rc = run_bound(&vm, &a, o);
    expect_fault(&vm, rc, F_UNDER);

    Object_Free(o);
}

/* ------------------------------------------------------------------------ */
/* 10. entity-member access (M / S scopes) + I_SELF                          */
/*                                                                           */
/* The member operand is a DWORD index into the 444-byte self entity: byte    */
/* offset = 4*member (PINNED at PC_Interpret cases 0x32..0x36 / 0x4b..0x4f,   */
/* entity-members.md). These tests bind a synthetic 444-byte entity and drive */
/* SELF / EXM / DPM / EXS / DPS against it.                                   */
/* ------------------------------------------------------------------------ */

static int run_self(PcodeVm *vm, const Asm *a, void *entity)
{
    int rc;

    PcodeVm_Init(vm);
    PcodeVm_SetSelfEntity(vm, entity);
    rc = PcodeVm_Execute(vm, a->code, a->len, 0);
    CHECKF(vm->sp >= 0 && vm->sp <= PC_STACK_MAX, "sp %d outside 0..%d",
           vm->sp, PC_STACK_MAX);
    CHECKF((rc == 0) == (vm->fault == 0),
           "return %d and vm->fault %d disagree", rc, vm->fault);
    return rc;
}

static uint32_t entity_u32_at(const uint8_t *e, unsigned m)
{
    return (uint32_t)e[4u * m]
         | ((uint32_t)e[4u * m + 1u] << 8)
         | ((uint32_t)e[4u * m + 2u] << 16)
         | ((uint32_t)e[4u * m + 3u] << 24);
}

static float entity_f32_at(const uint8_t *e, unsigned m)
{
    uint32_t bits = entity_u32_at(e, m);
    float    f;

    memcpy(&f, &bits, sizeof f);
    return f;
}

static void asm_self(Asm *a)
{
    asm_b(a, I_SELF);
}

/* I_SELF pushes the bound entity as PCV_ENTITY (the pointer is the reference). */
static void test_self_pushes_entity(void)
{
    PcodeVm vm;
    Asm     a;
    uint8_t ent[PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(ent, 0, sizeof ent);
    asm_reset(&a);
    asm_self(&a);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    expect_sp(&vm, 1);
    CHECKF(vm.stack[0].tag == (uint8_t)PCV_ENTITY,
           "I_SELF pushed tag %d, expected PCV_ENTITY", vm.stack[0].tag);
    CHECKF((const void *)vm.stack[0].v.s == (const void *)ent,
           "I_SELF did not push the bound entity pointer");

    /* With no entity bound, I_SELF faults (prior-stage behaviour). */
    asm_reset(&a);
    asm_self(&a);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_UNIMPL);
    expect_sp(&vm, 0);
}

/* DPMF writes a float at a member index; EXMF reads it back. */
static void test_member_float_roundtrip(void)
{
    PcodeVm vm;
    Asm     a;
    uint8_t ent[PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(ent, 0, sizeof ent);
    /* PUSHF 2.5; I_SELF; DPMF 5  (value below, entity on top) */
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 2.5f);
    asm_self(&a);
    asm_var(&a, I_DPMF, 5);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    expect_sp(&vm, 0);                       /* DPMF consumed value + entity ref */
    CHECKF(entity_f32_at(ent, 5) == 2.5f,
           "DPMF stored %g at member 5, expected 2.5", (double)entity_f32_at(ent, 5));
    /* byte offset is 4*member: member 5 -> bytes 20..23, IEEE 2.5f = 0x40200000 LE */
    CHECKF(ent[20] == 0x00u && ent[21] == 0x00u && ent[22] == 0x20u && ent[23] == 0x40u,
           "DPMF did not write little-endian float bits at byte 20");

    /* I_SELF; EXMF 5 -> float 2.5 */
    asm_reset(&a);
    asm_self(&a);
    asm_var(&a, I_EXMF, 5);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 2.5f);
}

/* DPMI / EXMI round-trip an int member. */
static void test_member_int_roundtrip(void)
{
    PcodeVm vm;
    Asm     a;
    uint8_t ent[PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(ent, 0, sizeof ent);
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 1234u);
    asm_self(&a);
    asm_var(&a, I_DPMI, 9);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    CHECKF(entity_u32_at(ent, 9) == 1234u, "DPMI stored %u at member 9",
           entity_u32_at(ent, 9));

    asm_reset(&a);
    asm_self(&a);
    asm_var(&a, I_EXMI, 9);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 1234);
}

/* DPMF coerces an int to a float (engine: only the F cases coerce int->float). */
static void test_member_f_int_coercion(void)
{
    PcodeVm vm;
    Asm     a;
    uint8_t ent[PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(ent, 0, sizeof ent);
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 7u);          /* an int */
    asm_self(&a);
    asm_var(&a, I_DPMF, 4);                        /* into a float member */
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    CHECKF(entity_f32_at(ent, 4) == 7.0f, "DPMF stored %g, expected 7.0",
           (double)entity_f32_at(ent, 4));

    asm_reset(&a);
    asm_self(&a);
    asm_var(&a, I_EXMF, 4);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 7.0f);
}

/* DPMI coerces a float to an int (engine: non-F cases coerce float->int). */
static void test_member_i_float_coercion(void)
{
    PcodeVm vm;
    Asm     a;
    uint8_t ent[PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(ent, 0, sizeof ent);
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 9.9f);         /* a float */
    asm_self(&a);
    asm_var(&a, I_DPMI, 3);                        /* into an int member */
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    CHECKF(entity_u32_at(ent, 3) == 9u, "DPMI stored %u, expected 9 (truncated)",
           entity_u32_at(ent, 3));

    asm_reset(&a);
    asm_self(&a);
    asm_var(&a, I_EXMI, 3);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 9);
}

/* A string member holds a string-table INDEX; a raw index round-trips. */
static void test_member_string_index(void)
{
    PcodeVm vm;
    Asm     a;
    uint8_t ent[PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(ent, 0, sizeof ent);
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 5);            /* raw index (unbound) */
    asm_self(&a);
    asm_var(&a, I_DPMS, 6);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    CHECKF(entity_u32_at(ent, 6) == 5u, "DPMS stored %u, expected index 5",
           entity_u32_at(ent, 6));

    asm_reset(&a);
    asm_self(&a);
    asm_var(&a, I_EXMS, 6);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    expect_string_index_top(&vm, 5u);
}

/* Self scope (EXS/DPS) reads/writes self without an I_SELF push. */
static void test_self_scope_roundtrip(void)
{
    PcodeVm vm;
    Asm     a;
    uint8_t ent[PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(ent, 0, sizeof ent);
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 1.25f);
    asm_var(&a, I_DPSF, 7);                        /* no I_SELF: self is implicit */
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    expect_sp(&vm, 0);                             /* DPSF popped only the value */
    CHECKF(entity_f32_at(ent, 7) == 1.25f, "DPSF stored %g at member 7",
           (double)entity_f32_at(ent, 7));

    asm_reset(&a);
    asm_var(&a, I_EXSF, 7);                        /* EXSF pushes, pops nothing */
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 1.25f);
}

/* A member index past the 444-byte entity faults, before any pop. */
static void test_member_range_fault(void)
{
    PcodeVm vm;
    Asm     a;
    uint8_t ent[PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(ent, 0, sizeof ent);
    /* EXMF 111 (4*111+4 = 448 > 444): fault, the I_SELF value stays put. */
    asm_reset(&a);
    asm_self(&a);
    asm_var(&a, I_EXMF, 111);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_fault(&vm, rc, F_MEMBER_RANGE);
    CHECKF(vm.sp == 1, "EXMF out-of-range must not pop (sp=%d)", vm.sp);

    /* DPMF 111: fault before popping value or entity ref. */
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 1.0f);
    asm_self(&a);
    asm_var(&a, I_DPMF, 111);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_fault(&vm, rc, F_MEMBER_RANGE);
    CHECKF(vm.sp == 2, "DPMF out-of-range must not pop (sp=%d)", vm.sp);

    /* member 110 is the last valid index (bytes 440..443) and works. */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 77u);
    asm_self(&a);
    asm_var(&a, I_DPMI, 110);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    CHECKF(entity_u32_at(ent, 110) == 77u, "member 110 (last valid) must be writable");
}

/* DPM with too few values on the stack faults without a partial pop. */
static void test_member_deposit_underflow(void)
{
    PcodeVm vm;
    Asm     a;
    uint8_t ent[PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(ent, 0, sizeof ent);
    /* Only the entity ref is present; DPMI needs value + entity ref. */
    asm_reset(&a);
    asm_self(&a);
    asm_var(&a, I_DPMI, 0);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_fault(&vm, rc, F_UNDER);
    CHECKF(vm.sp == 1, "DPMI underflow must not partially pop (sp=%d)", vm.sp);
}

/* A resolved PCV_STRING (a pointer) cannot be stored into a 4-byte member. */
static void test_member_resolved_string_fault(void)
{
    ObjBuf       b;
    size_t       len = build_vm_object(&b);
    PcodeObject *o = NULL;
    PcodeVm      vm;
    Asm          a;
    uint8_t      ent[PC_ENTITY_SIZE_BYTES];
    int          rc;

    memset(ent, 0, sizeof ent);
    CHECKF(Object_Load(b.d, len, &o, NULL) == OBJECT_OK, "synthetic object must load");
    if (o == NULL) {
        return;
    }
    /* PUSHS 0 resolves to PCV_STRING "hello" (bound); DPMS of a pointer faults. */
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 0);
    asm_self(&a);
    asm_var(&a, I_DPMS, 0);
    asm_ret(&a);
    PcodeVm_Init(&vm);
    PcodeVm_BindObject(&vm, o);
    PcodeVm_SetSelfEntity(&vm, ent);
    rc = PcodeVm_Execute(&vm, a.code, a.len, 0);
    expect_fault(&vm, rc, F_TYPE);

    Object_Free(o);
}

int main(void)
{
    test_init();
    test_push_forms();
    test_string_index_fault();
    test_value_ops();
    test_stack_ops();
    test_jumps();
    test_djnz_loop(3, 15);          /* three passes of +5 */
    test_djnz_loop(1, 5);           /* one pass */
    test_djnz_loop(6, 30);          /* six passes */
    test_djnz_zero_counter();
    test_stops();
    test_unimplemented();
    test_bounds_and_decode();
    test_var_global();
    test_var_local();
    test_var_uninitialised();
    test_var_type_mismatch();
    test_var_string_roundtrip();
    test_var_bounds();
    test_var_scope_faults();
    test_call_nested();
    test_call_nested2();
    test_call_indirect();
    test_call_locals_isolation();
    test_call_frame_overflow();
    test_call_target_oob();
    test_call_indirect_type();
    test_bind_string_resolution();
    test_bind_prim_call();
    test_bind_prim_return_value();
    test_bind_prim_unregistered();
    test_bind_prim_arg_underflow();
    test_self_pushes_entity();
    test_member_float_roundtrip();
    test_member_int_roundtrip();
    test_member_f_int_coercion();
    test_member_i_float_coercion();
    test_member_string_index();
    test_self_scope_roundtrip();
    test_member_range_fault();
    test_member_deposit_underflow();
    test_member_resolved_string_fault();

    printf("pcode vm: %d checks, %d failures\n", checks, failures);
    if (failures != 0) {
        printf("VM SELFTEST FAILED\n");
        return 1;
    }
    printf("VM SELFTEST PASS\n");
    return 0;
}
